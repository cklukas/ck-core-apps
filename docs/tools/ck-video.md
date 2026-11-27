---
title: Video Player (ck-video)
sidebar_label: Video Player
description: Single-instance Motif multimedia video player with FFmpeg decoding, 100% edge-to-edge live minimized desktop icons, on-demand HD-to-4K seamless Plasma demo generation with formula-driven atmospheric audio, and CDE session support.
---

# Video Player (`ck-video`)

`ck-video` (`CkVideo` X application class, window title **Video Player**) is a native Motif multimedia video player for CK Core CDE inspired by Windows 95 `mplay32` / ActiveMovie while delivering modern container, codec, zero-copy Wayland hardware decode, HDR10 color management, subtitle, and desktop-icon capabilities. Under native Wayland (`<Xm/Wayland.h>`), it imports FFmpeg `AV_PIX_FMT_DRM_PRIME` hardware frames directly into a `wl_subsurface` via `XmWaylandImportDmabuf` with `wp_color_management_surface_v1` (`BT.2020 PQ` / `HLG`) and `wp_fifo_v1` pacing (or a `1:1` physical-DPI `wl_shm` subsurface when CPU decoding is active), and falls back cleanly to X11 `MIT-SHM` (`XShmPutImage`) on X11 sessions, paired with PipeWire / PulseAudio (`libpulse-simple`) and ALSA PCM audio output.

![Video Player playing the 1080p seamless Plasma Demo alongside its full-bleed live desktop icon](../images/ck-video-1.png)

## Key features

- **Zero-copy Wayland `DRM_PRIME` -> `DMA-BUF` + HDR10 + `wp_fifo_v1` playback:** Automatically probes V4L2-M2M (`h264_v4l2m2m`, `hevc_v4l2m2m`, `vp9_v4l2m2m`, `av1_v4l2m2m`), FFmpeg `DRM`, and `VA-API` (`av_hwframe_map` -> `AV_PIX_FMT_DRM_PRIME` coalescing multi-layer `NV12` / 10-bit `P010` descriptors) on `/dev/dri/renderD128` (`CK_VIDEO_DRM_DEVICE`), importing multi-plane `DMA-BUF` fds zero-copy via `XmWaylandImportDmabuf` with `wp_viewporter` scaling, `XmWaylandSetSurfaceHdrMetadata` (`BT.2020 SMPTE ST 2084 PQ`, `ARIB STD-B67 HLG`, `Display-P3`, SMPTE ST 2086 mastering display primaries/luminance, `MaxCLL`/`MaxFALL`), `XmWaylandSetSurfaceFifo` refresh-barrier pacing, and a transparent HiDPI `ARGB8888` child `wl_subsurface` for crisp subtitles. Set `CK_VIDEO_HWDEC=0` (or `CK_VIDEO_DISABLE_HWDEC=1`) to force CPU decoding, or `CK_VIDEO_DISABLE_DMABUF=1` to force the `wl_shm` subsurface presenter; inspect active backend, presenter, and HDR metadata in **File → Stream & Codec Info...** (`Ctrl+I`) or `_CK_VIDEO_STATE`.
- **100% edge-to-edge live desktop icon (`32×32` to `96×96`):** Queries `dtwm`'s advertised `WM_ICON_SIZE` (`32×32`, `48×48`, `64×64`, or `96×96`) and publishes live `WM_HINTS` icon pixmaps at `~15 FPS` (`66 ms`) whenever minimized or when **Show Icons for Open Windows** is enabled. Widescreen (`16:9`, `21:9`), standard (`4:3`), vertical (`9:16`), and non-square-`SAR` videos are center-cropped (aspect-fill) so live video fills the entire icon edge-to-edge without black letterbox bars or aspect distortion. Pausing freezes the icon on the exact paused frame at `0%` CPU; stopping restores the static symbolic CRT/filmstrip icon.
- **On-demand HD–4K seamless Plasma Demo with atmospheric spherical audio (`~/Videos/`):** Choosing **File → Play Demo Video** (`720p HD`, `1080p Full HD`, `1440p QHD`, or `4K UHD`) renders the 8-iteration `ck-plasma` wave field across up to 6 worker threads into `$XDG_VIDEOS_DIR` / `~/Videos/ck-plasma-demo-<slug>.mp4` on first selection (with a flicker-free double-buffered progress modal and **Cancel**) and starts playback immediately with **Loop** enabled:
  - **Exact 1-cycle visual loop:** Encodes frames `0 .. 239` (`240` frames at `30 fps` = `8.000 s`, `sequence_id = 0`) so frame `239` wraps directly to frame `0` without a duplicate boundary frame.
  - **Quiet esoteric wind & canyon-breeze soundtrack:** Evaluates the 8-iteration plasma field equations around the luminous ring ($p_x^2 + p_y^2 = 0.70$) to drive multi-band sweeping stereo wind currents (warm silk-breeze gusts, gliding hollow-canyon singing-wind formants, and high starlight mist) through a 2-pass circular velvet reverb at a calm, quiet level (`-18.4 dBFS` peak) with **zero pitched oscillators or constant hum**.
