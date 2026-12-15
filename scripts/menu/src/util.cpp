#include "util.h"

#include <cmath>
#include <cstdio>
#include <ctime>
#include <thread>

// ---------------------------------------------------------------- text

string to_utf8(const wstring& w) {
    if (w.empty()) return {};
    int size = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    string out(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), size, nullptr, nullptr);
    return out;
}

wstring from_utf8(const string& s) {
    if (s.empty()) return {};
    int size = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    wstring out(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), size);
    return out;
}

wstring trim(const wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

wstring lower(wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), (DWORD)s.size());
    return s;
}

bool starts_with(const wstring& s, const wstring& prefix) { return s.compare(0, prefix.size(), prefix) == 0; }
bool ends_with(const wstring& s, const wstring& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::vector<wstring> split_lines(const wstring& s) {
    std::vector<wstring> lines;
    wstring line;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r' || s[i] == L'\n') {
            lines.push_back(line);
            line.clear();
            if (s[i] == L'\r' && i + 1 < s.size() && s[i + 1] == L'\n') ++i;
        } else {
            line += s[i];
        }
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

wstring base64_encode(const string& bytes) {
    wstring out;
    size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
        unsigned v = (unsigned char)bytes[i] << 16 | (unsigned char)bytes[i + 1] << 8 | (unsigned char)bytes[i + 2];
        for (int k = 3; k >= 0; --k) out += (wchar_t)B64[(v >> (6 * k)) & 63];
    }
    if (i < bytes.size()) {
        unsigned v = (unsigned char)bytes[i] << 16 | (i + 1 < bytes.size() ? (unsigned char)bytes[i + 1] << 8 : 0);
        out += (wchar_t)B64[(v >> 18) & 63];
        out += (wchar_t)B64[(v >> 12) & 63];
        out += i + 1 < bytes.size() ? (wchar_t)B64[(v >> 6) & 63] : L'=';
        out += L'=';
    }
    return out;
}

string base64_decode(const string& text) {
    string out;
    unsigned v = 0;
    int bits = 0;
    for (char c : text) {
        const char* at = strchr(B64, c);
        if (!c || !at) continue;  // '=', spaces
        v = v << 6 | (unsigned)(at - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += (char)((v >> bits) & 0xFF);
        }
    }
    return out;
}

wstring now_text(const wchar_t* format) {
    time_t now = time(nullptr);
    tm local{};
    localtime_s(&local, &now);
    wchar_t buffer[64];
    wcsftime(buffer, 64, format, &local);
    return buffer;
}

// ---------------------------------------------------------------- paths

static wstring parent_of(const wstring& path) {
    size_t at = path.find_last_of(L"\\/");
    return at == wstring::npos ? path : path.substr(0, at);
}

static wstring env(const wchar_t* name) {
    wchar_t buffer[2048];
    DWORD size = GetEnvironmentVariableW(name, buffer, 2048);
    return size && size < 2048 ? wstring(buffer, size) : wstring();
}

static wstring find_python(const wstring& root) {
    wstring given = env(L"RC_PYTHON");  // Set by the launcher (bin\find_python.bat).
    if (!given.empty() && file_exists(given)) return given;
    wstring local = env(L"LOCALAPPDATA");
    for (const wstring& folder : {root + L"\\python314", local + L"\\Programs\\Python\\Python314"})
        if (file_exists(folder + L"\\python.exe")) return folder + L"\\python.exe";
    wchar_t found[MAX_PATH];
    if (SearchPathW(nullptr, L"python.exe", nullptr, MAX_PATH, found, nullptr)) return found;
    return L"python.exe";
}

