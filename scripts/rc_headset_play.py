import ctypes as C
from collections import deque
from ctypes import wintypes as W
from time import monotonic


WM_INPUT = 0x00FF
WM_APPCOMMAND = 0x0319
MEDIA_PLAY = 46
RID_INPUT = 0x10000003
RIDI_DEVICEINFO = 0x2000000B
RIM_TYPEHID = 2
RIDEV_REMOVE = 1
RIDEV_INPUTSINK = 0x100  # Also receive input while another window is in front.
GA_ROOT = 2
# Every BT700 collection (from bin\Watch Headset Buttons): consumer, telephony and Poly's own.
COLLECTIONS = ((0x0C, 1), (0x0B, 5), (0xFF99, 1), (0xFFA0, 3), (0xFFA2, 3))
RELEASE_REPORT = b'\xff\x00'
PAIR_SECONDS = 0.1
BT700_PLAY_REPORT = b'\xff\x04'

LRESULT = C.c_ssize_t
UINT_PTR = C.c_size_t
SubclassProc = C.WINFUNCTYPE(LRESULT, W.HWND, W.UINT, W.WPARAM, W.LPARAM, UINT_PTR, UINT_PTR)


class RawInputDevice(C.Structure):
    _fields_ = [('page', W.USHORT), ('usage', W.USHORT), ('flags', W.DWORD), ('target', W.HWND)]


class RawInputHeader(C.Structure):
    _fields_ = [('type', W.DWORD), ('size', W.DWORD), ('device', W.HANDLE), ('param', W.WPARAM)]


class HidDeviceInfo(C.Structure):
    _fields_ = [('size', W.DWORD), ('type', W.DWORD), ('vendor', W.DWORD), ('product', W.DWORD),
                ('version', W.DWORD), ('page', W.USHORT), ('usage', W.USHORT), ('reserved', W.DWORD * 2)]


user32 = C.WinDLL('user32', use_last_error=True)
comctl32 = C.WinDLL('comctl32', use_last_error=True)

user32.GetAncestor.argtypes = (W.HWND, W.UINT)
user32.GetAncestor.restype = W.HWND
user32.GetForegroundWindow.argtypes = ()
user32.GetForegroundWindow.restype = W.HWND
user32.RegisterRawInputDevices.argtypes = (C.POINTER(RawInputDevice), W.UINT, W.UINT)
user32.RegisterRawInputDevices.restype = W.BOOL
user32.GetRawInputData.argtypes = (W.HANDLE, W.UINT, W.LPVOID, C.POINTER(W.UINT), W.UINT)
user32.GetRawInputData.restype = W.UINT
user32.GetRawInputDeviceInfoW.argtypes = (W.HANDLE, W.UINT, W.LPVOID, C.POINTER(W.UINT))
user32.GetRawInputDeviceInfoW.restype = W.UINT
user32.SendMessageW.argtypes = (W.HWND, W.UINT, W.WPARAM, W.LPARAM)
user32.SendMessageW.restype = LRESULT
comctl32.SetWindowSubclass.argtypes = (W.HWND, SubclassProc, UINT_PTR, UINT_PTR)
comctl32.SetWindowSubclass.restype = W.BOOL
comctl32.RemoveWindowSubclass.argtypes = (W.HWND, SubclassProc, UINT_PTR)
comctl32.RemoveWindowSubclass.restype = W.BOOL
comctl32.DefSubclassProc.argtypes = (W.HWND, W.UINT, W.WPARAM, W.LPARAM)
comctl32.DefSubclassProc.restype = LRESULT


kernel32 = C.WinDLL('kernel32', use_last_error=True)
user32.GetWindowThreadProcessId.argtypes = (W.HWND, C.POINTER(W.DWORD))
kernel32.OpenProcess.argtypes, kernel32.OpenProcess.restype = (W.DWORD, W.BOOL, W.DWORD), W.HANDLE
kernel32.CloseHandle.argtypes = (W.HANDLE,)
kernel32.QueryFullProcessImageNameW.argtypes = (W.HANDLE, W.DWORD, W.LPWSTR, C.POINTER(W.DWORD))


