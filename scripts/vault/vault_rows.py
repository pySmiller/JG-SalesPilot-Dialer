"""Toro Vault: allow more Rows per page (1, 100, 200, 500, 10000) in the Edge window opened with debugging on port 9230.

  python vault_rows.py               allow the bigger sizes
  python vault_rows.py --rows 10000  and also pick 10000 (what JG-ActPilot and the Vault .bat files run)
  add --columns "Postal code,Address,Country"  also turn on these columns (Columns menu labels) if they are off
  add --headless                    when Edge has no window ("Open Toro Vault headless.bat"): stops sooner if Microsoft asks

If Vault shows its sign-in screen, clicks Sign In With Microsoft first (anything Microsoft asks is left to you).
Then opens Leads & Customers fresh once and, only in this Edge window's copy of Vault's script, changes the list of allowed
Rows per page from [5, 10, 20, 50] to [1, 5, 10, 20, 50, 100, 200, 500, 10000]. Nothing changes on Vault's server or for
anyone else, and a normal reload goes back to the usual list. Then pick 10000 in the Rows per page box.
"""
import base64, json, os, re, sys, time, urllib.request
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))  # scripts\ (rc_debug.py)
import rc_debug as r

PORT = 9230
HEADLESS = '--headless' in sys.argv  # Edge runs with no window: nobody can answer Microsoft, so give up sooner.
# The allowed sizes in Vault's script, e.g. d9=[5,10,20,50]. Its short name changes whenever Vault is rebuilt.
OLD = re.compile(rb'(?<![\w$])([A-Za-z_$][\w$]*)=\[5,10,20,50\]')
NEW = rb'\1=[1,5,10,20,50,100,200,500,10000]'


