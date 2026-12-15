# CK-Core App Suite

**Native Motif desktop tools, live companions and games for CK Core CDE**

CK Core Apps builds 27 native Motif programs for the
[CK Core CDE](https://github.com/cklukas/ck-core-cde) desktop. They run in both
CDE sessions, **CDE (Wayland)** (`dtwm-wayland`) and **CDE (X11 / XLibre)**
(`dtwm`), and are built against **CK Core Motif ABI 9** (`libXm.so.9`).

![CK Core CDE desktop with several CK-Core apps running](screenshots/desktop.png)

## What is included

The [application catalogue](docs/apps.md) has a reference page for every
program. In short:

- **Everyday desktop tools.**
  - `ck-launch`: `Super`-key quick launcher over installed XDG applications, open windows and settings.
  - `ck-admin`: system administration, with Default Applications, Date/Time & NTP, Firmware Updates and Users.
  - `ck-polkit-agent`: administrator password prompts.
  - `ck-pkg-install`: application installer.
  - `ck-tasks`: system monitor with process and `systemd` service actions.
  - `ck-todo-gui`: Kanban board and sortable table task manager compatible with `ck-todo`.
  - `ck-mixer`: PipeWire/PulseAudio and ALSA volume, microphone and Bluetooth audio control.
  - `ck-grab`: screenshots and region capture to the clipboard.
  - `ck-view`: image viewer.
  - `ck-pdf`: PDF viewer.
  - `ck-magnifier`: screen magnifier.
  - Also `ck-calc`, `ck-character-map` and `ck-about`.
- **Media.** `ck-audio`, `ck-video`, `ck-midi` and `ck-sound`.
- **Live desktop companions.**
  - `ck-status`: notifications, tray, battery, Wi-Fi, Bluetooth and the media-player popup.
  - `ck-browser`: CEF web browser.
  - Also `ck-clock`, `ck-load`, `ck-eyes` and `ck-coins`.
- **Games and demos.** `ck-mines`, `ck-cards`, `ck-seabattle`, `ck-nibbles` and `ck-plasma-1`.

`ck-clock`, `ck-load`, `ck-eyes`, `ck-browser`, `ck-coins`, `ck-midi`, the
media players and the `ck-plasma-1` demo draw high-resolution dynamic window
icons that stay live while minimized when used with the CK Core CDE window
manager. See the [dynamic-icon documentation](docs/dynamic-icons.md).

| Calculator (`ck-calc`) | System Load (`ck-load`) |
| --- | --- |
| ![Calculator with its classic Motif keypad](screenshots/ck-calc-1.png) | ![System Load main window](screenshots/ck-load-1.png) |

| Clock & Calendar (`ck-clock`) | Mines (`ck-mines`) |
| --- | --- |
| ![Clock with its extended calendar view](screenshots/ck-clock-2.png) | ![Mines running with native Motif controls](screenshots/ck-mines-1.png) |

## Documentation

The `ckdocs` documentation source lives in [`docs/`](docs/index.md) and is
published to [GitHub Pages](https://cklukas.github.io/ck-core-apps/) and `rpi4`
Pages. It includes:

- the [application catalogue](docs/apps.md) with a reference page for every
  program (`docs/tools/`, `docs/companions/`, `docs/games/`);
- [shared session and XDG configuration architecture](docs/architecture.md);
- the [high-resolution dynamic-icon contract](docs/dynamic-icons.md);
- the matched [Motif/CDE build](docs/build.md) and [CI/release pipeline](docs/ci.md).

## Build

CK Core Apps requires CK Core Motif ABI 9 and the CK Core CDE libraries. The
toolkit and CDE prefixes are separate so an older system `libXm` cannot be
selected accidentally:

```sh
make -j6 \
  MOTIF_PREFIX=/opt/ck-core-motif \
  CDE_PREFIX=/opt/cde \
  CDE_SRC_INC=/path/to/ck-core-cde/cde/include
```

Binaries are placed in `build/bin`. Each program has its own optional library
dependencies (D-Bus, Cairo, PulseAudio, Poppler, FFmpeg, FluidSynth, Wayland,
libxcrypt and others). The [build guide](docs/build.md) lists which package
each program needs. The MIDI tools use the General MIDI SoundFont from
`./download_soundfont.sh`. **CK Core Browser (`ck-browser`)** is maintained
separately in the standalone `ck-core-browser` repository.

The build compiles and runs an ABI preflight before producing applications.
GitHub and rpi4 CI both build the latest CK Core Motif and CK Core CDE first,
then verify that every native application depends on `libXm.so.9`.
`make check` runs the unit and mocked D-Bus tests.

Other knobs:
- `BUILD_DIR=out` changes the build output root.
- `CC=clang` or `CFLAGS='-g -O0'` to tweak compilation.

Cleaning:

```sh
make clean
```

The legacy `compile.sh` scripts in each `src/ck-*` directory delegate to the
Makefile, so the binaries are always placed under `build/bin`.
