"""Read the open lead from RingCentral's Agent page. Read-only: clicks nothing, saves nothing.

  python rc_read_lead.py              print the lead now on screen as JSON
  python rc_read_lead.py --wait 60    wait up to 60 s for a lead to finish loading
  add --mask to hide the values
"""
import json, os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r

LEAD = r"""(() => {
 const vis = e => !!e.getClientRects().length, txt = e => e ? (e.innerText || e.textContent).replace(/\s+/g, ' ').trim() : '';
 const panels = [...document.querySelectorAll('[data-aid=call-details-id]')].filter(vis);
 if (panels.length !== 1) return null;
 const p = panels[0], fields = {};
 for (const l of p.querySelectorAll('[data-aid$="-label"]')) {
  const k = l.getAttribute('data-aid').slice(0, -6);
  const v = [...p.querySelectorAll('[data-aid$="-value"]')].find(e => e.getAttribute('data-aid') === k + '-value');
  const name = txt(l) || k; fields[name in fields ? name + ' 2' : name] = txt(v);
 }
 let t = txt(p);
 for (const [k, v] of Object.entries(fields)) {  // the company's own number is not the customer's
  const at = v && /dnis|\bani\b|caller ?id/i.test(k) ? t.lastIndexOf(v) : -1;
  if (at >= 0) t = t.slice(0, at) + t.slice(at + v.length);
 }
 const lines = document.body.innerText, pickLine = re => { const a = new Set([...lines.matchAll(re)].map(m => m[1].trim())); return a.size === 1 ? [...a][0] : ''; };
 const script = {customer: pickLine(/^[ \t]*Customer:[ \t]*(.+)$/gm), location: pickLine(/^[ \t]*Location:[ \t]*(.+)$/gm)};
 const phone = t.match(/\+?1?[ .-]?\(?\d{3}\)?[ .-]?\d{3}[ .-]?\d{4}/);
 return {name: txt(p.querySelector('[data-aid=lead-name]')), phone: phone ? phone[0].trim() : '',
         source: txt(p.querySelector('[data-aid=source-name-id]')).replace(/^Source:\s*/, ''), fields, script};
})()"""


def read_lead(page):
    c = page.cx_context()
    return page.eval(LEAD, c) if c else None


WHY = r"""(() => {
 const n = [...document.querySelectorAll('[data-aid=call-details-id]')].filter(e => e.getClientRects().length).length;
 return n === 0 ? 'the lead Details panel is not showing' : n > 1 ? n + ' lead panels are showing, so it is unclear which one to use' : '';
})()"""


def who(lead):
    """What identifies the lead; blank values count as missing."""
    f = lead['fields']
    vals = [lead['phone'], f.get('Email'), f.get('Lead ID') or f.get('lead_id')]
    vals = ['' if (v or '').strip().upper() == 'NULL' else (v or '').strip() for v in vals]
    return (lead['name'], *vals)


def usable(lead):
    """Enough to save: a phone, email or Lead ID. Anything else may be missing."""
    return bool(lead and any(who(lead)[1:]))


def why_not(page, lead):
    """Plain reason why there is no usable lead."""
    if lead: return 'the panel has no phone, email or Lead ID' if not usable(lead) else 'the lead kept changing while it was read'
    c = page.cx_context()
    if not c: return 'the RingCX frame was not found (agent session not started?)'
    return page.eval(WHY, c) or 'the panel was still loading'


def wait_for_lead(page, seconds, not_lead_id=None, partial=False):
    """Return a lead only after two matching reads in a row, so a half-loaded panel is not used.

    With partial, when time runs out, also accept an incomplete lead seen as the same customer for the last 2 s.
    """
    end, last = time.time() + seconds, None
    same, since = None, 0
    while True:
        lead = read_lead(page)
        ok = lead and lead['name'] and lead['fields'].get('Lead ID') and lead['fields']['Lead ID'] != not_lead_id
        if ok and lead == last:
            return lead
        last = lead if ok else None
        key = who(lead) if usable(lead) else None
        if key != same: same, since = key, time.time()
        if time.time() > end:
            return lead if partial and key and time.time() - since >= 2 else None
        time.sleep(0.5)


if __name__ == '__main__':
    secs = float(sys.argv[sys.argv.index('--wait') + 1]) if '--wait' in sys.argv else 3
    page = r.pick('shell')
    if not page: sys.exit('RingCentral Agent page not found.')
    lead = wait_for_lead(page, secs)
    if not lead: sys.exit('No fully loaded lead on screen.')
    out = json.dumps(lead, indent=2, ensure_ascii=False)
    if '--mask' in sys.argv:
        out = re.sub(r'(": ")([^"]*)(")', lambda m: m[1] + re.sub(r'[^\W_]', '*', m[2]) + m[3], out)
    print(out)
