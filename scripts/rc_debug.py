"""Minimal local client for RingCentral's debug port (standard library only).

Reads button/field labels on the Agent page. Never reads cookies, storage or messages.

Which RingCentral: Settings > "RingCentral runs in Edge" picks Edge or the desktop app. The debug port is the one that
program itself listens on (normally 9222 for Edge, 9223 for the app), found by the program that owns it, so the two
are never mixed up even when both are open.
"""
import base64, json, os, socket, struct, sys, urllib.request
from urllib.parse import urlsplit

PORT = None  # Found on first use; see port().
PROGRAMS = {'edge': 'msedge', 'app': 'RingCentral'}
SETTINGS = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.join(os.path.expanduser('~'), 'AppData', 'Local'), 'RC Menu', 'settings.json')


def setting(key, default):
    try:
        with open(SETTINGS, encoding='utf-8') as f: value = json.load(f).get(key, default)
    except (OSError, ValueError, AttributeError):
        return default
    return value if type(value) is type(default) else default


def logging_on():
    """RC Menu > Settings > Logging: whether actions write their steps to the logs folder."""
    return setting('logging', True)


def safe_mode():
    """RC Menu > Settings > Safe mode: do every step, but never send a text, email or picture, drop a voicemail or dial."""
    return setting('safe_mode', False)


def text_after_voicemail():
    """RC Menu > Settings > Send text after voicemail drop: off skips Stop dialing, the text and the contact."""
    return setting('text_after_voicemail', True)


SAFE = 'SAFE MODE: '


def target():
    """'edge' or 'app': where RingCentral runs, from RC Menu > Settings."""
    return 'edge' if setting('use_edge', False) else 'app'


HOST = None  # The local address that program listens on: '127.0.0.1' or '::1'. Two programs can share a port
              # number on different addresses (Edge on ::1:9222 and the app on 127.0.0.1:9222), so both are kept.
LOCAL = ('127.0.0.1', '::1')


def owned_ports_direct(program):
    """The same as owned_ports, asked of Windows directly: about 2 ms, where PowerShell took over 2 s on every press."""
    import ctypes as C
    ip, k = C.WinDLL('iphlpapi'), C.WinDLL('kernel32')
    k.OpenProcess.restype = C.c_void_p
    k.OpenProcess.argtypes = (C.c_ulong, C.c_int, C.c_ulong)
    k.QueryFullProcessImageNameW.argtypes = (C.c_void_p, C.c_ulong, C.c_wchar_p, C.POINTER(C.c_ulong))
    k.CloseHandle.argtypes = (C.c_void_p,)

    def name_of(pid):
        h = k.OpenProcess(0x1000, False, pid)
        if not h: return ''
        try:
            buf, n = C.create_unicode_buffer(1024), C.c_ulong(1024)
            return buf.value.rsplit('\\', 1)[-1].lower() if k.QueryFullProcessImageNameW(h, 0, buf, C.byref(n)) else ''
        finally: k.CloseHandle(h)

    names, found = {}, set()
    # (family, row size, address length, offsets of address / port / process) for listeners with their owner.
    for family, size, length, a, b, c in ((socket.AF_INET, 24, 4, 4, 8, 20), (socket.AF_INET6, 56, 16, 0, 20, 52)):
        need = C.c_ulong(0)
        ip.GetExtendedTcpTable(None, C.byref(need), False, int(family), 3, 0)
        for _ in range(5):
            buf = C.create_string_buffer(need.value + 4096)
            need = C.c_ulong(len(buf))
            if ip.GetExtendedTcpTable(buf, C.byref(need), False, int(family), 3, 0) == 0: break
        else: raise OSError('TCP table')
        raw = buf.raw
        for o in range(4, 4 + struct.unpack_from('<I', raw)[0] * size, size):
            host = socket.inet_ntop(family, raw[o + a:o + a + length])
            if host not in LOCAL: continue
            pid = struct.unpack_from('<I', raw, o + c)[0]
            if pid not in names: names[pid] = name_of(pid)
            if names[pid] == program.lower() + '.exe': found.add((host, struct.unpack_from('>H', raw, o + b)[0]))
    return sorted(found, key=lambda x: (x[1], x[0]))


