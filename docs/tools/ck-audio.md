---
title: Audio Player (ck-audio)
sidebar_label: Audio Player
description: Winamp-inspired native CK Core Motif audio and MIDI player with collapsible 10-band graphic equalizer, playlist editor (.m3u/.pls), smooth equal-power crossfading, real-time spectrum/oscilloscope visualizer, high-resolution dynamic desktop icons, and a bundled 10-track public-domain J.S. Bach MIDI demo playlist.
---

# Audio Player (`ck-audio`)

`ck-audio` (`CkAudio` X application class, window title **Audio Player**) is a native CK Core Motif audio and music player inspired by classic **Winamp 2.x** and [`ck-midi`](ck-midi.md). Rather than bitmap skinning, every slider, transport button, equalizer band, and playlist control uses authentic **CK Core Motif (`libXm.so.9`)** widgets styled by the active CDE color palette, combined with a flicker-free double-buffered LCD readout and visualizer.

![Audio Player with 10-band graphic equalizer and J.S. Bach Masterworks playlist expanded](../images/ck-audio-1.png)

*Captured from a freshly built `ck-audio` process linked against CK Core Motif ABI 9 (`52701a68e60f`) under CK Core CDE (`04e8d6413d3e`).*

## Key features

- **Classic Winamp layout in a single collapsible Motif window:**
  - **Main Player Deck:** Double-buffered sunken LCD readout with a large clickable `MM:SS` pixel-digital clock (**Elapsed** / **Remaining** `-MM:SS`), clickable **16-Band Spectrum Analyzer** (with peak-hold dots) / **Stereo Oscilloscope** / **Off** visualizer, marquee-scrolling track title, and live codec/bitrate/BPM/sample-rate/channel badges; native `XmScale` **Volume** (`0%`–`100%`), **Stereo Balance** (`L`–`Center`–`R` with center detent), and full-width seek scrubber; transport buttons (`|<<`, `Play`, `Pause`, `Stop`, `>>|`, `Open...`) plus `Shuffle`, `Repeat`, **`[EQ]`**, and **`[PL]`** toggles.
  - **Collapsible 10-Band Graphic Equalizer (`[EQ]` / `Ctrl+E`):** Collapsed by default; expands below the main deck with an **`EQ On`** toggle, 12 built-in presets (*Flat*, *Classical*, *Rock*, *Pop*, *Jazz*, *Full Bass*, *Full Bass & Treble*, *Headphones*, *Club*, *Live*, *Techno*, *Soft*), **Flat / Reset**, vertical **Preamp** (`-12 dB`..`+12 dB`), and 10 vertical peaking biquad frequency bands (`60 Hz`, `170 Hz`, `310 Hz`, `600 Hz`, `1 kHz`, `3 kHz`, `6 kHz`, `12 kHz`, `14 kHz`, `16 kHz`).
  - **Collapsible Playlist Editor (`[PL]` / `Ctrl+P`):** Expanded by default; includes `XmScrolledList` track numbering and durations, **`+ File`**, **`+ Folder`**, **`+ Bach`** (demo playlist), **`- Rem`**, **`Up`**, **`Down`**, **`Load...`**, and **`Save...`** (`.m3u` / `.m3u8` and `.pls`), plus **Sort** (*Title*, *Filename*, *Path*, *Duration*, *Reverse*, *Randomize*) and total playlist time.
