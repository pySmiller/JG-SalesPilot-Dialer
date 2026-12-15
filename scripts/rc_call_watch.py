"""Live call status from RingCentral's debug port, for test calls. Only watches; clicks and changes nothing.

Prints one line each time something changes:
  STATUS  the call state worked out from RingCX: NO CALL, DIALING, RINGING (incoming), CONNECTED, WRAP-UP
  EVENT   each call message RingCX's server sends (early call ID, new call, add/drop session, end call, ...)
  SIP     the first line of each phone-line (SIP) message, if the softphone runs in this page
  AUDIO   the other side's sound: when it starts and stops, and how long each stretch lasted
  GUESS   after the call connects: one long stretch of talking reads as a voicemail greeting, a short
          "hello?" then quiet reads as a person (a guess from the audio, not something RingCX says)
Phone numbers, names and addresses are hidden. Every line also goes to logs\\call_watch_<date>.txt.

  python rc_call_watch.py          watch (Ctrl+C to stop)
"""
import json, os, re, socket, sys, threading, time
from datetime import datetime

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rc_debug as r
from rc_no_answer import SHELL

LOGS = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'logs')
LOCK = threading.Lock()
LOG = None

SOUND = 0.012        # Far-end level (0..1) that counts as sound rather than line noise.
QUIET_GAP = 0.6      # Seconds of quiet before a stretch of sound counts as over.
VOICEMAIL_TALK = 4.0 # One unbroken stretch this long right after connecting reads as a greeting.
PERSON_TALK = 2.5    # A first stretch shorter than this, then quiet, reads as a person.


def out(kind, text):
    line = f"{datetime.now().strftime('%H:%M:%S.%f')[:-4]}  {kind:<6} {text}"
    with LOCK:
        print(line, flush=True)
        if LOG:
            try:
                LOG.write(line + '\n'); LOG.flush()
            except OSError: pass


# ---- Hiding customer details ----
SECRET_KEY = re.compile(r'ani|dnis|phone|name|email|addr|city|zip|postal|state_code|number|dest|first|last|caller|'
                        r'lead_pass|extern|contact|note|comment|aux|custom|xml|script', re.I)
ID_KEY = re.compile(r'uii|(^|_|@)id$|_id|time|duration|count|stamp', re.I)
DIGITS = re.compile(r'\+?\d[\d\-\s().]{5,}\d')


def flat(v):
    """RingCX sends XML as JSON: {"#text": "x"} becomes "x"."""
    if isinstance(v, dict):
        if set(v) == {'#text'}: return v['#text']
        return {k: flat(x) for k, x in v.items()}
    if isinstance(v, list): return [flat(x) for x in v]
    return v


def hide(v, key=''):
    if isinstance(v, dict): return {k: hide(x, k) for k, x in v.items()}
    if isinstance(v, list): return [hide(x, key) for x in v]
    if v in (None, '', {}): return v
    k = key.lstrip('@')
    if SECRET_KEY.search(k) and not ID_KEY.search(k): return '<hidden>'
    if isinstance(v, str) and not ID_KEY.search(k): return DIGITS.sub('<number>', v)
    return v


def short(d, limit=600):
    parts = []
    for k, v in d.items():
        if k in ('@type', '@message_id', 'account_id', 'agent_id', '@response_to', '@destination'): continue
        if v in (None, '', {}, []): continue
        parts.append(f"{k.lstrip('@')}={json.dumps(v, ensure_ascii=False) if isinstance(v, (dict, list)) else v}")
    s = ', '.join(parts)
    return s if len(s) <= limit else s[:limit] + ' ...'


NOISE_TYPES = {'PING', 'PONG', 'STATS', 'AGENTDAILY', 'CAMPAIGN', 'GATE', 'QUEUE', 'AGENT', 'CHATQUEUE', 'SUPERVISOR'}


class Line:
    """Phone-line state from SIP (RingEX calls from the dialpad) and from RingCentral's presence / call-session
    messages. Updated by the event thread, read by the main loop."""
    def __init__(self):
        self.sip = 'NO CALL'      # from SIP
        self.tele = ''            # telephonyStatus / party status from presence or call-session messages
        self.changed = time.monotonic()

    def set_sip(self, v):
        if v != self.sip: self.sip, self.changed = v, time.monotonic()

    def set_tele(self, v):
        if v and v != self.tele: self.tele, self.changed = v, time.monotonic()


LINE = Line()


