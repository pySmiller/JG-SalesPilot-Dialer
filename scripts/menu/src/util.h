// Shared by the RC Menu sources: paths, text, a small JSON reader/writer, settings, the menu's log, running programs.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

using std::wstring;
using std::string;

// ---- text ----
string to_utf8(const wstring& w);
wstring from_utf8(const string& s);
wstring trim(const wstring& s);
wstring lower(wstring s);
bool starts_with(const wstring& s, const wstring& prefix);
bool ends_with(const wstring& s, const wstring& suffix);
std::vector<wstring> split_lines(const wstring& s);
wstring base64_encode(const string& bytes);
string base64_decode(const string& text);
wstring now_text(const wchar_t* format);  // wcsftime on the local time, such as L"%H:%M:%S".

// ---- paths ----
struct Paths {
    wstring scripts, root, leads, calls, logs, python, act, asce, app_data, settings, live, quote_thumb;
};
const Paths& paths();
bool file_exists(const wstring& path);
bool read_file(const wstring& path, string& out);
bool write_file_replace(const wstring& path, const string& data);  // Temporary file, then replace.
bool file_stamp(const wstring& path, unsigned long long& stamp, unsigned long long* size = nullptr);

// ---- JSON (enough for the settings and the customer files) ----
struct Json {
    enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
    bool b = false;
    double n = 0;
    wstring s;
    std::vector<Json> items;
    std::vector<std::pair<wstring, Json>> fields;  // In file order.
    const Json* get(const wstring& key) const;
    bool is_string() const { return kind == String; }
};
bool json_parse(const string& text, Json& out);
string json_quote(const wstring& s);  // ASCII only, \uXXXX for the rest, like Python's json.dumps.
string json_write(const Json& value);

// ---- settings (%LOCALAPPDATA%\RC Menu\settings.json, shared with the Python scripts) ----
struct Settings {
    bool hide_terminals = false, auto_detect_always_on = true, mic_drops_voicemail = false, text_after_voicemail = true, skip_canada = false,
         use_edge = false, logging = true, safe_mode = false, dial_sync_building = false,
         dial_auto_text = false, dial_first_recycles = false, dial_first_recycles_d = false;
    int countdown_seconds = 3;
    int dial_text_trigger = 0;   // My Dialer > Text drop: 0 No answer / Voicemail, 1 No answer only, 2 Voicemail only.
    wstring dial_text_template;  // The file name chosen in data\text_templates.
    wstring quote_template, quote_folder;  // Settings > Paths; empty means act.exe's default.
    wstring leads_file;  // My Dialer > Leads: the CSV the menu reads; empty means leads.csv.
    bool* flag(const string& key);
};
extern const int COUNTDOWN_LOW, COUNTDOWN_HIGH;
Settings load_settings();
bool save_settings(const Settings& settings);  // Keeps keys this menu does not know.

// ---- the menu's log (logs\rc_menu_<date>.txt, with Settings > Enable logging on) ----
void log_line(const wstring& source, const wstring& text);

// ---- running programs ----
wstring quote_arg(const wstring& arg);
wstring command_line(const std::vector<wstring>& args);
std::vector<wstring> python_command(const wstring& script, const std::vector<wstring>& args = {});

struct Process {
    HANDLE process = nullptr, in = nullptr, out = nullptr;
    DWORD pid = 0;
    bool running() const;
    void close_input();
    void kill_tree() const;
};
// Starts args[0]. With capture, stdout and stderr come through out; with input, in is a pipe to its stdin.
std::shared_ptr<Process> start_process(const std::vector<wstring>& args, DWORD flags, bool capture, bool input,
                                       wstring& error);
// Reads the process's output a line at a time (on the calling thread), then returns its exit code.
DWORD read_lines(Process& process, const std::function<void(const wstring&)>& line);
bool write_input(Process& process, const string& text);

// ---- running code on the window's thread ----
void ui_set_window(HWND window);
void ui_post(std::function<void()> work);  // From any thread.
void ui_run_posted(LPARAM posted);         // The window procedure calls this for WM_APP_RUN.
constexpr UINT WM_APP_RUN = WM_APP + 1;
void run_in_background(std::function<void()> work);
