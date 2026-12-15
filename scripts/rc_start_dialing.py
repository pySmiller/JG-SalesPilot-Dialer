"""Click Start dialing, then Go Available if that prompt appears. CALLS REAL CUSTOMERS.

Does nothing unless run with --live. RingCentral must be on Agent > Dialing with the debug port on.
With --start-only, just click Start dialing and leave any Go Available prompt open.
With --just-click, set the countdown (--countdown 1 to 30, or 3) and click Start dialing whatever the status.
Reads only the agent status, the Start dialing button and this one prompt.
"""
import json, os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r

PILL = "document.querySelector('[data-aid=rcx-presence-pill],[data-test-automation-id=rcx-presence-pill]')?.getAttribute('aria-label')||''"
READY_STATE = re.compile(r'^(?:available|not[ _]ready)\b', re.IGNORECASE)
BTN = ("[...document.querySelectorAll('[data-aid=big-action-button],[data-test-automation-id=big-action-button],#big-action-button')]"
       ".filter(b=>b.getClientRects().length)")
START = ("(()=>{const e=" + BTN + ".filter(b=>b.tagName==='BUTTON'"
         "&&(b.getAttribute('aria-label')||b.innerText).replace(/\\s+/g,' ').trim().toLowerCase()==='start dialing');"
         "if(e.length!==1||e[0].disabled||e[0].getAttribute('aria-disabled')==='true')return 'button mismatch';"
         "e[0].click();return 'clicked Start dialing'})()")
# The one visible dialog that is exactly the go-available prompt, else null.
DLG = ("(()=>{const d=[...document.querySelectorAll('[role=dialog],[role=alertdialog],md-dialog')]"
       ".filter(e=>e.getClientRects().length&&/You must go available to start the progressive dialer/.test(e.innerText));"
       "return d.find(e=>!d.some(o=>o!==e&&e.contains(o)))||null})()")
GO = ("(()=>{const d=" + DLG + ";if(!d)return 'no prompt';"
      "const b=[...d.querySelectorAll('button')].filter(x=>x.innerText.trim().toLowerCase()==='go available');"
      "if(b.length!==1||b[0].disabled)return 'button mismatch';b[0].click();return 'clicked Go Available'})()")


COUNTDOWN = 3  # Seconds, unless --countdown says otherwise. The dial group's own setting is 5.
# RingCX asks for the dial group each time a countdown starts and gets a fresh copy, so answer with this delay.
# Only in this page's memory: a reload or a new session puts the dial group's own setting back.
DELAY = r"""((seconds) => {
 let inj = null;
 for (const e of [document.body, document.documentElement, document.querySelector('.ng-scope')]) { try { inj = inj || (e && angular.element(e).injector()); } catch (x) {} }
 if (!inj || !inj.has('OutboundSvc')) return 'not found';
 const svc = inj.get('OutboundSvc');
 if (!svc.rcMenuDelay) {
  const own = svc.getDialGroup;
  svc.getDialGroup = function () { const g = own.apply(this, arguments); if (g) g.progressiveCallDelay = svc.rcMenuDelay; return g; };
 }
 svc.rcMenuDelay = String(seconds);
 const g = svc.getDialGroup();
 return g && g.progressiveCallDelay === String(seconds) ? 'ok' : 'did not take';
})(%d)"""


SETTINGS = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.join(os.path.expanduser('~'), 'AppData', 'Local'), 'RC Menu', 'settings.json')


def saved_countdown():
    """The countdown from RC Menu > Settings (1 to 30 s), else the default."""
    try:
        with open(SETTINGS, encoding='utf-8') as f: seconds = json.load(f).get('countdown_seconds')
    except (OSError, ValueError, AttributeError):
        return COUNTDOWN
    return seconds if type(seconds) is int and 1 <= seconds <= 30 else COUNTDOWN


def countdown():
    try:
        seconds = int(sys.argv[sys.argv.index('--countdown') + 1])
    except (ValueError, IndexError):
        return saved_countdown()
    return seconds if 1 <= seconds <= 30 else saved_countdown()


def ensure_countdown(p, seconds=None):
    """Make RingCX use the Settings countdown. Safe to repeat: it only changes anything when RingCX lost it."""
    return set_countdown(p, seconds or saved_countdown())


def set_countdown(p, seconds):
    try:
        main_world = r.cx_main_context(p)
        return bool(main_world) and p.eval(DELAY % seconds, main_world) == 'ok'
    except (RuntimeError, KeyError):
        return False


def status(p):
    c = p.cx_context()
    b = p.eval(BTN + ".map(b=>b.innerText.trim().slice(0,30))", c) if c else []
    return f'{p.eval(PILL)} | button: {b}'


def main():
    if '--live' not in sys.argv:
        sys.exit('Nothing done. Add --live to really start dialing customers.')
    start_only = '--start-only' in sys.argv
    p = r.pick('shell')
    c = p and p.cx_context()
    if not c:
        sys.exit('Stopped: RingCentral Agent page not found.')
    if r.safe_mode(): sys.exit(r.SAFE + 'Start dialing NOT clicked.')
    if '--just-click' in sys.argv:
        seconds = countdown()
        short = set_countdown(p, seconds)
        res = p.eval(START, c)
        print(res + (f' with a {seconds} second countdown' if short else ', but the countdown could not be changed') if res == 'clicked Start dialing' else res)
        if res != 'clicked Start dialing': sys.exit('Stopped: the Start dialing button is not there or is grayed out.')
        return
    start_dialing(p, c, start_only=start_only)


def start_dialing(p, c, *, start_only, expected_path=None):
    presence = p.eval(PILL).split(',', 1)[-1].strip()
    if not READY_STATE.match(presence):
        sys.exit('Stopped: agent is not Not Ready or Available.')
    if not p.eval('!!' + DLG, c):
        ensure_countdown(p)  # The Settings countdown, whatever RingCX had.
        if r.safe_mode(): sys.exit(r.SAFE + 'Start dialing NOT clicked.')
        click = START
        if expected_path is not None:
            click = f"(location.hash.split('?')[0] === {json.dumps(expected_path)} ? {START} : 'page changed')"
        res = p.eval(click, c)
        print(res)
        if res != 'clicked Start dialing':
            sys.exit('Stopped: Start dialing is unavailable.')
        if start_only:
            return
    elif start_only:
        sys.exit('Stopped: RingCentral is waiting for Go Available.')
    for _ in range(10):
        res = p.eval(GO, c)
        if res != 'no prompt':
            break
        time.sleep(0.5)
    print(res)
    for i in range(10):
        time.sleep(2)
        print((i + 1) * 2, 's', status(p))


if __name__ == '__main__':
    main()
