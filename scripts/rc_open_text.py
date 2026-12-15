"""Open a RingCentral text conversation with one number and paste the copied quote picture. Never sends.

  echo 3165550142 | python rc_open_text.py --live

The number comes on standard input, then the PNG that should be on the clipboard, if any. Focuses RingCentral, presses Alt+T for a new text, enters the number
in To, presses Enter and clicks Next. Every step is checked first, and it stops if anything is not as expected.
"""
import ctypes as C
import json, os, re, sys, time
from ctypes import wintypes as W
from urllib.parse import urlsplit
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r

LIB = r"""
 const seen = e => e.getClientRects().length > 0;
 const all = id => [...document.querySelectorAll(`[data-aid="${id}"],[data-test-automation-id="${id}"]`)].filter(seen);
 const button = id => { const b = [...new Set(all(id).map(e => e.closest('button') || e.querySelector('button')))].filter(Boolean); return b.length === 1 ? b[0] : null; };
 const input = () => { const i = [...new Set(all('contact-search-field').map(e => e.matches('input') ? e : e.querySelector('input')))].filter(Boolean); return i.length === 1 ? i[0] : null; };
 const digits = s => { const d = (s || '').replace(/\D/g, ''); return d.length === 11 && d[0] === '1' ? d.slice(1) : d; };
 const box = () => { const i = input(), n = button('newTextNextButton'); return (i && i.closest('[role=dialog]')) || (n && n.closest('[role=dialog]')); };
 const message = d => [...d.querySelectorAll('textarea,[contenteditable=true]')].map(e => e.value || e.innerText || '').join('').trim();
"""


def js(body):
    return '(() => {' + LIB + body + '})()'


# The main window, however narrow: these are in its top bar even when they are not showing.
READY = js("""return ['topBarAvatar', 'addMenuBtn', 'topBar-search-bar', 'telephony-dialpad-btn'].filter(id =>
 document.querySelector(`[data-aid="${id}"],[data-test-automation-id="${id}"]`)).length >= 2""")
PATH = 'location.pathname'
NEW_OPEN = js("return !!input() || !!button('newTextNextButton')")
# The To box must be empty, and the message box too, before anything is typed.
FOCUS = js("""const i = input(), d = box(); if (!i || !d) return 'not open';
 if (i.value) return 'To is not empty'; if (message(d)) return 'the message is not empty';
 const n = button('newTextNextButton'); if (n && !n.disabled && n.getAttribute('aria-disabled') !== 'true') return 'a recipient is already filled in';
 i.focus(); return document.activeElement === i ? 'ok' : 'could not be focused'""")


def typed(number):
    return js(f"const i = input(); return !!i && document.activeElement === i && digits(i.value) === '{number}'")


NEXT_READY = js("""const d = box(), n = button('newTextNextButton'); if (!d || !n) return 'closed';
 if (message(d)) return 'the message is not empty'; const i = input(); if (i && i.value) return 'waiting';
 return n.disabled || n.getAttribute('aria-disabled') === 'true' ? 'waiting' : 'ok'""")


# Cancel must have been offered beside it, and there must be no message, so Next only opens the conversation.
NEXT = js("""const d = box(), n = button('newTextNextButton');
 if (!d || !n || n.disabled || n.innerText.trim().toLowerCase() !== 'next') return 'not ready';
 if (message(d)) return 'the message is not empty'; n.click(); return 'ok'""")


# The New text window's own message box ("Send text message"), focused and empty, ready to paste into.
DIALOG_FOCUS = js("""const d = box(); if (!d) return 'closed';
 const f = [...d.querySelectorAll('textarea,[contenteditable=true]')].filter(seen);
 if (f.length !== 1) return 'its message box was not found';
 if ((f[0].value || f[0].innerText || '').trim()) return 'its message box is not empty';
 f[0].focus(); return document.activeElement === f[0] ? 'ok' : 'its message box could not be focused'""")
DIALOG_TEXT = js('const d = box(); return d ? message(d) : null')
# Next with the message in place: the recipient is set (To typed text cleared into a chip) and Next is enabled.
NEXT_WITH_MESSAGE = js("""const d = box(), n = button('newTextNextButton'), i = input();
 if (!d || !n || n.disabled || n.getAttribute('aria-disabled') === 'true' || n.innerText.trim().toLowerCase() !== 'next' || (i && i.value)) return 'not ready';
 n.click(); return 'ok'""")


def flat(s):
    return re.sub(r'\s+', ' ', s or '').strip()


