"""Drop the voicemail, choose Left Voicemail, Submit, then Send the email RingCentral opens.
Then click Stop dialing so the next lead does not dial, open a new text to the customer with
data/clearance_text.txt ([Name] = their first name), SEND it with Enter, then paste and send data/US Liquidation.png
in the same conversation (as Send pics does), save them as a contact
(Add contact > Create new contact: first, last, email, phone > Save > Close), go back to the Agent page
and click Start dialing. (The --text-only test does not start dialing.)
With Settings > Send text after voicemail drop off, or for a Canadian lead (address or area code), it stops once
the email is sent: no Stop dialing, text, picture or contact.

  python rc_drop_voicemail.py          check only: says whether the flow could run now
  python rc_drop_voicemail.py --live   really do it, once. ENDS THE CURRENT CALL, EMAILS AND TEXTS THE CUSTOMER.
  python rc_drop_voicemail.py --after-stop   test the text and contact steps on the test customer (data/test_live_customer.json):
                                             Text page, text SENT, contact. No agent session needed. Only in Edge with debugging on.
  python rc_drop_voicemail.py --text-only   test the steps after Stop dialing: draft the text (NOT sent) to the lead on screen, save the contact, go back to Agent.

Each step must be confirmed before the next.
"""
import json, os, re, subprocess, sys, time
from urllib.parse import urlsplit
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
import rc_open_text as text
from rc_no_answer import CX, SHELL, wait
from rc_read_lead import LEAD
from rc_skip_canada import canadian
from rc_start_dialing import BTN, START, ensure_countdown

# The dialer's one big button: Stop dialing during the countdown, Start dialing once stopped. With act, clicks Stop dialing.
STOP = "((act) => { const b = " + BTN + r""".filter(e => e.tagName === 'BUTTON');
 if (b.length !== 1) return {label: '', on: false, did: false};
 const e = b[0], label = (e.getAttribute('aria-label') || e.innerText).replace(/\s+/g, ' ').trim().toLowerCase();
 const on = !e.disabled && e.getAttribute('aria-disabled') !== 'true';
 const did = !!act && on && label === 'stop dialing';
 if (did) e.click();
 return {label, on, did};
})(%s)"""

CLEARANCE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'data', 'clearance_text.txt')
# Sent right after the text, in the same conversation, the way Send pics sends the quote picture.
# data/US Liquidation.jpg (or .png): a JPG is pasted as the file itself, so it stays small enough for a picture text.
PICTURES = [os.path.join(os.path.dirname(CLEARANCE), 'US Liquidation' + ext) for ext in ('.jpg', '.jpeg', '.png')]


def picture_file():
    return next((f for f in PICTURES if os.path.isfile(f)), '')
ACT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'ACT', 'act.exe')

assert CX.count("'no answer'") == 1
CALL_PAGE = r"/^#\/home\/interaction\/phone\/detail\/[^/]+/.test(path)"
assert CX.count(CALL_PAGE) == 1
# The Voicemail button works on the preview page too, so any RingCX page will do. Left Voicemail must still be there.
CX_VOICEMAIL = CX.replace("'no answer'", "'left voicemail'").replace(CALL_PAGE, "path.startsWith('#/home/')")

# The script's own button is exactly "Voicemail". The dialer's say "Voicemail 1 (DROPS THE CALL)" and so on.
VOICEMAIL = r"""((act) => {
 const vis = e => !!e.getClientRects().length;
 const off = e => e.matches(':disabled') || !!e.closest('[disabled],[aria-disabled="true"],[inert]');
 const name = e => (e.innerText || e.value || '').replace(/\s+/g, ' ').trim().toLowerCase();
 const b = [...document.querySelectorAll('button,input[type="submit"]')].filter(e => vis(e) && !off(e) && name(e) === 'voicemail');
 const ok = b.length > 0;
 if (act && ok) b[0].click();
 return {count: b.length, ok};
})(%s)"""

OLD_PHONE = r'\(?877\)?[\s.-]*870[\s.-]*8676'  # The template's number.
NEW_PHONE = '(616) 600-9088 ext. 349'
CAPS_NAME = r"(?<=\bHi\s)\p{Lu}[\p{Lu}\s.'’-]*\p{Lu}(?=,)"  # An all-capitals name in the greeting.

