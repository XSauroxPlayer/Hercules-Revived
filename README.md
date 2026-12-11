# Hercules Revived

*[Leggi in italiano](README.it.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

![The training ground, window mode at 1280x960](docs/screenshot.png)

**Disney's Hercules Action Game** (Disney Interactive / Eurocom, 1997) running on Windows 10 and 11, in Italian or
English. The game was made for Windows 95 with DirectDraw at 320x240 in 256 colours, its films and music read from
the CD. This project gives it a new `ddraw.dll`, placed next to the unchanged `HERCULES.EXE`: it shows the game scaled
to your monitor with Direct3D 11, plays the CD music from a file and lets the game run from its folder without the
disc, the installer or the registry.

## Play

1. Download `Hercules-Revived.zip` from the [Releases](../../releases) page and unzip it.
2. Run `Hercules\Hercules.exe` and pick the language (Italiano or English).

You don't need to install anything, mount an image or have the CD, and nothing is written outside the game folder:
the settings the game kept in the registry are in `HerculesRevived.ini`. The Disney and Eurocom films play first (Esc
skips them), then the game runs full screen, scaled to your monitor with its original 4:3 shape. Alt+Enter switches
to a window and back.

Default keys (they can be changed in F2 > Keyboard):

| Key | Action |
| --- | --- |
| Arrows | move |
| Z | jump |
| X | sword |
| C | punch |
| D | super punch |
| S | change weapon |
| Esc | pause |
| F2 | options: keyboard, gamepad, sound, difficulty |
| F3 | restart the level (on the title screen: load a game) |
| Alt+Enter | full screen / window |
| F1 | help |

The game also takes a joystick or gamepad (F2 > Joypad).

## What it fixes

- **Graphics.** The game's 320x240 picture is scaled to the whole monitor (or to the window) by the graphics card,
  with crisp square pixels and smooth edges (`filter=sharp`), or bilinear, or plain pixels. Full screen is a
  borderless window: no display mode change, Alt+Tab is instant.
- **Window.** The window starts as large as fits your screen (a whole multiple of 320x240) and can be resized or
  maximized; the game's own window sizes still work.
- **The CD.** The game reads its films from its folder and no longer asks for the disc. Its CD audio track (the
  whole soundtrack) is converted to an Ogg Vorbis file and played as the CD would.
- **Registry.** The game needed an install key in the Windows registry and kept its settings there: both are now in
  `HerculesRevived.ini`. No installer, no `C:\Windows\DISNEY.INI`.
- **Help.** Windows 10 and 11 no longer open the game's help file (.hlp): it is converted to HTML pages, F1 opens
  them in the browser.
- **Keyboard.** Keys typed in other windows no longer move Hercules.
- **Languages.** The Italian and English discs are different builds of the game: both are included, the launcher
  starts the one you pick.

## Settings

`HerculesRevived.ini`, in the `Hercules` folder:

| Section | Key | Values (default first) | Effect |
| --- | --- | --- | --- |
| `[game]` | `language` | `it`, `en` | the language the launcher starts |
| `[launcher]` | `ask` | `1`, `0` | ask the language at every start |
| `[display]` | `mode` | `fullscreen`, `window` | how the game starts (Alt+Enter switches) |
| `[display]` | `window_scale` | `0`, `1`..`n` | window size at start: 320x240 times n, 0 = as large as fits |
| `[display]` | `filter` | `sharp`, `smooth`, `nearest` | scaling of the picture |
| `[display]` | `integer_scale` | `0`, `1` | scale by whole numbers only (black borders) |
| `[display]` | `renderer` | `gpu`, `gdi` | Direct3D 11, or GDI if the graphics card gives trouble |
| `[audio]` | `music_volume` | `100`, `0`..`100` | music (CD audio) volume, percent |
| `[debug]` | `log` | `1`, `0`, `2` | `ddraw_log.txt` next to the game: 0 none, 1 problems, 2 everything |

The game's own settings (keys, volumes, difficulty) are saved in `[registry.it]` / `[registry.en]` of the same file.

## Building

Needs Python 3 (with `capstone` and `pefile` only for the analysis tools), ffmpeg, 7-Zip and Visual Studio 2022 with
C++. The disc images are not in this repository: put `Disney_Hercules_Action_Game_ITA.bin/.cue` and/or
`HERCULES_ENG.bin/.cue` in the repository folder.

```
powershell -ExecutionPolicy Bypass -File tools/make_dist.ps1
```

It runs `build.bat` (the DLL and the launcher), `tools\build.py` (the game folder, read straight from the disc
images: the installer's archive `DATA\DATA32.Z` unpacked by `tools\isz.py`, the films, the help as HTML, the audio
track as `music\track02.ogg`), then writes `dist\Hercules\` and `dist\Hercules-Revived.zip`. For development,
`python tools\build.py` and `build.bat` make the game in `game\`.

| Path | Contents |
| --- | --- |
| `wrapper\src\` | the `ddraw.dll` sources (C): `game.c` registry, CD drive, help, `cdaudio.c` the CD music, `present.c` the picture (Direct3D 11), `ddraw.c` `surface.c` DirectDraw, `input.c` the keyboard |
| `launcher\` | `Hercules.exe`, the language choice |
| `wrapper\HerculesRevived.ini` | the default settings |
| `tools\` | `build.py`, `isz.py` (InstallShield 3 archives), `hlp2html.py`, `make_dist.ps1`, `run_test.ps1` (automated test runs), `deskrun.c`, `disasm.py`, `xref.py`, `fn.py`, `ghidra\` export script |
| `NOTES.md` | how the game and the port work, and the findings behind each fix |

## Testing

`tools\run_test.ps1` starts the game on a hidden desktop (the screen and the real keyboard stay free), plays scripted
keys at given seconds, closes it and prints what happened. Start a new game and walk right:

```
powershell -File tools/run_test.ps1 -Seconds 60 -ShotsEvery 3 -Keys "31:Return 36:Return 46:Right+2500 50:Z"
```

`-Lang en` tests the English game; `-Actions "30:cmd * 32800;36:syskey * 13"` sends menu commands and Alt+keys.
Environment variables read by `ddraw.dll`:

| Variable | Effect |
| --- | --- |
| `HRC_LOG_LEVEL=n` | log level, overrides `[debug] log` (3 also logs every file opened) |
| `HRC_LOG=path` | log file instead of `ddraw_log.txt` |
| `HRC_TEST_KEYS=...` | scripted keys, e.g. `31:Return 46:Right+2500` (see `wrapper\src\input.c`) |
| `HRC_TEST_INPUT=1` | the window never takes the focus; the game is told it is active |
| `HRC_SHOTS=n` | save the shown frame every n seconds in `shots\` |
| `HRC_MUTE=1` | no sound (`run_test.ps1` sets it unless `-Sound`) |

## License

The code in this repository is under the [MIT License](LICENSE); `wrapper\src\third_party\stb_vorbis.c` is public
domain (Sean Barrett). Hercules and its data belong to their rights holders.

## Support

This project is free. If it is useful to you, you can [buy me a coffee on Ko-fi](https://ko-fi.com/xsauroxplayer).
