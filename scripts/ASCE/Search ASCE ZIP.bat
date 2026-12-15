@echo off
setlocal
call "%~dp0..\..\bin\find_python.bat" || exit /b 1
set "PYTHON=%PY%"
"%PYTHON%" -B -X utf8 "%~dp0asce_zip_lookup.py" %*
set "RESULT=%ERRORLEVEL%"
if "%~1"=="" if not "%RESULT%"=="0" pause
exit /b %RESULT%