def bt700_collection(device):
    """(page, usage) of this BT700 collection, or None for any other device."""
    size = W.UINT(C.sizeof(HidDeviceInfo))
    info = HidDeviceInfo(size=size.value)
    result = user32.GetRawInputDeviceInfoW(device, RIDI_DEVICEINFO, C.byref(info), C.byref(size))
    if result == W.UINT(-1).value or (info.vendor, info.product) != (0x047F, 0x02E6): return None
    return info.page, info.usage


def read_reports(raw_input):
    """(page, usage, [report bytes]) for input from the BT700, else None."""
    header_size = C.sizeof(RawInputHeader)
    size = W.UINT()
    if user32.GetRawInputData(raw_input, RID_INPUT, None, C.byref(size), header_size) != 0:
        return None
    if size.value < header_size + 8:
        return None
    buffer = C.create_string_buffer(size.value)
    if user32.GetRawInputData(raw_input, RID_INPUT, buffer, C.byref(size), header_size) != size.value:
        return None
    header = RawInputHeader.from_buffer(buffer)
    collection = bt700_collection(header.device) if header.type == RIM_TYPEHID else None
    if not collection:
        return None
    length, count = (W.DWORD * 2).from_buffer(buffer, header_size)
    offset = header_size + 8
    if not length or count > (size.value - offset) // length:
        return None
    return (*collection, [buffer[start:start + length] for start in range(offset, offset + count * length, length)])


# Poly's own report for the same button, seen on 2026-11-25 when the media Play report did not come (RingCentral in front).
# Poly sends this same start for other events too: byte 11 is the kind of event, and 07 is a volume change (volume up
# and down both, seen 2026-11-27 with rc_headset_watch.py), so those are never the button.
BT700_BUTTON_REPORT = bytes.fromhex('070101100B02')
BT700_EVENT_BYTE, BT700_VOLUME_EVENT = 11, 0x07
ONE_PRESS_SECONDS = 0.5  # A press can send both reports; count it once.


def is_play(page, usage, report):
    return (((page, usage) == (0x0C, 1) and report == BT700_PLAY_REPORT)
            or ((page, usage) == (0xFFA2, 3) and report.startswith(BT700_BUTTON_REPORT)
                and len(report) > BT700_EVENT_BYTE and report[BT700_EVENT_BYTE] != BT700_VOLUME_EVENT))


def program_of(window):
    """Lower-case file name of the program that owns this window, such as 'msedge.exe'."""
    pid = W.DWORD()
    user32.GetWindowThreadProcessId(window, C.byref(pid))
    handle = kernel32.OpenProcess(0x1000, False, pid.value)
    if not handle: return ''
    try:
        name, size = C.create_unicode_buffer(1024), W.DWORD(1024)
        return name.value.rsplit('\\', 1)[-1].lower() if kernel32.QueryFullProcessImageNameW(handle, 0, name, C.byref(size)) else ''
    finally:
        kernel32.CloseHandle(handle)


def is_ringcentral(window):
    """The window is where RingCentral runs: the desktop app, or Edge when Settings says RingCentral runs in Edge."""
    import rc_debug
    want = 'msedge.exe' if rc_debug.target() == 'edge' else 'ringcentral.exe'
    return program_of(window) == want


