---
title: Build CK Core Apps
sidebar_label: Building
description: Build and test the CK Core Apps suite against CK Core Motif ABI 9 and CK Core CDE.
---

# Build CK Core Apps

CK Core Apps requires a matched native desktop stack:

1. build the latest [`ck-core-motif`](https://github.com/cklukas/ck-core-motif) `master` branch into its own prefix (using a C23-capable compiler such as GCC 14 or Clang 19);
2. build [`ck-core-cde`](https://github.com/cklukas/ck-core-cde) `master` against that exact Motif prefix;
3. build `ck-core-apps` with both prefixes supplied explicitly.

```sh
make -j6 \
  MOTIF_PREFIX=/opt/ck-core-motif \
  CDE_PREFIX=/opt/ck-core-cde \
  CDE_SRC_INC=/path/to/ck-core-cde/cde/include
```

## System prerequisites

In addition to a C compiler (`gcc-14` / `clang`), C++20 compiler (`g++-14` / `clang++` for `ck-browser`), and the staged Motif/CDE prefixes, install the X11 and library development headers used by individual tools:

| Dependency | Used by |
| --- | --- |
| `libx11-dev`, `libxt-dev`, `libxpm-dev`, `libxinerama-dev` | All Motif/CDE applications |
| `libcairo2-dev` | [`ck-clock`](companions/ck-clock.md), [`ck-status`](companions/ck-status.md), [`ck-tasks`](tools/ck-tasks.md), [`ck-view`](tools/ck-view.md), [`ck-pdf`](tools/ck-pdf.md) |
| `libdbus-1-dev` (`-ldbus-1`) | [`ck-status`](companions/ck-status.md), [`ck-polkit-agent`](tools/ck-polkit-agent.md), [`ck-tasks`](tools/ck-tasks.md), [`ck-admin`](tools/ck-admin.md) |
| `libcrypt-dev` (libxcrypt, `pkg-config libxcrypt`; optional) | [`ck-admin`](tools/ck-admin.md) **Users → Set Password...** (local yescrypt hashing); without it the button is disabled |
| `libgdk-pixbuf-2.0-dev`, `librsvg2-dev`, `libwebp-dev`, `libtiff-dev` | [`ck-view`](tools/ck-view.md) |
| `libpoppler-glib-dev` | [`ck-pdf`](tools/ck-pdf.md) |
| `libpulse-dev` (`-lpulse`), `libasound2-dev` (`-lasound`) | [`ck-mixer`](tools/ck-mixer.md), [`ck-status`](companions/ck-status.md), [`ck-sound`](tools/ck-sound.md), [`ck-midi`](tools/ck-midi.md), [`ck-audio`](tools/ck-audio.md), [`ck-video`](tools/ck-video.md) |
| `libavcodec-dev`, `libavformat-dev`, `libswscale-dev`, `libswresample-dev`, `libavutil-dev`, `libxext-dev` | [`ck-audio`](tools/ck-audio.md) (digital audio decoding), [`ck-video`](tools/ck-video.md) |
| `libfluidsynth-dev` (`-lfluidsynth`) | [`ck-sound`](tools/ck-sound.md), [`ck-midi`](tools/ck-midi.md), [`ck-audio`](tools/ck-audio.md) |
| `libwayland-dev`, `wayland-protocols` | [`ck-grab`](tools/ck-grab.md), [`ck-launch`](tools/ck-launch.md) |
| `libxfixes-dev`, `libpng-dev` | [`ck-grab`](tools/ck-grab.md) |
| `libcurl4-openssl-dev`, `libxft-dev`, `libfontconfig1-dev`, `libfreetype-dev` | [`ck-coins`](companions/ck-coins.md), [`ck-sound`](tools/ck-sound.md) (`libcurl`) |
| Default GM SoundFont (`./download_soundfont.sh`) | [`ck-sound`](tools/ck-sound.md), [`ck-midi`](tools/ck-midi.md), [`ck-audio`](tools/ck-audio.md) (optional at compile time; stages `TimGM6mb.sf2`) |
| CEF binary archive (`./download_cef.sh`) | [`ck-browser`](companions/ck-browser.md) |

## ABI preflight and unit checks

Every application target depends on `make check-motif`, which compiles and runs `tests/motif_abi_check.c` (`build/motif-abi-check`). It enforces `XmABI_VERSION == 9` at compile time, calls `XmToolkitABI()` from the runtime library, and fails immediately on any header/library mismatch. Linked binaries carry `-Wl,-rpath,$(MOTIF_LIB)` so an older system `libXm.so.4` is never selected implicitly.

Run the standalone unit tests (`tests/ck_load_icon_label_state_test.c`) with:

```sh
make check
```

## Building individual tools and `ck-browser`

Any application can be built individually by target name (`ck-about`, `ck-load`, `ck-tasks`, `ck-mixer`, `ck-sound`, `ck-midi`, `ck-audio`, `ck-video`, `ck-clock`, `ck-calc`, `ck-character-map`, `ck-grab`, `ck-view`, `ck-pdf`, `ck-launch`, `ck-polkit-agent`, `ck-status`, `ck-eyes`, `ck-coins`, `ck-nibbles`, `ck-mines`, `ck-cards`, `ck-seabattle`, `ck-plasma-1`, `ck-browser`).

To stage the default General MIDI SoundFont (`TimGM6mb.sf2`, 5.7 MB, GPL-2.0) into `third_party/soundfonts/` outside Git history so out-of-the-box offline MIDI synthesis is ready immediately, run `./download_soundfont.sh` (or `make stage-soundfont`). Install or remove the MIDI/sound symbolic icons, demo `.mid` files, and staged SoundFont with `make install-midi-assets` / `make uninstall-midi-assets`.

The Chromium Embedded Framework binary archive required by [`ck-browser`](companions/ck-browser.md) is intentionally kept out of Git. Fetch the latest stable `linux64` or `linuxarm64` distribution into `third_party/cef/` before building `all` or `ck-browser`:

```sh
./download_cef.sh
make -j6 ck-browser \
  MOTIF_PREFIX=/opt/ck-core-motif \
  CDE_PREFIX=/opt/ck-core-cde \
  CDE_SRC_INC=/path/to/ck-core-cde/cde/include
```

## Make variables

| Variable | Meaning | Default |
| --- | --- | --- |
| `MOTIF_PREFIX` | Installed CK Core Motif ABI 9 prefix | `/usr/local/ck-core-motif` |
| `CDE_PREFIX` | Installed CK Core CDE prefix | `/usr/local/CDE` |
| `CDE_SRC_INC` | CDE source `include` directory (for headers such as `Dt/WmSettings.h`) | `/home/klukas/git/cde/cde/include` |
| `BUILD_DIR` | Out-of-tree build output root (`$(BUILD_DIR)/bin/...`) | `build` |
| `CC` / `CXX` | C and C++20 compilers | `cc` / `c++` |

Use at most six parallel jobs (`-j6`) on shared development hosts.

## Installing toolbar icons

Programs started from the build tree (including out-of-tree `BUILD_DIR=...` builds) locate `data/icons/toolbar/<size>/` automatically. For installed deployments, install or remove the 25 four-size CDE 16-color toolbar icon sets (`16x16`, `24x24`, `32x32`, `48x48`) with:

```sh
make install-toolbar-icons PREFIX=/usr/local DESTDIR=""
make uninstall-toolbar-icons PREFIX=/usr/local DESTDIR=""
```

To modify or regenerate toolbar artwork, edit `data/icons/toolbar/scalable/generate-toolbar-icons.py` and run `python3 data/icons/toolbar/scalable/generate-toolbar-icons.py data/icons/toolbar` (requires `rsvg-convert` and Python `Pillow`).
