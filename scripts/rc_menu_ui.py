"""Starts RC Menu. The menu itself is in the ui folder:

  ui\\config.py    paths, buttons (ACTIONS) and settings
  ui\\actions.py   running the buttons' scripts, reading their output, the menu's log
  ui\\leads.py     leads.csv: names, places, ZIP codes, search
  ui\\building.py  the Building tab: customer, ASCE wind and snow, ACT (act.exe), prices, quote picture, text
  ui\\menu.py      the window: tabs, buttons, settings, background watchers, Escape and Reload

Also runs one action for the menu: --run <action> (in a terminal) or --run-with-stop-pipe <action>.
"""
import subprocess
import sys
import tkinter as tk

from ui.actions import run_in_console, run_with_stop_pipe
from ui.config import MENU_SCRIPT, SCRIPTS
from ui.menu import Menu


def main():
    if len(sys.argv) >= 3 and sys.argv[1] == '--run':
        sys.exit(run_in_console(*sys.argv[2:]))
    if len(sys.argv) == 3 and sys.argv[1] == '--run-with-stop-pipe':
        run_with_stop_pipe(sys.argv[2])
        sys.exit()

    root = tk.Tk()
    menu = Menu(root)
    root.mainloop()
    if menu.restarting:
        subprocess.Popen([sys.executable, '-B', '-X', 'utf8', str(MENU_SCRIPT)], cwd=SCRIPTS)


if __name__ == '__main__':
    main()
