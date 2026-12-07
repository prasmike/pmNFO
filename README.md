# pmNFO - The Definitive NFO Viewer

pmNFO is a fast, native Windows viewer for NFO, DIZ, ASCII and ANSI art. It renders with Direct2D, ships its own classic bitmap and modern monospace fonts, and adds demoscene-style visual effects on top. A built-in retro music player plays tracker modules, chiptunes and regular audio while you read, all from a single standalone executable.

## Features

- **NFO, ASCII and ANSI art** - CP437 and UTF-8 text, ANSI colour art with SAUCE support, clickable links, text search, selection and copy.
- **Fonts and palettes** - IBM VGA and Amiga Topaz bitmap fonts plus ten modern monospace fonts, 37 colour palettes, invert, zoom and a pixel-perfect mode.
- **Direct2D visual effects** - CRT scanlines, phosphor bloom, copper bars, drop shadow, VHS glitch, water ripples, animated colouring effects, auto scroll and a fullscreen screensaver mode.
- **Built-in music player** - tracker modules, Commodore 64 SID, console chiptunes and MP3/OGG/FLAC/WAV, with a playlist panel, subtune selection, tag display and shuffle.
- **SID song lengths** - optional download of the HVSC `Songlengths.md5` database for exact SID play times; tunes it does not list get a measured length.
- **Online music with consent** - web tracks and online playlists are only fetched with your permission (always, once per track, or never).
- **Drag and drop** - drop a document to view it, a music file or ZIP to play it, or a playlist to load or view it.
- **PNG export** - save the whole document, not just the visible part, as an image with the current font, palette and effects.
- **Tray mode** - optional minimise-to-tray with a small floating drop zone for opening files.
- **Standalone** - one statically linked `pmNFO.exe`, no installer and no extra DLLs.

## Supported Formats

| Type | Formats |
| :--- | :--- |
| Documents | `.nfo`, `.diz`, `.asc`, `.txt`, ANSI art (`.ans`, `.ice` and any file with ANSI codes) |
| Tracker modules | `.mod`, `.xm`, `.s3m`, `.it`, `.mptm`, `.med`, `.stm`, `.669`, `.mo3` and more |
| Commodore 64 | `.sid` |
| Consoles | `.nsf`, `.nsfe`, `.spc`, `.vgm`, `.vgz`, `.gym`, `.gbs`, `.hes`, `.kss`, `.ay`, `.sap` |
| Audio | `.mp3`, `.ogg`, `.flac`, `.wav` |
| Archives | `.zip`, gzip-compressed music |
| Playlists | `.m3u`, `.m3u8`, `.pls` (local files and `http(s)://` URLs) |

## Sample Files

The `sample/` folder contains example files to try pmNFO with: a plain-text ASCII document, graphical ANSI art, and an online playlist that mixes several music formats from public archives.

## Installation & Building

Prebuilt binaries are published on the [Releases](../../releases) page. Download `pmNFO.exe` and run it; nothing needs to be installed.

### Prerequisites

- **Target:** 64-bit Windows 10 or 11.
- **Compiler:** MinGW-w64 GCC with C++17 support (`gcc`, `g++`, `windres`). MSVC is not supported.
  - On Windows: [MSYS2](https://www.msys2.org/) with the UCRT64 toolchain (`mingw-w64-ucrt-x86_64-gcc`).
  - On Linux: the `x86_64-w64-mingw32` cross toolchain, `make`, and a native `g++` for the unit tests.
- **Libraries:** none to install. Every dependency is bundled in `third_party/`, including a prebuilt static `libopenmpt`.

### Build Steps

On Windows (MSYS2 toolchain on `PATH`):

```bat
build.bat
```

On Linux (cross-compile):

```bash
make -j"$(nproc)" all    # builds build/pmNFO.exe
make test                # runs the unit tests
```

The result is a single statically linked `pmNFO.exe` in `build/`.

## Usage & Keyboard Shortcuts

```bat
pmNFO.exe [file]
```

Start pmNFO with a file, drop files onto the window, or use **File > Open**. Move the mouse to the top edge to show the menu bar and to the bottom edge for the playback controls.

| Shortcut | Action |
| :--- | :--- |
| `O` / `Ctrl+O` | Open file |
| `C` | Close file |
| `Ctrl+E` | Export to PNG |
| `Ctrl+F` | Find (`Enter` / `Shift+Enter` for next / previous) |
| `Ctrl+C` | Copy selection |
| `Ctrl+Click` | Open link |
| `Ctrl++` / `Ctrl+-` / `Ctrl+0` | Zoom in / out / reset |
| `[` / `]` | Previous / next palette |
| `I` | Invert colours |
| `P` | Pixel-perfect mode |
| `A` | Auto scroll |
| `Shift+Letter` | Toggle an effect (keys are shown in the Effects menu) |
| `F11` | Screensaver mode |
| `M` / `N` | Play-pause / next track |
| `,` / `.` | Previous / next subtune |
| `+` / `-` | Volume up / down |
| `T` | Minimise to tray |
| `Alt` / `F10` | Show or hide the menu bar |
| `Esc` | Close the open menu, dialog, search or selection |

## Configuration & Data

Settings are stored in `%APPDATA%\pmNFO\settings.ini` and saved automatically. The optional HVSC song length database is downloaded from **Settings > SID Song Lengths** to `%APPDATA%\pmNFO\Songlengths.md5`. Delete the `%APPDATA%\pmNFO` folder to reset pmNFO to its defaults.

## Credits & Third-Party Libraries

Built by **prasmike**, using these open-source projects:

- [libopenmpt](https://lib.openmpt.org/) - tracker module playback (BSD 3-Clause)
- [Game_Music_Emu](https://github.com/libgme/game-music-emu) - console music emulation (LGPL 2.1 or later)
- [cRSID](https://csdb.dk/release/?id=211573) - Commodore 64 SID emulation
- [miniaudio](https://miniaud.io/) - MP3, WAV and FLAC decoding and audio output (public domain or MIT-0)
- [stb_vorbis](https://github.com/nothings/stb) - Ogg Vorbis decoding (public domain)
- [miniz](https://github.com/richgel999/miniz) - ZIP and deflate support (MIT)
- Fonts in `assets/fonts/`: IBM VGA 8x16, Amiga Topaz 8x16, Cascadia Mono, JetBrains Mono, Monaspace Neon, IBM Plex Mono, Anonymous Pro, Comic Mono, Fantasque Sans Mono, Fira Code and MesloLGS NF. Sources and licenses are listed in `assets/fonts/SOURCES.md`.

## License

pmNFO is licensed under the GNU General Public License v3.0 or later; see [LICENSE](LICENSE). The bundled third-party libraries and fonts keep their own licenses, as listed above and in their folders.
