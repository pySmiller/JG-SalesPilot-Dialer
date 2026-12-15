# JG-SalesPilot Dialer setup. Run in PowerShell:
#   irm https://raw.githubusercontent.com/pySmiller/JG-SalesPilot-Dialer/main/setup.ps1 | iex
# Installs for this Windows user only (no admin) into %LOCALAPPDATA%\JG-SalesPilot Dialer, installs Python 3.14 if it
# is missing, and adds Desktop and Start menu shortcuts. Run it again to update: your leads.csv, calls.csv, logs and
# data files are kept. After that, the app updates itself: each start it checks the latest GitHub release and can't be
# used until it is on it.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$repo = 'pySmiller/JG-SalesPilot-Dialer'
$dir = Join-Path $env:LOCALAPPDATA 'JG-SalesPilot Dialer'
$name = 'JG-SalesPilot Dialer'

Write-Host "Installing $name to $dir"

# Close a running copy, or its exe cannot be replaced.
$exe = Join-Path $dir 'JG-SalesPilot.exe'
Get-Process -Name 'JG-SalesPilot' -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | ForEach-Object {
    Write-Host 'Closing the running JG-SalesPilot...'
    [void]$_.CloseMainWindow()
    if (-not $_.WaitForExit(5000)) { $_.Kill() }
}

# Download the repo.
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("jg-dialer-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force $tmp | Out-Null
try {
    $zip = Join-Path $tmp 'main.zip'
    Invoke-WebRequest "https://github.com/$repo/archive/refs/heads/main.zip" -OutFile $zip -UseBasicParsing
    Expand-Archive $zip $tmp -Force
    $src = Get-ChildItem $tmp -Directory | Select-Object -First 1

    New-Item -ItemType Directory -Force $dir | Out-Null
    # Program files are replaced; data\ only gets files that are not there yet.
    foreach ($folder in 'scripts', 'bin') {
        $target = Join-Path $dir $folder
        if (Test-Path $target) { Remove-Item $target -Recurse -Force }
        Copy-Item (Join-Path $src.FullName $folder) $target -Recurse
    }
    Copy-Item (Join-Path $src.FullName 'JG-SalesPilot.exe') $dir -Force
    Copy-Item (Join-Path $src.FullName 'README.md') $dir -Force
    Get-ChildItem (Join-Path $src.FullName 'data') -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring((Join-Path $src.FullName 'data').Length + 1)
        $to = Join-Path (Join-Path $dir 'data') $rel
        if (-not (Test-Path $to)) {
            New-Item -ItemType Directory -Force (Split-Path $to) | Out-Null
            Copy-Item $_.FullName $to
        }
    }
    New-Item -ItemType Directory -Force (Join-Path $dir 'logs') | Out-Null
} finally {
    Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
}

# Python 3.14 (the app runs its scripts with it).
$py = Join-Path $env:LOCALAPPDATA 'Programs\Python\Python314\python.exe'
if (-not (Test-Path $py)) {
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
        Write-Warning 'Python 3.14 is not installed and winget is missing. Install Python 3.14 from python.org (for this user), then run setup again.'
    } else {
        Write-Host 'Installing Python 3.14 (this user only)...'
        winget install --exact --id Python.Python.3.14 --scope user --silent --accept-package-agreements --accept-source-agreements
        if (-not (Test-Path $py)) { Write-Warning "Python 3.14 did not install to $py. Install it from python.org, then run setup again." }
    }
}

# Shortcuts.
$shell = New-Object -ComObject WScript.Shell
$links = @(
    @{ Path = Join-Path ([Environment]::GetFolderPath('Desktop')) "$name.lnk"; Target = $exe; Args = '' },
    @{ Path = Join-Path ([Environment]::GetFolderPath('Programs')) "$name.lnk"; Target = $exe; Args = '' },
    @{ Path = Join-Path ([Environment]::GetFolderPath('Desktop')) 'Start RingCentral (debug).lnk'
       Target = Join-Path $dir 'bin\Start RingCentral (debug).bat'; Args = '' }
)
foreach ($l in $links) {
    $s = $shell.CreateShortcut($l.Path)
    $s.TargetPath = $l.Target
    $s.WorkingDirectory = $dir
    $s.Save()
}

if (-not (Test-Path (Join-Path $env:LOCALAPPDATA 'Programs\RingCentral\RingCentral.exe'))) {
    Write-Warning 'The RingCentral desktop app was not found. Install it before using the dialer.'
}
Write-Host ''
Write-Host "Done. 1) Quit RingCentral fully, then open 'Start RingCentral (debug)' on the Desktop."
Write-Host "      2) Open '$name' on the Desktop."