# The email's message: how often the old and new numbers are in it. With act, selects the old one so typing replaces it.
PHONE = r"""((act, oldText, newText) => {
 const seen = e => e.getClientRects().length > 0;
 const q = (id, root) => [...(root || document).querySelectorAll(`[data-aid="${id}"],[data-test-automation-id="${id}"],#${id}`)].filter(seen);
 let box = null;
 for (const b of q('send')) for (let x = b.parentElement; x && x !== document.body; x = x.parentElement)
  if (q('discard', x).length && q('subject', x).length && q('to', x).length) { box = x; break; }
 const editors = box ? [...box.querySelectorAll('[contenteditable="true"]')].filter(seen).filter(e => !e.parentElement.closest('[contenteditable="true"]')) : [];
 if (editors.length !== 1) return {editors: editors.length, old: 0, now: 0};
 const ed = editors[0], nodes = [], walk = document.createTreeWalker(ed, NodeFilter.SHOW_TEXT);
 let all = '';
 while (walk.nextNode()) { nodes.push([walk.currentNode, all.length]); all += walk.currentNode.data; }
 const hits = [...all.matchAll(new RegExp(oldText, 'gu'))];
 const out = {editors: 1, old: hits.length, now: all.split(newText).length - 1, found: hits.length === 1 ? hits[0][0] : '', selected: false};
 if (act && hits.length === 1) {
  const at = n => { for (const [node, start] of nodes) if (n <= start + node.data.length) return [node, n - start]; };
  const first = hits[0].index, range = document.createRange();
  const [a, i] = at(first + 1), [b, j] = at(first + hits[0][0].length);
  ed.focus(); range.setStart(a, i - 1); range.setEnd(b, j);
  const sel = window.getSelection(); sel.removeAllRanges(); sel.addRange(range);
  out.selected = sel.toString() === hits[0][0] && ed.contains(document.activeElement);
 }
 return out;
})(%s)"""

# The email window: the one Send that shares a window with Discard and a subject.
EMAIL = r"""((act, to) => {
 const q = (id, root) => [...(root || document).querySelectorAll(`[data-aid="${id}"],[data-test-automation-id="${id}"],#${id}`)].filter(e => e.getClientRects().length);
 const button = e => e.closest('button') || e.querySelector('button') || e;
 const sends = [...new Set(q('send').map(button))];
 const found = [];
 for (const b of sends) {
  for (let box = b.parentElement; box && box !== document.body; box = box.parentElement) {
   if (q('discard', box).length && q('subject', box).length && q('to', box).length) { found.push([b, box]); break; }
  }
 }
 if (found.length !== 1) return {open: found.length, ready: false, to: []};
 const [b, box] = found[0];
 const words = q('to', box).map(e => [e.value, e.innerText, e.parentElement && e.parentElement.innerText, ...[...e.querySelectorAll('input')].map(i => i.value)].join(' ')).join(' ');
 const mails = [...new Set((words.match(/[^\s<>,;()]+@[^\s<>,;()]+\.[^\s<>,;()]+/g) || []).map(x => x.toLowerCase()))];
 const ready = !b.disabled && b.getAttribute('aria-disabled') !== 'true';
 const right = mails.length === 1 && (!to || mails[0] === to);
 let did = false;
 if (act && ready && right) { b.click(); did = true; }
 return {open: 1, ready, to: mails.length, right, did};
})(%s)"""


def cx_worlds(p):
    """A context for every RingCX frame, since the script can be in a frame of its own."""
    return [p.call('Page.createIsolatedWorld', frameId=f['id'], worldName='rc_debug')['executionContextId']
            for f in p.frames() if urlsplit(f['url']).hostname == 'ringcx.ringcentral.com']


def voicemail(p, worlds, act=False):
    """Returns whether there is an enabled Voicemail button. With act, clicks it."""
    for w in worlds:
        if p.eval(VOICEMAIL % 'false', w)['ok']: return p.eval(VOICEMAIL % 'true', w)['ok'] if act else True
    return False


def email(p, act=False, to=''):
    return p.eval(EMAIL % f'{json.dumps(act)}, {json.dumps(to)}')


def message(p, old, new, act=False):
    return p.eval(PHONE % f'{json.dumps(act)}, {json.dumps(old)}, {json.dumps(new)}')


def replace(p, old, new, what):
    """Replace the one match in the email. Stops, leaving the email unsent, if that cannot be confirmed."""
    if not message(p, old, new, True).get('selected'): sys.exit(f'Stopped: the {what} could not be selected, so the email was not sent.')
    p.call('Input.insertText', text=new)


