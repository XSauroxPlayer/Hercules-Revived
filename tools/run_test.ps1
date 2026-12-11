# Runs HERCULES.EXE from game\<lang> on a hidden desktop of its own (tools/deskrun.c): nothing appears on the user's
# screen and the real mouse and keyboard are untouched.
# Our ddraw.dll saves the frames it shows to game\<lang>\shots every -ShotsEvery seconds (HRC_SHOTS); the log is
# game\<lang>\ddraw_log.txt, printed at the end.
# Usage: powershell -File tools/run_test.ps1 [-Lang it] [-Seconds 30] [-ShotsEvery 2] [-LogLevel 2]
#        [-Keys "8:Return 12:Down 13:Return"] (HRC_TEST_KEYS: seconds:key, ~ joins keys, +ms holds)
#        [-Ini "display.filter=smooth"] [-Extra @{HRC_X="1"}] [-WinShots 5] [-Actions "5:key AfxFrameOrView42s 13"]
#        [-Game dist\Hercules] (another game folder, e.g. the release, instead of game\)
param([string]$Lang = "it", [int]$Seconds = 30, [int]$ShotsEvery = 2, [int]$LogLevel = 2, [string]$Ini = "",
      [hashtable]$Extra = @{}, [int]$WinShots = 0, [string]$Actions = "", [string]$Keys = "", [switch]$Sound,
      [string]$Game = "game")

$root = Split-Path -Parent $PSScriptRoot
$game = Join-Path $root $Game
$dir = Join-Path $game $Lang
$deskrun = Join-Path $root "wrapper\build\Release\deskrun.exe"
$out = Join-Path $root "scratch\test"
New-Item -ItemType Directory -Force $out | Out-Null
if (Get-Process HERCULES -ErrorAction SilentlyContinue) { Write-Error "HERCULES.EXE is already running"; exit 1 }

Remove-Item (Join-Path $dir "shots\*") -ErrorAction SilentlyContinue
$env:HRC_LOG_LEVEL = $LogLevel
$env:HRC_SHOTS = $ShotsEvery
$env:HRC_TEST_INPUT = "1"
# silent unless -Sound: the user works on this PC while the tests run
$env:HRC_MUTE = if ($Sound) { "0" } else { "1" }
$env:DESKRUN_ACTIONS = $Actions
# a test with no keys must not read the real keyboard either: a key nobody presses
$env:HRC_TEST_KEYS = if ($Keys) { $Keys } else { "9999:F12" }
foreach ($k in $Extra.Keys) { Set-Item "env:$k" $Extra[$k] }

$iniPath = Join-Path $game "HerculesRevived.ini"
$iniBackup = Get-Content $iniPath -Raw
# the game on the hidden desktop must never hold the user's cursor (ClipCursor is session-wide)
$Ini = "mouse.capture=0;$Ini"
foreach ($set in ($Ini -split ';' | Where-Object { $_ })) {
    # "section.key=value"
    $sk, $value = $set -split '=', 2
    $section, $key = $sk -split '\.', 2
    $lines = Get-Content $iniPath
    $in = $false; $done = $false
    $lines = foreach ($l in $lines) {
        if ($l -match '^\[(.+)\]') { $in = $matches[1] -eq $section }
        if ($in -and -not $done -and $l -match "^$key=") { "$key=$value"; $done = $true } else { $l }
    }
    Set-Content $iniPath $lines
}

Remove-Item (Join-Path $out "win_*.bmp") -ErrorAction SilentlyContinue
& $deskrun $Seconds $WinShots $out (Join-Path $dir "HERCULES.EXE")
"exit code $LASTEXITCODE"
Set-Content $iniPath $iniBackup -NoNewline
foreach ($k in $Extra.Keys) { Remove-Item "env:$k" }
"--- ddraw_log.txt"
Get-Content (Join-Path $dir "ddraw_log.txt") -Tail 100
"--- shots"
Get-ChildItem (Join-Path $dir "shots") -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Name
