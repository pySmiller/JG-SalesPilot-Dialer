// JG-SalesPilot: lead tools and the RingCentral controls that run the rc_*.py scripts.
// The always-running work (auto-detect, Skip Canadian leads, Go active status, countdown) is rc_background.py,
// which this window starts and talks to one line at a time.
#include "leads.h"
#include "dialer.h"
#include "native.h"
#include "update.h"
#include "access.h"

#include <commctrl.h>
#include <objidl.h>
#include <algorithm>
using std::max;
using std::min;
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#pragma comment(lib, "ole32.lib")
#include <windowsx.h>

#include <algorithm>
#include <array>
#include <mutex>
#include <atomic>
#include <cmath>
#include <ctime>
#include <deque>
#include <optional>
#include <set>
#include <thread>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' " \
                        "processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

// ================================================================ actions (the buttons that run a script)

struct Action {
    const wchar_t* key;
    const wchar_t* title;
    const wchar_t* description;
    const wchar_t* script;  // In the scripts folder; null for Auto-detect, which rc_background.py runs.
    std::vector<wstring> args;
};

static std::vector<Action> ACTIONS = {
    {L"auto", L"Auto-detect leads", L"Scan for new leads every second.", nullptr, {}},
    {L"active", L"Go active", L"Open Agent, start working, choose Recycled, go Available and open Dialing.",
     L"rc_go_active.py", {L"--live"}},
    {L"voicemail", L"Drop voicemail",
     L"Drop the voicemail, choose Left Voicemail, Submit, send the email, stop dialing, send the clearance text, save "
     L"the contact, then start dialing again.",
     L"rc_drop_voicemail.py", {L"--live"}},
    {L"forcedrop", L"Force drop",
     L"End the current call now, even while Hang up is grayed out. Nothing else: no form, email, text or dialing.",
     L"rc_force_hangup.py", {L"--live"}},
    {L"dial", L"Start dialing", L"Click Start dialing in RingCentral, with the countdown from Settings.",
     L"rc_start_dialing.py", {L"--live", L"--just-click"}},
};
static const wchar_t* AUTO_STOP = L"Stop auto-detect";
static const double ESCAPE_SECONDS = 0.5;  // Two Escape presses this close together end everything.

static int action_index(const wstring& key) {
    for (size_t k = 0; k < ACTIONS.size(); ++k)
        if (key == ACTIONS[k].key) return (int)k;
    return -1;
}

// ================================================================ controls and layout

enum : int {
    ID_ACTION = 100,  // + action index
    ID_NOTES = 200, ID_RELOAD, ID_QUIT, ID_APPLY, ID_DESKTOP, ID_EDGE, ID_COUNTDOWN,
    ID_CUSTOMER, ID_CUSTOMER_LIST, ID_ASCE_QUERY, ID_ASCE_SEARCH, ID_M_MODEL, ID_CC, ID_CARPORT, ID_FUTURE, ID_SEND_PICS, ID_QUOTE, ID_TABS,
    ID_FLAG = 300,  // + flag index
    ID_SIZE = 320,  // + size index
    ID_MY_DIAL = 350, ID_DIAL_NEXT, ID_DIAL_OUTCOME, ID_DIAL_SAVE, ID_DIAL_NOTES, ID_DIAL_BUILDING, ID_DIAL_DATE, ID_DIAL_TIME,
    ID_DIAL_SORT, ID_DIAL_SYNC_BUILDING, ID_DIAL_AUTONEXT, ID_DIAL_TEMPLATE, ID_DIAL_SEND_TEXT, ID_DIAL_AUTO_TEXT, ID_DIAL_TRIGGER, ID_DIAL_TEST_MODE, ID_DIAL_FIRST_RECYCLES, ID_DIAL_FIRST_RECYCLES_D, ID_DIAL_LEADS_FILE,
    ID_DIAL_OUTCOME_BUTTON = 380,  // + DialOutcome
    ID_PATH_EDIT = 400, ID_PATH_BROWSE = 410, ID_PATH_DEFAULT = 420, ID_PATHS_SAVE = 430,  // + path index
    TIMER_HEADSET = 1, TIMER_REFRESH = 2, TIMER_BACKGROUND = 3, TIMER_STATUS = 4,
};

static const char* FLAG_KEYS[] = {"hide_terminals", "auto_detect_always_on", "mic_drops_voicemail", "text_after_voicemail",
                                  "skip_canada", "logging", "safe_mode"};
static const wchar_t* FLAG_LABELS[] = {L"Hide terminals", L"Keep Auto-detect leads on", L"Headset or Ctrl+Shift+Alt drops voicemail",
                                       L"Send text after voicemail drop", L"Skip Canadian leads", L"Enable logging", L"Safe mode"};
static const int FLAG_COUNT = (int)(sizeof(FLAG_KEYS) / sizeof(FLAG_KEYS[0]));
// The consumer build (consumer_buillds\build.ps1 defines JG_BUILDING_ONLY): only the Building tab's customer and
// ZIP / ASCE lookup, and the ACT sizes with M Model, CC and Carport (prices and the quote picture). No RingCentral, texting,
// Send pics, Future (Vault), headset, background watcher or other tabs.
// JG-ActPilot (branch\build.ps1 defines JG_ACTPILOT): the same Building page only, under its own name, with no
// GitHub update check (the releases there are JG-SalesPilot's).
#ifdef JG_ACTPILOT
#ifndef JG_BUILDING_ONLY
#define JG_BUILDING_ONLY
#endif
#define JG_APP_TITLE L"JG-ActPilot"
#define JG_APP_VERSION JG_ACTPILOT_VERSION  // update.h
static const wchar_t WINDOW_CLASS[] = L"JGActPilot", SINGLE_MUTEX[] = L"JG-ActPilot";
static const bool ACTPILOT = true;
#elif defined(JG_BUILDING_ONLY)
#define JG_APP_TITLE L"JG-SalesPilot"
#define JG_APP_VERSION JG_CONSUMER_VERSION  // update.h
static const wchar_t WINDOW_CLASS[] = L"JGBuilding", SINGLE_MUTEX[] = L"JG-SalesPilot Building";
static const bool ACTPILOT = false;
#else
#define JG_APP_TITLE L"JG-SalesPilot"
#ifdef JG_DIALER
#define JG_APP_VERSION JG_DIALER_VERSION  // update.h
#else
#define JG_APP_VERSION L"1.0.0"
#endif
static const wchar_t WINDOW_CLASS[] = L"RCMenu", SINGLE_MUTEX[] = L"RC Menu (rc_menu.exe)";
static const bool ACTPILOT = false;
#endif
#ifdef JG_BUILDING_ONLY
static const bool BUILDING_ONLY = true;
#else
static const bool BUILDING_ONLY = false;
#endif
static const wchar_t APP_NAME[] = JG_APP_TITLE L" v" JG_APP_VERSION;  // Window title
static const int BUILDING_TAB = BUILDING_ONLY ? 0 : 1;
static const wchar_t APP_TITLE[] = JG_APP_TITLE, *APP_VERSION = L"v" JG_APP_VERSION;  // The heading at the top, and beside it
static const int TABS_TOP = 50, PAGE_W = 466, PAGE_PAD = 10, MARGIN = 14;  // The window fits the tab that shows.
static void relayout();
static const wchar_t* SIZE_NAMES[] = {L"Width", L"Length", L"Height"};
static const COLORREF GRAY = RGB(0x77, 0x7f, 0x8c), BLUE = RGB(0x1e, 0x40, 0xaf), FACE = RGB(0xf0, 0xf0, 0xf0);

struct Fonts { HFONT normal, bold, button, title, lead_name; };
struct StatusLine { HWND dot = nullptr, text = nullptr; bool ok = false; wstring detail; };  // JG-ActPilot's status row

struct App {
    HINSTANCE instance;
    HWND window = nullptr, tabs = nullptr;
    std::vector<HWND> pages;
    int dpi = 96;
    Fonts fonts{};
    HBRUSH brush = nullptr;
    std::set<HWND> gray_labels;
    int S(int px) const { return MulDiv(px, dpi, 96); }

    // Main
    std::map<wstring, HWND> buttons, captions;
    std::map<wstring, wstring> messages;
    HWND notes_button = nullptr;
    HWND debugger = nullptr, reload_button = nullptr;

    struct Running {
        std::shared_ptr<Process> process;
        bool captured = false, ended = false;
        DWORD code = 0;
    };
    std::map<wstring, Running> running;

    // Settings
    Settings settings, pending;
    HWND desktop_radio = nullptr, edge_radio = nullptr, countdown_edit = nullptr, settings_message = nullptr;
    HWND apply_button = nullptr, canada_status = nullptr;
    HWND path_edits[2]{}, paths_message = nullptr;  // Settings > Paths
    HWND flag_buttons[7]{};

    // Background (rc_background.py)
    std::shared_ptr<Process> background;
    std::atomic<int> background_generation{0};
    bool auto_running = false, agent_active = false, closing = false;

    // Leads
    std::vector<Lead> records;
    unsigned long long leads_stamp = 0, leads_size = 0;
    bool leads_seen = false;
    bool leads_readable = false;

    // My Dialer
    int dial_tab = -1;
    HWND dial_counts = nullptr, dial_schedule = nullptr, dial_name = nullptr, dial_details = nullptr, dial_last = nullptr;
    HWND dial_contact_line = nullptr, dial_sort_button = nullptr, dial_sync_building = nullptr;
    HWND dial_autonext = nullptr;
    HWND dial_template = nullptr, dial_send_text = nullptr, dial_test_check = nullptr, dial_auto_text = nullptr, dial_trigger = nullptr, dial_trigger_label = nullptr;
    std::vector<wstring> dial_template_files;  // File names in data\text_templates, in the order the list shows them.
    std::shared_ptr<Process> text_send;        // rc_dialer_text.py, while a Text drop is being sent.
    HWND dial_first_recycles = nullptr, dial_first_recycles_d = nullptr;
    HWND dial_leads_button = nullptr;  // Shows the leads CSV's name; picks another.
    bool dial_test_mode = false;                // Test customer: the lead in leads.csv with data\test_live_customer.json's number.
    std::optional<DialLead> dial_test_lead;
    std::set<wstring> dial_texts_sent;         // number|template sent this session, so the same text is not sent twice.
    HWND dial_open = nullptr, dial_next = nullptr, dial_notes = nullptr, dial_building = nullptr;
    HWND dial_outcomes[(int)DialOutcome::DoNotCall + 1] = {};  // One push-like radio button per outcome.
    HWND dial_date_label = nullptr, dial_date = nullptr, dial_time = nullptr, dial_save = nullptr, dial_message = nullptr;
    DialHistory dial_history;
    bool dial_history_ok = false;
    std::shared_ptr<Process> phone_call;
    bool dial_auto_next = false;
    std::set<wstring> dial_auto_attempted;
    std::vector<DialLead> dial_queue;
    wstring dial_selected;
    long long dial_next_due = 0;
    struct ContactCount {
        long long calls = 0, texts = 0, call_attempts = 0, text_attempts = 0;
        long long score() const { return 3 * calls + 2 * texts; }  // Half-point units.
    };
    std::map<wstring, ContactCount> dial_contacts;
    bool least_contacted = true, dial_contacts_loaded = false, dial_contacts_reading = false;
    long long dial_contacts_due = 0;
    wstring dial_activity_warning;

    // Stats
    HWND stats_count = nullptr, stats_answered = nullptr, stats_no_answer = nullptr, stats_other = nullptr, stats_last = nullptr, stats_note = nullptr;
    unsigned long long calls_stamp = 0, calls_size = 0;
    wstring calls_day;
    std::optional<Lead> latest;
    wstring latest_text = L"No leads added yet.";
    unsigned long long live_stamp = 0;
    HWND notes_window = nullptr;

    // Building
    HWND customer_edit = nullptr, customer_details = nullptr, customer_list = nullptr, asce_edit = nullptr;
    HWND asce_button = nullptr, asce_message = nullptr, act_message = nullptr, text_message = nullptr, send_button = nullptr;
    HWND vault_message = nullptr;  // JG-ActPilot: the Vault (Edge, debug port 9230) connection line.
    StatusLine status[4];          // JG-ActPilot, top right: Vault, M Model, CC, Carport (check_status).
    HFONT dot_font = nullptr;      // The status row's dots.
    HWND status_tips = nullptr;    // Their hover text.
    bool vault_checking = false, act_checking = false;
    bool vault_customers_loaded = false;  // JG-ActPilot: the customer list was loaded from Vault this run.
    bool filling_customer = false;        // show_customer is setting the Customer box: not typing.
    HWND quote_view = nullptr, asce_values[3]{}, size_edits[3]{}, act_buttons[3]{}, future_button = nullptr, price_labels[3][2]{};
    std::vector<Lead> customer_matches;
    std::optional<Lead> current_customer;
    wstring asce_running;  // The search under way ("" for none).
    bool asce_busy = false;
    std::vector<std::function<void(bool)>> asce_waiting;
    std::optional<std::array<wstring, 3>> asce_done;  // query, wind, snow
    std::optional<wstring> asce_next;
    wstring quote_picture, send_conversation;
    HBITMAP quote_bitmap = nullptr;
    int building_bottom = 0, quote_height = 0;
    std::vector<int> page_heights;
    HWND title = nullptr, separator = nullptr, quit_button = nullptr;

    // Headset
    Headset headset;
    bool headset_ok = false;
};
static App app;

static wstring text_of(HWND control) {
    int length = GetWindowTextLengthW(control);
    wstring text(length, L'\0');
    if (length) GetWindowTextW(control, text.data(), length + 1);
    return text;
}

static void set_text(HWND control, const wstring& text) {
    if (control && text_of(control) != text) SetWindowTextW(control, text.c_str());
}

static void enable(HWND control, bool on) {
    if (control) EnableWindow(control, on);
}

static HWND make(HWND parent, const wchar_t* cls, const wstring& text, DWORD style, int x, int y, int w, int h, int id,
                 HFONT font, DWORD ex = 0) {
    HWND control = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, app.S(x), app.S(y), app.S(w),
                                   app.S(h), parent, (HMENU)(INT_PTR)id, app.instance, nullptr);
    SendMessageW(control, WM_SETFONT, (WPARAM)font, TRUE);
    return control;
}

static HWND label(HWND parent, const wstring& text, int x, int y, int w, int h, bool gray = false, bool bold = false,
                  DWORD align = SS_LEFT) {
    HWND control = make(parent, L"STATIC", text, align | SS_NOPREFIX, x, y, w, h, -1, bold ? app.fonts.bold : app.fonts.normal);
    if (gray) app.gray_labels.insert(control);
    return control;
}

static HWND button(HWND parent, const wstring& text, int x, int y, int w, int h, int id, bool big = true) {
    return make(parent, L"BUTTON", text, BS_PUSHBUTTON | WS_TABSTOP, x, y, w, h, id, big ? app.fonts.button : app.fonts.normal);
}

static HWND edit(HWND parent, int x, int y, int w, int h, int id, DWORD style = 0) {
    return make(parent, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP | style, x, y, w, h, id, app.fonts.normal, WS_EX_CLIENTEDGE);
}

static void show(HWND control, bool on) { ShowWindow(control, on ? SW_SHOW : SW_HIDE); }

// ================================================================ forward declarations

static void launch(const wstring& key);
static void set_auto(bool on);
static void send_background(const string& line);
static void refresh_status();
static void show_customer(const Lead& row, bool lookup = true);
static void auto_search_asce();
static bool search_asce(std::function<void(bool)> then = nullptr, std::optional<wstring> query = std::nullopt);
static void hide_customers();
static void open_note();
enum class DialSelection { Keep, Next, First, Untried };
static void refresh_dialer(DialSelection selection = DialSelection::Keep);
static void rebuild_dial_queue();
static bool auto_text_for(DialOutcome outcome);
static bool dial_send_text(const wstring& number, const wstring& name, const wstring& before = L"", bool test = false);

// ================================================================ messages under the buttons

static void set_message(const wstring& key, const wstring& text) {
    app.messages[key] = text;
    if (key == L"auto") {
        // Under Auto-detect: the latest lead, and what auto-detect waits for or why it stopped.
        wstring shown = app.latest_text;
        for (const wchar_t* start : {L"Waiting for ", L"Cannot write ", L"Could not start ", L"Action failed ", L"Stopped:"})
            if (starts_with(text, start)) shown += L"\n" + text;
        set_text(app.captions[key], shown);
    } else {
        set_text(app.captions[key], text);
    }
}

// What a running script's output line shows under its button (as ui/actions.py read_updates did), or "".
static wstring update_for(const wstring& key, const wstring& line) {
    wstring message;
    if (key == L"forcedrop" && (starts_with(line, L"Waiting for RingCX") || starts_with(line, L"RingCX has the call") ||
                                     starts_with(line, L"RingCX still has no call") || starts_with(line, L"Not ended yet") ||
                                     ends_with(line, L": tried")))
        message = line;
    else if (key == L"forcedrop" && starts_with(line, L"Done.")) {
        wstring done = line;
        size_t at = done.find(L" Choose a disposition as usual.");
        if (at != wstring::npos) done.erase(at, 31);
        message = done + L" Choose a disposition when ready.";
    } else if (key == L"voicemail") {
        static const wchar_t* STEPS[] = {L"Waiting for the call to connect...", L"Connected", L"Voicemail clicked", L"Call ended",
                                         L"Submit clicked", L"Stop dialing clicked", L"Dialing was not running", L"Email sent",
                                         L"Text page open", L"Text opened", L"Text sent", L"Contact saved",
                                         L"No Add contact button (already a contact?), contact not added", L"Back on Agent",
                                         L"Start dialing clicked", L"Dialing already started"};
        for (const wchar_t* step : STEPS)
            if (line == step) message = line;
        if (starts_with(line, L"Done.")) message = L"Voicemail dropped, email sent, text sent, contact checked, dialing started again.";
        if (starts_with(line, L"SAFE MODE: ")) message = line;
    } else if (key == L"active" && !line.empty()) message = line;
    else if (key == L"dial" && starts_with(line, L"clicked Start dialing")) message = L"C" + line.substr(1) + L".";
    for (const wchar_t* start : {L"Stopped:", L"Nothing added:", L"RingCentral Agent page not found",
                                 L"Could not read RingCentral", L"Leads file not found", L"Submit was clicked but",
                                 L"SAFE MODE: "})
        if (starts_with(line, start)) message = line;
    return message;
}

