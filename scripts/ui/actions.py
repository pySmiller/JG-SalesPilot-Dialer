"""Running the menu's actions as programs: their commands, their output and the menu's log."""
import os
import re
import subprocess
import sys
from pathlib import Path
from threading import Event, Thread
from time import strftime

from ui.config import ACTIONS, PYTHON, SCRIPTS


def is_active(pill):
    """Whether RingCentral's agent status means active: Available, or a call being set up or on."""
    return bool(re.search(r'\b(AVAILABLE|TRANSITION|ENGAGED)\b', pill or ''))


def action_command(action, *extra_args):
    _, _, script, args = ACTIONS[action]
    return [str(PYTHON), '-B', '-X', 'utf8', '-u', str(SCRIPTS / script), *args, *extra_args]


def run_in_console(action, *extra_args):
    title = ACTIONS[action][0]
    print(title, flush=True)
    try:
        return subprocess.call(action_command(action, *extra_args))
    finally:
        input('\nPress Enter to close this window.')


def run_with_stop_pipe(action):
    stopped = Event()

    def wait_for_stop():
        os.read(sys.stdin.fileno(), 1)  # EOF means the menu closed its end of the pipe.
        stopped.set()

    Thread(target=wait_for_stop, daemon=True).start()
    if action == 'voicemail':
        from rc_drop_voicemail import run
        code = 0
        try:
            run(True, stopped.is_set)
        except SystemExit as stop:
            code = stop.code
            if isinstance(code, str):
                print(code, file=sys.stderr)
                code = 1
            code = code or 0
        finally:
            sys.stdout.flush()
            sys.stderr.flush()
        # Exit now: on Windows a normal exit waits for the thread still reading the stop pipe,
        # which kept the button on Cancel until it was pressed.
        os._exit(code)
    sys.exit(f'Cannot stop {action} this way.')


MENU_LOGS = SCRIPTS.parent / 'logs'


def log_line(source, text):
    """With Settings > Logging on, add a line to logs\\rc_menu_<date>.txt. Never stops anything if it cannot."""
    try:
        import rc_debug
        if not rc_debug.logging_on() or not text.strip(): return
        MENU_LOGS.mkdir(exist_ok=True)
        with open(MENU_LOGS / f'rc_menu_{strftime("%Y-%m-%d")}.txt', 'a', encoding='utf-8') as log:
            log.write(f'{strftime("%H:%M:%S")}  [{source}] {text.rstrip()}\n')
    except Exception:
        pass


def read_updates(action, process, updates):
    title = ACTIONS[action][0]
    log_line(title, '--- started')
    with process.stdout:
        for output in process.stdout:
            log_line(title, output)
            line = output.strip()
            message = None
            if action == 'forcedrop' and line.startswith(('Waiting for RingCX', 'RingCX has the call', 'RingCX still has no call',
                                                             'Not ended yet')) or (action == 'forcedrop' and line.endswith(': tried')):
                message = line
            elif action == 'forcedrop' and line.startswith('Done.'):
                message = line.replace(' Choose a disposition as usual.', '') + ' Choose a disposition when ready.'
            elif action == 'voicemail' and line in ('Waiting for the call to connect...', 'Connected', 'Voicemail clicked', 'Call ended', 'Submit clicked',
                                                    'Stop dialing clicked', 'Dialing was not running', 'Email sent',
                                                    'Text page open', 'Text opened', 'Text sent', 'Contact saved',
                                                    'No Add contact button (already a contact?), contact not added', 'Back on Agent',
                                                    'Start dialing clicked', 'Dialing already started'):
                message = line
            elif action == 'voicemail' and line.startswith('Done.'):
                message = 'Voicemail dropped, email sent, text sent, contact checked, dialing started again.'
            elif action == 'active' and line:
                message = line
            elif action == 'dial' and line.startswith('clicked Start dialing'):
                message = line[0].upper() + line[1:] + '.'
            if line.startswith(('Stopped:', 'Nothing added:', 'RingCentral Agent page not found',
                                'Could not read RingCentral', 'Leads file not found',
                                'Submit was clicked but')):
                message = line
            if message:
                updates.put(message)
    code = process.wait()
    log_line(title, f'--- finished (exit code {code})')
    updates.put(code)
