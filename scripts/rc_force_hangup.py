"""End the current call even while RingCentral's Hang up button is still grayed out (call ringing / being set up).

  python rc_force_hangup.py          check only: shows the call state, does nothing
  python rc_force_hangup.py --live   end the call now

Order, stopping as soon as the call has ended:
  1. Hang up button, if it is enabled (normal hang up)
  2. RingCX's own hang-up command (CallSvc.hangup), the one the button runs
  3. RingCX's cancel for a call still being dialed (CallSvc.manualOutdialCancel)
  4. Drop the softphone line (SoftphoneSvc.sipHangUp)
Does not choose a disposition or submit anything.
"""
import json, os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
from rc_no_answer import SHELL, wait

SVC = r"""
 let inj = null;
 for (const e of [document.body, document.documentElement, document.querySelector('.ng-scope')]) { try { inj = inj || (e && angular.element(e).injector()); } catch (x) {} }
 if (!inj || !inj.has('CallSvc') || !inj.has('AgentSvc')) return {error: 'RingCX call service not found'};
 const Call = inj.get('CallSvc'), Agent = inj.get('AgentSvc'), cur = Call.currentCall || {};
"""
STATE = "(() => {" + SVC + r"""
 return {agent: (Agent.currentAgentState && Agent.currentAgentState.baseState) || '', onCall: !!Call.onCall,
         callState: String(cur.callState || ''), hasCall: !!cur.uii, pendingDisp: !!cur.pendingDisp, pendingOutdial: !!Agent.pendingOutdial};
})()"""
ACT = "((how) => {" + SVC + r"""
 try {
  if (how === 'hangup') Call.hangup();
  else if (how === 'cancel') Call.manualOutdialCancel(cur.uii);
  else if (how === 'sip') { if (!inj.has('SoftphoneSvc')) return {error: 'no softphone'}; inj.get('SoftphoneSvc').sipHangUp(); }
  return {ok: true};
 } catch (x) { return {error: String(x && x.message || x).slice(0, 120)}; }
})(%s)"""
END_BUTTON = r"""(() => {
 const b = [...document.querySelectorAll('[data-aid="telephony-end-btn"],[data-test-automation-id="telephony-end-btn"]')].filter(e => e.getClientRects().length).map(e => e.closest('button') || e);
 if (b.length !== 1 || b[0].disabled || b[0].getAttribute('aria-disabled') === 'true') return false;
 b[0].click(); return true;
})()"""
LIVE = ('TRANSITION', 'ENGAGED')


def live_call(s, shell):
    return s.get('agent') in LIVE or s.get('onCall') or s.get('pendingOutdial') or any(w in shell['pill'] for w in LIVE) or shell['endOn'] or shell['ringing']


def ended(s, shell):
    """Over: neither RingCX nor the call bar shows a live call. (RingCX marks the form as waiting during a live call
    too, so that alone does not count: on 2026-11-25 it made a connected call look ended.)"""
    return not live_call(s, shell)


def known(s, shell):
    """RingCX has the call (it has its call ID) or Hang up is clickable, so a hang-up has something to act on."""
    return bool(s.get('hasCall')) or shell['endOn']


def describe(s, shell):
    return f"agent {s.get('agent') or '?'}, on call {s.get('onCall')}, call state {s.get('callState') or '-'}, form waiting {s.get('pendingDisp') or shell['pending']}, hang up button {'on' if shell['endOn'] else 'gray/none'}"


# ---- Force drop button. While a call rings RingCX keeps its ID in currentCall.earlyUii; currentCall.uii is empty until it
# connects, then holds the same ID (recorded 2026-11-25). Every command names that ID, so the next lead is never touched.
DROP_STATE = "(() => {" + SVC + r"""
 const O = inj.has('OutboundSvc') ? inj.get('OutboundSvc') : {};
 return {agent: (Agent.currentAgentState && Agent.currentAgentState.baseState) || '', onCall: !!Call.onCall,
         id: String(cur.uii || cur.earlyUii || ''), starting: !!O.pendingPreviewDial};
})()"""
DROP = "((id) => {" + SVC + r"""
 try {
  if (Call.onCall && cur.uii === id) {
   // As recorded: HANGUP with cancel_pending_disp FALSE, so the call form stays.
   if (cur.scriptId || cur.pendingDisp) Call.hangup(); else inj.get('SessionSvc').getLibraryInstance().hangup();
   return 'hangup';
  }
  if (!Call.onCall && !cur.uii && cur.earlyUii === id) { Call.manualOutdialCancel(id); return 'cancel'; }
  return '';
 } catch (x) { return 'error: ' + String(x && x.message || x).slice(0, 120); }
})(%s)"""