def sip_text(s):
    s = re.sub(r'sip:[^@\s;>]+@', 'sip:<user>@', s)
    return re.sub(r'\b\d{1,3}(\.\d{1,3}){3}\b', '<ip>', s)


def sip(t, sent):
    first = t.split('\r\n', 1)[0].split('\n', 1)[0]
    cseq = re.search(r'^CSeq:\s*\d+\s+(\w+)', t, re.M | re.I)
    method = cseq.group(1).upper() if cseq else first.split(' ', 1)[0]
    if method == 'OPTIONS': return
    reason = re.search(r'^Reason:\s*(.+)$', t, re.M | re.I)
    if first.startswith('SIP/2.0'):
        code = first.split(' ', 2)[1] if len(first.split(' ')) > 1 else ''
        text = f"{first[8:]}  (answer to {method})"
        if method == 'INVITE':
            if code == '180': LINE.set_sip('RINGING at the customer (SIP 180)')
            elif code == '183': LINE.set_sip('RINGING / early audio (SIP 183)')
            elif code == '200': LINE.set_sip('LINE OPEN (SIP 200 OK: RingCentral took the call; the customer may still be ringing)')
            elif code[:1] in '3456' and code not in ('401', '407'): LINE.set_sip('NO CALL')
    else:
        text = sip_text(first).replace(' SIP/2.0', '')
        if method == 'INVITE' and sent and LINE.sip == 'NO CALL': LINE.set_sip('DIALING (SIP INVITE sent)')
        if method == 'INVITE' and not sent: LINE.set_sip('RINGING (incoming call, SIP INVITE)')
        if method in ('BYE', 'CANCEL'): LINE.set_sip('NO CALL'); LINE.tele = ''
    out('SIP', ('sent ' if sent else 'got  ') + text + (f'  [{reason.group(1)[:80]}]' if reason else ''))


def tele(m):
    """RingCentral presence / telephony-session messages: [{type: ServerNotification...}, {event, body}]."""
    items = m if isinstance(m, list) else [m]
    for it in items:
        if not isinstance(it, dict) or 'event' not in it or not isinstance(it.get('body'), dict): continue
        ev, body = it['event'], it['body']
        if 'presence' in ev:
            calls = body.get('activeCalls') or []
            st = body.get('telephonyStatus') or ''
            each = '; '.join(f"{c.get('direction', '?')} {c.get('telephonyStatus', '?')}"
                             + (f" ({c.get('terminationType')})" if c.get('terminationType') else '') for c in calls)
            out('TELE', f"presence: telephonyStatus={st or '-'}" + (f", calls: {each}" if each else ''))
            LINE.set_tele(st)
        elif 'telephony' in ev:
            parties = body.get('parties') or []
            each = '; '.join(f"{p.get('direction', '?')} {((p.get('status') or {}).get('code')) or '?'}"
                             + (f" reason={(p.get('status') or {}).get('reason')}" if (p.get('status') or {}).get('reason') else '')
                             + (f" missedCall={p['missedCall']}" if 'missedCall' in p else '') for p in parties)
            out('TELE', f"call session: {each or short(hide(body), 300)}")
            codes = [((p.get('status') or {}).get('code')) for p in parties]
            if codes: LINE.set_tele(codes[-1])
        else:
            continue


def frame(payload, sent):
    """One websocket message. Prints RingCX call messages, SIP lines and presence; skips everything else."""
    t = payload.lstrip()
    if t.startswith(('SIP/2.0', 'INVITE ', 'ACK ', 'BYE ', 'CANCEL ', 'OPTIONS ', 'INFO ', 'UPDATE ', 'PRACK ', 'NOTIFY ', 'REFER ')):
        sip(t, sent)
        return
    if t.startswith('[') and '"event"' in t and ('presence' in t or 'telephony' in t):
        try: tele(json.loads(t))
        except ValueError: pass
        return
    if not t.startswith('{'): return
    try: m = json.loads(t)
    except ValueError: return
    if isinstance(m, dict) and 'event' in m and ('presence' in str(m['event']) or 'telephony' in str(m['event'])):
        tele(m); return
    if not isinstance(m, dict) or len(m) != 1: return
    (top, body), = m.items()
    if top not in ('ui_notification', 'ui_response', 'ui_request', 'instruction', 'ui_stats', 'dialer_notification'): return
    if not isinstance(body, dict): return
    kind = str(body.get('@type', ''))
    if kind.upper() in NOISE_TYPES or top == 'ui_stats': return
    if sent and kind.upper() in ('STATS',): return
    out('EVENT', f"{'sent ' if sent else ''}{top} {kind}: {short(hide(flat(body)))}")


