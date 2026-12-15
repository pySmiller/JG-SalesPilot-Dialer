// The consumer build's and the open JG-ActPilot's required update at start: see update.h.
#include "update.h"

#include <commctrl.h>
#include <urlmon.h>
#include <winhttp.h>

#include <atomic>
#include <memory>
#include <thread>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "urlmon.lib")
#pragma comment(lib, "comctl32.lib")

static const wchar_t TITLE[] = JG_UPDATE_APP;

int compare_versions(const wstring& a, const wstring& b) {
    auto parts = [](wstring text) {
        text = trim(text);
        if (!text.empty() && (text[0] == L'v' || text[0] == L'V')) text = text.substr(1);
        std::vector<long> numbers;
        size_t at = 0;
        while (at <= text.size()) {
            size_t dot = text.find(L'.', at);
            wstring piece = text.substr(at, dot == wstring::npos ? wstring::npos : dot - at);
            numbers.push_back(wcstol(piece.c_str(), nullptr, 10));
            if (dot == wstring::npos) break;
            at = dot + 1;
        }
        return numbers;
    };
    auto x = parts(a), y = parts(b);
    for (size_t k = 0; k < std::max(x.size(), y.size()); ++k) {
        long p = k < x.size() ? x[k] : 0, q = k < y.size() ? y[k] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    return 0;
}

std::optional<Release> parse_release(const string& json) {
    Json root;
    if (!json_parse(json, root)) return std::nullopt;
    const Json* tag = root.get(L"tag_name");
    const Json* assets = root.get(L"assets");
    if (!tag || !tag->is_string() || trim(tag->s).empty() || !assets) return std::nullopt;
    Release release;
    release.version = trim(tag->s);
    if (!release.version.empty() && (release.version[0] == L'v' || release.version[0] == L'V'))
        release.version = release.version.substr(1);
    for (const Json& asset : assets->items) {
        const Json* url = asset.get(L"browser_download_url");
        if (url && url->is_string() && ends_with(lower(url->s), L".zip")) {
            release.zip_url = url->s;
            return release;
        }
    }
    return std::nullopt;
}

// GitHub's latest release for the repo: its JSON, or empty with why it could not be read.
static string latest_release_json(wstring& error) {
    string body;
    HINTERNET session = WinHttpOpen(L"" JG_UPDATE_APP L"-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) { error = L"no internet session"; return body; }
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 8000);
    HINTERNET connect = WinHttpConnect(session, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    wstring path = wstring(L"/repos/") + JG_UPDATE_REPO + L"/releases/latest";
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                : nullptr;
    DWORD status = 0, size = sizeof status;
    if (request && WinHttpSendRequest(request, L"Accept: application/vnd.github+json\r\n", (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr) &&
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                            &size, WINHTTP_NO_HEADER_INDEX)) {
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available) {
            string chunk(available, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(request, chunk.data(), available, &got) || !got) break;
            body.append(chunk.data(), got);
        }
        if (status != 200) {
            error = L"GitHub answered " + std::to_wstring(status);
            body.clear();
        }
    } else {
        error = L"GitHub could not be reached (" + std::to_wstring(GetLastError()) + L")";
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return body;
}

static wstring exe_folder() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    wstring path = exe;
    return path.substr(0, path.find_last_of(L"\\/"));
}

static void say(const wstring& text, PCWSTR icon = TD_ERROR_ICON) {
    TASKDIALOGCONFIG config{sizeof config};
    config.pszWindowTitle = TITLE;
    config.pszMainIcon = icon;
    config.pszMainInstruction = L"" JG_UPDATE_APP L" could not update";
    config.pszContent = text.c_str();
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
}

// Update required: true for Update now, false for Quit.
static bool ask_to_update(const Release& release) {
    wstring content = wstring(JG_UPDATE_APP L" v") + release.version + L" is available. You have v" JG_UPDATE_VERSION
                      L".\n\nThis version can't be used until it is updated. Updating takes a minute; the app opens again when it is done.";
    TASKDIALOG_BUTTON buttons[] = {{100, L"Update now"}, {101, L"Quit"}};
    TASKDIALOGCONFIG config{sizeof config};
    config.pszWindowTitle = TITLE;
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = L"Update required";
    config.pszContent = content.c_str();
    config.pButtons = buttons;
    config.cButtons = 2;
    config.nDefaultButton = 100;
    int chosen = 0;
    return SUCCEEDED(TaskDialogIndirect(&config, &chosen, nullptr, nullptr)) && chosen == 100;
}

struct Download {
    std::atomic<bool> done{false};
    HRESULT result = E_FAIL;
};

// Downloads the ZIP while a dialog shows it working. False if it failed or was canceled.
static bool download(const wstring& url, const wstring& path, const wstring& version) {
    auto job = std::make_shared<Download>();
    std::thread([job, url, path] {
        job->result = URLDownloadToFileW(nullptr, url.c_str(), path.c_str(), 0, nullptr);
        job->done = true;
    }).detach();  // On Cancel the app closes, which ends it.
    wstring content = wstring(L"Downloading " JG_UPDATE_APP L" v") + version + L"...";
    TASKDIALOGCONFIG config{sizeof config};
    config.pszWindowTitle = TITLE;
    config.pszMainInstruction = L"Updating";
    config.pszContent = content.c_str();
    config.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR | TDF_CALLBACK_TIMER;
    config.dwCommonButtons = TDCBF_OK_BUTTON | TDCBF_CANCEL_BUTTON;  // OK stays off; it is pressed once the download is done.
    config.lpCallbackData = (LONG_PTR)job.get();
    config.pfCallback = [](HWND dialog, UINT note, WPARAM, LPARAM, LONG_PTR data) -> HRESULT {
        if (note == TDN_CREATED) {
            SendMessageW(dialog, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0);
            SendMessageW(dialog, TDM_ENABLE_BUTTON, IDOK, FALSE);
        }
        if (note == TDN_TIMER && ((Download*)data)->done) {
            SendMessageW(dialog, TDM_ENABLE_BUTTON, IDOK, TRUE);
            PostMessageW(dialog, TDM_CLICK_BUTTON, IDOK, 0);
        }
        return S_OK;
    };
    int chosen = 0;
    TaskDialogIndirect(&config, &chosen, nullptr, nullptr);
    if (chosen != IDOK) return false;
    string head;
    if (FAILED(job->result) || !read_file(path, head) || head.size() < 1024 || head.compare(0, 2, "PK") != 0) {
        say(L"The update could not be downloaded. Check the internet connection and start " JG_UPDATE_APP L" again.");
        return false;
    }
    return true;
}

static wstring ps_quote(const wstring& text) {  // A PowerShell single-quoted string.
    wstring out = L"'";
    for (wchar_t c : text) out += c == L'\'' ? wstring(L"''") : wstring(1, c);
    return out + L"'";
}

// Starts the script that waits for this app to close, unpacks the ZIP over its folder and starts it again.
static bool start_unpacking(const wstring& zip, const wstring& work, const wstring& folder, const wstring& version) {
    wstring exe = folder + L"\\" JG_UPDATE_APP L".exe";
    wstring script =
        L"$host.UI.RawUI.WindowTitle = 'Updating " JG_UPDATE_APP L"'\r\n"
        L"Write-Host 'Updating " JG_UPDATE_APP L" to v" + version + L". Please wait, the app opens again when it is done...'\r\n"
        L"Wait-Process -Id " + std::to_wstring(GetCurrentProcessId()) + L" -Timeout 60 -ErrorAction SilentlyContinue\r\n"
        L"$zip = " + ps_quote(zip) + L"; $folder = " + ps_quote(folder) + L"\r\n"
        L"try {\r\n"
        L"  & \"$env:SystemRoot\\System32\\tar.exe\" -xf $zip -C $folder\r\n"
        L"  if ($LASTEXITCODE) { Expand-Archive -LiteralPath $zip -DestinationPath $folder -Force -ErrorAction Stop }\r\n"
        L"  Remove-Item -LiteralPath $zip -ErrorAction SilentlyContinue\r\n"
        L"  Start-Process -FilePath " + ps_quote(exe) + L"\r\n"
        L"} catch {\r\n"
        L"  Write-Host \"The update failed: $_\"\r\n"
        L"  Write-Host 'Download the latest " JG_UPDATE_APP L" ZIP again from https://github.com/" JG_UPDATE_REPO L"/releases/latest'\r\n"
        L"  Read-Host 'Press Enter to close'\r\n"
        L"}\r\n";
    wstring path = work + L"\\apply_update.ps1";
    string bytes = "\xEF\xBB\xBF" + to_utf8(script);  // With a BOM, so Windows PowerShell reads it as UTF-8.
    if (!write_file_replace(path, bytes)) return false;
    wstring command = L"powershell.exe -NoProfile -ExecutionPolicy Bypass -File " + quote_arg(path);
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr, work.c_str(), &start, &info))
        return false;
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return true;
}

