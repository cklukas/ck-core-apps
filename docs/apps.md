---
title: Application Catalogue
sidebar_label: Application Catalogue
description: Complete directory of desktop utilities, live companions, browser, games and demos in CK Core Apps.
---

# Application catalogue

`ck-core-apps` builds **27 native Motif programs** grouped into desktop tools, live desktop companions, and games/demos. Select any binary below for its full CLI options, keyboard shortcuts, configuration paths, and session behavior.

## Desktop tools

| Application | Summary | Persistence |
| --- | --- | --- |
| [`ck-launch`](tools/ck-launch.md) | `Super` / `Alt+F2` instant Motif quick-launcher searching XDG `.desktop` apps, open Wayland/X11 windows, CDE settings, and inline math. | Singleton X11 IPC (`_CK_LAUNCH_SINGLETON`) |
| [`ck-polkit-agent`](tools/ck-polkit-agent.md) | Native Motif `org.freedesktop.PolicyKit1.AuthenticationAgent` session daemon presenting hardened CDE padlock authentication dialogs for `pkexec` and administrative actions. | Singleton X11 IPC (`_CK_POLKIT_AGENT_OWNER`) |
| [`ck-pkg-install`](tools/ck-pkg-install.md) | Native Motif on-demand application package installer driving APT, DNF, YUM, Pacman, Zypper, APK, and FreeBSD `pkg` via Polkit authentication. | Invokes `dtappintegrate --xdg` upon install |
| [`ck-admin`](tools/ck-admin.md) | System Administration console (`XmTabStack`) for XDG Default Applications (`mimeapps.list`), Date/Time & NTP (`timedate1`), Hardware Firmware Updates (`fwupd`), and Users (accountsservice: add, delete, password, administrator, lock, automatic login). | `~/.config/mimeapps.list` + CDE session (`geometry`, active tab) |
| [`ck-about`](tools/ck-about.md) | Tabbed CDE, Motif toolkit, and OS version inspector (`XmNotebook`). | CDE session (`geometry`, active tab) |
| [`ck-calc`](tools/ck-calc.md) | Basic immediate-execution and Scientific expression calculator with CDE palette styling and clipboard menu. | `~/.config/ck-core/ck-calc.view` + CDE session |
| [`ck-character-map`](tools/ck-character-map.md) | X11 core font and glyph browser with sample preview, font file lookup, and UTF-8 clipboard copy. | CDE session (`geometry`, font/style/size) |
| [`ck-grab`](tools/ck-grab.md) | Full-screen, active-window, and interactive drag-region screenshot utility exporting PNG/XPM or copying `image/png` directly to the Wayland/X11 clipboard. | `~/.config/ck-core/ck-grab.{view,paths}` + CDE session |
| [`ck-view`](tools/ck-view.md) | Lightweight image viewer for PNG, JPEG, WebP, SVG, XPM, TIFF, BMP, and GIF with folder navigation, lossless 90° rotation, crop, clipboard copy, and CDE workspace backdrop setting. | CDE session (`geometry`, `file_path`, `zoom`) |
| [`ck-pdf`](tools/ck-pdf.md) | Native Motif PDF viewer built on `poppler-glib` and Cairo with collapsible Document Outline, full-document search, glyph-accurate text copy, and CUPS printing. | CDE session (`geometry`, `file_path`, `page`, `zoom`) |
| [`ck-mixer`](tools/ck-mixer.md) | PipeWire / PulseAudio (`libpulse`) and ALSA mixer covering default output/mic routing, live mic level meter, per-app streams, and Bluetooth audio profiles. | `~/.config/ck-core/ck-mixer.view` + session geometry |
| [`ck-sound`](tools/ck-sound.md) | Windows 95 *Multimedia Properties*-style Sound & MIDI Control Panel for General MIDI hardware/FluidSynth routing, SoundFont downloads, and virtual synth port management. | `~/.config/ck-core/midi.conf` + CDE session |
| [`ck-midi`](tools/ck-midi.md) | Single-instance General MIDI player (`.mid`, `.midi`, `.kar`, `.rmi`) with collapsible 16-channel Mute/Solo monitor, dynamic desktop icons, and `--daemon` virtual synth mode. | `~/.config/ck-core/ck-midi.view` + CDE session |
| [`ck-audio`](tools/ck-audio.md) | Winamp-inspired native Motif audio & MIDI player (`.mp3`, `.flac`, `.ogg`, `.opus`, `.wav`, `.m4a`, `.mid`, `.m3u`, `.pls`) with collapsible 10-band graphic equalizer, playlist editor, smooth equal-power crossfading, real-time spectrum/oscilloscope LCD, dynamic desktop icons, and a bundled 10-track public-domain J.S. Bach demo playlist. | `~/.config/ck-core/ck-audio.{conf,m3u}` + CDE session |
| [`ck-video`](tools/ck-video.md) | Single-instance FFmpeg multimedia video player (`.mp4`, `.mkv`, `.webm`, `.mov`, `.avi`) with 100% edge-to-edge center-cropped live minimized desktop icons, on-demand HD–4K seamless Plasma demo with atmospheric audio, subtitles, and PNG frame capture. | `~/.config/ck-core/ck-video.conf` + CDE session |
| [`ck-tasks`](tools/ck-tasks.md) | Actionable multi-tab system monitor with process `SIGTERM`/`SIGKILL`/`renice`, live Cairo CPU/RAM/per-core history plots, `/proc/net/dev` RX/TX throughput meters, `systemd` service Start/Stop/Restart, and AT-SPI2 `CkTable` semantic table access. | CDE session (`geometry`, active tab) |
| [`ck-todo-gui`](tools/ck-todo-gui.md) | Native Motif Kanban board (with fluent pane-to-pane drag-and-drop) and sortable `CkTable` GUI counterpart to `ck-todo`, sharing `todo.json` (schema v2), daily backups, internal archives, and optimistic concurrency. | `$XDG_CONFIG_HOME/ck-utilities/todo` + CDE session |
| [`ck-magnifier`](tools/ck-magnifier.md) | Full-screen cursor-tracking X11 screen magnifier (`100%`–`400%`) using `XComposite` off-screen window pixmaps and click-through `XFixes` input shapes (`Super+=` / `Super+-` / `Super+0`). | Singleton X11 IPC (`_CK_MAGNIFIER_OWNER`, `_CK_MAGNIFIER_ZOOM`) |