const Paths& paths() {
    static Paths p = [] {
        Paths p;
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        p.scripts = parent_of(parent_of(exe));  // scripts\menu\JG-SalesPilot.exe
        p.root = parent_of(p.scripts);
        // Elsewhere, such as consumer_buillds\: the nearest folder above the exe that has scripts\ASCE.
        if (!file_exists(p.scripts + L"\\ASCE\\asce_zip_lookup.py"))
            for (wstring up = parent_of(exe); !up.empty() && up != parent_of(up); up = parent_of(up))
                if (file_exists(up + L"\\scripts\\ASCE\\asce_zip_lookup.py")) {
                    p.root = up;
                    p.scripts = up + L"\\scripts";
                    break;
                }
        p.leads = p.root + L"\\leads.csv";
        p.calls = p.root + L"\\calls.csv";  // Written by rc_calls.py, one row per call; counted on the Stats tab.
        p.logs = p.root + L"\\logs";
        p.python = find_python(p.root);
        p.act = p.scripts + L"\\ACT\\act.exe";
        p.asce = p.scripts + L"\\ASCE\\asce_zip_lookup.py";
        wstring local = env(L"LOCALAPPDATA");
        if (local.empty()) local = env(L"USERPROFILE") + L"\\AppData\\Local";
        p.app_data = local + L"\\RC Menu";
        p.settings = p.app_data + L"\\settings.json";
        p.live = p.app_data + L"\\live_lead.json";
        p.quote_thumb = p.app_data + L"\\quote_thumb.png";
        return p;
    }();
    return p;
}

bool file_exists(const wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool read_file(const wstring& path, string& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    GetFileSizeEx(f, &size);
    out.assign((size_t)size.QuadPart, '\0');
    DWORD got = 0;
    bool ok = !size.QuadPart || (ReadFile(f, out.data(), (DWORD)size.QuadPart, &got, nullptr) && got == size.QuadPart);
    CloseHandle(f);
    return ok;
}

bool write_file_replace(const wstring& path, const string& data) {
    CreateDirectoryW(parent_of(path).c_str(), nullptr);
    wstring temporary = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE f = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &wrote, nullptr) && wrote == data.size();
    CloseHandle(f);
    if (ok) ok = MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(temporary.c_str());
    return ok;
}

bool file_stamp(const wstring& path, unsigned long long& stamp, unsigned long long* size) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
    stamp = (unsigned long long)data.ftLastWriteTime.dwHighDateTime << 32 | data.ftLastWriteTime.dwLowDateTime;
    if (size) *size = (unsigned long long)data.nFileSizeHigh << 32 | data.nFileSizeLow;
    return true;
}

// ---------------------------------------------------------------- JSON

const Json* Json::get(const wstring& key) const {
    for (auto& field : fields)
        if (field.first == key) return &field.second;
    return nullptr;
}

namespace {
struct Reader {
    const string& t;
    size_t i = 0;
    void space() { while (i < t.size() && strchr(" \t\r\n", t[i])) ++i; }
    bool literal(const char* word) {
        size_t n = strlen(word);
        if (t.compare(i, n, word) != 0) return false;
        i += n;
        return true;
    }
    bool text(wstring& out) {
        if (i >= t.size() || t[i] != '"') return false;
        ++i;
        string raw;
        while (i < t.size() && t[i] != '"') {
            if (t[i] != '\\') { raw += t[i++]; continue; }
            if (++i >= t.size()) return false;
            char c = t[i++];
            switch (c) {
                case 'n': raw += '\n'; break;
                case 't': raw += '\t'; break;
                case 'r': raw += '\r'; break;
                case 'b': raw += '\b'; break;
                case 'f': raw += '\f'; break;
                case 'u': {
                    if (i + 4 > t.size()) return false;
                    unsigned code = strtoul(t.substr(i, 4).c_str(), nullptr, 16);
                    i += 4;
                    if (code >= 0xD800 && code < 0xDC00 && t.compare(i, 2, "\\u") == 0) {
                        unsigned low = strtoul(t.substr(i + 2, 4).c_str(), nullptr, 16);
                        i += 6;
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    }
                    wstring w;
                    if (code >= 0x10000) {
                        w += (wchar_t)(0xD800 + ((code - 0x10000) >> 10));
                        w += (wchar_t)(0xDC00 + ((code - 0x10000) & 0x3FF));
                    } else {
                        w += (wchar_t)code;
                    }
                    raw += to_utf8(w);
                    break;
                }
                default: raw += c;
            }
        }
        if (i >= t.size()) return false;
        ++i;
        out = from_utf8(raw);
        return true;
    }
    bool value(Json& out) {
        space();
        if (i >= t.size()) return false;
        char c = t[i];
        if (c == '{') {
            out.kind = Json::Object;
            ++i;
            space();
            if (i < t.size() && t[i] == '}') { ++i; return true; }
            while (true) {
                space();
                wstring key;
                if (!text(key)) return false;
                space();
                if (i >= t.size() || t[i++] != ':') return false;
                Json item;
                if (!value(item)) return false;
                out.fields.emplace_back(key, std::move(item));
                space();
                if (i < t.size() && t[i] == ',') { ++i; continue; }
                if (i < t.size() && t[i] == '}') { ++i; return true; }
                return false;
            }
        }
        if (c == '[') {
            out.kind = Json::Array;
            ++i;
            space();
            if (i < t.size() && t[i] == ']') { ++i; return true; }
            while (true) {
                Json item;
                if (!value(item)) return false;
                out.items.push_back(std::move(item));
                space();
                if (i < t.size() && t[i] == ',') { ++i; continue; }
                if (i < t.size() && t[i] == ']') { ++i; return true; }
                return false;
            }
        }
        if (c == '"') { out.kind = Json::String; return text(out.s); }
        if (literal("true")) { out.kind = Json::Bool; out.b = true; return true; }
        if (literal("false")) { out.kind = Json::Bool; return true; }
        if (literal("null")) { out.kind = Json::Null; return true; }
        char* end = nullptr;
        out.n = strtod(t.c_str() + i, &end);
        if (end == t.c_str() + i) return false;
        out.kind = Json::Number;
        i = end - t.c_str();
        return true;
    }
};
}  // namespace

