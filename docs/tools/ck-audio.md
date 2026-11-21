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
  - **Collapsible Interactive 10-Band Graphic Equalizer (`[EQ]` / `Ctrl+E`):** Collapsed by default; expands below the main deck with an **`EQ On`** toggle, 12 built-in presets (*Flat*, *Classical*, *Rock*, *Pop*, *Jazz*, *Full Bass*, *Full Bass & Treble*, *Headphones*, *Club*, *Live*, *Techno*, *Soft*), **`Save...`** / **`Delete`** custom user presets (persisted in `~/.config/ck-core/ck-audio.eq`), **Flat / Reset**, and a custom double-buffered **`XmDrawingArea`** equalizer canvas featuring:
    - A smooth real-time **composite frequency-response curve** (`20 Hz`–`20 kHz`) rendered above the faders.
    - 11 interactive vertical bar controls (**Preamp** + `60 Hz`, `170 Hz`, `310 Hz`, `600 Hz`, `1 kHz`, `3 kHz`, `6 kHz`, `12 kHz`, `14 kHz`, `16 kHz`) with **live numeric dB readouts** (`-12.0`..`+12.0 dB`), **live segmented real-time band energy meters** rising inside each trough during playback, and 3D Motif-beveled draggable thumbs (drag, mouse wheel `±1 dB`, or double-click to reset to `0.0 dB`).
  - **Collapsible Playlist Editor (`[PL]` / `Ctrl+P`):** Expanded by default; uses `XmEXTENDED_SELECT` multi-selection (`Delete` / `BackSpace` removes all selected tracks) with track numbering, durations (`[LIVE]` for streams), **`+ File`**, **`+ Folder`**, **`+ Bach`** (demo playlist), **`- Rem`**, **`Up`**, **`Down`**, **`Load...`**, and **`Save...`** (`.m3u` / `.m3u8` and `.pls`), plus **Sort** (*Title*, *Filename*, *Path*, *Duration*, *Reverse*, *Randomize*) and total playlist time.
