# Builds act.exe from src\*.cpp with the Microsoft C++ compiler (Visual Studio or its Build Tools).
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw 'Visual Studio Build Tools are not installed.' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'The C++ tools are not installed in Visual Studio.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$src = Join-Path $PSScriptRoot 'src'
$obj = Join-Path $src 'obj'
[void](New-Item -ItemType Directory -Force $obj)
$exe = Join-Path $PSScriptRoot 'act.exe'
$flags = '/nologo /std:c++17 /EHsc /O2 /W3 /MT /utf-8 /DUNICODE /D_UNICODE /permissive-'
$libs = 'user32.lib ole32.lib oleaut32.lib oleacc.lib gdiplus.lib shlwapi.lib shell32.lib shcore.lib msxml6.lib windowsapp.lib'
cmd /c "`"$vcvars`" >nul && cl $flags /Fo`"$obj\\`" /Fe`"$exe`" `"$src\*.cpp`" /link $libs"
if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)." }
"Built $exe"
