"""Sync RingCentral contact activity to leads.csv and count it for My Dialer."""
import csv
from collections import Counter, defaultdict
from contextlib import contextmanager
from datetime import datetime
import json
from pathlib import Path
import re
import sqlite3

import rc_debug as r
from rc_add_lead import only_one, parse, replace_leads
from rc_export_texts import DATA, SMS_ROWS, app_page, Stop, when


ROOT = Path(DATA).parent


def leads_path():
    """The leads CSV chosen on RC Menu's My Dialer (settings.json "leads_file"), or leads.csv."""
    try:
        with open(r.SETTINGS, encoding='utf-8-sig') as f: chosen = json.load(f).get('leads_file') or ''
    except (OSError, ValueError, AttributeError):
        chosen = ''
    return Path(chosen) if chosen and Path(chosen).is_file() else ROOT / 'leads.csv'
PROFILE = Path(r.SETTINGS).parent
MIN_CALL_SECONDS = 5
TEXT_ATTEMPTS = '(async () => {' + (SMS_ROWS % r"""
  return rows.filter(m => m.id && m.direction === 'Outbound')
    .flatMap(m => (Array.isArray(m.to) ? m.to : [m.to]).filter(p => p?.phoneNumber)
      .map(p => [String(m.id), p.phoneNumber, m.creationTime, m.messageStatus || 'Unknown']));
""") + '})()'
SENT = {'sent', 'delivered'}
INSERT = 'INSERT INTO activity VALUES (?, ?, ?, ?, ?, ?)'


def number(value):
    digits = re.sub(r'[^0-9]', '', value or '')
    if len(digits) == 11 and digits[0] == '1':
        digits = digits[1:]
    return digits if len(digits) == 10 else ''


def read_rows(path):
    try:
        with path.open(encoding='utf-8-sig', newline='') as file:
            return list(csv.DictReader(file))
    except (OSError, UnicodeError, csv.Error):
        return []


def stamp(value):
    try:
        return datetime.fromisoformat(value or '').timestamp()
    except (TypeError, ValueError, OverflowError, OSError):
        return None


def log_events(row):
    events = json.loads(row.get('call_log') or '[]')
    if not isinstance(events, list):
        raise ValueError('Lead activity must be a JSON list.')
    return events


@contextmanager
def store():
    PROFILE.mkdir(parents=True, exist_ok=True)
    db = sqlite3.connect(PROFILE / 'my_dialer_texts.sqlite3')
    try:
        with db:
            db.execute('CREATE TABLE IF NOT EXISTS sent (id TEXT, phone TEXT, PRIMARY KEY(id, phone))')
            db.execute('''CREATE TABLE IF NOT EXISTS activity (
                kind TEXT, id TEXT, phone TEXT, time TEXT, result TEXT, seconds REAL,
                PRIMARY KEY(kind, id, phone))''')
            yield db
    finally:
        db.close()


def sync_leads(activity):
    pending = defaultdict(dict)
    for kind, key, phone, timestamp, result, seconds in activity:
        event = {'type': kind, 'id': key, 'time': timestamp, 'source': 'RingCentral', 'result': result}
        if kind == 'call':
            event['seconds'] = seconds
        pending[phone][(kind, key)] = event
    if not pending:
        return ''
    path = leads_path()
    try:
        with only_one():
            before = path.read_bytes()
            records = parse(before)
            changed = invalid = False
            for row in records:
                entries = pending.get(number(row['phone']))
                if not entries:
                    continue
                try:
                    existing = log_events(row)
                except ValueError:
                    invalid = True
                    continue
                by_key = {(event.get('type'), str(event.get('id'))): index for index, event in enumerate(existing)
                          if isinstance(event, dict)}
                updated = False
                latest = stamp(row['last_updated']) or 0
                for key, event in entries.items():
                    index = by_key.get(key)
                    if index is None:
                        existing.append(event)
                    elif existing[index] != event:
                        existing[index] = event
                    else:
                        continue
                    updated = True
                    latest = max(latest, stamp(event['time']) or 0)
                if updated:
                    changed = True
                    row['call_log'] = json.dumps(existing, ensure_ascii=False, separators=(',', ':'))
                    if latest > (stamp(row['last_updated']) or 0):
                        row['last_updated'] = datetime.fromtimestamp(latest).strftime('%Y-%m-%d %H:%M')
            if changed:
                replace_leads(path, before, records)
            return 'Some lead activity logs could not be read.' if invalid else ''
    except (OSError, ValueError, csv.Error):
        return 'Lead activity will sync when leads.csv is writable.'


def call_snapshots():
    snapshots = {}
    for path in sorted(Path(DATA).glob('ringcentral_call_people_*.csv'), reverse=True):
        for row in read_rows(path):
            phone = number(row.get('phone'))
            first, last = stamp(row.get('first_call')), stamp(row.get('last_call'))
            outbound = row.get('outbound') or ''
            if phone and first is not None and last is not None and outbound.isascii() and outbound.isdecimal():
                snapshots.setdefault(phone, (int(outbound), first, last + 60))
    return snapshots