def greeting_name(first):
    """The first name to greet with, or '' when it is only an initial (one letter, such as "J" or "J.")."""
    return first if len(re.sub(r'[\W\d_]', '', first or '')) > 1 else ''


def proper(name):
    """ERIC as Eric, MARY-ANN as Mary-Ann, O'NEIL as O'Neil. Initials without a vowel, such as JP, stay."""
    return re.sub(r"[^\W\d_]+", lambda m: m[0] if len(m[0]) < 3 and not re.search('[AEIOUY]', m[0]) else m[0].capitalize(), name)


INITIAL_GREETING = r"\bHi\s+\p{L}\.?(?=,)"  # "Hi J," or "Hi J.,": a greeting to a one-letter first name.


def fix_email(p):
    """Jeff's number, no all-capitals name, and no one-letter name ("Hi J," becomes "Hi,")."""
    if not wait(lambda: (lambda s: s['old'] or s['now'])(message(p, OLD_PHONE, NEW_PHONE)), 6): sys.exit('Stopped: the phone number to replace was not found, so the email was not sent.')
    if message(p, OLD_PHONE, NEW_PHONE)['old'] == 1: replace(p, OLD_PHONE, NEW_PHONE, 'phone number')
    if not wait(lambda: (lambda s: s['old'] == 0 and s['now'] == 1)(message(p, OLD_PHONE, NEW_PHONE)), 3):
        sys.exit('Stopped: the phone number was not replaced cleanly, so the email was not sent. Check it.')
    print('Phone number replaced', flush=True)
    name = message(p, CAPS_NAME, NEW_PHONE)['found']
    if name and proper(name) != name:
        replace(p, CAPS_NAME, proper(name), 'name')
        if not wait(lambda: message(p, r'(?<=\bHi\s)' + re.sub(r"[^\w\s]", lambda m: '\\u%04x' % ord(m[0]), proper(name)) + '(?=,)', NEW_PHONE)['old'] == 1, 3):
            sys.exit('Stopped: the name was not changed cleanly, so the email was not sent. Check it.')
        print('Name fixed', flush=True)
    if message(p, INITIAL_GREETING, NEW_PHONE)['old'] == 1:
        replace(p, INITIAL_GREETING, 'Hi', 'one-letter name')
        if not wait(lambda: message(p, INITIAL_GREETING, NEW_PHONE)['old'] == 0 and message(p, r'\bHi,', NEW_PHONE)['old'] >= 1, 3):
            sys.exit('Stopped: the one-letter name was not taken out cleanly, so the email was not sent. Check it.')
        print('One-letter name taken out of the greeting', flush=True)


def look(p, c, act='', want=''):
    return p.eval(CX_VOICEMAIL % f'{json.dumps(act)}, {json.dumps(want)}', c)


def lead_email(p, c):
    try:
        value = (p.eval(LEAD, c)['fields'].get('Email') or '').strip().lower()
    except (KeyError, TypeError, AttributeError, RuntimeError):
        return ''
    return value if '@' in value else ''


def lead_key(p, c):
    """Who is open, to notice a different lead. Blank if it cannot be read."""
    try:
        lead = p.eval(LEAD, c)
        return lead['name'], lead['phone']
    except (KeyError, TypeError, RuntimeError):
        return '', ''


def clearance_text():
    """The text template, or stops before anything is done."""
    try:
        with open(CLEARANCE, encoding='utf-8-sig') as f: body = f.read().strip()
    except OSError:
        sys.exit('Stopped: data/clearance_text.txt could not be read. Nothing was done.')
    if '[Name]' not in body: sys.exit('Stopped: data/clearance_text.txt has no [Name] in it. Nothing was done.')
    return body


# Canadian area codes: a lead with one of these numbers is treated as Canadian even without a Canadian address.
CANADA_AREA_CODES = {
    '204', '226', '236', '249', '250', '257', '263', '289', '306', '343', '354', '365', '367', '368', '382', '387', '403',
    '416', '418', '428', '431', '437', '438', '450', '460', '468', '474', '506', '514', '519', '537', '548', '579', '581',
    '584', '587', '604', '613', '639', '647', '672', '683', '705', '709', '742', '753', '778', '780', '782', '807', '819',
    '825', '867', '873', '879', '902', '905', '942'}


