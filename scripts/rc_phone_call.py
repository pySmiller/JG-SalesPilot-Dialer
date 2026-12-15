"""Place one RingCentral phone call. A line reading 'hangup' on stdin ends it."""
import json
import os
import re
import sys
import threading
import time
from urllib.parse import urlsplit

import rc_debug as r
from rc_open_text import Stop, app_page, key, wait
from rc_contact_counts import MIN_CALL_SECONDS, number as normalize_number, record_phone_call
from rc_calls import record_dialer_call


PHONE = r"""
 const visible = e => e.getClientRects().length && getComputedStyle(e).visibility === 'visible';
 const clickPosition = element => {
     const rect = element.getBoundingClientRect();
     const x = rect.left + rect.width / 2, y = rect.top + rect.height / 2;
     const hit = document.elementFromPoint(x, y);
     return hit && element.contains(hit) ? {x, y} : null;
 };
 const norm = s => (s || '').toLowerCase().replace(/[^a-z]/g, '');
 const ids = e => ['aria-label','title','data-aid','data-testid','data-test-automation-id','id']
     .map(a => norm((e.getAttribute(a) || '').split(' (')[0]));
 const buttons = root => [...root.querySelectorAll('button,[role=button]')].filter(visible);
 const enabled = b => !b.disabled && !b.closest('[aria-disabled=true],[inert]');
 const find = (root, match) => buttons(root).filter(b =>
     [...ids(b), norm(b.innerText), ...[...b.querySelectorAll('[data-aid],[data-testid],[title]')].flatMap(ids)].some(s => match.test(s)));
 const end = () => {
     const marked = [...document.querySelectorAll('[data-aid="telephony-end-btn"],[data-test-automation-id="telephony-end-btn"]')];
     const preferred = [...new Set(marked.map(e => e.closest('button,[role=button]') ||
         e.querySelector('button,[role=button]') || e))].filter(visible);
     if (preferred.length) return preferred;
     return find(document, /^(?:(?:telephony|phone|active)?(?:hangup|endcall|callend|endcurrentcall)(?:btn|button)?|disconnectcall)$/);
 };
 const field = () => {
     const all = selector => [...document.querySelectorAll(selector)].filter(i => visible(i) && enabled(i) && !i.readOnly);
     const marked = all('input[data-aid="dial-pad-input"], [data-aid="dial-pad-input"] input');
     if (marked.length) {
         const labeled = marked.filter(i => i.placeholder === 'Enter a name or number');
         if (labeled.length === 1) return labeled[0];
         return marked.length === 1 ? marked[0] : null;
     }
     const fallback = all('input[placeholder="Enter a name or number"]');
     return fallback.length === 1 ? fallback[0] : null;
 };
 const digits = text => text.replace(/\D/g, '').replace(/^1(?=\d{10}$)/, '');
"""


def phone_js(body):
    return '(() => {if (location.hostname !== "app.ringcentral.com") return null;' + PHONE + body + '})()'


END_COUNT = phone_js('return end().length')
KEYPAD = phone_js('return !!field()')
FOCUS = phone_js("""const input = field(); if (!input || end().length) return false;
 input.click(); input.focus(); input.select(); return document.activeElement === input;""")


def dial_dropdown(number, *, focus=False):
    prepare = 'input.focus(); if (document.activeElement !== input || digits(input.value) !== number) return false;' if focus else ''
    return phone_js(rf"""
 const number = {json.dumps(number)}, input = field();
 if (!input || digits(input.value) !== number || end().length) return false;
 {prepare}
 const labels = row => [row.getAttribute('aria-label'), row.getAttribute('title'), row.innerText, row.textContent];
 const available = row => visible(row) && enabled(row);
 const marked = [...document.querySelectorAll('[data-aid="contact-button-dial"]')].filter(available);
 if (marked.length === 1 && labels(marked[0]).some(label => label && digits(label) === number)) return true;
 if (marked.length === 1 && labels(marked[0]).every(label => !/\d/.test(label || ''))) return true;
 const fieldBox = input.getBoundingClientRect();
 const choices = [...document.querySelectorAll('button,[role="button"],[role="option"]')].filter(row => {{
     if (!available(row)) return false;
     const box = row.getBoundingClientRect();
     return box.top >= fieldBox.bottom - 4 && box.top - fieldBox.bottom < 180 &&
         box.left < fieldBox.right && box.right > fieldBox.left &&
         labels(row).some(label => /^\s*Dial\s*:/i.test(label || '') && digits(label) === number);
 }});
 return choices.length === 1;
""")


