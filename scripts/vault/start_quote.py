r"""Vault automation flow in the Vault Edge window (debug port 9230), built like the RingCentral scripts
(rc_go_active.py): each step is a small JavaScript check that finds a visible, enabled element and clicks it
(element.click()), retried by wait() until it works or its time runs out, then Stop says which step failed.

Selectors come from tests\picks\picks.md. The customer comes from the menu's Future button as one JSON line on stdin
(phone, address, city, state, zip: the customer picked on the Building tab); run by hand with no stdin, it uses
tests\test_customer.json.
  0. Load Create Quote fresh (the window may have been on any page).
  1. The moment the page's only button is Sign In With Microsoft, click it, then wait for Create Quote to come back.
  2. Open the Search By list and choose Phone.
  3. Type the customer's phone number in the Phone Number box.
  4. Click Search.
  5. Click the customer in the results.
  6. Product line: Future Buildings.
  7. Site Address: type the customer's full address (street, city, state, ZIP), then choose the first suggestion in the list
     under it. The script finishes here for now; steps 8-13 are kept in the code but skipped.
  8. Models: A.   9. Size: 25x15.   10. Foundation: Standard.
  11. Importance Cat. (Use Case): Low.   12. Collateral Load: Cold Storage 0 psf.
  13. Preview Quotes.

  python start_quote.py [port] < customer.json
"""
import json, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))  # scripts\, where rc_debug and rc_open_text are
import rc_debug as r  # noqa: E402  (the RingCentral scripts' debug-port client)
from rc_open_text import Stop, wait  # noqa: E402

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 9230
SITE = 'vault.torosteel.com'
START = 'https://vault.torosteel.com/create-quote'
TEST_CUSTOMER = HERE.parents[1] / 'tests' / 'test_customer.json'


def read_customer():
    """The customer from the menu (a JSON line on stdin), else the test customer."""
    line = '' if sys.stdin is None or sys.stdin.isatty() else sys.stdin.readline().strip()
    if line:
        return json.loads(line)
    return json.loads(TEST_CUSTOMER.read_text(encoding='utf-8-sig'))['customer']


CUSTOMER = {}  # Filled in by main().

# Same helpers as the RingCentral scripts: seen = shown on screen, off = disabled, say = its text in one line,
# hit = click the first enabled one (only checks when act is false).
LIB = r"""
 const seen = e => e.getClientRects().length > 0;
 const off = e => !!e.disabled || e.getAttribute('aria-disabled') === 'true' || !!e.closest('[disabled],[aria-disabled="true"]');
 const say = s => (s || '').replace(/\s+/g, ' ').trim();
 const all = sel => [...document.querySelectorAll(sel)].filter(seen);
 const hit = l => { const e = l.find(x => !off(x)); if (!e) return false; if (act) { e.scrollIntoView({block: 'center'}); e.click(); } return true; };
"""


def js(body, act=True):
    return f'(() => {{ const act = {json.dumps(act)};' + LIB + body + '})()'


BUTTONS = "all('button,[role=button],input[type=button],input[type=submit]').filter(e => !off(e))"
# Search By list: the dropdown button in the "Search By" group (pick 1). Its choices are buttons (pick 2).
SEARCH_BY = ("return hit(all('.dropdown-toggle').filter(e => { const g = e.closest('.input-group') || e.parentElement;"
             " return g && say(g.innerText).startsWith('Search By'); }));")
PHONE = "return hit(all('button,.dropdown-item').filter(e => say(e.innerText) === 'Phone'));"
PHONE_BOX = json.dumps('input[placeholder="Phone Number"]')  # pick 3
FOCUS_PHONE = (f"const e = all({PHONE_BOX})[0]; if (!e) return false; if (act) {{ e.scrollIntoView({{block: 'center'}}); e.focus(); e.select(); }}"
               f" return document.activeElement === e;")
PHONE_TYPED = f"const e = all({PHONE_BOX})[0]; return e ? e.value.replace(/\\D/g, '') : '';"
SEARCH = "return hit(all('button.btn-primary').filter(e => say(e.innerText).endsWith('Search')));"  # pick 4
# The first result: the card around its View Contact button (pick 5 had only a long position path).
RESULT_CARD = """const v = all('button,a').find(e => say(e.innerText).endsWith('View Contact'));
 let c = v; while (c && c.parentElement && c.getBoundingClientRect().width < 300) c = c.parentElement;"""
RESULT_NAME = RESULT_CARD + " return c ? say(c.innerText).replace(/View Contact$/, '').trim() : '';"
RESULT = RESULT_CARD + " return !!c && hit([c]);"
# The list under a field's label (Models, Size, Importance Cat. (Use Case), Collateral Load): on the page each is a
# label.form-label with its .dropdown-toggle right after it, in the same box. Picks 9, 11, 14, 16 and 20 only had long
# position paths, so the label is used to find it.
def dropdown(label):
    return (f"const l = all('label.form-label').find(e => say(e.innerText) === {json.dumps(label)});"
            " return !!l && hit([l.parentElement.querySelector('.dropdown-toggle')].filter(Boolean).filter(seen));")