- **Drag-and-Drop from `dtfile`:** Supports dropping audio files, `.mid` files, folders, or `.m3u`/`.pls` playlists directly onto the `ck-audio` window or playlist (via Xdnd v5 `text/uri-list` and Motif `XmDropSiteRegister`) to play or enqueue them.
- **Internet Radio / Icecast / Shoutcast Streaming (`File → Open URL...`, `Ctrl+U`) & `File → Demos & Radio...`:** Streams HTTP/HTTPS MP3/AAC/OGG/Opus Internet Radio via FFmpeg `libavformat` with automatic reconnect and live **ICY `StreamTitle`** marquee updates. **File → Demos & Radio...** opens a unified dialog offering the bundled 10-track public-domain J.S. Bach MIDI demo playlist alongside a curated directory of 13 independent, listener-supported music radio stations (SomaFM channels, Radio Paradise Main/Mellow/Rock, Nightride FM, and Venice Classic Radio).
- **Hardware Media Keys & `MPRIS2` D-Bus Control (`org.mpris.MediaPlayer2.ck_audio`):** Handles `XF86AudioPlay`, `XF86AudioPause`, `XF86AudioStop`, `XF86AudioNext`, and `XF86AudioPrev` keys, exposes the standard `org.mpris.MediaPlayer2` / `org.mpris.MediaPlayer2.Player` D-Bus interface (`Play`, `Pause`, `PlayPause`, `Stop`, `Next`, `Previous`, `Seek`, `Volume`, `Shuffle`, `LoopStatus`, `Metadata`, `PlaybackStatus`, `PropertiesChanged`), and supports mouse-wheel volume (`±5%`) over the main LCD, mouse-wheel seek (`±5 s`) over the seek bar, and `Left`/`Right` arrow `±5 s` (`Shift` `±30 s`) seeking.
- **Embedded Album Art, ReplayGain & Live CDE Palette Sync:** Parses `REPLAYGAIN_TRACK_GAIN` / `R128_TRACK_GAIN` tags (**Options → ReplayGain Normalization**, enabled by default), decodes embedded MP3/FLAC/M4A cover art (`AV_DISPOSITION_ATTACHED_PIC`) for display inside **Track Info (`Alt+3` / `Ctrl+I`)** and optionally inside the dynamic desktop icon (**Options → Album Art in Desktop Icon**), and watches `RESOURCE_MANAGER` / `CUSTOMIZE_DATA` `PropertyNotify` events to adapt LCD and icon accents live when switching CDE palettes without restarting.
- **Unified digital audio + General MIDI DSP pipeline:** Decodes `.mp3`, `.flac`, `.ogg`, `.opus`, `.wav`, `.m4a`, `.aac`, `.aiff`, `.au`, `.snd`, and `.wma` via FFmpeg (`libavformat`, `libavcodec`, `libswresample`) and synthesizes `.mid`, `.midi`, `.kar`, and `.rmi` via `libfluidsynth` into the same `48 kHz` stereo DSP pipeline so the 10-band Graphic EQ, Preamp, Volume, Stereo Balance, Spectrum Analyzer, and Oscilloscope work identically on both digital audio and MIDI tracks. Listens live to `~/.config/ck-core/midi.conf` (`inotify` + `_CK_MIDI_RELOAD_CONFIG`) for SoundFont changes from [`ck-sound`](ck-sound.md).
- **Adaptive & equal-power seamless crossfading (`Options → Smooth Crossfade`):** Supports **Adaptive (MIDI Sync / Short Audio, default)**, **Short (`1.5 s`)**, **Standard (`4.0 s`)**, and **Off (Gapless)**. In **Adaptive** mode, normal digital audio tracks use a crisp `1.5 s` equal-power crossfade, while **MIDI → MIDI** transitions analyze both tracks' tempo (BPM), note-on density, final cadence, and incoming first-note attack to synchronize the handover onto the outgoing beat grid, trim leading dead air (while preserving Program Change / CC setup), and decay the outgoing cadence smoothly beneath a clear on-beat incoming entry (`MIDI SYNC` badge).
- **Nine Bundled Classical MIDI Demo Playlists (Separated by Country & Composer)** — accessible in the dedicated **`Demo Playlists`** tab of **File → Demos & Radio...** (with curated independent radio stations in the separate **`Internet Radio`** tab, plus an **`Info...`** button enabled on the **`Demo Playlists`** tab that opens a scrollable dialog displaying all audio sources, typesetters, and Public Domain / CC0 / CC-BY-SA 3.0 licenses from `assets/midi/CREDITS.md`):
  - **`[Germany]` J.S. Bach — Baroque Masterworks (`assets/midi/bach-masterworks.m3u`, 10 tracks):** *Prelude No. 1 in C Major BWV 846*, *Minuets in G Major & G Minor BWV Anh. 114–115*, *Inventions Nos. 1, 8 & 13*, *Bourrée in E Minor BWV 996*, *Air on the G String BWV 1068*, *Jesu, Joy of Man's Desiring BWV 147*, and *Toccata and Fugue in D Minor BWV 565*.
  - **`[Czechia]` Bedřich Smetana — Romantic Masterworks (`assets/midi/smetana-masterworks.m3u`, 7 tracks):** *Vltava (Die Moldau)* (full 9-section programmatic arrangement with live tempo/meter shifts along the river), *Vyšehrad*, *The Bartered Bride* (*Overture*, *Polka*, *Furiant*, *Dance of the Comedians*), and *Salon Polka in F♯ Major, Op. 7 No. 1*.
  - **`[Austria]` W.A. Mozart — Classical Masterworks (`assets/midi/mozart-masterworks.m3u`, 9 tracks):** *Eine kleine Nachtmusik K. 525* (full 5:20), *Rondo Alla Turca K. 331* (full 4:15), *Symphony No. 40 in G Minor K. 550*, *Piano Sonata No. 16 in C Major K. 545*, *The Marriage of Figaro Overture K. 492*, *Clarinet Concerto Adagio K. 622* (full 5:50), *Piano Concerto No. 21 Andante K. 467*, and *Requiem: Dies Irae & Lacrimosa K. 626*.
  - **`[Japan]` Yatsuhashi Kengyō (`assets/midi/japan-yatsuhashi-kengyo.m3u`, 3 tracks):** *Rokudan no Shirabe*, *Midare*, and *Hachidan no Shirabe* (*Koto* & *Shakuhachi*).
  - **`[Japan]` Rentarō Taki (`assets/midi/japan-rentaro-taki.m3u`, 4 tracks):** *Kōjō no Tsuki (Moon over the Ruined Castle)*, *Hana*, *Hakone Hachi-ri*, and *Minuet in B Minor*.
  - **`[Japan]` Edo & Heian Classical Tradition (`assets/midi/japan-classical-tradition.m3u`, 4 tracks):** *Sakura Sakura*, *Etenraku (Gagaku)*, *Kuroda Bushi*, and *Edo Komoriuta*.
  - **`[China]` Abing / Hua Yanjun (`assets/midi/china-abing.m3u`, 4 tracks):** *Erquan Yingyue (Moon Reflected on Second Spring)*, *Ting Song*, *Han Chun Feng Qu*, and *Da Lang Tao Sha*.
  - **`[China]` Liu Tianhua (`assets/midi/china-liu-tianhua.m3u`, 4 tracks):** *Liang Xiao*, *Kong Shan Niao Yu (Birds Singing in Empty Mountain)*, *Bing Zhong Yin*, and *Guang Ming Xing*.
  - **`[China]` Tang / Ming / Qing Classical Tradition (`assets/midi/china-classical-tradition.m3u`, 4 tracks):** *Chun Jiang Hua Yue Ye (Moonlit River in Spring)*, *Mo Li Hua (Jasmine Flower)*, *Gao Shan Liu Shui*, and *Yu Zhou Chang Wan*.