class Tab:
    """A debug connection that also hands over the browser's events, not only answers."""
    def __init__(self, page):
        self.p, self.events = page, []

    def send(self, method, **params):
        self.p.n += 1
        self.p._send(1, json.dumps({'id': self.p.n, 'method': method, 'params': params}).encode())
        return self.p.n

    def call(self, method, **params):
        want = self.send(method, **params)
        while True:
            m = json.loads(self.p._recv())
            if m.get('id') == want:
                if 'error' in m: raise RuntimeError(m['error'])
                return m['result']
            if 'method' in m: self.events.append(m)

    def event(self, name, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            for i, m in enumerate(self.events):
                if m['method'] == name: return self.events.pop(i)
            m = json.loads(self.p._recv())
            if 'method' in m: self.events.append(m)
        return None


def vault_page(seconds=120):
    """The Vault tab in the debug Edge window, waiting while it loads or while you sign in (up to 2 minutes).
    With more than one Vault tab, the newest Leads & Customers tab (Edge lists the newest first)."""
    r.PORT, r.HOST = PORT, '127.0.0.1'
    end, said = time.monotonic() + seconds, False
    while True:
        try:
            ts = json.load(urllib.request.urlopen(f'http://127.0.0.1:{PORT}/json/list', timeout=3))
        except OSError:
            ts = None
        if ts is not None:
            pages = [t for t in ts if t['type'] == 'page' and t['url'].startswith('https://vault.torosteel.com/')]
            pages.sort(key=lambda t: '/leads-customers' not in t['url'])  # Stable: keeps Edge's newest-first order.
            if pages: return r.Page(pages[0]['webSocketDebuggerUrl'])
        if time.monotonic() > end:
            sys.exit('Vault in Edge (debug port 9230) is not open.' if ts is None
                     else 'No Vault page in that Edge window (still signing in?). Run this again once Vault shows.')
        if ts is not None and not said:
            print('Waiting for Vault to show (sign in if it asks)...', flush=True)
            said = True
        time.sleep(1)


LEADS_URL = 'https://vault.torosteel.com/leads-customers'
# Vault's own sign-in screen: its one "Sign In With Microsoft" button.
SIGN_IN = """(() => { const b = [...document.querySelectorAll('button')].filter(e => e.getClientRects().length
 && /^sign in with microsoft$/i.test((e.innerText || '').trim())); return b.length === 1 ? b[0] : null; })()"""


def microsoft_open():
    """Whether a Microsoft sign-in page is open in the debug Edge window (a popup or another tab)."""
    try:
        ts = json.load(urllib.request.urlopen(f'http://127.0.0.1:{PORT}/json/list', timeout=3))
    except OSError:
        return False
    return any(t['type'] == 'page' and ('login.microsoftonline.com' in t['url'] or 'login.live.com' in t['url']
                                        or 'login.microsoft.com' in t['url']) for t in ts)


def sign_in(page, seconds=120):
    """Clicks Vault's Sign In With Microsoft button when it shows, then waits until Vault is signed in.
    Only clicks that button: anything Microsoft asks for (account, password, code) is left to you."""
    time.sleep(2)  # Vault decides whether to show its sign-in screen a moment after loading.
    if not page.eval(f'!!{SIGN_IN}'): return
    print('Signing in to Vault (Sign In With Microsoft)...', flush=True)
    try: page.call('Page.bringToFront')
    except RuntimeError: pass
    # Plain JavaScript click on the button (no user gesture).
    res = page.call('Runtime.evaluate', expression=f'(() => {{ const b = {SIGN_IN}; if (!b) return false; b.click(); return true; }})()',
                    returnByValue=True, userGesture=False)
    if not res['result'].get('value'): sys.exit('The Sign In With Microsoft button went away before it could be clicked. Run this again.')
    end, told, calm = time.monotonic() + seconds, False, 0
    while time.monotonic() < end:
        time.sleep(1)
        try:
            here = page.eval('location.href')
            # Signed in only when Vault shows without its button AND no Microsoft sign-in window is open, for 4 s
            # in a row: the button hides while the Microsoft window is up, and moving on then cancels the sign-in.
            if here.startswith('https://vault.torosteel.com/') and not page.eval(f'!!{SIGN_IN}') and not microsoft_open():
                calm += 1
                if calm >= 4:
                    print('Signed in.', flush=True)
                    return
            else:
                calm = 0
        except (RuntimeError, OSError):
            raise  # The tab closed or went away.
        if HEADLESS and time.monotonic() > end - seconds + 40:
            sys.exit('Microsoft wants you to sign in, which cannot be done with no window.')
        if not told and not HEADLESS and time.monotonic() > end - seconds + 8:
            print('If Microsoft asks you to pick an account or sign in, do that in the Vault window.', flush=True)
            told = True
    sys.exit('Vault did not finish signing in within 2 minutes. Sign in, then run this again.')


# The Rows per page box (the one offering 50), once the list has drawn it.
ROWS_BOX = "[...document.querySelectorAll('select')].find(s => [...s.options].some(o => o.value === '50'))"


def pick_rows(page, rows, seconds=60):
    """Choose `rows` in the Rows per page box, the same as picking it by hand. Returns whether it shows that now."""
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        state = page.eval(f"""(() => {{ const s = {ROWS_BOX}; if (!s) return 'waiting';
 if (![...s.options].some(o => o.value === '{rows}')) return 'no option';
 if (s.value !== '{rows}') {{ s.value = '{rows}'; s.dispatchEvent(new Event('change', {{bubbles: true}})); }}
 return s.value === '{rows}' ? 'ok' : 'waiting'; }})()""")
        if state == 'no option':
            opts = page.eval(f"(() => {{ const s = {ROWS_BOX}; return s ? [...s.options].map(o => o.value).join(', ') : ''; }})()")
            print(f'The Rows per page box only offers: {opts} (the bigger sizes did not take).', flush=True)
            return False
        if state == 'ok':
            time.sleep(0.5)  # The page may redraw the box once more after the change.
            if page.eval(f"(() => {{ const s = {ROWS_BOX}; return !!s && s.value === '{rows}'; }})()"): return True
        time.sleep(0.5)
    print(f'The Rows per page box did not show within {seconds} seconds.', flush=True)
    return False


# The Columns button (its id changes every load, so found by its text) and one column's switch in its menu, by label.
COLUMNS_BTN = "[...document.querySelectorAll('button')].find(b => (b.innerText || '').trim() === 'Columns' && b.getClientRects().length)"
def column_switch(name):
    return ("[...document.querySelectorAll('input[id^=\"custom-switch-col-\"]')].find(i => { const l = document.querySelector('label[for=\"' + i.id + '\"]');"
            f" return !!l && l.innerText.trim().toLowerCase() === {json.dumps(name.lower())}; }})")


def set_columns(page, names, seconds=30):
    """Turns on these columns (Columns menu labels, e.g. Postal code, Address) when not on already; others stay as they are."""
    end = time.monotonic() + seconds
    while not page.eval(f'!!{COLUMNS_BTN}'):
        if time.monotonic() > end:
            print('The Columns button did not show (window too narrow?), so the columns were not set.', flush=True)
            return False
        time.sleep(0.5)
    opened = False
    if not page.eval(f'!!{column_switch(names[0])}'):  # Menu closed: open it.
        page.eval(f'{COLUMNS_BTN}.click()')
        opened = True
        time.sleep(1)
    done, missing = [], []
    for name in names:
        sw = column_switch(name)
        if not page.eval(f'!!{sw}'):
            missing.append(name); continue
        if not page.eval(f'{sw}.checked'):
            page.eval(f'{sw}.click()')
            time.sleep(0.3)
        if page.eval(f'{sw}.checked'): done.append(name)
        else: missing.append(name)
    if opened: page.eval(f'{COLUMNS_BTN}.click()')  # Close the menu again.
    if done: print('Columns on: ' + ', '.join(done) + '.', flush=True)
    if missing: print('Could not turn on: ' + ', '.join(missing) + '.', flush=True)
    return not missing


def bigger_sizes_shown(page, seconds=30):
    """Whether the Rows per page box offers 10000 (None if the box did not show)."""
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        opts = page.eval(f"(() => {{ const s = {ROWS_BOX}; return s ? [...s.options].map(o => o.value) : null; }})()")
        if opts: return '10000' in opts
        time.sleep(0.5)
    return None


def main():
    page = vault_page()
    page.s.settimeout(60)
    sign_in(page)
    for attempt in range(3):  # Vault sometimes reloads itself once more without the change: then do it again.
        load_patched(page)
        page.s.settimeout(15)
        if bigger_sizes_shown(page) is not False: break
        print('Vault reloaded without the bigger sizes; trying again...', flush=True)
        page.s.settimeout(60)
    print('Rows per page can now be 1, 5, 10, 20, 50, 100, 200, 500 or 10000 (until the next normal reload).')
    rows = sys.argv[sys.argv.index('--rows') + 1] if '--rows' in sys.argv else None
    if rows:
        page.s.settimeout(15)
        if not pick_rows(page, rows): sys.exit(f'Could not set Rows per page to {rows}. Pick it in the box yourself.')
        print(f'OK: Vault is open on Leads & Customers, Rows per page is set to {rows}.', flush=True)
    if '--columns' in sys.argv:
        page.s.settimeout(15)
        names = [n.strip() for n in sys.argv[sys.argv.index('--columns') + 1].split(',') if n.strip()]
        if not set_columns(page, names): sys.exit('Some columns were not set. Turn them on in the Columns menu yourself.')


def load_patched(page):
    """Opens Leads & Customers fresh, with the bigger Rows per page sizes put into this tab's copy of Vault's script."""
    tab = Tab(page)
    tab.call('Network.enable')
    tab.call('Network.setCacheDisabled', cacheDisabled=True)
    tab.call('Fetch.enable', patterns=[{'urlPattern': 'https://vault.torosteel.com/assets/index-*.js', 'requestStage': 'Response'}])
    try:
        tab.send('Page.navigate', url=LEADS_URL)  # Loads Leads & Customers fresh, so the patched script is used.
        paused = tab.event('Fetch.requestPaused', 30)
        if not paused: sys.exit('Vault reloaded, but its main script was not seen. Nothing was changed.')
        rid = paused['params']['requestId']
        body = tab.call('Fetch.getResponseBody', requestId=rid)
        code = base64.b64decode(body['body']) if body.get('base64Encoded') else body['body'].encode()
        if len(OLD.findall(code)) != 1:
            tab.call('Fetch.continueRequest', requestId=rid)
            sys.exit('Vault\'s script has changed (the Rows per page list was not found once), so nothing was changed.')
        code = OLD.sub(NEW, code)
        headers = [h for h in paused['params'].get('responseHeaders', []) if h['name'].lower() not in ('content-length', 'content-encoding')]
        tab.call('Fetch.fulfillRequest', requestId=rid, responseCode=paused['params'].get('responseStatusCode', 200),
                 responseHeaders=headers, body=base64.b64encode(code).decode())
    finally:
        try:
            tab.call('Fetch.disable')
            tab.call('Network.setCacheDisabled', cacheDisabled=False)
        except RuntimeError:
            pass


if __name__ == '__main__':
    main()
