"""Shared page readers for the call scripts. (The Mark No Answer button and its flow were removed.)

  SHELL  the RingCentral call bar: agent state, Hang up, the call form button, ringing
  CX     the RingCX call form: the No Answer choice and Submit (Skip Canadian leads submits No Answer with it;
         Drop voicemail adapts it for Left Voicemail)
  look() run CX, wait() poll a check
"""
import json, time

SHELL = r"""(() => {
 const q = id => [...document.querySelectorAll(`[data-aid="${id}"],[data-test-automation-id="${id}"]`)].filter(e => e.getClientRects().length);
 const off = e => !!e.disabled || e.getAttribute('aria-disabled') === 'true';
 const end = q('telephony-end-btn'), pill = q('rcx-presence-pill')[0];
 return {pill: pill ? pill.getAttribute('aria-label') || '' : '', endOn: end.length === 1 && !off(end[0]),
         endOff: end.every(off), pending: q('telephony-disposition-btn').length > 0,
         ringing: !!(q('telephony-answer-btn').length || q('telephony-ignore-btn').length)};
})()"""

# do: '' = look only, 'radio' = click No Answer, 'submit' = click Submit (only if No Answer is the one selected).
CX = r"""((act, want) => {
 const vis = e => !!e.getClientRects().length;
 const off = e => e.matches(':disabled') || !!e.closest('[disabled],[aria-disabled="true"],[inert]');
 const text = s => (s || '').replace(/\s+/g, ' ').trim().toLowerCase();
 const label = e => [e.innerText, e.getAttribute('aria-label'), e.value].map(text);
 const path = location.hash.split('?')[0];
 const all = [...document.querySelectorAll('md-radio-button')].filter(vis);
 const answers = all.filter(e => label(e).includes('no answer'));
 const radio = answers.length === 1 ? answers[0] : null;
 const group = radio?.closest('md-radio-group,[role="radiogroup"]');
 const form = radio?.closest('form');
 const isSubmit = e => e.type === 'submit' && vis(e) && label(e).includes('submit');
 let submits = form ? [...form.elements].filter(isSubmit) : [];
 if (!form && group) {
  // The disposition group and submit form can be siblings. Use their closest shared section.
  for (let section = group.parentElement; section && !section.matches('main,[role="main"],body'); section = section.parentElement) {
   const groups = [...section.querySelectorAll('md-radio-group,[role="radiogroup"]')].filter(vis);
   if (groups.length !== 1 || groups[0] !== group) break;
   submits = [...section.querySelectorAll('button,input[type="submit"]')].filter(isSubmit);
   if (submits.length) break;
  }
 }
 const submit = submits.length === 1 ? submits[0] : null;
 const choices = all.filter(e => group ? group.contains(e) : !form || form.contains(e));
 const on = choices.filter(e => e.getAttribute('aria-checked') === 'true');
 const s = {path, call: /^#\/home\/interaction\/phone\/detail\/[^/]+/.test(path), hasRadio: !!radio, radio: !!radio && !off(radio),
            submit: !!submit && !off(submit), hasSubmit: !!submit, chosen: on.length === 1 && on[0] === radio, did: false};
 if (act && s.call && path === want) {
  if (act === 'radio' && s.radio && !s.chosen) {
   (radio.querySelector('.md-container, .md-label') || radio).click(); s.did = true;
  }
  if (act === 'submit' && s.chosen && s.submit) { submit.click(); s.did = true; }
 }
 return s;
})(%s)"""


def look(p, c, act='', want=''):
    return p.eval(CX % f'{json.dumps(act)}, {json.dumps(want)}', c)


def wait(check, seconds):
    end = time.monotonic() + seconds
    while True:
        result = check()
        if result:
            return result
        remaining = end - time.monotonic()
        if remaining <= 0:
            return None
        time.sleep(min(0.025, remaining))
