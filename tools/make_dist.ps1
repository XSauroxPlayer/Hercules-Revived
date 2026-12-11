# Builds the playable release: the game folder from the original disc images plus our ddraw.dll, launcher, settings
# and readme.
# Usage: powershell -ExecutionPolicy Bypass -File tools/make_dist.ps1
# Needs both disc images in the repository folder (see tools\build.py), Python 3, ffmpeg, 7-Zip and Visual Studio
# 2022 (C++). Writes dist\Hercules\ and dist\Hercules-Revived.zip.
$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root "dist"
$game = Join-Path $dist "Hercules"
$zip = Join-Path $dist "Hercules-Revived.zip"
$sevenZip = "$env:ProgramFiles\7-Zip\7z.exe"
if (-not (Test-Path $sevenZip)) { throw "7-Zip not found: $sevenZip" }

& (Join-Path $root "build.bat")
if ($LASTEXITCODE) { throw "build failed" }

Remove-Item $dist -Recurse -Force -ErrorAction SilentlyContinue
python (Join-Path $root "tools\build.py") --out $game
if ($LASTEXITCODE) { throw "tools\build.py failed" }

$build = Join-Path $root "wrapper\build"
foreach ($lang in "it", "en") { Copy-Item (Join-Path $build "ddraw\Release\ddraw.dll") (Join-Path $game $lang) }
Copy-Item (Join-Path $build "launcher\Release\Hercules.exe") $game
Copy-Item (Join-Path $root "wrapper\HerculesRevived.ini") $game
Copy-Item (Join-Path $root "docs\README-Revived.txt") $game

# The release must be complete: both languages, everything the game reads, from the discs and from us.
$required = @("Hercules.exe", "HerculesRevived.ini", "README-Revived.txt", "music\track02.ogg")
foreach ($lang in "it", "en") {
    $required += "HERCULES.EXE", "HERCULES.FS", "ENG1.DLL", "ENG3.DLL", "TITLE.DLL", "HERCULES.HLP", "ddraw.dll",
                 "help\index.html" | ForEach-Object { "$lang\$_" }
}
$missing = $required | Where-Object { -not (Test-Path (Join-Path $game $_)) }
if ($missing) { throw "missing in ${game}: $($missing -join ', ')" }
# 23 films a language: the shared ones in data\, the others in <lang>\data\
foreach ($lang in "it", "en") {
    $films = @(Get-ChildItem (Join-Path $game "data"), (Join-Path $game "$lang\data") -Filter *.etv).Count
    if ($films -ne 23) { throw "${lang}: $films films instead of 23" }
}

& $sevenZip a -tzip -mx=7 $zip $game | Out-Null
if ($LASTEXITCODE) { throw "zip failed" }
Write-Output "$zip ($([math]::Round((Get-Item $zip).Length / 1MB)) MB)"