# The open conversation: everything around its one message box, up to but not including the list of conversations.
CHAT = r"""
 const chat = () => {
  const outside = e => seen(e) && !e.closest('[role=dialog]');
  // The conversation's Text box is RingCentral's editor-container-wrapper (the editable box, or the one inside it).
  const wraps = [...document.querySelectorAll('[data-aid=editor-container-wrapper],[data-test-automation-id=editor-container-wrapper]')].filter(outside);
  const inner = w => w.isContentEditable ? w : w.querySelector('[contenteditable=true],textarea');
  let c = wraps.length === 1 && inner(wraps[0]) ? [inner(wraps[0])] : [];
  if (!c.length) c = [...document.querySelectorAll('textarea,[contenteditable=true]')].filter(outside);
  if (c.length !== 1) return null;
  let pane = c[0]; const list = all('sms-all-tab-menu-item');
  if (!list.length) return null;
  while (pane.parentElement && !list.some(l => pane.parentElement.contains(l))) pane = pane.parentElement;
  return {field: c[0], pane}; };
 const text = c => (c.field.value || c.field.innerText || '').trim();
 // The box takes a paste only once RingCentral has finished loading it: enabled, writable and not busy.
 const editable = c => { const f = c.field, r = f.getBoundingClientRect();
  return !f.disabled && !f.readOnly && f.getAttribute('aria-disabled') !== 'true' && f.getAttribute('aria-readonly') !== 'true' &&
   f.getAttribute('aria-busy') !== 'true' && !f.closest('[aria-busy=true],[aria-disabled=true],[inert]') &&
   (f.matches('textarea,input') || f.isContentEditable) && r.width > 0 && r.height > 0; };
 const pictures = c => c.pane.querySelectorAll('img,canvas,[style*="blob:"],[data-aid*=attach],[data-test-automation-id*=attach]').length;
 const postButton = c => {
  const markers = c.pane.querySelectorAll('[data-aid=post-button],[data-test-automation-id=post-button]');
  const buttons = [...new Set([...markers].map(e => e.closest('button') || e.querySelector('button')))]
   .filter(b => b && seen(b) && !b.closest('[role=dialog]'));
  return buttons.length === 1 ? buttons[0] : null;
 };
 const canPost = b => !!b && !b.disabled && b.getAttribute('aria-disabled') !== 'true';
 // Only the top of the conversation counts, since a message could mention another number or name.
 const right = (c, number, name) => { const top = c.pane.getBoundingClientRect().top;
  const words = [...c.pane.querySelectorAll('*')].filter(e => seen(e) && !e.contains(c.field) && e.getBoundingClientRect().bottom <= top + 110).map(e => (e.innerText || '').trim()).filter(t => t && t.length < 80);
  return words.some(t => (t.match(/[+(]?\d[\d\s().-]{8,}\d/g) || []).some(x => digits(x) === number) || (name && t.split('\n').some(l => l.trim() === name))); };
"""


# The To number is checked in New text before Next. After that the conversation that opened is used as is: its header
# can show a saved contact's name instead of the number, so it is not compared unless verify_recipient=True.
def chat(body, number='', name='', *, verify_recipient=False):
    return js(CHAT.replace('\\\\', '\\') +
              f'const number = {json.dumps(number)}, name = {json.dumps(name)};' +
              f'const recipientOK = () => !{json.dumps(verify_recipient)} || right(c, number, name);' +
              'const c = chat();' + body)


CHAT_STATE = """if (!c) return 'no message box'; if (!recipientOK()) return 'the conversation is not clearly with this customer';
 if (text(c)) return 'the message box is not empty'; if (!editable(c)) return 'the message box is not ready'; return 'ok'"""
CHAT_FOCUS = """if (!c || !recipientOK() || text(c) || !editable(c)) return -1; c.field.focus();
 return document.activeElement === c.field ? pictures(c) : -1"""
CHAT_READY = "return !!c && recipientOK() && !text(c) && editable(c) && document.activeElement === c.field"
# Where to click to put the cursor in the empty, ready Text box.
CHAT_CENTER = """if (!c || !recipientOK() || text(c) || !editable(c)) return null;
 c.field.scrollIntoView({block: 'nearest'}); const r = c.field.getBoundingClientRect();
 return {x: r.left + Math.min(r.width / 2, 40), y: r.top + r.height / 2}"""
# Puts the cursor at the end of the box's (empty) contents, so the paste lands inside it.
CHAT_CARET = """if (!c || document.activeElement !== c.field) return false;
 if (c.field.isContentEditable) { const range = document.createRange(); range.selectNodeContents(c.field); range.collapse(false);
  const s = getSelection(); s.removeAllRanges(); s.addRange(range); }
 return true"""
