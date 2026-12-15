r"""Vault in Edge with debugging on port 9230: connects to it if it is open already; if not, opens it headless the way
"Open Toro Vault headless.bat" does (closes any old Toro Vault Edge, starts Edge headless with its own profile, waits
for the port, then runs vault_rows.py (beside this script): sign-in, 10000 Rows per page, Postal code and Address).

Prints one line per step; the last line starts with "Connected" when Vault answers (JG-ActPilot shows these lines).
  python vault_connect.py
"""
import json, os, subprocess, sys, time, urllib.request

PORT = 9230
URL = 'https://vault.torosteel.com/leads-customers'
PROFILE = os.path.join(os.environ['LOCALAPPDATA'], 'RC Menu', 'Edge Toro Vault')
ROWS = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'vault_rows.py')  # Beside this script.
NO_WINDOW = 0x08000000  # CREATE_NO_WINDOW


def say(text):
    print(text, flush=True)


def edge():
    for base in (os.environ.get('ProgramFiles(x86)'), os.environ.get('ProgramFiles')):
        if base:
            path = os.path.join(base, 'Microsoft', 'Edge', 'Application', 'msedge.exe')
            if os.path.exists(path): return path
    return None


def version():
    """Edge's version text when the debug port answers, else None."""
    try:
        return json.load(urllib.request.urlopen(f'http://127.0.0.1:{PORT}/json/version', timeout=1)).get('Browser', 'Edge')
    except (OSError, ValueError):
        return None


def vault_open():
    """Whether a Vault page is open in that Edge."""
    try:
        tabs = json.load(urllib.request.urlopen(f'http://127.0.0.1:{PORT}/json/list', timeout=2))
    except (OSError, ValueError):
        return False
    return any(t.get('type') == 'page' and t.get('url', '').startswith('https://vault.torosteel.com/') for t in tabs)


def close_old():
    """Ends any Edge using the Toro Vault profile (headless or windowed), like the .bat does."""
    ps = ("$p = Get-CimInstance Win32_Process -Filter \"Name='msedge.exe'\" | Where-Object { $_.CommandLine -like '*Edge Toro Vault*' }; "
          "if ($p) { $p | ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }; 'closed' }")
    out = subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', ps], capture_output=True, text=True,
                         creationflags=NO_WINDOW).stdout
    if 'closed' in out:
        say('Closed the old Toro Vault Edge.')
        time.sleep(2)


def main():
    v = version()
    if v and vault_open():
        say(f'Connected (already open, port {PORT}).')
        return
    exe = edge()
    if not exe: sys.exit('Microsoft Edge was not found.')
    if not os.path.exists(ROWS): sys.exit(f'Not found: {ROWS}')
    say('Not open, opening it headless...')
    close_old()
    subprocess.Popen([exe, '--headless=new', '--window-size=1920,1080', f'--user-data-dir={PROFILE}',
                      f'--remote-debugging-port={PORT}', '--no-first-run', '--no-default-browser-check', URL],
                     creationflags=NO_WINDOW, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    for _ in range(30):  # Up to 15 s, like the .bat.
        if version(): break
        time.sleep(0.5)
    else:
        sys.exit('Vault debugging did not answer. Close any Toro Vault Edge window and try again.')
    say('Signing in and setting 10000 rows...')
    rows = subprocess.run([sys.executable, '-u', ROWS, '--rows', '10000', '--columns', 'Postal code,Address,Country', '--headless'],
                          capture_output=True, text=True, creationflags=NO_WINDOW)
    if rows.returncode:
        last = (rows.stdout + rows.stderr).strip().splitlines()
        if 'sign in' in ' '.join(last[-3:]).lower():
            # First time on this PC (or signed out): Microsoft needs a person. Show Vault in a window to sign in once;
            # after that the Edge profile stays signed in and Vault opens with no window again.
            say('Sign in to Vault in the Edge window that opened (first time only)...')
            close_old()
            subprocess.Popen([exe, f'--user-data-dir={PROFILE}', f'--remote-debugging-port={PORT}', '--no-first-run',
                              '--no-default-browser-check', URL],
                             creationflags=NO_WINDOW, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            for _ in range(30):
                if version(): break
                time.sleep(0.5)
            rows = subprocess.run([sys.executable, '-u', ROWS, '--rows', '10000', '--columns', 'Postal code,Address,Country'],
                                  capture_output=True, text=True, creationflags=NO_WINDOW)  # Waits up to 2 minutes for sign-in.
            last = (rows.stdout + rows.stderr).strip().splitlines()
            if rows.returncode: sys.exit('Not signed in to Vault: ' + (last[-1] if last else f'exit {rows.returncode}'))
        else:
            say('Rows/columns step had a problem: ' + (last[-1] if last else f'exit {rows.returncode}'))
    if not vault_open(): sys.exit('Vault did not open. Close any Toro Vault Edge window and try again.')
    say(f'Connected (opened headless, port {PORT}).')


if __name__ == '__main__':
    main()