class HeadsetPlay:
    def __init__(self, root, on_play):
        self.root = root
        self.on_play = on_play
        self.on_other = None  # Called for a media Play key that did not come with the BT700 report (another device).
        self.on_raw = None  # Called with any other BT700 signal, as text, for the headset test.
        self.last_play = float('-inf')
        self.last_fired = float('-inf')
        self.events = deque()
        self.raw = deque()
        self.pending = deque()
        self.forwarding = False
        self.callback = SubclassProc(self.handle_message)
        root.update_idletasks()
        self.window = user32.GetAncestor(root.winfo_id(), GA_ROOT)
        if not self.window or not comctl32.SetWindowSubclass(self.window, self.callback, 1, 0):
            raise OSError('Could not attach the headset shortcut.')
        devices = (RawInputDevice * len(COLLECTIONS))(*(RawInputDevice(page, usage, RIDEV_INPUTSINK, self.window) for page, usage in COLLECTIONS))
        if not user32.RegisterRawInputDevices(devices, len(COLLECTIONS), C.sizeof(RawInputDevice)):
            comctl32.RemoveWindowSubclass(self.window, self.callback, 1)
            raise OSError('Could not register the headset shortcut.')
        root.bind('<Destroy>', self.close, add=True)
        self.poll_timer = root.after(20, self.poll)

    def in_front(self, hwnd):
        """RC Menu or RingCentral is the window in front, so a press is meant for us."""
        front = user32.GetForegroundWindow()
        return bool(front) and (user32.GetAncestor(front, GA_ROOT) == hwnd or is_ringcentral(front))

    def handle_message(self, hwnd, message, wparam, lparam, _id, _ref):
        # The native callback can run while Tk is dispatching a Windows message.
        # Queue input here and use Tk only from the regular event loop.
        if message == WM_INPUT and not self.forwarding:
            got = read_reports(lparam)
            if got and self.in_front(hwnd):
                page, usage, reports = got
                for report in reports:
                    if is_play(page, usage, report):
                        self.events.append((monotonic(), None))
                    elif not ((page, usage) == (0x0C, 1) and report == RELEASE_REPORT):
                        self.raw.append(f'{page:02X}:{usage:02X} {report.hex("-").upper()}')
        elif (message == WM_APPCOMMAND and not self.forwarding and user32.GetForegroundWindow() == hwnd
              and (lparam >> 16) & 0x0FFF == MEDIA_PLAY):
            self.events.append((monotonic(), (wparam, lparam)))
            return 1
        return comctl32.DefSubclassProc(hwnd, message, wparam, lparam)

    def poll(self):
        self.poll_timer = self.root.after(20, self.poll)
        matched = False
        while self.events:
            received, command = self.events.popleft()
            self.forward_expired(received)
            if command is None:
                # A matching BT700 report is enough. Some presses don't send WM_APPCOMMAND.
                if received - self.last_fired > ONE_PRESS_SECONDS:
                    matched, self.last_fired = True, received
                if self.pending:
                    self.pending.popleft()
                else:
                    self.last_play = received
            elif received - self.last_play <= PAIR_SECONDS:
                # The report already triggered the action. Consume the companion media command.
                self.last_play = float('-inf')
            else:
                self.pending.append((received, command))
        self.forward_expired(monotonic())
        while self.raw:
            text = self.raw.popleft()
            if self.on_raw: self.on_raw(text)
        if matched:
            self.on_play()

    def forward_expired(self, now):
        self.forwarding = True
        try:
            while self.pending and now - self.pending[0][0] > PAIR_SECONDS:
                _, (wparam, lparam) = self.pending.popleft()
                user32.SendMessageW(self.window, WM_APPCOMMAND, wparam, lparam)
                if self.on_other: self.root.after_idle(self.on_other)
        finally:
            self.forwarding = False

    def close(self, event):
        if event.widget is self.root:
            self.root.after_cancel(self.poll_timer)
            comctl32.RemoveWindowSubclass(self.window, self.callback, 1)
            devices = (RawInputDevice * len(COLLECTIONS))(*(RawInputDevice(page, usage, RIDEV_REMOVE, None) for page, usage in COLLECTIONS))
            user32.RegisterRawInputDevices(devices, len(COLLECTIONS), C.sizeof(RawInputDevice))
