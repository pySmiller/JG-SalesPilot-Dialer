"""Skip Canadian leads in the Agent dialer: when the lead being dialed has a Canadian address, end the call at once
(force hang up), submit No Answer and let dialing go on to the next lead. Sends no text and no email.

  python rc_skip_canada.py          check only: says whether the lead on screen looks Canadian
  python rc_skip_canada.py --live   watch and skip until Ctrl+C

RC Menu does the same in its one background watcher (ui/watcher.py) while Settings > "Skip Canadian leads" is on.
"""
import os, re, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
from rc_no_answer import SHELL, look, wait
from rc_read_lead import LEAD

PROVINCES = {'AB', 'BC', 'MB', 'NB', 'NL', 'NS', 'NT', 'NU', 'ON', 'PE', 'QC', 'SK', 'YT',
             'ALBERTA', 'BRITISH COLUMBIA', 'MANITOBA', 'NEW BRUNSWICK', 'NEWFOUNDLAND AND LABRADOR', 'NEWFOUNDLAND',
             'NOVA SCOTIA', 'NORTHWEST TERRITORIES', 'NUNAVUT', 'ONTARIO', 'PRINCE EDWARD ISLAND', 'QUEBEC', 'QUÉBEC',
             'SASKATCHEWAN', 'YUKON'}
POSTAL = re.compile(r'\b[ABCEGHJ-NPRSTVXY]\d[ABCEGHJ-NPR-TV-Z] ?\d[ABCEGHJ-NPR-TV-Z]\d\b', re.IGNORECASE)


def canadian(lead):
    """Why this lead's address is Canadian ('province ON', 'postal code', 'country'), or '' if it is not."""
    if not lead: return ''
    fields = {k.lower(): (v or '').strip() for k, v in (lead.get('fields') or {}).items()}
    for key, value in fields.items():
        if re.match(r'(state|province)( \d+)?$', key) and value.upper().replace('.', '') in PROVINCES:
            return f'province {value}'
        if re.match(r'country( \d+)?$', key) and re.search(r'\bcanada\b|^ca$|^can$', value, re.IGNORECASE):
            return 'country'
        if re.match(r'(zip|postal|postal code|zip code)( \d+)?$', key) and POSTAL.fullmatch(value.replace('  ', ' ')):
            return 'postal code'
    location = ((lead.get('script') or {}).get('location') or '').strip()
    if POSTAL.search(location): return 'script location'
    if ',' in location:
        # "City, Province" or "City, Province Code": drop a trailing ZIP/postal code, then compare what is left.
        place = re.sub(r'\s+(\d{5}(-\d{4})?|[A-Za-z]\d[A-Za-z] ?\d[A-Za-z]\d)$', '', location.rsplit(',', 1)[1].strip())
        if place.upper().replace('.', '') in PROVINCES: return 'script location'
    return ''


def key_of(lead):
    return (lead.get('name') or '', lead.get('phone') or '', (lead.get('fields') or {}).get('Lead ID') or '') if lead else None


def no_answer(p, c):
    """On the ended call's form: choose No Answer, Submit, wait for it to close. Returns '' or why it stopped."""
    if not wait(lambda: look(p, c)['hasRadio'], 10): return 'the No Answer choice did not appear'
    want = look(p, c)['path']
    if not wait(lambda: (lambda s: s['chosen'] or s['did'])(look(p, c, 'radio', want)), 5): return 'No Answer could not be chosen'
    if not wait(lambda: look(p, c)['chosen'], 3): return 'No Answer did not become selected'
    if not wait(lambda: look(p, c)['submit'], 3): return 'Submit is not available'
    if not look(p, c, 'submit', want)['did']: return 'Submit could not be clicked'
    if not wait(lambda: look(p, c)['path'] != want and not p.eval(SHELL)['pending'], 10): return 'the form did not close after Submit'
    return ''


def on_call(p, c):
    shell = p.eval(SHELL)
    return look(p, c)['call'] or shell['endOn'] or shell['ringing'] or any(w in shell['pill'] for w in ('TRANSITION', 'ENGAGED'))


def skip(p, c, why, report):
    """End this Canadian lead's call, submit No Answer and make sure dialing goes on."""
    import rc_force_hangup as hangup
    from rc_drop_voicemail import start_dialing_again
    report(f'Canadian lead ({why}): ending the call')
    try:
        how = hangup.drop(p)
    except SystemExit as stop:
        return report(f'Canadian lead: could not end the call. {stop}')
    # A call canceled while ringing opens no form, and the dialer goes on by itself. Never touch the next lead's form.
    if not wait(lambda: p.eval(SHELL)['pending'], 1):
        return report(f'Canadian lead skipped: call ended ({how}), no form to submit, dialing goes on.')
    problem = no_answer(p, c)
    if problem: return report(f'Canadian lead: call ended, but {problem}. Check RingCentral.')
    try:
        start_dialing_again(p)
    except SystemExit as stop:
        return report(f'Canadian lead skipped (No Answer), but {stop}')
    report(f'Canadian lead skipped: call ended ({how}), No Answer submitted, dialing goes on.')


class Skipper:
    """Skips each Canadian lead once, as soon as its call starts. check() is given each read of the lead."""
    def __init__(self, report=print):
        self.handled, self.report = set(), report

    def check(self, page, c, lead):
        why, key = canadian(lead), key_of(lead)
        if why and key not in self.handled and on_call(page, c):
            self.handled.add(key)
            skip(page, c, why, self.report)


def watch(should_stop=lambda: False, report=print, pause=0.3):
    """For the command line (--live): until should_stop(), skip each Canadian lead. RC Menu uses ui/watcher.py."""
    skipper, page, c = Skipper(report), None, None
    report('Watching for Canadian leads.')
    while not should_stop():
        try:
            if r.PORT is None: page = None  # Settings changed or Reload: connect again.
            if page is None:
                page = r.pick('shell')
                c = page and page.cx_context()
                if not c: page = None; time.sleep(2); continue
            skipper.check(page, c, page.eval(LEAD, c))
            time.sleep(pause)
        except (OSError, RuntimeError, KeyError, TypeError):
            page = None  # Lost contact or the page changed; connect again.
            time.sleep(2)
    report('Stopped watching for Canadian leads.')


def main():
    if '--live' in sys.argv:
        try: watch()
        except KeyboardInterrupt: pass
        return
    p = r.pick('shell')
    c = p and p.cx_context()
    if not c: sys.exit('RingCentral Agent page not found.')
    why = canadian(p.eval(LEAD, c))
    print(f'The lead on screen looks Canadian ({why}).' if why else 'The lead on screen does not look Canadian.')


if __name__ == '__main__':
    main()