def canada_reason(p, c, number):
    """Why the lead on screen is Canadian (its address, as Skip Canadian leads reads it, or its area code), or ''."""
    try: why = canadian(p.eval(LEAD, c))
    except (KeyError, TypeError, AttributeError, RuntimeError): why = ''
    if not why and number[:3] in CANADA_AREA_CODES: why = f'area code {number[:3]}'
    return why


def lead_text(p, c):
    """The lead's 10-digit number, first and last name, read while the lead is still open. Blank if missing.
    The last name is everything after the first word, as in the leads CSV."""
    try:
        lead = p.eval(LEAD, c)
        number, name = re.sub(r'\D', '', lead['phone'] or ''), (lead['name'] or '').strip()
    except (KeyError, TypeError, RuntimeError):
        return '', '', ''
    if len(number) == 11 and number[0] == '1': number = number[1:]
    if not re.fullmatch(r'[2-9][0-9]{9}', number, re.ASCII): number = ''
    first, _, last = name.partition(' ') if name and name.upper() != 'NULL' else ('', '', '')
    return number, proper(first), proper(last.strip())


def stop_dialing(p, c, sent_closed):
    """Click Stop dialing as soon as the next lead's countdown shows it. Stops the script if that cannot be confirmed.

    If dialing never restarts (Start dialing ready for 3 s with the email closed), there is nothing to stop.
    """
    idle_since = [None]

    def step():
        s = p.eval(STOP % 'true', c)
        if s['did']: return 'clicked'
        idle = s['label'] == 'start dialing' and s['on'] and sent_closed() and not p.eval(SHELL)['endOn']
        idle_since[0] = (idle_since[0] or time.monotonic()) if idle else None
        return 'idle' if idle_since[0] and time.monotonic() - idle_since[0] >= 3 else None

    done = wait(step, 15)
    check = 'CHECK RINGCENTRAL: the next lead may be dialing. No text was opened.'
    if not done: sys.exit(f'Stopped: email sent, but Stop dialing could not be clicked. {check}')
    if done == 'clicked':
        if not wait(lambda: (lambda s: s['label'] == 'start dialing')(p.eval(STOP % 'false', c)), 3):
            sys.exit(f'Stopped: email sent and Stop dialing clicked, but it did not change to Start dialing. {check}')
        print('Stop dialing clicked', flush=True)
    else:
        print('Dialing was not running', flush=True)


def back_to_agent(p):
    """Ctrl+Alt+4 opens Agent. Returns whether it is open."""
    on_agent = lambda: p.eval('location.pathname').startswith('/ring_cx/agent')
    if on_agent(): return True
    text.key(p, '4', 'Digit4', 0x34, 3)
    return bool(text.wait(on_agent, 5))


def start_dialing_again(p, load_seconds=30, settle=1.0):
    """Back on Agent: once the page has loaded and Start dialing has been ready for a moment, click it and check
    dialing really started. Clicks again only while it still shows Start dialing. The RingCX frame may have reloaded,
    so it is found each time."""
    def button():
        c = p.cx_context()
        return (c, p.eval(STOP % 'false', c)) if c else (None, {'label': '', 'on': False})

    def ready():
        if not p.eval("location.pathname.startsWith('/ring_cx/agent') && document.readyState === 'complete'"): return None
        shell = p.eval(SHELL)
        if shell['endOn'] or shell['ringing'] or shell['pending']: return None
        c, s = button()
        return c if s['label'] == 'start dialing' and s['on'] else None

    def started():
        shell = p.eval(SHELL)
        return button()[1]['label'] == 'stop dialing' or shell['endOn'] or shell['ringing'] or 'TRANSITION' in shell['pill'] or 'ENGAGED' in shell['pill']

    give_up = 'Stopped: everything else is done, but Start dialing could not be clicked. Click it yourself.'
    if r.safe_mode():
        print(r.SAFE + 'Start dialing NOT clicked', flush=True)
        return
    for attempt in (1, 2, 3):
        since, end = None, time.monotonic() + load_seconds
        while time.monotonic() < end:
            if started(): break  # Already dialing: nothing to click.
            c = ready()
            since = (since or time.monotonic()) if c else None
            if since and time.monotonic() - since >= settle: break
            time.sleep(0.25)
        else:
            sys.exit(give_up)
        if started():
            print('Dialing already started', flush=True)
            return
        ensure_countdown(p)  # The RingCX page may have reloaded and lost the Settings countdown.
        if p.eval(START, c) != 'clicked Start dialing': continue
        if text.wait(started, 5):
            print('Start dialing clicked', flush=True)
            return
        print('Start dialing did not take, trying again', flush=True)
    sys.exit(give_up)


