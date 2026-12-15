@echo off
rem Sets PY (python.exe) and PYW (pythonw.exe) for the launchers.
rem Looks first in the project's own python314 folder, then the per-user Python 3.14 install.
set "PY=" & set "PYW="
for %%R in ("%~dp0..") do set "ROOT=%%~fR"
for %%D in ("%ROOT%\python314" "%LOCALAPPDATA%\Programs\Python\Python314") do (
    if not defined PY if exist "%%~D\python.exe" (
        set "PY=%%~D\python.exe"
        set "PYW=%%~D\pythonw.exe"
    )
)
if not defined PY (
    echo Python 3.14 was not found in "%ROOT%\python314" or "%LOCALAPPDATA%\Programs\Python\Python314".
    exit /b 1
)
exit /b 0