QUOTE_SEND_READY = 'return !!c && !text(c) && canPost(postButton(c))'


def clipboard_has(png):
    """Whether the clipboard still holds exactly this PNG."""
    wanted = open(png, 'rb').read()
    user32.RegisterClipboardFormatW.argtypes = (W.LPCWSTR,)
    user32.OpenClipboard.argtypes = (W.HWND,)
    user32.GetClipboardData.argtypes, user32.GetClipboardData.restype = (W.UINT,), W.HANDLE
    kernel32.GlobalLock.argtypes, kernel32.GlobalLock.restype = (W.HANDLE,), C.c_void_p
    kernel32.GlobalUnlock.argtypes = (W.HANDLE,)
    kernel32.GlobalSize.argtypes, kernel32.GlobalSize.restype = (W.HANDLE,), C.c_size_t
    for _ in range(10):
        if user32.OpenClipboard(None): break
        time.sleep(0.1)
    else:
        return False
    try:
        data = user32.GetClipboardData(user32.RegisterClipboardFormatW('PNG'))
        if not data or kernel32.GlobalSize(data) < len(wanted): return False
        place = kernel32.GlobalLock(data)
        if not place: return False
        try: return C.string_at(place, len(wanted)) == wanted
        finally: kernel32.GlobalUnlock(data)
    finally:
        user32.CloseClipboard()


def paste_picture(page, png, has=clipboard_has):
    # open_text already checked the To number. The conversation header can show only a contact name.
    def draft(body):
        return page.eval(chat(body, verify_recipient=False))

    # Wait until the conversation's box can take the paste: it loads after the conversation opens.
    state = ''
    end = time.monotonic() + 10
    while time.monotonic() < end:
        state = draft(CHAT_STATE)
        if state == 'ok': break
        time.sleep(0.2)
    if state != 'ok': raise Stop(f'text opened, picture not pasted: {state}.')
    if not has(png): raise Stop('text opened, picture not pasted: the clipboard has something else.')
    # Click into the Text box, then make sure it has the cursor. Keep trying for a moment if RingCentral takes the focus
    # back while it finishes drawing. A click in the message box only places the cursor; it never sends.
    end = time.monotonic() + 4
    step('click into the Text box')
    while time.monotonic() < end:
        spot = draft(CHAT_CENTER)
        if spot:
            for kind in ('mouseMoved', 'mousePressed', 'mouseReleased'):
                page.call('Input.dispatchMouseEvent', type=kind, x=spot['x'], y=spot['y'], button='left',
                          clickCount=0 if kind == 'mouseMoved' else 1)
            time.sleep(0.15)
        if draft(CHAT_FOCUS) >= 0 and draft(CHAT_CARET):
            time.sleep(0.3)  # Let the focus settle, then make sure the box still has it.
            if draft(CHAT_READY):
                break
        time.sleep(0.2)
    else:
        raise Stop('text opened, picture not pasted: the message box could not be selected.')
    if draft(QUOTE_SEND_READY):
        raise Stop('text opened, picture not pasted: the draft already has something ready to send.')
    step('press Ctrl+V to paste the picture')
    page.call('Input.dispatchKeyEvent', type='rawKeyDown', key='v', code='KeyV', windowsVirtualKeyCode=0x56, modifiers=2, commands=['paste'])
    page.call('Input.dispatchKeyEvent', type='keyUp', key='v', code='KeyV', windowsVirtualKeyCode=0x56, modifiers=2)
    if not wait(lambda: draft(QUOTE_SEND_READY), 8):
        raise Stop('text opened and paste pressed, but RingCentral did not enable Send. Check the message box.')


CHAT_TEXT = 'return c ? text(c) : null'


def write_message(page, number, name, message):
    """Type the message into the open conversation's empty box. Never presses Enter, so it is not sent."""
    state = ''
    end = time.monotonic() + 6
    while time.monotonic() < end:
        state = page.eval(chat(CHAT_STATE, number, name))
        if state == 'ok': break
        time.sleep(0.2)
    if state != 'ok': raise Stop(f'text opened, message not written: {state}.')
    if page.eval(chat(CHAT_FOCUS, number, name)) < 0 or not page.eval(chat(CHAT_READY, number, name)):
        raise Stop('text opened, message not written: the message box could not be selected.')
    page.call('Input.insertText', text=message)
    flat = lambda s: re.sub(r'\s+', ' ', s or '').strip()
    if not wait(lambda: flat(page.eval(chat(CHAT_TEXT, number, name))) == flat(message), 3):
        raise Stop('text opened, but the message did not go in cleanly. Check the message box before sending.')