// ================================================================ running the buttons' scripts

static void finish_action(const wstring& key, DWORD code) {
    auto found = app.running.find(key);
    if (found == app.running.end()) return;
    bool captured = found->second.captured;
    app.running.erase(found);
    const Action& action = ACTIONS[action_index(key)];
    log_line(action.title, L"--- finished (exit code " + std::to_wstring(code) + L")");
    if (captured) {
        wstring current = app.messages[key];
        if (code && current == L"Running...") set_message(key, L"Action failed (exit code " + std::to_wstring(code) + L").");
        else if (!code && current == L"Running...") set_message(key, L"Finished.");
    }
    set_text(app.buttons[key], action.title);
    enable(app.buttons[key], true);
}

static void launch(const wstring& key) {
    if (key == L"auto") {
        if (app.auto_running && app.settings.auto_detect_always_on) {
            // Keep Auto-detect leads on is turned off too, or it would only start again.
            app.settings.auto_detect_always_on = app.pending.auto_detect_always_on = false;
            save_settings(app.settings);
            InvalidateRect(app.flag_buttons[1], nullptr, TRUE);
        }
        set_auto(!app.auto_running);
        return;
    }
    if (app.running.count(key)) return;  // Its button is grayed out while it runs.
    // These work on the same call, so only one at a time, headset button included.
    if ((key == L"voicemail" || key == L"forcedrop") && (app.running.count(L"voicemail") || app.running.count(L"forcedrop"))) {
        set_message(key, L"Wait for the other one to finish.");
        return;
    }
    const Action& action = ACTIONS[action_index(key)];
    std::vector<wstring> args = action.args;
    if (key == L"dial") args.insert(args.end(), {L"--countdown", std::to_wstring(app.settings.countdown_seconds)});
    bool terminal = !app.settings.hide_terminals;
    wstring error;
    std::shared_ptr<Process> process;
    if (terminal) {
        std::vector<wstring> run = {action.title, action.script};
        run.insert(run.end(), args.begin(), args.end());
        run.insert(run.begin(), L"--run");
        process = start_process(python_command(paths().scripts + L"\\rc_run.py", run), CREATE_NEW_CONSOLE, false, false, error);
    } else {
        process = start_process(python_command(paths().scripts + L"\\" + action.script, args), CREATE_NO_WINDOW, true, false, error);
    }
    if (!process) {
        set_message(key, L"Could not start action. " + error);
        return;
    }
    app.running[key] = {process, !terminal};
    enable(app.buttons[key], false);
    log_line(action.title, L"--- started");
    if (terminal) {
        set_message(key, action.description);
        run_in_background([key, process] {
            WaitForSingleObject(process->process, INFINITE);
            DWORD code = 0;
            GetExitCodeProcess(process->process, &code);
            ui_post([key, code] { finish_action(key, code); });
        });
    } else {
        set_message(key, L"Running...");
        wstring title = action.title;
        run_in_background([key, process, title] {
            DWORD code = read_lines(*process, [&](const wstring& line) {
                log_line(title, line);
                wstring message = update_for(key, trim(line));
                if (!message.empty()) ui_post([key, message] { if (app.running.count(key)) set_message(key, message); });
            });
            ui_post([key, code] { finish_action(key, code); });
        });
    }
}

// Escape twice within half a second, whatever window is in front, ends everything: the running actions at once,
// then RC Menu. Holding the key counts as one press.
static void kill_actions() {
    for (auto& item : app.running)
        if (item.second.process && item.second.process->running()) item.second.process->kill_tree();
}

static void watch_escape() {
    bool held = GetAsyncKeyState(VK_ESCAPE) & 0x8000;
    double last = -1e9;
    while (true) {
        bool now = GetAsyncKeyState(VK_ESCAPE) & 0x8000;
        if (now && !held) {
            double at = seconds_now();
            if (at - last <= ESCAPE_SECONDS) break;
            last = at;
        }
        held = now;
        Sleep(15);
    }
    log_line(L"RC Menu", L"Escape pressed twice: ending everything");
    ui_post([] {
        kill_actions();
        DestroyWindow(app.window);
    });
    Sleep(2000);  // RC Menu closes itself. If it is stuck, end it anyway.
    ExitProcess(0);
}

// ================================================================ the background script

static void send_background(const string& line) {
    if (app.background) write_input(*app.background, line + "\n");
}

static void background_line(const wstring& line) {
    size_t space = line.find(L' ');
    wstring kind = line.substr(0, space), text = space == wstring::npos ? L"" : line.substr(space + 1);
    if (kind == L"active") {
        app.agent_active = text == L"1";
    } else if (kind == L"status") {
        set_text(app.debugger, L"Debugger: " + text);
        enable(app.reload_button, true);
    } else if (kind == L"auto") {
        if (!text.empty()) log_line(L"Auto-detect leads", text);
        if (app.auto_running && !text.empty())
            set_message(L"auto", starts_with(text, L"Waiting for ") || starts_with(text, L"Cannot write ") ? text : L"Running...");
    } else if (kind == L"canada") {
        if (!text.empty()) log_line(L"Skip Canadian leads", text);
        set_text(app.canada_status, text.empty() ? L"" : now_text(L"%H:%M:%S") + L"  " + text);
    } else if (kind == L"calls") {
        if (!text.empty()) log_line(L"Call log", text);
        set_text(app.stats_note, text.empty() ? L"" : now_text(L"%H:%M:%S") + L"  " + text);
    }
}

static void start_background() {
    if (app.background) {
        app.background->close_input();  // It stops at the end of its input.
        if (app.background->running()) app.background->kill_tree();
    }
    int generation = ++app.background_generation;
    wstring error;
    app.background = start_process(python_command(paths().scripts + L"\\rc_background.py"), CREATE_NO_WINDOW, true, true, error);
    if (!app.background) {
        set_text(app.debugger, L"Debugger: the background watcher could not start. " + error);
        return;
    }
    send_background(string("auto ") + (app.auto_running ? "1" : "0"));
    send_background(string("canada ") + (app.settings.skip_canada ? "1" : "0"));
    send_background("countdown " + std::to_string(app.settings.countdown_seconds));
    auto process = app.background;
    run_in_background([process, generation] {
        DWORD code = read_lines(*process, [](const wstring& line) { ui_post([line] { background_line(line); }); });
        ui_post([code, generation] {
            if (app.closing || generation != app.background_generation) return;  // Replaced or closing: nothing to do.
            log_line(L"RC Menu", L"background watcher ended (exit code " + std::to_wstring(code) + L"), starting it again in 5 s");
            app.agent_active = false;
            SetTimer(app.window, TIMER_BACKGROUND, 5000, nullptr);
        });
    });
}

static void refresh_status() {
    set_text(app.debugger, L"Debugger: checking...");
    enable(app.reload_button, false);
    send_background("status");
}

static void set_auto(bool on) {
    app.auto_running = on;
    if (on) file_stamp(paths().live, app.live_stamp);  // Ignore a customer left from an earlier run.
    set_text(app.buttons[L"auto"], on ? AUTO_STOP : ACTIONS[0].title);
    set_message(L"auto", on ? L"Running..." : ACTIONS[0].description);
    log_line(L"Auto-detect leads", on ? L"on" : L"off");
    send_background(string("auto ") + (on ? "1" : "0"));
}

// ================================================================ leads, notes and the live customer

// The leads CSV chosen on My Dialer (settings.json "leads_file"), or leads.csv.
static wstring chosen_leads() {
    return app.settings.leads_file.empty() ? paths().leads : app.settings.leads_file;
}

// The customer list: the chosen leads CSV, or for JG-ActPilot only the leads saved from Vault by scripts\vault\vault_leads.py.
static wstring leads_file() {
    return ACTPILOT ? paths().app_data + L"\\vault_leads.csv" : chosen_leads();
}

static void refresh_leads() {
    if (app.phone_call) return;  // Keep the selected lead on screen until its phone call ends.
    const bool was_readable = app.leads_readable;
    bool changed = false;
    unsigned long long stamp = 0, size = 0;
    if (!file_stamp(leads_file(), stamp, &size)) {
        changed = app.leads_seen;
        app.records.clear();
        app.latest.reset();
        app.latest_text = L"Leads file not found.";
        app.leads_seen = false;
        app.leads_readable = false;
    } else if (!app.leads_seen || stamp != app.leads_stamp || size != app.leads_size) {
        string data;
        std::vector<Lead> records;
        wstring error;
        app.leads_readable = read_file(leads_file(), data) && parse_leads(data, records, error);
        if (app.leads_readable) {  // Else being written: next time.
            changed = true;
            app.records = std::move(records);
            std::optional<long long> added;
            const Lead* latest = latest_lead(app.records, added);
            app.latest = latest ? std::optional<Lead>(*latest) : std::nullopt;
            app.latest_text = L"No leads added yet.";
            if (latest)
                app.latest_text = L"Last added lead · " + lead_name(*latest) + L" · " +
                                  (added ? local_stamp(*added) : L"add time unavailable");
            app.leads_stamp = stamp;
            app.leads_size = size;
            app.leads_seen = true;
        }
    }
    if (app.dial_tab >= 0 && (changed || was_readable != app.leads_readable)) rebuild_dial_queue();
    else if (app.dial_next_due && app.dial_next_due <= std::time(nullptr)) refresh_dialer();
    set_message(L"auto", app.messages[L"auto"]);
    enable(app.notes_button, app.latest.has_value());
}

static void show_live_customer(Lead customer) {
    if (trim(customer[L"zip"]).empty()) {
        // The agent page has no ZIP, so use one saved for the same person.
        wstring phone = digits(customer[L"phone"]), first = lower(trim(customer[L"first"]));
        for (const Lead& row : app.records)
            if (!phone.empty() && !trim(row.at(L"zip")).empty() && digits(row.at(L"phone")) == phone &&
                lower(trim(row.at(L"first"))) == first) {
                customer[L"zip"] = lead_zip(row);
                break;
            }
    }
    show_customer(customer);
}

// Stats: today's calls from calls.csv, read again when the file or the day changes.
static void refresh_stats() {
    if (!app.stats_count) return;
    wstring today = now_text(L"%Y-%m-%d");
    unsigned long long stamp = 0, size = 0;
    bool exists = file_stamp(paths().calls, stamp, &size);
    if (today == app.calls_day && stamp == app.calls_stamp && size == app.calls_size) return;
    string data;
    if (exists && !read_file(paths().calls, data)) return;  // Being written: next time.
    CallStats stats = count_calls(data, today);
    app.calls_day = today, app.calls_stamp = stamp, app.calls_size = size;
    set_text(app.stats_count, std::to_wstring(stats.today));
    set_text(app.stats_answered, std::to_wstring(stats.answered));
    set_text(app.stats_no_answer, std::to_wstring(stats.no_answer));
    set_text(app.stats_other, std::to_wstring(stats.today - stats.no_answer));  // Every call that was not no answer
    wstring last = L"No calls yet today.";
    if (stats.today) {
        last = L"Last call: " + stats.last_time.substr(0, 5) + L"  " + (stats.last_name.empty() ? L"(no lead read)" : stats.last_name);
        if (!stats.last_place.empty()) last += L", " + stats.last_place;
        wstring kind = stats.last_result == L"no answer" ? L"No answer" : L"Intercept / other";
        if (stats.last_answered) kind = L"Answered";
        last += L"\n" + kind + L", about " + (stats.last_seconds.empty() ? L"0" : stats.last_seconds) + L" s";
    }
    set_text(app.stats_last, last);
}

static void refresh_live_customer() {
    if (!app.auto_running || (!BUILDING_ONLY && app.settings.dial_sync_building)) return;
    unsigned long long stamp = 0;
    if (!file_stamp(paths().live, stamp) || stamp == app.live_stamp) return;
    string text;
    Json data;
    if (!read_file(paths().live, text) || !json_parse(text, data) || data.kind != Json::Object) return;  // Next time.
    app.live_stamp = stamp;
    Lead customer;
    for (const wchar_t* key : {L"first", L"last", L"phone", L"city", L"state", L"zip"}) {
        const Json* value = data.get(key);
        customer[key] = value && value->is_string() ? value->s : L"";
    }
    show_live_customer(customer);
}

// ---- the notes window

struct NotesWindow { Lead lead; HWND edit, message, save; bool saving = false; };

static LRESULT CALLBACK notes_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* notes = (NotesWindow*)GetWindowLongPtrW(window, GWLP_USERDATA);
    switch (message) {
        case WM_COMMAND:
            if (LOWORD(wparam) == IDOK && notes && !notes->saving) {
                notes->saving = true;
                enable(notes->save, false);
                set_text(notes->message, L"Saving…");
                Lead lead = notes->lead;
                wstring text = text_of(notes->edit);
                // The edit box uses \r\n; the CSV keeps \n.
                wstring plain;
                for (size_t k = 0; k < text.size(); ++k)
                    if (!(text[k] == L'\r' && k + 1 < text.size() && text[k + 1] == L'\n')) plain += text[k];
                run_in_background([window, lead, plain, file = chosen_leads()] {
                    wstring error = save_notes(file, lead, plain);
                    ui_post([window, error] {
                        if (!IsWindow(window)) return;
                        auto* notes = (NotesWindow*)GetWindowLongPtrW(window, GWLP_USERDATA);
                        notes->saving = false;
                        if (error.empty()) {
                            DestroyWindow(window);
                        } else {
                            set_text(notes->message, error);
                            enable(notes->save, true);
                        }
                    });
                });
            }
            return 0;
        case WM_CTLCOLORSTATIC:
            SetBkColor((HDC)wparam, FACE);
            return (LRESULT)app.brush;
        case WM_CLOSE:
            if (notes && notes->saving) return 0;
            DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            delete notes;
            app.notes_window = nullptr;
            return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

static void open_note_for(const Lead& lead) {
    if (app.notes_window) {
        SetForegroundWindow(app.notes_window);
        return;
    }
    auto* notes = new NotesWindow{lead};
    RECT area{0, 0, app.S(380), app.S(190)};
    AdjustWindowRectEx(&area, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME);
    RECT owner;
    GetWindowRect(app.window, &owner);
    HWND window = CreateWindowExW(WS_EX_DLGMODALFRAME, L"RCNotes", L"Add/edit notes", WS_CAPTION | WS_SYSMENU,
                                  owner.left + app.S(60), owner.top + app.S(120), area.right - area.left,
                                  area.bottom - area.top, app.window, nullptr, app.instance, nullptr);
    SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)notes);
    label(window, lead_name(notes->lead), 12, 10, 356, 18);
    notes->edit = make(window, L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_TABSTOP, 12, 32, 356,
                       100, -1, app.fonts.normal, WS_EX_CLIENTEDGE);
    wstring shown;
    for (wchar_t c : notes->lead[L"notes"]) shown += c == L'\n' ? L"\r\n" : wstring(1, c);
    SetWindowTextW(notes->edit, shown.c_str());
    notes->message = label(window, L"", 12, 136, 270, 46, true);
    notes->save = button(window, L"Save", 290, 150, 78, 30, IDOK, false);
    app.notes_window = window;
    ShowWindow(window, SW_SHOW);
    SetFocus(notes->edit);
}

static void open_note() {
    if (app.latest) open_note_for(*app.latest);
}

// ================================================================ Settings

static void settings_changed() {
    bool changed = app.pending.use_edge != app.settings.use_edge ||
                   trim(text_of(app.countdown_edit)) != std::to_wstring(app.settings.countdown_seconds);
    for (const char* key : FLAG_KEYS)
        if (*app.pending.flag(key) != *app.settings.flag(key)) changed = true;
    enable(app.apply_button, changed);
    set_text(app.settings_message, changed ? L"Not applied yet." : L"");
}

static void apply_settings() {
    wstring text = trim(text_of(app.countdown_edit));
    int seconds = 0;
    bool number = !text.empty() && text.size() <= 2 && std::all_of(text.begin(), text.end(), iswdigit);
    if (number) seconds = std::stoi(text);
    if (!number || seconds < COUNTDOWN_LOW || seconds > COUNTDOWN_HIGH) {
        set_text(app.settings_message, L"The countdown must be " + std::to_wstring(COUNTDOWN_LOW) + L" to " +
                                           std::to_wstring(COUNTDOWN_HIGH) + L" seconds. Nothing was applied.");
        return;
    }
    Settings before = app.settings, after = app.pending;
    after.countdown_seconds = seconds;
    if (!save_settings(after)) {
        set_text(app.settings_message, L"Could not save the settings.");
        return;
    }
    app.settings = app.pending = after;
    if (after.skip_canada != before.skip_canada || after.safe_mode != before.safe_mode) rebuild_dial_queue();
    if (after.auto_detect_always_on != before.auto_detect_always_on && after.auto_detect_always_on != app.auto_running)
        set_auto(after.auto_detect_always_on);
    if (after.skip_canada != before.skip_canada) send_background(string("canada ") + (after.skip_canada ? "1" : "0"));
    if (after.countdown_seconds != before.countdown_seconds) send_background("countdown " + std::to_string(seconds));
    if (after.use_edge != before.use_edge) start_background();  // Connects to the other program, and shows it.
    if (after.use_edge != before.use_edge) refresh_status();
    enable(app.apply_button, false);
    set_text(app.settings_message, L"Applied.");
}