def drop(p, live=True):
    """End the call now on screen: cancel it while it rings, or hang up as soon as it connects."""
    w = r.cx_main_context(p)
    if not w: sys.exit('Stopped: the RingCX part of the Agent page was not found. Nothing was done.')
    start = time.monotonic()
    read = lambda: p.eval(DROP_STATE, w)
    say = lambda text: print(text, flush=True)
    s = read()
    if 'error' in s: sys.exit(f"Stopped: {s['error']}. Nothing was done.")
    say(f"Now: agent {s['agent']}, on call {s['onCall']}, call ID {'yes' if s['id'] else 'no'}")
    active = lambda a: a['agent'] in LIVE or a['onCall'] or a['starting']
    if not active(s): sys.exit('Stopped: no call is ringing or connected. Nothing was done.')
    if not live: sys.exit('Ready: would end this call. Nothing done; add --live to do it.')
    if not s['id']:
        say('Waiting for RingCX to give the call an ID...')
        s = wait(lambda: (lambda a: a if a['id'] or not active(a) else None)(read()), 10) or read()
        if not s['id']: sys.exit('Stopped: RingCX gave the call no ID, so nothing was sent.' if active(s) else 'Stopped: the call ended by itself.')
    target, last, sent, next_try = s['id'], '', 0, 0.0
    while time.monotonic() - start < 120:
        s = read()
        if s['id'] != target or not (s['agent'] in LIVE or s['onCall']):
            how = {'cancel': 'cancel while ringing', 'hangup': 'RingCX hang up'}.get(last, 'it ended by itself')
            say(f"After: agent {s['agent']}, on call {s['onCall']}, {time.monotonic() - start:.1f} s")
            return how
        # Cancel at most 4 times, 1.5 s apart. Once connected, hang up at once and repeat until it is over.
        if time.monotonic() >= next_try or (s['onCall'] and last != 'hangup'):
            if s['onCall'] or sent < 4:
                did = p.eval(DROP % json.dumps(target), w)
                if did in ('cancel', 'hangup'):
                    sent += did == 'cancel'
                    if did != last: say(('Cancel ringing call' if did == 'cancel' else 'RingCX hang up') + ': tried')
                    last = did
                elif did: say(did)
                next_try = time.monotonic() + (0.6 if did == 'hangup' else 1.5)
            elif sent == 4:
                say('Not ended yet; still ringing. Will hang up the moment it connects.')
                sent = 5
        time.sleep(0.025)
    sys.exit('Stopped: the call could not be ended. CHECK RINGCENTRAL.')


def main():
    live = '--live' in sys.argv
    p = r.pick('shell')
    if not p: sys.exit('Stopped: RingCentral Agent page not found. Nothing was done.')
    name = drop(p, live)
    print(f'Done. Call ended by: {name}.' + (' Choose a disposition as usual.' if name == 'RingCX hang up' else ''))


def force_end(p, live=True):
    """End the call on this Agent page by the first way that works. Returns that way's name; stops the script if none does."""
    w = r.cx_main_context(p)
    if not w: sys.exit('Stopped: the RingCX part of the Agent page was not found. Nothing was done.')
    state = lambda: (p.eval(STATE, w), p.eval(SHELL))
    s, shell = state()
    if 'error' in s: sys.exit(f"Stopped: {s['error']}. Nothing was done.")
    print('Now: ' + describe(s, shell), flush=True)
    if not live_call(s, shell): sys.exit('Stopped: no call is ringing or connected. Nothing was done.')
    if not live: sys.exit('Ready: would end this call. Nothing done; add --live to do it.')

    # Pressed in the first seconds of dialing, RingCX has no call yet and its hang-up has nothing to act on (seen on
    # 2026-11-25). Wait until it has the call, the call bar's Hang up works, or the call is gone.
    if not known(s, shell):
        print('Waiting for RingCX to see the call (it has no call ID yet)...', flush=True)
        seen = wait(lambda: (lambda a, b: known(a, b) or ended(a, b))(*state()), 30)
        s, shell = state()
        if ended(s, shell):
            print('After: ' + describe(s, shell), flush=True)
            return 'it ended by itself'
        print(('RingCX has the call: ' if seen else 'RingCX still has no call ID, trying anyway: ') + describe(s, shell), flush=True)

    steps = [('Hang up button', lambda: p.eval(END_BUTTON)),
             ('RingCX hang up', lambda: p.eval(ACT % json.dumps('hangup'), w)),
             ('RingCX cancel dialing', lambda: p.eval(ACT % json.dumps('cancel'), w)),
             ('Drop softphone line', lambda: p.eval(ACT % json.dumps('sip'), w))]
    for attempt in (1, 2, 3):
        for name, act in steps:
            did = act()
            if not did or (isinstance(did, dict) and 'error' in did):
                print(f'{name}: not available' + (f" ({did['error']})" if isinstance(did, dict) else ''), flush=True)
                continue
            print(f'{name}: tried', flush=True)
            if wait(lambda: ended(*state()), 4):
                s, shell = state()
                print('After: ' + describe(s, shell), flush=True)
                return name
            s, shell = state()
            print('  still live: ' + describe(s, shell), flush=True)
        if attempt < 3:
            print(f'Not ended yet; trying again in 2 s (round {attempt + 1} of 3).', flush=True)
            time.sleep(2)  # The call may have connected meanwhile, which a hang-up can then end.
    sys.exit('Stopped: the call could not be ended. CHECK RINGCENTRAL.')


if __name__ == '__main__':
    try: main()
    except (OSError, RuntimeError) as e: sys.exit(f'Stopped: lost contact with RingCentral or it returned an error. Check its screen. ({type(e).__name__})')
