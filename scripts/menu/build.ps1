# Builds JG-SalesPilot.exe (RC Menu) from src\*.cpp with the Microsoft C++ compiler (Visual Studio or its Build Tools),
# then runs its self-test.
#
#   .\build.ps1              full build: every file, optimized, then the self-test. Use this for the exe you keep.
#   .\build.ps1 -Fast        quick build while trying changes: only the .cpp files changed since the last -Fast build
#                            (all of them when a .h changed), not optimized, no self-test.
#   .\build.ps1 -Fast -Run   the same, but closes the running JG-SalesPilot first and opens the new one after.
#   .\build.ps1 -Dialer      full build of the shared Dialer (JG_DIALER) into dialer\JG-SalesPilot.exe: each start it
#                            must update if pySmiller/JG-SalesPilot-Dialer has a newer release (update.cpp).
param([switch]$Fast, [switch]$Run, [switch]$Dialer)
if ($Dialer -and $Fast) { throw '-Dialer is always a full build; leave out -Fast.' }
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw 'Visual Studio Build Tools are not installed.' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'The C++ tools are not installed in Visual Studio.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$src = Join-Path $PSScriptRoot 'src'
$obj = Join-Path $src 'obj'
[void](New-Item -ItemType Directory -Force $obj)
$exe = Join-Path $PSScriptRoot 'JG-SalesPilot.exe'
$common = '/nologo /std:c++17 /EHsc /W3 /MT /utf-8 /DUNICODE /D_UNICODE /permissive-'
if ($Dialer) {
    $obj = Join-Path $obj 'dialer'
    [void](New-Item -ItemType Directory -Force $obj, (Join-Path $PSScriptRoot 'dialer'))
    $exe = Join-Path $PSScriptRoot 'dialer\JG-SalesPilot.exe'
    $common += ' /DJG_DIALER'
    # The manifest (Common Controls 6, which the update dialog needs) goes inside the exe: the Dialer ships the exe alone.
    $libs += ' /MANIFEST:EMBED'
}
$libs = 'user32.lib gdi32.lib comctl32.lib gdiplus.lib shell32.lib'

if ($Run) {
    # Windows will not replace the exe while it runs.
    $running = Get-Process -Name 'JG-SalesPilot' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe }
    foreach ($p in $running) { [void]$p.CloseMainWindow() }
    foreach ($p in $running) { if (-not $p.WaitForExit(5000)) { $p.Kill(); [void]$p.WaitForExit(3000) } }
}
if (Get-Process -Name 'JG-SalesPilot' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe }) {
    throw 'JG-SalesPilot is open, so its exe cannot be replaced. Close it first, or add -Run to close and reopen it.'
}
# Just after it closes, Windows (or antivirus) can keep the exe locked for a moment.
for ($wait = 0; (Test-Path $exe) -and $wait -lt 50; $wait++) {
    try { [IO.File]::Open($exe, 'Open', 'ReadWrite', 'None').Close(); break } catch { Start-Sleep -Milliseconds 200 }
}

if ($Fast) {
    $fastObj = Join-Path $obj 'fast'
    [void](New-Item -ItemType Directory -Force $fastObj)
    # vcvars64.bat takes several seconds, so its environment is saved once (obj\fast\vcvars.env) and reused.
    $envFile = Join-Path $fastObj 'vcvars.env'
    if (-not (Test-Path $envFile) -or (Get-Item $envFile).LastWriteTime -lt (Get-Item $vcvars).LastWriteTime -or
        (Get-Content $envFile -TotalCount 1) -ne "#$vcvars") {
        $lines = cmd /c "`"$vcvars`" >nul 2>nul && set"
        if ($LASTEXITCODE -or -not ($lines -match '^INCLUDE=')) { throw 'Could not set up the C++ compiler (vcvars64.bat).' }
        Set-Content -Path $envFile -Encoding UTF8 -Value (@("#$vcvars") + $lines)
    }
    foreach ($line in Get-Content $envFile | Select-Object -Skip 1) {
        $k = $line.IndexOf('=')
        if ($k -gt 0) { [Environment]::SetEnvironmentVariable($line.Substring(0, $k), $line.Substring($k + 1), 'Process') }
    }
    $sources = Get-ChildItem (Join-Path $src '*.cpp')
    $newestHeader = (Get-ChildItem (Join-Path $src '*.h') | Measure-Object LastWriteTime -Maximum).Maximum
    $stale = @($sources | Where-Object {
        $o = Join-Path $fastObj ($_.BaseName + '.obj')
        -not (Test-Path $o) -or (Get-Item $o).LastWriteTime -lt $_.LastWriteTime -or (Get-Item $o).LastWriteTime -lt $newestHeader
    })
    $objs = ($sources | ForEach-Object { "`"$(Join-Path $fastObj ($_.BaseName + '.obj'))`"" }) -join ' '
    $compile = if ($stale.Count) { "cl $common /Od /c /Fo`"$fastObj\\`" " + (($stale | ForEach-Object { "`"$($_.FullName)`"" }) -join ' ') + ' && ' } else { '' }
    "Compiling: " + $(if ($stale.Count) { ($stale.Name -join ', ') } else { 'nothing changed' })
    cmd /c "$compile link /nologo /OUT:`"$exe`" $objs /SUBSYSTEM:WINDOWS $libs"
    if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)." }
    "Built $exe (fast: not optimized, no self-test; run .\build.ps1 before keeping it)"
} else {
    cmd /c "`"$vcvars`" >nul 2>nul && cl $common /O2 /Fo`"$obj\\`" /Fe`"$exe`" `"$src\*.cpp`" /link /SUBSYSTEM:WINDOWS $libs"
    if ($LASTEXITCODE) { throw "Build failed ($LASTEXITCODE)." }
    "Built $exe"
    $test = Start-Process -FilePath $exe -ArgumentList '--self-test' -NoNewWindow -Wait -PassThru
    if ($test.ExitCode) { throw "Self-test failed ($($test.ExitCode) checks)." }
}

if ($Run) { Start-Process -FilePath $exe -WorkingDirectory $PSScriptRoot }
