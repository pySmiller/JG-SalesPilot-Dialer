"""Paths, buttons and settings shared by the RC Menu modules."""
import json
import os
import sys
from decimal import Decimal
from pathlib import Path
from tempfile import NamedTemporaryFile


SCRIPTS = Path(__file__).resolve().parent.parent
MENU_SCRIPT = SCRIPTS / 'rc_menu_ui.py'  # Started again by Reload, and to run actions in a terminal.


LEADS = SCRIPTS.parent / 'leads.csv'
# A pretend live customer, in the form rc_auto_add.py writes, plus building sizes.
ACT_SIZE = SCRIPTS / 'ACT' / 'act.exe'  # Built from scripts\ACT\src by scripts\ACT\build.ps1.
# Prices shown under each ACT button, as a multiple of ACT's price.
# Writeable is the lowest price that can be sold.
PRICES = (('Writeable', Decimal('1.13') / Decimal('1.39')), ('39%', Decimal('1')), ('Sticker shock', Decimal('2.20')))
DEPOSIT = Decimal('0.25')  # Share of each price shown as the deposit.
QUOTE_THUMB = Path(os.environ.get('LOCALAPPDATA') or Path.home() / 'AppData' / 'Local') / 'RC Menu' / 'quote_thumb.png'
KEPT = QUOTE_THUMB.with_name('menu_state.json')  # What Reload carries over. Deleted once read.
MIN_WIND = 115  # Lowest Wind Speed (Ultimate) to enter in ACT, in mph.
ASCE_LOOKUP = SCRIPTS / 'ASCE' / 'asce_zip_lookup.py'
PYTHON = Path(sys.executable).with_name('python.exe')
SETTINGS = Path(os.environ.get('LOCALAPPDATA') or Path.home() / 'AppData' / 'Local') / 'RC Menu' / 'settings.json'
ACTIONS = {
    'auto': ('Auto-detect leads', 'Scan for new leads every second.',  # Runs in ui/watcher.py, not as a program.
             'rc_auto_add.py', (str(LEADS),)),
    'voicemail': ('Drop voicemail', 'Drop the voicemail, choose Left Voicemail, Submit, send the email, stop dialing, send the clearance text, save the contact, then start dialing again.',
                  'rc_drop_voicemail.py', ('--live',)),
    'forcedrop': ('Force drop', 'End the current call now, even while Hang up is grayed out. Nothing else: no form, email, text or dialing.',
                  'rc_force_hangup.py', ('--live',)),
    'active': ('Go active', 'Open Agent, start working, choose Recycled, go Available and open Dialing.',
               'rc_go_active.py', ('--live',)),
    'dial': ('Start dialing', 'Click Start dialing in RingCentral, with the countdown from Settings.',
             'rc_start_dialing.py', ('--live', '--just-click')),
}
# Toggles: these buttons turn into a stop button while running. Drop voicemail is a plain
# click: grayed out while it runs, back when it has finished (after Start dialing, or a Stopped message).
STOP_LABELS = {'auto': 'Stop auto-detect'}
DEFAULT_SETTINGS = {'hide_terminals': False, 'auto_detect_always_on': True, 'mic_drops_voicemail': False, 'text_after_voicemail': True, 'skip_canada': False, 'use_edge': False, 'logging': True, 'safe_mode': False, 'countdown_seconds': 3, 'dial_sync_building': False}
COUNTDOWN_RANGE = 1, 30  # Seconds.
ESCAPE_SECONDS = 0.5  # Two Escape presses this close together end everything.


def load_settings():
    try:
        data = json.loads(SETTINGS.read_text(encoding='utf-8'))
    except (OSError, ValueError):
        data = {}
    if not isinstance(data, dict):
        data = {}
    settings = {key: data[key] if type(data.get(key)) is type(default) else default
                for key, default in DEFAULT_SETTINGS.items()}
    low, high = COUNTDOWN_RANGE
    if not low <= settings['countdown_seconds'] <= high:
        settings['countdown_seconds'] = DEFAULT_SETTINGS['countdown_seconds']
    return settings


def save_setting(key, value):
    settings = load_settings()
    settings[key] = value
    SETTINGS.parent.mkdir(parents=True, exist_ok=True)
    with NamedTemporaryFile(mode='w', encoding='utf-8', dir=SETTINGS.parent, delete=False) as file:
        temporary = Path(file.name)
        try:
            json.dump(settings, file)
            file.close()
            temporary.replace(SETTINGS)
        finally:
            file.close()
            temporary.unlink(missing_ok=True)
