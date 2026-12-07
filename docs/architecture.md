---
title: Shared Architecture and Persistence
sidebar_label: Architecture
description: Shared session management, XDG configuration files, CDE palette integration, and reusable Motif widgets across CK Core Apps.
---

# Shared architecture and persistence

Every program in `ck-core-apps` builds directly against the matched native desktop stack—[CK Core Motif](https://cklukas.github.io/ck-core-motif/) (`libXm.so.9`, ABI 9) and [CK Core CDE](https://cklukas.github.io/ck-core-cde/) (`libDtSvc`, `libDtWidget`, `libtt`)—and shares a small set of C modules under `src/shared/` for session state, user configuration, palette inspection, About dialogs, and layout/table widgets.

```mermaid
flowchart TD
    Apps["CK Core Apps (21 native binaries)"] --> Shared["src/shared/ (session, config, about, palette, midi, table, grid)"]
    Apps --> Motif["CK Core Motif ABI 9 (libXm.so.9)"]
    Apps --> CDE["CK Core CDE (libDtSvc, libDtWidget, dtwm WM_HINTS / _DT_WM_SETTINGS_V1)"]
    Shared --> Motif
    Shared --> CDE
```

For toolkit-level appearance/density resources and widget internals, see the [CK Core Motif documentation](https://cklukas.github.io/ck-core-motif/). For `dtwm` open-window icons, session management daemons, and desktop integration, see the [CK Core CDE documentation](https://cklukas.github.io/ck-core-cde/) (and [ck-core-fs-lib](https://cklukas.github.io/ck-core-fs-lib/) for the shared headless filesystem engine used by CDE).

## Shared modules (`src/shared/`)

| Module | Files | Role |
| --- | --- | --- |
| **Session utilities** | `session_utils.c`, `session_utils.h` | Parses `-session <id>`, resolves `/proc/self/exe` for `WM_COMMAND`, clamping restored geometry to screen bounds, and reads/writes key-value state via `DtSessionRestorePath` and `DtSessionSavePath`. |
| **Config utilities** | `config_utils.c`, `config_utils.h` | Reads and writes lightweight key-value preference files beneath `$XDG_CONFIG_HOME/ck-core/` (or `~/.config/ck-core/` with mode `0700`). |
| **About dialog** | `about_dialog.c`, `about_dialog.h`, `ck-core.l.pm` | Builds the standard `XmNotebook` About dialog (`App`, `CK-Core`, `CDE`, `Motif`, and `OS` via `lsb_release`) and sets XPM window icons. |
| **CDE palette reader** | `cde_palette.c`, `cde_palette.h` | Queries active CDE/Motif `ColorObj` pixel sets (`XmeGetColorObjData` and `XQueryColors`) so custom controls such as `ck-calc` buttons match the active desktop theme. |
| **Network play** | `net/ck_net.c`, `net/ck_net.h`, `net/ck_net_ui.c`, `net/ck_net_ui.h` | Hosting, finding and joining a game for all games: non-blocking line-framed TCP, UDP discovery, the shared Host/Join dialogs and player name, served from the Xt loop without threads. See [Network play for games](network-play.md). |
| **Grid layout** | `gridlayout/gridlayout.c`, `gridlayout.h` | Percentage-positioned multi-row `XmForm` grid builder (`fractionBase = columns * 10`) with column-span support. |
| **Sortable & virtual tables** | `table/table_widget.c`, `ck-table/ck_table.c` | Provides both widget-per-row sortable tables (`CK_TABLE_MODE_STANDARD`) and viewport-virtualized tables (`CK_TABLE_MODE_VIRTUAL`) used by `ck-tasks` for large `/proc` process lists. |
| **MIDI & SoundFont core** | `midi/smf_parser.c`, `midi/midi_engine.c`, `midi/soundfont_catalog.c`, `midi/midi_config.c`, `midi/midi_icon_layout.c` | Bounds-checked SMF Format 0/1 & RIFF `RMID` parser, dual `libfluidsynth` + ALSA Sequencer (`snd_seq`) playback and virtual-port engine, SoundFont catalog scanner/verifier, and dynamic icon geometry calculator shared by [`ck-sound`](tools/ck-sound.md) and [`ck-midi`](tools/ck-midi.md). |

## CDE session integration

Applications that link `session_utils.c` (`ck-about`, `ck-calc`, `ck-character-map`, `ck-grab`, `ck-tasks`, `ck-load`, `ck-eyes`, `ck-coins`, `ck-browser`, `ck-nibbles`, and `ck-plasma-1`) register a `WM_SAVE_YOURSELF` protocol callback on their top-level shell:

1. When `dtsession` checkpoints or ends a desktop session, `DtSessionSavePath` allocates a session state file under `~/.dt/sessions/` and `XSetCommand` records `<binary> -session <file>`.
2. On the next login, `dtsession` relaunches each saved command with `-session <file>`, restoring clamped screen coordinates (`x`, `y`, `w`, `h`) and tool-specific state (such as open browser tabs, active notebook pages, calculator mode, or selected cryptocurrency).

## CDE Front Panel drop-in overlay

`ck-core-apps` integrates with CK Core CDE's Front Panel via a clean **Layer 2 drop-in overlay** without modifying `/usr/dt/appconfig/types/C/dtwm.fp`:

- `data/cde/ck-core-apps.dt` defines `ACTION Ck*` records for all 29 user-facing applications and tab-targeted entry points (`CkBrowser`, `CkTodoGui`, `CkAudio`, `CkVideo`, `CkMidi`, `CkMixer`, `CkSound`, `CkPdf`, `CkView`, `CkGrab`, `CkCalc`, `CkCharMap`, `CkAdmin`, `CkTasks`, `CkStatus`, `CkPower`, `CkNetwork`, `CkBluetooth`, `CkNotify`, `CkMagnifier`, `CkLaunch`, `CkSoftwareCenter`, `CkMines`, `CkNibbles`, `CkAbout`, `CkClock`, `CkLoad`, `CkCoins`, `CkEyes`).
- `data/cde/ck-core-apps.fp` uses CDE's native `DELETE True` and additive `SUBPANEL` / `CONTROL` merging to replace standalone `Printer` (slot 9) with **Web Browser** (`ck-browser`), `InfoManager`/`Help` (slot 12) with **Audio Player** (`ck-audio`), and the `SwitchBlank` placeholder (Switch slot 3) with the **Notifications** lamp (`CkNotify`), while adding `CompanionsSubpanel`, `ScheduleSubpanel`, `FilesSubpanel`, and `MediaSubpanel` and extending `PersAppsSubpanel`, `SystemSubpanel`, and `AppsSubpanel`.
- Install or remove the overlay and its XPM panel icons under `/etc/dt/appconfig/{types,icons}/C/` with:

```sh
sudo make install-cde-panel
sudo make uninstall-cde-panel
```

Both targets honor `DESTDIR` for staged packaging and safely invoke `dtaction ReloadActions` when `DISPLAY` is set and `DESTDIR` is empty. `tests/check_cde_panel.py` (run as part of `make check`) validates action resolution, `DELETE True` targets, icon existence, and merged `POSITION_HINTS` uniqueness.

## User configuration and cache paths

Outside CDE session checkpoints, persistent user settings and caches live under standard XDG base directories:

| Path (default under `~`) | Owning tool | Stored data |
| --- | --- | --- |
| `~/.config/ck-core/ck-calc.view` | `ck-calc` | `show_thousands`, `mode` (Basic/Scientific), `trig_mode` |
| `~/.config/ck-core/ck-grab.view` | `ck-grab` | `target`, `delay`, `include_frame`, `include_cursor`, `hide_window`, `format` |
| `~/.config/ck-core/ck-grab.paths` | `ck-grab` | `last_dir` for screenshot save dialogs |
| `~/.config/ck-core/ck-mixer.view` | `ck-mixer` | `show_device_combo` and per-channel column visibility flags |
| `~/.config/ck-core/midi.conf` | `ck-sound`, `ck-midi` | `output_mode` (`auto`/`fluidsynth`/`alsa_seq`), `alsa_port`, `alsa_port_name`, `soundfont`, `gain`, `reverb`, `chorus`, `virtual_port` |
| `~/.config/ck-core/soundfonts.list` | `ck-sound` | Custom user-imported `.sf2` / `.sf3` SoundFont file paths |
| `~/.config/ck-core/ck-midi.view` | `ck-midi` | `show_channels` and `loop` preferences |
| `~/.local/share/ck-core/soundfonts/` | `ck-sound`, `ck-midi` | User-downloaded General MIDI `.sf2` and `.sf3` SoundFont banks |
| `~/.config/ck-core/ck-mines.conf` | `ck-mines` | Difficulty preset, board size/scale, question-mark toggle, and fastest times |
| `~/.config/ck-core/ck-seabattle.conf` | `ck-seabattle` | Computer level, rule and animation toggles, games played and won per level |
| `~/.config/ck-core/bookmarks.html` | `ck-browser` | Netscape-format bookmarks with inline base64 PNG favicons |
| `~/.config/ck-core/ck-browser.homepage` | `ck-browser` | Custom browser homepage URL |
| `~/.config/ck-core/ck-browser.lastsession` | `ck-browser` | Last closed tab list for **Navigate → Restore Session** |
| `~/.cache/ck-coins/cache-<hash>.json` | `ck-coins` | `flock`-synchronized 15-minute CoinGecko price response cache |
