---
title: Sound & MIDI Control Panel (ck-sound)
sidebar_label: Sound & MIDI
description: Windows 95 Multimedia-Properties-style Motif control panel for General MIDI output routing, SoundFont bank management and verified downloads, virtual MIDI port synthesis, and master audio controls.
---

# Sound & MIDI Control Panel (`ck-sound`)

`ck-sound` (`CkSound` X application class, window title **Sound & MIDI**) is CK Core CDE's Motif control panel for General MIDI synthesis, external hardware MIDI routing, SoundFont (`.sf2` / `.sf3`) bank management, and quick master playback controls across **CDE (Wayland)** and **CDE (X11 / XLibre)**.

![Sound & MIDI Control Panel showing MIDI output routing and SoundFont bank list](../images/ck-sound-1.png)

## Tabs and capabilities

| Tab | CLI `--tab` value | Controls |
| --- | --- | --- |
| **MIDI** | `midi` | Selects MIDI playback routing (**Auto**, **Built-in Wavetable Synth**, or **Specific ALSA / PipeWire MIDI Port**), manages General MIDI SoundFont banks (`.sf2` / `.sf3`) with one-click verified HTTPS downloads and custom file import, adjusts Reverb, Chorus, and Synth Gain (`10%`–`200%`), plays a built-in General MIDI **Test MIDI** progression, and toggles the session **Virtual MIDI Port (`CK Core Synth`)** daemon. |
| **Audio** | `audio` | Displays the primary ALSA playback device, provides a **Master Playback Volume** slider and **Mute** toggle when hardware mixer elements exist, and offers one-click launchers for [`ck-mixer`](ck-mixer.md), [`ck-midi`](ck-midi.md), and `dtstyle` System Bell settings. |

## Hardware vs. software MIDI routing

Unlike standard desktop GStreamer players that decode `.mid` files exclusively to software PCM, `ck-sound` and [`ck-midi`](ck-midi.md) share `$XDG_CONFIG_HOME/ck-core/midi.conf` (`~/.config/ck-core/midi.conf`) with three routing modes:

1. **Auto (`output_mode=auto`, default):** Inspects writable ALSA Sequencer (`snd_seq`) ports at playback start. When a physical external interface (`SND_SEQ_PORT_TYPE_HARDWARE`, such as a USB-MIDI cable or external Roland/Yamaha tone module) is connected, real MIDI events and `GM System On` SysEx messages stream directly to hardware; when no hardware MIDI port is attached, playback renders automatically in-process through `libfluidsynth`.
2. **Built-in Wavetable Synth (`output_mode=fluidsynth`):** Always synthesizes through `libfluidsynth` using the active `.sf2` or Ogg-compressed `.sf3` SoundFont bank.
3. **Specific ALSA / PipeWire MIDI Port (`output_mode=alsa_seq`):** Streams MIDI events to a user-chosen `client:port` destination (recording both port address and port name so USB re-enumeration preserves the selection).

Activating a SoundFont (**Set Active** or double-clicking a row), completing a catalog **Download...**, importing or removing a custom bank, switching **Output Mode** or **MIDI Port**, or adjusting **Reverb**, **Chorus**, **Synth Gain**, or **Enable Virtual MIDI Port** immediately saves `midi.conf`, updates or reloads `ck-midi --daemon`, and broadcasts `_CK_MIDI_RELOAD_CONFIG` to every open [`ck-midi`](ck-midi.md) window (`_CK_MIDI_CLIENT`) so SoundFont and backend changes are heard in realtime—even while a MIDI track is playing in a loop. **Apply** and **OK** also persist the full configuration on demand.

## SoundFont catalog and verified downloads

`ck-sound` merges four SoundFont locations into a single list—bundled banks (`<prefix>/share/ck-core/soundfonts/`), user downloads (`~/.local/share/ck-core/soundfonts/`), host system directories (`/usr/share/sounds/sf2`, `/usr/share/sounds/sf3`, `/usr/share/soundfonts`), and custom user-added paths (`~/.config/ck-core/soundfonts.list`)—alongside a built-in DFSG-free downloadable catalog. Entries keep a fixed, invariant list order (the curated catalog slots stay in place before and after downloading, activating, or removing a bank, followed by alphabetically sorted non-catalog system banks and user-added custom paths):

| SoundFont | Format & Approx. Size | License | Delivery |
| --- | --- | --- | --- |
| **`TimGM6mb.sf2`** | `.sf2` (~5.7 MB) | GPL-2.0 | Staged via `./download_soundfont.sh` (`make stage-soundfont`) or 1-click download |
| **`FluidR3Mono_GM.sf3`** | `.sf3` (~18.7 MB download) | MIT | 1-click download or host auto-detect |
| **`MuseScore_General.sf3`** | `.sf3` (~38 MB) | MIT | 1-click download or host auto-detect |
| **`FluidR3_GM.sf2`** | `.sf2` (~135 MB download) | MIT | 1-click download or host auto-detect |
| **`OPL-3_FM_128M.sf2`** | `.sf2` (~105 MB download) | CC-BY-SA-4.0 | 1-click download or host auto-detect |

Every catalog download streams to a temporary `.part` file over `libcurl` with a cancellable Motif progress dialog, verifies the pinned **SHA-256** digest and `RIFF....sfbk` header, and atomically installs into `~/.local/share/ck-core/soundfonts/` without requiring root privileges.

## Command-line options and persistence

```sh
ck-sound [--tab midi|audio] [-session <session_id>] [Xt options...]
ck-sound --bell [vol_pct] [pitch_hz] [duration_ms] [tone|midi] [gm_program]
```

- **Headless system bell & General MIDI chime (`--bell`):** Used by CDE Style Manager (**Beep** dialog **Test** button and live sliders) and by `dtwm-wayland` / `dtwm` (`XkbBellNotify` and `xdg_system_bell_v1`) to render either a click-free raised-cosine tone or a General MIDI note (via external ALSA MIDI / `"CK Core Synth"` or built-in FluidSynth SoundFont synthesis) from `~/.dt/beep.conf`, streamed directly over PipeWire / PulseAudio (`libpulse-simple`) or ALSA PCM.
- **Configuration files:**
  - `~/.config/ck-core/midi.conf`: `output_mode`, `alsa_port`, `alsa_port_name`, `soundfont`, `gain`, `reverb`, `chorus`, `virtual_port`.
  - `~/.config/ck-core/soundfonts.list`: custom `.sf2` / `.sf3` file paths added via **Add Custom...**.
  - `~/.dt/beep.conf`: CDE Style Manager system bell settings (`mode=tone|midi`, `gm_program`, `volume`, `pitch`, `duration_ms`).
- **CDE session support:** Saves and restores window geometry (`x`, `y`, `w`, `h`) and the active notebook tab (`page`) via `DtSessionSavePath` / `DtSessionRestorePath`.
