"""Hang up whatever RingCentral call is live: the headset button runs this when the call was not placed by My Dialer.

  python rc_headset_hangup.py

Order, stopping at the first that applies:
  1. RingCentral phone (app.ringcentral.com): press Alt+E (RingCentral's end-call shortcut) in the window with the call
  2. RingCX Agent page: the Force drop steps (Hang up button, RingCX hang up, cancel dialing, drop the softphone line)
Prints one line saying what happened. Does not choose an outcome or submit anything.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
from rc_open_text import wait
from rc_phone_call import END_COUNT, hang_up_with_keys


def ringex_hangup():
    """Press Alt+E in the one RingCentral window that shows a call. True once that call has ended."""
    calls = []
    for t in r.targets(2):
        if not r.is_ringcentral_page(t):
            continue
        page = r.Page(t['webSocketDebuggerUrl'])
        page.s.settimeout(3)
        try:
            if page.eval(END_COUNT):
                calls.append(page)
                continue
        except (OSError, RuntimeError):
            pass
        page.s.close()
    try:
        if len(calls) > 1:
            sys.exit('Stopped: more than one RingCentral window shows a call. Hang up in RingCentral.')
        if not calls:
            return False
        page = calls[0]
        hang_up_with_keys(page)
        if wait(lambda: not page.eval(END_COUNT), 3):
            return True
        print('Alt+E did not end the call; trying the other ways.', flush=True)
        return False
    finally:
        for page in calls:
            page.s.close()


def main():
    if ringex_hangup():
        print('Headset pressed. Hung up the RingCentral call (Alt+E).', flush=True)
        return
    agent = r.pick('shell')
    if not agent:
        sys.exit('Headset pressed. No RingCentral call to hang up.')
    import rc_force_hangup
    try:
        how = rc_force_hangup.force_end(agent, True)
    except SystemExit as stop:
        text = str(stop.code or '')
        if 'no call is ringing or connected' in text:
            sys.exit('Headset pressed. No RingCentral call to hang up.')
        raise
    print(f'Headset pressed. Call ended ({how}). Choose an outcome when ready.', flush=True)


if __name__ == '__main__':
    try:
        main()
    except (OSError, RuntimeError):
        sys.exit('Headset pressed, but RingCentral could not be reached. Check its debug launcher.')