def choice(text):
    """A choice in an open list (picks 10, 12, 15, 17 are buttons with exactly this text)."""
    return f"return hit(all('button,[role=option],.dropdown-item').filter(e => say(e.innerText) === {json.dumps(text)}));"


OPEN_MENU = "return all('.dropdown-menu.show').length > 0;"  # A list is open (its choices are .dropdown-item buttons).
FUTURE_BUILDINGS = "return hit(all('label').filter(e => say(e.innerText).endsWith('Future Buildings')));"  # pick 7
ADDRESS_BOX = json.dumps('input[placeholder="Enter address"]')  # pick 8
FOCUS_ADDRESS = (f"const e = all({ADDRESS_BOX})[0]; if (!e) return false; if (act) {{ e.scrollIntoView({{block: 'center'}}); e.focus(); e.select(); }}"
                 " return document.activeElement === e;")
# Pick 19: the suggestions open as a list of buttons right under the address box; the first is the closest match.
SUGGESTION = (f"const box = all({ADDRESS_BOX})[0]; if (!box) return false; const b = box.getBoundingClientRect();"
              " return hit(all('button').filter(e => { const r = e.getBoundingClientRect();"
              " return r.top >= b.bottom - 2 && r.top < b.bottom + 400 && r.left < b.right && r.right > b.left && say(e.innerText).includes(','); })"
              ".sort((x, y) => x.getBoundingClientRect().top - y.getBoundingClientRect().top));")
STANDARD = "return hit(all('label').filter(e => say(e.innerText) === 'Standard'));"  # pick 13
PREVIEW = "return hit(all('button,a,span').filter(e => say(e.innerText).endsWith('Preview Quotes')).map(e => e.closest('button,a') || e));"  # pick 18
CREATE_QUOTE = "return location.pathname.startsWith('/create-quote') && all('.dropdown-toggle').length > 0;"


def digits(s):
    return ''.join(ch for ch in s if ch.isdigit())


def vault_page():
    """The Vault tab in the Edge window on PORT, the way app_page() finds RingCentral's."""
    r.use_port(('127.0.0.1', PORT))
    found = [t for t in r.targets(3) if t.get('type') == 'page' and SITE in t.get('url', '')]
    if not found: raise Stop(f'no {SITE} page is open in the Edge window on port {PORT}.')
    return r.Page(found[0]['webSocketDebuggerUrl']).wake()


def reconnect(seconds):
    """After a page change that can replace the tab's connection (signing in goes to Microsoft and back):
    connect again once Create Quote is there."""
    held = {'p': None}
    def attempt():
        try:
            if held['p'] is None: held['p'] = vault_page()  # Keep one connection; open a new one only if it drops.
            return held['p'] if held['p'].eval(js(CREATE_QUOTE, False)) else None
        except (Stop, OSError, RuntimeError):
            held['p'] = None
            return None
    return wait(attempt, seconds)


# One check, run as often as possible while the site loads: the moment the page's only button is Sign In, click it
# (no waiting for the page to finish loading); or say Create Quote is already there. Pages from before the reload
# carry a mark (window.__vaultOld), so they never count.
FIRST_LOAD = js(f"""if (window.__vaultOld) return null;
 const b = {BUTTONS};
 if (b.length === 1 && /sign in/i.test(say(b[0].innerText))) {{ hit(b); return 'sign in: ' + say(b[0].innerText); }}
 return location.pathname.startsWith('/create-quote') && all('.dropdown-toggle').length > 0 ? 'ready' : null;""")