bool check_for_update() {
    wstring error;
    string json = latest_release_json(error);
    if (json.empty()) return true;  // Offline, or nothing published yet: the app opens, and checks again next start.
    auto release = parse_release(json);
    if (!release || compare_versions(release->version, JG_UPDATE_VERSION) <= 0) return true;
    if (!ask_to_update(*release)) return false;

    wstring folder = exe_folder();
    // The folder must take new files, which Program Files does not.
    wstring probe = folder + L"\\update_check.tmp";
    if (!write_file_replace(probe, "x")) {
        say(wstring(JG_UPDATE_APP L" can't update itself in ") + folder + L", since Windows doesn't allow changes there.\n\n"
            L"Unzip " JG_UPDATE_APP L" into a folder of your own, such as Documents, and start it from there.");
        return false;
    }
    DeleteFileW(probe.c_str());
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wstring work = wstring(temp) + JG_UPDATE_APP L"-update";
    CreateDirectoryW(work.c_str(), nullptr);
    wstring zip = work + L"\\" JG_UPDATE_APP L"-v" + release->version + L".zip";
    if (!download(release->zip_url, zip, release->version)) return false;
    if (!start_unpacking(zip, work, folder, release->version))
        say(L"The update was downloaded, but could not be unpacked. Unzip " + zip + L" into " + folder + L" by hand.");
    return false;
}
