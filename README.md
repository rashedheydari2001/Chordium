# Chordium

<p align="center">
  <img src="data/icons/Designer.png" alt="Chordium logo" width="180">
</p>

<p align="center">
  <b>A fully offline desktop and terminal music player for Linux.</b>
</p>

<p align="center">
  <img alt="Language" src="https://img.shields.io/badge/language-C-555555">
  <img alt="UI" src="https://img.shields.io/badge/GTK-4-4a86cf">
  <img alt="Toolkit" src="https://img.shields.io/badge/libadwaita-62a0ea">
  <img alt="Engine" src="https://img.shields.io/badge/GStreamer-1.0-E04F5F">
  <img alt="License" src="https://img.shields.io/badge/license-AGPL--3.0-blue">
  <img alt="Version" src="https://img.shields.io/badge/version-0.1.0-green">
</p>

Chordium has two front ends backed by the same C library, GStreamer playback engine, track database, playlist storage, equalizer, settings, and MPRIS integration:

- **Chordium**: a modern GTK 4/libadwaita desktop interface
- **Chordium-cli**: a mouse-aware ncurses interface for terminals

It plays local files only. There is no streaming service, account, telemetry, or network dependency.

## Features

### Playback

- Gapless playback with queued next-track handoff
- Shuffle and repeat modes: stop at end, loop list, or repeat one
- Queue and "play next" support
- Seek, volume, mute, and 0.5x to 2x playback speed
- Pitch-preserving speed changes through `scaletempo`
- Automatic ReplayGain processing when ReplayGain metadata is available
- 10-band equalizer with presets and custom values
- Sleep timer with timed shutdown or stop after the current track
- 3-second fade-out for timed sleep timer shutdown

### Library

- Background scanning of folders and individual files
- GStreamer tag and duration discovery
- Embedded cover art and folder covers named `cover`, `folder`, `front`, or `album`
- Favorites, play counts, recently added tracks, and most-played tracks
- Search and sortable artist, title, album, duration, play-count, and added-date columns
- Library views for songs, favorites, recently added, and most played
- Artist and album browsing
- Drag and drop for files, folders, and playlists

### Playlists and lyrics

- Create, add-to, remove-from, and delete playlists
- Import `.m3u`, `.m3u8`, and `.pls` playlists
- Local `.lrc` lyrics stored beside the matching audio file
- Synced lyrics with active-line scrolling in the GUI
- Shared playlist, library, and settings files between GUI and CLI

### Desktop integration

- MPRIS2 D-Bus media controls
- Desktop media-key support through compatible desktop shells and `playerctl`
- Light, dark, and system theme modes
- Persistent window layout and sidebar state
- Native desktop entry and application icon

## Installation

Chordium requires Linux, GTK 4, libadwaita, GStreamer 1.0, ncurses, and GLib/GIO development headers.

### Arch Linux

```bash
sudo pacman -S --needed base-devel pkgconf gtk4 libadwaita bear ncurses \
  gstreamer gst-plugins-base gst-plugins-good gst-plugins-bad \
  gst-plugins-ugly gst-libav
```

### Debian / Ubuntu

```bash
sudo apt install build-essential pkg-config bear libgtk-4-dev libadwaita-1-dev \
  libncurses-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
  gstreamer1.0-plugins-good gstreamer1.0-plugins-bad \
  gstreamer1.0-plugins-ugly gstreamer1.0-libav
```

### Fedora

```bash
sudo dnf install gcc make pkgconf bear gtk4-devel libadwaita-devel ncurses-devel \
  gstreamer1-devel gstreamer1-plugins-base-devel \
  gstreamer1-plugins-good gstreamer1-plugins-bad-free \
  gstreamer1-plugins-ugly gstreamer1-libav
```

The GUI and CLI share most runtime dependencies. If you do not want the GTK GUI, only the ncurses and GStreamer dependencies listed above are needed for `make cli`.

## Build

```bash
git clone https://github.com/rashedheydari2001/Chordium.git
cd Chordium
make
```

This builds both executables:

```text
./chordium
./chordium-cli
```

Build or regenerate source metadata for clangd/VS Code:

```bash
bear -- make
```

On Bear 2.x, use `bear make` instead.

Build only one front end:

```bash
make gui
make cli
```

Clean build products:

```bash
make clean
```

## Run

```bash
./chordium                 # open the GTK player
./chordium ~/Music         # open and add a folder
./chordium song.flac       # open and add/play a file
```

Optional system installation:

```bash
sudo make install
```

This installs the executables under `/usr/local/bin`, the desktop entry under `/usr/local/share/applications`, and icons under `/usr/local/share/icons/hicolor`.

To install under a custom prefix:

```bash
sudo make install PREFIX=/usr
```

## GTK usage

- Use **+** in the header bar to add files, folders, or playlists.
- Drop files, folders, or playlist documents onto the window.
- Double-click a track to play it.
- Right-click a track for queue, favorite, playlist, and track-information actions.
- Press `Ctrl+L` to open the now-playing and lyrics panel.
- Press `F5` to rescan all configured library folders.
- Folders added to the library are rescanned at startup.

### GTK shortcuts

| Shortcut | Action |
| --- | --- |
| `Ctrl+Space` | Play/pause |
| `Ctrl+Left` / `Ctrl+Right` | Previous/next track |
| `Alt+Left` / `Alt+Right` | Seek backward/forward 10 seconds |
| `Ctrl+Up` / `Ctrl+Down` | Volume up/down |
| `Ctrl+M` | Mute |
| `Ctrl+S` | Toggle shuffle |
| `Ctrl+R` | Cycle repeat mode |
| `Ctrl+F` | Open search |
| `Ctrl+O` | Add files or playlists |
| `Ctrl+Shift+O` | Add folder |
| `Ctrl+E` | Open equalizer |
| `Ctrl+L` | Toggle now-playing/lyrics sidebar |
| `Ctrl+N` | Create playlist |
| `F9` | Toggle library sidebar |
| `F5` | Rescan library |
| `Ctrl+Q` | Quit |

## Terminal usage

```bash
./chordium-cli                      # open the terminal player
./chordium-cli ~/Music              # open and add a folder
./chordium-cli song.flac            # open and add/play a file
./chordium-cli scan ~/Music         # scan in the background and exit
./chordium-cli list                 # print every library entry
./chordium-cli list queen           # search library entries
./chordium-cli --help
./chordium-cli --version
```

The CLI is mouse-aware: it supports clicks, double-clicks, wheel scrolling, and clicking the progress bar.

### Terminal shortcuts

| Key | Action |
| --- | --- |
| `Space` | Play/pause |
| `n` / `p` | Next/previous |
| Arrow left/right | Seek 5 seconds |
| Shift+arrow left/right | Seek 30 seconds |
| `+` / `-` | Volume up/down |
| `m` | Mute |
| `s` | Toggle shuffle |
| `r` | Cycle repeat mode |
| `[` / `]` | Speed down/up |
| `Backspace` | Reset speed to 1x |
| Arrow up/down or `j`/`k` | Move |
| `g` / `G` | Top/bottom |
| `Enter` | Play selected track |
| `Tab` | Switch sidebar/list focus |
| `1`-`4` | Songs/favorites/recent/most played |
| `/` | Search |
| `Escape` | Clear search |
| `S` / `z` | Cycle sort/reverse sort |
| `o` | Add folder, file, or playlist |
| `R` | Rescan configured folders |
| `f` / `F` | Favorite selected/favorite playing track |
| `a` / `A` | Add to queue/play next |
| `c` | Clear queue |
| `P` / `N` | Add to playlist/create playlist |
| `x` | Remove selected track from playlist |
| `X` | Remove selected track from library |
| `D` | Delete selected playlist |
| `e` | Equalizer |
| `t` | Cycle sleep timer |
| `l` | Toggle lyrics |
| `b` | Toggle sidebar |
| `i` | Track information |
| `?` | Shortcut help |
| `q` | Quit |

Terminal equalizer mode: use arrow keys to select a band and adjust it, `p`/`P` to cycle presets, `0` or `f` for Flat, and `Space` to enable/disable the equalizer.

The CLI shows the lyrics pane at terminal widths of 100 columns or more.

