# Archiive

Browse Internet Archive on your Wii.

Archiive is a homebrew app for the Nintendo Wii. It talks straight to archive.org, so you can look through music, old radio shows, films, photos, books and software from the couch, with a Wii Remote.

Archiive is not affiliated with Internet Archive.

## What it does

- Search by typing, or pick a category and page through the list.
- Play audio (MP3, Ogg Vorbis) and video (Ogg Theora, plus MP4, AVI, MKV, FLV, WMV and MPEG up to 480p).
- Look at pictures. Big JPEGs are shrunk while they load.
- Read books page by page when the item allows it.
- Save files to your SD card, in any folder you pick.
- Keep favorites and a history list. Signed in, your public favorites from Internet Archive show up in the same list.
- Sign in with your Internet Archive S3 keys to read and post reviews, upload files, and edit the title and description of your own items.
- Open the Wayback Machine for a site by scanning a QR code with your phone.
- Type with a USB keyboard if you have one plugged in (see below).
- Light and dark themes, and an adjustable screen fit for 4:3 TVs.

## What it does not do

Archiive does not try to get around borrowing or any other lock. Items that Internet Archive lends out show a QR code, so you can borrow them on a phone or computer.

Websites do not open on the Wii. Archiive shows a QR code for those too.

Video above 480p is not played. The Wii cannot decode it smoothly.

## USB keyboard

Plug a USB keyboard into the Wii before you start Archiive. When it is found, a short message says so. Typing goes into any text box, and a few keys work anywhere:

- In a text box, Enter finishes and Esc cancels. Everywhere else, Esc or Backspace goes back.
- `/` opens search from the home, category, results and item screens.
- Arrow keys move the highlight from one button or list row to the next, and Enter picks it, so you can get around with the keyboard alone. The hand pointer hides until you move the Wii Remote again. In the players, the picture viewer and the screen fit page, the arrows work as the D-pad instead (seek, volume, pan).
- Page Up and Page Down turn pages.
- Space pauses and resumes audio and video.

The Wii Remote works the same as before, with or without a keyboard.

## Privacy

Favorites, history, your sign-in keys and your profile name stay on your SD card, in `apps/archiive`. Archiive only talks to Internet Archive. It has no server of its own and sends nothing anywhere else. HTTPS certificates are always checked.

## Install

1. Download the zip from the Releases page and copy the `apps/archiive` folder to the `apps` folder on your SD card.
2. Start Archiive from the Homebrew Channel.
3. To see your account favorites, open Account, sign in, and type your profile name (the part after `@` in your archive.org profile address).

You need a Wii on a working Wi-Fi connection and an SD card. Files over 4 GB cannot be saved to a FAT32 card.

## Testing

Tested on a real Wii and in Dolphin: browsing, search, downloads, thumbnails, audio and video playback, the screen fit setting, account favorites, and editing items.

Not tested: vWii (Wii U), which may have problems. USB keyboard support is new in 0.2 and has not been tried on hardware yet. Some keyboards and USB hubs may not work with the Wii.

If something breaks, `log.txt` in the app folder is rewritten on every start. Attach it to the bug report.

## Files in this repo

- `source/` is the app, and `docs/OVERVIEW.md` explains how it fits together.
- `app/` holds the files that go on the SD card next to `boot.dol`: `meta.xml`, `icon.png` and the music.
- `libs/` has prebuilt FFmpeg and Mbed TLS for the Wii. `licenses/` has their license texts, and `THIRD-PARTY.txt` lists everything the app uses.

## Build

You need devkitPPC, libogc, [GRRLIB](https://github.com/GRRLIB/GRRLIB) and the devkitPro ports named in the `LIBS` line of the Makefile.

```
python3 tools/embed.py     # only after changing anything in data/
make
```

If GRRLIB is not next to this folder, run `make GRRLIB=/path/to/GRRLIB/GRRLIB`.

## FFmpeg and relinking

FFmpeg is linked statically under the LGPL. The release includes the exact FFmpeg source used (with the one patch applied and the configure line in `BUILD.txt`) and the compiled Archiive object files, so you can rebuild FFmpeg and relink `boot.dol` yourself.

## Notes for builders

- FFmpeg 7.1.6 is built with a short decoder list and `--enable-small`. One local change trims the FFT tables in `libavutil/tx_template.c` so the library fits in the Wii's memory.
- Mbed TLS 3.6.6 is built with a reduced configuration (TLS 1.2 only).
- The Wii has 24 MB of main memory. Large static buffers can stop the app from booting on real hardware, even if Dolphin runs it fine.

## Credits and license

The full list of libraries, art and music, with their licenses, is in `THIRD-PARTY.txt`. Music is "Cipher" by Kevin MacLeod, under CC BY 4.0.

Archiive is under the MIT license (see `LICENSE`). Libraries and assets keep their own licenses.

## AI disclosure

Most of Archiive's code was written with the help of Claude, an AI assistant. I test every change on a real Wii and in Dolphin. Some of the documentation and on-screen text was also drafted with AI help.

The icons, cursors, button prompts, fonts and music are human-made and credited in THIRD-PARTY.txt.

If you find a bug or something that looks wrong, open an issue.
