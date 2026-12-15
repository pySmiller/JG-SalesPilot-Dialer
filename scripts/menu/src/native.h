// Windows parts of RC Menu: the headset button (Poly BT700), the ACT window, and which program is in front.
#pragma once
#include "util.h"

#include <deque>

// ---- ACT ----
// Finds the ACT Dimensions window whose Project Notes start with M or CC. Returns it, or null with why.
HWND get_act_window(const wstring& kind, wstring& error);
// The same, then brings it forward (its open dialog, if any).
HWND show_act_window(const wstring& kind, wstring& error);

// ---- headset ----
// Listens for the BT700's button while RC Menu or RingCentral is in front. The window procedure passes it
// WM_INPUT and WM_APPCOMMAND (handle returns true when it used the message), and calls poll every 20 ms.
// Whether one BT700 report is the button that drops a voicemail (never a volume change).
bool is_voicemail_button(USHORT page, USHORT usage, const BYTE* report, size_t length);

class Headset {
public:
    bool attach(HWND window, wstring& error);
    void detach();
    bool handle(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result);
    void poll();
    void set_phone_active(bool active);
    std::function<void()> on_play;                  // The button.
    std::function<void()> on_other;                 // A media Play key from another device.
    std::function<void(const wstring&)> on_raw;     // Any other BT700 signal, for the headset test.
    bool forwarding = false;
private:
    HWND window = nullptr;
    bool phone_active = false, off_hook = false;
    BYTE hook_report_id = 0;
    double last_play = -1e9, last_fired = -1e9;
    struct Event { double at; bool command; WPARAM wparam; LPARAM lparam; };
    std::deque<Event> events, pending;
    std::deque<wstring> raw;
    void forward_expired(double now);
};

double seconds_now();
bool ringcentral_in_front_or(HWND ours);
