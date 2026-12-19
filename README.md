<h1 align="center">Chordium</h1>

<p align="center">
  A modern, fully offline music player built with <b>GTK 4</b>, <b>libadwaita</b> and <b>GStreamer</b>.
</p>

<p align="center">
  <img alt="GTK 4" src="https://img.shields.io/badge/GTK-4.12%2B-4a86cf">
  <img alt="libadwaita" src="https://img.shields.io/badge/libadwaita-1.4%2B-62a0ea">
  <img alt="Language" src="https://img.shields.io/badge/language-C-555555">
  <img alt="License" src="https://img.shields.io/badge/license-GPL--3.0-blue">
</p>

---

## Features

| Area | What you get |
| --- | --- |
| **Playback** | Gapless playback, shuffle, repeat (off / all / one), play-next and queue, seek bar, volume and mute |
| **Sound** | 10-band equalizer with presets, speed control 0.5×–2× (pitch preserved), automatic ReplayGain, sleep timer with fade-out |
| **Library** | Background scanning, tags and cover art (embedded or `cover.jpg`), favorites, play counts, recently added, search, sortable columns |
| **Browsing** | Songs, Favorites, Recently Added, Most Played, Artists, Albums, Playlists |
| **Playlists** | Create, delete, add or remove tracks, import `.m3u`, `.m3u8` and `.pls` |
| **Lyrics** | Synced scrolling lyrics from `song.lrc` next to `song.mp3` |
| **Desktop** | MPRIS (media keys, GNOME/KDE controls, `playerctl`), drag and drop, light/dark theme |

> Chordium has no online features: no streaming, radio, accounts or telemetry.

## Install

### Dependencies

<details open>
<summary><b>Arch Linux</b></summary>

```bash
sudo pacman -S --needed base-devel pkgconf gtk4 libadwaita bear \
  gstreamer gst-plugins-base gst-plugins-good gst-plugins-bad gst-plugins-ugly gst-libav
```
</details>

<details>
<summary><b>Debian / Ubuntu</b></summary>

```bash
sudo apt install build-essential pkg-config bear libgtk-4-dev libadwaita-1-dev \
  libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
  gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly gstreamer1.0-libav
```
</details>

<details>
<summary><b>Fedora</b></summary>

```bash
sudo dnf install gcc make pkgconf bear gtk4-devel libadwaita-devel \
  gstreamer1-devel gstreamer1-plugins-base-devel \
  gstreamer1-plugins-good gstreamer1-plugins-bad-free gstreamer1-plugins-ugly gstreamer1-libav
```
</details>

### Build and run

```bash
git clone https://github.com/rashedheydari2001/Chordium.git
cd Chordium
bear -- make          # bear writes compile_commands.json for clangd / VS Code
./chordium            # or: ./chordium ~/Music    ./chordium song.flac    ./chordium playlist.m3u
```

Optional system install:

```bash
sudo make install     # installs the binary and the .desktop file under /usr/local
```

> **Bear 2.x** (older distros) uses `bear make` without the `--`.

## Usage

- Click **+** in the header bar to add files, folders or playlists, or drop them onto the window.
- Double-click a track to play it. Right-click for the track menu (queue, favorite, playlist, track info).
- Open the **now playing** panel (`Ctrl+L`) for large cover art and lyrics.
- Folders you add are rescanned at startup. Press `F5` to rescan manually.

### Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `Ctrl+Space` | Play / pause |
| `Ctrl+←` / `Ctrl+→` | Previous / next track |
| `Alt+←` / `Alt+→` | Seek −10 s / +10 s |
| `Ctrl+↑` / `Ctrl+↓` | Volume up / down |
| `Ctrl+M` | Mute |
| `Ctrl+S` / `Ctrl+R` | Shuffle / repeat |
| `Ctrl+F` | Search (or just start typing) |
| `Ctrl+O` / `Ctrl+Shift+O` | Add files / add folder |
| `Ctrl+E` | Equalizer |
| `Ctrl+L` | Now playing and lyrics |
| `Ctrl+N` | New playlist |
| `F9` | Toggle library sidebar |
| `F5` | Rescan library |
| `Ctrl+Q` | Quit |

## Supported formats

Chordium plays anything GStreamer can decode. It scans these file types:

- **Audio:** mp3, mp2, flac, ogg, oga, opus, spx, m4a, m4b, aac, wav, w64, wma, aiff, ape, wv, tta, tak, mpc, ac3, eac3, dts, au, caf, amr, ra, dsf, dff, voc and more
- **Tracker, chiptune and MIDI:** mid, mod, xm, s3m, it, sid, nsf, spc, vgm, gbs, and others (need extra decoders such as libopenmpt, gme or fluidsynth)
- **Audio in containers:** mp4, mkv, webm, ogv, avi, mov, flv, wmv, asf, 3gp, ts, mpg. Only files with **no video stream** are added.
- **Playlists:** m3u, m3u8, pls (local paths only; network URLs are skipped)

The `gst-libav` package lets GStreamer use FFmpeg's decoders, which covers most of the list above.

## Where data is stored

| Path | Contents |
| --- | --- |
| `~/.config/chordium/settings.ini` | Volume, equalizer, speed, theme, window size, library folders |
| `~/.local/share/chordium/library.ini` | Track list, favorites, play counts |
| `~/.local/share/chordium/playlists.ini` | Your playlists |
| `~/.cache/chordium/art/` | Extracted cover art |

## Troubleshooting

<details>
<summary><b>"No new music found" or files won't play</b></summary>

Chordium reads and decodes audio through GStreamer. Install the codec packages for your distribution (see **Install** above), then restart Chordium and add the files again.
</details>

<details>
<summary><b>Media keys do nothing</b></summary>

Media keys use MPRIS over the session D-Bus. Check that your desktop or `playerctl` can see the player: `playerctl -l` should list `chordium`.
</details>

## Project layout

```text
src/
├── main.c       application entry point
├── app.c        window, library views, playback logic, actions
├── player.c     GStreamer engine (playbin, equalizer, speed, gapless)
├── library.c    background scanner, tags, cover art, persistence
├── lyrics.c     .lrc parser
├── mpris.c      MPRIS D-Bus interface
└── track.c      track model
data/
└── org.example.Chordium.desktop
```

## Roadmap

- [ ] Tag editing
- [ ] Queue view and reordering
- [ ] Playlist export (M3U) and manual track order
- [ ] Crossfade
- [ ] Mini-player mode

## License

GPL-3.0-or-later. Add a `LICENSE` file with the GPL text before publishing.