CHAT_TYPED = 'return !!c && recipientOK() && document.activeElement === c.field ? text(c) : null'


# Whether the conversation can take the send: still loading anything, and the Send button's state if it has one.
CHAT_SEND_STATE = r"""if (!c || !recipientOK()) return {typed: null};
 if (document.activeElement !== c.field) c.field.focus();
 const label = b => [b.getAttribute('aria-label'), b.getAttribute('title'), b.getAttribute('data-aid'), b.getAttribute('data-test-automation-id'), b.innerText].join(' ');
 const sends = [...c.pane.querySelectorAll('button')].filter(b => seen(b) && /\bsend\b|send-?button|sendbutton/i.test(label(b)) && !/file|attach|fax|later|schedul/i.test(label(b)));
 const busy = [...c.pane.querySelectorAll('[role=progressbar],[aria-busy=true],[class*=loading i],[class*=spinner i],[data-aid*=loading i],[data-test-automation-id*=loading i]')].some(seen);
 return {typed: document.activeElement === c.field ? text(c) : null, busy,
         send: !sends.length ? 'none' : sends.some(b => !b.disabled && b.getAttribute('aria-disabled') !== 'true') ? 'on' : 'off'};"""
SETTLE_SECONDS = 1.0  # The page must look ready this long without a change before Enter.


def send_message(page, number, name, message):
    """Press Enter to send, once the conversation has finished loading and holds exactly this message.
    Only presses again if the first Enter clearly did not take (the exact message is still in the box)."""
    if r.safe_mode():
        say(r.SAFE + 'text written, NOT sent')
        return
    flat = lambda s: re.sub(r'\s+', ' ', s or '').strip()
    state = lambda: page.eval(chat(CHAT_SEND_STATE, number, name))

    def settled(seconds=20):
        since, end = None, time.monotonic() + seconds
        while time.monotonic() < end:
            s = state()
            if s.get('typed') is not None and flat(s['typed']) != flat(message):
                raise Stop('text written but NOT sent: the conversation or message changed. Check it.')
            ok = s.get('typed') is not None and not s['busy'] and s['send'] != 'off'
            since = (since or time.monotonic()) if ok else None
            if since and time.monotonic() - since >= SETTLE_SECONDS: return True
            time.sleep(0.15)
        return False

    for attempt in (1, 2):
        if not settled():
            raise Stop('text written but NOT sent: the conversation did not finish loading. Check it, then press Send.')
        # The Send button (post-button, "Send (Enter key)"); Enter only if it cannot be found.
        if page.eval(chat(CLICK_SEND, number, name)):
            say('Send clicked')
        else:
            key(page, 'Enter', 'Enter', 13, text='\r')
            say('Enter pressed (Send button not found)')
        if wait(lambda: page.eval(chat(CHAT_TEXT, number, name)) == '', 6): return
        if flat(page.eval(chat(CHAT_TEXT, number, name))) != flat(message): break  # Something changed: do not press again.
        say('Send did not take, trying once more')
    raise Stop('Send was pressed, but the message is still in the box. Check whether it was sent.')


# With an empty text field, an enabled Send button signals an attachment is ready.
PICTURE_STATE = r"""if (!c) return {state: 'there is no Text box'};
 if (location.pathname !== CONVERSATION) return {state: 'a different conversation is open in RingCentral'};
 const send = postButton(c);
 const busy = [...c.pane.querySelectorAll('[role=progressbar],[aria-busy=true],[class*=loading i],[class*=spinner i],[data-aid*=loading i],[data-test-automation-id*=loading i]')].some(seen);
 return {state: text(c) ? 'the Text box has words in it' : 'ok', busy,
         send: !send ? 'none' : canPost(send) ? 'on' : 'off'};"""
CLICK_SEND_PICTURE = """if (!c || location.pathname !== CONVERSATION || text(c)) return false;
 const b = postButton(c); if (!canPost(b)) return false; b.click(); return true"""
CONVERSATION_PATH = 'location.pathname'


def picture_js(body, conversation):
    return chat(f'const CONVERSATION = {json.dumps(conversation)};' + body, verify_recipient=False)


