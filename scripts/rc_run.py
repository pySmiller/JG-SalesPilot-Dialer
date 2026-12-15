"""Runs one RC Menu action for menu/JG-SalesPilot.exe:

  python rc_run.py --run <script> [args...]               in its own terminal; waits for Enter at the end
"""
import os, subprocess, sys

SCRIPTS = os.path.dirname(os.path.abspath(__file__))


def run_in_console(title, script, *args):
    print(title, flush=True)
    try:
        return subprocess.call([sys.executable, '-B', '-X', 'utf8', '-u', os.path.join(SCRIPTS, script), *args])
    finally:
        input('\nPress Enter to close this window.')


if __name__ == '__main__':
    if len(sys.argv) >= 4 and sys.argv[1] == '--run':
        sys.exit(run_in_console(*sys.argv[2:]))
    sys.exit(__doc__)
