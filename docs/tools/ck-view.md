---
title: Image Viewer (ck-view)
sidebar_label: Image Viewer
description: Lightweight native Motif image viewer supporting PNG, JPEG, WebP, SVG, XPM, TIFF, BMP, and GIF with lossless rotation, crop, clipboard copy, and CDE workspace backdrop setting.
---

# Image Viewer (`ck-view`)

`ck-view` (`CkView` X application class, window title **Image Viewer**) is CK Core's fast, lightweight native Motif ABI 9 image viewer and crop/backdrop utility. It composes its main window with `XmDockLayout`, a wrapping `XmFlexLayout` (`XmCreateFlowLayout`) toolbar, an `XmOverlayLayout` canvas with a pass-through zoom/dimensions badge, and an `XmFlexLayout` footer pairing the status bar with a live `XmLabeledScale` zoom slider (`10%`–`400%`). It renders raster and vector images onto an X11/Cairo canvas using `gdk-pixbuf-2.0`, `librsvg-2.0`, and `libwebp` without pulling in any GTK widget dependencies.

![Image Viewer running under CK Core CDE (`dtwm`, `7dd3ff5ea544`) with CK Core Motif ABI 9 (`ca1d58bd8417`)](../images/ck-view-1.png)

## Supported formats and capabilities

- **Raster & vector formats:** `PNG`, `JPEG` (with embedded EXIF orientation applied automatically), `WebP`, `SVG` / `SVGZ` (`librsvg-2.0` intrinsic & viewBox rendering), `XPM` / `.pm`, `TIFF`, `BMP`, `GIF`, and `ICO`.
- **Zoom & navigation:** **Fit to Window** (`F`), **Actual Size (`1:1`)** (`1`), **Zoom In** (`+`), **Zoom Out** (`-`), interactive **`10%`–`400%` `XmLabeledScale` zoom slider** in the bottom bar (kept synchronized with fit zoom, keyboard shortcuts, and IPC zoom commands), mouse-wheel zoom, middle-drag or scrollbar panning, and **Previous / Next in Folder** (`PgUp` / `PgDn`, sorted case-insensitively across all supported image files in the active directory).
- **Responsive toolbar & canvas overlay:** The icon toolbar uses `XmCreateFlowLayout` (`XmFlexLayout` wrapping mode) so narrow windows automatically wrap toolbar buttons onto additional rows without clipping; a bottom-right `XmOverlayLayout` pill (`XmNoverlayPassThrough = True`) displays live zoom mode and pixel dimensions over the canvas without intercepting drag-to-crop or pan input.
- **Alpha checkerboard:** Optional **View → Checkerboard Alpha** background behind translucent PNG, WebP, SVG, and XPM assets.
- **Lossless editing:** **Rotate 90 Right** (`R`), **Rotate 90 Left** (`L`), interactive left-drag rubber-band selection + **Crop to Selection** (`C`), **Revert Edits**, **Save** (`Ctrl+S`), and **Save As...** (`PNG`, `JPEG`, `WebP`, `TIFF`, `BMP`, or quantized 216-color `XPM`).
- **Clipboard export:** **Edit → Copy Image** (`Ctrl+C`) encodes the current image buffer as `image/png` and publishes it to the X11 `CLIPBOARD` selection (and `wl-copy --type image/png` when running in a Wayland session).
- **Workspace backdrop integration:** **File → Set as Workspace Backdrop** writes `~/.dt/backdrops/CkViewBackdrop.pm` and calls `DtWsmChangeBackdrop()` so both `dtwm-wayland` and classic X11 `dtwm` apply the image immediately to the active workspace.
- **Zero-copy native Wayland `DMA-BUF` canvas (`<Xm/Wayland.h>`):** Under `dtwm-wayland --no-xwayland`, `ck-view` attaches a `wl_subsurface` + `wp_viewporter` directly to its canvas via `<Xm/Wayland.h>` and allocates double-buffered linear `ARGB8888` `DMA-BUF` buffers (`libgbm` on the render node, DRM PRIME dumb buffers, or `/dev/udmabuf` with `DMA_BUF_IOCTL_SYNC` when `CK_VIEW_ALLOW_UDMABUF=1`) imported zero-copy via `XmWaylandImportDmabuf` when `XmWaylandHasDmabufFormat` reports compositor support (falling back automatically to native `wl_shm` subsurfaces on software compositors or `CK_VIEW_DISABLE_DMABUF=1`, and to `cairo-xlib` on X11/XWayland).
- **DPI-aware toolbar icons with text fallback:** Automatically loads `16x16`–`48x48` RGBA PNG toolbar icons (`document-open`, `document-save`, `go-previous`, `go-next`, `zoom-out`, `zoom-in`, `zoom-fit-best`, `zoom-original`, `object-rotate-left`, `object-rotate-right`, `transform-crop`, `preferences-desktop-wallpaper`) from `data/icons/toolbar` / `/usr/share/ck-core/icons/toolbar` (or `$CK_TOOLBAR_ICON_DIR`), composited onto the active CDE palette with automatic text-label fallback.

## Command-line options and session state

```sh
ck-view [image_path] [-session <session_id>] [Xt options...]
```

- **Desktop integration:** Registered via `data/applications/ck-view.desktop` and prepended to `VIMAGE` in CDE `dtopen` (`DisplayImage` / `CkView` action), so double-clicking PNG, JPEG, WebP, SVG, TIFF, or XPM files in `dtfile` opens `ck-view` directly.
- **CDE session state:** Saves and restores window geometry (`x`, `y`, `w`, `h`), `file_path`, `fit_mode`, and `zoom_pct` across CDE sessions via `WM_SAVE_YOURSELF` (`DtSessionSavePath` / `DtSessionRestorePath`).