bool json_parse(const string& text, Json& out) {
    string body = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? text.substr(3) : text;  // utf-8-sig
    Reader reader{body};
    if (!reader.value(out)) return false;
    reader.space();
    return reader.i == body.size();
}

string json_quote(const wstring& s) {
    string out = "\"";
    char buffer[8];
    for (wchar_t c : s) {
        switch (c) {
            case L'"': out += "\\\""; break;
            case L'\\': out += "\\\\"; break;
            case L'\n': out += "\\n"; break;
            case L'\r': out += "\\r"; break;
            case L'\t': out += "\\t"; break;
            case L'\b': out += "\\b"; break;
            case L'\f': out += "\\f"; break;
            default:
                if (c < 0x20 || c > 0x7E) {
                    sprintf_s(buffer, "\\u%04x", (unsigned)c);
                    out += buffer;
                } else {
                    out += (char)c;
                }
        }
    }
    return out + "\"";
}

string json_write(const Json& v) {
    switch (v.kind) {
        case Json::Null: return "null";
        case Json::Bool: return v.b ? "true" : "false";
        case Json::Number: {
            if (std::floor(v.n) == v.n && std::fabs(v.n) < 1e15) return std::to_string((long long)v.n);
            char buffer[32];
            sprintf_s(buffer, "%.17g", v.n);
            return buffer;
        }
        case Json::String: return json_quote(v.s);
        case Json::Array: {
            string out = "[";
            for (size_t k = 0; k < v.items.size(); ++k) out += (k ? ", " : "") + json_write(v.items[k]);
            return out + "]";
        }
        case Json::Object: {
            string out = "{";
            for (size_t k = 0; k < v.fields.size(); ++k)
                out += (k ? ", " : "") + json_quote(v.fields[k].first) + ": " + json_write(v.fields[k].second);
            return out + "}";
        }
    }
    return "null";
}

// ---------------------------------------------------------------- settings

const int COUNTDOWN_LOW = 1, COUNTDOWN_HIGH = 30;
static const char* FLAGS[] = {"hide_terminals", "auto_detect_always_on", "mic_drops_voicemail", "text_after_voicemail",
                              "skip_canada", "use_edge", "logging", "safe_mode", "dial_sync_building", "dial_auto_text",
                              "dial_first_recycles", "dial_first_recycles_d"};

