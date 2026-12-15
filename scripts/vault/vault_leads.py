r"""JG-ActPilot's customer list, from Vault only: saves your Vault leads to %LOCALAPPDATA%\RC Menu\vault_leads.csv
(the same 21 columns as leads.csv, so JG-ActPilot's Customer search reads it as it would leads.csv).

  python vault_leads.py

Needs Vault open in Edge with debugging on port 9230 (vault_connect.py). Reloads the Leads & Customers page once.
When the page asks Vault's API for your leads, the request is widened to all of yours (no filters, up to LIMIT) and
the answer is saved. The page signs that request itself; this script never sees or handles a sign-in token.
Then runs vault_rows.py (beside this script) to put back 10000 Rows per page and the columns.
Prints one line per step; the last starts with "Customers:" when it worked.
"""
import base64, csv, io, json, os, subprocess, sys, time
from urllib.parse import parse_qs, urlencode, urlsplit

ROWS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'vault_rows.py')  # Beside this script.
sys.path.insert(0, os.path.dirname(ROWS))
import vault_rows as v  # Its Tab and vault_page: the debug connection to the Vault tab.

OUT = os.path.join(os.environ.get('LOCALAPPDATA') or os.path.expanduser(r'~\AppData\Local'), 'RC Menu', 'vault_leads.csv')
API = 'https://api.torosteel.com/dashboard/leads'
LIMIT = 10000
HEADER = ['uid', 'first', 'last', 'city', 'state', 'phone', 'email', 'flipkey', 'ext', 'hist', 'zip', 'dates', 'status',
          'notes', 'last_updated', 'source_file', 'sms_step', 'quotes', 'objection', 'call_log', 'callback_date']
NO_WINDOW = 0x08000000


def say(text):
    print(text, flush=True)


def value(x):
    """Vault sends most fields as {"String": ..., "Valid": true}; plain values pass through."""
    if isinstance(x, dict):
        if not x.get('Valid', True): return ''
        x = next((x[k] for k in ('String', 'Int64', 'Float64', 'Time') if k in x), '')
    return '' if x is None else str(x).strip()


def phone(text):
    d = ''.join(c for c in text if c.isdigit())
    if len(d) == 11 and d[0] == '1': d = d[1:]
    return f'({d[:3]}) {d[3:6]}-{d[6:]}' if len(d) == 10 else text


def row(lead):
    address = value(lead.get('address'))
    return {**{h: '' for h in HEADER},
            'uid': f'vault|{value(lead.get("lead_id"))}', 'first': value(lead.get('first_name')), 'last': value(lead.get('last_name')),
            'city': value(lead.get('city')), 'state': value(lead.get('state_or_province')),
            'phone': phone(value(lead.get('phone_number')) or value(lead.get('cell_number'))), 'email': value(lead.get('email')),
            'zip': value(lead.get('postal_code')), 'status': 'none', 'notes': f'Address: {address}' if address else '',
            'source_file': 'Vault', 'sms_step': '0', 'quotes': '[]', 'call_log': '[]'}


def save(leads):
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    buf = io.StringIO()
    w = csv.DictWriter(buf, fieldnames=HEADER, lineterminator='\r\n')
    w.writeheader()
    w.writerows(row(x) for x in leads if isinstance(x, dict))
    tmp = OUT + '.tmp'
    with open(tmp, 'w', encoding='utf-8-sig', newline='') as f: f.write(buf.getvalue())
    os.replace(tmp, OUT)


def widened(url, post):
    """The same request for all of my leads: only my employee_id, offset 0, LIMIT rows."""
    q = parse_qs(urlsplit(url).query)
    emp = (q.get('employee_id') or [''])[0]
    if not emp and post:
        try: emp = str(json.loads(post).get('employee_id') or '')
        except ValueError: emp = ''
    if not emp: return None
    return f'{API}?{urlencode({"limit": LIMIT, "offset": 0, "employee_id": emp})}'


def call(tab, name, params):
    """Tab.call with the settings as a dict (Fetch.continueRequest has its own "method" setting)."""
    tab.p.n += 1
    want = tab.p.n
    tab.p._send(1, json.dumps({'id': want, 'method': name, 'params': params}).encode())
    while True:
        m = json.loads(tab.p._recv())
        if m.get('id') == want:
            if 'error' in m: raise RuntimeError(m['error'])
            return m['result']
        if 'method' in m: tab.events.append(m)


def capture(page):
    """Reloads Leads & Customers, widens its first leads request, returns the leads Vault sent back."""
    tab = v.Tab(page)
    pat = 'https://api.torosteel.com/dashboard/leads*'
    tab.call('Fetch.enable', patterns=[{'urlPattern': pat, 'requestStage': 'Request'}, {'urlPattern': pat, 'requestStage': 'Response'}])
    mine = None
    try:
        tab.send('Page.navigate', url=v.LEADS_URL)
        end = time.monotonic() + 40
        while time.monotonic() < end:
            e = tab.event('Fetch.requestPaused', max(1, end - time.monotonic()))
            if not e: break
            p = e['params']; rid = p['requestId']; req = p['request']
            if 'responseStatusCode' not in p:  # Request stage.
                if mine is None and req['method'] in ('GET', 'POST') and urlsplit(req['url']).path.rstrip('/') in ('/dashboard/leads', '/dashboard/leads/search'):
                    url = widened(req['url'], req.get('postData'))
                    if url:
                        mine = rid
                        params = {'requestId': rid, 'url': url, 'method': 'GET'}
                        if req['method'] == 'POST': params['postData'] = ''
                        call(tab, 'Fetch.continueRequest', params)
                        continue
                tab.call('Fetch.continueRequest', requestId=rid)
                continue
            if rid != mine:  # Response stage of anything else.
                tab.call('Fetch.continueRequest', requestId=rid)
                continue
            status = p.get('responseStatusCode')
            body = tab.call('Fetch.getResponseBody', requestId=rid)
            tab.call('Fetch.continueRequest', requestId=rid)
            if status != 200: sys.exit(f'Vault answered {status} for the leads list. Nothing was saved.')
            text = base64.b64decode(body['body']).decode('utf-8') if body.get('base64Encoded') else body['body']
            data = json.loads(text)
            if isinstance(data, dict): data = next((data[k] for k in ('data', 'leads', 'results', 'rows') if isinstance(data.get(k), list)), None)
            if not isinstance(data, list): sys.exit('Vault sent the leads list in an unexpected shape. Nothing was saved.')
            return data
    finally:
        try: tab.call('Fetch.disable')
        except (RuntimeError, OSError): pass
    sys.exit('The Leads page did not ask Vault for leads (signed out?). Nothing was saved.')


def main():
    say('Loading customers from Vault...')
    page = v.vault_page(20)
    page.s.settimeout(60)
    leads = capture(page)
    save(leads)
    if len(leads) >= LIMIT: say(f'Note: Vault sent the most it would ({LIMIT}); there may be more.')
    if os.path.exists(ROWS):  # Put back 10000 Rows per page and the columns (the reload undid them).
        args = [sys.executable, '-u', ROWS, '--rows', '10000', '--columns', 'Postal code,Address,Country']
        if '--headless' in sys.argv: args.append('--headless')
        subprocess.run(args, capture_output=True, text=True, creationflags=NO_WINDOW)
    say(f'Customers: {len(leads)} from Vault.')


if __name__ == '__main__':
    main()