def listen(page, stop):
    """Second connection to the page: every websocket message RingCentral sends or receives."""
    page.call('Network.enable')
    page.s.settimeout(1)
    while not stop.is_set():
        try: msg = json.loads(page._recv())
        except socket.timeout: continue
        except Exception as e:
            out('ERROR', f'event connection lost: {e}'); stop.set(); return
        method = msg.get('method', '')
        if method in ('Network.webSocketFrameReceived', 'Network.webSocketFrameSent'):
            resp = msg['params'].get('response') or {}
            if resp.get('opcode', 1) == 1:
                try: frame(resp.get('payloadData', ''), method.endswith('Sent'))
                except Exception as e: out('ERROR', f'could not read a message: {e}')
        elif method == 'Network.webSocketCreated':
            u = msg['params'].get('url', '')
            out('INFO', 'new websocket: ' + re.sub(r'\?.*', '', u)[:100])


# ---- Call state ----
STATE = r"""(() => {
 let inj = null;
 for (const e of [document.body, document.documentElement, document.querySelector('.ng-scope')]) { try { inj = inj || (e && angular.element(e).injector()); } catch (x) {} }
 if (!inj || !inj.has('CallSvc') || !inj.has('AgentSvc')) return {error: 'RingCX call service not found (is the Agent page open?)'};
 const Call = inj.get('CallSvc'), Agent = inj.get('AgentSvc'), cur = Call.currentCall || {};
 const O = inj.has('OutboundSvc') ? inj.get('OutboundSvc') : {};
 return {agent: (Agent.currentAgentState && Agent.currentAgentState.baseState) || '', onCall: !!Call.onCall,
         early: !!cur.earlyUii, uii: !!cur.uii, callState: String(cur.callState || ''), callType: String(cur.callType || ''),
         pendingDisp: !!cur.pendingDisp, pendingOutdial: !!Agent.pendingOutdial, previewDial: !!O.pendingPreviewDial,
         sessions: Array.isArray(cur.sessions) ? cur.sessions.length : (cur.sessions ? Object.keys(cur.sessions).length : 0)};
})()"""


def status(s, shell):
    pill = shell.get('pill', '')
    if shell.get('ringing'): return 'RINGING (incoming call, Answer showing)'
    if s.get('onCall') and s.get('uii') or 'ENGAGED' in pill or shell.get('endOn'): return 'CONNECTED (call picked up: person or voicemail)'
    if s.get('early') or s.get('pendingOutdial') or s.get('previewDial') or s.get('agent') == 'TRANSITION' or 'TRANSITION' in pill:
        return 'DIALING / RINGING at the customer (not picked up yet)'
    if s.get('pendingDisp') or shell.get('pending'): return 'WRAP-UP (call over, call form open)'
    return 'NO CALL'


TELE_RINGING = ('Ringing', 'Proceeding', 'Setup')
TELE_CONNECTED = ('CallConnected', 'Answered')
TELE_ENDED = ('NoCall', 'Disconnected', 'Gone', '')


def combined(rcx):
    """One status from RingCX (dialer), presence / call sessions and SIP, the most telling first."""
    if rcx and not rcx.startswith(('NO CALL', 'WRAP')): return rcx
    t = LINE.tele
    if t in TELE_CONNECTED: return f'CONNECTED (RingCentral says {t}: person or voicemail picked up)'
    if t == 'VoiceMail': return 'VOICEMAIL (RingCentral says VoiceMail)'
    if t in ('OnHold', 'Hold'): return f'ON HOLD (RingCentral says {t})'
    if t in TELE_RINGING: return f'RINGING at the customer (RingCentral says {t})'
    if t not in TELE_ENDED: return f'IN CALL (RingCentral says {t})'
    if LINE.sip != 'NO CALL': return LINE.sip
    return rcx or 'NO CALL'


def detail(s, shell):
    return (f"agent {s.get('agent') or '?'}, onCall {s.get('onCall')}, early id {s.get('early')}, call id {s.get('uii')}, "
            f"callState {s.get('callState') or '-'}, callType {s.get('callType') or '-'}, sessions {s.get('sessions')}, "
            f"pill {shell.get('pill') or '-'}, hang up {'on' if shell.get('endOn') else 'off'}, form {shell.get('pending')}")


