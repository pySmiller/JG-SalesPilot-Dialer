"""Read the lead open in RingCentral and append it to a leads CSV, unless it is already there.

  python rc_add_lead.py "C:\\path\\to\\leads.csv"

Clicks nothing in RingCentral. Existing bytes in the CSV are never rewritten. Close the dialer/Excel first.
"""
import csv, io, json, msvcrt, os, re, sys, tempfile
from contextlib import contextmanager
from datetime import datetime
from pathlib import Path
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
from rc_read_lead import read_lead, wait_for_lead, why_not

HEADER = ['uid', 'first', 'last', 'city', 'state', 'phone', 'email', 'flipkey', 'ext', 'hist', 'zip', 'dates', 'status',
          'notes', 'last_updated', 'source_file', 'sms_step', 'quotes', 'objection', 'call_log', 'callback_date']
ADDED_AT_NOTE = 'Added to leads CSV: '
CALLED_NOTE = 'Call attempted (RingCentral): '
NOTES = [('Lead state', 'Lead state'), ('Country', 'country'), ('Lead ID', 'Lead ID'), ('lead_id', 'lead_id'),
         ('Extern ID', 'Extern ID'), ('Latest extension', 'latest_extension'), ('Date assigned', 'date_assigned'),
         ('Date added', 'date_added'), ('Date reimported', 'date_reimport'), ('Callback timestamp', 'date_call_back')]


def digits(s):
    d = re.sub(r'\D', '', s or '')
    return d[1:] if len(d) == 11 and d[0] == '1' else d


def fmt_phone(s):
    d = digits(s)
    return f'({d[:3]}) {d[3:6]}-{d[6:]}' if len(d) == 10 else (s or '').strip()


def clean(s):
    """RingCentral shows missing values as the word NULL; treat those as blank."""
    s = (s or '').strip()
    return '' if s.upper() == 'NULL' else s


def date_part(s, out):
    """Blank if missing or not a date; the original text is still kept in notes."""
    try:
        return datetime.strptime(s.split()[0], '%m/%d/%Y').strftime(out) if s else ''
    except ValueError:
        return ''


STATES = dict(p.split('=') for p in (
    'AL=Alabama,AK=Alaska,AZ=Arizona,AR=Arkansas,CA=California,CO=Colorado,CT=Connecticut,DE=Delaware,'
    'DC=District of Columbia,FL=Florida,GA=Georgia,HI=Hawaii,ID=Idaho,IL=Illinois,IN=Indiana,IA=Iowa,KS=Kansas,'
    'KY=Kentucky,LA=Louisiana,ME=Maine,MD=Maryland,MA=Massachusetts,MI=Michigan,MN=Minnesota,MS=Mississippi,'
    'MO=Missouri,MT=Montana,NE=Nebraska,NV=Nevada,NH=New Hampshire,NJ=New Jersey,NM=New Mexico,NY=New York,'
    'NC=North Carolina,ND=North Dakota,OH=Ohio,OK=Oklahoma,OR=Oregon,PA=Pennsylvania,RI=Rhode Island,'
    'SC=South Carolina,SD=South Dakota,TN=Tennessee,TX=Texas,UT=Utah,VT=Vermont,VA=Virginia,WA=Washington,'
    'WV=West Virginia,WI=Wisconsin,WY=Wyoming,PR=Puerto Rico,AB=AB,BC=BC,MB=MB,NB=NB,NL=NL,NS=NS,NT=NT,NU=NU,'
    'ON=ON,PE=PE,QC=QC,SK=SK,YT=YT').split(','))
STATE_NAMES = {v.lower(): v for v in STATES.values()}


def us_state(s):
    """Full state name (or province code); '' if it is something else, such as a call state."""
    return STATES.get(s.upper()) or STATE_NAMES.get(s.lower(), '')