| Sound & MIDI (`ck-sound`) | MIDI Player (`ck-midi`) |
| --- | --- |
| ![Sound and MIDI Control Panel](images/ck-sound-1.png) | ![MIDI Player with 16-channel monitor](images/ck-midi-1.png) |

| Calculator (`ck-calc`) | Character Map (`ck-character-map`) |
| --- | --- |
| ![Calculator with its classic Motif keypad](images/ck-calc-1.png) | ![Character Map showing a large glyph grid](images/ck-character-map-1.png) |

| About (`ck-about`) | Volume Control (`ck-mixer`) |
| --- | --- |
| ![About CK-Core notebook dialog](images/ck-about-1.png) | ![ALSA Volume Control mixer](images/ck-mixer-1.png) |

## Live desktop companions

All six companions also render [high-resolution dynamic window icons](dynamic-icons.md) sized to `dtwm`'s advertised `WM_ICON_SIZE`.

| Application | Summary | Dynamic icon mode |
| --- | --- | --- |
| [`ck-status`](companions/ck-status.md) | Workstation & laptop status console (Power/Battery, Wi-Fi/Network, Bluetooth, `org.freedesktop.Notifications` server, `StatusNotifier` tray host, and `54×48` Front Panel live gauge). | 4-quadrant Wi-Fi / Bluetooth+Alert / Battery fuel-gauge icon (`48×48` & `96×96`) |
| [`ck-clock`](companions/ck-clock.md) | Cairo-rendered digital LED and tear-off day tile that expands into an ISO-week monthly calendar. | Open-window (per minute) & minimized (per second) |
| [`ck-load`](companions/ck-load.md) | Six-column segmented meter for CPU, RAM, swap, and 1/5/15-minute load averages. | Minimized or when `dtwm` open-window icons are enabled (`1 s`) |
| [`ck-eyes`](companions/ck-eyes.md) | Pointer-tracking eyes companion with elliptical and circular geometries. | Shaped 1-bit masked icon while minimized (`50 ms`) |
| [`ck-coins`](companions/ck-coins.md) | CoinGecko USD spot-price monitor with `flock`-cached responses and `Xft` icon rendering. | Open-window & minimized (selection + 15-minute refresh) |
| [`ck-browser`](https://github.com/cklukas/ck-core-browser) | Multi-tab CEF web browser (now maintained in the standalone `ck-core-browser` repository). | Active tab's scaled favicon (`IconPixmapHint` + mask) |

| Clock & Calendar (`ck-clock`) | System Load (`ck-load`) |
| --- | --- |
| ![Clock with its extended calendar view](images/ck-clock-2.png) | ![System Load main window](images/ck-load-1.png) |

## Games and demos

| Application | Summary | Persistence |
| --- | --- | --- |
| [`ck-mines`](games/ck-mines.md) | Classic Minesweeper with 7-segment LEDs, safe first click, chording, `2×` scaling, and fastest-time records. | `~/.config/ck-core/ck-mines.conf` |
| [`ck-cards`](games/ck-cards.md) | Card game suite with vector cards sharp at every display scale, beginner rules, hints and a train mode. | `~/.config/ck-core/ck-cards.conf` |
| [`ck-seabattle`](games/ck-seabattle.md) | Sea Battle (Battleships) against the computer at three levels, against another player on the local network, or as a demo, with vector ships and animated water. | `~/.config/ck-core/ck-seabattle.conf` |
| [`ck-nibbles`](games/ck-nibbles.md) | One- or two-player QBasic-style snake game with CPU opponent, six cycling wall mazes, and auto-pause. | CDE session (geometry, mode, scores, round state) |
| [`ck-plasma-1`](games/ck-plasma.md) | Multi-process CPU plasma animation demo using worker pipes and live 30 FPS minimized icon frames. | CDE session (`geometry`) |

| Mines (`ck-mines`) | Nibbles (`ck-nibbles`) |
| --- | --- |
| ![Mines running with native Motif controls](images/ck-mines-1.png) | ![Nibbles game board](images/ck-nibbles-1.png) |