// A Settings toggle: a circle, filled when on, drawn smoothly with GDI+.
static void draw_flag(const DRAWITEMSTRUCT& item) {
    int index = (int)item.CtlID - ID_FLAG;
    bool on = *app.pending.flag(FLAG_KEYS[index]);
    HDC dc = item.hDC;
    RECT area = item.rcItem;
    FillRect(dc, &area, app.brush);
    {
        Gdiplus::Graphics graphics(dc);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        COLORREF color = on ? BLUE : GRAY;
        Gdiplus::Color ink(255, GetRValue(color), GetGValue(color), GetBValue(color));
        float size = (float)app.S(14), top = (float)(area.bottom - area.top - app.S(14)) / 2;
        Gdiplus::Pen pen(ink, (float)app.S(15) / 10);
        graphics.DrawEllipse(&pen, 1.0f, top, size, size);
        if (on) {
            Gdiplus::SolidBrush brush(ink);
            float dot = size * 0.45f;
            graphics.FillEllipse(&brush, 1.0f + (size - dot) / 2, top + (size - dot) / 2, dot, dot);
        }
    }
    RECT text = area;
    text.left += app.S(22);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
    HGDIOBJ old = SelectObject(dc, app.fonts.normal);
    DrawTextW(dc, FLAG_LABELS[index], -1, &text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, old);
    if (item.itemState & ODS_FOCUS) {
        RECT focus = text;
        DrawTextW(dc, FLAG_LABELS[index], -1, &focus, DT_LEFT | DT_SINGLELINE | DT_CALCRECT);
        focus.top = text.top + (text.bottom - text.top - (focus.bottom - focus.top)) / 2;
        focus.bottom = focus.top + (focus.bottom - text.top);
        InflateRect(&focus, 2, 1);
        DrawFocusRect(dc, &focus);
    }
}

// ================================================================ headset

static void drop_voicemail_shortcut(const wchar_t* source, const wchar_t* what) {
    log_line(source, what);
    if (app.settings.mic_drops_voicemail && !app.running.count(L"voicemail")) launch(L"voicemail");
    // Setting off: the headset button does nothing. A second press while Drop voicemail runs does not cancel it.
}

// A call My Dialer did not place (dialed in RingCentral, or a RingCX agent call): hang it up with rc_headset_hangup.py.
// One at a time, since one press can come through as several reports.
static bool headset_hangup_running = false;

static void headset_hangup() {
    if (headset_hangup_running || app.running.count(L"voicemail") || app.running.count(L"forcedrop")) return;
    wstring error;
    auto process = start_process(python_command(paths().scripts + L"\\rc_headset_hangup.py"), CREATE_NO_WINDOW, true, false, error);
    if (!process) {
        set_text(app.dial_message, L"Headset pressed, but the hang-up could not start. " + error);
        return;
    }
    headset_hangup_running = true;
    log_line(L"Headset", L"button pressed: hanging up");
    set_text(app.dial_message, L"Headset pressed. Ending the RingCentral call…");
    run_in_background([process] {
        wstring last;
        read_lines(*process, [&](const wstring& line) {
            log_line(L"Headset", line);
            if (!trim(line).empty()) last = trim(line);
        });
        CloseHandle(process->out);
        CloseHandle(process->process);
        ui_post([last] {
            headset_hangup_running = false;
            if (!last.empty()) set_text(app.dial_message, last);
        });
    });
}

static void headset_pressed() {
    if (app.phone_call) {
        if (write_input(*app.phone_call, "hangup\n"))
            set_text(app.dial_message, L"Headset pressed. Ending the RingCentral call…");
        else
            set_text(app.dial_message, L"Could not reach the call. Check the RingCentral phone window.");
        return;
    }
    // With "Headset or Ctrl+Shift+Alt drops voicemail" on (and not on My Dialer), the button drops the voicemail, which
    // hangs up too. Otherwise it hangs up whatever RingCentral call is live.
    if (app.settings.mic_drops_voicemail && TabCtrl_GetCurSel(app.tabs) != app.dial_tab)
        drop_voicemail_shortcut(L"Headset", L"button pressed");
    else
        headset_hangup();
}

// Ctrl+Shift+Alt, whatever window is in front, works like the headset button (same setting). Windows cannot register
// a hotkey of modifiers alone, so this watches the keys: it fires when all three were held together and then let go,
// and only if no other key was pressed meanwhile, so shortcuts such as Ctrl+Shift+Alt+S do not drop a voicemail.
static bool down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

static bool other_key_down() {
    for (int vk = 0x08; vk <= 0xFE; ++vk) {
        switch (vk) {
            case VK_SHIFT: case VK_CONTROL: case VK_MENU: case VK_LSHIFT: case VK_RSHIFT:
            case VK_LCONTROL: case VK_RCONTROL: case VK_LMENU: case VK_RMENU: continue;
        }
        if (down(vk)) return true;
    }
    return down(VK_LBUTTON) || down(VK_RBUTTON) || down(VK_MBUTTON);
}

static void watch_modifier_combo() {
    bool armed = false, spoiled = false;
    while (true) {
        bool ctrl = down(VK_CONTROL), shift = down(VK_SHIFT), alt = down(VK_MENU);
        if (ctrl && shift && alt && !armed) { armed = true; spoiled = other_key_down(); }
        if (armed && other_key_down()) spoiled = true;
        if (armed && !ctrl && !shift && !alt) {
            if (!spoiled) ui_post([] { drop_voicemail_shortcut(L"Ctrl+Shift+Alt", L"pressed"); });
            armed = spoiled = false;
        }
        Sleep(15);
    }
}

// ================================================================ Building: customer search

static void place_customer_list() {
    RECT entry;
    GetWindowRect(app.customer_edit, &entry);
    MapWindowPoints(nullptr, app.window, (POINT*)&entry, 2);
    int row = (int)SendMessageW(app.customer_list, LB_GETITEMHEIGHT, 0, 0);
    int height = row * (int)app.customer_matches.size() + 2 * GetSystemMetrics(SM_CYBORDER) + 2;
    SetWindowPos(app.customer_list, HWND_TOP, entry.left, entry.bottom, entry.right - entry.left, height, SWP_SHOWWINDOW);
}

static void customer_typed() {
    set_text(app.customer_details, L"");
    wstring query = text_of(app.customer_edit);
    auto found = search_leads(app.records, query);
    app.customer_matches.clear();
    for (const Lead* row : found) app.customer_matches.push_back(*row);
    SendMessageW(app.customer_list, LB_RESETCONTENT, 0, 0);
    if (app.customer_matches.empty()) {
        hide_customers();
        if (!trim(query).empty()) set_text(app.customer_details, L"No matching customers.");
        return;
    }
    for (const Lead& row : app.customer_matches) SendMessageW(app.customer_list, LB_ADDSTRING, 0, (LPARAM)lead_summary(row).c_str());
    SendMessageW(app.customer_list, LB_SETCURSEL, 0, 0);
    place_customer_list();
}

static void hide_customers() {
    ShowWindow(app.customer_list, SW_HIDE);
    app.customer_matches.clear();
}

static void move_customer(int step) {
    if (app.customer_matches.empty()) return;
    int count = (int)app.customer_matches.size();
    int index = (int)SendMessageW(app.customer_list, LB_GETCURSEL, 0, 0);
    index = ((index < 0 ? -1 : index) + step + count) % count;
    SendMessageW(app.customer_list, LB_SETCURSEL, index, 0);
}

static void pick_customer(int index = -1) {
    if (app.customer_matches.empty() || (!BUILDING_ONLY && app.settings.dial_sync_building)) return;
    if (index < 0) index = std::max(0, (int)SendMessageW(app.customer_list, LB_GETCURSEL, 0, 0));
    if (index < (int)app.customer_matches.size()) show_customer(app.customer_matches[index]);
}

static void show_customer(const Lead& picked, bool lookup) {
    Lead row = picked;  // A copy: picked may be in the list hide_customers clears.
    hide_customers();
    app.current_customer = row;
    app.filling_customer = true;  // Setting the text sends EN_CHANGE, which must not search again and reopen the list.
    SetWindowTextW(app.customer_edit, lead_name(row).c_str());
    app.filling_customer = false;
    SendMessageW(app.customer_edit, EM_SETSEL, 0x7FFFFFFF, 0x7FFFFFFF);
    set_text(app.customer_details, lead_summary(row));
    SetWindowTextW(app.asce_edit, lead_zip(row).c_str());  // Never leave the previous customer's ZIP in place.
    if (lookup) auto_search_asce();
}

// ================================================================ Building: ASCE wind and snow

static void clear_asce_values() {
    for (HWND value : app.asce_values) set_text(value, L"—");
}

// The picked customer, still shown, is in Canada: ASCE covers only the U.S., so there is no lookup; ACT gets 50 lb snow.
static bool canadian_customer() {
    return app.current_customer && trim(text_of(app.customer_edit)) == lead_name(*app.current_customer) &&
           trim(text_of(app.asce_edit)) == trim(lead_zip(*app.current_customer)) && canadian_address(*app.current_customer);
}

static const wchar_t* CANADA_NOTE = L"Canadian customer: no ASCE lookup. ACT gets 50 lb snow and keeps its own wind.";

static void auto_search_asce() {
    wstring query = trim(text_of(app.asce_edit));
    app.asce_next.reset();
    if (canadian_customer()) {
        if (!app.asce_busy) {
            app.asce_done.reset();
            clear_asce_values();
        }
        set_text(app.asce_message, CANADA_NOTE);
    } else if (app.asce_busy) {
        if (query != app.asce_running) app.asce_next = query;
    } else if (query.empty()) {
        app.asce_done.reset();  // Never leave the previous customer's wind and snow in place.
        clear_asce_values();
        set_text(app.asce_message, L"");
    } else if (!app.asce_done || (*app.asce_done)[0] != query) {
        search_asce();
    }
}

static void asce_finished(const wstring& query, DWORD code, const wstring& error) {
    bool stale = !BUILDING_ONLY && app.settings.dial_sync_building && query != trim(text_of(app.asce_edit));
    if (stale) {
        app.asce_done.reset();
    } else if (code) {
        set_text(app.asce_message, error.empty() ? L"ASCE search failed (exit code " + std::to_wstring(code) + L")." : error);
    } else {
        set_text(app.asce_message, L"");
        app.asce_done = std::array<wstring, 3>{query, text_of(app.asce_values[1]), text_of(app.asce_values[2])};
    }
    enable(app.asce_button, true);
    auto waiting = std::move(app.asce_waiting);
    app.asce_waiting.clear();
    app.asce_busy = false;
    app.asce_running.clear();
    for (auto& then : waiting) then(!stale && code == 0);
    // A customer filled in meanwhile, unless the field was edited since.
    auto following = app.asce_next;
    app.asce_next.reset();
    if (following && *following == trim(text_of(app.asce_edit))) auto_search_asce();
}

