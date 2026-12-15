"""Save the texts RingCentral keeps on this PC to a CSV in ..\\data. Read only; clicks and sends nothing.

  python rc_export_texts.py

These are recent or loaded texts, not the full history. The file holds customers' messages, so keep it private.
"""
import csv, os, sys, time
from datetime import datetime, timezone
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rc_add_lead import fmt_phone
from rc_open_text import Stop, app_page

DATA = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'data')
COLUMNS = ['time', 'direction', 'phone', 'name', 'my_number', 'text', 'read', 'status', 'attachments', 'conversation', 'message_id']
SMS_ROWS = r"""
 const db = await new Promise((ok, no) => { const r = indexedDB.open('SMS'); r.onsuccess = () => ok(r.result); r.onerror = () => no(r.error);
  r.onupgradeneeded = () => { r.transaction.abort(); no(new Error('no SMS database')); }; });
 try {
  const rows = await new Promise((ok, no) => { const q = db.transaction('sms', 'readonly').objectStore('sms').getAll(); q.onsuccess = () => ok(q.result); q.onerror = () => no(q.error); });
%s
 } finally { db.close(); }
"""
READ = '(async () => {' + (SMS_ROWS % r"""
  const who = x => (Array.isArray(x) ? x : x ? [x] : []).map(p => ({phone: p.phoneNumber || p.extensionNumber || '', name: p.name || ''}));
  return rows.map(m => ({id: String(m.id || ''), time: m.creationTime, direction: m.direction, from: who(m.from), to: who(m.to), text: m.subject || '', read: m.readStatus,
   status: m.messageStatus, attachments: (m.attachments || []).filter(a => a.type !== 'Text').length, conversation: String(m.conversationId || m.__groupId || '')}));
""") + '})()'


def when(value):
    try:
        stamp = datetime.fromtimestamp(value / 1000, timezone.utc) if isinstance(value, (int, float)) else datetime.fromisoformat(str(value).replace('Z', '+00:00'))
        return stamp.astimezone().strftime('%Y-%m-%d %H:%M:%S')
    except (ValueError, OSError, OverflowError):
        return str(value or '')


def safe(text):
    """Excel would run a text that starts like a formula."""
    return "'" + text if text[:1] in ('=', '+', '-', '@', '\t', '\r') else text


def to_row(m):
    out = m['direction'] == 'Outbound'
    them, me = (m['to'], m['from']) if out else (m['from'], m['to'])
    return dict(time=when(m['time']), direction='sent' if out else 'received', phone='; '.join(fmt_phone(p['phone']) for p in them),
                name=safe('; '.join(p['name'] for p in them if p['name'])), my_number='; '.join(fmt_phone(p['phone']) for p in me), text=safe(m['text']),
                read=m['read'] or '', status=m['status'] or '', attachments=m['attachments'], conversation=m['conversation'], message_id=m['id'])


def main():
    try:
        page = app_page()
        page.s.settimeout(60)
        rows = sorted((to_row(m) for m in page.eval(READ)), key=lambda x: (x['time'], x['message_id']))
    except Stop as stop:
        sys.exit(f'Stopped: {stop}')
    except (OSError, RuntimeError, ValueError, TypeError) as error:
        sys.exit(f'Stopped: the texts could not be read ({type(error).__name__}). Is RingCentral open with the debug port on?')
    os.makedirs(DATA, exist_ok=True)
    path = os.path.join(DATA, time.strftime('texts_%Y-%m-%d_%H%M%S.csv'))
    with open(path, 'x', encoding='utf-8-sig', newline='') as file:
        writer = csv.DictWriter(file, fieldnames=COLUMNS)
        writer.writeheader()
        writer.writerows(rows)
    print(f'Saved {len(rows)} texts to {path}')


if __name__ == '__main__':
    main()
