"""Print a line for every button or signal the headset (Poly BT700) sends, with its own ID, so different buttons
show as different IDs; the one that drops a voicemail (Play) is marked VOICEMAIL BUTTON. Runs until the
window is closed or Ctrl+C. Reads the headset on its own, so it works with or without RC Menu open, and changes
nothing: it only watches.

Each line says whether RC Menu would drop the voicemail for that press: it acts only when RC Menu or RingCentral is
the window in front, and only with Settings > "Headset or Ctrl+Shift+Alt drops voicemail" on.

  python rc_headset_watch.py             every signal, with its ID (and its full bytes in logs/headset_ids.txt)
  python rc_headset_watch.py --presses   one line per press: the main button (drops voicemail / hangs up) or not
"""
import ctypes as C
import os, sys, time
from ctypes import wintypes as W
from datetime import datetime
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import rc_debug
from rc_headset_play import (COLLECTIONS, GA_ROOT, ONE_PRESS_SECONDS, RELEASE_REPORT, RIDEV_INPUTSINK, WM_INPUT, RawInputDevice,
                             SubclassProc, comctl32, is_play, is_ringcentral, program_of, read_reports, user32)

HWND_MESSAGE = W.HWND(-3)
PM_REMOVE = 1
user32.CreateWindowExW.argtypes = (W.DWORD, W.LPCWSTR, W.LPCWSTR, W.DWORD, C.c_int, C.c_int, C.c_int, C.c_int,
                                   W.HWND, W.HMENU, W.HINSTANCE, W.LPVOID)
user32.CreateWindowExW.restype = W.HWND
user32.PeekMessageW.argtypes = (C.POINTER(W.MSG), W.HWND, W.UINT, W.UINT, W.UINT)
user32.TranslateMessage.argtypes = (C.POINTER(W.MSG),)
user32.DispatchMessageW.argtypes = (C.POINTER(W.MSG),)


def short_id(page, usage, report):
    """A 5-character ID for one button's signal, such as 3F9A2. The same signal always gives the same ID."""
    import hashlib
    return hashlib.sha1(f'{page:04X}:{usage:02X} {report.hex()}'.encode()).hexdigest()[:5].upper()


IDS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'logs', 'headset_ids.txt')


def record_id(ident, page, usage, report, kind):
    """The full signal behind each short ID, in logs/headset_ids.txt, for telling buttons apart."""
    try:
        os.makedirs(os.path.dirname(IDS), exist_ok=True)
        with open(IDS, 'a', encoding='utf-8') as f:
            f.write(f'{datetime.now():%Y-%m-%d %H:%M:%S}  ID {ident}  {page:04X}:{usage:02X}  {report.hex("-").upper()}  ({kind})\n')
    except OSError:
        pass


def front_window():
    front = user32.GetForegroundWindow()
    return user32.GetAncestor(front, GA_ROOT) if front else None


def would_drop(front):
    """Whether RC Menu would act on a press now, and why not if it would not."""
    if not rc_debug.setting('mic_drops_voicemail', False):
        return 'no: Settings > "Headset or Ctrl+Shift+Alt drops voicemail" is off'
    if front and (program_of(front) == 'jg-salespilot.exe' or is_ringcentral(front)):
        return 'yes (if RC Menu is open)'
    return 'no'  # RC Menu or RingCentral is not in front.


PRESS_GAP = 0.3  # --presses: signals closer together than this are one press.


def press_line(number, group):
    """--presses: one line for one press, from the signals it sent: [(ID, is the main button), ...]."""
    main_button = any(main for _, main in group)
    ids = ' '.join(dict.fromkeys(ident for ident, _ in group))
    return (f'{datetime.now():%H:%M:%S} | press {number:<3} | '
            f'{"MAIN BUTTON (drops voicemail / hangs up): YES" if main_button else "main button: no"} | IDs {ids}')


def main():
    simple = '--presses' in sys.argv  # One line per press: is it the main button or not.
    presses, last = 0, float('-inf')
    group, group_at = [], 0.0  # --presses: the signals of the press being read

    seen = {}  # Button IDs shown so far

    def on_message(hwnd, message, wparam, lparam, _id, _ref):
        nonlocal presses, last, group_at
        if message == WM_INPUT:
            got = read_reports(lparam)
            if got:
                page, usage, reports = got
                for report in reports:
                    # Only the press down: a release (let go) is all zeros after the report number, such as FF-00.
                    if report == RELEASE_REPORT or not any(report[1:]): continue
                    if simple:
                        group.append((short_id(page, usage, report), is_play(page, usage, report)))
                        group_at = time.monotonic()
                        continue
                    # The ID: 5 characters from the headset's collection (page:usage) and the bytes it sent, so the
                    # same button always shows the same ID and different buttons different ones.
                    ident = short_id(page, usage, report)
                    new = ident not in seen
                    if new: seen[ident] = len(seen) + 1
                    parts = [f'{datetime.now():%H:%M:%S}', f'ID {ident}']
                    if is_play(page, usage, report):
                        parts.append('voicemail button')
                        if time.monotonic() - last > ONE_PRESS_SECONDS:
                            last = time.monotonic()  # One press can send two signals: count it once.
                            presses += 1
                            parts += [f'press {presses}', f'would drop: {would_drop(front_window())}']
                        else:
                            parts.append(f'same press {presses}')
                    else:
                        parts.append('other button')
                    if new: parts.append('new ID')
                    record_id(ident, page, usage, report, parts[2])  # Every signal, with its full bytes.
                    print(' | '.join(parts), flush=True)
        return comctl32.DefSubclassProc(hwnd, message, wparam, lparam)

    callback = SubclassProc(on_message)
    window = user32.CreateWindowExW(0, 'STATIC', 'RC headset watch', 0, 0, 0, 0, 0, HWND_MESSAGE, None, None, None)
    if not window or not comctl32.SetWindowSubclass(window, callback, 1, 0):
        sys.exit('Could not start: no window for the headset messages.')
    devices = (RawInputDevice * len(COLLECTIONS))(*(RawInputDevice(page, usage, RIDEV_INPUTSINK, window)
                                                    for page, usage in COLLECTIONS))
    if not user32.RegisterRawInputDevices(devices, len(COLLECTIONS), C.sizeof(RawInputDevice)):
        sys.exit(f'Could not listen to the headset (error {C.get_last_error()}).')
    if simple:
        print('Watching the headset (Poly BT700). Each press of any button prints one line, saying whether it is the')
        print('main button: the one RC Menu uses to drop the voicemail and hang up.')
    else:
        print('Watching the headset (Poly BT700). Press any button: each press prints its 5-character ID.')
        print('Each line: time | button ID | which button | for the voicemail button: press number and whether RC Menu would drop.')
    print('Close this window or press Ctrl+C to stop.\n', flush=True)
    msg = W.MSG()
    try:
        while True:
            while user32.PeekMessageW(C.byref(msg), None, 0, 0, PM_REMOVE):
                user32.TranslateMessage(C.byref(msg))
                user32.DispatchMessageW(C.byref(msg))
            if group and time.monotonic() - group_at > PRESS_GAP:
                presses += 1
                print(press_line(presses, group), flush=True)
                group.clear()
            time.sleep(0.01)  # Short sleeps, so Ctrl+C stops it at once.
    except KeyboardInterrupt:
        print(f'\nStopped. {presses} press(es) seen.')


if __name__ == '__main__':
    main()
