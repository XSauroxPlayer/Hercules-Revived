# Hercules: how the game and the port work

Findings from the decompilation of `HERCULES.EXE` (Ghidra, `decomp/it/` and `decomp/en/`; addresses are of the
Italian build, image base 0x400000) and from test runs. Tools: `python tools/fn.py it <address>` prints a decompiled
function, `python tools/disasm.py [--en] <address>` disassembles, `--dump <address> <length>` shows bytes,
`python tools/xref.py [--en] <address>` lists the instructions that use an address.

## The discs

Disney's Hercules Action Game (Disney Interactive / Eurocom, 1997), the PC version of the PlayStation game. Two
images, each a MODE1/2352 data track plus one CD audio track:

| Image | Data track | Audio track 2 |
| --- | --- | --- |
| `Disney_Hercules_Action_Game_ITA.bin/.cue` | Italian, 124438 sectors | 34:20.37, the whole soundtrack |
| `HERCULES_ENG.bin/.cue` | English, 151979 sectors (also `WIN_X64\` and `NOCD\`, a later user's additions: a copy of the installed game with a no-CD patched exe, a .reg file and `DISNEY.INI` for `C:\Windows`) | the same bytes as the Italian one |

The installer (InstallShield 3) copies the game from `DATA\DATA32.Z`, an InstallShield 3 archive: `HERCULES.EXE`,
`HERCULES.FS` (all the data, 47 MB), `ENG1.DLL`, `ENG3.DLL`, `TITLE.DLL` (the engine: each exports
`PC_DLLEngineMain`; the exe loads one of them per part of the game, with `LoadLibraryA` from its own folder) and
`HERCULES.HLP`. `tools/isz.py` reads the archive (table of contents at the offset in the header at 0x29, files
compressed with PKWARE DCL "implode", decompressed after Mark Adler's `blast.c`); the English files unpacked this way
match the loose copies of `WIN_X64\HERCULES\` byte for byte (except that copy's patched exe).

The films (`DATA\<n>.ETV`, Eurocom's format, 23 of them) stay on the CD and are read while playing. Five are the
same on both discs (`tools/build.py` puts them in `data\`), the others differ (`<lang>\data\`).

Every file of the two languages differs: the English exe is an earlier build (time stamp 0x33fafdda, 1997-08-20)
than the Italian one (0x342a5bb5, 1997-09-25). Both are MFC 4.2 programs (static), 8-bit graphics, DirectDraw 1,
DirectSound, WINMM (MCI CD audio, joystick, timers), registry through ADVAPI32.

## Start, registry, CD

- `FUN_00404a30` reads `HKLM\Software\Disney Interactive\Hercules\1.00`, value `Path`, and makes it the current
  folder: `hercules.fs` and the engine DLLs are then found there. Without the key: "Hercules non è installato.
  Esegui IMPOSTA dal CD."
- `FUN_00404ce0` reads `Config` (0x48 bytes, REG_BINARY: a checksum, volumes, music and sound on/off, the window
  size, difficulty, lives, the keys); `FUN_00404da0` writes it back at exit. Defaults in `FUN_00404be0` (keys:
  arrows, X sword, Z jump, C punch, D super punch, S weapon).
- CD audio check `FUN_00410780` (at start, `FUN_0040a0b0`, in a loop with a "Per giocare a Hercules devi chiudere
  tutte le altre applicazioni ed inserire il CD" box): `open cdaudio shareable wait`, `status cdaudio media present`
  / `ready` = `true`, `status cdaudio number of tracks` = 2, track 1 not audio, track 2 audio, track 2 length 34
  minutes. Without it: "Non puoi giocare a Hercules se il CD non è inserito nell'unità".
- Films (`0x405450`, not found by Ghidra's analysis: it is reached through a pointer): `e:\data\%d.etv`, the drive
  letter replaced by every CD-ROM drive (`GetLogicalDrives`, `GetDriveTypeA` = 5) until `_access` finds the file
  (`FUN_00405350`).
- Music (`FUN_00409e60`): `set cdaudio time format tmsf`, `play cdaudio from <a> to <b>` where a and b are packed
  TMSF numbers written as decimals, all inside track 2 (one long track holds every piece); the game times the
  piece with `timeGetTime` and plays it again when it ends.

## Video

The game always draws a 320x240 8-bit frame (the PlayStation picture) into a buffer and shows it in one of two ways
(`DAT_00ba033c` = current, `DAT_0096e500` = wanted, switch in `FUN_00406bb0`):

- window: a DIB section shown with `StretchDIBits` onto the main window (`FUN_00406620`), client sizes 320x240,
  480x360, 640x480 from the "Visualizza" menu (commands 32801, 32868, 32867; `FUN_004099a0`);
- "full screen 320x240" (Alt+Enter, command 32800, `FUN_00409990`): the window becomes a `WS_POPUP` over the whole
  screen, `SetCooperativeLevel(0x55)`, `SetDisplayMode(320, 240, 8)`, a primary surface with one back buffer (`FUN_00406a60`), then
  Lock + copy + Unlock + `Flip` per frame. The menu command is enabled only if `EnumDisplayModes` lists
  320x240x8 (callback `0x407170` sets `DAT_0092c5b8`).

The start (`0x405e60`) ends with `FUN_00406ec0(1)`: full screen. Options, help and the about box first go back to
the window (they are ordinary Windows dialogs: an MFC property sheet "Opzioni" with keyboard, joystick, sound and
difficulty pages).

The game runs only while it is the active application: its `WM_ACTIVATEAPP` handler (`0x409820`) sets
`DAT_00ba0368` to 2 (active) or 1, and the idle loop (`FUN_004079a0`) waits in `WaitMessage` otherwise ("Disney
Hercules - In attesa"). It paces itself at 30 frames a second.

## What the port does (`wrapper/src`)

Our `ddraw.dll` next to `HERCULES.EXE` (in `game\it\` and `game\en\`), loaded through the exe's import of
`DirectDrawCreate`. It hooks the exe's imports in `DllMain`; the exe is never changed on disk.

- `game.c`:
  - Registry: every key is virtual. `Path` is the exe's folder; the other values (`Config`) live in
    `HerculesRevived.ini`, `[registry.it]` / `[registry.en]`. Windows' registry is never read or written.
  - CD: a free drive letter (Z: down to D:) becomes a CD-ROM drive; the real CD-ROM drives are hidden;
    `CreateFileA`, `GetFileAttributesA`, `FindFirstFileA` on it read `<lang>\data\` and then `data\` of the port's
    folder; `GetVolumeInformationA` answers "HERCULES_AG".
  - `[display] mode=window`: byte patch at `0x405e84` (`push 1` -> `push 0`, same address in both builds, original
    bytes checked first).
  - Help: `WinHelpA` opens `help\index.html` (made by `tools/hlp2html.py` from `HERCULES.HLP`, from the Rats! port)
    in the browser: Windows 10/11 cannot open .hlp files.
  - `WritePrivateProfileStringA` / `GetProfileStringA` without a path stay in the game folder (MFC).
- `cdaudio.c` (from the Super Taxi Driver port): the MCI `cdaudio` device answered from `music\track02.ogg`
  (stb_vorbis + waveOut), command strings parsed, `status cdaudio type track N` added for this game.
- `ddraw.c`, `surface.c` (from the Fate of the Dragon port): DirectDraw 1/2/4 on system-memory surfaces, a virtual display;
  320x240 modes added to `EnumDisplayModes`.
- `present.c` (new): one picture for both modes. In window mode the game's `StretchDIBits` onto its window is taken
  over (the 8-bit pixels and the DIB's colours), in full screen the primary surface is converted on Flip; a thread of
  ours shows the latest frame with Direct3D 11 (GDI if there is no GPU) in the window's client area, 4:3 with black
  bars, filters sharp (default: square pixels with smoothed edges), smooth, nearest. The window mode window starts
  at the largest multiple of 320x240 that fits the screen and is resizable. The process is per-monitor DPI aware.
- `input.c` (from an earlier port): `GetAsyncKeyState` answers only while the game is in front; scripted keys for
  tests.
- `launcher/launcher.c`: `Hercules.exe`, the language choice (Italiano / English), then `<lang>\HERCULES.EXE`. Its
  window stays (disabled) until the game's window shows: Windows lets only a process started by the one in front take
  the front, so closing it first left the game behind the other windows.

## Testing

`tools/run_test.ps1` runs the game on a hidden desktop (`tools/deskrun.c`), sets `HRC_TEST_INPUT=1` (the window
never takes the focus; the game is told it is active with a posted `WM_ACTIVATEAPP`), `HRC_MUTE=1` (no
DirectSound, music volume 0), `HRC_TEST_KEYS` (scripted keys), `HRC_SHOTS` (frames saved in `<lang>\shots`).
`-Actions "30:cmd * 32800;36:syskey * 13"` posts menu commands and Alt+keys to the game window.

Verified (2026-12-11, Italian and English): films, title, main menu, training level, pause menu, window mode and
its sizes, full screen <-> window (menu command, Alt+Enter), options sheet, help (F1), quitting from the menu and by
closing the window (exit code 0, `Config` saved in the ini). Not verified by ear: sound effects, film sound, music.
