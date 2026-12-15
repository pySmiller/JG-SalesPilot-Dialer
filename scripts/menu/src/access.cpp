// JG-ActPilot's access control: see access.h.
#include "access.h"

#include <bcrypt.h>
#include <commctrl.h>
#include <winhttp.h>

#include <ctime>
#include <thread>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "advapi32.lib")

#ifndef JG_EXPIRES
#define JG_EXPIRES 0  // YYYYMMDD, from branch\build.ps1. 0: never expires.
#endif

static const wchar_t TITLE[] = L"JG-ActPilot";
static const wchar_t KEY[] = L"Software\\JG-ActPilot";

wstring copy_id() {
    wchar_t user[256] = L"", computer[MAX_COMPUTERNAME_LENGTH + 1] = L"";
    DWORD user_size = 256, computer_size = MAX_COMPUTERNAME_LENGTH + 1;
    GetUserNameW(user, &user_size);
    GetComputerNameW(computer, &computer_size);
    string text = to_utf8(lower(wstring(L"jg-actpilot|") + computer + L"\\" + user));
    unsigned char hash[32] = {};
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)text.data(), (ULONG)text.size(), hash, sizeof hash);
    static const wchar_t HEX[] = L"0123456789ABCDEF";
    wstring id;
    for (int k = 0; k < 6; ++k) {
        if (k && k % 2 == 0) id += L'-';
        id += HEX[hash[k] >> 4];
        id += HEX[hash[k] & 15];
    }
    return id;
}

bool parse_access(const string& text, const wstring& id, Access& out) {
    wstring all = from_utf8(text);
    if (!all.empty() && all[0] == 0xFEFF) all = all.substr(1);
    if (!starts_with(all, from_utf8(JG_ACCESS_HEADER))) return false;
    out = Access::NotListed;
    for (const wstring& raw : split_lines(all)) {
        wstring line = raw.substr(0, raw.find(L'#'));
        line = trim(line);
        size_t space = line.find_first_of(L" \t");
        if (space == wstring::npos) continue;
        wstring who = lower(trim(line.substr(0, space))), what = lower(trim(line.substr(space)));
        if (who != lower(id)) continue;
        if (what == L"revoke") out = Access::Revoked;
        else if (what == L"allow" && out != Access::Revoked) out = Access::Allowed;  // A revoke anywhere wins.
    }
    return true;
}

long day_number(long yyyymmdd) {
    std::tm date{};
    date.tm_year = (int)(yyyymmdd / 10000) - 1900;
    date.tm_mon = (int)(yyyymmdd / 100 % 100) - 1;
    date.tm_mday = (int)(yyyymmdd % 100);
    date.tm_hour = 12;
    return (long)((_mkgmtime(&date) - 946728000) / 86400);
}

static long today() {
    SYSTEMTIME now;
    GetLocalTime(&now);
    return now.wYear * 10000L + now.wMonth * 100L + now.wDay;
}

// The list's text, or empty if it could not be read.
static string fetch_list() {
    string body;
    HINTERNET session = WinHttpOpen(L"JG-ActPilot", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return body;
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 8000);
    HINTERNET connect = WinHttpConnect(session, JG_ACCESS_HOST, INTERNET_DEFAULT_HTTPS_PORT, 0);
    wstring path = wstring(JG_ACCESS_PATH) + L"?t=" + std::to_wstring(GetTickCount64());  // Past GitHub's cache.
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                : nullptr;
    DWORD status = 0, size = sizeof status;
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr) &&
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                            &size, WINHTTP_NO_HEADER_INDEX) &&
        status == 200) {
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available && body.size() < 1000000) {
            string chunk(available, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(request, chunk.data(), available, &got) || !got) break;
            body.append(chunk.data(), got);
        }
    }
    if (request) WinHttpCloseHandle(request);
    if (connect) WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return body;
}

// The day the list last approved this copy (HKCU\Software\JG-ActPilot LastApproved), 0 if never.
static long last_approved() {
    DWORD value = 0, size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, L"LastApproved", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) return 0;
    return (long)value;
}

static void set_last_approved(long day) {
    DWORD value = (DWORD)day;
    RegSetKeyValueW(HKEY_CURRENT_USER, KEY, L"LastApproved", REG_DWORD, &value, sizeof value);
}

