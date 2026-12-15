"""Find and bring forward the M Model or CC ACT Dimensions window."""

import ctypes as C
import re
from ctypes import wintypes as W


SW_RESTORE = 9
user32 = C.WinDLL('user32', use_last_error=True)
EnumProc = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
user32.EnumWindows.argtypes = (EnumProc, W.LPARAM)
user32.GetWindowTextW.argtypes = (W.HWND, W.LPWSTR, C.c_int)
user32.IsWindowVisible.argtypes = (W.HWND,)
user32.IsIconic.argtypes = (W.HWND,)
user32.ShowWindowAsync.argtypes = (W.HWND, C.c_int)
user32.GetLastActivePopup.argtypes = (W.HWND,)
user32.GetLastActivePopup.restype = W.HWND
user32.SetForegroundWindow.argtypes = (W.HWND,)


user32.EnumChildWindows.argtypes = (W.HWND, EnumProc, W.LPARAM)
user32.GetParent.argtypes = (W.HWND,)
user32.GetParent.restype = W.HWND
user32.GetClassNameW.argtypes = (W.HWND, W.LPWSTR, C.c_int)
user32.SendMessageTimeoutW.argtypes = (W.HWND, W.UINT, W.WPARAM, C.c_void_p, W.UINT, W.UINT, C.POINTER(C.c_size_t))

WM_GETTEXT = 13
SMTO_ABORTIFHUNG = 2
MARKS = {'M': 'M Model', 'CC': 'CC'}  # What the first line of Project Notes says in each kind of job.


def control_text(window):
    """The control's text, or None if ACT did not answer in time."""
    text = C.create_unicode_buffer(256)
    done = C.c_size_t()
    if not user32.SendMessageTimeoutW(window, WM_GETTEXT, len(text), C.cast(text, C.c_void_p), SMTO_ABORTIFHUNG, 500, C.byref(done)):
        return None
    return text.value


def children(window):
    found = []
    user32.EnumChildWindows(window, EnumProc(lambda child, _: found.append(child) or True), 0)
    return found


def is_notes_box(window, page):
    name = C.create_unicode_buffer(128)
    user32.GetClassNameW(window, name, len(name))
    if '.EDIT.' not in name.value.upper():
        return False
    # The grid's own text box is on the page too while a customer field is being edited.
    parent = user32.GetParent(window)
    while parent and parent != page:
        if control_text(parent) == 'PropertyGridView':
            return False
        parent = user32.GetParent(parent)
    return True


def act_kind(window):
    """M Model or CC from the job's Project Notes, '' if they say neither, or None if they could not be read."""
    for label in children(window):
        text = control_text(label)
        if text is None:
            return None
        if text == 'Project Notes:':
            page = user32.GetParent(user32.GetParent(label))
            boxes = [child for child in children(page) if is_notes_box(child, page)]
            notes = control_text(boxes[0]) if len(boxes) == 1 else None
            if notes is None:
                return None
            first = notes.strip().partition('\n')[0].strip().upper()
            return MARKS.get(first, '')
    return None


def find_act_windows():
    found = []

    def check(window, _):
        if user32.IsWindowVisible(window):
            title = C.create_unicode_buffer(1024)
            user32.GetWindowTextW(window, title, len(title))
            if re.match(r'ACT Dimensions - \[', title.value):
                found.append(window)
        return True

    user32.EnumWindows(EnumProc(check), 0)
    return found


def get_act_window(kind):
    """Find the window without touching it. Returns its handle (or None) and an error message."""
    kinds = {window: act_kind(window) for window in find_act_windows()}
    windows = [window for window, found in kinds.items() if found == kind]
    if len(windows) == 1:
        return windows[0], ''
    if len(windows) > 1:
        return None, f'{len(windows)} ACT jobs are marked {kind} in Project Notes. Close the extra one.'
    if None in kinds.values():
        return None, f'Could not read Project Notes in every ACT window, so {kind} was not found. ACT may be busy.'
    if not kinds:
        return None, 'ACT is not open with a job.'
    mark = next(mark for mark, name in MARKS.items() if name == kind)
    return None, f'No open ACT job says {mark} in Project Notes.'

def show_act_window(kind):
    """Bring the window forward. Returns its handle (or None) and an error message."""
    window, error = get_act_window(kind)
    if window is None:
        return None, error
    if user32.IsIconic(window):
        user32.ShowWindowAsync(window, SW_RESTORE)
    # An open ACT dialog must get the focus instead of the window behind it.
    if not user32.SetForegroundWindow(user32.GetLastActivePopup(window) or window):
        return None, f'Windows did not switch to the {kind} ACT window.'
    return window, ''