def owned_ports(program):
    """(address, port) pairs on this PC only (127.0.0.1 / ::1) that this program (process name, such as msedge) listens on."""
    try:
        found = owned_ports_direct(program)
        if found: return found
    except (OSError, AttributeError, ValueError, struct.error): pass
    import subprocess  # Fallback: the slower PowerShell lookup.
    ps = ("Get-NetTCPConnection -State Listen -ErrorAction SilentlyContinue | Where-Object { $_.LocalAddress -in '127.0.0.1','::1' } | "
          f"Where-Object {{ (Get-Process -Id $_.OwningProcess -ErrorAction SilentlyContinue).ProcessName -eq '{program}' }} | "
          "ForEach-Object { \"$($_.LocalAddress) $($_.LocalPort)\" }")
    try:
        out = subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', ps], capture_output=True, text=True,
                             timeout=30, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0)).stdout
    except (OSError, subprocess.SubprocessError):
        return []
    found = set()
    for line in (out or '').splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] in LOCAL and parts[1].isdigit() and 0 < int(parts[1]) < 65536:
            found.add((parts[0], int(parts[1])))
    return sorted(found, key=lambda a: (a[1], a[0]))


EDGE_LAUNCHER_PORT = 9229  # Desktop\Open RingCentral in Edge (debug).bat


def find_port(which=None):
    """(address, port) of `which` ('edge' or 'app', default from Settings) that has a RingCentral page, or None.
    With several (two Edge windows with debugging on), the one with the Agent page open wins, then the Edge launcher's."""
    best = []
    for host, p in owned_ports(PROGRAMS[which or target()]):
        try:
            pages = targets(2, p, host)
        except Exception:
            continue  # Not a debug port.
        if any(is_ringcentral_page(t) for t in pages):
            best.append((not any(is_agent(t) for t in pages), p != EDGE_LAUNCHER_PORT, (host, p)))
    return min(best)[2] if best else None


class NotFound(RuntimeError):
    pass


def port():
    """The debug port in use (and HOST, its address), found the first time it is needed."""
    global PORT, HOST
    if PORT is None:
        found = find_port()
        if found is None:
            where = 'Edge' if target() == 'edge' else 'the RingCentral desktop app'
            raise NotFound(f'RingCentral in {where} with debugging on was not found')
        HOST, PORT = found
    return PORT


def forget_port():
    """Look the port up again next time (the program restarted, or Settings changed)."""
    global PORT, HOST
    PORT = HOST = None


def address(host, at):
    return f'[{host}]:{at}' if ':' in host else f'{host}:{at}'


