---
title: MIDI Player (ck-midi)
sidebar_label: MIDI Player
description: Single-instance Windows 95-style Motif General MIDI player with FluidSynth wavetable synthesis, ALSA hardware MIDI routing, collapsible 16-channel monitor, dynamic desktop icons, and virtual synth daemon mode.
---

# MIDI Player (`ck-midi`)

`ck-midi` (`CkMidi` X application class, window title **MIDI Player**) is a compact Windows 95-inspired General MIDI sequence player for CK Core CDE. It plays Standard MIDI Files (`SMF` Format `0`, `1`, and `2`, `.mid` / `.midi` / `.kar`) as well as RIFF-wrapped `RMID` (`.rmi`) files through either built-in `libfluidsynth` SoundFont synthesis or external ALSA Sequencer (`snd_seq`) MIDI hardware.

![MIDI Player with 16-channel General MIDI velocity monitor expanded](../images/ck-midi-1.png)

## Key features

- **Single-instance desktop integration (`_CK_MIDI_SINGLETON`):** Double-clicking another `.mid` file in `dtfile` forwards the path to the running `ck-midi` window, raises it, and switches tracks cleanly instead of layering overlapping sequences on the same MIDI channels (pass `--new-window` to force a separate instance).
- **Realtime configuration listener & zero-gap backend hot-swap (`inotify` + `_CK_MIDI_RELOAD_CONFIG`):** Every open `ck-midi` window registers a live config-change listener (`inotify` via `XtAppAddInput` on `~/.config/ck-core` and `~/.local/share/ck-core/soundfonts` plus multi-window `_CK_MIDI_CLIENT` X11 broadcasts). Activating a different SoundFont, output backend, hardware MIDI port, or Gain/Reverb/Chorus setting in [`ck-sound`](ck-sound.md) updates all open `ck-midi` windows immediately; during active or looped playback, new `.sf2`/`.sf3` banks decode on a background worker thread without stalling playback or the UI and swap in seamlessly while preserving playback position, channel patches/controllers, and held notes.
- **Collapsible 16-Channel GM Monitor (`Show Channels` / `Hide Channels` & `Ctrl+M`):** Opens in a compact single-row transport layout by default (`Show Channels`), which also serves as the enforced minimum window height (`WM_NORMAL_HINTS` `PMinSize`). Clicking **Show Channels** (or **View → 16-Channel GM Monitor**, `Ctrl+M`) or pulling the compact window downward expands the window to display Channels `1`–`16` (`Ch 10` percussion kit), live General MIDI patch names, decaying note-velocity bars, and clickable **`[M]`** (Mute) and **`[S]`** (Solo) toggles without stretching the transport buttons; shrinking the window below the minimum height required to render all 16 channels cleanly automatically disables the channel view and snaps the window back to compact default height. Both the 4-line status readout and the 16-channel monitor render through off-screen `Pixmap` backbuffers (`XmStringDraw` + atomic `XCopyArea` with `NorthWestGravity` and dirty-state gating) for zero-flicker updates on both X11 and Wayland.
- **Track Info & Karaoke Lyrics:** Reads SMF `0xFF 0x03` sequence titles, `0xFF 0x02` copyright notices, and time-aligned `0xFF 0x01` / `0xFF 0x05` text/lyric events in both the main LCD status panel and **View → Track Info & Lyrics...**.
- **High-resolution dynamic CDE desktop icon:** Queries `WM_ICON_SIZE` (`32×32`, `48×48`, `64×64`, `96×96`) and publishes live `WM_HINTS` pixmaps showing a pixel-digital `MM:SS` playback clock above segmented equalizer bars whenever minimized or when `dtwm`'s **Show Icons for Open Windows** setting is active; reverts to the static symbolic synthesizer icon when stopped.
- **Opt-in Virtual MIDI Synth Daemon (`ck-midi --daemon`):** Registers a writable `"CK Core Synth"` ALSA Sequencer / PipeWire port (`SND_SEQ_PORT_TYPE_MIDI_GM | SND_SEQ_PORT_TYPE_SYNTHESIZER`) backed by `libfluidsynth` so games (DOSBox, ScummVM) and external sequencers can stream live MIDI events without manual daemon configuration.
- **Headless resilience:** On headless test servers or VMs without an active audio output device, `ck-midi` falls back automatically to an internal timed PCM render sink (`FluidSynth (Headless)`) so transport scrubbing, channel meters, and dynamic icons continue operating cleanly.

## Menus and shortcuts

| Menu item | Description | Shortcut |
| --- | --- | --- |
| **File → Open MIDI File...** | Open a `.mid`, `.midi`, `.kar`, or `.rmi` sequence | `Ctrl+O` |
| **File → Play Demo: Canyon Horizon** | Play the bundled CC0 5-track synth-fusion demo | — |
| **File → Play Demo: Bach Prelude in C** | Play the bundled Public Domain *Prelude in C Major (BWV 846)* | — |
| **File → Exit** | Stop all notes and exit | `Ctrl+Q` |
| **View → 16-Channel GM Monitor** | Show or hide the 16-channel velocity, patch, Mute, and Solo panel | `Ctrl+M` |
| **View → Track Info & Lyrics...** | Inspect SMF format, tempo, copyright, and timestamped lyrics | — |
| **Options → Loop Playback** | Automatically restart the sequence when it reaches the end | — |
| **Options → Sound & MIDI Settings...** | Open [`ck-sound`](ck-sound.md) on the **MIDI** tab | — |
| **Options → Audio Volume Mixer...** | Open [`ck-mixer`](ck-mixer.md) | — |
| **Help → About MIDI Player...** | Open the standard CK Core tabbed About dialog | — |

## Command-line options and persistence

```sh
ck-midi [--new-window] [--daemon] [-session <session_id>] [<file.mid>] [Xt options...]
```

- `--new-window`: Start an independent player window instead of forwarding `<file.mid>` to an existing instance.
- `--daemon`: Run headlessly as the `"CK Core Synth"` ALSA Sequencer virtual General MIDI port; reloads `~/.config/ck-core/midi.conf` on `SIGHUP`.
- **Configuration & session state:**
  - `~/.config/ck-core/ck-midi.view`: persists `show_channels` and `loop`.
  - `~/.config/ck-core/midi.conf`: shared output routing and SoundFont configuration managed by [`ck-sound`](ck-sound.md).
  - CDE session (`DtSessionSavePath` / `DtSessionRestorePath`): saves and restores window geometry, `show_channels`, `loop`, loaded `file`, and playback position (`pos_ms`).
