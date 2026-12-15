"""Go active in RingCentral: Agent tab, Start working, dial group Recycled, Available, Dialing. Does not start dialing.

  python rc_go_active.py --live

AVAILABLE can bring in queue calls. Each step waits for the one before it. Steps already done are skipped.
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
from rc_open_text import Stop, app_page, key, wait

GROUP = 'Recycled ID: 19'
LIB = r"""
 const seen = e => e.getClientRects().length > 0;
 const off = e => !!e.disabled || e.getAttribute('aria-disabled') === 'true' || !!e.closest('[disabled],[aria-disabled="true"]');
 const say = s => (s || '').replace(/\s+/g, ' ').trim();
 const id = n => [...document.querySelectorAll(`[data-aid="${n}"],[data-test-automation-id="${n}"],#${n}`)].filter(seen);
 const hit = l => { const e = l.find(x => !off(x)); if (!e) return false; if (act) e.click(); return true; };
"""


def js(body, act=True):
    return f'(() => {{ const act = {json.dumps(act)};' + LIB + body + '})()'


START = "return hit(id('start-working-button').map(e => e.closest('button') || e.querySelector('button') || e));"
UPDATE = "return hit([...document.querySelectorAll('a,button')].filter(e => seen(e) && say(e.innerText).toLowerCase() === 'update session' && e.getAttribute('type') !== 'submit'));"
OPEN_GROUPS = "return hit(id('config-log-dial-group-select').flatMap(b => [...b.querySelectorAll('[aria-label=\"Dial groups activate\"]')]).filter(seen));"
CHOOSE = f"return hit([...document.querySelectorAll('.ui-select-choices-row')].filter(e => seen(e) && (say(e.innerText) === {json.dumps(GROUP)} || say(e.innerText).startsWith({json.dumps(GROUP + ' ')}))));"
CHOSEN = "return id('config-log-dial-group-select').some(e => /\\b19 - Recycled\\b/.test(say(e.innerText)));"
CONTINUE = "return hit(id('config-log-continue-button').map(e => e.closest('button') || e.querySelector('button') || e));"
DIALING = "return hit([...document.querySelectorAll('button')].filter(e => seen(e) && say(e.innerText) === 'Dialing'));"
PILL = "const e = id('rcx-presence-pill')[0]; return e ? e.getAttribute('aria-label') || '' : '';"
OPEN_PILL = "return hit(id('rcx-presence-pill').map(e => e.closest('button') || e));"
AVAILABLE = "return hit(id('rcx-presence-menu-item-AVAILABLE'));"


def go(p):
    path = lambda: p.eval('location.pathname')
    on_agent = lambda: path().startswith('/ring_cx/agent')

    def cx(body, act=True):
        c = p.cx_context()
        return bool(c) and p.eval(js(body, act), c)

    def hash_():
        c = p.cx_context()
        return p.eval("location.hash.split('?')[0]", c) if c else ''

    pill = lambda: p.eval(js(PILL))
    available = lambda: 'AVAILABLE' in pill()

    if not on_agent():
        key(p, '4', 'Digit4', 0x34, 3)
        if not wait(on_agent, 5): raise Stop('Ctrl+Alt+4 did not open Agent.')
    print('Agent open', flush=True)

    working = lambda: bool(hash_())
    if wait(lambda: p.eval(js(START)) or (working() and 'start'), 10) is True:
        print('Start working clicked', flush=True)

    # Either the session needs its dial group, or the Dialing tab is already there.
    ready = wait(lambda: 'update' if cx(UPDATE, False) else 'dialing' if cx(DIALING, False) else 'form' if hash_().startswith('#/home/updatelogin') else None, 30)
    if not ready: raise Stop('the agent session did not open.')
    if ready != 'dialing':
        if ready == 'update':
            if not cx(UPDATE): raise Stop('update session could not be clicked.')
            print('Update session opened', flush=True)
        if not wait(lambda: cx(CHOSEN, False), 1):
            if not wait(lambda: cx(OPEN_GROUPS), 10): raise Stop('Dial groups could not be opened.')
            if not wait(lambda: cx(CHOOSE), 10): raise Stop('Recycled was not in the dial groups.')
            if not wait(lambda: cx(CHOSEN, False), 5): raise Stop('Recycled was not selected.')
        print('Recycled selected', flush=True)
        if not wait(lambda: cx(CONTINUE), 5): raise Stop('Update session could not be submitted.')
        if not wait(lambda: not hash_().startswith('#/home/updatelogin') and cx(DIALING, False), 15): raise Stop('the Dialing tab did not appear.')
        print('Session updated', flush=True)

    if not available():
        if not wait(lambda: p.eval(js(OPEN_PILL)), 5): raise Stop('the status menu could not be opened.')
        if not wait(lambda: p.eval(js(AVAILABLE)), 5): raise Stop('Available was not in the status menu.')
        if not wait(available, 10): raise Stop('the status did not change to Available.')
    print('Available', flush=True)
    if not wait(lambda: cx(DIALING), 5): raise Stop('Dialing could not be clicked.')
    print('Done. You are Available on the Dialing tab.', flush=True)


def main():
    if '--live' not in sys.argv: sys.exit('Nothing done. Add --live to go active.')
    try:
        go(app_page())
    except Stop as stop:
        sys.exit(f'Stopped: {stop}')
    except (OSError, RuntimeError, ValueError) as error:
        sys.exit(f'Stopped: RingCentral could not be reached ({type(error).__name__}). Is it open with the debug port on?')


if __name__ == '__main__':
    main()
