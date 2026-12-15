"""Scan RingCentral once a second and append each new lead to a leads CSV. Press Q to stop.

  python rc_auto_add.py "C:\\path\\to\\leads.csv"

Clicks nothing in RingCentral. A lead must read the same twice in a row (longer if incomplete) before it is used.
"""
import csv, json, msvcrt, os, sys, time
from pathlib import Path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
from rc_add_lead import append, to_row
from rc_read_lead import LEAD, usable, who

# The customer now open in RingCentral, for the RC Menu's Building tab.
LIVE = Path(os.environ.get('LOCALAPPDATA') or Path.home() / 'AppData' / 'Local') / 'RC Menu' / 'live_lead.json'
PARTIAL_WAIT = 5  # an incomplete lead must stay the same customer for this many reads


class Reader:
    """Keeps one connection; reconnects when RingCentral closes, reloads or changes page."""
    def __init__(self):
        self.page = self.ctx = None
        self.state = ''

    def read(self):
        """Return (lead or None, problem or '')."""
        try:
            if not self.page:
                self.page, self.ctx = r.pick('shell'), None
                if not self.page:
                    self.state = r.status()
                    return None, 'Waiting for the RingCentral Agent page...'
                self.state = r.CONNECTED
            if not self.ctx:
                self.ctx = self.page.cx_context()
                if not self.ctx: return None, 'Waiting for the agent session...'
            return self.page.eval(LEAD, self.ctx), ''
        except (OSError, RuntimeError, ValueError):
            if self.page:
                try: self.page.s.close()
                except OSError: pass
            self.page = self.ctx = None
            self.state = r.status()
            return None, 'Waiting for RingCentral (open, with the debug port on)...'


def write_live(customer):
    LIVE.parent.mkdir(parents=True, exist_ok=True)
    temporary = LIVE.with_suffix(f'.{os.getpid()}.tmp')
    temporary.write_text(json.dumps(customer), encoding='utf-8')
    temporary.replace(LIVE)


class Scanner:
    def __init__(self, path, say=print, live=None):
        self.path, self.say = path, say
        self.live, self.live_shown = live, None
        self.last = self.done = None
        self.same = 0
        self.msg = ''
        self.added = 0
        self.handled = set()  # leads already added or found in the CSV during this run

    def note(self, text):
        if text != self.msg:
            self.msg = text
            if text: self.say(time.strftime('%H:%M:%S ') + text)

    def show_live(self, lead):
        """Pass on the open customer once, and again only if their details change."""
        row = to_row(lead)
        customer = {k: row[k] for k in ('first', 'last', 'phone', 'city', 'state', 'zip')}
        if self.live is None or customer == self.live_shown: return
        try:
            self.live(customer)
        except OSError:
            return  # try again on the next read
        self.live_shown = customer

    def step(self, lead):
        """Handle one read."""
        if not usable(lead):
            self.last, self.same = None, 0
            return
        key = who(lead)
        self.same = self.same + 1 if self.last and key == who(self.last) else 1
        stable, self.last = lead == self.last, lead
        full = lead['name'] and key[1] and key[3]
        if not (full and stable) and self.same < PARTIAL_WAIT: return
        self.show_live(lead)
        if lead == self.done or key in self.handled: return
        label = f"{lead['name'] or '(no name)'} (Lead ID {key[3] or 'missing'})"
        try:
            added, found, total = append(self.path, to_row(lead))
        except (ValueError, csv.Error) as e:
            self.done = lead
            self.note(f'SKIPPED {label}: {e}')
            return
        except OSError as e:
            self.note(f'Cannot write the CSV, will keep trying ({e.strerror or e}). Is it open in Excel?')
            return
        self.done = lead
        self.handled.add(key)
        if added:
            self.added += 1
            self.note(f'ADDED {label}. Records: {total}')
        else:
            n, why = found[0]
            self.note(f'ALREADY THERE {label}: record {n} by {", ".join(why)}')


def stop_pressed():
    while msvcrt.kbhit():
        if msvcrt.getwch().lower() == 'q': return True
    return False


def main(csv_path, should_stop=None):
    if not os.path.isfile(csv_path): sys.exit('Leads file not found.')
    reader, scan = Reader(), Scanner(csv_path, lambda s: print(s, flush=True), write_live)
    print(f'Scanning every second. Leads file: {csv_path}', flush=True)
    if should_stop is None:
        print('Press Q to stop.\n', flush=True)
        should_stop = stop_pressed
    shown = ''
    try:
        while not should_stop():
            t = time.time()
            lead, problem = reader.read()
            if reader.state != shown:
                shown = reader.state
                print(time.strftime('%H:%M:%S ') + 'Debugger: ' + shown, flush=True)
            if problem: scan.note(problem)
            scan.step(lead)
            while time.time() - t < 1:
                time.sleep(0.1)
    except KeyboardInterrupt:
        pass
    print(f'\nStopped. Leads added this run: {scan.added}')


if __name__ == '__main__':
    if len(sys.argv) != 2: sys.exit('Give the CSV path.')
    main(sys.argv[1])