static bool search_asce(std::function<void(bool)> then, std::optional<wstring> given) {
    if (app.asce_busy) return false;
    if (!given && canadian_customer()) {
        app.asce_done.reset();
        clear_asce_values();
        set_text(app.asce_message, CANADA_NOTE);
        return false;
    }
    wstring query = given ? *given : trim(text_of(app.asce_edit));
    bool all_digits = !query.empty() && std::all_of(query.begin(), query.end(), [](wchar_t c) { return iswdigit(c) != 0; });
    bool ascii_digits = std::all_of(query.begin(), query.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
    if (query.empty() || (all_digits && !(ascii_digits && query.size() == 5))) {
        set_text(app.asce_message, L"Enter a five-digit ZIP code or a full U.S. address.");
        return false;
    }
    app.asce_done.reset();
    clear_asce_values();
    wstring error;
    auto process = start_process(python_command(paths().asce, {L"--headless", L"--", query}), CREATE_NO_WINDOW, true, false, error);
    if (!process) {
        set_text(app.asce_message, L"Could not start the search. " + error);
        return false;
    }
    app.asce_busy = true;
    app.asce_running = query;
    app.asce_waiting.clear();
    if (then) app.asce_waiting.push_back(then);
    enable(app.asce_button, false);
    set_text(app.asce_message, L"Searching ASCE for " + query + L"...");
    run_in_background([process, query] {
        bool first = true;
        auto error = std::make_shared<wstring>();
        auto show_value = [&](int index, const wstring& value) {
            ui_post([query, index, value] {
                if (BUILDING_ONLY || !app.settings.dial_sync_building || query == trim(text_of(app.asce_edit)))
                    set_text(app.asce_values[index], value);
            });
        };
        DWORD code = read_lines(*process, [&](const wstring& raw) {
            wstring line = trim(raw);
            if (starts_with(line, L"Wind: ")) {
                show_value(1, line.substr(6));
            } else if (starts_with(line, L"Snow: ")) {
                show_value(2, line.substr(6));
            } else if (starts_with(line, L"ASCE ") || starts_with(line, L"Playwright is missing")) {
                *error = line;
            } else if (line.find(L": error: ") != wstring::npos) {
                *error = line.substr(line.find(L": error: ") + 9);
            } else if (first && !line.empty() && !starts_with(line, L"usage:") && !starts_with(line, L"Traceback")) {
                show_value(0, abbreviate_state(line));  // The lookup prints the matched location first.
            }
            first = false;
        });
        wstring why = *error;
        ui_post([query, code, why] { asce_finished(query, code, why); });
    });
    return true;
}

// ================================================================ JG-ActPilot: Vault in Edge (debug port 9230)

// Connects to the Vault Edge if its debug port is open; if not, opens it headless like "Open Toro Vault headless.bat"
// (scripts\vault\vault_connect.py). Each line it prints shows under the prices; the last says Connected or why not.
static bool load_vault_customers();
static void cache_lead_asce();

// ---- JG-ActPilot's status row (top right): ● Vault  ● M Model  ● CC  ● Carport. Checked at startup and once a
// minute (TIMER_STATUS). The dot is green when connected, orange while not (it keeps trying); hovering shows why.
enum { STATUS_VAULT, STATUS_M_MODEL, STATUS_CC, STATUS_CARPORT, STATUS_COUNT };
static const wchar_t* const ACT_KINDS[] = {L"M Model", L"CC", L"Carport"};  // STATUS_M_MODEL.. in order
static const wchar_t* const STATUS_LABELS[] = {L"Vault", L"M Model", L"CC", L"Carport"};
static const COLORREF DOT_GREEN = RGB(0x16, 0xa3, 0x4a), DOT_ORANGE = RGB(0xe8, 0x86, 0x23),
                      STATUS_TEXT = RGB(0x5a, 0x62, 0x6e);

// Sets one item's dot and its hover text (the detail, such as "CC: not open in ACT").
static void set_status(int line, bool ok, const wstring& detail) {
    StatusLine& s = app.status[line];
    if (!s.text) return;
    s.ok = ok;
    s.detail = detail;
    if (app.status_tips)
        for (HWND part : {s.dot, s.text}) {
            TOOLINFOW tip{sizeof tip, TTF_IDISHWND | TTF_SUBCLASS, app.window, (UINT_PTR)part};
            tip.lpszText = s.detail.data();
            SendMessageW(app.status_tips, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tip);
        }
    InvalidateRect(s.dot, nullptr, TRUE);
}

// Which status item this label is part of, and its color; false if it is not one.
static bool status_color(HWND control, COLORREF& color) {
    for (const StatusLine& s : app.status)
        if (control && (control == s.dot || control == s.text)) {
            color = control == s.dot ? (s.ok ? DOT_GREEN : DOT_ORANGE) : STATUS_TEXT;
            return true;
        }
    return false;
}

// Reads which ACT windows are open for M Model, CC and Carport (their Project Notes), the way the buttons find them.
// Only reads: ACT is not brought forward or changed.
static void check_act() {
    if (app.act_checking) return;
    app.act_checking = true;
    run_in_background([] {
        std::vector<bool> found;
        for (const wchar_t* kind : ACT_KINDS) {
            wstring error;
            found.push_back(get_act_window(kind, error) != nullptr);
        }
        ui_post([found] {
            for (int k = 0; k < 3; ++k)
                set_status(STATUS_M_MODEL + k, found[k], found[k] ? wstring(ACT_KINDS[k]) + L" in ACT"
                                                                  : wstring(ACT_KINDS[k]) + L" not open in ACT");
            app.act_checking = false;
        });
    });
}

static void connect_vault() {
    if (app.vault_checking) return;
    app.vault_checking = true;
    const bool was_connected = app.status[STATUS_VAULT].ok;
    if (!was_connected) set_status(STATUS_VAULT, false, L"Connecting to Vault…");
    wstring error;
    auto process = start_process(python_command(paths().scripts + L"\\vault\\vault_connect.py"), CREATE_NO_WINDOW, true, false, error);
    if (!process) {
        set_text(app.vault_message, L"Vault: could not start the check. " + error);
        set_status(STATUS_VAULT, false, L"Vault not connected, retrying");
        app.vault_checking = false;
        return;
    }
    run_in_background([process, was_connected] {
        auto last = std::make_shared<wstring>();
        DWORD code = read_lines(*process, [&](const wstring& raw) {
            wstring line = trim(raw);
            if (line.empty() || starts_with(line, L"Traceback") || starts_with(line, L"File ")) return;
            *last = line;
            ui_post([line] { set_text(app.vault_message, L"Vault: " + line); });
        });
        log_line(L"Vault", *last);
        if (code) {
            wstring why = last->empty() ? L"not connected (exit " + std::to_wstring(code) + L")." : *last;
            ui_post([why] {
                set_text(app.vault_message, L"Vault: " + why);
                set_status(STATUS_VAULT, false, L"Vault not connected, retrying");
                app.vault_checking = false;
            });
            return;
        }
        // The customer list comes from Vault once per run, when Vault first connects; a saved list under 10 minutes old
        // is used as it is. Not again when the check reconnects: loading reloads the Vault page, which on a big account
        // is slow enough to make the next check fail, and that would reload it over and over.
        // Then every lead's ZIP gets its ASCE wind and snow saved (cache_lead_asce), so picking a customer fills them at
        // once. The dot stays orange until all of that is done.
        if (!was_connected && !app.vault_customers_loaded) {
            ui_post([] { set_status(STATUS_VAULT, false, L"Vault connected, caching leads…"); });
            unsigned long long stamp = 0;
            FILETIME now_time;
            GetSystemTimeAsFileTime(&now_time);
            const unsigned long long now = ((unsigned long long)now_time.dwHighDateTime << 32) | now_time.dwLowDateTime;
            const unsigned long long ten_minutes = 10ull * 60 * 10000000;  // FILETIME counts 100 ns.
            bool loaded = true;
            if (!file_stamp(paths().app_data + L"\\vault_leads.csv", stamp) || now - stamp > ten_minutes)
                loaded = load_vault_customers();
            if (!loaded) {  // Tried again at the next check.
                ui_post([] {
                    set_status(STATUS_VAULT, false, L"Vault leads not cached, retrying");
                    app.vault_checking = false;
                });
                return;
            }
            cache_lead_asce();  // A ZIP it could not look up is looked up live when picked, as before.
            app.vault_customers_loaded = true;
        }
        ui_post([] {
            set_status(STATUS_VAULT, true, L"Vault connected, leads cached");
            app.vault_checking = false;
        });
    });
}

// Startup and every minute: is Vault connected, and are M Model, CC and Carport open in ACT?
static void check_status() {
    connect_vault();
    check_act();
}

// JG-ActPilot's Customer search uses only Vault: scripts\vault\vault_leads.py saves your Vault leads to
// vault_leads.csv (read by refresh_leads, as leads.csv is elsewhere). Its lines show under the prices. True if it worked.
static bool load_vault_customers() {
    wstring error;
    auto process = start_process(python_command(paths().scripts + L"\\vault\\vault_leads.py"), CREATE_NO_WINDOW, true, false, error);
    if (!process) {
        ui_post([error] { set_text(app.vault_message, L"Vault: could not load customers. " + error); });
        return false;
    }
    auto last = std::make_shared<wstring>();
    DWORD code = read_lines(*process, [&](const wstring& raw) {
        wstring line = trim(raw);
        if (line.empty() || starts_with(line, L"Traceback") || starts_with(line, L"File ")) return;
        *last = line;
        ui_post([line] { set_text(app.vault_message, L"Vault: " + line); });
    });
    if (code) {
        wstring why = last->empty() ? L"customers not loaded (exit " + std::to_wstring(code) + L")." : *last;
        ui_post([why] { set_text(app.vault_message, L"Vault: " + why); });
    }
    log_line(L"Vault", *last);
    ui_post([] { refresh_leads(); });
    return code == 0;
}

// Looks up ASCE wind and snow once for every U.S. ZIP in vault_leads.csv that is not saved yet
// (scripts\ASCE\asce_zip_lookup.py --prefill, into asce_cache.json). After that, asce_zip_lookup.py answers those ZIPs
// from the cache at once. Its lines ("Caching ASCE 3 of 12: 10940") show under the prices and in the Vault dot's hover.
static void cache_lead_asce() {
    wstring error;
    auto process = start_process(python_command(paths().asce, {L"--prefill", paths().app_data + L"\\vault_leads.csv"}),
                                 CREATE_NO_WINDOW, true, false, error);
    if (!process) {
        ui_post([error] { set_text(app.vault_message, L"Vault: could not cache ASCE for leads. " + error); });
        return;
    }
    auto last = std::make_shared<wstring>();
    read_lines(*process, [&](const wstring& raw) {
        wstring line = trim(raw);
        if (line.empty() || starts_with(line, L"Traceback") || starts_with(line, L"File ")) return;
        *last = line;
        ui_post([line] {
            set_text(app.vault_message, L"Vault: " + line);
            set_status(STATUS_VAULT, false, L"Vault connected, " + line);
        });
    });
    log_line(L"Vault", *last);
}

// ================================================================ Building: ACT, the quote picture and the text

static void show_prices(const std::vector<std::pair<wstring, wstring>>& texts) {
    for (int row = 0; row < 3; ++row) {
        set_text(app.price_labels[row][0], row < (int)texts.size() ? texts[row].first : L"—");
        set_text(app.price_labels[row][1], row < (int)texts.size() ? texts[row].second : L"—");
    }
}

static bool shown(HWND control) { return control && (GetWindowLongW(control, GWL_STYLE) & WS_VISIBLE) != 0; }

static int building_height() {
    int y = app.building_bottom;
    if (shown(app.send_button)) y += 36;
    if (shown(app.quote_view)) y += app.quote_height + 6;
    return y;
}

// The window fits the tab that shows, as in the mockup: no empty space under a short tab.
static void relayout() {
    if (!app.tabs || app.page_heights.size() < app.pages.size()) return;
    int chosen = std::max(0, TabCtrl_GetCurSel(app.tabs));
    int height = chosen == BUILDING_TAB ? building_height() : app.page_heights[chosen];
    RECT area{0, 0, app.S(PAGE_W + 2 * PAGE_PAD), app.S(height + 2 * PAGE_PAD)};
    TabCtrl_AdjustRect(app.tabs, TRUE, &area);
    int tab_w = area.right - area.left, tab_h = area.bottom - area.top;
    int left = app.S(MARGIN), top = app.S(TABS_TOP);
    SetWindowPos(app.tabs, nullptr, left, top, tab_w, tab_h, SWP_NOZORDER);
    RECT inside{left, top, left + tab_w, top + tab_h};
    TabCtrl_AdjustRect(app.tabs, FALSE, &inside);
    for (HWND page : app.pages)
        SetWindowPos(page, HWND_TOP, inside.left + app.S(PAGE_PAD), inside.top + app.S(PAGE_PAD), app.S(PAGE_W), app.S(height),
                     SWP_NOACTIVATE);
    int y = top + tab_h + app.S(8), right = left + tab_w;
    SetWindowPos(app.separator, nullptr, left, y, tab_w, 2, SWP_NOZORDER);
    y += app.S(8);
    SetWindowPos(app.debugger, nullptr, left, y, tab_w - app.S(2 * 58 + 16), app.S(30), SWP_NOZORDER);
    SetWindowPos(app.reload_button, nullptr, right - app.S(2 * 58 + 6), y + app.S(2), app.S(58), app.S(26), SWP_NOZORDER);
    SetWindowPos(app.quit_button, nullptr, right - app.S(58), y + app.S(2), app.S(58), app.S(26), SWP_NOZORDER);
    RECT client{0, 0, right + left, y + app.S(30 + 12)};
    AdjustWindowRectExForDpi(&client, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0, app.dpi);
    SetWindowPos(app.window, nullptr, 0, 0, client.right - client.left, client.bottom - client.top, SWP_NOMOVE | SWP_NOZORDER);
}

static void layout_building_bottom() {
    // Send pics and the picture sit under the messages, each only while it is shown.
    int y = app.building_bottom;
    if (shown(app.send_button)) {
        SetWindowPos(app.send_button, nullptr, 0, app.S(y), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        y += 36;
    }
    SetWindowPos(app.quote_view, nullptr, 0, app.S(y), 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    relayout();
}

static void show_picture(const wstring& path) {
    app.quote_picture = path;
    if (app.quote_bitmap) { DeleteObject(app.quote_bitmap); app.quote_bitmap = nullptr; }
    if (!path.empty()) {
        Gdiplus::Bitmap image(paths().quote_thumb.c_str());
        if (image.GetLastStatus() == Gdiplus::Ok && image.GetWidth()) {
            int width = std::min<int>((int)image.GetWidth(), app.S(PAGE_W));
            int height = std::min<int>(MulDiv(width, image.GetHeight(), image.GetWidth()), app.S(150));
            width = MulDiv(height, image.GetWidth(), image.GetHeight());
            Gdiplus::Bitmap scaled(width, height, PixelFormat32bppARGB);
            {
                Gdiplus::Graphics graphics(&scaled);
                graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                graphics.Clear(Gdiplus::Color(255, 255, 255, 255));
                graphics.DrawImage(&image, 0, 0, width, height);
            }
            scaled.GetHBITMAP(Gdiplus::Color(255, 255, 255, 255), &app.quote_bitmap);
            SetWindowPos(app.quote_view, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER);
            app.quote_height = MulDiv(height, 96, app.dpi);
        }
    }
    SendMessageW(app.quote_view, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)app.quote_bitmap);
    show(app.quote_view, app.quote_bitmap != nullptr);
    layout_building_bottom();
}

static void show_send_pics(const wstring& conversation) {
    app.send_conversation = conversation;
    enable(app.send_button, true);
    show(app.send_button, true);
    layout_building_bottom();
}

static void hide_send_pics() {
    if (!app.send_conversation.empty()) log_line(L"Send pics", L"button hidden");
    app.send_conversation.clear();
    show(app.send_button, false);
    layout_building_bottom();
}

// Runs rc_open_text.py with these lines on its input. Returns its lines and exit code (code -1: could not start or too slow).
static std::pair<std::vector<wstring>, long> run_text_script(const std::vector<wstring>& args, const string& input) {
    wstring error;
    auto process = start_process(python_command(paths().scripts + L"\\rc_open_text.py", args), CREATE_NO_WINDOW, true, true, error);
    if (!process) return {{L"could not start: " + error}, -1};
    write_input(*process, input);
    process->close_input();
    std::atomic<bool> done{false};
    std::thread timer([&] {
        for (int k = 0; k < 600 && !done; ++k) Sleep(100);
        if (!done) process->kill_tree();
    });
    std::vector<wstring> lines;
    DWORD code = read_lines(*process, [&](const wstring& line) { lines.push_back(trim(line)); });
    done = true;
    timer.join();
    return {lines, (long)code};
}

static void open_customer_text(const wstring& phone, const wstring& png) {
    if (phone.empty()) {
        set_text(app.text_message, L"No text opened, since no customer with a phone number was chosen.");
        return;
    }
    set_text(app.text_message, L"Opening a text in RingCentral...");
    hide_send_pics();
    run_in_background([phone, png] {
        auto [lines, code] = run_text_script({L"--live"}, to_utf8(phone + L"\n" + png + L"\n"));
        wstring last = lines.empty() ? L"" : lines.back(), conversation, text;
        for (auto& line : lines)
            if (starts_with(line, L"Conversation: ")) conversation = line.substr(14);  // Where the picture went, for Send pics.
        if (code == 0 && starts_with(last, L"Done.")) {
            text = trim(last.substr(5));
            if (last.find(L"picture pasted") == wstring::npos) conversation.clear();
        } else {
            conversation.clear();
            text = starts_with(last, L"Stopped:") ? L"RingCentral text: " + last
                                                  : L"Text not opened (exit code " + std::to_wstring(code) + L").";
        }
        ui_post([text, conversation] {
            set_text(app.text_message, text);
            log_line(L"Send pics", conversation.empty() ? L"no picture pasted: button stays hidden" : L"picture pasted: button shown");
            if (!conversation.empty()) show_send_pics(conversation);  // The picture is in the Text box.
        });
    });
}

static void send_pics() {
    if (app.send_conversation.empty() || !IsWindowEnabled(app.send_button)) return;
    enable(app.send_button, false);
    log_line(L"Send pics", L"clicked");
    set_text(app.text_message, L"Sending the picture...");
    wstring conversation = app.send_conversation;
    run_in_background([conversation] {
        auto [lines, code] = run_text_script({L"--live", L"--send-picture"}, to_utf8(conversation + L"\n"));
        wstring last = lines.empty() ? L"" : lines.back(), text;
        bool sent = true;  // Maybe sent: never again.
        if (code == 0 && starts_with(last, L"Done.")) text = L"Picture sent.";
        else if (starts_with(last, L"Stopped:")) { text = L"RingCentral text: " + last; sent = last.find(L"NOT sent") == wstring::npos; }
        else if (code == -1 && !lines.empty() && starts_with(lines[0], L"could not start")) {
            text = L"Send pics could not start. Nothing was sent.";
            sent = false;
        } else text = L"Send pics failed (exit code " + std::to_wstring(code) + L"). Check whether the picture was sent.";
        ui_post([text, sent] {
            set_text(app.text_message, text);
            log_line(L"Send pics", text);
            if (!sent) enable(app.send_button, true);  // Nothing went out, so it can be tried again.
            else app.send_conversation.clear();
        });
    });
}

// The line the ACT helper reads: the wind and snow to enter, or why there are none.
static wstring loads_line(bool found) {
    if (!found || !app.asce_done) return L"FAIL The wind and snow search failed.";
    auto loads = act_loads((*app.asce_done)[1], (*app.asce_done)[2]);
    if (!loads)
        return L"FAIL ASCE gave wind \"" + (*app.asce_done)[1] + L"\" and snow \"" + (*app.asce_done)[2] + L"\".";
    return L"LOADS " + std::to_wstring(loads->first) + L" " + std::to_wstring(loads->second);
}

// The ACT helper waits for its wind and snow line; this hands it over once it is known.
struct LoadsBox {
    std::mutex lock;
    std::optional<wstring> line;
    void put(const wstring& text) { std::lock_guard<std::mutex> hold(lock); if (!line) line = text; }
    std::optional<wstring> get() { std::lock_guard<std::mutex> hold(lock); return line; }
};

static void search_for_act(const wstring& query, std::shared_ptr<LoadsBox> loads) {
    auto then = [loads](bool found) { loads->put(loads_line(found)); };
    if (app.asce_done && (*app.asce_done)[0] == query) then(true);
    else if (app.asce_busy && app.asce_running == query) app.asce_waiting.push_back(then);
    else if (app.asce_busy) app.asce_waiting.push_back([query, loads](bool) { search_for_act(query, loads); });
    else if (!search_asce(then, query)) loads->put(L"FAIL The wind and snow search could not start. Check the ZIP or address.");
}

static void act_event(const wstring& kind, const wstring& phone, const wstring& event, const wstring& value) {
    if (event == L"price") {
        if (auto lines = price_lines(value)) show_prices(*lines);
        set_text(app.act_message, kind + L": Price updated.");
    } else if (event == L"picture") {
        show_picture(value);
    } else if (event == L"quote") {
        set_text(app.act_message, kind + L": Priced. Creating the quote picture...");
    } else if (event == L"files") {
        if (!BUILDING_ONLY) open_customer_text(phone, value);  // The consumer build sends no texts.
    } else if (event == L"calculate") {
        set_text(app.act_message, kind + L": Calculating...");
    } else if (event == L"optimize") {
        set_text(app.act_message, kind + L": Optimizing (cheapest option)...");
    } else if (event == L"clear") {
        show_prices({});
        set_text(app.act_message, kind + L": Applying the cheapest option...");
    } else if (event == L"done") {
        set_text(app.act_message, kind + L": " + value);
        for (HWND b : app.act_buttons) enable(b, true);
    }
}

// Future: the customer picked on the Building tab (the same one M Model and CC use), put into Vault's Create Quote
// by scripts\vault\start_quote.py, which reads it as one JSON line and prints Done. or Stopped: why.
static void open_vault() {
    if (!IsWindowEnabled(app.future_button)) return;
    std::optional<Lead> row = app.current_customer;
    if (row && trim(text_of(app.customer_edit)) != lead_name(*row)) row.reset();  // Edited after picking: maybe someone else.
    if (!row || digits((*row)[L"phone"]).empty()) {
        set_text(app.act_message, L"Future: pick a customer with a phone number first.");
        return;
    }
    string details = act_customer_json(&*row, trim(text_of(app.asce_edit)));
    string input = "{\"phone\": " + json_quote(trim((*row)[L"phone"])) + ", " + details.substr(1) + "\n";
    enable(app.future_button, false);
    set_text(app.act_message, L"Future: starting a Vault quote for " + lead_name(*row) + L"...");
    log_line(L"Vault", L"Future clicked");
    run_in_background([input] {
        wstring error, text;
        auto process = start_process(python_command(paths().scripts + L"\\vault\\start_quote.py"), CREATE_NO_WINDOW, true, true, error);
        if (!process) {
            text = L"Could not start Vault. " + error;
        } else {
            write_input(*process, input);
            process->close_input();
            std::atomic<bool> done{false};
            std::thread timer([&] {
                for (int k = 0; k < 2400 && !done; ++k) Sleep(100);  // 4 minutes
                if (!done) process->kill_tree();
            });
            std::vector<wstring> lines;
            DWORD code = read_lines(*process, [&](const wstring& line) {
                if (!trim(line).empty()) { lines.push_back(trim(line)); log_line(L"Vault", trim(line)); }
            });
            done = true;
            timer.join();
            text = !lines.empty() ? lines.back() : L"Vault stopped (exit code " + std::to_wstring(code) + L").";
        }
        ui_post([text] {
            set_text(app.act_message, L"Future: " + text);
            enable(app.future_button, true);
        });
    });
}

static void open_act(const wstring& kind) {
    std::vector<wstring> texts;
    bool any = false;
    for (HWND size : app.size_edits) {
        texts.push_back(trim(text_of(size)));
        any = any || !texts.back().empty();
    }
    std::vector<int> sizes;
    if (any) {
        for (int k = 0; k < 3; ++k) {
            auto inches = parse_inches(texts[k]);
            if (!inches) {
                set_text(app.act_message, L"Enter " + lower(SIZE_NAMES[k]) + L" in feet, such as 40 or 40' 6\", or clear all three.");
                return;
            }
            sizes.push_back(*inches);
        }
    }
    wstring error;
    HWND window = any ? get_act_window(kind, error) : show_act_window(kind, error);  // Entries run in the background.
    set_text(app.act_message, error);
    if (!window || !any) return;
    wstring query = trim(text_of(app.asce_edit));
    std::optional<Lead> row = app.current_customer;
    if (row && trim(text_of(app.customer_edit)) != lead_name(*row)) row.reset();  // Edited after picking: maybe someone else.
    std::vector<wstring> command = {paths().act, L"size", L"-Window", std::to_wstring((unsigned long long)(UINT_PTR)window),
                                    L"-Sticker", STICKER_FACTOR};
    for (int k = 0; k < 3; ++k) command.insert(command.end(), {wstring(L"-") + SIZE_NAMES[k], std::to_wstring(sizes[k])});
    command.insert(command.end(), {L"-Customer", base64_encode(act_customer_json(row ? &*row : nullptr, query))});
    wstring model = kind;
    std::replace(model.begin(), model.end(), L' ', L'-');  // M-Model or CC, for the quote's file names.
    command.insert(command.end(), {L"-Model", model});
    if (!app.settings.quote_template.empty()) command.insert(command.end(), {L"-Template", app.settings.quote_template});
    if (!app.settings.quote_folder.empty()) command.insert(command.end(), {L"-Quotes", app.settings.quote_folder});
    auto loads = std::make_shared<LoadsBox>();
    bool canada = canadian_customer();
    if (canada) {
        command.insert(command.end(), {L"-Snow", L"50"});  // No ASCE in Canada: 50 lb snow, ACT keeps its wind.
        loads->put(L"");
    } else if (app.asce_done && (*app.asce_done)[0] == query) {
        wstring line = loads_line(true);
        if (starts_with(line, L"FAIL")) {
            set_text(app.act_message, kind + L": Nothing was entered. " + line.substr(5));
            return;
        }
        size_t space = line.find(L' ', 6);
        command.insert(command.end(), {L"-Wind", line.substr(6, space - 6), L"-Snow", line.substr(space + 1)});
        loads->put(L"");  // Nothing left to send.
    } else if (app.asce_busy && app.asce_running == query) {
        app.asce_waiting.push_back([loads](bool found) { loads->put(loads_line(found)); });
    } else if (app.asce_busy) {
        // Another customer's search is running. Enter the rest now; this one's search follows it.
        app.asce_waiting.push_back([query, loads](bool) { search_for_act(query, loads); });
    } else if (!search_asce([loads](bool found) { loads->put(loads_line(found)); })) {
        set_text(app.act_message, L"Wind and snow are needed too. Check the ZIP or address.");
        return;
    }
    show_prices({});
    for (HWND b : app.act_buttons) enable(b, false);
    show_picture(L"");
    set_text(app.text_message, L"");
    hide_send_pics();
    set_text(app.act_message, canada ? L"Entering customer and sizes in " + kind + L" (Canada: 50 lb snow, ACT's own wind), then calculating..."
                                     : L"Entering customer, sizes, wind and snow in " + kind + L", then calculating...");
    wstring phone = row ? digits((*row)[L"phone"]) : L"";  // Kept now: another customer may show by the time ACT is done.
    run_in_background([command, loads, kind, phone] {
        auto post = [kind, phone](const wstring& event, const wstring& value) {
            ui_post([kind, phone, event, value] { act_event(kind, phone, event, value); });
        };
        wstring error;
        auto process = start_process(command, CREATE_NO_WINDOW, true, true, error);
        if (!process) return post(L"done", L"Could not start the ACT entry. " + error);
        double deadline = seconds_now() + 240;
        std::optional<wstring> line;
        while (!(line = loads->get()) && process->running() && seconds_now() < deadline) Sleep(100);
        if (line && !line->empty()) write_input(*process, to_utf8(*line + L"\n"));
        process->close_input();
        std::atomic<bool> finished{false}, too_long{false};
        std::thread stop([&] {
            for (int k = 0; k < 9000 && !finished; ++k) Sleep(100);  // 15 minutes
            if (!finished) { too_long = true; TerminateProcess(process->process, 1); }
        });
        wstring last;
        DWORD code = read_lines(*process, [&](const wstring& raw) {
            wstring text = trim(raw);
            if (starts_with(text, L"PRICE ")) post(L"price", text.substr(6));
            else if (text == L"CLEAR") post(L"clear", L"");
            else if (starts_with(text, L"PICTURE ")) post(L"picture", from_utf8(base64_decode(to_utf8(text.substr(8)))));
            else if (text == L"FILES" || starts_with(text, L"FILES ")) post(L"files", from_utf8(base64_decode(to_utf8(text.substr(5)))));
            else if (text == L"QUOTE") post(L"quote", L"");
            else if (text == L"CALCULATE") post(L"calculate", L"");
            else if (text == L"OPTIMIZE") post(L"optimize", L"");
            if (!text.empty()) last = text;
        });
        finished = true;
        stop.join();
        if (too_long) post(L"done", L"ACT took too long. Check the values in ACT.");
        else if (code == 0 && last.substr(0, last.find(L' ')) == L"OK")
            post(L"done", trim(L"Entered and calculated. " + trim(last.substr(2))));
        else post(L"done", starts_with(last, L"Stopped:") ? last : L"ACT entry failed (exit code " + std::to_wstring(code) + L").");
    });
}

// ================================================================ building the window

static LRESULT CALLBACK main_proc(HWND, UINT, WPARAM, LPARAM);

static LRESULT CALLBACK page_proc(HWND page, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_COMMAND:
        case WM_DRAWITEM:
        case WM_NOTIFY:
        case WM_VSCROLL:
            return main_proc(app.window, message, wparam, lparam);
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            return main_proc(app.window, message, wparam, lparam);
        case WM_LBUTTONDOWN:
            SetFocus(app.window);  // Clicking empty space takes the typing cursor out of the field it was in.
            return 0;
    }
    return DefWindowProcW(page, message, wparam, lparam);
}

// Edits that take Enter, Escape and the arrows themselves.
static LRESULT CALLBACK edit_proc(HWND control, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR) {
    if (message == WM_GETDLGCODE && lparam && ((MSG*)lparam)->message == WM_KEYDOWN) {
        WPARAM key = ((MSG*)lparam)->wParam;
        if (key == VK_RETURN || key == VK_ESCAPE || (control == app.customer_edit && (key == VK_UP || key == VK_DOWN)))
            return DLGC_WANTALLKEYS;
    }
    if (message == WM_KEYDOWN) {
        if (control == app.customer_edit) {
            if (wparam == VK_DOWN) { move_customer(1); return 0; }
            if (wparam == VK_UP) { move_customer(-1); return 0; }
            if (wparam == VK_RETURN) { pick_customer(); return 0; }
            if (wparam == VK_ESCAPE) { hide_customers(); return 0; }
        }
        if (wparam == VK_RETURN && control == app.asce_edit) { search_asce(); return 0; }
        if (wparam == VK_RETURN && control == app.countdown_edit) { apply_settings(); return 0; }
    }
    if (message == WM_CHAR && (wparam == L'\r' || wparam == 27)) return 0;  // No beep.
    return DefSubclassProc(control, message, wparam, lparam);
}

static HWND new_page(const wchar_t* title) {
    TCITEMW item{TCIF_TEXT};
    item.pszText = (LPWSTR)title;
    TabCtrl_InsertItem(app.tabs, (int)app.pages.size(), &item);
    HWND page = CreateWindowExW(WS_EX_CONTROLPARENT, L"RCPage", L"", WS_CHILD, 0, 0, 10, 10, app.window, nullptr, app.instance, nullptr);
    app.pages.push_back(page);
    return page;
}

static wstring dial_history_path() {
    return paths().app_data + L"\\my_dialer.json";
}

static const DialLead* current_dial_lead() {
    if (app.dial_test_mode) return app.dial_test_lead ? &*app.dial_test_lead : nullptr;
    for (const auto& row : app.dial_queue)
        if (row.number == app.dial_selected) return &row;
    return nullptr;
}

static void sync_dialer_customer(const DialLead* current) {
    if (!app.settings.dial_sync_building) return;
    const Lead* lead = current ? current->lead : nullptr;
    if (lead && app.current_customer && *app.current_customer == *lead) return;
    if (!lead && !app.current_customer && text_of(app.customer_edit).empty() && text_of(app.asce_edit).empty()) return;

    auto previous_zip = text_of(app.asce_edit);
    if (lead) {
        show_customer(*lead, false);
    } else {
        app.current_customer.reset();
        hide_customers();
        set_text(app.customer_edit, L"");
        set_text(app.customer_details, L"");
        set_text(app.asce_edit, L"");
    }
    if (previous_zip != text_of(app.asce_edit)) {
        app.asce_done.reset();
        app.asce_next.reset();
        clear_asce_values();
        set_text(app.asce_message, L"");
        if (TabCtrl_GetCurSel(app.tabs) == BUILDING_TAB) auto_search_asce();
    }
}

static void show_dial_sync_setting() {
    bool on = app.settings.dial_sync_building;
    Button_SetCheck(app.dial_sync_building, on ? BST_CHECKED : BST_UNCHECKED);
    SendMessageW(app.customer_edit, EM_SETREADONLY, on, 0);
    SendMessageW(app.asce_edit, EM_SETREADONLY, FALSE, 0);  // Sync fills the ZIP, but it can still be typed over.
}

static void change_dial_sync_setting() {
    Settings updated = app.settings;
    updated.dial_sync_building = Button_GetCheck(app.dial_sync_building) == BST_CHECKED;
    if (!save_settings(updated)) {
        show_dial_sync_setting();
        set_text(app.dial_message, L"Could not save the Building sync setting.");
        return;
    }
    app.settings.dial_sync_building = app.pending.dial_sync_building = updated.dial_sync_building;
    show_dial_sync_setting();
    sync_dialer_customer(current_dial_lead());
    set_text(app.dial_message, L"");
}

static App::ContactCount contact_count(const wstring& number) {
    auto found = app.dial_contacts.find(number);
    return found == app.dial_contacts.end() ? App::ContactCount{} : found->second;
}

static void request_contact_counts() {
    if (app.dial_contacts_reading || std::time(nullptr) < app.dial_contacts_due) return;
    app.dial_contacts_due = std::time(nullptr) + 30;
    wstring error;
    auto args = python_command(paths().scripts + L"\\rc_contact_counts.py");
    auto process = start_process(args, CREATE_NO_WINDOW, true, false, error);
    if (!process) return;
    app.dial_contacts_reading = true;
    refresh_dialer();
    run_in_background([process] {
        Json data;
        DWORD code = read_lines(*process, [&data](const wstring& line) {
            Json parsed;
            if (json_parse(to_utf8(line), parsed) && parsed.kind == Json::Object) data = std::move(parsed);
        });
        CloseHandle(process->out);
        CloseHandle(process->process);
        ui_post([data = std::move(data), code] {
            app.dial_contacts_reading = false;
            auto selection = DialSelection::Keep;
            if (!code && data.kind == Json::Object) {
                const Json* warning = data.get(L"csv_error");
                app.dial_activity_warning = warning && warning->is_string() ? warning->s : L"";
                std::map<wstring, App::ContactCount> counts;
                for (const auto& [number, value] : data.fields) {
                    if (value.kind != Json::Array || value.items.size() != 4) continue;
                    auto valid_count = [](const Json& part) { return part.kind == Json::Number && part.n >= 0 && part.n <= 1e9; };
                    if (std::all_of(value.items.begin(), value.items.end(), valid_count))
                        counts[number] = {(long long)value.items[0].n, (long long)value.items[1].n,
                                          (long long)value.items[2].n, (long long)value.items[3].n};
                }
                app.dial_contacts.swap(counts);
                if (!app.dial_contacts_loaded && app.least_contacted && !app.phone_call)
                    selection = DialSelection::First;
                app.dial_contacts_loaded = true;
            }
            refresh_dialer(selection);
        });
    });
}

// The chosen outcome button, or -1.
static int dial_outcome_choice() {
    for (int i = 0; i <= (int)DialOutcome::DoNotCall; ++i)
        if (Button_GetCheck(app.dial_outcomes[i]) == BST_CHECKED) return i;
    return -1;
}

static void show_callback_fields() {
    bool show_date = dial_outcome_choice() == (int)DialOutcome::Callback;
    for (HWND field : {app.dial_date_label, app.dial_date, app.dial_time}) show(field, show_date);
}

static wstring last_ten_digits(const wstring& text) {
    wstring d;
    for (wchar_t ch : text)
        if (iswdigit(ch)) d += ch;
    return d.size() > 10 ? d.substr(d.size() - 10) : d;
}

// The lead in leads.csv whose number is the test customer's (data\test_live_customer.json), or none.
static std::optional<DialLead> find_test_lead() {
    string text;
    Json data;
    if (!read_file(paths().root + L"\\data\\test_live_customer.json", text)) return std::nullopt;
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) text.erase(0, 3);
    if (!json_parse(text, data) || data.kind != Json::Object) return std::nullopt;
    const Json* customer = data.get(L"customer");
    const Json* phone = customer ? customer->get(L"phone") : nullptr;
    if (!phone || !phone->is_string()) return std::nullopt;
    wstring want = last_ten_digits(phone->s);
    if (want.size() != 10) return std::nullopt;
    for (const auto& lead : app.records) {
        wstring number = dial_number(lead);
        if (!number.empty() && last_ten_digits(number) == want) return DialLead{&lead, number, 0, false};
    }
    return std::nullopt;
}

