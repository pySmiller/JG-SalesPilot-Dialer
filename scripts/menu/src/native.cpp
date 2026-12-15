#include "native.h"

#include <hidsdi.h>
#include <algorithm>
#include <regex>

#pragma comment(lib, "hid.lib")

// ---------------------------------------------------------------- ACT

static bool control_text(HWND window, wstring& out) {
    wchar_t text[256] = {};
    DWORD_PTR done = 0;
    if (!SendMessageTimeoutW(window, WM_GETTEXT, 256, (LPARAM)text, SMTO_ABORTIFHUNG, 500, &done)) return false;
    out = text;
    return true;
}

static std::vector<HWND> children(HWND window) {
    std::vector<HWND> found;
    EnumChildWindows(window, [](HWND child, LPARAM list) {
        ((std::vector<HWND>*)list)->push_back(child);
        return TRUE;
    }, (LPARAM)&found);
    return found;
}

static bool is_notes_box(HWND window, HWND page) {
    wchar_t name[128] = {};
    GetClassNameW(window, name, 128);
    wstring upper = name;
    CharUpperBuffW(upper.data(), (DWORD)upper.size());
    if (upper.find(L".EDIT.") == wstring::npos) return false;
    // The grid's own text box is on the page too while a customer field is being edited.
    for (HWND parent = GetParent(window); parent && parent != page; parent = GetParent(parent)) {
        wstring text;
        if (control_text(parent, text) && text == L"PropertyGridView") return false;
    }
    return true;
}

// M Model, CC or Carport (CAR) from the job's Project Notes, L"" if they say neither, or "?" if they could not be read.
static wstring act_kind(HWND window) {
    for (HWND label : children(window)) {
        wstring text;
        if (!control_text(label, text)) return L"?";
        if (text != L"Project Notes:") continue;
        HWND page = GetParent(GetParent(label));
        std::vector<HWND> boxes;
        for (HWND child : children(page))
            if (is_notes_box(child, page)) boxes.push_back(child);
        wstring notes;
        if (boxes.size() != 1 || !control_text(boxes[0], notes)) return L"?";
        wstring first = trim(trim(notes).substr(0, trim(notes).find(L'\n')));
        CharUpperBuffW(first.data(), (DWORD)first.size());
        return first == L"M" ? L"M Model" : first == L"CC" ? L"CC" : first == L"CAR" ? L"Carport" : L"";
    }
    return L"?";
}

static std::vector<HWND> find_act_windows() {
    std::vector<HWND> found;
    EnumWindows([](HWND window, LPARAM list) {
        if (IsWindowVisible(window)) {
            wchar_t title[1024] = {};
            GetWindowTextW(window, title, 1024);
            if (starts_with(title, L"ACT Dimensions - [")) ((std::vector<HWND>*)list)->push_back(window);
        }
        return TRUE;
    }, (LPARAM)&found);
    return found;
}

HWND get_act_window(const wstring& kind, wstring& error) {
    error.clear();
    auto windows = find_act_windows();
    std::vector<HWND> matches;
    bool unreadable = false;
    for (HWND window : windows) {
        wstring found = act_kind(window);
        if (found == kind) matches.push_back(window);
        if (found == L"?") unreadable = true;
    }
    if (matches.size() == 1) return matches[0];
    if (matches.size() > 1)
        error = std::to_wstring(matches.size()) + L" ACT jobs are marked " + kind + L" in Project Notes. Close the extra one.";
    else if (unreadable)
        error = L"Could not read Project Notes in every ACT window, so " + kind + L" was not found. ACT may be busy.";
    else if (windows.empty())
        error = L"ACT is not open with a job.";
    else
        error = L"No open ACT job says " + wstring(kind == L"CC" ? L"CC" : kind == L"Carport" ? L"CAR" : L"M") + L" in Project Notes.";
    return nullptr;
}

HWND show_act_window(const wstring& kind, wstring& error) {
    HWND window = get_act_window(kind, error);
    if (!window) return nullptr;
    if (IsIconic(window)) ShowWindowAsync(window, SW_RESTORE);
    // An open ACT dialog must get the focus instead of the window behind it.
    HWND popup = GetLastActivePopup(window);
    if (!SetForegroundWindow(popup ? popup : window)) {
        error = L"Windows did not switch to the " + kind + L" ACT window.";
        return nullptr;
    }
    return window;
}

