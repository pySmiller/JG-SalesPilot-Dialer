"""My Dialer's Text drop: send one text template from data/text_templates to one lead in RingCentral.

  python rc_dialer_text.py --live      then on standard input: the 10-digit number, the lead's full name, the template file
  python rc_dialer_text.py --live --test-customer   the same, but to the test customer in data/test_live_customer.json
                                                    (the number and name on standard input are ignored)

[Name] in the template becomes the lead's first name (left out when it is only an initial). Opens the Text page,
starts a new text to the number with the message and sends it. With Settings > Safe mode on it is written, NOT sent.
Prints TEXT_SENT once the text has really been sent. Never sends a picture and never adds a contact.
"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
import rc_open_text as text
from rc_drop_voicemail import greeting_name, proper, test_customer

TEMPLATES = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'data', 'text_templates')


def message_for(path, full_name):
    """The template with [Name] filled in. Stops if it is not a readable template in data/text_templates."""
    if os.path.normcase(os.path.dirname(os.path.abspath(path))) != os.path.normcase(TEMPLATES):
        text.stop('the template is not in data/text_templates. Nothing was sent.')
    try:
        with open(path, encoding='utf-8-sig') as f: body = f.read().strip()
    except OSError:
        text.stop('the template could not be read. Nothing was sent.')
    if not body: text.stop('the template is empty. Nothing was sent.')
    name = (full_name or '').strip()
    first = proper(name.split()[0]) if name and name.upper() != 'NULL' else ''
    greet = greeting_name(first)
    return body.replace('[Name]', greet) if greet else body.replace(' [Name]', '').replace('[Name]', '')


def main():
    if '--live' not in sys.argv: sys.exit('Nothing done. Add --live to control RingCentral.')
    number = re.sub(r'\D', '', sys.stdin.readline())
    full_name = sys.stdin.readline().strip()
    template = sys.stdin.readline().strip()
    if '--test-customer' in sys.argv:
        number, first, last, _ = test_customer()
        full_name = f'{first} {last}'.strip()
        print(f'Test customer: {full_name or "(no name)"}, number ending {number[-4:]}', flush=True)
    if len(number) == 11 and number[0] == '1': number = number[1:]
    text.say('--- dialer text' + (' (test customer)' if '--test-customer' in sys.argv else ''))
    if not re.fullmatch(r'[2-9][0-9]{9}', number, re.ASCII): text.stop('the lead has no valid 10-digit number. Nothing was sent.')
    message = message_for(template, full_name)
    try:
        page = text.app_page()
        try: page.call('Page.bringToFront')  # The RingCentral tab, when it runs in Edge.
        except RuntimeError: pass
        text.text_page(page)
        if r.safe_mode():
            name = text.open_text(page, number)
            text.write_message(page, number, name, message)
            text.say(r.SAFE + 'Text written, NOT sent.')
            return
        name = text.open_text(page, number, message=message)
        if text.place_message(page, number, name, message) != 'sent':
            text.send_message(page, number, name, message)
        print('TEXT_SENT', flush=True)
        text.say('Done. Text sent.')
    except text.Stop as problem:
        text.stop(str(problem))
    except (OSError, RuntimeError, ValueError) as error:
        text.stop(f'RingCentral could not be reached ({type(error).__name__}). Is it open with the debug port on?')


if __name__ == '__main__':
    main()