// Recycles first / Recycles d first: leads.csv's source_file (column P) is "Recycles" or "Recycles d".
// 0 for Recycles d, 1 for Recycles, 2 for the rest (only for the lists whose box is ticked).
static int recycle_rank(const DialLead* row) {
    auto found = row->lead->find(L"source_file");
    wstring source = found == row->lead->end() ? L"" : lower(trim(found->second));
    if (app.settings.dial_first_recycles_d && source == L"recycles d") return 0;
    if (app.settings.dial_first_recycles && source == L"recycles") return 1;
    return 2;
}

static void refresh_dialer(DialSelection selection) {
    const long long now = std::time(nullptr);
    std::vector<const DialLead*> ready;
    int scheduled = 0, callbacks = 0;
    app.dial_next_due = 0;
    for (const auto& entry : app.dial_queue) {
        if (entry.due_at <= now) {
            ready.push_back(&entry);
            if (entry.callback) ++callbacks;
        } else {
            ++scheduled;
            if (!app.dial_next_due || entry.due_at < app.dial_next_due) app.dial_next_due = entry.due_at;
        }
    }
    if (app.least_contacted) {
        std::stable_sort(ready.begin(), ready.end(), [](const DialLead* a, const DialLead* b) {
            const auto left = contact_count(a->number);
            const auto right = contact_count(b->number);
            return std::pair{left.score(), left.call_attempts + left.text_attempts} <
                   std::pair{right.score(), right.call_attempts + right.text_attempts};
        });
    }
    // The ticked recycle lists go ahead of the rest, keeping the order above within each.
    std::stable_sort(ready.begin(), ready.end(), [](const DialLead* a, const DialLead* b) {
        return recycle_rank(a) < recycle_rank(b);
    });
    const auto first_count = std::count_if(ready.begin(), ready.end(), [](const DialLead* row) { return recycle_rank(row) < 2; });
    const DialLead* current = nullptr;
    if (app.dial_test_mode) {
        current = app.dial_test_lead ? &*app.dial_test_lead : nullptr;
    } else if (!ready.empty()) {
        auto selected = ready.begin();
        if (selection == DialSelection::Untried) {
            selected = std::find_if(ready.begin(), ready.end(), [](const DialLead* row) {
                return !app.dial_auto_attempted.count(row->number);
            });
        }
        if (selection == DialSelection::Keep || selection == DialSelection::Next || selected == ready.end()) {
            selected = std::find_if(ready.begin(), ready.end(), [](const DialLead* row) {
                return row->number == app.dial_selected;
            });
            if (selection == DialSelection::Next && selected != ready.end()) ++selected;
            if (selected == ready.end()) selected = ready.begin();
        }
        current = *selected;
    }
    sync_dialer_customer(current);
    auto number = current ? current->number : L"";
    if (app.dial_selected != number) {
        app.dial_selected = number;
        for (HWND choice : app.dial_outcomes) Button_SetCheck(choice, BST_UNCHECKED);
        show_callback_fields();
    }
    for (HWND control : {app.dial_notes, app.dial_building})
        enable(control, current != nullptr);
    for (HWND control : app.dial_outcomes) enable(control, current && !app.phone_call);
    enable(app.dial_save, current && !app.phone_call);
    enable(app.dial_open, current && !app.phone_call && !app.text_send && !app.settings.safe_mode);
    enable(app.dial_send_text, current && !app.phone_call && !app.text_send && !app.dial_template_files.empty());
    enable(app.dial_template, !app.text_send && !app.dial_template_files.empty());
    enable(app.dial_trigger, app.settings.dial_auto_text);
    enable(app.dial_next, ready.size() > 1 && !app.phone_call && !app.dial_test_mode);
    enable(app.dial_test_check, !app.phone_call && !app.text_send);
    enable(app.dial_first_recycles, !app.phone_call);
    enable(app.dial_first_recycles_d, !app.phone_call);
    enable(app.dial_sort_button, app.dial_contacts_loaded && !app.phone_call);
    set_text(app.dial_sort_button, app.least_contacted ? L"Restore queue order" : L"Sort by least contacted");
    set_text(app.dial_counts, std::to_wstring(ready.size()) + L" ready    ·    " +
             std::to_wstring(callbacks) + L" callbacks due    ·    " + std::to_wstring(scheduled) + L" scheduled" +
             (app.settings.dial_first_recycles || app.settings.dial_first_recycles_d ?
              L"    ·    " + std::to_wstring(first_count) + L" recycles first" : L""));
    set_text(app.dial_schedule, !app.dial_activity_warning.empty() ? app.dial_activity_warning :
             scheduled ? L"Next scheduled  " + dial_due_text(app.dial_next_due) : L"");
    if (!current) {
        const wchar_t* message = app.dial_test_mode ? L"Test customer not in leads.csv" :
                                 !app.dial_history_ok ? L"Dialer history could not be read" :
                                 !app.leads_readable ? L"Could not read leads.csv" : L"No leads ready";
        set_text(app.dial_name, message);
        set_text(app.dial_contact_line, L"");
        set_text(app.dial_details, scheduled ? L"Scheduled leads return to the queue when due." : L"");
        set_text(app.dial_last, L"");
        return;
    }
    const Lead& lead = *current->lead;
    set_text(app.dial_name, lead_name(lead));
    const auto counts = contact_count(number);
    if (app.dial_contacts_loaded) {
        wstring calls = L"Called " + std::to_wstring(counts.call_attempts);
        if (counts.call_attempts != counts.calls)
            calls += L" (" + std::to_wstring(counts.calls) + L" over 5s)";
        wstring texts = counts.text_attempts ? L"Texted " + std::to_wstring(counts.texts) : L"No texts in history";
        if (counts.text_attempts != counts.texts)
            texts += L" (" + std::to_wstring(counts.text_attempts) + L" attempts)";
        set_text(app.dial_contact_line, calls + L"  ·  " + texts);
    } else {
        set_text(app.dial_contact_line, app.dial_contacts_reading ? L"Loading contact counts…" : L"Contact counts unavailable");
    }
    set_text(app.dial_details, lead_summary(lead, false));
    auto history = app.dial_history.find(number);
    if (history != app.dial_history.end()) {
        const auto& last = history->second.back();
        set_text(app.dial_last, wstring(L"Last outcome  ") + dial_outcome_label(last.outcome) + L" · " +
                 std::to_wstring(history->second.size()) + L" logged");
    } else {
        set_text(app.dial_last, current->callback ? L"Callback from your lead list" : L"");
    }
}

