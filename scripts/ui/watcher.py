"""RC Menu's one background watcher: a single connection to RingCentral, shared by everything that runs all the time.

Each pass (about 3 times a second) it reads the lead on screen once and gives it to whatever is on:
  Skip Canadian leads   every pass
  Auto-detect leads     once a second (adds new leads to leads.csv, passes the live customer to the Building tab)
  Go active status      every 1.5 s (whether the agent is already active)
  Start dialing countdown  every 4 s (RingCX forgets it when its page reloads)
It reconnects by itself when RingCentral closes, reloads or the Settings change which one is used.
Clicks nothing, except Skip Canadian leads (end the call, No Answer, dial next).
"""
from time import monotonic, sleep, strftime

import rc_debug
from rc_go_active import PILL, js
from rc_read_lead import LEAD
from ui.actions import is_active

PAUSE = 0.3
LEAD_EVERY, ACTIVE_EVERY, COUNTDOWN_EVERY = 1.0, 1.5, 4.0


class Watcher:
    def __init__(self, *, auto_on, canada_on, countdown, auto_report, canada_report, leads_path):
        """auto_on, canada_on and countdown are read every pass, so the Settings take effect at once."""
        from rc_auto_add import Scanner, write_live
        from rc_skip_canada import Skipper
        self.auto_on, self.canada_on, self.countdown = auto_on, canada_on, countdown
        self.auto_report = auto_report
        self.scanner_for = lambda: Scanner(str(leads_path), lambda text: auto_report(text.split(' ', 1)[1] if text[:8].count(':') == 2 else text), write_live)
        self.scanner = None
        self.skipper = Skipper(canada_report)
        self.canada_report = canada_report
        self.active = False
        self.page = self.ctx = None
        self.due = {'lead': 0.0, 'active': 0.0, 'countdown': 0.0}
        self.canada_was_on = False
        self.auto_shown = ''

    def auto_state(self, text):
        """Auto-detect's connection state, told once each time it changes."""
        if text != self.auto_shown:
            self.auto_shown = text
            self.auto_report(text)

    def disconnect(self):
        try:
            if self.page: self.page.s.close()
        except Exception:
            pass
        self.page = self.ctx = None

    def connect(self):
        """The RingCentral page, the Agent page first. ctx (the RingCX frame) is None when Agent is not open."""
        if rc_debug.PORT is None: self.disconnect()  # Settings changed or Reload: connect again.
        if self.page is None:
            self.page = rc_debug.pick_ringcentral()
        if self.page is not None and self.ctx is None:
            self.ctx = self.page.cx_context()
        return self.page

    def due_now(self, name, every, now):
        if now < self.due[name]: return False
        self.due[name] = now + every
        return True

    def run(self, stop):
        while not stop():
            try:
                self.step(monotonic())
            except Exception:
                self.disconnect()
                self.active = False
                if self.auto_on(): self.auto_state('Waiting for RingCentral (open, with the debug port on)...')
                sleep(2)
                continue
            sleep(PAUSE)

    def step(self, now):
        canada, auto = self.canada_on(), self.auto_on()
        if canada != self.canada_was_on:
            self.canada_was_on = canada
            self.canada_report('Watching for Canadian leads.' if canada else '')
        if auto and self.scanner is None:
            self.scanner = self.scanner_for()
        elif not auto:
            self.scanner, self.auto_shown = None, ''  # A new run when it is turned on again, like a fresh start.
        page = self.connect()
        if page is None:
            self.active = False
            if auto and self.due_now('lead', LEAD_EVERY, now): self.auto_state('Waiting for the RingCentral Agent page...')
            return
        if self.due_now('active', ACTIVE_EVERY, now):
            self.active = is_active(page.eval(js(PILL)))
        if self.ctx is None:
            self.ctx = page.cx_context()
            if self.ctx is None:
                if auto and self.due_now('lead', LEAD_EVERY, now): self.auto_state('Waiting for the agent session...')
                return
        if self.due_now('countdown', COUNTDOWN_EVERY, now):
            from rc_start_dialing import set_countdown
            set_countdown(page, self.countdown())
        auto_due = auto and self.due_now('lead', LEAD_EVERY, now)
        if not (canada or auto_due): return
        lead = page.eval(LEAD, self.ctx)  # One read, shared.
        if canada:
            self.skipper.check(page, self.ctx, lead)
        if auto_due:
            self.auto_state('Running...')
            self.scanner.step(lead)
