---
title: Screen Magnifier (ck-magnifier)
sidebar_label: Screen Magnifier
description: Full-screen cursor-tracking X11 screen magnifier using XComposite and click-through XFixes input shapes, paired with Motif zoom controls and dtwm Super+= / Super+- / Super+0 shortcuts.
---

# Screen Magnifier (`ck-magnifier`)

`ck-magnifier` (`CkMagnifier` X application class, window title **Screen Magnifier**) provides full-screen cursor-tracking magnification (`100%`–`400%` in `25%` steps) for **CK Core CDE (X11 / XLibre)** sessions, complementing `dtwm-wayland`'s built-in output render-pass magnifier on Wayland.

![Screen Magnifier window showing XmHeaderBar status header, Zoom Factor labeled scale, and quick preset buttons](../images/ck-magnifier-1.png)

*Captured from a freshly built `ck-magnifier` process linked against CK Core Motif ABI 9 (`b51fe4f7d`, `modern-light` profile) under CK Core CDE (`140732ca6fc8`).*

## Architecture and non-recursive capture

When zoom exceeds `100%`, `ck-magnifier` redirects top-level X11 windows into off-screen backing pixmaps (`XCompositeRedirectSubwindows(..., CompositeRedirectAutomatic)`) and composites mapped windows bottom-to-top via `XCompositeNameWindowPixmap` while explicitly skipping its own top-most `override_redirect` overlay window. Using proportional anchor-matched viewport panning (`src_x = rx * (sw - src_w) / sw`, `src_y = ry * (sh - src_h) / sh`) together with an empty `XFixes` input shape (`XFixesSetWindowShapeRegion(..., ShapeInput, 0, 0, empty_region)`), the magnified pixel under the X11 hardware cursor coincides 1:1 with the underlying root coordinate so click-through pointer clicks, drags, and Motif menus hit magnified controls accurately across the entire screen.

## Keyboard shortcuts and `dtwm` integration

In CDE X11 sessions, `dtwm` binds the same magnification shortcuts used by `dtwm-wayland`:

| Shortcut | Command | Result |
| --- | --- | --- |
| `Super+=` / `Super++` | `ck-magnifier --in` | Increase zoom by `25%` (up to `400%`, starting daemon automatically if needed) |
| `Super+-` | `ck-magnifier --out` | Decrease zoom by `25%` (unmapping the overlay cleanly at `100%`) |
| `Super+0` | `ck-magnifier --reset` | Reset zoom immediately to `100%` |

`ck-magnifier` publishes the active zoom percentage on the root window (`_CK_MAGNIFIER_ZOOM`) and synchronizes `_DT_ACCESSIBILITY_STATE` with `dtwm` (`f.set_accessibility zoom_pct=<pct>`), keeping **Style Manager → Accessibility** (`dtstyle -accessibility`) and root state inspection consistent across X11 and Wayland.

## Command-line options

```sh
ck-magnifier [--daemon] [--zoom 100..400] [--in] [--out] [--reset] [--quit]
```

- **No flags:** Opens the Motif **Screen Magnifier** control window built with CK Core Motif ABI 9 **`XmHeaderBar`** (live active/normal zoom subtitle plus trailing **Reset 100%** and **Close** actions with narrow-width overflow), **`XmLabeledScale`** (`100%`–`400%` in `25%` steps), and **`XmStackLayout`** quick-zoom preset buttons (**Zoom −**, **150%**, **200%**, **300%**, **Zoom +**), controlling the singleton daemon via `_CK_MAGNIFIER_CMD` (and spawning `--daemon` automatically when zooming above `100%`).
- **`--daemon`:** Runs headless in the background tracking pointer position at ~33 FPS whenever zoom `> 100%`.
- **`--zoom <100..400>` / `--in` / `--out` / `--reset` / `--quit`:** Sends an immediate IPC command to a running `ck-magnifier` instance (spawning `--daemon` automatically when zooming above `100%` if none is running).