static void rebuild_dial_queue() {
    if (app.dial_tab < 0) return;
    app.dial_test_lead = find_test_lead();
    app.dial_queue = app.leads_readable && app.dial_history_ok ?
        dial_queue(app.records, app.dial_history, app.settings.skip_canada) : std::vector<DialLead>{};
    refresh_dialer();
}

static void dial_pick_outcome() {
    show_callback_fields();
    set_text(app.dial_message, L"");
    if (dial_outcome_choice() != (int)DialOutcome::Callback) return;
    auto next_hour = std::time(nullptr) + 3600;
    std::tm local{};
    if (localtime_s(&local, &next_hour) != 0) return;
    SYSTEMTIME date{};
    date.wYear = (WORD)(1900 + local.tm_year);
    date.wMonth = (WORD)(local.tm_mon + 1);
    date.wDay = (WORD)local.tm_mday;
    date.wHour = (WORD)local.tm_hour;
    date.wMinute = (WORD)local.tm_min;
    DateTime_SetSystemtime(app.dial_date, GDT_VALID, &date);
    DateTime_SetSystemtime(app.dial_time, GDT_VALID, &date);
}

static void dial_save_outcome() {
    const auto* current = current_dial_lead();
    if (!current || app.phone_call) return;
    auto choice = dial_outcome_choice();
    if (choice < 0) {
        set_text(app.dial_message, L"Choose a call outcome.");
        return;
    }
    auto outcome = (DialOutcome)choice;
    const long long now = std::time(nullptr);
    long long due = 0;
    if (outcome == DialOutcome::NoAnswer || outcome == DialOutcome::Voicemail) due = now + 24 * 60 * 60;
    if (outcome == DialOutcome::Callback) {
        SYSTEMTIME date{}, time{};
        if (DateTime_GetSystemtime(app.dial_date, &date) == GDT_VALID &&
            DateTime_GetSystemtime(app.dial_time, &time) == GDT_VALID) {
            date.wHour = time.wHour;
            date.wMinute = time.wMinute;
            due = dial_local_time(date).value_or(0);
        }
        if (due <= now) {
            set_text(app.dial_message, L"Enter a valid future date and time.");
            return;
        }
    }
    if (app.dial_test_mode) {
        wstring saved = L"Test customer: " + wstring(dial_outcome_label(outcome)) + L" not saved to the dialer history.";
        set_text(app.dial_message, saved);
        if (auto_text_for(outcome)) dial_send_text(current->number, lead_name(*current->lead), saved + L"  ", true);
        return;
    }
    const wstring saved_number = current->number, saved_name = lead_name(*current->lead);
    auto [history, inserted] = app.dial_history.try_emplace(current->number);
    history->second.push_back({outcome, now, due});
    if (!save_dial_history(dial_history_path(), app.dial_history)) {
        if (inserted) app.dial_history.erase(history);
        else history->second.pop_back();
        set_text(app.dial_message, L"Could not save the outcome. Try again.");
        return;
    }
    rebuild_dial_queue();
    wstring saved = due ? L"Saved. Due " + dial_due_text(due) + L"." :
                    wstring(dial_outcome_label(outcome)) + L" saved. Lead removed from queue.";
    set_text(app.dial_message, saved);
    if (auto_text_for(outcome)) dial_send_text(saved_number, saved_name, saved + L"  ");
}

// ---------------------------------------------------------------- Text drop (data\text_templates)

static wstring templates_folder() { return paths().root + L"\\data\\text_templates"; }

// "looked_into_followup.txt" shows as "Looked into followup".
static wstring template_title(const wstring& file) {
    wstring title = file.substr(0, file.size() - 4);
    for (auto& ch : title)
        if (ch == L'_' || ch == L'-') ch = L' ';
    if (!title.empty()) title[0] = towupper(title[0]);
    return title;
}

static wstring chosen_template() {
    auto k = SendMessageW(app.dial_template, CB_GETCURSEL, 0, 0);
    return k >= 0 && k < (LRESULT)app.dial_template_files.size() ? app.dial_template_files[k] : L"";
}

// Fills the template list from the folder, keeping the choice (or the one saved in the settings).
static void load_text_templates() {
    if (!app.dial_template) return;
    wstring keep = chosen_template();
    if (keep.empty()) keep = app.settings.dial_text_template;
    std::vector<wstring> files;
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW((templates_folder() + L"\\*.txt").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(found.cFileName);
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    std::sort(files.begin(), files.end(), [](const wstring& a, const wstring& b) { return lower(a) < lower(b); });
    if (files == app.dial_template_files && SendMessageW(app.dial_template, CB_GETCOUNT, 0, 0) == (LRESULT)max<size_t>(files.size(), 1))
        return;
    app.dial_template_files = files;
    SendMessageW(app.dial_template, CB_RESETCONTENT, 0, 0);
    int select = 0;
    for (size_t k = 0; k < files.size(); ++k) {
        SendMessageW(app.dial_template, CB_ADDSTRING, 0, (LPARAM)template_title(files[k]).c_str());
        if (lower(files[k]) == lower(keep)) select = (int)k;
    }
    if (files.empty()) SendMessageW(app.dial_template, CB_ADDSTRING, 0, (LPARAM)L"No templates in data\\text_templates");
    SendMessageW(app.dial_template, CB_SETCURSEL, select, 0);
}

// Saves Auto text, the trigger and the chosen template (also kept in app.pending, which the Settings tab applies).
static void save_text_drop_settings() {
    Settings updated = app.settings;
    updated.dial_auto_text = Button_GetCheck(app.dial_auto_text) == BST_CHECKED;
    auto trigger = SendMessageW(app.dial_trigger, CB_GETCURSEL, 0, 0);
    updated.dial_text_trigger = trigger >= 0 && trigger <= 2 ? (int)trigger : 0;
    if (!app.dial_template_files.empty()) updated.dial_text_template = chosen_template();
    if (!save_settings(updated)) {
        set_text(app.dial_message, L"Could not save the Text drop settings.");
        return;
    }
    for (Settings* s : {&app.settings, &app.pending}) {
        s->dial_auto_text = updated.dial_auto_text;
        s->dial_text_trigger = updated.dial_text_trigger;
        s->dial_text_template = updated.dial_text_template;
    }
    enable(app.dial_trigger, updated.dial_auto_text);
}

// Whether Auto text sends for this outcome.
static bool auto_text_for(DialOutcome outcome) {
    if (!app.settings.dial_auto_text) return false;
    switch (app.settings.dial_text_trigger) {
        case 1: return outcome == DialOutcome::NoAnswer;
        case 2: return outcome == DialOutcome::Voicemail;
        default: return outcome == DialOutcome::NoAnswer || outcome == DialOutcome::Voicemail;
    }
}

// Sends the chosen template to one lead with rc_dialer_text.py. before goes ahead of the progress (the saved outcome).
// With test (Test customer on), the text is not remembered as sent, so it can be sent again.
static bool dial_send_text(const wstring& number, const wstring& name, const wstring& before, bool test) {
    if (app.text_send || app.phone_call) return false;
    wstring file = chosen_template();
    if (file.empty()) {
        set_text(app.dial_message, before + L"No text template to send. Add a .txt file to data\\text_templates.");
        return false;
    }
    wstring key = number + L"|" + lower(file), title = template_title(file);
    if (test) key.clear();
    if (!test && app.dial_texts_sent.count(key)) {
        set_text(app.dial_message, before + L"\"" + title + L"\" was already sent to this lead. Not sent again.");
        return false;
    }
    wstring error;
    std::vector<wstring> flags = {L"--live"};
    auto process = start_process(python_command(paths().scripts + L"\\rc_dialer_text.py", flags),
                                 CREATE_NO_WINDOW, true, true, error);
    if (!process) {
        set_text(app.dial_message, before + L"Could not start the text. " + error);
        return false;
    }
    write_input(*process, to_utf8(number + L"\n" + name + L"\n" + templates_folder() + L"\\" + file + L"\n"));
    process->close_input();
    app.text_send = process;
    refresh_dialer();
    set_text(app.dial_message, before + L"Sending \"" + title + L"\"" + (test ? L" to the test customer…" : L"…"));
    run_in_background([process, key, title, before] {
        wstring last;
        bool sent = false;
        DWORD code = read_lines(*process, [&](const wstring& line) {
            if (line == L"TEXT_SENT") {
                sent = true;
                return;
            }
            if (trim(line).empty()) return;
            last = line;
            ui_post([before, line] { set_text(app.dial_message, before + L"Text: " + line); });
        });
        ui_post([process, key, title, before, last, code, sent] {
            CloseHandle(process->out);
            CloseHandle(process->process);
            app.text_send.reset();
            if (sent && !key.empty()) {
                app.dial_texts_sent.insert(key);
                app.dial_contacts_due = 0;
                request_contact_counts();
            }
            refresh_dialer();
            set_text(app.dial_message, before + (sent ? L"Text sent: \"" + title + L"\"" + (key.empty() ? L" to the test customer." : L".") :
                                                 !code && !last.empty() ? last :
                                                 last.empty() ? wstring(L"The text was not sent.") : L"Text not sent. " + last));
        });
    });
    return true;
}

static void set_autodial(bool enabled) {
    app.dial_auto_next = enabled;
    app.dial_auto_attempted.clear();
    Button_SetCheck(app.dial_autonext, enabled ? BST_CHECKED : BST_UNCHECKED);
}

static void dial_call() {
    if (app.phone_call || app.text_send || app.settings.safe_mode) return;
    const auto selected = app.dial_selected;
    refresh_leads();
    const auto* current = current_dial_lead();
    if (!current || !app.leads_readable) return;
    if (current->number != selected) {
        set_text(app.dial_message, L"The lead queue changed. Review the selected lead and click Call again.");
        return;
    }
    wstring error;
    auto args = python_command(paths().scripts + L"\\rc_phone_call.py", {current->number});
    auto process = start_process(args, CREATE_NO_WINDOW, true, true, error);
    if (!process) {
        set_text(app.dial_message, L"Could not start the RingCentral phone action. " + error);
        return;
    }
    app.phone_call = process;
    app.headset.set_phone_active(true);
    refresh_dialer();
    set_text(app.dial_message, L"Opening the RingCentral keypad. Dialing with Enter…");
    run_in_background([process, selected] {
        wstring last;
        bool ended = false;
        DWORD code = read_lines(*process, [&](const wstring& line) {
            if (line == L"PHONE_CALL_ENDED") {
                ended = true;
                return;
            }
            last = line;
            ui_post([line] { set_text(app.dial_message, line); });
        });
        ui_post([process, last, code, selected, ended] {
            process->close_input();
            CloseHandle(process->out);
            CloseHandle(process->process);
            app.phone_call.reset();
            app.headset.set_phone_active(false);
            app.dial_contacts_due = 0;
            request_contact_counts();
            refresh_dialer();
            if (code && last.empty()) set_text(app.dial_message, L"The RingCentral phone action stopped.");
            if (!code && ended && app.dial_auto_next && !app.settings.safe_mode) {
                app.dial_auto_attempted.insert(selected);
                refresh_leads();
                refresh_dialer(DialSelection::Untried);
                if (!app.dial_selected.empty() && !app.dial_auto_attempted.count(app.dial_selected)) {
                    dial_call();
                    return;
                }
                set_autodial(false);
                set_text(app.dial_message, L"Autodial finished. No untried leads are ready.");
            }
        });
    });
}

// The leads button shows the chosen CSV's file name.
static void show_leads_file() {
    wstring file = chosen_leads();
    size_t slash = file.find_last_of(L"\\/");
    if (slash != wstring::npos) file = file.substr(slash + 1);
    if (file.size() > 16) file = file.substr(0, 14) + L"…";
    set_text(app.dial_leads_button, L"Leads: " + file);
}

// Windows' Open box for a .csv; the queue, notes and Building list then use it. Picking leads.csv goes back to the default.
static void choose_leads_file() {
    if (app.phone_call) return;
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dialog = nullptr;
    wstring picked_path;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
        dialog->SetTitle(L"Leads file for My Dialer");
        COMDLG_FILTERSPEC types[] = {{L"Leads CSV (*.csv)", L"*.csv"}};
        dialog->SetFileTypes(1, types);
        wstring current = chosen_leads();
        size_t slash = current.find_last_of(L"\\/");
        IShellItem* where = nullptr;
        if (slash != wstring::npos &&
            SUCCEEDED(SHCreateItemFromParsingName(current.substr(0, slash).c_str(), nullptr, IID_PPV_ARGS(&where)))) {
            dialog->SetFolder(where);
            where->Release();
        }
        IShellItem* picked = nullptr;
        if (SUCCEEDED(dialog->Show(app.window)) && SUCCEEDED(dialog->GetResult(&picked))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(picked->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                picked_path = path;
                CoTaskMemFree(path);
            }
            picked->Release();
        }
        dialog->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    if (picked_path.empty()) return;

    std::vector<Lead> records;
    string data;
    wstring error;
    if (!read_file(picked_path, data) || !parse_leads(data, records, error)) {
        set_text(app.dial_message, L"Not a leads file (needs leads.csv's columns): " + picked_path);
        return;
    }
    Settings updated = app.settings;
    updated.leads_file = _wcsicmp(picked_path.c_str(), paths().leads.c_str()) == 0 ? L"" : picked_path;
    if (!save_settings(updated)) {
        set_text(app.dial_message, L"Could not save settings.json.");
        return;
    }
    app.settings.leads_file = app.pending.leads_file = updated.leads_file;
    app.leads_seen = false;  // Read the new file now.
    show_leads_file();
    refresh_leads();
    set_text(app.dial_message, L"Using " + picked_path + L" (" + std::to_wstring(records.size()) + L" leads).");
    log_line(L"Dialer", L"Leads file: " + picked_path);
}

static void build_dialer() {
    app.dial_tab = (int)app.pages.size();
    HWND page = new_page(L"My Dialer");
    const int W = PAGE_W;
    app.dial_leads_button = button(page, L"", 0, 0, 144, 27, ID_DIAL_LEADS_FILE, false);
    show_leads_file();
    app.dial_test_check = make(page, L"BUTTON", L"Test customer", BS_AUTOCHECKBOX | WS_TABSTOP,
                               150, 0, 120, 22, ID_DIAL_TEST_MODE, app.fonts.normal);
    app.dial_sort_button = button(page, L"Sort by least contacted", 284, 0, 182, 27, ID_DIAL_SORT, false);
    app.dial_counts = label(page, L"", 0, 26, W, 18);
    app.dial_schedule = label(page, L"", 0, 47, 240, 20, true);
    app.dial_first_recycles = make(page, L"BUTTON", L"Recycles first", BS_AUTOCHECKBOX | WS_TABSTOP,
                                   246, 45, 106, 22, ID_DIAL_FIRST_RECYCLES, app.fonts.normal);
    app.dial_first_recycles_d = make(page, L"BUTTON", L"Recycles d first", BS_AUTOCHECKBOX | WS_TABSTOP,
                                     356, 45, 110, 22, ID_DIAL_FIRST_RECYCLES_D, app.fonts.normal);
    Button_SetCheck(app.dial_first_recycles, app.settings.dial_first_recycles ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(app.dial_first_recycles_d, app.settings.dial_first_recycles_d ? BST_CHECKED : BST_UNCHECKED);
    make(page, L"STATIC", L"", SS_ETCHEDHORZ, 0, 75, W, 2, -1, app.fonts.normal);
    app.dial_name = label(page, L"", 0, 88, W, 42);
    SendMessageW(app.dial_name, WM_SETFONT, (WPARAM)app.fonts.lead_name, TRUE);  // Twice the size of the other headings.
    app.dial_contact_line = label(page, L"", 0, 133, W, 18);
    app.dial_details = label(page, L"", 0, 155, W, 22);
    app.dial_last = label(page, L"", 0, 178, W, 20, true);
    app.dial_open = button(page, L"Call in RingCentral", 0, 202, 230, 35, ID_MY_DIAL);
    app.dial_next = button(page, L"Skip for now", 238, 202, 228, 35, ID_DIAL_NEXT, false);
    app.dial_notes = button(page, L"Lead notes", 0, 244, 112, 27, ID_DIAL_NOTES, false);
    app.dial_building = button(page, L"Open Building", 120, 244, 110, 27, ID_DIAL_BUILDING, false);
    app.dial_sync_building = make(page, L"BUTTON", L"Sync to Building", BS_AUTOCHECKBOX | WS_TABSTOP,
                                240, 244, 120, 27, ID_DIAL_SYNC_BUILDING, app.fonts.normal);
    show_dial_sync_setting();

    // Text drop: a template from data\text_templates, sent now or after a matching call outcome.
    make(page, L"STATIC", L"", SS_ETCHEDHORZ, 0, 285, W, 2, -1, app.fonts.normal);
    label(page, L"Text drop", 0, 297, 200, 20, false, true);
    app.dial_auto_text = make(page, L"BUTTON", L"Auto text", BS_AUTOCHECKBOX | WS_TABSTOP,
                              380, 295, 86, 22, ID_DIAL_AUTO_TEXT, app.fonts.normal);
    Button_SetCheck(app.dial_auto_text, app.settings.dial_auto_text ? BST_CHECKED : BST_UNCHECKED);
    app.dial_template = make(page, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                             0, 324, 348, 200, ID_DIAL_TEMPLATE, app.fonts.normal);
    app.dial_send_text = button(page, L"Send now", 358, 322, 108, 27, ID_DIAL_SEND_TEXT, false);
    app.dial_trigger_label = label(page, L"Automatically drop on", 0, 363, 140, 20);
    app.dial_trigger = make(page, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                            148, 358, 318, 120, ID_DIAL_TRIGGER, app.fonts.normal);
    for (const wchar_t* trigger : {L"No answer / Voicemail", L"No answer only", L"Voicemail only"})
        SendMessageW(app.dial_trigger, CB_ADDSTRING, 0, (LPARAM)trigger);
    SendMessageW(app.dial_trigger, CB_SETCURSEL, app.settings.dial_text_trigger, 0);
    load_text_templates();

    make(page, L"STATIC", L"", SS_ETCHEDHORZ, 0, 395, W, 2, -1, app.fonts.normal);
    label(page, L"Call outcome", 0, 407, 200, 20, false, true);
    app.dial_autonext = make(page, L"BUTTON", L"Autodial", BS_AUTOCHECKBOX | WS_TABSTOP,
                             380, 405, 86, 22, ID_DIAL_AUTONEXT, app.fonts.normal);
    for (int i = 0; i <= (int)DialOutcome::DoNotCall; ++i)  // A row of buttons; the pressed one is the outcome.
        app.dial_outcomes[i] = make(page, L"BUTTON", dial_outcome_label((DialOutcome)i),
                                    BS_AUTORADIOBUTTON | BS_PUSHLIKE | WS_TABSTOP | (i ? 0 : WS_GROUP),
                                    i * 94, 435, 88, 30, ID_DIAL_OUTCOME_BUTTON + i, app.fonts.normal);
    app.dial_save = button(page, L"Save and next lead", 238, 473, 228, 35, ID_DIAL_SAVE);
    app.dial_date_label = label(page, L"Callback (local time)", 0, 521, 135, 20);
    app.dial_date = make(page, DATETIMEPICK_CLASSW, L"", DTS_SHORTDATEFORMAT | WS_TABSTOP,
                         137, 516, 133, 27, ID_DIAL_DATE, app.fonts.normal);
    app.dial_time = make(page, DATETIMEPICK_CLASSW, L"", DTS_TIMEFORMAT | WS_TABSTOP,
                         278, 516, 135, 27, ID_DIAL_TIME, app.fonts.normal);
    app.dial_message = label(page, L"", 0, 553, W, 34);
    app.page_heights.push_back(587);
    show_callback_fields();
    app.dial_history_ok = load_dial_history(dial_history_path(), app.dial_history);
    refresh_dialer();
}

// ================================================================ Settings > Paths
// Files and folders the ACT pricing uses. Empty means the default (shown gray in the box); saved in settings.json.

struct PathSetting { const wchar_t* name; const wchar_t* about; bool folder; wstring Settings::*value; };
static const PathSetting PATH_SETTINGS[] = {
    {L"Quote template", L"The Word file (.docx) ACT fills in for the quote.", false, &Settings::quote_template},
    {L"Quotes folder", L"Each customer's quote folder (picture, full page, PDF) is made in here.", true, &Settings::quote_folder},
};
static const int PATH_COUNT = 2;

static wstring documents_folder() {
    PWSTR found = nullptr;
    wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &found))) path = found;
    CoTaskMemFree(found);
    return path;
}