# ---- Audio levels from the page's WebRTC calls (none if the phone audio runs outside this page) ----
FIND_PCS = 'RTCPeerConnection.prototype'
LEVELS = r"""async function() {
 const out = [];
 for (const pc of this) {
  if (pc.connectionState === 'closed') continue;
  let inE = null, inD = null, outE = null, outD = null;
  (await pc.getStats()).forEach(x => {
   if (x.kind !== 'audio' && x.mediaType !== 'audio') return;
   if (x.type === 'inbound-rtp' && x.totalAudioEnergy !== undefined) { inE = (inE || 0) + x.totalAudioEnergy; inD = (inD || 0) + x.totalSamplesDuration; }
   if (x.type === 'media-source' && x.totalAudioEnergy !== undefined) { outE = (outE || 0) + x.totalAudioEnergy; outD = (outD || 0) + x.totalSamplesDuration; }
  });
  out.push({inE, inD, outE, outD, state: pc.connectionState});
 }
 return out;
}"""


class Audio:
    """Turns WebRTC energy counters into 'sound started / stopped' lines for one side of the call."""
    def __init__(self, who):
        self.who, self.last, self.on, self.since, self.quiet_since = who, None, False, None, None
        self.level = None
        self.stretches = []  # (start, length) of finished stretches of sound, since the call connected

    def feed(self, energy, dur, now):
        if energy is None or dur is None: return
        if self.last is None or dur < self.last[1]: self.last = (energy, dur); return
        de, dd = energy - self.last[0], dur - self.last[1]
        self.last = (energy, dur)
        if dd <= 0.05: return
        level = self.level = (de / dd) ** 0.5
        if level >= SOUND:
            self.quiet_since = None
            if not self.on:
                self.on, self.since = True, now
                out('AUDIO', f'{self.who}: sound started (level {level:.3f})')
        elif self.on:
            self.quiet_since = self.quiet_since or now
            if now - self.quiet_since >= QUIET_GAP:
                length = self.quiet_since - self.since
                self.stretches.append((self.since, length))
                self.on = False
                out('AUDIO', f'{self.who}: quiet again after {length:.1f} s of sound')

    def talking_for(self, now):
        return now - self.since if self.on else 0.0


def main():
    global LOG
    os.makedirs(LOGS, exist_ok=True)
    LOG = open(os.path.join(LOGS, f"call_watch_{datetime.now():%Y-%m-%d}.txt"), 'a', encoding='utf-8')
    out('INFO', 'Call watcher started. Only watches; changes nothing. Ctrl+C to stop.')
    while True:
        try: run()
        except KeyboardInterrupt: raise
        except r.NotFound as e: out('WAIT', f'{e}. Trying again in 5 s.')
        except Exception as e: out('ERROR', f'{type(e).__name__}: {e}. Reconnecting in 5 s.')
        r.forget_port()
        time.sleep(5)


