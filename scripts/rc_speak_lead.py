"""Read the name on the open RingCentral Agent lead aloud."""

import subprocess

import rc_debug as debug
from rc_read_lead import read_lead


SPEAK = r"""
$ErrorActionPreference = 'Stop'
[Console]::InputEncoding = [Text.Encoding]::UTF8
$name = [Console]::In.ReadToEnd()
Add-Type -AssemblyName System.Speech
$voice = New-Object System.Speech.Synthesis.SpeechSynthesizer
try {
    $voice.SetOutputToDefaultAudioDevice()
    $voice.Speak($name)
} finally {
    $voice.Dispose()
}
"""


def speak(name):
    subprocess.run(
        ['powershell.exe', '-NoProfile', '-NonInteractive', '-Command', SPEAK],
        input=name.encode('utf-8'),
        check=True,
    )


def main():
    try:
        page = debug.pick('shell')
        if not page:
            raise SystemExit(f'Open Agent in RingCentral ({debug.where()}) and try again.')
        try:
            lead = read_lead(page)
        finally:
            page.s.close()
    except debug.NotFound as error:
        raise SystemExit(f'{error}. Check the RingCentral setting in RC Menu.') from None
    except (OSError, RuntimeError):
        raise SystemExit('Could not read the Agent page. Check that RingCentral is open and try again.') from None

    name = (lead.get('name') or '').strip() if lead else ''
    if not name or name.casefold() == 'null':
        raise SystemExit('Open a lead with a visible name in Agent > Details and try again.')

    try:
        speak(name)
    except (OSError, subprocess.CalledProcessError):
        raise SystemExit('Windows text-to-speech could not play the lead name.') from None


if __name__ == '__main__':
    main()