// What act.exe uses when the setting is empty.
static wstring default_path(int k) {
    return k == 0 ? paths().root + L"\\data\\Clearance Quote Jeffs version.docx"
                  : documents_folder() + L"\\ACT Dimensions\\Quotes";
}

static bool is_folder(const wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// Checks the boxes, then saves them. Empty boxes go back to the defaults.
static void save_paths() {
    Settings updated = app.settings;
    for (int k = 0; k < PATH_COUNT; ++k) {
        wstring path = trim(text_of(app.path_edits[k]));
        if (path.size() >= 2 && path.front() == L'"' && path.back() == L'"') path = path.substr(1, path.size() - 2);
        const PathSetting& s = PATH_SETTINGS[k];
        if (!path.empty()) {
            if (s.folder ? !is_folder(path) : !file_exists(path)) {
                set_text(app.paths_message, wstring(s.name) + L": not found: " + path + L". Nothing was saved.");
                return;
            }
            if (!s.folder && _wcsicmp(path.substr(path.size() >= 5 ? path.size() - 5 : 0).c_str(), L".docx") != 0) {
                set_text(app.paths_message, L"Quote template must be a .docx file. Nothing was saved.");
                return;
            }
        }
        updated.*s.value = path;
    }
    if (!save_settings(updated)) {
        set_text(app.paths_message, L"Could not save settings.json.");
        return;
    }
    for (Settings* each : {&app.settings, &app.pending})
        for (const PathSetting& s : PATH_SETTINGS) (*each).*s.value = updated.*s.value;
    set_text(app.paths_message, L"Saved. The next M Model, CC or Carport quote uses these.");
    log_line(L"Settings", L"Paths: template \"" + updated.quote_template + L"\", quotes folder \"" + updated.quote_folder + L"\"");
}

// Windows' own Open box: a .docx file, or a folder.
static void browse_path(int k) {
    const PathSetting& s = PATH_SETTINGS[k];
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (s.folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
        dialog->SetTitle(s.name);
        if (!s.folder) {
            COMDLG_FILTERSPEC types[] = {{L"Word document (*.docx)", L"*.docx"}};
            dialog->SetFileTypes(1, types);
        }
        wstring current = trim(text_of(app.path_edits[k]));
        if (current.empty()) current = default_path(k);
        wstring start = s.folder ? current : current.substr(0, current.find_last_of(L"\\/") == wstring::npos ? 0 : current.find_last_of(L"\\/"));
        IShellItem* where = nullptr;
        if (!start.empty() && SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&where)))) {
            dialog->SetFolder(where);
            where->Release();
        }
        IShellItem* picked = nullptr;
        if (SUCCEEDED(dialog->Show(app.window)) && SUCCEEDED(dialog->GetResult(&picked))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(picked->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                SetWindowTextW(app.path_edits[k], path);
                CoTaskMemFree(path);
                save_paths();
            }
            picked->Release();
        }
        dialog->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

// Settings > Paths on this page from y. Returns the y below it.
static int build_paths(HWND page, int y) {
    const int W = PAGE_W, BROWSE = 70, RESET = 64, GAP = 6;
    label(page, L"Paths", 0, y, W, 20, false, true);
    y += 24;
    for (int k = 0; k < PATH_COUNT; ++k) {
        const PathSetting& s = PATH_SETTINGS[k];
        label(page, s.name, 0, y, W, 18);
        y += 19;
        app.path_edits[k] = edit(page, 0, y, W - BROWSE - RESET - 2 * GAP, 24, ID_PATH_EDIT + k);
        SetWindowTextW(app.path_edits[k], (app.settings.*s.value).c_str());
        wstring cue = L"Default: " + default_path(k);
        SendMessageW(app.path_edits[k], EM_SETCUEBANNER, TRUE, (LPARAM)cue.c_str());
        button(page, L"Browse...", W - BROWSE - RESET - GAP, y - 1, BROWSE, 26, ID_PATH_BROWSE + k, false);
        button(page, L"Default", W - RESET, y - 1, RESET, 26, ID_PATH_DEFAULT + k, false);
        y += 27;
        label(page, s.about, 0, y, W, 17, true);
        y += 24;
    }
    app.paths_message = label(page, L"Empty means the default, shown gray in the box.", 0, y, W - 100 - GAP, 34, true);
    button(page, L"Save", W - 100, y, 100, 30, ID_PATHS_SAVE);
    return y + 36;
}

// One action button and the text under it. Returns the y below it.
static int action_block(HWND page, const wstring& key, int x, int y, int w, int caption_lines) {
    const Action& action = ACTIONS[action_index(key)];
    app.buttons[key] = button(page, action.title, x, y, w, 36, ID_ACTION + action_index(key));
    int h = 17 * caption_lines;
    app.captions[key] = label(page, action.description, 0, y + 39, 466, h);
    app.messages[key] = action.description;
    return y + 39 + h + 10;
}

static void build(HWND window) {
    app.window = window;
    app.dpi = GetDpiForWindow(window);
    auto font = [&](int points, int weight) {
        return CreateFontW(-MulDiv(points, app.dpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                           CLEARTYPE_QUALITY, 0, L"Segoe UI");
    };
    app.fonts = {font(9, FW_NORMAL), font(10, FW_SEMIBOLD), font(10, FW_SEMIBOLD), font(21, FW_MEDIUM),
                 font(20, FW_SEMIBOLD)};

    const int W = PAGE_W, LEFT = MARGIN;
    // The name large, then the version small and gray on the same baseline.
    app.title = label(window, APP_TITLE, LEFT, 8, W, 40);
    SendMessageW(app.title, WM_SETFONT, (WPARAM)app.fonts.title, TRUE);
    int title_w = 200;
    if (HDC dc = GetDC(window)) {
        HGDIOBJ old = SelectObject(dc, app.fonts.title);
        SIZE size{};
        if (GetTextExtentPoint32W(dc, APP_TITLE, (int)wcslen(APP_TITLE), &size)) title_w = MulDiv(size.cx, 96, app.dpi);
        SelectObject(dc, old);
        ReleaseDC(window, dc);
    }
    SetWindowPos(app.title, nullptr, 0, 0, app.S(title_w + 2), app.S(40), SWP_NOMOVE | SWP_NOZORDER);
    label(window, APP_VERSION, LEFT + title_w + 8, 24, 80, 18, true);
    if (ACTPILOT) {  // Top right, one row on the version's line: ● Vault  ● M Model  ● CC  ● Carport (check_status).
        app.dot_font = font(10, FW_NORMAL);
        app.status_tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                                          0, 0, 0, 0, window, nullptr, app.instance, nullptr);
        static const wchar_t* const first[] = {L"Connecting to Vault…", L"M Model: checking ACT…",
                                               L"CC: checking ACT…", L"Carport: checking ACT…"};
        int x = LEFT + W + 20;  // Laid out right to left, each item as wide as its label.
        for (int i = STATUS_COUNT - 1; i >= 0; --i) {
            int text_w = 40;
            if (HDC dc = GetDC(window)) {
                HGDIOBJ old = SelectObject(dc, app.fonts.normal);
                SIZE size{};
                if (GetTextExtentPoint32W(dc, STATUS_LABELS[i], (int)wcslen(STATUS_LABELS[i]), &size))
                    text_w = MulDiv(size.cx, 96, app.dpi) + 2;
                SelectObject(dc, old);
                ReleaseDC(window, dc);
            }
            x -= text_w;
            app.status[i].text = label(window, STATUS_LABELS[i], x, 26, text_w, 16, false, false, SS_LEFT | SS_NOTIFY);
            x -= 13;
            app.status[i].dot = label(window, L"●", x, 24, 12, 18, false, false, SS_CENTER | SS_NOTIFY);
            SendMessageW(app.status[i].dot, WM_SETFONT, (WPARAM)app.dot_font, TRUE);
            x -= 12;  // Space before the next item.
            for (HWND part : {app.status[i].dot, app.status[i].text}) {
                TOOLINFOW tip{sizeof tip, TTF_IDISHWND | TTF_SUBCLASS, window, (UINT_PTR)part};
                tip.lpszText = const_cast<wchar_t*>(first[i]);
                SendMessageW(app.status_tips, TTM_ADDTOOLW, 0, (LPARAM)&tip);
            }
            set_status(i, false, first[i]);
        }
    }
    app.tabs = make(window, WC_TABCONTROLW, L"", WS_TABSTOP | WS_CLIPSIBLINGS, LEFT, TABS_TOP, W + 20, 100, ID_TABS, app.fonts.normal);

    // ---- Main
    HWND page = nullptr;
    int y = 0;
    if (!BUILDING_ONLY) {
    page = new_page(L"Main");
    app.buttons[L"auto"] = button(page, ACTIONS[0].title, 0, y, W / 2 - 3, 36, ID_ACTION);
    app.notes_button = button(page, L"Add/edit notes", W / 2 + 3, y, W / 2 - 3, 36, ID_NOTES);
    app.captions[L"auto"] = label(page, L"", 0, y + 39, W, 34);
    app.messages[L"auto"] = ACTIONS[0].description;
    y += 39 + 34 + 10;
    y = action_block(page, L"active", 0, y, W, 2);
    y = action_block(page, L"voicemail", 0, y, W, 3);
    y = action_block(page, L"forcedrop", 0, y, W, 2);
    y = action_block(page, L"dial", 0, y, W, 2);
    app.page_heights.push_back(y - 10);
    }

    // ---- Building (laid out as in the mockup: label | field | button rows, values beside their names)
    page = new_page(L"Building");
    const int FIELD = 108, GAP = 8;
    label(page, L"Customer", 0, 4, 100, 18);
    app.customer_edit = edit(page, FIELD, 0, W - FIELD, 24, ID_CUSTOMER);
    app.customer_details = label(page, L"", FIELD, 26, W - FIELD, 16, true);
    label(page, L"ZIP or address", 0, 48, 100, 18);
    app.asce_edit = edit(page, FIELD, 44, W - FIELD - 96 - GAP, 24, ID_ASCE_QUERY);
    app.asce_button = button(page, L"Search", W - 96, 43, 96, 26, ID_ASCE_SEARCH, false);
    y = 78;
    const wchar_t* heads[] = {L"Location", L"Wind", L"Snow"};
    int columns[][3] = {{0, 229, 56}, {237, 114, 34}, {359, 107, 34}};  // x, width, name width
    for (int k = 0; k < 3; ++k) {
        label(page, heads[k], columns[k][0], y, columns[k][2], 18, true);
        app.asce_values[k] = label(page, L"\u2014", columns[k][0] + columns[k][2] + 6, y, columns[k][1] - columns[k][2] - 6, 18,
                                   false, false, SS_LEFT | SS_ENDELLIPSIS);
    }
    y += 20;
    app.asce_message = label(page, L"", 0, y, W, 16, true);
    y += 20;
    {
    int third = (W - 2 * GAP) / 3;
    for (int k = 0; k < 3; ++k) {
        int x = k * (third + GAP);
        label(page, SIZE_NAMES[k], x, y + 4, 42, 18, true);
        app.size_edits[k] = edit(page, x + 46, y, third - 46, 24, ID_SIZE + k);
    }
    y += 32;
    if (BUILDING_ONLY) {  // Carport: the ACT job whose Project Notes say CAR.
        app.act_buttons[0] = button(page, L"M Model", 0, y, third, 30, ID_M_MODEL);
        app.act_buttons[1] = button(page, L"CC", third + GAP, y, third, 30, ID_CC);
        app.act_buttons[2] = button(page, L"Carport", 2 * (third + GAP), y, W - 2 * (third + GAP), 30, ID_CARPORT);
    } else {
        int quarter = (W - 3 * GAP) / 4;
        app.act_buttons[0] = button(page, L"M Model", 0, y, quarter, 30, ID_M_MODEL);
        app.act_buttons[1] = button(page, L"CC", quarter + GAP, y, quarter, 30, ID_CC);
        app.act_buttons[2] = button(page, L"Carport", 2 * (quarter + GAP), y, quarter, 30, ID_CARPORT);
        app.future_button = button(page, L"Future", 3 * (quarter + GAP), y, W - 3 * (quarter + GAP), 30, ID_FUTURE);
    }
    y += 38;
    int first = W * 2 / 5, money = (W - first) / 2;
    label(page, L"Price", first, y, money - 4, 22, true, false, SS_RIGHT);
    label(page, L"25% deposit", first + money, y, money - 4, 22, true, false, SS_RIGHT);
    y += 22;
    for (int row = 0; row < 3; ++row) {
        label(page, PRICES[row].label, 4, y, first - 4, 22, true);
        app.price_labels[row][0] = label(page, L"\u2014", first, y, money - 4, 22, false, false, SS_RIGHT);
        app.price_labels[row][1] = label(page, L"\u2014", first + money, y, money - 4, 22, false, false, SS_RIGHT);
        y += 22;
    }
    y += 4;
    app.act_message = label(page, L"", 0, y, W, 32, true);
    y += 32;
    if (ACTPILOT) {
        app.vault_message = label(page, L"Vault: checking...", 0, y, W, 18, true);
        y += 22;
    }
    if (!BUILDING_ONLY) {  // The consumer build has no texting: no text message or Send pics.
        app.text_message = label(page, L"", 0, y, W, 32, true);
        y += 32;
    }
    app.building_bottom = y;
    if (!BUILDING_ONLY) {
        app.send_button = button(page, L"Send pics", 0, y, W, 30, ID_SEND_PICS);
        show(app.send_button, false);
    }
    app.quote_view = make(page, L"STATIC", L"", SS_BITMAP | SS_NOTIFY, 0, y, 10, 10, ID_QUOTE, app.fonts.normal);
    show(app.quote_view, false);
    app.page_heights.push_back(y);  // Grows while Send pics or the picture shows (building_height).
    }
    app.customer_list = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_BORDER | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 0, 0, 10, 10,
                                        window, (HMENU)ID_CUSTOMER_LIST, app.instance, nullptr);
    SendMessageW(app.customer_list, WM_SETFONT, (WPARAM)app.fonts.normal, TRUE);

    // ---- Settings
    app.settings = app.pending = load_settings();
    if (BUILDING_ONLY) {
        page = new_page(L"Settings");
        app.page_heights.push_back(build_paths(page, 0));
    }
    if (!BUILDING_ONLY) {
    page = new_page(L"Settings");
    label(page, L"RingCentral is in:", 0, 3, 115, 20);
    app.desktop_radio = make(page, L"BUTTON", L"Desktop app", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, 120, 0, 105, 24,
                             ID_DESKTOP, app.fonts.normal);
    app.edge_radio = make(page, L"BUTTON", L"Edge", BS_AUTORADIOBUTTON, 230, 0, 70, 24, ID_EDGE, app.fonts.normal);
    Button_SetCheck(app.settings.use_edge ? app.edge_radio : app.desktop_radio, BST_CHECKED);
    y = 34;
    for (int k = 0; k < FLAG_COUNT; ++k) {
        app.flag_buttons[k] = make(page, L"BUTTON", FLAG_LABELS[k], BS_OWNERDRAW | WS_TABSTOP, 0, y, W, 24, ID_FLAG + k,
                                   app.fonts.normal);
        y += 28;
    }
    app.canada_status = label(page, L"", 22, y, W - 22, 34, true);
    y += 40;
    label(page, L"Start dialing countdown (seconds)", 0, y + 3, 210, 20);
    app.countdown_edit = edit(page, 215, y, 50, 24, ID_COUNTDOWN, ES_NUMBER);
    HWND spin = CreateWindowExW(0, UPDOWN_CLASSW, L"", WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS |
                                UDS_NOTHOUSANDS, 0, 0, 0, 0, page, nullptr, app.instance, nullptr);
    SendMessageW(spin, UDM_SETBUDDY, (WPARAM)app.countdown_edit, 0);
    SendMessageW(spin, UDM_SETRANGE32, COUNTDOWN_LOW, COUNTDOWN_HIGH);
    SendMessageW(spin, UDM_SETPOS32, 0, app.settings.countdown_seconds);
    y += 34;
    app.settings_message = label(page, L"", 0, y, W, 34);
    y += 40;
    app.apply_button = button(page, L"Apply", 0, y, W, 36, ID_APPLY);
    enable(app.apply_button, false);
    y = build_paths(page, y + 36 + 16);
    app.page_heights.push_back(y);

    // ---- Stats
    page = new_page(L"Stats");
    label(page, L"Calls today", 0, 0, W, 22, false, true);
    const int COL = W / 4;
    HWND* numbers[] = {&app.stats_count, &app.stats_answered, &app.stats_no_answer, &app.stats_other};
    const wchar_t* names[] = {L"Total", L"Answered", L"No answer", L"Intercept / other"};
    for (int k = 0; k < 4; ++k) {
        label(page, names[k], k * COL, 26, COL - 8, 20, true);
        *numbers[k] = label(page, L"0", k * COL, 46, COL - 8, 46);
        SendMessageW(*numbers[k], WM_SETFONT, (WPARAM)app.fonts.title, TRUE);
    }
    app.stats_last = label(page, L"No calls yet today.", 0, 100, W, 54);
    label(page, L"Every call is saved in calls.csv in the RC folder, whether or not logging is on. Answered: calls longer "
                L"than 1 minute. No answer: RingCentral's no-answer pop-up. Intercept / other: every other call "
                L"(No answer + Intercept / other = Total; answered calls are in one of them).",
          0, 160, W, 68, true);
    app.stats_note = label(page, L"", 0, 232, W, 34, true);
    app.page_heights.push_back(268);
    refresh_stats();
    }

    if (!BUILDING_ONLY) build_dialer();

    // ---- footer: the status on the left, Reload and Quit on the right (the consumer build: Quit only)
    app.separator = make(window, L"STATIC", L"", SS_ETCHEDHORZ, LEFT, 0, W + 20, 2, -1, app.fonts.normal);
    if (!BUILDING_ONLY) {
        app.debugger = label(window, L"Debugger: checking...", LEFT, 0, W + 20 - 2 * 58 - 16, 30);
        app.reload_button = button(window, L"Reload", 0, 0, 58, 26, ID_RELOAD, false);
    }
    app.quit_button = button(window, L"Quit", 0, 0, 58, 26, ID_QUIT, false);
    show(app.pages[0], true);
    relayout();

    for (HWND control : {app.customer_edit, app.asce_edit, app.countdown_edit})
        SetWindowSubclass(control, edit_proc, 1, 0);
    set_message(L"auto", ACTIONS[0].description);
    enable(app.notes_button, false);
}

