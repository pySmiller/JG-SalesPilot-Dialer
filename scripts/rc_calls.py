"""Every call attempt RingCentral makes, one row each in calls.csv in the RC folder. Always on: it does not depend on
Settings > Enable logging or Auto-detect leads. RC Menu's background watcher (rc_background.py) feeds it, and the
Stats tab counts today's rows: total, normal calls and intercepts.

An attempt opens when either happens first:
  - a new lead comes up on the Agent page (each lead the dialer brings up is dialed), or
  - RingCentral starts a call (status TRANSITION or ENGAGED, or Hang Up or Answer shows) with no new lead,
    such as the same lead redialed. A lead that shows up during that call becomes its lead.
A lead and the call that follows it are one attempt. The row is written when the attempt ends: its call is over,
the next lead comes up, or the lead left the screen without a call. Columns:
  seconds     how long the call lasted, roughly (from the dial starting until it looked over), 0 if none was seen
  connected   1 if Hang Up became active or the status was ENGAGED (the call connected), else 0
  result      intercept: a pop-up, Call state or Lead state said intercept, or it never connected (with no
                         pop-up saying no answer)
              no answer: a pop-up said no answer (RingCentral then skips to the next lead), or Call state was
                         NA / NO ANSWER
              normal:    anything else
  call_state  the Call state and Lead state values and pop-up messages RingCentral showed, for checking the result
"""
import csv, json, os, re, time
from datetime import datetime

from rc_read_lead import usable, who

CALLS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'calls.csv')
HEADER = ['date', 'time', 'name', 'phone', 'city', 'state', 'source', 'lead_id', 'seconds', 'connected', 'result', 'call_state']
LEAD_WAIT = 6.0  # Seconds a lead must be gone, with no call, before its attempt ends.
CALL_GAP = 2.0   # Seconds a call must look over before it counts as over (a flicker is not a new call).
STATE_FIELDS = ('call state', 'lead state')

# Pop-up messages on the page (toasts, alerts, screen-reader announcements), such as RingCentral's "No Answer" or
# intercept message before it skips to the next lead. Never the disposition form, which has a No Answer choice.
NOTICE = r"""(() => {
 const vis = e => e.getClientRects().length > 0;
 const boxes = document.querySelectorAll('[role=alert],[role=status],[aria-live],[class*=toast i],[class*=snack i],' +
  '[class*=notif i],[data-aid*=toast i],[data-aid*=notif i],[data-test-automation-id*=toast i],[data-test-automation-id*=notif i]');
 const out = [];
 for (const e of boxes) {
  if (!vis(e) || e.closest('form,[role=radiogroup],label,[data-aid*=disposition i],[data-test-automation-id*=disposition i]')) continue;
  const t = (e.innerText || '').replace(/\s+/g, ' ').trim();
  if (t && t.length <= 200 && !out.some(o => o.includes(t))) out.push(t);
 }
 return out.join(' | ');
})()"""
NO_ANSWER = re.compile(r'\bno[ _-]?answer\b|^NA$', re.IGNORECASE)
INTERCEPT = re.compile(r'intercept', re.IGNORECASE)


def on_call(shell):
    """From rc_no_answer.SHELL: a call being set up, ringing or connected."""
    return bool(shell and (shell.get('endOn') or shell.get('ringing') or
                           any(w in (shell.get('pill') or '') for w in ('TRANSITION', 'ENGAGED'))))


def connected(shell):
    return bool(shell and (shell.get('endOn') or 'ENGAGED' in (shell.get('pill') or '')))


def digits(s):
    d = re.sub(r'\D', '', s or '')
    return d[1:] if len(d) == 11 and d[0] == '1' else d


def ident(lead):
    """(phone digits, Lead ID) of a usable lead, else None. The panel can fill in one before the other."""
    if not usable(lead): return None
    _, phone, _, lead_id = who(lead)
    return digits(phone), lead_id


def same(a, b):
    return bool(a and b and ((a[0] and a[0] == b[0]) or (a[1] and a[1] == b[1])))


def states(lead):
    """RingCentral's Call state and Lead state values on the lead panel, such as CALL-ENDED or PENDING."""
    if not lead: return []
    out = []
    for k, v in (lead.get('fields') or {}).items():
        if re.sub(r' \d+$', '', k.strip().lower()) in STATE_FIELDS and (v or '').strip(): out.append(v.strip())
    return out