def send_picture(page, conversation):
    """Send the picture pasted earlier, and nothing else. Clicks Send once; never twice."""
    if r.safe_mode(): raise Stop(r.SAFE + 'picture pasted, NOT sent.')
    state = lambda: page.eval(picture_js(PICTURE_STATE, conversation))
    since, s, end = None, {}, time.monotonic() + 10
    while time.monotonic() < end:
        s = state()
        if s['state'] != 'ok': raise Stop(f'picture NOT sent: {s["state"]}.')
        ready = not s['busy'] and s['send'] == 'on'
        since = (since or time.monotonic()) if ready else None
        if since and time.monotonic() - since >= SETTLE_SECONDS: break
        time.sleep(0.15)
    else:
        raise Stop('picture NOT sent: RingCentral did not make Send available. Check the draft.')
    try:
        clicked = page.eval(picture_js(CLICK_SEND_PICTURE, conversation))
        if not clicked:
            raise Stop('picture NOT sent: the Send button is no longer available for this draft.')
        say('Send clicked')

        def draft_cleared():
            current = state()
            return current['state'] == 'ok' and current['send'] == 'off' and not current['busy']

        if wait(draft_cleared, 15):
            return
    except (OSError, RuntimeError, ValueError) as error:
        raise Stop('Could not confirm Send. Check whether the picture was sent.') from error
    raise Stop('Send was clicked, but RingCentral did not confirm the draft cleared. Check whether it was sent.')


CLICK_SEND = """if (!c || !recipientOK()) return false;
 const b = [...new Set([...c.pane.querySelectorAll('[data-aid=post-button],[data-test-automation-id=post-button]')].map(e => e.closest('button') || e))]
  .filter(b => seen(b) && !b.disabled && b.getAttribute('aria-disabled') !== 'true');
 if (b.length !== 1) return false; b[0].click(); return true"""


def placed(snippet):
    """After Next: whose conversation, what is in its box, and whether the message is already in the conversation."""
    return f"""if (!c) return {{right: false}};
 const flat = s => (s || '').replace(/\\s+/g, ' ').trim();
 return {{right: recipientOK(), box: text(c), sent: flat(c.pane.innerText).includes({json.dumps(snippet)})}};"""


def place_message(page, number, name, message, seconds=12):
    """The message pasted in New text should now be in the conversation's box. Returns 'typed' or 'sent'.
    If the box came up empty, writes it there, unless the message already shows in the conversation (Next sent it)."""
    end, empty_since = time.monotonic() + seconds, None
    js_ = chat(placed(flat(message)[:60]), number, name)
    while time.monotonic() < end:
        s = page.eval(js_)
        if s.get('right'):
            if flat(s['box']) == flat(message): return 'typed'
            if s['box']: raise Stop('the conversation opened with something else in its box. Check it; nothing was sent.')
            empty_since = empty_since or time.monotonic()
            if time.monotonic() - empty_since >= 3:
                if s['sent']: return 'sent'
                write_message(page, number, name, message)
                return 'typed'
        time.sleep(0.2)
    raise Stop('the conversation with this customer did not open with the message. Check it; nothing was sent.')


CONTACT = r"""
 const editor = () => { const e = all('ContactEditor').filter(x => /create new contact/i.test(x.innerText)); return e.length === 1 ? e[0] : null; };
 const field = (ed, id) => { const i = [...new Set([...ed.querySelectorAll(`[data-aid="${id}"],[data-test-automation-id="${id}"]`)].filter(seen)
  .map(e => e.matches('input') ? e : e.querySelector('input')))].filter(Boolean); return i.length === 1 ? i[0] : null; };
 const inside = (ed, id) => [...new Set([...ed.querySelectorAll(`[data-aid="${id}"],[data-test-automation-id="${id}"]`)].filter(seen)
  .map(e => e.closest('button') || e.querySelector('button')))].filter(b => b && !b.disabled && b.getAttribute('aria-disabled') !== 'true');
"""


def contact_js(body):
    return js(CONTACT + body)


IN_CHAT = "return !!c && recipientOK()"
ADD_CONTACT = js("const b = button('add-contact-button'); if (!b || b.disabled) return false; b.click(); return true")
NEW_CONTACT = js("const l = [...new Set(all('createNewContact').map(x => x.closest('li') || x))]; if (l.length !== 1) return false; l[0].click(); return true")
EDITOR_OPEN = contact_js('return !!editor()')
SAVE_CONTACT = contact_js("const ed = editor(), b = ed ? inside(ed, 'DialogOKButton') : []; if (b.length !== 1) return false; b[0].click(); return true")
CANCEL_CONTACT = contact_js("const ed = editor(), b = ed ? inside(ed, 'DialogCancelButton') : []; if (b.length !== 1) return false; b[0].click(); return true")
PROFILE_OPEN = js("return all('profileDialogTitle').length > 0")
# The button sits inside the profile dialog's title bar and is named Close.
CLOSE_PROFILE = js("""const b = [...new Set(all('profileDialogTitle').flatMap(x => [x, ...x.querySelectorAll('button')]))].filter(b => b.tagName === 'BUTTON' && seen(b)
  && ['aria-label', 'title'].map(a => b.getAttribute(a) || '').concat(b.innerText || '').some(t => t.trim().toLowerCase() === 'close'));
 if (b.length !== 1) return false; b[0].click(); return true""")


