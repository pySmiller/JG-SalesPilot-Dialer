@echo off
rem Starts RingCentral with a local debug port. Never closes RingCentral.
rem To go back to normal: quit RingCentral fully, then open it the usual way.
rem Port 9223 for the desktop app; 9222 is left for Edge, so both can be on at once.
setlocal
set "RC_EXE=%LOCALAPPDATA%\Programs\RingCentral\RingCentral.exe"
set "RC_PORT=9223"
set "SYS=%SystemRoot%\System32"

if not exist "%RC_EXE%" goto :missing
"%SYS%\tasklist.exe" /FI "IMAGENAME eq RingCentral.exe" /NH 2>nul | "%SYS%\find.exe" /I "RingCentral.exe" >nul
if not errorlevel 1 goto :running
"%SYS%\netstat.exe" -ano -p TCP | "%SYS%\findstr.exe" /R /C:":%RC_PORT% .*LISTENING" >nul
if not errorlevel 1 goto :inuse

start "" "%RC_EXE%" --remote-debugging-address=127.0.0.1 --remote-debugging-port=%RC_PORT%
echo Launch requested with debug port %RC_PORT%.
echo Once RingCentral is open, run "Check debug port.bat" to see if it worked.
pause
exit /b 0

:missing
echo RingCentral was not found at: "%RC_EXE%"
pause
exit /b 1

:running
echo RingCentral is already running, so nothing was started or closed.
echo Finish any call, end your agent session, quit RingCentral fully
echo (including its tray icon), then run this again.
pause
exit /b 1

:inuse
echo Port %RC_PORT% is already in use by another program. Nothing was started.
pause
exit /b 1
