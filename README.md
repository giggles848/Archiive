<p align="center"><img src="logo.png" alt="Archiive" width="512"></p>

Browse Internet Archive on your Wii. Not affiliated with Internet Archive.

## Features

- Search or browse by category.
- Play audio and video (up to 480p).
- Look at pictures and read books page by page.
- Save files to your SD card.
- Favorites and history, including your public Internet Archive favorites.
- Sign in with your S3 keys to review, upload and edit your items.
- Wayback Machine, lending items and websites open on your phone with a QR code.
- USB keyboard support.
- Light and dark themes, and screen fit for 4:3 TVs.

Your keys, favorites and history stay in `apps/archiive` on your SD card.

## Install

1. Download the zip from Releases and copy `apps/archiive` into `apps` on your SD card.
2. Start it from the Homebrew Channel. You need working Wi-Fi.
3. For your account favorites, sign in under Account and type your profile name (the part after `@`).

If something breaks, attach `log.txt` from the app folder to your bug report.

## Controllers

| | Classic and Pro | GameCube |
| --- | --- | --- |
| Move the pointer | Left stick or D-pad | Control Stick or D-pad |
| Select, back | A, B | A, B |
| Wii Remote 1, 2 | X, Y | X, Y |
| Wii Remote -, + | L and R, or - and + | L and R |
| Wii Remote Up, Down | D-pad or right stick | D-pad or C Stick |
| Menu | HOME | START |

To pair a Wii U Pro Controller, press SYNC on the console, then SYNC on the controller.

## Building

Needs devkitPPC, libogc, [GRRLIB](https://github.com/GRRLIB/GRRLIB) and the libraries in `LIBS` in the Makefile.

```
python3 tools/embed.py   # after changing anything in data/
make
```

Use `make GRRLIB=/path/to/GRRLIB/GRRLIB` if GRRLIB is not next to this folder.

FFmpeg is linked statically under the LGPL. The release includes its source and the object files for relinking.

How the code is laid out: `docs/OVERVIEW.md`. Credits: `THIRD-PARTY.txt`.

## AI disclosure

Most of Archiive's code was written with the help of Claude, an AI assistant. I test it on a real Wii. Some of the documentation and on-screen text was also drafted with AI help.

The icons, cursors, button prompts, fonts and music are human-made and credited in THIRD-PARTY.txt.

If you find a bug or something that looks wrong, open an issue.