def contact_field(id):
    """'ok' (focused and selected, ready to type), 'filled' (leave it), or 'missing'."""
    return contact_js(f"""const ed = editor(), i = ed && field(ed, {json.dumps(id)}); if (!i) return 'missing'; if (i.value.trim()) return 'filled';
 i.focus(); i.select(); return document.activeElement === i ? 'ok' : 'missing'""")


def contact_value(id):
    return contact_js(f"const ed = editor(), i = ed && field(ed, {json.dumps(id)}); return i ? i.value : null")


def add_contact(page, number, name, first, last, email):
    """In the open conversation: Add contact > Create new contact, fill what is known, Save, close the profile.

    Returns False if there is no Add contact button (the number may already be a contact)."""
    saved = False
    try:
        if not wait(lambda: page.eval(chat(IN_CHAT, number, name)), 4): raise Stop('contact not added: the conversation is not clearly with this customer.')
        if not wait(lambda: page.eval(ADD_CONTACT), 4): return False
        if not wait(lambda: page.eval(NEW_CONTACT), 4): raise Stop('contact not added: Create new contact was not in the menu.')
        if not wait(lambda: page.eval(EDITOR_OPEN), 5): raise Stop('contact not added: the Create new contact form did not open.')
        phone = wait(lambda: page.eval(contact_value('phones.0.number-field')), 2)
        if phone and digits(phone) != number: raise Stop('contact not added: the form has a different phone number.')
        for id, value in (('firstName-field', first), ('lastName-field', last), ('emails.0.address-field', email), ('phones.0.number-field', number)):
            if not value: continue
            state = page.eval(contact_field(id))
            if state == 'filled': continue
            if state != 'ok': raise Stop(f'contact not added: the {id.split(".")[0].split("-")[0]} box was not found.')
            page.call('Input.insertText', text=value)
            if not wait(lambda: page.eval(contact_value(id)) == value, 2): raise Stop(f'contact not added: the {id.split(".")[0].split("-")[0]} did not go in cleanly.')
        if digits(page.eval(contact_value('phones.0.number-field')) or '') != number: raise Stop('contact not added: the phone number in the form is not this customer\'s.')
        if not page.eval(SAVE_CONTACT): raise Stop('contact not added: Save could not be clicked.')
        saved = True
        if not wait(lambda: not page.eval(EDITOR_OPEN), 6): raise Stop('Save was clicked, but the contact form stayed open. Check it.')
    except Stop:
        if not saved and page.eval(EDITOR_OPEN): page.eval(CANCEL_CONTACT)  # Nothing half-filled is left behind.
        raise
    if wait(lambda: page.eval(CLOSE_PROFILE), 5):
        wait(lambda: not page.eval(PROFILE_OPEN), 3)
    return True


def digits(s):
    d = re.sub(r'\D', '', s or '')
    return d[1:] if len(d) == 11 and d[0] == '1' else d


def say(text):
    """Print a step and keep it in the log (Settings > Logging). Never the number, a name or a message."""
    print(text, flush=True)
    if not r.logging_on(): return
    try:
        with open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'logs', 'rc_text.txt'), 'a', encoding='utf-8') as log:
            log.write(time.strftime('%Y-%m-%d %H:%M:%S  ') + text + '\n')
    except OSError:
        pass


STEP_DELAY = 0.0  # Seconds to wait before each action, for watching a test run. 0 in normal use.


def step(what):
    """In a step-by-step test, name the next action and wait before doing it."""
    if STEP_DELAY:
        say(f'[step] {what}')
        time.sleep(STEP_DELAY)


def stop(text):
    say('Stopped: ' + text)
    sys.exit(1)


class Stop(Exception):
    pass


def wait(check, seconds=4):
    end = time.monotonic() + seconds
    while True:
        value = check()
        if value or time.monotonic() > end: return value
        time.sleep(0.15)