bool* Settings::flag(const string& key) {
    if (key == "hide_terminals") return &hide_terminals;
    if (key == "auto_detect_always_on") return &auto_detect_always_on;
    if (key == "mic_drops_voicemail") return &mic_drops_voicemail;
    if (key == "text_after_voicemail") return &text_after_voicemail;
    if (key == "skip_canada") return &skip_canada;
    if (key == "use_edge") return &use_edge;
    if (key == "logging") return &logging;
    if (key == "safe_mode") return &safe_mode;
    if (key == "dial_sync_building") return &dial_sync_building;
    if (key == "dial_auto_text") return &dial_auto_text;
    if (key == "dial_first_recycles") return &dial_first_recycles;
    if (key == "dial_first_recycles_d") return &dial_first_recycles_d;
    return nullptr;
}

static Json read_settings_json() {
    string text;
    Json data;
    if (!read_file(paths().settings, text) || !json_parse(text, data) || data.kind != Json::Object) data = Json{Json::Object};
    return data;
}

Settings load_settings() {
    Settings settings;
    Json data = read_settings_json();
    for (const char* key : FLAGS) {
        const Json* value = data.get(from_utf8(key));
        if (value && value->kind == Json::Bool) *settings.flag(key) = value->b;
    }
    const Json* countdown = data.get(L"countdown_seconds");
    if (countdown && countdown->kind == Json::Number && std::floor(countdown->n) == countdown->n &&
        countdown->n >= COUNTDOWN_LOW && countdown->n <= COUNTDOWN_HIGH)
        settings.countdown_seconds = (int)countdown->n;
    const Json* trigger = data.get(L"dial_text_trigger");
    if (trigger && trigger->kind == Json::Number && (trigger->n == 0 || trigger->n == 1 || trigger->n == 2))
        settings.dial_text_trigger = (int)trigger->n;
    const Json* chosen = data.get(L"dial_text_template");
    if (chosen && chosen->is_string()) settings.dial_text_template = chosen->s;
    for (auto [key, value] : {std::pair<const wchar_t*, wstring*>{L"quote_template", &settings.quote_template},
                              {L"quote_folder", &settings.quote_folder},
                              {L"leads_file", &settings.leads_file}}) {
        const Json* path = data.get(key);
        if (path && path->is_string()) *value = path->s;
    }
    return settings;
}

bool save_settings(const Settings& settings) {
    Json data = read_settings_json();
    auto put = [&](const wstring& key, Json value) {
        for (auto& field : data.fields)
            if (field.first == key) { field.second = value; return; }
        data.fields.emplace_back(key, value);
    };
    Settings copy = settings;
    for (const char* key : FLAGS) {
        Json value{Json::Bool};
        value.b = *copy.flag(key);
        put(from_utf8(key), value);
    }
    Json countdown{Json::Number};
    countdown.n = settings.countdown_seconds;
    put(L"countdown_seconds", countdown);
    Json trigger{Json::Number};
    trigger.n = settings.dial_text_trigger;
    put(L"dial_text_trigger", trigger);
    Json chosen{Json::String};
    chosen.s = settings.dial_text_template;
    put(L"dial_text_template", chosen);
    for (auto [key, value] : {std::pair<const wchar_t*, wstring>{L"quote_template", settings.quote_template},
                              {L"quote_folder", settings.quote_folder},
                              {L"leads_file", settings.leads_file}}) {
        Json path{Json::String};
        path.s = value;
        put(key, path);
    }
    return write_file_replace(paths().settings, json_write(data));
}

// ---------------------------------------------------------------- log

void log_line(const wstring& source, const wstring& text) {
    if (!load_settings().logging || trim(text).empty()) return;
    CreateDirectoryW(paths().logs.c_str(), nullptr);
    wstring file = paths().logs + L"\\rc_menu_" + now_text(L"%Y-%m-%d") + L".txt";
    wstring body = text;
    while (!body.empty() && iswspace(body.back())) body.pop_back();
    string line = to_utf8(now_text(L"%H:%M:%S") + L"  [" + source + L"] " + body + L"\n");
    HANDLE f = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wrote;
    WriteFile(f, line.data(), (DWORD)line.size(), &wrote, nullptr);
    CloseHandle(f);
}

// ---------------------------------------------------------------- processes

wstring quote_arg(const wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\"") == wstring::npos) return arg;
    wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') { ++slashes; continue; }
        if (c == L'"') out.append(slashes * 2 + 1, L'\\');
        else out.append(slashes, L'\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, L'\\');
    return out + L"\"";
}