// ---------------------------------------------------------------- front window

double seconds_now() {
    static LARGE_INTEGER frequency = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (double)now.QuadPart / frequency.QuadPart;
}

static wstring program_of(HWND window) {
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return L"";
    wchar_t name[1024];
    DWORD size = 1024;
    wstring out;
    if (QueryFullProcessImageNameW(process, 0, name, &size)) {
        out = lower(name);
        out = out.substr(out.find_last_of(L'\\') + 1);
    }
    CloseHandle(process);
    return out;
}

// RC Menu, or where RingCentral runs (the desktop app, or Edge when Settings says so), is in front.
bool ringcentral_in_front_or(HWND ours) {
    HWND front = GetForegroundWindow();
    if (!front) return false;
    if (GetAncestor(front, GA_ROOT) == ours) return true;
    return program_of(front) == (load_settings().use_edge ? L"msedge.exe" : L"ringcentral.exe");
}

// ---------------------------------------------------------------- headset

// Every BT700 collection (from bin\Watch Headset Buttons): consumer, telephony and Poly's own.
static const USHORT COLLECTIONS[][2] = {{0x0C, 1}, {0x0B, 5}, {0xFF99, 1}, {0xFFA0, 3}, {0xFFA2, 3}};
static const double PAIR_SECONDS = 0.1, ONE_PRESS_SECONDS = 0.5;  // A press can send both reports; count it once.
static const int MEDIA_PLAY = 46;

static bool register_devices(HWND window, DWORD flags) {
    RAWINPUTDEVICE devices[5];
    for (int k = 0; k < 5; ++k) devices[k] = {COLLECTIONS[k][0], COLLECTIONS[k][1], flags, window};
    return RegisterRawInputDevices(devices, 5, sizeof(RAWINPUTDEVICE)) != 0;
}

bool Headset::attach(HWND target, wstring& error) {
    window = target;
    if (!register_devices(window, RIDEV_INPUTSINK)) {  // Also while another window is in front.
        error = L"Could not register the headset shortcut.";
        return false;
    }
    return true;
}

void Headset::detach() {
    if (window) register_devices(nullptr, RIDEV_REMOVE);
    window = nullptr;
    set_phone_active(false);
}

void Headset::set_phone_active(bool active) {
    phone_active = active;
    off_hook = false;
}

bool is_voicemail_button(USHORT page, USHORT usage, const BYTE* report, size_t length) {
    // The media Play report.
    if (page == 0x0C && usage == 1 && length >= 2 && report[0] == 0xFF && report[1] == 0x04) return true;
    // Poly's own report for the button (seen 2026-11-25 when Play did not come). Poly sends the same start for other
    // events: byte 11 is the kind, and 07 is a volume change (up or down, seen 2026-11-27), never the button.
    static const BYTE BUTTON[] = {0x07, 0x01, 0x01, 0x10, 0x0B, 0x02};
    return page == 0xFFA2 && usage == 3 && length > 11 && memcmp(report, BUTTON, 6) == 0 && report[11] != 0x07;
}