def app_page():
    found = []
    for t in r.targets(3):
        if t.get('type') == 'page' and urlsplit(t.get('url', '')).hostname == 'app.ringcentral.com':
            page = r.Page(t['webSocketDebuggerUrl'])
            if page.eval(READY): found.append(page.wake())
    if len(found) != 1: raise Stop(f'found {len(found)} main RingCentral windows instead of 1.')
    return found[0]


user32 = C.WinDLL('user32', use_last_error=True)
kernel32 = C.WinDLL('kernel32', use_last_error=True)
EnumProc = C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
user32.EnumWindows.argtypes = (EnumProc, W.LPARAM)
user32.SetForegroundWindow.argtypes = user32.IsWindowVisible.argtypes = user32.IsIconic.argtypes = (W.HWND,)
user32.GetWindowTextLengthW.argtypes = (W.HWND,)
user32.ShowWindow.argtypes = (W.HWND, C.c_int)
user32.GetForegroundWindow.restype = W.HWND
user32.GetWindowThreadProcessId.argtypes = (W.HWND, C.POINTER(W.DWORD))
kernel32.OpenProcess.argtypes, kernel32.OpenProcess.restype = (W.DWORD, W.BOOL, W.DWORD), W.HANDLE
kernel32.CloseHandle.argtypes = (W.HANDLE,)
kernel32.QueryFullProcessImageNameW.argtypes = (W.HANDLE, W.DWORD, W.LPWSTR, C.POINTER(W.DWORD))


def is_ringcentral(window):
    pid = W.DWORD()
    user32.GetWindowThreadProcessId(window, C.byref(pid))
    handle = kernel32.OpenProcess(0x1000, False, pid.value)
    if not handle: return False
    try:
        name, size = C.create_unicode_buffer(1024), W.DWORD(1024)
        want = 'msedge.exe' if r.target() == 'edge' else 'ringcentral.exe'  # Where RingCentral runs (Settings).
        return bool(kernel32.QueryFullProcessImageNameW(handle, 0, name, C.byref(size))) and os.path.basename(name.value).lower() == want
    finally:
        kernel32.CloseHandle(handle)


def focus_ringcentral():
    """Bring RingCentral forward. Returns whether it is in front."""
    found = []
    user32.EnumWindows(EnumProc(lambda w, _: found.append(w) or True if user32.IsWindowVisible(w)
                                and user32.GetWindowTextLengthW(w) and is_ringcentral(w) else True), 0)
    if len(found) == 1:
        if user32.IsIconic(found[0]): user32.ShowWindow(found[0], 9)
        # Windows only lets the program in front hand over, so join its input for a moment.
        there = user32.GetWindowThreadProcessId(user32.GetForegroundWindow(), None)
        here = kernel32.GetCurrentThreadId()
        joined = there and there != here and user32.AttachThreadInput(here, there, True)
        user32.SetForegroundWindow(found[0])
        if joined: user32.AttachThreadInput(here, there, False)
        time.sleep(0.3)
    front = user32.GetForegroundWindow()
    return bool(front) and is_ringcentral(front)


def real_hotkey():
    """Alt+T on the keyboard, only while RingCentral is in front."""
    front = user32.GetForegroundWindow()
    if not front or not is_ringcentral(front): return
    keys = (0x12, 0x54)
    for key in keys: user32.keybd_event(key, 0, 0, 0)
    for key in reversed(keys): user32.keybd_event(key, 0, 2, 0)


def key(page, name, code, vk, modifiers=0, text=None):
    extra = {'text': text} if text else {}
    for kind in ('keyDown' if text else 'rawKeyDown', 'keyUp'):
        page.call('Input.dispatchKeyEvent', type=kind, key=name, code=code, windowsVirtualKeyCode=vk,
                  modifiers=modifiers, **(extra if kind == 'keyDown' else {}))


TEXT_PAGE = js("return location.pathname.startsWith('/sms') && all('SMSTab__leftPanel').length > 0")


def text_page(page):
    """Ctrl+Alt+5 opens the Text page. Waits until it has loaded."""
    if page.eval(TEXT_PAGE): return
    page.eval("document.activeElement && document.activeElement.tagName === 'IFRAME' && document.activeElement.blur(); window.focus()")
    key(page, '5', 'Digit5', 0x35, 3)
    if not wait(lambda: page.eval(TEXT_PAGE), 8): raise Stop('Ctrl+Alt+5 did not open the Text page.')
    say('Text page open')
    time.sleep(0.5)  # Let it finish drawing before Alt+T.


