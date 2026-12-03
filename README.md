# Rats! Revived

*[Italiano](README.it.md)*

[![Support me on Ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/xsauroxplayer)

**Rats!** 3.0 (Sean O'Connor, Windows Games UK, 1994-2004) on Windows 10 and 11: no installer, crisp scaling at
modern resolutions, the whole maze on screen, full screen, and the original help back.

![Rats! on Windows 11](docs/screenshot.png)

## Play

1. Download `Rats-Revived.zip` from the [releases](../../releases) and unzip it anywhere.
2. Run `Rats.exe`.

Kill all the rats before they mate and overrun the maze: pick up an object on the right and put it down in the
maze. P pauses, Q switches the sound, Esc ends the game. Alt+Enter or F11 switch between window and full screen.

## What it fixes

The unchanged `Rats.exe` loads our `winmm.dll` from its folder, which:

- gives the game a virtual window and shows it scaled with Direct3D 11 (sharp pixels at any size), in a resizable
  window or full screen, with the mouse mapped back; a GDI fallback is built in;
- makes the play field show the whole 32 x 32 tile maze instead of a scrolling 23 x 19 part (the game works out
  its visible area from the window size; `View=classic` brings the original back);
- stops the game from keeping a CPU core at 100 %;
- keeps `RATS.INI` and the high scores in the game folder (otherwise Windows puts the settings in AppData);
- opens the original help, converted from WinHelp (which Windows 10 and 11 no longer have) to HTML pages;
- draws the rats on the whole maze (the original skips those outside its small view);
- lets sound effects overlap (XAudio2) instead of cutting each other off;
- scales the game's mouse pointers with the picture.

## Settings

`RATS.INI`, section `[Display]`:

| Key | Values |
| --- | --- |
| `Mode` | `window` (default), `fullscreen` |
| `Scale` | window size in multiples of the game picture; `0` (default) = as big as fits |
| `Filter` | `sharp` (default), `nearest`, `smooth` |
| `Fit` | `aspect` (default), `integer`, `stretch` |
| `View` | `full` (default, 32 x 32 tiles), `classic` (23 x 19), or e.g. `28x24` |
| `Renderer` | `d3d11` (default), `gdi` |
| `Cursor` | `scaled` (default), `original` |

Section `[Sound]`: `Mix=1` (default) lets effects overlap, `Mix=0` plays one at a time as the original.

`rats_log.txt` in the game folder says what happened if something goes wrong.

## Building

Needs Visual Studio 2022 (C++), Python 3, 7-Zip, [innoextract](https://constexpr.org/innoextract/) and the
original installer `Rats! 3.0 Setup FULL PC-game.exe` (Inno Setup, never run: it is only unpacked).

```
build.bat                                   :: wrapper\build\Release\winmm.dll
python tools\build.py --out game            :: game folder from the installer
powershell -File tools\make_dist.ps1        :: dist\Rats-Revived.zip
```

`tools/hlp2html.py` is a small WinHelp 3.1 to HTML converter; `tools/gen_winmm_proxy.py` generates the stubs
that pass the other winmm functions to the system DLL. `NOTES.md` has the analysis (Ghidra) and the details.

## Testing

`tools/run_test.ps1` runs the game, posts menu commands and clicks in game coordinates (the real mouse is not
touched), captures its windows with PrintWindow and prints the debug log:

```
powershell -File tools\run_test.ps1 -Seconds 12 -Shots "5 9" -Actions "2:dlg 1;3:menu 210;5:vclick 704 180"
```

## License

The code in this repository is under the MIT license (see `LICENSE`).
Rats! and its data belong to their rights holders.

## Support

This project is free. If it is useful to you, you can [buy me a coffee on Ko-fi](https://ko-fi.com/xsauroxplayer).