## Supported formats

Chordium asks GStreamer to play anything the installed decoder plugins can decode. The scanner recognizes the following format families:

- **Common audio:** MP3, MP2, FLAC, Ogg, Opus, M4A/M4B, AAC, WAV, W64, WMA, AIFF, APE, WV, TTA, TAK, MPC, AC3, DTS, AU, CAF, AMR, DSF/DFF, and more
- **Containers:** MP4, MKV, WebM, OGV, AVI, MOV, FLV, WMV, ASF, 3GP, MPEG/TS, RM, MXF, and others
- **Tracker, chiptune, and MIDI:** MOD, XM, S3M, IT, SID, NSF, SPC, VGM, GBS, MID, and others
- **Playlists:** M3U, M3U8, PLS

Container formats are added only if they contain an audio stream and no video stream. Local playlist entries are imported; network URLs are not followed.

Decoder availability depends on the GStreamer plugins installed on the system. `gst-libav` / `gstreamer1-libav` and additional tracker/MIDI plugins are useful for formats not covered by the standard plugins.

## Lyrics

Place an enhanced or plain LRC file beside the audio file using the same base name:

```text
Music/
├── Artist - Song.flac
└── Artist - Song.lrc
```

Chordium loads the LRC automatically and scrolls it against the current playback position.

## Data locations

Chordium uses the standard GLib user directories:

| Purpose | Default Linux path |
| --- | --- |
| Settings | `~/.config/chordium/settings.ini` |
| Library | `~/.local/share/chordium/library.ini` |
| Playlists | `~/.local/share/chordium/playlists.ini` |
| Cover cache | `~/.cache/chordium/art/` |

The GUI and terminal player read and write the same files. The library warns that simultaneous GUI and CLI edits can overwrite each other; close both front ends before changing or copying these files manually.

## MPRIS

The GUI registers `org.mpris.MediaPlayer2.chordium`. The CLI registers `org.mpris.MediaPlayer2.chordium_cli` and reports itself as `Chordium (terminal)`.

You can inspect desktop integration with:

```bash
playerctl -l
playerctl play-pause
playerctl next
```

The GUI and CLI both implement raise, quit, play, pause, stop, next, previous, seek, position, volume, shuffle, and loop controls.

## Project layout

```text
src/
├── main.c       GTK application entry point
├── app.c        GTK/libadwaita window and actions
├── app.h
├── player.c     Shared GStreamer playback engine
├── player.h
├── library.c    Shared scanner, tags, cover art, and persistence
├── library.h
├── lyrics.c     Shared LRC parser
├── lyrics.h
├── mpris.c      Shared MPRIS2 D-Bus interface
├── mpris.h
├── track.c      GObject track model
└── track.h
cli/
└── cli.c        ncurses terminal front end
data/
├── org.example.Chordium.desktop
└── icons/
    ├── Designer.png
    └── hicolor/
```

## Troubleshooting

**No tracks are discovered**

Install the GStreamer plugin package for the file format, then rescan with `F5` in the GUI or `R` in the CLI.

**A format is shown in the library but cannot play**

Install the missing GStreamer plugin and restart Chordium. Container files are excluded if GStreamer discovers a video stream.

**Media keys do not work**

Verify that MPRIS is available on your session D-Bus:

```bash
playerctl -l
```

The GUI should appear as `chordium`; the CLI may appear as `chordium_cli`.

**GTK or libadwaita cannot be found**

Run the build again after installing the distribution development packages listed under [Installation](#installation). GStreamer runtime plugins are separate from development headers.

**Terminal layout is too narrow**

Increase the terminal to at least 100 columns to display the lyrics pane. The CLI remains usable at smaller widths.

## Contributing

Contributions are welcome. Before submitting a change:

1. Use `make` to confirm both targets compile.
2. Exercise both the GTK and CLI paths affected by the change.
3. Keep shared behavior in `src/` and avoid duplicating engine logic in the front ends.
4. Use the existing GLib/GObject and GStreamer conventions.

## License

Chordium is licensed under the **GNU Affero General Public License v3.0**. See [LICENSE](LICENSE).