def open_text(page, number, focus=focus_ringcentral, hotkey=real_hotkey, message='', in_new_text=None):
    """With message, it is pasted into the New text window's own box before Next.
    in_new_text(page), if given, runs once New text is open, before To is typed (to pick the From number)."""
    step('bring RingCentral to the front')
    front = focus()
    say('RingCentral is in front' if front else 'RingCentral could not be brought to the front')
    if page.eval(NEW_OPEN): raise Stop('a New text window is already open.')
    ready = lambda: page.eval(js('return !!input() && !!box()'))
    # If the RingCX frame has the keyboard focus, Alt+T goes to it instead of RingCentral. Hand the focus back first.
    page.eval("document.activeElement && document.activeElement.tagName === 'IFRAME' && document.activeElement.blur(); window.focus()")
    step('press Alt+T for New text')
    key(page, 't', 'KeyT', 0x54, 1)
    if not wait(ready, 2) and front and not page.eval(NEW_OPEN): hotkey()
    if not wait(ready, 3): raise Stop('Alt+T did not open New text.')
    say('New text open')
    if in_new_text: in_new_text(page)
    state = page.eval(FOCUS)
    if state != 'ok': raise Stop(f'To box: {state}.')
    step('type the number in To')
    page.call('Input.insertText', text=number)
    if not wait(lambda: page.eval(typed(number)), 2): raise Stop('the number did not go into the To box.')
    say('Number entered')
    name = ''  # The contact name is no longer read from RingCentral's suggestions.
    # Enter only while the To box still has the focus and exactly this number.
    if not page.eval(typed(number)): raise Stop('the To box changed.')
    step('press Enter')
    key(page, 'Enter', 'Enter', 13, text='\r')
    state = ''
    end = time.monotonic() + 4
    while time.monotonic() < end:
        state = page.eval(NEXT_READY)
        if state != 'waiting': break
        time.sleep(0.15)
    if state not in ('ok', 'closed'): raise Stop('Next was not ready.' if state == 'waiting' else f'{state}.')
    if state == 'ok':
        if message:
            state = page.eval(DIALOG_FOCUS)
            if state != 'ok': raise Stop(f'New text: {state}. Nothing was sent.')
            page.call('Input.insertText', text=message)
            if not wait(lambda: flat(page.eval(DIALOG_TEXT)) == flat(message), 3):
                raise Stop('the message did not go into the New text box cleanly. Check it; nothing was sent.')
            say('Message pasted in New text')
            if not wait(lambda: page.eval(NEXT_WITH_MESSAGE) == 'ok', 3): raise Stop('Next could not be clicked. Nothing was sent.')
        else:
            step('click Next')
            if page.eval(NEXT) != 'ok': raise Stop('Next could not be clicked.')
        if not wait(lambda: not page.eval(NEW_OPEN), 5): raise Stop('the conversation did not open.')
    if not wait(lambda: page.eval(PATH).startswith('/sms'), 4): raise Stop('the conversation did not open on the Text page.')
    return name


def main():
    if '--live' not in sys.argv: sys.exit('Nothing done. Add --live to control RingCentral.')
    if '--send-picture' in sys.argv:
        # Send pics in RC Menu: standard input is the conversation the picture was pasted in.
        conversation = sys.stdin.readline().strip()
        say('--- send picture')
        if not conversation.startswith('/sms'): stop('picture NOT sent: no conversation was given.')
        try:
            send_picture(app_page(), conversation)
            say('Done. Picture sent.')
        except Stop as problem:
            stop(str(problem))
        except (OSError, RuntimeError, ValueError) as error:
            stop(f'picture NOT sent: RingCentral could not be reached ({type(error).__name__}).')
        return
    number = re.sub(r'\D', '', sys.stdin.readline())
    png = sys.stdin.readline().strip()
    if len(number) == 11 and number[0] == '1': number = number[1:]
    say('--- start')
    if not re.fullmatch(r'[2-9][0-9]{9}', number, re.ASCII): stop('the customer has no valid 10-digit number.')
    try:
        page = app_page()
        open_text(page, number)
        if png:
            paste_picture(page, png)
            say('Conversation: ' + page.eval(CONVERSATION_PATH))  # Where Send pics may send it.
            say('Done. Text opened and picture pasted. Check it, then press Send.')
        else:
            say('Done. Text opened. The picture was not on the clipboard.')
    except Stop as problem:
        stop(str(problem))
    except (OSError, RuntimeError, ValueError) as error:
        stop(f'RingCentral could not be reached ({type(error).__name__}). Is it open with the debug port on?')


if __name__ == '__main__':
    main()
