# Refreshes this repo from C:\JG-SalesPilot and publishes it, so setup.ps1 and the app's update check hand out the latest.
#   .\update_repo.ps1            build, copy files and show what changed
#   .\update_repo.ps1 -Push      also commit, push and publish GitHub release v<version>. Every copy of the app then has
#                                to update before it opens (it checks the latest release each start).
# Raise JG_DIALER_VERSION in C:\JG-SalesPilot\scripts\menu\src\update.h before each -Push; it refuses a version
# already released.
# Copies only files git tracks in the project (working-tree versions), so leads.csv, calls.csv, logs,
# data\rc_login.txt, call and text exports never come here.
param([switch]$Push, [switch]$NoBuild)
$ErrorActionPreference = 'Stop'
$project = 'C:\JG-SalesPilot'
$here = $PSScriptRoot
$repo = 'pySmiller/JG-SalesPilot-Dialer'

$header = Get-Content (Join-Path $project 'scripts\menu\src\update.h') -Raw
if ($header -notmatch '#define JG_DIALER_VERSION L"([0-9.]+)"') { throw 'JG_DIALER_VERSION not found in update.h.' }
$version = $Matches[1]
$tag = "v$version"
if ($Push) {
    gh release view $tag --repo $repo *> $null
    if ($LASTEXITCODE -eq 0) { throw "$tag is already released. Raise JG_DIALER_VERSION in update.h first." }
}

if (-not $NoBuild) { & (Join-Path $project 'scripts\menu\build.ps1') -Dialer }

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
Copy-Item (Join-Path $project 'scripts\menu\dialer\JG-SalesPilot.exe') (Join-Path $here 'JG-SalesPilot.exe') -Force

git -C $here add -A
git -C $here status --short
"Version $tag"
if ($Push) {
    git -C $here commit -m "JG-SalesPilot Dialer $tag" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
    git -C $here push
    # The release ZIP is what the app unpacks over its folder: program files only, never data\ (the user's own files).
    $zip = Join-Path ([IO.Path]::GetTempPath()) "JG-SalesPilot-Dialer-$tag.zip"
    if (Test-Path $zip) { Remove-Item $zip }
    Push-Location $here
    try { tar.exe -a -cf $zip JG-SalesPilot.exe README.md scripts bin } finally { Pop-Location }
    if ($LASTEXITCODE) { throw 'Could not make the release ZIP.' }
    gh release create $tag $zip --repo $repo --title "JG-SalesPilot Dialer $tag" --notes "Every copy updates to $tag the next time it opens."
    Remove-Item $zip
}