wstring command_line(const std::vector<wstring>& args) {
    wstring out;
    for (auto& arg : args) out += (out.empty() ? L"" : L" ") + quote_arg(arg);
    return out;
}

std::vector<wstring> python_command(const wstring& script, const std::vector<wstring>& args) {
    std::vector<wstring> command{paths().python, L"-B", L"-X", L"utf8", L"-u", script};
    command.insert(command.end(), args.begin(), args.end());
    return command;
}

bool Process::running() const { return process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT; }

void Process::close_input() {
    if (in) { CloseHandle(in); in = nullptr; }
}

void Process::kill_tree() const {
    wstring command = L"taskkill.exe /PID " + std::to_wstring(pid) + L" /T /F";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
}

std::shared_ptr<Process> start_process(const std::vector<wstring>& args, DWORD flags, bool capture, bool input,
                                       wstring& error) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE out_read = nullptr, out_write = nullptr, in_read = nullptr, in_write = nullptr;
    if (capture) {
        CreatePipe(&out_read, &out_write, &inherit, 0);
        SetHandleInformation(out_read, HANDLE_FLAG_INHERIT, 0);
    }
    if (input) {
        CreatePipe(&in_read, &in_write, &inherit, 0);
        SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
    }
    STARTUPINFOW si{sizeof si};
    HANDLE nul = nullptr;
    if (capture || input) {
        nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = input ? in_read : nul;
        si.hStdOutput = capture ? out_write : nul;
        si.hStdError = capture ? out_write : nul;
    }
    PROCESS_INFORMATION pi{};
    wstring line = command_line(args);
    BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, capture || input, flags | CREATE_UNICODE_ENVIRONMENT,
                             nullptr, paths().root.c_str(), &si, &pi);  // Where the Python menu ran them.
    DWORD code = GetLastError();
    if (out_write) CloseHandle(out_write);
    if (in_read) CloseHandle(in_read);
    if (nul) CloseHandle(nul);
    if (!ok) {
        if (out_read) CloseHandle(out_read);
        if (in_write) CloseHandle(in_write);
        wchar_t* text = nullptr;
        FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                       code, 0, (LPWSTR)&text, 0, nullptr);
        error = text ? trim(text) : L"error " + std::to_wstring(code);
        if (text) LocalFree(text);
        return nullptr;
    }
    CloseHandle(pi.hThread);
    auto process = std::make_shared<Process>();
    process->process = pi.hProcess;
    process->pid = pi.dwProcessId;
    process->out = out_read;
    process->in = in_write;
    return process;
}

DWORD read_lines(Process& process, const std::function<void(const wstring&)>& line) {
    string pending;
    char buffer[4096];
    DWORD got = 0;
    while (process.out && ReadFile(process.out, buffer, sizeof buffer, &got, nullptr) && got) {
        pending.append(buffer, got);
        size_t at;
        while ((at = pending.find('\n')) != string::npos) {
            string text = pending.substr(0, at);
            if (!text.empty() && text.back() == '\r') text.pop_back();
            pending.erase(0, at + 1);
            line(from_utf8(text));
        }
    }
    if (!pending.empty()) line(from_utf8(pending));
    WaitForSingleObject(process.process, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(process.process, &code);
    return code;
}

bool write_input(Process& process, const string& text) {
    DWORD wrote = 0;
    return process.in && WriteFile(process.in, text.data(), (DWORD)text.size(), &wrote, nullptr) && wrote == text.size();
}

// ---------------------------------------------------------------- window thread

static HWND ui_window = nullptr;

void ui_set_window(HWND window) { ui_window = window; }

void ui_post(std::function<void()> work) {
    auto* posted = new std::function<void()>(std::move(work));
    if (!ui_window || !PostMessageW(ui_window, WM_APP_RUN, 0, (LPARAM)posted)) delete posted;
}

void ui_run_posted(LPARAM posted) {
    std::unique_ptr<std::function<void()>> work((std::function<void()>*)posted);
    (*work)();
}

void run_in_background(std::function<void()> work) { std::thread(std::move(work)).detach(); }