- **Single-instance desktop integration (`_CK_VIDEO_SINGLETON`):** Double-clicking `.mp4`, `.mkv`, `.webm`, `.mov`, `.avi`, `.m4v`, `.mpg`, `.ogv`, `.flv`, `.ts`, or `.wmv` files in `dtfile` forwards the path to the running `ck-video` window, unminimizes/raises it, and begins playback cleanly (pass `--new-window` for side-by-side comparison windows).
- **Everyday playback, view, track, and capture tools:**
  - Single-click directly on the video viewport (or press `Space`) to toggle **Play / Pause** immediately, plus timeline scrubber (`XmScale`), fine/coarse seek (`±5 s`, `±30 s`), paused 1-frame step (`.`), playback speed (`0.25×`–`2.0×`), gapless **Loop** (`Ctrl+L`), and **A–B Repeat** (`A` / `B`).
  - Zoom presets (**Half `50%`**, **Original `100%`**, **Double `200%`**, **Fit to Window**), aspect overrides (**Auto DAR**, **16:9**, **4:3**, **Stretch**), **Fullscreen** (`F` / `F11` / **Fullscreen** button), and **Minimal Chrome** (`Ctrl+H`, video-only borderless frame).
  - Embedded multi-audio and subtitle track switchers plus automatic `.srt` / `.vtt` sidecar loading and **Tracks → Load Subtitle File...**.
  - **Save Frame as PNG...** (`Ctrl+S`), **Copy Frame to Clipboard** (`Ctrl+C`, `image/png` X11 `CLIPBOARD`), **Previous / Next in Folder** (`PgUp` / `PgDn`), **Recent Videos**, and **Stream & Codec Info...** (`Ctrl+I`).

## Menus and shortcuts

| Action | Menu item | Shortcut |
| --- | --- | --- |
| Open video file | **File → Open Video...** | `Ctrl+O` |
| Render / play Plasma Demo (`720p`–`4K`) | **File → Play Demo Video → ...** | — |
| Previous / next video in folder | **File → Previous / Next in Folder** | `PgUp` / `PgDn` |
| Save current frame as PNG | **File → Save Frame as PNG...** | `Ctrl+S` |
| Copy current frame to clipboard | **File → Copy Frame to Clipboard** | `Ctrl+C` |
| Inspect container, codec, SAR, bitrate | **File → Stream & Codec Info...** | `Ctrl+I` |
| Exit player | **File → Exit** | `Ctrl+Q` |
| Zoom `50%` / `100%` / `200%` / Fit | **View → Half / Original / Double / Fit** | `Alt+1` / `Alt+2` / `Alt+3` / `Alt+0` |
| Aspect ratio (`Auto`, `16:9`, `4:3`, `Stretch`) | **View → Aspect Ratio → ...** | — |
| Hide menu, scrubber, transport & status bar | **View → Minimal Chrome** | `Ctrl+H` |
| Toggle fullscreen | **View → Fullscreen** (or **Fullscreen** button) | `F` / `F11` / `Esc` |
| Play / Pause | **Play → Play / Pause** (or click video viewport) | `Space` |
| Stop & rewind | **Play → Stop** | `S` |
| Step 1 frame forward | **Play → Step 1 Frame** | `.` |
| Seek `±5 s` / `±30 s` | **Play → Back / Forward 5 Seconds** | `Left` / `Right`, `Shift+Left` / `Shift+Right` |
| Loop playback | **Play → Loop Playback** | `Ctrl+L` |
| Set / clear A–B repeat points | **Play → Set A–B Point / Clear A–B** | `A` / `B` |
| Playback speed (`0.25×`–`2.0×`) | **Play → Speed → ...** | `[` / `]` / `Backspace` |
| Mute & volume (`0%`–`150%`) | **Tracks → Mute Audio** / volume scale | `M`, `Up` / `Down`, mouse wheel |

## Command-line options and persistence

```sh
ck-video [--new-window] [--demo 720p|1080p|1440p|4k] [-session <session_id>] [<video-file>] [Xt options...]
```

- `--new-window`: Start an independent player window instead of forwarding `<video-file>` to an existing instance.
- `--demo 720p|1080p|1440p|4k`: Render (if not yet cached in `~/Videos/`) and play the seamless 240-frame Plasma Demo at the requested resolution with **Loop** enabled.
- **Configuration & session state:**
  - `~/.config/ck-core/ck-video.conf`: persists `volume`, `loop`, `aspect_mode`, and up to 8 recent video paths.
  - CDE session (`DtSessionSavePath` / `DtSessionRestorePath`): saves and restores window geometry, `aspect`, `loop`, `volume`, loaded `file`, and playback position (`pos_ms`).