def run():
    poll = r.pick_ringcentral()
    if not poll: raise r.NotFound('RingCentral page not found on the debug port')
    targets = [t for t in r.targets() if r.is_ringcentral_page(t)]
    targets.sort(key=lambda t: not r.is_agent(t))
    events = r.Page(targets[0]['webSocketDebuggerUrl'])
    out('INFO', f'Connected: {r.status_detail()}, page {targets[0]["url"][:60]}')
    stop_ev = threading.Event()
    threading.Thread(target=listen, args=(events, stop_ev), daemon=True).start()

    cx = r.cx_main_context(poll)
    contexts = [None] + ([cx] if cx else [])
    out('INFO', 'RingCX Agent page found: watching dialer calls and phone calls.' if cx else
        'RingCX Agent page not open here: watching RingCentral phone (dialpad) calls through SIP and presence.')
    last_status = last_detail = None
    pcs, next_find, audio_note, next_cx, next_level = [], 0.0, False, 0.0, 0.0
    far, near = Audio('THEM'), Audio('YOU')
    connected_at, guessed = None, False
    try:
        while not stop_ev.is_set():
            now = time.monotonic()
            if not cx and now >= next_cx:
                cx, next_cx = r.cx_main_context(poll), now + 5
                contexts = [None] + ([cx] if cx else [])
                if cx: out('INFO', 'RingCX Agent page appeared: watching dialer calls too.')
            s = {}
            if cx:
                try: s = poll.eval(STATE, cx) or {}
                except RuntimeError: cx, s = None, {}
            shell = poll.eval(SHELL) or {}
            rcx = status(s, shell) if cx and not s.get('error') else None
            st = combined(rcx)
            de = (detail(s, shell) + ', ' if rcx else '') + f'SIP: {LINE.sip.split(" (")[0]}, presence: {LINE.tele or "-"}'
            if st != last_status:
                out('STATUS', f'{st}   [{de}]')
                if st.startswith('CONNECTED'):
                    connected_at, guessed, far.stretches = now, False, []
                    if far.on: far.since = now
                elif last_status and last_status.startswith('CONNECTED'):
                    connected_at = None
                last_status, last_detail = st, de
            elif de != last_detail:
                out('DETAIL', de); last_detail = de

            live = not last_status.startswith(('NO CALL', 'WRAP'))
            if live or far.on or near.on:
                if now >= next_find and not pcs:
                    pcs, next_find = find_pcs(poll, contexts), now + 3
                    if not pcs and audio_note is False:
                        out('INFO', 'No call audio in this page (the phone audio runs elsewhere), so no AUDIO lines or GUESS.')
                        audio_note = True
                    elif pcs and audio_note is not None:
                        out('INFO', f'Reading call audio from {len(pcs)} WebRTC connection(s).'); audio_note = None
                for obj in list(pcs):
                    try:
                        rows = poll.call('Runtime.callFunctionOn', objectId=obj, functionDeclaration=LEVELS,
                                         returnByValue=True, awaitPromise=True)['result'].get('value') or []
                    except RuntimeError:
                        pcs.remove(obj); continue
                    if not rows: pcs.remove(obj); continue
                    row = max(rows, key=lambda x: x.get('inD') or 0)
                    far.feed(row.get('inE'), row.get('inD'), now)
                    near.feed(row.get('outE'), row.get('outD'), now)
                if connected_at and now - connected_at <= 15 and now >= next_level:
                    # Raw levels for the first 15 s after pickup, once a second, to tune the guess.
                    fmt = lambda a: '-' if a.level is None else f'{a.level:.3f}'
                    out('LEVEL', f'{now - connected_at:4.1f} s after pickup: THEM {fmt(far)}  YOU {fmt(near)}  (sound counts from {SOUND})')
                    next_level = now + 1
            else:
                pcs = [] if pcs and now >= next_find + 30 else pcs

            if connected_at and not guessed and pcs:
                g = guess(far, connected_at, now)
                if g: out('GUESS', g); guessed = True
            time.sleep(0.25)
    finally:
        stop_ev.set()
        for p in (poll, events):
            try: p.s.close()
            except OSError: pass


def find_pcs(page, contexts):
    found = []
    for ctx in contexts:
        extra = {'contextId': ctx} if ctx else {}
        try:
            proto = page.call('Runtime.evaluate', expression=FIND_PCS, objectGroup='callwatch', **extra)['result'].get('objectId')
            if not proto: continue
            arr = page.call('Runtime.queryObjects', prototypeObjectId=proto, objectGroup='callwatch')['objects']['objectId']
            n = page.call('Runtime.callFunctionOn', objectId=arr, functionDeclaration='function(){return this.filter(p=>p.connectionState!=="closed").length}',
                          returnByValue=True)['result'].get('value')
            if n: found.append(arr)
        except RuntimeError:
            continue
    return found


def guess(far, connected_at, now):
    """A guess from the other side's sound after the call connected. None until there is enough to go on."""
    since = now - connected_at
    talk = far.talking_for(now)
    if far.on and talk >= VOICEMAIL_TALK:
        return f'VOICEMAIL likely: they have talked nonstop for {talk:.1f} s (a greeting), {since:.1f} s after connecting'
    after = [(a, l) for a, l in far.stretches if a >= connected_at - 1]
    if after:
        first = after[0][1]
        if first >= VOICEMAIL_TALK:
            return f'VOICEMAIL likely: first thing heard was {first:.1f} s of nonstop talking'
        if first <= PERSON_TALK and not far.on and now - (after[0][0] + first) >= 1.2:
            return f'PERSON likely: a short {first:.1f} s "hello" then quiet, {since:.1f} s after connecting'
    if since >= 8 and not after and not far.on:
        return f'UNSURE: nothing heard from them for {since:.1f} s after connecting'
    return None


if __name__ == '__main__':
    try: main()
    except KeyboardInterrupt: out('INFO', 'Stopped.')