def script_place(lead):
    """(city, state, zip) from the script's Location line, only if its Customer line is this lead."""
    s = lead.get('script') or {}
    same = lambda x: ' '.join(x.lower().split())
    if not lead['name'] or same(s.get('customer', '')) != same(lead['name']): return '', '', ''
    m = re.fullmatch(r'(.*?),\s*([A-Za-z][A-Za-z .]*?)(?:\s+(\d{5}(?:-\d{4})?|[A-Za-z]\d[A-Za-z] ?\d[A-Za-z]\d))?', s.get('location', '').strip())
    return (clean(m[1]), us_state(m[2]), m[3] or '') if m and us_state(m[2]) else ('', '', '')


def to_row(lead):
    """Any lead state is accepted; missing values are left blank and the state is kept in notes."""
    f = lead['fields']
    g = lambda k: clean(f.get(k))
    first, _, last = lead['name'].strip().partition(' ')
    phone = fmt_phone(lead['phone'])
    row = dict.fromkeys(HEADER, '')
    city, state, zip_ = script_place(lead)
    shown = [g('State'), g('State 2')]
    state = next((us_state(x) for x in shown if us_state(x)), state)
    notes = [f'{label}: {g(k)}' for label, k in NOTES if g(k)]
    notes += [f'Call state: {x}' for x in shown if x and not us_state(x)]
    row.update(uid=f'{first.lower()}|{last.strip().lower()}|{phone}', first=first, last=last.strip(), city=g('City') or city,
               state=state, zip=g('Zip') or zip_, phone=phone, email=g('Email'), source_file=clean(lead['source']),
               flipkey=g('flipkey'), ext=g('latest_extension'), dates=date_part(g('date_assigned'), '%m/%d/%Y'),
               callback_date=date_part(g('date_call_back'), '%Y-%m-%d'), status='none', sms_step='0', quotes='[]',
               call_log='[]', notes='\n'.join(notes))
    return row


def parse(data):
    rows = list(csv.reader(io.StringIO(data.decode('utf-8-sig'), newline=''), strict=True))
    if not rows or rows[0] != HEADER or any(len(x) != len(HEADER) for x in rows):
        raise ValueError('CSV columns are not the expected 21')
    return [dict(zip(HEADER, x)) for x in rows[1:]]


def lead_id(x):
    m = re.search(r'^Lead ID: (\S+)\s*$', x['notes'], re.M)
    return m[1] if m else ''


def added_at(row):
    for line in row['notes'].splitlines():
        if line.startswith(ADDED_AT_NOTE):
            try:
                stamp = datetime.fromisoformat(line.removeprefix(ADDED_AT_NOTE))
            except ValueError:
                continue
            if stamp.tzinfo is not None:
                return stamp
    return None


@contextmanager
def only_one():
    """Let one add run at a time, so two windows cannot both add the same lead."""
    with open(os.path.join(tempfile.gettempdir(), 'rc_add_lead.lock'), 'a+b') as fh:
        fh.seek(0)
        msvcrt.locking(fh.fileno(), msvcrt.LK_LOCK, 1)
        try:
            yield
        finally:
            fh.seek(0)
            msvcrt.locking(fh.fileno(), msvcrt.LK_UNLCK, 1)


def matches(row, records):
    out = []
    for n, x in enumerate(records, 1):
        why = [k for k, hit in (
            ('uid', row['phone'] and x['uid'].strip().lower() == row['uid'].lower()),
            ('phone', digits(row['phone']) and digits(x['phone']) == digits(row['phone'])),
            ('email', row['email'] and x['email'].strip().lower() == row['email'].lower()),
            ('Lead ID', lead_id(row) and lead_id(x) == lead_id(row))) if hit]
        if why: out.append((n, why))
    return out


def append(path, row):
    with only_one():
        return _append(path, row)


def replace_leads(path, before, records):
    """Replace the CSV under only_one(), preserving its encoding and checking for outside edits."""
    encoding = 'utf-8-sig' if before.startswith(b'\xef\xbb\xbf') else 'utf-8'
    with tempfile.NamedTemporaryFile(mode='w', encoding=encoding, newline='',
                                     dir=path.parent, delete=False) as file:
        temporary = Path(file.name)
        try:
            writer = csv.DictWriter(file, fieldnames=HEADER)
            writer.writeheader()
            writer.writerows(records)
            file.close()
            if path.read_bytes() != before:
                raise ValueError('The CSV changed while saving. Try Save again.')
            temporary.replace(path)
        finally:
            file.close()
            temporary.unlink(missing_ok=True)


