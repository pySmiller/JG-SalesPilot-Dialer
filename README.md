# JG-SalesPilot Dialer

RingCentral Agent (RingCX) dialer menu for Windows, with the Poly BT700 headset button (drop voicemail, hang up,
start dialing).

## Install

Open PowerShell and run:

```powershell
irm https://raw.githubusercontent.com/pySmiller/JG-SalesPilot-Dialer/main/setup.ps1 | iex
```

It installs for your Windows user only (no admin needed) into `%LOCALAPPDATA%\JG-SalesPilot Dialer`, installs
Python 3.14 if missing, and puts shortcuts on the Desktop. Run the same command again to update; your leads, logs
and data files are kept.

The app updates itself: each time it opens it checks the latest release here, and when there is a newer one it
can't be used until it updates (one click, then it reopens).

## Use

1. Install the RingCentral desktop app and sign in.
2. Quit RingCentral fully (including the tray icon), then open **Start RingCentral (debug)** from the Desktop.
3. Open **JG-SalesPilot Dialer** from the Desktop.

The ZIP/address wind and snow lookup also needs Playwright: `py -3.14 -m pip install playwright`.
