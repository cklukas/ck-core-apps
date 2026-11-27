---
title: Plasma Demo (ck-plasma-1)
sidebar_label: Plasma Demo
description: Multi-process animated plasma demo exercising worker-pipe IPC and live minimized desktop icon rendering at up to 30 FPS.
---

# Plasma Demo (`ck-plasma-1`)

`ck-plasma-1` (`CkPlasma` X application class, window title **Plasma Animation**) is a dual-runtime multi-process real-time mathematical plasma animation demo supporting both native Wayland (`<Xm/Wayland.h>` zero-copy shared `wl_shm` subsurfaces) and X11/XLibre/XWayland (`Pixmap` + `XCopyArea`), while exercising CK Core CDE's live minimized desktop icon path.

| `32×32` icon | `48×48` icon | `64×64` icon | `96×96` icon |
| --- | --- | --- | --- |
| ![Plasma icon at 32x32](../images/icon-sizes/plasma-32.png) | ![Plasma icon at 48x48](../images/icon-sizes/plasma-48.png) | ![Plasma icon at 64x64](../images/icon-sizes/plasma-64.png) | ![Plasma icon at 96x96](../images/icon-sizes/plasma-96.png) |

## Dual-runtime multi-process rendering pipeline

At startup, `ck-plasma-1` queries `sysconf(_SC_NPROCESSORS_ONLN)` (up to 8 workers) and forks one worker process per CPU core connected over `AF_UNIX` `socketpair()` channels:

```mermaid
flowchart LR
    Timer["33 ms Xt Timer (up to 30 FPS)"] --> Parent["UI Process (ck-plasma-1)"]
    Parent -- "CkPlasmaTask (+ SCM_RIGHTS memfd)" --> Workers["N Worker Processes (plasma_renderer.c)"]
    Workers -- "28-byte Ack (Wayland) or RGBA Frame (X11/Icon)" --> Parent
    Parent -- "Wayland: XmWaylandIsActive" --> Sub["wl_subsurface + wl_shm_pool + wp_viewporter + wp_fifo_v1"]
    Parent -- "X11: !XmWaylandIsActive" --> Win["Main XmDrawingArea Pixmap (XPutImage + XCopyArea)"]
    Parent -- "IconicState / Startup" --> Icon["XmNiconPixmap / xdg-toplevel-icon-v1 / WM_HINTS"]
```

- **Native Wayland zero-copy `wl_shm` ring (`XmWaylandIsActive(display)`):** Allocates a refcounted 6-slot `memfd` / POSIX shared-memory `wl_shm_pool` (`WL_SHM_FORMAT_XRGB8888`) mapped `MAP_SHARED` and passed once per pool generation to each worker via `SCM_RIGHTS`. Workers rasterize directly into their assigned `wl_shm_pool` buffer slot at full physical `dip * scale` resolution and return only a 28-byte header, eliminating per-frame `malloc`s, pipe pixel copies, and `XCreatePixmap`/`XPutImage`/`XCopyArea` roundtrips. Frames present onto a desynchronized `<Xm/Wayland.h>` `wl_subsurface` scaled via `wp_viewporter` and paced via `XmWaylandSetSurfaceFifo` (`wp_fifo_v1`), releasing slot references asynchronously on `wl_buffer.release`.
- **Full X11 / XLibre / XWayland runtime compatibility (`!XmWaylandIsActive(display)`):** Automatically selects the standard X11 `Pixmap` + `XPutImage` + `XCopyArea` presentation path with reusable per-worker buffers and zero Wayland runtime assumptions (can also be forced explicitly via `CK_PLASMA_FORCE_X11=1`).
- **Non-blocking UI loop:** Worker sockets register with `XtAppAddInput` (`XtInputReadMask`). Completed frames are reordered by `frame_index`, bounded to at most three in-flight frames (`CK_PLASMA_MAX_PENDING = 3`), and tagged with a monotonically increasing `generation` counter so resize, DPI scale, or minimize transitions immediately discard stale frames without leaking shared-memory pools.
- **Seam-free 240-frame sequences:** `plasma_renderer.c` evaluates an 8-iteration trigonometric/hyperbolic-tangent field over a 240-step cycle, modulating sequence parameters with a `0.5 * (1 - cos(t))` envelope so transitions between 240-frame variations have zero visual seam.
- **Live window & desktop icon rendering:** Seeds `XmNiconPixmap` (`xdg-toplevel-icon-v1` on Wayland and `WM_HINTS` `IconPixmapHint` on X11) at startup, and when minimized (`IconicState`) detaches the Wayland subsurface and switches worker tasks to `dtwm`'s advertised `WM_ICON_SIZE` (`32×32`–`96×96`) at up to 30 FPS. Publishes runtime telemetry in `_CK_PLASMA_STATE`.

See [High-resolution dynamic icons](../dynamic-icons.md#motion-in-the-minimized-icon-path) for sequential motion captures.

## Command-line options and session state

```sh
ck-plasma-1 [-session <session_id>] [Xt options...]
```

- **CDE session state:** Saves and restores window geometry (`x`, `y`, `w`, `h`) via `DtSessionSavePath` / `DtSessionRestorePath`.