class Attempt:
    def __init__(self, when, key=None, shown=''):
        self.when, self.key, self.lead = when, key, None
        self.call_start = self.call_end = None  # monotonic seconds
        self.connected = False
        self.states = []
        self.old = {p.strip() for p in (shown or '').split(' | ') if p.strip()}  # Pop-ups from the attempt before

    def see(self, lead):
        self.lead = lead
        for s in states(lead):
            if s not in self.states: self.states.append(s)

    def notice(self, text):
        """The pop-ups showing now. One left from the attempt before counts again only after it has gone."""
        parts = [p.strip() for p in (text or '').split(' | ') if p.strip()]
        self.old &= set(parts)
        for part in parts:
            if part in self.old: continue
            if (NO_ANSWER.search(part) or INTERCEPT.search(part)) and 'pop-up: ' + part not in self.states:
                self.states.append('pop-up: ' + part)

    def result(self):
        seen = [s.removeprefix('pop-up: ').strip() for s in self.states]
        if any(INTERCEPT.search(s) for s in seen): return 'intercept'
        if any(NO_ANSWER.search(s) for s in seen): return 'no answer'
        return 'normal' if self.connected else 'intercept'

    def row(self):
        row = dict.fromkeys(HEADER, '')
        row.update(date=self.when.strftime('%Y-%m-%d'), time=self.when.strftime('%H:%M:%S'))
        if usable(self.lead):
            from rc_add_lead import to_row
            r = to_row(self.lead)
            row.update(name=self.lead['name'].strip(), phone=r['phone'], city=r['city'], state=r['state'],
                       source=r['source_file'], lead_id=who(self.lead)[3])
        seconds = 0 if self.call_start is None else max(0, round(self.call_end - self.call_start))
        row.update(seconds=str(seconds), connected='1' if self.connected else '0', result=self.result(),
                   call_state=' / '.join(self.states))
        return row


def append(path, row):
    """Add one row. A calls.csv from before the newer columns is rewritten once with them, blank for its rows."""
    old = None
    if os.path.exists(path) and os.path.getsize(path):
        with open(path, encoding='utf-8-sig', newline='') as f:
            reader = csv.DictReader(f)
            if reader.fieldnames != HEADER: old = list(reader)
    if old is not None:
        temp = path + '.tmp'
        with open(temp, 'w', encoding='utf-8-sig', newline='') as f:
            writer = csv.DictWriter(f, fieldnames=HEADER, lineterminator='\r\n')
            writer.writeheader()
            writer.writerows({k: r.get(k) or '' for k in HEADER} for r in old)
        os.replace(temp, path)
    new = not os.path.exists(path) or os.path.getsize(path) == 0
    with open(path, 'a', encoding='utf-8-sig' if new else 'utf-8', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=HEADER, lineterminator='\r\n')
        if new: writer.writeheader()
        writer.writerow(row)


def record_dialer_call(phone, started, seconds, path=CALLS):
    """One row for a call placed from RC Menu's My Dialer (rc_phone_call.py). Those calls go through RingCentral's
    phone, not the Agent page, so the background watcher never sees them. Name, city, state and source come from
    leads.csv when the number is there. Returns a warning, or '' when the row was written."""
    try:  # Calls to the test customer (data/test_live_customer.json) are tests, not calls to count.
        with open(os.path.join(os.path.dirname(path), 'data', 'test_live_customer.json'), encoding='utf-8-sig') as f:
            if digits(json.load(f)['customer'].get('phone')) == digits(phone): return ''
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        pass
    when = datetime.fromtimestamp(started)
    row = dict.fromkeys(HEADER, '')
    row.update(date=when.strftime('%Y-%m-%d'), time=when.strftime('%H:%M:%S'), seconds=str(max(0, round(seconds))),
               connected='1', result='normal', call_state='My Dialer')
    try:
        leads = os.path.join(os.path.dirname(path), 'leads.csv')
        try:  # The leads CSV chosen on My Dialer, if any.
            with open(os.path.join(os.environ.get('LOCALAPPDATA') or os.path.join(os.path.expanduser('~'), 'AppData', 'Local'), 'RC Menu',
                                   'settings.json'), encoding='utf-8-sig') as f:
                chosen = json.load(f).get('leads_file') or ''
            if chosen and os.path.isfile(chosen): leads = chosen
        except (OSError, ValueError, AttributeError):
            pass
        with open(leads, encoding='utf-8-sig', newline='') as f:
            for lead in csv.DictReader(f):
                if digits(lead.get('phone')) == digits(phone):
                    row.update(name=f"{lead.get('first', '')} {lead.get('last', '')}".strip(), phone=lead.get('phone', ''),
                               city=lead.get('city', ''), state=lead.get('state', ''), source=lead.get('source_file', ''))
                    break
    except (OSError, csv.Error, UnicodeDecodeError):
        pass  # The row is still written, with the number only.
    if not row['phone']:
        d = digits(phone)
        row['phone'] = f'({d[:3]}) {d[3:6]}-{d[6:]}' if len(d) == 10 else phone
    for attempt in range(10):
        try:
            append(path, row)
            return ''
        except OSError as e:
            if attempt == 9:
                return f'The call was not added to calls.csv ({e.strerror or e}). Is it open in Excel?'
            time.sleep(0.5)
    return ''


