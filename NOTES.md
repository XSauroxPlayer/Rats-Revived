# Rats! 3.0 on Windows 11: notes

Goal: the original game runs on Windows 10/11 from a folder, no installer, at high resolution. Route: our own
`winmm.dll` next to the unchanged `Rats.exe`, which loads it from its folder.

## Material

| Path | Contents |
| --- | --- |
| `Rats! 3.0 Setup FULL PC-game.exe` | the original Inno Setup 4.2.6 installer (582 KB, 2005). **The only source used.** |
| `game/` | test game folder built by `tools/build.py` + `logs/` of the test runs |
| `decomp/Rats/`, `decomp/Design/` | `all.c`, `functions.tsv`, `strings.tsv` exported by `tools/ghidra/ExportDecomp.java` |
| `ghidra_project/` | Ghidra project with `Rats.exe` and `Design.exe` |
| `wrapper/` | the winmm.dll (CMake, C, 32-bit) and the default `RATS.INI` |
| `scratch/` | temporary files, innoextract 1.9 in `scratch/tools/innoextract/` |

Installer contents (`innoextract`, never run): `app\` = `Rats.exe`, `Design.exe` (level designer), `Level.lvl`
(40 levels), `rats.dat` (high scores), `RATS.HLP`, 14 WAV files. Nothing else (no registry keys needed).

- `Rats.exe`: 282624 bytes, PE timestamp `0x418a10d9` (2004-11-04), MSVC 6, C, 32-bit GUI.
  Imports only WINMM (`timeGetTime`, `sndPlaySoundA`), KERNEL32, USER32, GDI32, SHELL32.
- `Design.exe`: 1998, imports KERNEL32, USER32, GDI32, comdlg32 (no winmm: our DLL never loads in it). It runs
  natively on Windows 11 (resizable window, files through the common dialogs) and is left as it is.

## How the game works

- One window, class and title `Rats!`, created 640 x 480 with style `0xca0000` (caption, system menu, minimize,
  not resizable) and menu `MENU_1` (File: Play 0xd2 / Abort 0xdc / Exit 0xdd; Options: Sound 0x12c, Pause
  0x12d; Help: Rules 0x384, website 0x9c42, More games 0x387, About 0x386). At start it posts 0x386 (About box).
  The four start buttons of the high score screen = commands 0xd2..0xd5 = start at level 1, 10, 20, 30.
- Full version: the level counter is capped at 0x27 (40 levels); the "You have completed the light version" box
  (`FUN_0040836c`) is never referenced.
- GDI only, 256-color palette from resource 0x68, sprites from DIB resources (`StretchDIBits`) and bitmaps
  (`LoadBitmapA`), masks with SRCAND/SRCPAINT. Draws on `GetDC(main)` every 40 ms from a `PeekMessage` busy loop
  in WinMain (`FUN_00406...` main loop at the end of WinMain), and in WM_PAINT through BeginPaint.
- Layout from `GetClientRect`: play field `(w - 178) x (h - 46)` at (23, 23); WM_PAINT sets the visible tiles to
  `cols = (w - 159) / 20`, `rows = (h - 27) / 20`. The map is 32 x 32 tiles of 20 px (two 640 x 640 bitmaps).
  So a client of `178 + 20c` x `46 + 20r` shows c x r tiles; 818 x 686 shows the whole map (no scrolling).
  The original client (Windows 95 metrics) was 638 x 426 = 23 x 19 tiles.
- Files by bare name: `OpenFile("level.lvl")`, `OpenFile("rats.dat")` (high scores, rewritten),
  `Get/WritePrivateProfile*("RATS.INI")` ([Options] Sounds) -> C:\Windows, i.e. AppData VirtualStore on Windows 11.
  Sounds by bare name through `sndPlaySoundA`.
- Busy waits on `timeGetTime` that draw meanwhile: bonus count and 2 s pause after a level (`FUN_004072b9`).
- Help: `WinHelpA("rats.hlp", HELP_CONTENTS)` from the menu and the About box; HELP_CONTEXT 0x104 (order form)
  and 0x10b (other games) only from the dead light-version box. Windows 10/11 have no WinHelp.

## Problems on Windows 11 and the fixes (`wrapper/src`)

| Problem | Fix |
| --- | --- |
| 640 x 480 window, tiny on modern screens | `display.c`: GetDC/BeginPaint/GetClientRect of the main window give the game a memory DC on a virtual client (818 x 686 for `View=full`); the picture is shown scaled in a resizable per-monitor-DPI-aware window or borderless full screen (Alt+Enter, F11). Mouse messages are mapped back in a subclass of the window procedure. |
| Scaling cost | `gpu.c`: Direct3D 11 flip swap chain, one quad, sharp-bilinear shader (0.1 ms per frame). GDI StretchBlt fallback (`Renderer=gdi`, HALFTONE: about 20 ms per frame at 1510 x 1266). |
| A core at 100 % | `PeekMessageA` hook waits up to 1 ms for input when the queue is empty; `timeGetTime` sleeps 1 ms after 50 calls in the same millisecond; `timeBeginPeriod(1)`. |
| Frames drawn in busy loops never shown (we present on ReleaseDC) | `timeGetTime` presents every 15 ms while the game holds the DC. |
| RATS.INI in VirtualStore, files by current directory | `main.c`: bare names in GetPrivateProfileIntA, WritePrivateProfileStringA, OpenFile, sndPlaySoundA go to the game folder. |
| WinHelp missing | `tools/hlp2html.py` converts RATS.HLP to `help/*.html` at build time; `help.c` opens `help\index.html` or `help\context_<id>.html` in the browser. |
| Rats invisible in the bigger view (they show on the mini map) | the rat drawing function `FUN_004031fe` skips rats more than 460 x 440 px (`add eax, 0x1cc` at 0x40328f, `add edx, 0x1b8` at 0x4032af) from the view's corner: both patched to 0x280 when the view is bigger than the original. Drawing outside the view is harmless: every frame the game copies the clean maze over the visible part before drawing sprites. The other sprites use `FUN_00407244`, which reads the visible tile counts. A scan of all immediates 380..660 found no other view constants (400 = bar graph, 620 = map bitmap fill). |
| One sound at a time (sndPlaySound cuts the previous one) | `sound.c`: our `sndPlaySoundA` plays the WAVs with XAudio2 2.9, one source voice per effect (cached, converted to 16-bit), at most 24 voices and 4 copies of one effect. `[Sound] Mix=0` or no XAudio2: the system sndPlaySound. |
| Small cursors at high scale | `SetCursor` hook: the game's own cursors (loaded from its resources) scaled by the rounded picture scale, crisp, hotspot scaled. |

Details worth knowing:
- One memory DC for every GetDC/BeginPaint of the main window. Real window DCs start with default attributes:
  the first user gets the state saved at creation (`RestoreDC`/`SaveDC`), a nested user gets defaults on top of a
  saved copy of the outer state, restored on release. Presented when the last one is released.
- WM_ERASEBKGND fills the virtual picture with the class brush (gray), never the real window.
- `CreateWindowExA` of the main window runs with PER_MONITOR_AWARE_V2; `DialogBoxParamA` with UNAWARE_GDISCALED,
  so the game's dialogs are scaled by Windows at high DPI like any old program.
- winmm.dll forwards its other 191 exports to the system DLL through jump stubs generated by
  `tools/gen_winmm_proxy.py` (any DLL that later imports winmm in the game process still works).
- Unknown exe (other timestamp): the DLL only forwards winmm, no hooks.

## HLP format notes (tools/hlp2html.py)

RATS.HLP is WinHelp 3.1 (|SYSTEM minor 21, flags 0: topic blocks of 4 KB, not compressed, no phrases).
Topic records 0x02 (header, title in LinkData2) and 0x20 (text). TopicSize is a compressed *signed* long, also the
picture size of 0x86-0x88. Jumps 0xE2/0xE3 carry the context *hash* (|CONTEXT maps hash -> topic offset).
TOPICOFFSET = block << 15 + characters since the block start: matches |CTXOMAP. Pictures are |bmN files of
type 8 (metafile, RLE) that hold one META_STRETCHDIB: extracted to PNG, shown at header size / 26.46 (HIMETRIC).
Byte 0x90 (undefined in Windows-1252) is the order form's tick box: shown as U+2610.

## Tools

- Build: `build.bat` (VS 2022 cmake, Win32) -> `wrapper/build/Release/winmm.dll`.
- `python tools/build.py [--out game]`: game folder from the installer (innoextract), keeps RATS.INI and rats.dat.
- `powershell -File tools/make_dist.ps1`: `dist/Rats/` + `dist/Rats-Revived.zip` and its SHA-256.
- `powershell -File tools/run_test.ps1 -Seconds 12 -Shots "5 9" -Actions "2:dlg 1;3:menu 210;5:vclick 704 180"`:
  runs the game with `RATS_LOG_LEVEL=2`, captures every window of the game with PrintWindow (works when covered)
  into `logs/`, posted actions (dlg, menu, vclick in virtual coordinates, altenter, close: the real mouse and
  keyboard are not touched; `click`/`key` do move them). `-FrameShots n` (`RATS_SHOTS=n`): the DLL saves the
  virtual picture every n s in `shots/`.
- `tools/windows.ps1 -ProcessId n`: lists a process's top-level windows.
- Ghidra headless (JAVA_HOME = a JDK 21):
  `analyzeHeadless.bat ghidra_project Rats -import decomp\Rats.exe -scriptPath tools\ghidra -postScript ExportDecomp.java decomp\Rats`.

## Status (2026-12-03)

Verified with logs and window captures: start, About box, new game, picking and placing objects (mouse mapping
exact), whole map shown, window 1.85x on 3440 x 1440, full screen and back, clean exit, RATS.INI and rats.dat in
the game folder (nothing in VirtualStore or C:\Windows), help pages render, release folder smoke test.
User test: rats were invisible outside the original 460 x 440 area (fixed, verified at level 31 with rats in the
lower right part); asked for overlapping sounds (XAudio2 mixer, log shows the WAVs loaded and played).
Not yet checked by eye: cursor look, About box contents, a full level to the end (bonus count animation).