def clipboard_file_is(path):
    """Whether the clipboard holds exactly this one file (as Copy in File Explorer puts it there)."""
    import ctypes as C
    from ctypes import wintypes as W
    user32, shell32 = C.windll.user32, C.windll.shell32
    user32.OpenClipboard.argtypes, user32.GetClipboardData.argtypes, user32.GetClipboardData.restype = (W.HWND,), (W.UINT,), W.HANDLE
    shell32.DragQueryFileW.argtypes = (W.HANDLE, W.UINT, W.LPWSTR, W.UINT)
    for _ in range(10):
        if user32.OpenClipboard(None): break
        time.sleep(0.1)
    else:
        return False
    try:
        drop = user32.GetClipboardData(15)  # CF_HDROP
        if not drop or shell32.DragQueryFileW(drop, 0xFFFFFFFF, None, 0) != 1: return False
        name = C.create_unicode_buffer(1024)
        shell32.DragQueryFileW(drop, 0, name, 1024)
        return os.path.normcase(os.path.abspath(name.value)) == os.path.normcase(os.path.abspath(path))
    finally:
        user32.CloseClipboard()


def copy_picture(picture):
    """Put the picture on the clipboard, ready for Ctrl+V. Returns the check paste_picture makes just before pasting."""
    hide = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    if picture.lower().endswith('.png'):
        run = subprocess.run([ACT, 'copypng', '-Png', picture], capture_output=True, text=True, timeout=30, creationflags=hide)
        return text.clipboard_has if not run.returncode else None
    run = subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command',
                          'Set-Clipboard -LiteralPath $env:RC_PICTURE'], env={**os.environ, 'RC_PICTURE': picture},
                         capture_output=True, text=True, timeout=30, creationflags=hide)
    return clipboard_file_is if not run.returncode and clipboard_file_is(picture) else None


def send_picture(p):
    """Copy data/US Liquidation.jpg (or .png) to the clipboard, paste it into the open conversation once the box is
    ready, and click Send once (rc_open_text's Send pics steps). '' when sent, else what went wrong."""
    picture = picture_file()
    if not picture: return 'the picture was not sent: data/US Liquidation.jpg is missing.'
    try:
        has = copy_picture(picture)
        if not has: return 'the picture was not sent: it could not be copied to the clipboard.'
        text.paste_picture(p, picture, has=has)
        print('Picture pasted', flush=True)
        text.send_picture(p, p.eval(text.CONVERSATION_PATH))
        print('Picture sent', flush=True)
    except text.Stop as stop:
        return str(stop)
    except (OSError, subprocess.SubprocessError) as error:
        return f'the picture was not sent: it could not be copied ({type(error).__name__}).'
    return ''


def send_text(p, number, first, body, done='email sent', send=False, last='', email='', step=lambda name: None, agent=True):
    """Open a new text and write the message, press Enter only with send, save the contact, then go back to Agent
    (unless agent=False). step(name) is told as each part starts, for a test to show where it is."""
    greet = greeting_name(first)  # No name in the greeting when the first name is only one letter.
    message = body.replace('[Name]', greet) if greet else body.replace(' [Name]', '').replace('[Name]', '')
    problem = ''
    try:
        step('Text: Ctrl+Alt+5, Alt+T, paste, Next, Send' if send else 'Text: open and write (not sent)')
        text.focus_ringcentral()
        try: p.call('Page.bringToFront')  # The RingCentral tab, when it runs in Edge.
        except RuntimeError: pass
        text.text_page(p)
        if send and r.safe_mode():
            print(r.SAFE + 'the text will be written but NOT sent', flush=True)
            send = False
        if send:
            # Paste into New text before Next, then press Send once the conversation has loaded.
            name = text.open_text(p, number, message=message)
            print('Text opened', flush=True)
            if text.place_message(p, number, name, message) == 'sent':
                print('Text was sent by Next', flush=True)
            else:
                text.send_message(p, number, name, message)
            print('Text sent', flush=True)
            step('Picture: copy, paste, Send')
            problem = send_picture(p)  # A picture problem still lets the contact be saved; it is reported after.
        else:
            # The test never risks sending: open the conversation first, then write the message in it.
            name = text.open_text(p, number)
            print('Text opened', flush=True)
            text.write_message(p, number, name, message)
            print('Text written, not sent', flush=True)
        done += ' and text ' + ('sent' if send else 'written (not sent)')
        step('Contact: Add contact, Create new contact, fill in, Save, Close')
        if text.add_contact(p, number, name, first, last, email): print('Contact saved', flush=True)
        else: print('No Add contact button (already a contact?), contact not added', flush=True)
    except text.Stop as stop:
        problem = str(stop) + (' Also, ' + problem if problem else '')
    if not agent:
        if problem: sys.exit(f'Stopped: {done}, but {problem}')
        return
    step('Back to Agent: Ctrl+Alt+4')
    back = back_to_agent(p)
    if back: print('Back on Agent', flush=True)
    if problem: sys.exit(f'Stopped: {done}, but {problem}' + ('' if back else ' Agent could not be reopened either.'))
    if not back: sys.exit(f'Stopped: {done}, but Agent could not be reopened. Press Ctrl+Alt+4.')


