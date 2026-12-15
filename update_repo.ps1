# Refreshes this repo from C:\JG-SalesPilot and pushes it, so setup.ps1 hands out the latest build.
#   .\update_repo.ps1            copy files and show what changed
#   .\update_repo.ps1 -Push      also commit and push
# Copies only files git tracks in the project (working-tree versions), so leads.csv, calls.csv, logs,
# data\rc_login.txt, call and text exports never come here. Builds the exe first with scripts\menu\build.ps1.
param([switch]$Push, [switch]$NoBuild)
$ErrorActionPreference = 'Stop'
$project = 'C:\JG-SalesPilot'
$here = $PSScriptRoot

if (-not $NoBuild) { & (Join-Path $project 'scripts\menu\build.ps1') }

# Never published, even if tracked.
$skip = '^(scripts/menu/(src/)?.*\.(exe|old|obj)$|scripts/.*/__pycache__/|data/test_live_customer\.json$|data/rc_login\.txt$)'
$files = git -C $project ls-files scripts bin data | Where-Object { $_ -notmatch $skip }

foreach ($folder in 'scripts', 'bin', 'data') {
    $p = Join-Path $here $folder
    if (Test-Path $p) { Remove-Item $p -Recurse -Force }
}
foreach ($f in $files) {
    $from = Join-Path $project $f
    if (-not (Test-Path $from)) { continue }  # deleted but not yet committed
    $to = Join-Path $here $f
    New-Item -ItemType Directory -Force (Split-Path $to) | Out-Null
    Copy-Item $from $to
}
# The ACT tool is needed by the Building tab.
Copy-Item (Join-Path $project 'scripts\ACT\act.exe') (Join-Path $here 'scripts\ACT\act.exe') -Force -ErrorAction SilentlyContinue
Copy-Item (Join-Path $project 'scripts\menu\JG-SalesPilot.exe') (Join-Path $here 'JG-SalesPilot.exe') -Force

git -C $here add -A
git -C $here status --short
if ($Push) {
    git -C $here commit -m "Update from JG-SalesPilot $(Get-Date -Format 'yyyy-MM-dd HH:mm')"
    git -C $here push
}
