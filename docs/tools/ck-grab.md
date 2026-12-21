---
title: Screen Capture & Recording (ck-grab)
sidebar_label: Screen Capture
description: X11 and Wayland full-screen, active-window, and interactive region screenshot and MP4/WebM/PipeWire screen-recording utility with PNG/XPM export and direct clipboard copy.
---

# Screen Capture & Recording (`ck-grab`)

`ck-grab` (`CkGrab` X application class, window title **Grab**) is a compact Motif screenshot and screen-recording utility for capturing or recording the full desktop, the currently active window, or an interactively dragged rectangular region, with optional capture delay, window manager frame inclusion, pointer cursor compositing, built-in **MP4 (H.264) / WebM (VP9/VP8)** video recording (via `zwlr_screencopy_manager_v1`, `libpipewire-0.3`, or X11), PNG/XPM file export, and direct `image/png` clipboard copy across both **CDE (Wayland)** (`dtwm-wayland`) and **CDE (X11 / XLibre)** (`dtwm`).

![Grab dialog showing Target selector, Capture Delay labeled scale, and action bar](../images/ck-grab-1.png)

*Captured from a freshly built `ck-grab` process linked against CK Core Motif ABI 9 (`b51fe4f7d`, `modern-light` profile) under CK Core CDE (`140732ca6fc8`).*

The dialog layout uses native CK Core Motif ABI 9 **`XmGridLayout`** for the options grid, **`XmLabeledScale`** (`0 s`–`10 s` with live readout and endpoint labels) for **Capture Delay**, and **`XmStackLayout`** for the weighted bottom action bar (**Create Screenshot**, **Record Video...**, **Copy to Clipboard**, **Close**).

## Capture options

| Control / Menu item | Default | Description |
| --- | --- | --- |
| **Target** (`Full Screen` / `Active Window` / `Region (Drag Rectangle)`) | `Full Screen` | Captures the full desktop, the focused client window (`_DT_ACTIVE_WINDOW_BOX` on Wayland; `_NET_ACTIVE_WINDOW` / `XGetInputFocus` on X11), or an interactively selected crosshair rectangle. |
| **Capture Delay** (`0 s`–`10 s`) | `0 s` | Countdown in seconds before reading screen pixels, allowing menus or transient UI states to be staged. |
| **Settings → Include Window Frame** | Enabled | Includes the server-side or X11 CDE 3D bevel window frame when **Target** is `Active Window`. Disabled for `Full Screen` and `Region`. |
| **Settings → Include Mouse Cursor** | Enabled | Composites the live pointer image onto the captured screenshot. |
| **Settings → Hide Grab Window** | Enabled | Withdraws `ck-grab` before capturing so the utility does not appear in its own screenshot, then restores it afterward (always hidden during interactive `Region` selection). |

## Saving or copying screenshots

- **Create Screenshot (`Return`):** Captures the selected target and opens **Save Screenshot As...** (`XmFileSelectionDialog`) supporting **PNG** (8-bit RGBA via `libpng`) and **XPM** (`XpmWriteFileFromImage`) with automatic extension completion and modal **Overwrite File?** confirmation.
- **Record Video... / Stop (`MM:SS`):** Opens **Record Desktop Video (`.mp4` / `.webm`)** and starts a background in-process `libavformat`/`libavcodec` recording (`libx264` `yuv420p` + `+faststart` for `.mp4`; `libvpx-vp9` / `libvpx` `yuv420p` for `.webm`, with automatic even-dimension alignment for arbitrary window/region sizes). While active, the button displays the live elapsed timer (`Stop (MM:SS)`) and clicking it sends `SIGINT` so the container trailer (`moov` / WebM cues) flushes cleanly.
- **Copy to Clipboard:** Encodes the captured image as `image/png` in memory and publishes it directly to the desktop clipboard:
  - **Wayland (`WAYLAND_DISPLAY`):** Spawns a background `zwlr_data_control_manager_v1` (with `wl_data_device_manager` fallback) selection owner serving `image/png` and `image/x-png` to both native Wayland and XWayland clients after `ck-grab` closes.
  - **X11 (`CLIPBOARD`):** Spawns a background X11 `CLIPBOARD` owner serving `TARGETS`, `TIMESTAMP`, `image/png`, and `image/x-png` (including ICCCM `INCR` chunked transfers for large screenshots) until superseded by `SelectionClear`.

## Interactive region selection

Selecting **Region (Drag Rectangle)** (or passing `--region` / `-r`, bound by default to `Shift+Print` in both `dtwm-wayland` and X11 `dtwm`) freezes the current desktop image and opens a dimmed fullscreen crosshair overlay (`zwlr_layer_shell_v1` `LAYER_OVERLAY` on Wayland; `override_redirect` `XGrabPointer` rubber-band overlay on X11):

- **Left-drag:** Highlights the bright region inside a `2 px` CDE gold (`#F4C542`) border and crops to the released rectangle (scaled automatically on fractional-DPI Wayland outputs).
- **Right-click or `Escape`:** Cancels region selection cleanly (`exit 2` on CLI).

## Keyboard shortcuts

| Action | Shortcut |
| --- | --- |
| **Create Screenshot** (in dialog) | `Return` |
| **Close / Cancel Region** | `Escape` |
| **File → Exit** | `Alt+F4` |
| **Desktop-wide Grab UI** (`dtwm` / `dtwm-wayland`) | `Print` |
| **Desktop-wide Region → Clipboard** (`dtwm` / `dtwm-wayland`) | `Shift+Print` |

## Command-line options and persistence

```sh
ck-grab [--capture <file> | -o <file>] [--clipboard | -c] [--paste-png <file>]
        [--record <out.mp4|out.webm>] [--duration <sec>] [--fps <1..60>]
        [--pipewire <node-id>] [--stop-recording]
        [--window | --full-screen | --region | -r] [--crop X,Y,WxH]
        [--include-frame | --no-frame] [--include-cursor | --no-cursor]
        [--delay <0..10>] [--format png|xpm] [-session <session_id>] [Xt options...]
```

- `--capture <file>` / `-o <file>` and `--clipboard` / `-c` can be used independently or together to save to disk, copy `image/png` to the clipboard, or both without opening the main window.
- `--record <out.mp4|out.webm>`: Records full-screen, `--window`, `--region`, `--crop`, or `--pipewire <node-id>` (`$CK_GRAB_PIPEWIRE_NODE`) video at `--fps <1..60>` (default `25`) for `--duration <sec>` or until stopped via `SIGINT` / `ck-grab --stop-recording` (`$XDG_RUNTIME_DIR/ck-grab.rec.pid`).
- `--crop X,Y,WxH`: Non-interactive rectangular crop applied directly to the captured image.
- `--paste-png <file>`: Reads `image/png` from the active Wayland or X11 clipboard and writes it to `<file>`.
- **User configuration:** `~/.config/ck-core/ck-grab.view` (`target`, `delay`, `include_frame`, `include_cursor`, `hide_window`, `format`) and `~/.config/ck-core/ck-grab.paths` (`last_dir`), plus CDE session geometry restore.