def ringcentral_pages(current, pages):
    targets = {t['webSocketDebuggerUrl'] for t in r.targets(2) if r.is_ringcentral_page(t)}
    for url in pages.keys() - targets:
        if pages[url] is not current:
            pages.pop(url).s.close()
    for url in targets - pages.keys():
        pages[url] = r.Page(url)
        pages[url].s.settimeout(3)
    return pages.values()


def active_controls(current, pages):
    return [page for page in ringcentral_pages(current, pages) if page.eval(END_COUNT)]


def hang_up_with_keys(page):
    """RingCentral's own shortcut for ending the call: Alt+E, sent to the window that has the call."""
    page.call('Page.bringToFront')
    page.eval("if (document.activeElement?.tagName === 'IFRAME') document.activeElement.blur(); window.focus()")
    key(page, 'e', 'KeyE', 0x45, 1)


def dial_with_enter(page, number):
    if not page.eval(dial_dropdown(number, focus=True)):
        raise Stop('The Dial dropdown closed or the number changed before Enter.')
    key(page, 'Enter', 'Enter', 13, text='\r')
    print('Dial dropdown open. Pressed Enter on the verified number.', flush=True)


def run(number, hang_up, parent_closed, *, standalone=False):
    if not re.fullmatch(r'[2-9][0-9]{2}[2-9][0-9]{6}', number):
        raise Stop('The lead has no valid phone number.')
    if r.safe_mode():
        raise Stop('Turn off Safe mode to place a call.')
    page = app_page()
    page.s.settimeout(3)
    # Reuse the main window connection when scanning for a detached phone window.
    target = page.call('Target.getTargetInfo')['targetInfo']['targetId']
    pages = {t['webSocketDebuggerUrl']: page for t in r.targets(2) if t.get('id') == target}
    if active_controls(page, pages):
        raise Stop('Finish the current RingCentral call first.')
    was_open = page.eval(KEYPAD)
    page.call('Page.bringToFront')
    page.eval("if (document.activeElement?.tagName === 'IFRAME') document.activeElement.blur(); window.focus()")
    key(page, 'd', 'KeyD', 0x44, 1)
    if not wait(lambda: page.eval(KEYPAD), 1.5) and was_open:
        # In versions where Alt+D toggles the panel, the first press closed it.
        key(page, 'd', 'KeyD', 0x44, 1)
    if not wait(lambda: page.eval(KEYPAD), 3):
        raise Stop('Alt+D did not open a recognizable RingCentral keypad.')
    if not page.eval(FOCUS):
        raise Stop('The RingCentral number field could not be focused.')
    page.call('Input.insertText', text=number)
    ready = dial_dropdown(number)
    print('Waiting for the RingCentral Dial dropdown…', flush=True)
    if not wait(lambda: hang_up.is_set() or parent_closed.is_set() or page.eval(ready), 6):
        raise Stop('RingCentral did not open the Dial dropdown for the selected number.')
    if hang_up.is_set() or parent_closed.is_set():
        print('Call canceled.', flush=True)
        return
    if r.safe_mode() or active_controls(page, pages):
        raise Stop('RingCentral is already on a call or Safe mode is on.')
    # The background watcher records the call whenever RingCX's agent frame is loaded in the RingCentral tab, even when
    # the tab shows another view (such as /calls/dialpad). Then it writes calls.csv's row, and this script must not.
    try:
        agent_open = any(urlsplit(f['url']).hostname == 'ringcx.ringcentral.com' and urlsplit(f['url']).path.startswith('/voice/agent')
                         for f in page.frames())
    except Exception:
        agent_open = False
    started = time.time()
    dial_with_enter(page, number)
    retry_due = time.monotonic() + 2

    print('Calling in RingCentral. Type hangup and press Enter to end the call.' if standalone else
          'Calling in RingCentral. Press the headset button to hang up.', flush=True)
    deadline = time.monotonic() + 12
    first_active = last_active = None
    call_page = None
    warning = ''
    duration = 0
    try:
        while not parent_closed.is_set():
            active = active_controls(page, pages)
            now = time.monotonic()
            if active:
                retry_due = None
            if call_page is None:
                call_page = page if page in active else active[0] if len(active) == 1 else None
            if call_page in active:
                if first_active is None:
                    first_active = now
                last_active = now
                deadline = now + 1
                if hang_up.is_set():
                    hang_up_with_keys(call_page)
                    hang_up.clear()
                    print('Hanging up in RingCentral (Alt+E)…', flush=True)
            elif retry_due is not None:
                if not page.eval(ready) or hang_up.is_set() or r.safe_mode():
                    retry_due = None
                elif now >= retry_due and not parent_closed.is_set():
                    retry_due = None
                    print('No active call after two seconds. Retrying Enter once.', flush=True)
                    dial_with_enter(page, number)
                    deadline = time.monotonic() + 12
            elif now >= deadline:
                if first_active is None:
                    raise Stop('RingCentral did not show its active call. Check the phone window.')
                if active:
                    raise Stop('The call moved to another RingCentral window. Check that window before dialing again.')
                break
            delay = 0.35 if retry_due is None else min(0.35, max(0.0, retry_due - time.monotonic()))
            time.sleep(delay)
    finally:
        if first_active is not None:
            duration = last_active - first_active
            warning = record_phone_call(number, started, duration)
            # The Stats tab counts calls.csv. With the Agent page open, the call goes out through it and its watcher
            # writes the row; without it, the call goes through RingCentral's phone, which no watcher sees.
            if not agent_open:
                warning = record_dialer_call(number, started, duration) or warning
    if not parent_closed.is_set():
        outcome_hint = '' if standalone else ' Choose an outcome.'
        if warning:
            print(warning, flush=True)
        elif duration <= MIN_CALL_SECONDS:
            print('Call ended. Five seconds or less, so it did not count.' + outcome_hint, flush=True)
        else:
            print('Call ended.' + outcome_hint, flush=True)
        if not standalone:
            print('PHONE_CALL_ENDED', flush=True)


