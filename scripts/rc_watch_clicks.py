"""Print selectors for manual clicks in RingCentral's local debug session."""
from datetime import datetime
import json
import socket
from threading import Event, Lock, Thread
import time
from urllib.parse import urlsplit

import rc_debug as r


HOSTS = {'app.ringcentral.com', 'ringcx.ringcentral.com'}
WORLD = 'salespilot-click-watcher'
BINDING = '__salespilotClick'
INSTALL = r"""
(() => {
  if (!['app.ringcentral.com', 'ringcx.ringcentral.com'].includes(location.hostname)) return;
  globalThis.__salespilotClickListener?.abort();
  const listener = new AbortController();
  globalThis.__salespilotClickListener = listener;
  const attributes = ['data-aid', 'data-test-automation-id', 'data-testid', 'data-test-id', 'id', 'aria-label', 'title', 'name', 'placeholder'];
  const editable = 'input,textarea,select,[contenteditable]:not([contenteditable=false]),[role=textbox],[role=searchbox],[role=combobox]';
  const control = 'button,a,label,summary,[role=button],[role=menuitem],[role=option],[role=tab],[role=checkbox],[role=radio],[role=switch]';
  const attr = (name, value) => `[${name}="${CSS.escape(value)}"]`;
  const selector = element => {
    for (const name of attributes) {
      const value = element.getAttribute(name);
      if (value && document.querySelectorAll(attr(name, value)).length === 1) return attr(name, value);
    }
    let path = '';
    for (let node = element; node && node.parentElement; node = node.parentElement) {
      const index = [...node.parentElement.children].indexOf(node) + 1;
      path = node.localName + ':nth-child(' + index + ')' + (path ? ' > ' + path : '');
      const matches = document.querySelectorAll(path);
      if (matches.length === 1 && matches[0] === element) return path;
    }
    return path;
  };
  const clean = value => String(value || '').replace(/\s+/g, ' ').trim().slice(0, 100);
  const recentFields = new WeakMap();
  const record = event => {
    if (!event.isTrusted) return;
    const path = event.composedPath().filter(e => e instanceof Element);
    const marker = path.find(e => e.matches('[data-aid],[data-test-automation-id],[data-testid]'));
    const element = path.find(e => e.matches(`${editable},${control}`)) || marker || path[0];
    if (!element) return;
    const disabled = element.matches(':disabled') || !!element.closest('[aria-disabled=true]');
    const field = element.matches(editable);
    if (event.type === 'pointerdown' && ((!field && !disabled) || event.button !== 0)) return;
    if (event.type === 'focusin' && !field) return;
    if (field) {
      const now = performance.now();
      const previous = recentFields.get(element);
      if (event.type !== 'pointerdown' && previous !== undefined && now - previous < 600) return;
      recentFields.set(element, now);
    }
    const root = element.getRootNode();
    const label = clean(element.getAttribute('aria-label') || element.getAttribute('title') || element.getAttribute('placeholder') ||
      (!field && element.matches(control) ? element.innerText : ''));
    const ids = Object.fromEntries(attributes.filter(name => element.hasAttribute(name) &&
      name !== 'aria-label' && name !== 'title').map(name => [name, clean(element.getAttribute(name))]));
    try {
      globalThis.__salespilotClick(JSON.stringify({
        key: performance.timeOrigin + event.timeStamp,
        frame: location.hostname + location.pathname,
        tag: element.localName, role: element.getAttribute('role'), label, disabled,
        action: event.type === 'focusin' ? 'focus' : 'click',
        selector: root === document ? selector(element) : null,
        shadowHost: root.host && selector(root.host),
        ids, hit: marker && marker !== element && marker.getRootNode() === document ? selector(marker) : null
      }));
    } catch (_) { /* The debugger has disconnected. */ }
  };
  addEventListener('click', record, {capture: true, signal: listener.signal});
  addEventListener('pointerdown', record, {capture: true, signal: listener.signal});
  addEventListener('focusin', record, {capture: true, signal: listener.signal});
})();
"""


lock = Lock()
seen = {}


def print_click(event):
    with lock:
        now = time.monotonic()
        for key in list(seen):
            if now - seen[key] > 3:
                del seen[key]
        key = (event['frame'], event['key'], event.get('selector'), event.get('disabled'))
        if key in seen:
            return
        seen[key] = now
        tag = event['tag'] + (f" role={event['role']}" if event['role'] else '')
        label = f" {json.dumps(event['label'], ensure_ascii=False)}" if event['label'] else ''
        disabled = ' [disabled]' if event['disabled'] else ''
        print(f"\n[{datetime.now():%H:%M:%S}] {event['frame']}  {event['action']} <{tag}>{label}{disabled}")
        if event['ids']:
            print('  Attributes: ' + json.dumps(event['ids'], ensure_ascii=False))
        if event['selector']:
            print('  CSS: ' + event['selector'])
            print('  JS:  document.querySelector(' + json.dumps(event['selector'], ensure_ascii=False) + ')')
        elif event.get('shadowHost'):
            print('  Inside a shadow root. Host CSS: ' + event['shadowHost'])
        if event.get('hit'):
            print('  Related marker CSS: ' + event['hit'])


class Watch(Thread):
    def __init__(self, url):
        super().__init__(daemon=True)
        self.url = url
        self.page = None
        self.ready = Event()

    def run(self):
        try:
            self.page = r.Page(self.url)
            self.page.s.settimeout(5)
            self.page.call('Runtime.enable')
            self.page.call('Runtime.addBinding', name=BINDING, executionContextName=WORLD)
            self.page.call('Page.addScriptToEvaluateOnNewDocument', source=INSTALL, worldName=WORLD, runImmediately=True)
            self.page.s.settimeout(None)
            self.ready.set()
            while True:
                event = json.loads(self.page._recv())
                if event.get('method') == 'Runtime.bindingCalled':
                    params = event['params']
                    if params.get('name') == BINDING:
                        print_click(json.loads(params['payload']))
        except (OSError, RuntimeError, ValueError):
            pass  # Targets can go away while a window opens, closes or navigates.
        finally:
            if self.page:
                self.page.s.close()

    def stop(self):
        if self.page:
            try:
                self.page.s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


def main():
    print('Click controls in RingCentral to see their selectors. Ctrl+C to stop.')
    print('Watching the debug session selected in SalesPilot Settings. Nothing is clicked for you.')
    active = {}
    last_status = None
    try:
        while True:
            try:
                urls = {t['webSocketDebuggerUrl'] for t in r.targets(2)
                        if t.get('type') in {'page', 'iframe'} and t.get('webSocketDebuggerUrl')
                        and urlsplit(t.get('url', '')).hostname in HOSTS}
            except (OSError, RuntimeError, ValueError):
                urls = set()
            for url, watcher in list(active.items()):
                if url not in urls or not watcher.is_alive():
                    watcher.stop()
                    del active[url]
            for url in urls - active.keys():
                watcher = active[url] = Watch(url)
                watcher.start()
            if any(watcher.ready.is_set() and watcher.is_alive() for watcher in active.values()):
                status = f'Watching RingCentral ({r.where()}).'
            elif urls:
                status = f'Connecting to RingCentral ({r.where()})…'
            else:
                status = f'Waiting for the RingCentral {r.where()} debug session. Use your usual debug launcher.'
            if status != last_status:
                with lock:
                    print(status)
                last_status = status
            time.sleep(1.5)
    except KeyboardInterrupt:
        print('\nClick watcher stopped.')
    finally:
        for watcher in active.values():
            watcher.stop()


if __name__ == '__main__':
    main()