// ================================================================ the window procedure

static void select_tab() {
    int chosen = TabCtrl_GetCurSel(app.tabs);
    hide_customers();
    for (size_t k = 0; k < app.pages.size(); ++k) show(app.pages[k], (int)k == chosen);
    if (chosen == app.dial_tab) {
        load_text_templates();
        request_contact_counts();
        refresh_dialer();
    }
    if (!BUILDING_ONLY && chosen == BUILDING_TAB && app.settings.dial_sync_building) auto_search_asce();
    relayout();
}

static void on_command(int id, int code, HWND control) {
    if (id >= ID_ACTION && id < ID_ACTION + (int)ACTIONS.size() && code == BN_CLICKED) return launch(ACTIONS[id - ID_ACTION].key);
    if (id >= ID_PATH_BROWSE && id < ID_PATH_BROWSE + PATH_COUNT && code == BN_CLICKED) return browse_path(id - ID_PATH_BROWSE);
    if (id >= ID_PATH_DEFAULT && id < ID_PATH_DEFAULT + PATH_COUNT && code == BN_CLICKED) {
        SetWindowTextW(app.path_edits[id - ID_PATH_DEFAULT], L"");
        return save_paths();
    }
    if (id == ID_PATHS_SAVE && code == BN_CLICKED) return save_paths();
    if (id >= ID_FLAG && id < ID_FLAG + FLAG_COUNT && code == BN_CLICKED) {
        bool* flag = app.pending.flag(FLAG_KEYS[id - ID_FLAG]);
        *flag = !*flag;
        InvalidateRect(control, nullptr, TRUE);
        return settings_changed();
    }
    if (id >= ID_DIAL_OUTCOME_BUTTON && id <= ID_DIAL_OUTCOME_BUTTON + (int)DialOutcome::DoNotCall && code == BN_CLICKED)
        return dial_pick_outcome();
    switch (id) {
        case ID_MY_DIAL: return dial_call();
        case ID_DIAL_SORT: {
            if (code != BN_CLICKED || !app.dial_contacts_loaded || app.phone_call) return;
            auto previous = app.dial_selected;
            app.least_contacted = !app.least_contacted;
            refresh_dialer(DialSelection::First);
            if (app.dial_selected.empty()) return;
            if (app.least_contacted)
                set_text(app.dial_message, previous == app.dial_selected ?
                         L"This lead is already first in least-contacted order." : L"Showing the least-contacted ready lead.");
            else
                set_text(app.dial_message, L"Showing the first lead in the original queue order.");
            return;
        }
        case ID_DIAL_NEXT:
            if (app.phone_call) return;
            set_text(app.dial_message, L"");
            return refresh_dialer(DialSelection::Next);
        case ID_DIAL_SAVE: return dial_save_outcome();
        case ID_DIAL_SYNC_BUILDING:
            if (code == BN_CLICKED) change_dial_sync_setting();
            return;
        case ID_DIAL_AUTONEXT:
            if (code == BN_CLICKED) set_autodial(Button_GetCheck(app.dial_autonext) == BST_CHECKED);
            return;
        case ID_DIAL_AUTO_TEXT:
            if (code == BN_CLICKED) save_text_drop_settings();
            return;
        case ID_DIAL_TRIGGER:
        case ID_DIAL_TEMPLATE:
            if (code == CBN_DROPDOWN && id == ID_DIAL_TEMPLATE) load_text_templates();
            if (code == CBN_SELCHANGE) save_text_drop_settings();
            return;
        case ID_DIAL_LEADS_FILE:
            if (code == BN_CLICKED) choose_leads_file();
            return;
        case ID_DIAL_FIRST_RECYCLES:
        case ID_DIAL_FIRST_RECYCLES_D: {
            if (code != BN_CLICKED) return;
            Settings updated = app.settings;
            updated.dial_first_recycles = Button_GetCheck(app.dial_first_recycles) == BST_CHECKED;
            updated.dial_first_recycles_d = Button_GetCheck(app.dial_first_recycles_d) == BST_CHECKED;
            if (app.phone_call || !save_settings(updated)) {
                Button_SetCheck(app.dial_first_recycles, app.settings.dial_first_recycles ? BST_CHECKED : BST_UNCHECKED);
                Button_SetCheck(app.dial_first_recycles_d, app.settings.dial_first_recycles_d ? BST_CHECKED : BST_UNCHECKED);
                if (!app.phone_call) set_text(app.dial_message, L"Could not save the recycles setting.");
                return;
            }
            for (Settings* s : {&app.settings, &app.pending}) {
                s->dial_first_recycles = updated.dial_first_recycles;
                s->dial_first_recycles_d = updated.dial_first_recycles_d;
            }
            refresh_dialer(DialSelection::First);
            set_text(app.dial_message, L"");
            return;
        }
        case ID_DIAL_TEST_MODE: {
            if (code != BN_CLICKED) return;
            bool on = Button_GetCheck(app.dial_test_check) == BST_CHECKED;
            if (app.phone_call || app.text_send) {
                Button_SetCheck(app.dial_test_check, app.dial_test_mode ? BST_CHECKED : BST_UNCHECKED);
                return;
            }
            app.dial_test_mode = on;
            app.dial_test_lead = find_test_lead();
            app.dial_selected.clear();
            refresh_dialer(DialSelection::First);
            set_text(app.dial_message, !on ? L"Back to your lead queue." :
                     app.dial_test_lead ? L"Test customer from leads.csv. Outcomes are not saved; texts can be sent again." :
                     L"The test customer's number (data\test_live_customer.json) is not in leads.csv.");
            return;
        }
        case ID_DIAL_SEND_TEXT:
            if (code != BN_CLICKED) return;
            if (const auto* current = current_dial_lead())
                dial_send_text(current->number, lead_name(*current->lead), L"", app.dial_test_mode);
            return;
        case ID_DIAL_NOTES:
            if (const auto* current = current_dial_lead()) open_note_for(*current->lead);
            return;
        case ID_DIAL_BUILDING:
            if (const auto* current = current_dial_lead()) {
                TabCtrl_SetCurSel(app.tabs, BUILDING_TAB);
                select_tab();
                if (!app.settings.dial_sync_building) show_customer(*current->lead);
            }
            return;
        case ID_NOTES: return open_note();
        case ID_RELOAD:
            // Starts the background watcher again and looks for RingCentral again.
            start_background();
            return refresh_status();
        case ID_QUIT: DestroyWindow(app.window); return;
        case ID_APPLY: return apply_settings();
        case ID_DESKTOP:
        case ID_EDGE:
            if (code == BN_CLICKED) {
                app.pending.use_edge = id == ID_EDGE;
                settings_changed();
            }
            return;
        case ID_COUNTDOWN:
            if (code == EN_CHANGE) settings_changed();
            return;
        case ID_CUSTOMER:
            if (code == EN_CHANGE && GetFocus() == control && !app.filling_customer &&
                (BUILDING_ONLY || !app.settings.dial_sync_building))
                customer_typed();
            if (code == EN_KILLFOCUS && GetFocus() != app.customer_list) hide_customers();
            return;
        case ID_CUSTOMER_LIST:
            if (code == LBN_SELCHANGE && GetKeyState(VK_LBUTTON) < 0) return;
            if (code == LBN_SELCHANGE) pick_customer((int)SendMessageW(control, LB_GETCURSEL, 0, 0));
            if (code == LBN_KILLFOCUS && GetFocus() != app.customer_edit) hide_customers();
            return;
        case ID_ASCE_SEARCH: search_asce(); return;
        case ID_M_MODEL: return open_act(L"M Model");
        case ID_CC: return open_act(L"CC");
        case ID_CARPORT: return open_act(L"Carport");
        case ID_FUTURE: return open_vault();
        case ID_SEND_PICS: return send_pics();
        case ID_QUOTE:
            if (code == STN_CLICKED && !app.quote_picture.empty() &&
                (INT_PTR)ShellExecuteW(app.window, L"open", app.quote_picture.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32)
                set_text(app.act_message, L"The picture could not be opened: " + app.quote_picture);
            return;
        case IDOK: {
            // Enter on a focused button presses it.
            HWND focus = GetFocus();
            wchar_t cls[16] = {};
            if (focus) GetClassNameW(focus, cls, 16);
            if (focus && lstrcmpiW(cls, L"Button") == 0) SendMessageW(focus, BM_CLICK, 0, 0);
            return;
        }
    }
}

static LRESULT CALLBACK main_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    LRESULT handled = 0;
    if (app.headset_ok && app.headset.handle(message, wparam, lparam, handled)) return handled;
    switch (message) {
        case WM_CREATE: {
            ui_set_window(window);
            build(window);
            if (BUILDING_ONLY) {  // Only the customer list from leads.csv needs refreshing.
                SetTimer(window, TIMER_REFRESH, 500, nullptr);
                refresh_leads();
                if (ACTPILOT) {  // Vault and the 3 ACT jobs: now, then once a minute.
                    check_status();
                    SetTimer(window, TIMER_STATUS, 60 * 1000, nullptr);
                }
                SetFocus(app.customer_edit);
                return 0;
            }
            wstring error;
            app.headset_ok = app.headset.attach(window, error);
            if (!app.headset_ok) log_line(L"Headset", L"listening is off: " + error);
            app.headset.on_play = headset_pressed;
            SetTimer(window, TIMER_HEADSET, 20, nullptr);
            SetTimer(window, TIMER_REFRESH, 500, nullptr);
            if (app.settings.auto_detect_always_on) {
                app.auto_running = true;
                file_stamp(paths().live, app.live_stamp);
                set_text(app.buttons[L"auto"], AUTO_STOP);
                app.messages[L"auto"] = L"Running...";
                log_line(L"Auto-detect leads", L"on");
            }
            start_background();
            refresh_status();
            refresh_leads();
            std::thread(watch_escape).detach();
            std::thread(watch_modifier_combo).detach();
            return 0;
        }
        case WM_APP_RUN:
            ui_run_posted(lparam);
            return 0;
        case WM_TIMER:
            if (wparam == TIMER_HEADSET && app.headset_ok) app.headset.poll();
            if (wparam == TIMER_REFRESH) {
                refresh_leads();
                refresh_live_customer();
                refresh_stats();
                if (app.dial_tab >= 0) request_contact_counts();
                // Gray out Go active while already active. While it runs, its own run handles the button.
                if (!BUILDING_ONLY && !app.running.count(L"active")) {
                    HWND active = app.buttons[L"active"];
                    if (IsWindowEnabled(active) == app.agent_active) {
                        enable(active, !app.agent_active);
                        set_message(L"active", app.agent_active ? L"Already active." : ACTIONS[action_index(L"active")].description);
                    }
                }
            }
            if (wparam == TIMER_STATUS) check_status();
            if (wparam == TIMER_BACKGROUND) {
                KillTimer(window, TIMER_BACKGROUND);
                start_background();
            }
            return 0;
        case WM_COMMAND:
            on_command(LOWORD(wparam), HIWORD(wparam), (HWND)lparam);
            return 0;
        case WM_NOTIFY:
            if (((NMHDR*)lparam)->hwndFrom == app.tabs && ((NMHDR*)lparam)->code == TCN_SELCHANGE) select_tab();
            return 0;
        case WM_DRAWITEM:
            if (wparam >= ID_FLAG && wparam < ID_FLAG + FLAG_COUNT) draw_flag(*(DRAWITEMSTRUCT*)lparam);
            return TRUE;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC dc = (HDC)wparam;
            SetBkColor(dc, FACE);
            COLORREF status;
            if (status_color((HWND)lparam, status)) SetTextColor(dc, status);
            else if (app.gray_labels.count((HWND)lparam)) SetTextColor(dc, GRAY);
            return (LRESULT)app.brush;
        }
        case WM_LBUTTONDOWN:
            SetFocus(window);
            return 0;
        case WM_CLOSE:
            DestroyWindow(window);
            return 0;
        case WM_DESTROY:
            app.closing = true;
            app.headset.detach();
            if (app.phone_call) app.phone_call->close_input();
            if (app.background) {
                app.background->close_input();  // It stops at the end of its input.
                if (WaitForSingleObject(app.background->process, 1500) == WAIT_TIMEOUT) app.background->kill_tree();
            }
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

// ================================================================ start

int self_test();  // tests.cpp

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command, int) {
    if (wcsstr(command, L"--self-test")) return self_test();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    // Only one RC Menu: a second start brings the first one forward.
    HANDLE single = CreateMutexW(nullptr, TRUE, SINGLE_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND other = FindWindowW(WINDOW_CLASS, nullptr)) {
            ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return 0;
    }
    // The consumer build must be up to date: a newer release on GitHub has to be installed before it opens.
    // The consumer build and the open JG-ActPilot can't be used until they are on the latest release (update.cpp).
    // So can the Dialer (build.ps1 -Dialer): the full RC Menu shared from pySmiller/JG-SalesPilot-Dialer.
#if defined(JG_OPEN) || defined(JG_DIALER)
    if (!check_for_update()) {
#else
    if (BUILDING_ONLY && !ACTPILOT && !check_for_update()) {
#endif
        CloseHandle(single);
        return 0;
    }
    // JG-ActPilot: only approved, unexpired copies open (access.cpp). The open build (branch\build.ps1 -Open, JG_OPEN)
    // has no access list and no expiry: anyone can run it.
#ifndef JG_OPEN
    if (ACTPILOT && !check_access()) {
        CloseHandle(single);
        return 0;
    }
#endif
    app.instance = instance;
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_TAB_CLASSES | ICC_UPDOWN_CLASS | ICC_STANDARD_CLASSES | ICC_DATE_CLASSES};
    InitCommonControlsEx(&controls);
    Gdiplus::GdiplusStartupInput gdiplus_input;
    ULONG_PTR gdiplus = 0;
    Gdiplus::GdiplusStartup(&gdiplus, &gdiplus_input, nullptr);

    WNDCLASSEXW main_class{sizeof main_class};
    main_class.lpfnWndProc = main_proc;
    main_class.hInstance = instance;
    main_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    app.brush = CreateSolidBrush(FACE);
    main_class.hbrBackground = app.brush;
    main_class.lpszClassName = WINDOW_CLASS;
    main_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    RegisterClassExW(&main_class);
    WNDCLASSEXW page_class = main_class;
    page_class.lpfnWndProc = page_proc;
    page_class.lpszClassName = L"RCPage";
    page_class.hIcon = nullptr;
    RegisterClassExW(&page_class);
    WNDCLASSEXW notes_class = main_class;
    notes_class.lpfnWndProc = notes_proc;
    notes_class.lpszClassName = L"RCNotes";
    RegisterClassExW(&notes_class);

    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, WINDOW_CLASS, APP_NAME, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 600, 900, nullptr, nullptr, instance, nullptr);
    ShowWindow(window, SW_SHOW);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        HWND top = GetAncestor(msg.hwnd, GA_ROOT);
        if (top && IsDialogMessageW(top, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    Gdiplus::GdiplusShutdown(gdiplus);
    CloseHandle(single);
    return 0;
}