def text_only():
    """Test of the steps after Stop dialing: draft the text to the lead open on Agent, then go back. Sends nothing."""
    body = clearance_text()
    p = r.pick('shell')
    c = p and p.cx_context()
    if not c: sys.exit('Stopped: RingCentral Agent page not found. Nothing was done.')
    shell = p.eval(SHELL)
    if shell['endOn'] or shell['ringing'] or 'ENGAGED' in shell['pill']: sys.exit('Stopped: a call is active. Nothing was done.')
    number, first, last = lead_text(p, c)
    if not number: sys.exit('Stopped: the lead on screen has no valid 10-digit number. Nothing was done.')
    print(f'Lead on screen: {first or "(no first name)"}, number ending {number[-4:]}', flush=True)
    send_text(p, number, first, body, 'test', last=last, email=lead_email(p, c))
    print('Done. Text drafted in RingCentral, NOT sent. Contact checked.')


TEST_CUSTOMER = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'data', 'test_live_customer.json')


def test_customer():
    """(number, first, last, email) of the test customer in data/test_live_customer.json."""
    try:
        with open(TEST_CUSTOMER, encoding='utf-8-sig') as f: cust = json.load(f)['customer']
    except (OSError, ValueError, KeyError, TypeError):
        sys.exit('Stopped: data/test_live_customer.json could not be read. Nothing was done.')
    number = re.sub(r'\D', '', cust.get('phone') or '')
    if len(number) == 11 and number[0] == '1': number = number[1:]
    if not re.fullmatch(r'[2-9][0-9]{9}', number, re.ASCII): sys.exit('Stopped: the test customer has no valid 10-digit number. Nothing was done.')
    return number, proper((cust.get('first') or '').strip()), proper((cust.get('last') or '').strip()), (cust.get('email') or '').strip()


def after_stop():
    """Test of the text, picture and contact steps, on the test customer: Text page, text and picture (sent), contact. No agent session,
    Agent page or dialing needed. Only uses the running Edge session that has RingCentral open with debugging on."""
    order = ('Load', 'Find', 'Text', 'Picture', 'Contact')  # Fixed numbers, even if a step is skipped.
    def step(name):
        n = next((i for i, start in enumerate(order, 1) if name.startswith(start)), '?')
        print(f'\n[Step {n} of {len(order)}] {name}', flush=True)

    step('Load the message and the test customer')
    body = clearance_text()
    number, first, last, email = test_customer()
    print(f'Test customer: {first} {last}, number ending {number[-4:]}', flush=True)
    step('Find Edge with RingCentral open')
    found = r.edge_ringcentral_port()
    if not found:
        sys.exit('Stopped: no Edge window with debugging on and RingCentral open was found. Nothing was done.')
    r.use_port(found)
    print(f'Using Edge ({r.address(*found)}) with RingCentral open.', flush=True)
    p = r.pick_ringcentral()
    if not p: sys.exit('Stopped: the RingCentral tab in Edge closed. Nothing was done.')
    p.call('Page.bringToFront')  # The Edge tab, so its keyboard shortcuts land.
    # No agent session or Agent page needed: the text step goes straight to the Text page (Ctrl+Alt+5).
    send_text(p, number, first, body, 'test run', send=True, last=last, email=email, step=step, agent=False)
    print('\nDone. Test text and picture sent, contact checked. Left on the Text page.')