def save_notes(path, lead, notes):
    path = Path(path)
    identity_fields = ('uid', 'first', 'last', 'phone', 'email', 'flipkey', 'source_file')
    added = added_at(lead)
    identity = tuple(lead[key] for key in identity_fields), lead_id(lead), added
    with only_one():
        before = path.read_bytes()
        records = parse(before)
        matching = [row for row in records if (
            tuple(row[key] for key in identity_fields), lead_id(row), added_at(row)
        ) == identity]
        if len(matching) != 1:
            raise ValueError('The lead could not be uniquely matched in the CSV.')
        row = matching[0]
        if row['notes'] != lead['notes']:
            raise ValueError('The notes changed after this editor opened. Reopen it to see the latest notes.')
        if notes == row['notes']:
            return
        if added is not None:
            stamp = ADDED_AT_NOTE + added.isoformat(timespec='seconds')
            if stamp not in notes.splitlines():
                notes = '\n'.join(filter(None, (stamp, notes)))
        row['notes'] = notes
        replace_leads(path, before, records)


def _append(path, row):
    before = open(path, 'rb').read()
    old = parse(before)
    found = matches(row, old)
    if found:
        return 0, found, len(old)
    now = datetime.now().astimezone()
    when = now.isoformat(timespec='seconds')
    stamp = ADDED_AT_NOTE + when
    # A lead is added while RingCentral has it up, and the dialer calls every lead it brings up: record that attempt.
    tried = CALLED_NOTE + when
    call_log = json.dumps([{'time': when, 'source': 'RingCentral', 'result': 'attempted'}])
    # Dialer_v2 writes this column the same way.
    row = dict(row, status='called', call_log=call_log, last_updated=now.strftime('%Y-%m-%d %H:%M'),
               notes='\n'.join(filter(None, (stamp, tried, row['notes']))))
    buf = io.StringIO(newline='')
    csv.writer(buf, lineterminator='\r\n').writerow([row[k] for k in HEADER])
    add = (b'' if before.endswith(b'\n') else b'\r\n') + buf.getvalue().encode('utf-8')
    with open(path, 'ab') as fh:
        fh.write(add)
    try:
        after = open(path, 'rb').read()
        new = parse(after)
        if not (after == before + add and new[:-1] == old and len(new) == len(old) + 1 and new[-1] == row
                and (not row['phone'] or sum(x['uid'] == row['uid'] for x in new) == 1)):
            raise ValueError('verification failed')
    except Exception:
        if open(path, 'rb').read() == before + add:
            with open(path, 'r+b') as fh: fh.truncate(len(before))
        raise
    return 1, [], len(new)


if __name__ == '__main__':
    if len(sys.argv) != 2: sys.exit('Give the CSV path.')
    print('Debugger: ' + r.status(), flush=True)
    try:
        page = r.pick('shell')
        if not page: sys.exit('RingCentral Agent page not found; nothing added.')
        lead = wait_for_lead(page, 5, partial=True)
        reason = '' if lead else why_not(page, read_lead(page))
    except (OSError, RuntimeError):
        sys.exit('Could not read RingCentral. Is it open with the debug port on? Nothing added.')
    if not lead: sys.exit(f'Nothing added: {reason}.')
    try:
        row = to_row(lead)
        added, found, total = append(sys.argv[1], row)
    except (ValueError, OSError, csv.Error) as e:
        sys.exit(f'Stopped: {e}')
    for n, why in found: print(f'Match at record {n} by {", ".join(why)}; left as-is.')
    print(f'Added: {added}. Matches: {len(found)}. Verified total: {total}.')
    if added:
        for k in HEADER: print(f'  {k}: {row[k]!r}')
