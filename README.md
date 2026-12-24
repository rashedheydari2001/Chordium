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
| **Playback** | Gapless playback, shuffle, repeat (stop at the end / loop the list / repeat one; the list loops by default), Next at the end of the list starts again from the first song, play-next and queue, seek bar, volume and mute |
| **Sound** | 10-band equalizer with presets, speed control 0.5×–2× (pitch preserved), automatic ReplayGain, sleep timer with fade-out |
| **Library** | Background scanning, tags and cover art (embedded or `cover.jpg`), favorites, play counts, recently added, search, sortable columns |
| **Cover art** | Cropped square album art in the player bar and now-playing panel |
| **Song list** | A music symbol beside each row, in order ♩ ♪ ♫ ♬, repeating until the list ends (one music font, every symbol the same size and centered on its row; a symbol your fonts cannot draw is skipped). The `#` column hides itself when no song has a track number |
| **Look** | One icon style everywhere: same color, same visibility; a control that is on (shuffle, repeat, speed, sleep timer, equalizer) gets a soft highlight, its icon color never changes |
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
sudo pacman -S --needed base-devel pkgconf gtk4 libadwaita bear ncurses \
  gstreamer gst-plugins-base gst-plugins-good gst-plugins-bad gst-plugins-ugly gst-libav
```
</details>

<details>
<summary><b>Debian / Ubuntu</b></summary>

```bash
sudo apt install build-essential pkg-config bear libgtk-4-dev libadwaita-1-dev libncurses-dev \
  libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
  gstreamer1.0-plugins-good gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly gstreamer1.0-libav
```
</details>

<details>
<summary><b>Fedora</b></summary>

```bash
sudo dnf install gcc make pkgconf bear gtk4-devel libadwaita-devel ncurses-devel \
  gstreamer1-devel gstreamer1-plugins-base-devel \
  gstreamer1-plugins-good gstreamer1-plugins-bad-free gstreamer1-plugins-ugly gstreamer1-libav
```
</details>

### Build and run

```bash
git clone https://github.com/<your-user>/Chordium.git
cd Chordium
bear -- make          # builds both programs; bear writes compile_commands.json for clangd / VS Code
./chordium            # graphical player   (or: ./chordium ~/Music   ./chordium song.flac)
./chordium-cli        # terminal player
```

Only want the terminal version (no GTK needed)? `make cli`. Only the GUI? `make gui`.

Optional system install:

```bash
sudo make install     # installs chordium, chordium-cli and the .desktop file under /usr/local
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

## Chordium-cli (terminal version)

A full-screen terminal player with the same engine, library, playlists, equalizer and settings as the graphical app, so changes in one show up in the other.

```bash
chordium-cli                       # open the player
chordium-cli ~/Music               # add a folder, then play
chordium-cli song.flac             # add and play one file
chordium-cli scan ~/Music          # add music without opening the UI
chordium-cli list queen            # print library entries matching "queen"
```

Press `?` inside the player for the shortcut list. Mouse works too: click, double-click to play, scroll wheel, and click the progress bar to seek.

| Key | Action |
| --- | --- |
| `Space` | Play / pause |
| `n` / `p` | Next / previous |
| `←` / `→` (Shift: ×6) | Seek −5 s / +5 s (−30 s / +30 s) |
| `+` / `-`, `m` | Volume, mute |
| `s`, `r` | Shuffle, repeat (stop / loop list / one). Moving past either end of the list wraps around |
| `[` / `]`, `Backspace` | Speed down / up, reset speed |
| `↑` `↓` / `j` `k`, `g` / `G` | Move, jump to top / bottom |
| `Enter` | Play the selected track |
| `Tab`, `1`-`4` | Switch pane, jump to Songs / Favorites / Recent / Most Played |
| `/`, `Esc` | Search as you type, clear |
| `S`, `z` | Cycle sort column, reverse order |
| `o` | Add a folder, file or playlist (`Tab` completes paths) |
| `R` | Rescan library folders |
| `f` / `F` | Favorite selected / favorite playing |
| `a` / `A` / `c` | Add to queue / play next / clear queue |
| `P` / `N` | Add to playlist / new playlist |
| `x` / `X` / `D` | Remove from playlist / from library / delete playlist |
| `e`, `t` | Equalizer, sleep timer |
| `l`, `b`, `i` | Lyrics pane, sidebar, track info |
| `?`, `q` | Help, quit |

Media keys work here as well (MPRIS), and a terminal at least 100 columns wide shows the lyrics pane.

> The GUI and the terminal app write the same library file. You can run both, but the one you close last wins if both changed the library.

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
├── main.c       GTK application entry point
├── app.c        GTK window, library views, playback logic, actions
├── player.c     GStreamer engine (playbin, equalizer, speed, gapless)   [shared]
├── library.c    background scanner, tags, cover art, persistence        [shared]
├── lyrics.c     .lrc parser                                             [shared]
├── mpris.c      MPRIS D-Bus interface                                   [shared]
└── track.c      track model                                             [shared]
cli/
└── cli.c        ncurses terminal front-end (chordium-cli)
data/
├── org.example.Chordium.desktop
└── icons/       app icon (Designer.png = original, hicolor/ = installed sizes)
                 + scalable/actions: matching equalizer and speed icons
```

## Roadmap

- [ ] Tag editing
- [ ] Queue view and reordering
- [ ] Playlist export (M3U) and manual track order
- [ ] Crossfade
- [ ] Mini-player mode
- [ ] Cover art in the terminal app

## License

GPL-3.0-or-later. Add a `LICENSE` file with the GPL text before publishing.