def main(live, should_stop=lambda: False):
    send = r.text_after_voicemail()  # Settings > Send text after voicemail drop
    body = clearance_text() if send else ''
    p = r.pick('shell')
    c = p and p.cx_context()
    if not c: sys.exit('Stopped: RingCentral Agent page not found.')
    worlds = cx_worlds(p)
    if p.eval(SHELL)['endOn'] and not voicemail(p, worlds): sys.exit('Stopped: no enabled Voicemail button was found on the script page.')
    if not live: sys.exit('Ready: would drop the voicemail. Nothing done; add --live to do it.')
    # Hang up is missing or gray until the call connects. Once the form is open the call is over, so there is nothing to wait for.
    shell = p.eval(SHELL)
    if not shell['endOn'] and not shell['pending']:
        print('Waiting for the call to connect...', flush=True)
        before = lead_key(p, c)
        def connected():
            if should_stop(): sys.exit('Stopped: canceled. Voicemail was not clicked.')
            return p.eval(SHELL)['endOn']
        if not wait(connected, 90): sys.exit('Stopped: the call did not connect within 90 s. Voicemail was not clicked.')
        print('Connected', flush=True)
        after = lead_key(p, c)
        if all(before) and all(after) and before != after: sys.exit('Stopped: a different lead is on the call. Voicemail was not clicked.')
        worlds = cx_worlds(p)  # The page changes when the call connects.
        if not wait(lambda: voicemail(p, worlds), 10): sys.exit('Stopped: connected, but no enabled Voicemail button was found.')
    to = lead_email(p, c)
    number, first, last = lead_text(p, c)
    why = send and canada_reason(p, c, number)
    if why:
        # No text or picture to Canadian customers: the voicemail and its email still go as usual.
        print(f'Canadian lead ({why}): no text or picture will be sent.', flush=True)
        send = False
    skipped = f'the lead is Canadian ({why})' if why else 'Send text after voicemail drop is off in Settings'

    def disposition(action=''):
        state = look(p, c, action, want)
        if state['path'] != want: sys.exit('Stopped: the call page changed. Submit was not clicked.')
        return state

    def choose():
        state = disposition('radio')
        return state['chosen'] or state['did']

    if r.safe_mode(): sys.exit(r.SAFE + 'would click Voicemail now. Nothing was dropped, submitted or sent.')
    if not voicemail(p, worlds, True): sys.exit('Stopped: the Voicemail button changed. Nothing was done.')
    print('Voicemail clicked', flush=True)
    done = 'Voicemail was clicked'
    def over():
        now = p.eval(SHELL)
        return now['endOff'] and not any(word in now['pill'] for word in ('ENGAGED', 'TRANSITION'))
    if not wait(over, 30): sys.exit(f'Stopped: {done}, but the call did not end within 30 s. Submit was not clicked.')
    if not wait(lambda: look(p, c)['hasRadio'], 10): sys.exit(f'Stopped: {done}, but there is no Left Voicemail choice. Submit was not clicked.')
    want = look(p, c)['path']
    if not wait(choose, 5): sys.exit('Stopped: Left Voicemail did not become available. Submit was not clicked.')
    if not wait(lambda: disposition()['chosen'], 3): sys.exit('Stopped: Left Voicemail did not become selected. Submit was not clicked.')
    print('Left Voicemail selected', flush=True)
    if not wait(lambda: disposition()['submit'], 3): sys.exit('Stopped: Submit is not available.')
    if not look(p, c, 'submit', want)['did']: sys.exit('Stopped: the page or selection changed. Submit was not clicked.')
    print('Submit clicked', flush=True)

    def closed():
        return look(p, c)['path'] != want and not p.eval(SHELL)['pending']

    # RingCentral opens the email before it closes the call page.
    opened = wait(lambda: 'email' if email(p)['open'] else 'closed' if closed() else None, 12)
    if opened == 'closed':
        # It may still be on its way.
        if not wait(lambda: email(p)['open'], 2): sys.exit('Stopped: submitted, but no email window opened, so no email was sent.')
    elif not opened:
        sys.exit('Stopped: Submit was clicked, but no email window opened and the form did not close. Check RingCentral.')
    if not wait(lambda: (lambda s: s['ready'] and s['to'])(email(p)), 6): sys.exit('Stopped: submitted, but the email was not ready to send. Check it.')
    fix_email(p)
    time.sleep(0.3)  # Let RingCentral take in the change.
    state = email(p, True, to)
    if not state.get('did'):
        sys.exit('Stopped: submitted, but the email is not to this lead alone, so it was not sent. Check it.' if not state.get('right')
                 else 'Stopped: submitted, but Send could not be clicked. Check the email.')
    print('Send clicked', flush=True)
    if not send:
        # Text turned off in Settings, or a Canadian lead: no Stop dialing, text or contact; RingCentral moves on to the next lead itself.
        if not wait(lambda: not email(p)['open'], 8): sys.exit('Stopped: Send was clicked, but the email window did not close. Check it.')
        print('Email sent', flush=True)
        print(f'Done. Text skipped ({skipped}).')
        return
    # The next lead's countdown can start within a second or two, so watch for Stop dialing right away.
    stop_dialing(p, c, lambda: not email(p)['open'])
    if not wait(lambda: not email(p)['open'], 8): sys.exit('Stopped: Send was clicked, but the email window did not close. Check it.')
    print('Email sent', flush=True)
    if not number: sys.exit('Stopped: email sent and dialing stopped, but the lead had no valid 10-digit number, so no text was opened.')
    send_text(p, number, first, body, send=True, last=last, email=to)
    start_dialing_again(p)
    print('Done. Text and picture sent, contact checked, dialing started again.')