- **Classic Winamp ergonomics:** Instant **Jump to Track (`J`)** live-filter dialog, **Track Info (`Alt+3` / `Ctrl+I`)** inspector, single-instance X11 IPC (`_CK_AUDIO_SINGLETON`) with `--enqueue` and `--new-window`, and high-resolution `32×32`–`96×96` dynamic CDE desktop icons displaying the live `MM:SS` clock above 8 segmented spectrum analyzer bars.

## Menus and shortcuts

| Action | Menu item | Shortcut |
| --- | --- | --- |
| Open audio or MIDI file | **File → Open Audio / MIDI File...** | `Ctrl+O` |
| Open Internet Radio / stream URL | **File → Open URL...** | `Ctrl+U` |
| Add file to playlist | **File → Add File to Playlist...** | `L` |
| Add folder to playlist | **File → Add Folder to Playlist...** | — |
| Open Demos & Internet Radio dialog | **File → Demos & Radio...** | — |
| Inspect track metadata & album art | **File → Track Info...** | `Ctrl+I` / `Alt+3` |
| Exit player | **File → Exit** | `Ctrl+Q` |
| Previous / Play / Pause / Stop / Next | **Play → ...** | `Z` / `X` / `C` (`Space`) / `V` / `B` or `XF86Audio*` |
| Seek `±5 s` (`Shift`: `±30 s`) | Keyboard / seek wheel | `Left` / `Right` |
| Jump to Track quick search | **Play → Jump to Track...** | `J` |
| Remove selected playlist track(s) | **Playlist → Remove Selected** | `Delete` / `BackSpace` |
| Toggle 10-Band Equalizer | **View → 10-Band Equalizer** (or **`[EQ]`**) | `Ctrl+E` |
| Toggle Playlist Editor | **View → Playlist Editor** (or **`[PL]`**) | `Ctrl+P` |
| Cycle Spectrum / Oscilloscope / Off | **View → Visualizer → ...** (or click LCD visualizer) | — |
| Toggle Elapsed / Remaining clock | **View → Show Remaining Time** (or click LCD clock) | — |
| Toggle Shuffle / Repeat | **Options → Shuffle / Repeat → ...** | `S` / `R` |
| Smooth Crossfade (`Adaptive` / `1.5 s` / `4.0 s` / `Off`) | **Options → Smooth Crossfade → ...** | — |
| ReplayGain loudness normalization | **Options → ReplayGain Normalization** | — |
| Show embedded album art in icon | **Options → Album Art in Desktop Icon** | — |

## Command-line options and persistence

```sh
ck-audio [--new-window] [--enqueue] [--demo] [-session <session_id>] [<file-or-playlist>...] [Xt options...]
```

- `--enqueue` (`-e`): Append `<file-or-playlist>` to the running `ck-audio` playlist without interrupting current playback.
- `--demo`: Load and immediately start playing the bundled 10-track J.S. Bach Masterworks playlist.
- `--new-window`: Start an independent player window instead of forwarding to the running singleton.
- **Configuration & session state:**
  - `~/.config/ck-core/ck-audio.conf`: persists volume, balance, shuffle, repeat mode, visualizer mode, remaining-time toggle, ReplayGain toggle, album-art icon toggle, crossfade mode, `[EQ]`/`[PL]` visibility, EQ enabled/preamp/10 bands, and active track index.
  - `~/.config/ck-core/ck-audio.eq`: persists user-saved custom 10-band equalizer presets.
  - `~/.config/ck-core/ck-audio.m3u`: persists the active playlist across launches.
  - CDE session (`DtSessionSavePath` / `DtSessionRestorePath`): saves and restores window geometry, panel visibility, volume, crossfade mode, and active track.