bool Headset::handle(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) {
    if (!window || forwarding) return false;
    if (message == WM_INPUT) {
        UINT size = 0;
        if (GetRawInputData((HRAWINPUT)lparam, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || !size) return false;
        std::vector<BYTE> buffer(size);
        if (GetRawInputData((HRAWINPUT)lparam, RID_INPUT, buffer.data(), &size, sizeof(RAWINPUTHEADER)) != size) return false;
        auto* input = (RAWINPUT*)buffer.data();
        if (input->header.dwType != RIM_TYPEHID) return false;
        RID_DEVICE_INFO info{sizeof info};
        UINT info_size = sizeof info;
        if (GetRawInputDeviceInfoW(input->header.hDevice, RIDI_DEVICEINFO, &info, &info_size) == (UINT)-1) return false;
        if (info.hid.dwVendorId != 0x047F || info.hid.dwProductId != 0x02E6) return false;  // BT700 only
        if (!phone_active && !ringcentral_in_front_or(window)) return false;
        USHORT page = info.hid.usUsagePage, usage = info.hid.usUsage;
        DWORD length = input->data.hid.dwSizeHid, count = input->data.hid.dwCount;
        const BYTE* reports = input->data.hid.bRawData;
        if (!length || (size_t)count * length > size - offsetof(RAWINPUT, data.hid.bRawData)) return false;
        std::vector<BYTE> descriptor;
        if (phone_active && page == 0x0B && usage == 5) {
            UINT bytes = 0;
            if (GetRawInputDeviceInfoW(input->header.hDevice, RIDI_PREPARSEDDATA, nullptr, &bytes) != (UINT)-1 && bytes) {
                descriptor.resize(bytes);
                if (GetRawInputDeviceInfoW(input->header.hDevice, RIDI_PREPARSEDDATA, descriptor.data(), &bytes) == (UINT)-1)
                    descriptor.clear();
            }
        }
        for (DWORD k = 0; k < count; ++k) {
            const BYTE* report = reports + k * length;
            bool release = page == 0x0C && usage == 1 && length == 2 && report[0] == 0xFF && report[1] == 0x00;
            bool hangup = false;
            if (!descriptor.empty()) {
                USAGE controls[32]{};
                ULONG used = ARRAYSIZE(controls);
                if (HidP_GetUsages(HidP_Input, page, 0, controls, &used,
                                   reinterpret_cast<PHIDP_PREPARSED_DATA>(descriptor.data()),
                                   reinterpret_cast<PCHAR>(const_cast<BYTE*>(report)), length) == HIDP_STATUS_SUCCESS) {
                    const auto end = controls + used;
                    bool hook = std::find(controls, end, 0x20) != end;  // HID Telephony Hook Switch.
                    hangup = std::find(controls, end, 0x26) != end;    // HID Telephony Drop.
                    if (hook) {
                        off_hook = true;
                        hook_report_id = report[0];
                    } else if (off_hook && report[0] == hook_report_id) {
                        off_hook = false;
                        hangup = true;
                    }
                }
            }
            if (hangup || is_voicemail_button(page, usage, report, length)) {
                events.push_back({seconds_now(), false, 0, 0});
            } else if (!release) {
                wchar_t head[16];
                swprintf_s(head, L"%02X:%02X ", page, usage);
                wstring text = head;
                for (DWORD b = 0; b < length; ++b) {
                    wchar_t hex[4];
                    swprintf_s(hex, L"%s%02X", b ? L"-" : L"", report[b]);
                    text += hex;
                }
                raw.push_back(text);
            }
        }
        return false;
    }
    if (message == WM_APPCOMMAND && GetForegroundWindow() == window && GET_APPCOMMAND_LPARAM(lparam) == MEDIA_PLAY) {
        events.push_back({seconds_now(), true, wparam, lparam});
        result = 1;
        return true;
    }
    return false;
}

void Headset::forward_expired(double now) {
    forwarding = true;
    while (!pending.empty() && now - pending.front().at > PAIR_SECONDS) {
        Event event = pending.front();
        pending.pop_front();
        SendMessageW(window, WM_APPCOMMAND, event.wparam, event.lparam);
        if (on_other) on_other();
    }
    forwarding = false;
}

void Headset::poll() {
    bool matched = false;
    while (!events.empty()) {
        Event event = events.front();
        events.pop_front();
        forward_expired(event.at);
        if (!event.command) {
            // A matching BT700 report is enough. Some presses don't send WM_APPCOMMAND.
            if (event.at - last_fired > ONE_PRESS_SECONDS) { matched = true; last_fired = event.at; }
            if (!pending.empty()) pending.pop_front();
            else last_play = event.at;
        } else if (event.at - last_play <= PAIR_SECONDS) {
            last_play = -1e9;  // The report already triggered the action. Consume the companion media command.
        } else {
            pending.push_back(event);
        }
    }
    forward_expired(seconds_now());
    while (!raw.empty()) {
        wstring text = raw.front();
        raw.pop_front();
        if (on_raw) on_raw(text);
    }
    if (matched && on_play) on_play();
}