if __name__ == '__main__':
    args = sys.argv[1:]
    prompt = args == ['--prompt']
    fixed = len(args) == 2 and args[0] == '--standalone'
    standalone = prompt or fixed
    argument = args[1] if fixed else args[0] if len(args) == 1 else ''
    if prompt:
        try:
            supplied = input('Phone number to call (Enter on a blank line cancels): ').strip()
        except (EOFError, KeyboardInterrupt):
            supplied = ''
        if not supplied:
            sys.exit(0)
        argument = normalize_number(supplied) if re.fullmatch(r'[+\d(). -]+', supplied) else ''
    hang_up, parent_closed = threading.Event(), threading.Event()

    def read_commands():
        pending = b''
        while chunk := os.read(sys.stdin.fileno(), 64):
            pending += chunk
            while b'\n' in pending:
                command, _, pending = pending.partition(b'\n')
                if command.strip().lower() == b'hangup':
                    hang_up.set()
        parent_closed.set()

    threading.Thread(target=read_commands, daemon=True).start()
    try:
        run(argument, hang_up, parent_closed, standalone=standalone)
    except KeyboardInterrupt:
        sys.exit('Call watcher stopped. Check RingCentral for an active call.')
    except Stop as exc:
        sys.exit(str(exc))
    except (OSError, RuntimeError, ValueError):
        sys.exit('Could not control the RingCentral phone. Check the signed-in app and its debug launcher.')