class Page:
    def __init__(self, ws_url):
        u = urlsplit(ws_url)
        if u.hostname not in ('127.0.0.1', 'localhost', '::1'):
            raise RuntimeError('refusing non-local address')
        at = port()
        host = HOST or '127.0.0.1'  # Always the chosen program's own address, whatever the link says.
        self.s = socket.create_connection((host, at), timeout=15)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f'GET {u.path} HTTP/1.1\r\nHost: {address(host, at)}\r\nUpgrade: websocket\r\n'
                        f'Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n').encode())
        self.buf = b''
        while b'\r\n\r\n' not in self.buf:
            part = self.s.recv(4096)
            if not part:
                raise RuntimeError('connection closed')
            self.buf += part
        head, self.buf = self.buf.split(b'\r\n\r\n', 1)
        if b' 101 ' not in head.split(b'\r\n')[0]:
            raise RuntimeError('connection refused')
        self.n = 0

    def _read(self, k):
        while len(self.buf) < k:
            part = self.s.recv(65536)
            if not part:
                raise RuntimeError('connection closed')
            self.buf += part
        out, self.buf = self.buf[:k], self.buf[k:]
        return out

    def _send(self, op, data):
        mask = os.urandom(4)
        n = len(data)
        head = bytes([0x80 | op])
        head += bytes([0x80 | n]) if n < 126 else (b'\xfe' + struct.pack('>H', n) if n < 65536 else b'\xff' + struct.pack('>Q', n))
        self.s.sendall(head + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def _recv(self):
        msg = b''
        while True:
            a, b = self._read(2)
            n = b & 0x7f
            if n == 126: n = struct.unpack('>H', self._read(2))[0]
            elif n == 127: n = struct.unpack('>Q', self._read(8))[0]
            data = self._read(n)
            op = a & 0x0f
            if op == 8: raise RuntimeError('closed')
            if op == 9: self._send(10, data); continue
            if op == 10: continue
            msg += data
            if a & 0x80: return msg

    def wake(self):
        """Run the page at full speed while the scripts use it, even behind other windows. Edge and the app slow
        down a page whose window is covered or not in front (timers run rarely, nothing redraws), which made clicks
        wait until the mouse went over the window. Lasts while this connection is open; harmless if not needed."""
        for method, params in (('Emulation.setFocusEmulationEnabled', {'enabled': True}),
                               ('Page.setWebLifecycleState', {'state': 'active'})):
            try: self.call(method, **params)
            except RuntimeError: pass
        return self

    def call(self, method, **params):
        self.n += 1
        self._send(1, json.dumps({'id': self.n, 'method': method, 'params': params}).encode())
        while True:
            m = json.loads(self._recv())
            if m.get('id') == self.n:
                if 'error' in m: raise RuntimeError(m['error'])
                return m['result']

    def eval(self, js, context=None):
        extra = {'contextId': context} if context else {}
        r = self.call('Runtime.evaluate', expression=js, returnByValue=True, awaitPromise=True, userGesture=True, **extra)
        if 'exceptionDetails' in r: raise RuntimeError(r['exceptionDetails'].get('text'))
        return r['result'].get('value')

    def frames(self):
        out = []
        def walk(t):
            out.append(t['frame'])
            for c in t.get('childFrames', []): walk(c)
        walk(self.call('Page.getFrameTree')['frameTree'])
        return out

    def cx_context(self):
        """Isolated context for the RingCX frame; None if it is not there."""
        for f in self.frames():
            u = urlsplit(f['url'])
            if u.hostname == 'ringcx.ringcentral.com' and u.path.startswith('/voice/agent'):
                return self.call('Page.createIsolatedWorld', frameId=f['id'], worldName='rc_debug')['executionContextId']
        return None


def cx_main_context(p):
    """RingCX's own JavaScript context, where its program runs. None if it is not there."""
    frames = {f['id'] for f in p.frames() if urlsplit(f['url']).hostname == 'ringcx.ringcentral.com' and urlsplit(f['url']).path.startswith('/voice/agent')}
    found = None
    p.n += 1
    mine = p.n
    p._send(1, json.dumps({'id': mine, 'method': 'Runtime.enable', 'params': {}}).encode())
    while True:
        m = json.loads(p._recv())
        if m.get('method') == 'Runtime.executionContextCreated':
            c = m['params']['context']
            aux = c.get('auxData') or {}
            if aux.get('isDefault') and aux.get('frameId') in frames: found = c['id']
        if m.get('id') == mine: break
    p.call('Runtime.disable')
    return found


def _list(at, timeout, host='127.0.0.1'):
    if host not in LOCAL: raise RuntimeError('refusing non-local address')
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    return json.load(opener.open(f'http://{address(host, at)}/json/list', timeout=timeout))


def targets(timeout=10, port=None, host='127.0.0.1'):
    """Pages on the given port and address, or on the chosen RingCentral's. If that stopped answering (the program
    restarted on another port), it is looked up again once."""
    if port: return _list(port, timeout, host)
    find = globals()['port']
    try:
        at = find()
        return _list(at, timeout, HOST)
    except NotFound:
        raise
    except Exception:
        forget_port()
        at = find()
        return _list(at, timeout, HOST)


def is_ringcentral_page(t):
    return t.get('type') == 'page' and urlsplit(t.get('url', '')).hostname == 'app.ringcentral.com'


def edge_ports():
    """Local ports Microsoft Edge listens on; its debug port is among them."""
    return owned_ports(PROGRAMS['edge'])


def edge_ringcentral_port():
    """The debug port of the running Edge session that has a RingCentral tab open, or None (never the desktop app)."""
    return find_port('edge')


def pick_ringcentral():
    """RingCentral's tab on the current port, the Agent page first if several are open. None if there is none."""
    found = [t for t in targets() if is_ringcentral_page(t)]
    found.sort(key=lambda t: not is_agent(t))
    return Page(found[0]['webSocketDebuggerUrl']).wake() if found else None


def use_port(found):
    """Talk to this (address, port) from now on, as find_port / edge_ringcentral_port return it."""
    global PORT, HOST
    HOST, PORT = found


CONNECTED = 'CONNECTED'
NO_AGENT = 'CONNECTED, but the RingCentral Agent page is not open'
NOT_CONNECTED = 'NOT CONNECTED (start RingCentral with the debug launcher)'


def where():
    return 'Edge' if target() == 'edge' else 'desktop app'


def is_agent(t):
    return (t.get('type') == 'page' and urlsplit(t.get('url', '')).hostname == 'app.ringcentral.com'
            and 'ring_cx/agent' in t['url'])


def status():
    """Debugger state in words. Only asks the port for its page list; attaches to nothing."""
    try:
        found = targets(2)
        if any(is_agent(t) for t in found): return CONNECTED
        if any((urlsplit(t.get('url', '')).hostname or '').endswith('ringcentral.com') for t in found): return NO_AGENT
        return f'NOT CONNECTED (port {PORT} answers, but no RingCentral page was found)'
    except Exception:
        return NOT_CONNECTED


def status_detail():
    """Which RingCentral the scripts use, for RC Menu to show beside the status."""
    if PORT: return f'{where()}, {address(HOST or "127.0.0.1", PORT)}'
    return (f'no {where()} with debugging on and RingCentral open. '
            + ('Start Edge with --remote-debugging-port=9222' if target() == 'edge' else 'Start the app with bin\\Start RingCentral (debug).bat')
            + ', or change Settings > RingCentral runs in Edge')


def pick(kind):
    """kind 'shell' = RingCentral window, 'cx' = RingCX frame."""
    for t in targets():
        u = urlsplit(t['url'])
        if kind == 'cx' and u.hostname == 'ringcx.ringcentral.com' and u.path.startswith('/voice/agent'): return Page(t['webSocketDebuggerUrl'])
        if kind == 'shell' and t['type'] == 'page' and u.hostname == 'app.ringcentral.com' and 'ring_cx/agent' in t['url']: return Page(t['webSocketDebuggerUrl']).wake()
    return None


CONTROLS = r"""(() => { const out = [];
 for (const e of document.querySelectorAll('button,[role=button],[role=option],[role=combobox],[role=tab],md-select,select,input,a,[data-aid],[data-test-automation-id]')) {
  const r = e.getBoundingClientRect(); if (!r.width || !r.height) continue;
  const id = e.getAttribute('data-aid') || e.getAttribute('data-test-automation-id') || e.id || '';
  const txt = (e.getAttribute('aria-label') || e.innerText || '').replace(/\s+/g,' ').trim().slice(0,45);
  if (/start work|start session|start dialing|update|session|dial|ready|available|queue|continue|recycled|group|agent/i.test(id + ' ' + txt))
   out.push([e.tagName, id.slice(0,70), txt, !!(e.disabled || e.getAttribute('aria-disabled') === 'true')]); }
 return out.slice(0,60); })()"""

if __name__ == '__main__':
    if '--status' in sys.argv:
        print('Debugger: ' + status())
        sys.exit()
    for t in targets():
        u = urlsplit(t['url'])
        print('target', t['type'], u.scheme, u.hostname, u.path[:40])
    for kind in ('shell', 'cx'):
        p = pick(kind)
        print('\n##', kind, 'connected' if p else 'not found')
        if p:
            for row in p.eval(CONTROLS): print('  ', row)