def last_logged(path):
    """(phone digits, Lead ID) of the last row, so a Reload does not count the lead on screen again."""
    try:
        with open(path, encoding='utf-8-sig', newline='') as f: rows = list(csv.DictReader(f))
    except (OSError, csv.Error, UnicodeDecodeError):
        return None
    if not rows: return None
    key = (digits(rows[-1].get('phone')), rows[-1].get('lead_id') or '')
    return key if any(key) else None


class CallLog:
    def __init__(self, path=CALLS, now=datetime.now, report=lambda text: None):
        self.path, self.now, self.report = path, now, report
        self.in_call = False
        self.off_since = None
        self.gone_since = None   # When the lead left the screen
        self.attempt = None      # The attempt not written yet
        self.last = last_logged(path)  # The lead of the last attempt
        self.unsaved = []        # Rows that could not be written yet (calls.csv open in Excel)
        self.failing = False

    def wants_lead(self):
        return self.attempt is not None

    def close(self, t):
        a, self.attempt = self.attempt, None
        if a.call_start is not None and a.call_end is None: a.call_end = t
        self.unsaved.append(a.row())

    def step(self, shell, lead, t, notice=''):
        """One look: shell is rc_no_answer.SHELL's result, lead the lead last read (or None), t monotonic seconds,
        notice the pop-up messages showing now (NOTICE)."""
        key, a = ident(lead), self.attempt
        # A pop-up (no answer, intercept) belongs to the attempt open now, before a new lead can end it: RingCentral
        # shows it and then skips to the next lead. A new attempt ignores a pop-up already showing when it began.
        if a: a.notice(notice)
        # The lead on the panel.
        if key:
            self.gone_since = None
            if not same(key, self.last):
                if a and a.key is None and a.call_start is not None:
                    a.key = key                                 # The call started before its lead showed.
                else:
                    if a: self.close(t)                         # The next lead: the last attempt is over.
                    self.attempt = Attempt(self.now(), key, shown=notice)
                self.last = key
            elif a and a.key is None and a.call_start is not None:
                a.key = key                                     # The same lead redialed.
            if self.attempt and same(key, self.attempt.key): self.attempt.see(lead)
        else:
            self.gone_since = self.gone_since if self.gone_since is not None else t
            if a and a.call_start is None and t - self.gone_since >= LEAD_WAIT:
                self.close(t)                                   # Left the screen without a call.
        # The call.
        calling = on_call(shell)
        if calling:
            if not self.in_call:
                a = self.attempt
                if a is None or a.call_start is not None:
                    if a: self.close(t)
                    self.attempt = Attempt(self.now(), shown=notice)  # A call with no new lead.
                self.attempt.call_start = t
            self.in_call, self.off_since = True, None
            if connected(shell) and self.attempt: self.attempt.connected = True
        elif self.in_call:
            # Over only once it has looked over for a moment.
            self.off_since = self.off_since if self.off_since is not None else t
            if t - self.off_since >= CALL_GAP:
                self.in_call = False
                if self.attempt and self.attempt.call_start is not None:
                    self.attempt.call_end = self.off_since
                    self.close(t)
        self.flush()

    def flush(self):
        while self.unsaved:
            try:
                append(self.path, self.unsaved[0])
            except OSError as e:
                if not self.failing: self.report(f'calls.csv could not be written, will keep trying ({e.strerror or e}). Is it open in Excel?')
                self.failing = True
                return
            self.unsaved.pop(0)
            if self.failing: self.report('calls.csv written again.')
            self.failing = False