static void tell(const wstring& heading, const wstring& text, PCWSTR icon = TD_ERROR_ICON) {
    TASKDIALOGCONFIG config{sizeof config};
    config.pszWindowTitle = TITLE;
    config.pszMainIcon = icon;
    config.pszMainInstruction = heading.c_str();
    config.pszContent = text.c_str();
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
}

static void copy_text(const wstring& text) {
    if (!OpenClipboard(nullptr)) return;
    EmptyClipboard();
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t))) {
        memcpy(GlobalLock(memory), text.c_str(), (text.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(memory);
        if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
}

static void not_approved(const wstring& id) {
    wstring text = L"Your copy ID is:\n\n        " + id +
                   L"\n\nSend this ID to Jeff. Once he approves it, start JG-ActPilot again (it can take up to 5 minutes).";
    TASKDIALOG_BUTTON buttons[] = {{100, L"Copy ID and close"}};
    TASKDIALOGCONFIG config{sizeof config};
    config.pszWindowTitle = TITLE;
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = L"This copy of JG-ActPilot isn't approved";
    config.pszContent = text.c_str();
    config.pButtons = buttons;
    config.cButtons = 1;
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    int chosen = 0;
    if (SUCCEEDED(TaskDialogIndirect(&config, &chosen, nullptr, nullptr)) && chosen == 100) copy_text(id);
}

// Deletes this exe once the app has closed: Windows doesn't let a running exe delete itself.
static void delete_self() {
    wchar_t exe[MAX_PATH], temp[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    GetTempPathW(MAX_PATH, temp);
    wstring command = L"cmd.exe /c ping 127.0.0.1 -n 4 >nul & del /f /q \"" + wstring(exe) + L"\"";
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION info{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, temp, &start, &info)) {
        CloseHandle(info.hThread);
        CloseHandle(info.hProcess);
    }
}

static void revoked() {
    tell(L"Access to JG-ActPilot was removed",
         L"Jeff has turned off this copy of JG-ActPilot, so it closes and removes itself now. Ask Jeff if you think this is a mistake.");
    delete_self();
}

// While the app runs: every 30 minutes, closes it when the list no longer approves this copy.
static void keep_checking(wstring id) {
    std::thread([id] {
        for (;;) {
            Sleep(30 * 60 * 1000);
            Access access;
            if (!parse_access(fetch_list(), id, access)) continue;  // Offline: the start-up check's grace covers it.
            if (access == Access::Allowed) { set_last_approved(day_number(today())); continue; }
            if (access == Access::Revoked) revoked();
            else MessageBoxW(nullptr, L"This copy of JG-ActPilot is no longer approved, so it closes now. Ask Jeff about it.", TITLE,
                             MB_OK | MB_ICONSTOP | MB_SYSTEMMODAL);
            ExitProcess(0);
        }
    }).detach();
}

bool check_access() {
    long now = today();
    if (JG_EXPIRES && now > JG_EXPIRES) {
        wstring date = std::to_wstring(JG_EXPIRES / 100 % 100) + L"/" + std::to_wstring(JG_EXPIRES % 100) + L"/" +
                       std::to_wstring(JG_EXPIRES / 10000);
        tell(L"This copy of JG-ActPilot has expired", L"It stopped working on " + date + L". Ask Jeff for the new version.");
        return false;
    }
    wstring id = copy_id();
    Access access;
    if (parse_access(fetch_list(), id, access)) {
        if (access == Access::Allowed) {
            set_last_approved(day_number(now));
            keep_checking(id);
            return true;
        }
        set_last_approved(0);
        if (access == Access::Revoked) revoked();
        else not_approved(id);
        return false;
    }
    long last = last_approved();  // Offline: runs for a while on the last approval.
    if (last && day_number(now) - last <= JG_ACCESS_GRACE_DAYS) {
        keep_checking(id);
        return true;
    }
    tell(L"JG-ActPilot needs the internet",
         L"It checks that this copy is approved, and hasn't been able to for " + std::to_wstring(JG_ACCESS_GRACE_DAYS) +
             L" days. Connect to the internet and start it again.");
    return false;
}