- **Unified digital audio + General MIDI DSP pipeline:** Decodes `.mp3`, `.flac`, `.ogg`, `.opus`, `.wav`, `.m4a`, `.aac`, `.aiff`, `.au`, `.snd`, and `.wma` via FFmpeg (`libavformat`, `libavcodec`, `libswresample`) and synthesizes `.mid`, `.midi`, `.kar`, and `.rmi` via `libfluidsynth` into the same `48 kHz` stereo DSP pipeline so the 10-band Graphic EQ, Preamp, Volume, Stereo Balance, Spectrum Analyzer, and Oscilloscope work identically on both digital audio and MIDI tracks. Listens live to `~/.config/ck-core/midi.conf` (`inotify` + `_CK_MIDI_RELOAD_CONFIG`) for SoundFont changes from [`ck-sound`](ck-sound.md).
- **Smooth equal-power seamless crossfading (`Options → Smooth Crossfade`):** Supports **Off (Gapless)**, **Short (`1.5 s`)**, and **Standard (`4.0 s`, default)** equal-power cosine/sine crossfades triggered both automatically at the end of each track and on manual track switches (`>>|`, `|<<`, or playlist double-click).
- **Bundled 10-track Public-Domain J.S. Bach Masterworks demo playlist (`assets/midi/bach-masterworks.m3u`):** Pre-loaded automatically on first launch (or via **File → Load Demo Playlist: J.S. Bach Masterworks** / **`+ Bach`**):
  1. *Prelude No. 1 in C Major, BWV 846*
  2. *Minuet in G Major, BWV Anh. 114*
  3. *Minuet in G Minor, BWV Anh. 115*
  4. *Invention No. 1 in C Major, BWV 772*
  5. *Invention No. 8 in F Major, BWV 779*
  6. *Invention No. 13 in A Minor, BWV 784*
  7. *Bourrée in E Minor, BWV 996*
  8. *Air on the G String (Suite No. 3), BWV 1068*
  9. *Jesu, Joy of Man's Desiring, BWV 147*
  10. *Toccata and Fugue in D Minor, BWV 565*
- **Classic Winamp ergonomics:** Instant **Jump to Track (`J`)** live-filter dialog, **Track Info (`Alt+3` / `Ctrl+I`)** inspector, single-instance X11 IPC (`_CK_AUDIO_SINGLETON`) with `--enqueue` and `--new-window`, and high-resolution `32×32`–`96×96` dynamic CDE desktop icons displaying the live `MM:SS` clock above 8 segmented spectrum analyzer bars.

## Menus and shortcuts

| Action | Menu item | Shortcut |
| --- | --- | --- |
| Open audio or MIDI file | **File → Open Audio / MIDI File...** | `Ctrl+O` |
| Add file to playlist | **File → Add File to Playlist...** | `L` |
| Add folder to playlist | **File → Add Folder to Playlist...** | — |
| Load J.S. Bach demo playlist | **File → Load Demo Playlist: J.S. Bach Masterworks** | — |
| Inspect track metadata | **File → Track Info...** | `Ctrl+I` / `Alt+3` |
| Exit player | **File → Exit** | `Ctrl+Q` |
| Previous / Play / Pause / Stop / Next | **Play → ...** | `Z` / `X` / `C` (`Space`) / `V` / `B` |
| Jump to Track quick search | **Play → Jump to Track...** | `J` |
| Toggle 10-Band Equalizer | **View → 10-Band Equalizer** (or **`[EQ]`**) | `Ctrl+E` |
| Toggle Playlist Editor | **View → Playlist Editor** (or **`[PL]`**) | `Ctrl+P` |
| Cycle Spectrum / Oscilloscope / Off | **View → Visualizer → ...** (or click LCD visualizer) | — |
| Toggle Elapsed / Remaining clock | **View → Show Remaining Time** (or click LCD clock) | — |
| Toggle Shuffle / Repeat | **Options → Shuffle / Repeat → ...** | `S` / `R` |
| Smooth Crossfade (`Off` / `1.5 s` / `4.0 s`) | **Options → Smooth Crossfade → ...** | — |

## Command-line options and persistence

```sh
ck-audio [--new-window] [--enqueue] [--demo] [-session <session_id>] [<file-or-playlist>...] [Xt options...]
```

- `--enqueue` (`-e`): Append `<file-or-playlist>` to the running `ck-audio` playlist without interrupting current playback.
- `--demo`: Load and immediately start playing the bundled 10-track J.S. Bach Masterworks playlist.
- `--new-window`: Start an independent player window instead of forwarding to the running singleton.
- **Configuration & session state:**
  - `~/.config/ck-core/ck-audio.conf`: persists volume, balance, shuffle, repeat mode, visualizer mode, remaining-time toggle, crossfade mode, `[EQ]`/`[PL]` visibility, EQ enabled/preamp/10 bands, and active track index.
  - `~/.config/ck-core/ck-audio.m3u`: persists the active playlist across launches.
  - CDE session (`DtSessionSavePath` / `DtSessionRestorePath`): saves and restores window geometry, panel visibility, volume, crossfade mode, and active track.