LOG = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'logs', 'rc_voicemail_runs.txt')


class Tee:
    """Everything printed also goes to logs/rc_voicemail_runs.txt with the time, so a failed run can be read later."""
    def __init__(self, stream, log): self.stream, self.log = stream, log
    def write(self, text):
        self.stream.write(text)
        try:
            for line in text.splitlines():
                if line.strip(): self.log.write(time.strftime('%Y-%m-%d %H:%M:%S  ') + line + '\n')
            self.log.flush()
        except (OSError, ValueError): pass
    def flush(self): self.stream.flush()


def windows_report():
    """One line per RingCentral window (main page, pop-out call window...) and what its call controls show."""
    try:
        lines = []
        for t in r.targets(3):
            if not r.is_ringcentral_page(t): continue
            page = r.Page(t['webSocketDebuggerUrl'])
            try: s = page.eval(SHELL)
            finally: page.s.close()
            path = urlsplit(t['url']).path.split('/')[1:3]
            lines.append(f"window /{'/'.join(path)}: state '{s['pill'].split(',')[-1].strip()}', hang up "
                         f"{'clickable' if s['endOn'] else 'gray/none'}, form {'open' if s['pending'] else 'no'}, ringing {s['ringing']}")
        return lines or ['no RingCentral windows found']
    except Exception as e:
        return [f'windows could not be listed ({type(e).__name__})']


def run(live, should_stop=lambda: False):
    logging = r.logging_on()  # Settings > Logging
    log = None
    if logging:
        os.makedirs(os.path.dirname(LOG), exist_ok=True)
        log = open(LOG, 'a', encoding='utf-8')
    out, err = sys.stdout, sys.stderr
    if log: sys.stdout, sys.stderr = Tee(out, log), Tee(err, log)
    report = windows_report if logging else (lambda: [])  # The window lines are only for the log.
    try:
        print(f"--- Drop voicemail ({r.where()})", flush=True)
        for line in report(): print('  ' + line, flush=True)
        try:
            main(live, should_stop)
        except (OSError, RuntimeError) as e:
            raise SystemExit(f'Stopped: lost contact with RingCentral or it returned an error. Check its screen. ({type(e).__name__}: {e})')
    except SystemExit as stop:
        if isinstance(stop.code, str): print(stop.code, flush=True)  # The reason: to RC Menu and into the log.
        for line in report(): print('  at the end: ' + line, flush=True)
        raise
    finally:
        sys.stdout, sys.stderr = out, err
        if log: log.close()


if __name__ == '__main__':
    if '--after-stop' in sys.argv:
        try: after_stop()
        except (OSError, RuntimeError) as e: sys.exit(f'Stopped: lost contact with RingCentral or it returned an error. ({type(e).__name__})')
    elif '--text-only' in sys.argv:
        try: text_only()
        except (OSError, RuntimeError) as e: sys.exit(f'Stopped: lost contact with RingCentral or it returned an error. ({type(e).__name__})')
    else:
        try: run('--live' in sys.argv)
        except SystemExit as stop:
            # run() already printed the reason (to the menu and the log); exit without printing it twice.
            sys.exit(1 if isinstance(stop.code, str) else stop.code)