def go(p):
    p.eval('window.__vaultOld = true')
    p.call('Page.navigate', url=START)
    print('Loading Create Quote', flush=True)

    # 1. Sign In With Microsoft if it shows up, else straight on once Create Quote is there.
    found, end = None, time.monotonic() + 30
    while not found and time.monotonic() < end:
        try:
            found = p.eval(FIRST_LOAD)
        except (OSError, RuntimeError):
            time.sleep(0.05)  # Mid-load: the page is being replaced.
            try: p = vault_page()
            except (Stop, OSError, RuntimeError): pass
            continue
        if not found: time.sleep(0.03)
    if not found: raise Stop('neither Create Quote nor a Sign In button appeared.')
    if found.startswith('sign in: '):
        print(f'Clicked "{found[9:]}". Waiting for Create Quote (finish signing in if asked)...', flush=True)
        p = reconnect(120)
        if not p: raise Stop('Create Quote did not come back after signing in.')
    p.eval('window.__pickerOff && window.__pickerOff()')  # Automation only: no hover boxes from the element picker.
    print('Create Quote open', flush=True)

    # 2. Search By > Phone.
    if not wait(lambda: p.eval(js(SEARCH_BY)), 10): raise Stop('the Search By list could not be opened.')
    if not wait(lambda: p.eval(js(PHONE)), 5): raise Stop('Phone was not in the Search By list.')
    if not wait(lambda: p.eval(js(FOCUS_PHONE)), 5): raise Stop('the Phone Number box did not appear.')
    print('Search by Phone', flush=True)

    # 3. The phone number, typed the way the RingCentral scripts type (Input.insertText into the focused box).
    p.call('Input.insertText', text=CUSTOMER['phone'])
    if not wait(lambda: digits(CUSTOMER['phone']) in p.eval(js(PHONE_TYPED)), 3):
        raise Stop('the phone number did not go into the Phone Number box.')
    print(f'Phone typed: {CUSTOMER["phone"]}', flush=True)

    # 4. Search, 5. the first result.
    if not wait(lambda: p.eval(js(SEARCH)), 5): raise Stop('Search could not be clicked.')
    print('Search clicked', flush=True)
    if not wait(lambda: p.eval(js(RESULT, False)), 15): raise Stop('no customer came up for that phone number.')
    name = p.eval(js(RESULT_NAME))
    if not p.eval(js(RESULT)): raise Stop('the customer could not be clicked.')
    print(f'Customer clicked: {name}', flush=True)

    # 6. Product line.
    if not wait(lambda: p.eval(js(FUTURE_BUILDINGS)), 10): raise Stop('Future Buildings could not be chosen.')
    print('Future Buildings chosen', flush=True)

    # 7. Site address.
    if not wait(lambda: p.eval(js(FOCUS_ADDRESS)), 15): raise Stop('the Site Address box did not appear.')
    parts = [CUSTOMER.get(k, '').strip() for k in ('address', 'city', 'state', 'zip')]
    address = ', '.join(x for x in (parts[0], parts[1], f'{parts[2]} {parts[3]}'.strip()) if x)
    if not address: raise Stop('the customer has no address or ZIP to put in Site Address.')
    p.call('Input.insertText', text=address)
    print(f'Address typed: {address}', flush=True)
    if not wait(lambda: p.eval(js(SUGGESTION)), 10): raise Stop('no address suggestions came up under Site Address.')
    print('First address suggestion chosen', flush=True)
    print('Done.', flush=True)
    return  # Stops here, after the address suggestion. Remove this line to run the remaining steps below.

    # 8-12. The building: each list is opened under its label, then the choice is clicked.
    # Each list is opened under its label and the choice clicked. A list can open before its choices have loaded
    # (Models waits on the address), so: open it, give the choice 2 s to show, else close and reopen; up to 20 s.
    def choose(label, find_choice, shown):
        end = time.monotonic() + 20
        while time.monotonic() < end:
            if not p.eval(js(OPEN_MENU, False)):
                if not wait(lambda: p.eval(js(dropdown(label))), 5): raise Stop(f'the {label} list could not be opened.')
            if wait(lambda: p.eval(js(find_choice)), 2):
                print(f'{label}: {shown}', flush=True)
                return
            p.eval(js(dropdown(label)))  # Close the list (its choices were not there yet); it is opened again above.
            time.sleep(0.5)
        raise Stop(f'{shown} was not in the {label} list.')

    choose('Models', choice('A'), 'A')
    # Pick 12: the size whose name starts with 25x15 (its full name also shows the inside measurements).
    choose('Size', "return hit(all('button,[role=option],.dropdown-item').filter(e => say(e.innerText).startsWith('25x15')));", '25x15')
    if not wait(lambda: p.eval(js(STANDARD)), 5): raise Stop('Foundation Standard could not be chosen.')
    print('Foundation: Standard', flush=True)
    choose('Importance Cat. (Use Case)', choice('Low'), 'Low')
    choose('Collateral Load', choice('Cold Storage 0 psf'), 'Cold Storage 0 psf')

    # 13. Preview Quotes.
    if not wait(lambda: p.eval(js(PREVIEW)), 5): raise Stop('Preview Quotes could not be clicked.')
    print('Preview Quotes clicked', flush=True)
    print('Done.', flush=True)


def main():
    try:
        CUSTOMER.update(read_customer())
        if not digits(CUSTOMER.get('phone', '')): raise Stop('the customer has no phone number to search Vault by.')
        go(vault_page())
    except Stop as stop:
        sys.exit(f'Stopped: {stop}')
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(f'Stopped: the Vault window could not be reached ({type(error).__name__}). Is it open with debug port {PORT} on?')


if __name__ == '__main__':
    main()
