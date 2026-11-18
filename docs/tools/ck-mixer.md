---
title: Volume Control (ck-mixer)
sidebar_label: Volume Control
description: PipeWire / PulseAudio and ALSA Motif audio mixer with output/input device routing, live microphone peak meter, per-app stream routing, and Bluetooth card profiles.
---

# Volume Control (`ck-mixer`)

`ck-mixer` (`CkMixer` X application class, window title **Volume Control**) is CK Core CDE's native Motif audio router and volume mixer for both **CDE (Wayland)** and **CDE (X11 / XLibre)**. It combines a live **PipeWire / PulseAudio (`libpulse`)** backend with the classic multi-column **ALSA (`libasound`)** hardware mixer.

![Volume Control showing ALSA device selector and per-channel sliders](../images/ck-mixer-1.png)

## Tabs and capabilities

| Tab | CLI `--tab` value | Controls |
| --- | --- | --- |
| **Outputs** | `outputs` | Lists PipeWire / PulseAudio playback sinks (built-in speakers, HDMI/DisplayPort, USB DACs, Bluetooth headphones) with `0`–`100%` (or `150%` over-amplified) sliders, **Mute**, **Set Default**, and **Switch Port** when multiple output ports exist. |
| **Input / Mic** | `inputs` | Displays a 25-segment green/amber/red **Live Input Level** meter (`PA_STREAM_PEAK_DETECT` over `libpulse`) plus per-microphone gain sliders, **Mute**, **Set Default**, and input port switching. |
| **Applications** | `apps` | Lists active per-application playback (`sink-input`) and recording (`source-output`) streams with independent volume sliders, **Mute**, and one-click **Switch Device** routing across output sinks or input sources. |
| **Card Profiles** | `profiles` | Enumerates sound cards and Bluetooth audio devices (`bluez_card.*`, PCI/USB cards) and switches active profiles (`a2dp-sink` High Fidelity Playback vs. `headset-head-unit` HSP/HFP Headset, Pro Audio, Analog/HDMI, Off). |
| **ALSA Hardware** | `alsa` | Preserves the multi-column vertical ALSA (`ctl`) element mixer with collapsible card selector and per-channel visibility filtering. |

## Live event synchronization and fallback

- **Non-blocking Xt event integration:** `ck-mixer-pulse.c` runs `pa_threaded_mainloop` subscriptions (`SINK`, `SOURCE`, `SINK_INPUT`, `SOURCE_OUTPUT`, `CARD`, `SERVER`) and coalesces state snapshots through a non-blocking wakeup pipe registered with `XtAppAddInput`, updating sliders and device lists immediately when multimedia keys (`dtwm-media-ctl`), `pactl`, or `wpctl` change audio state.
- **Hardware-less & offline resilience:** When no ALSA sound card is present (`CK_MIXER_NO_ALSA=1`, virtual desktops, or Bluetooth-only setups), `ck-mixer` runs normally against PipeWire / PulseAudio instead of exiting. Conversely, if no PulseAudio/PipeWire daemon is running (`CK_MIXER_NO_PULSE=1`) and ALSA cards exist, `ck-mixer` opens directly on the **ALSA Hardware** tab.

## Menus and command-line options

| Menu item | Description | Shortcut |
| --- | --- | --- |
| **Window → Refresh Audio Devices** | Re-query PipeWire / PulseAudio server, devices, streams, and cards | — |
| **Window → Close** | Save preferences and exit | `Alt+F4` |
| **View → Allow Over-Amplification (150%)** | Allow PipeWire / PulseAudio device and stream sliders up to `150%` | — |
| **View → Show Monitor Input Sources** | Include `.monitor` loopback sources on the **Input / Mic** tab | — |
| **View → Show ALSA device selector** | Show or hide the ALSA card dropdown on **ALSA Hardware** | `Alt+V`, `S` |
| **View → `<ALSA Control>`** | Show or hide individual ALSA hardware playback columns | — |
| **Help → About Mixer** | Open the standard tabbed About dialog | — |

```sh
ck-mixer [--tab outputs|inputs|apps|profiles|alsa] [--dump-json] [-session <session_id>] [Xt options...]
```

- `--dump-json`: Prints a JSON snapshot of the connected audio server, default sink/source, devices, streams, card profiles, live microphone peak percentage, and ALSA card count, then exits `0`.
- **User configuration:** `$XDG_CONFIG_HOME/ck-core/ck-mixer.view` stores `show_device_combo`, `allow_overamp`, and per-element ALSA column visibility flags.
