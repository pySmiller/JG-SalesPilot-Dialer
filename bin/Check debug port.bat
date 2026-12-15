@echo off
rem Lists who is listening on the debug ports: 9223 = RingCentral desktop app, 9222 = Edge. Does not connect to RingCentral.
setlocal
set "SYS=%SystemRoot%\System32"
for %%P in (9223 9222) do call :port %%P
pause
exit /b 0

:port
set "FOUND="
for /f "tokens=2,5" %%A in ('%SYS%\netstat.exe -ano -p TCP ^| %SYS%\findstr.exe /R /C:":%1 .*LISTENING"') do call :show "%%A" "%%B" %1
if not defined FOUND echo Debug port %1 is OFF.
echo.
goto :eof

:show
set "FOUND=1"
echo Port %3 open at %~1, process ID %~2:
"%SYS%\tasklist.exe" /FI "PID eq %~2" /NH
if not "%~1"=="127.0.0.1:%3" echo WARNING: not limited to this PC. Quit that program and do not use this setup.
goto :eof