def call_counts(activity, records):
    snapshots = call_snapshots()
    calls = Counter()
    outside, inside = Counter(), Counter()
    seen = set()

    def add(phone, timestamp, seconds=None):
        when = stamp(timestamp)
        _, start, end = snapshots.get(phone, (0, 0, 0))
        counted = inside if when is not None and start <= when < end else outside
        counted[phone] += 1
        if seconds is not None and seconds > MIN_CALL_SECONDS:
            calls[phone] += 1

    dialed = defaultdict(list)  # My Dialer's own call times, per phone.
    for kind, key, phone, timestamp, _, seconds in activity:
        if kind == 'call':
            seen.add((phone, key))
            add(phone, timestamp, seconds)
            if (when := stamp(timestamp)) is not None:
                dialed[phone].append(when)
    for row in read_rows(ROOT / 'calls.csv'):
        phone = number(row.get('phone'))
        raw = row.get('seconds') or ''
        if phone and raw.isascii() and raw.isdecimal() and (int(raw) or row.get('result') or row.get('connected') == '1'):
            when = f"{row.get('date', '')} {row.get('time', '')}"
            # A My Dialer call is also in calls.csv (its own row, or the Agent page watcher's): count it once.
            at = stamp(when)
            if at is not None and any(abs(at - t) <= 120 for t in dialed[phone]):
                continue
            add(phone, when, int(raw))
    for row in read_rows(PROFILE / 'my_dialer_calls.csv'):
        if phone := number(row.get('phone')):
            add(phone, row.get('time'))

    legacy = defaultdict(set)
    for phone, event in records:
        if event.get('type') == 'text':
            continue
        key, seconds = str(event.get('id') or ''), event.get('seconds')
        if event.get('type') == 'call' and key:
            if (phone, key) not in seen:
                seen.add((phone, key))
                add(phone, event.get('time'), seconds if type(seconds) in (int, float) else None)
            continue
        if stamp(event.get('time')) is not None:
            legacy[phone].add(event['time'])
    attempts = Counter({phone: outside[phone] + max(inside[phone], snapshots.get(phone, (0,))[0])
                        for phone in outside.keys() | inside.keys() | snapshots.keys()})
    for phone, events in legacy.items():
        if not attempts[phone]:
            attempts[phone] = len(events)
    return calls, attempts


def lead_activity():
    for row in read_rows(leads_path()):
        phone = number(row.get('phone'))
        if not phone:
            continue
        try:
            yield from ((phone, event) for event in log_events(row) if isinstance(event, dict))
        except ValueError:
            continue


def record_phone_call(phone, started, duration):
    timestamp = datetime.fromtimestamp(started).astimezone().isoformat(timespec='seconds')
    result = 'made' if duration > MIN_CALL_SECONDS else 'short'
    event = ('call', f'dialer-{started:.6f}', phone, timestamp, result, duration)
    try:
        with store() as db:
            db.execute(INSERT + ' ON CONFLICT DO NOTHING', event)
    except (OSError, sqlite3.Error):
        return sync_leads([event])
    return sync_leads([event])


def saved_text_attempts():
    for path in sorted(Path(DATA).glob('texts_*.csv'), reverse=True):
        for row in read_rows(path):
            key = row.get('message_id')
            if key and (row.get('direction') or '').lower() == 'sent':
                for raw in (row.get('phone') or '').split(';'):
                    if phone := number(raw):
                        yield ('text', key, phone, row.get('time') or '', row.get('status') or 'Unknown', 0)


def live_text_attempts():
    try:
        page = app_page()
        try:
            page.s.settimeout(8)
            rows = page.eval(TEXT_ATTEMPTS) or []
            return [('text', key, phone, when(creation_time), status, 0)
                    for key, raw, creation_time, status in rows if key and (phone := number(raw))]
        finally:
            page.s.close()
    except (Stop, OSError, RuntimeError, ValueError):
        return []  # Saved attempts still contribute when RingCentral is closed.


def read_activity():
    live = live_text_attempts()
    with store() as db:
        db.executemany(INSERT + ' ON CONFLICT DO NOTHING', saved_text_attempts())
        db.executemany(INSERT + ''' ON CONFLICT(kind, id, phone) DO UPDATE
            SET time = excluded.time, result = excluded.result''', live)
        activity = list(db.execute('SELECT * FROM activity'))
        sent = set(db.execute('SELECT id, phone FROM sent'))
    return activity, sent


def text_counts(activity, sent, records):
    statuses = {(str(event['id']), phone): str(event.get('result') or '') for phone, event in records
                if event.get('type') == 'text' and event.get('id')}
    for kind, key, phone, _, result, _ in activity:
        if kind == 'text':
            statuses[key, phone] = result
    attempts = sent | statuses.keys()
    sent = sent.copy()
    for pair, result in statuses.items():
        if result.lower() in SENT:
            sent.add(pair)
        else:
            sent.discard(pair)
    return Counter(phone for _, phone in sent), Counter(phone for _, phone in attempts)


if __name__ == '__main__':
    try:
        activity, sent = read_activity()
        warning = sync_leads(activity)
    except (OSError, sqlite3.Error):
        activity, sent, warning = [], set(), 'Could not open the local contact activity log.'
    records = list(lead_activity())
    calls, call_attempts = call_counts(activity, records)
    texts, text_attempts = text_counts(activity, sent, records)
    result = {phone: [calls[phone], texts[phone], call_attempts[phone], text_attempts[phone]]
              for phone in call_attempts.keys() | text_attempts.keys()}
    if warning:
        result['csv_error'] = warning
    print(json.dumps(result, separators=(',', ':')), flush=True)
