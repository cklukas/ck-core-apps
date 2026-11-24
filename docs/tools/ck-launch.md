---
title: Quick Launch (ck-launch)
sidebar_label: Quick Launch
description: Super / Alt+F2 keyboard-driven XDG application, open-window, CDE settings, and inline calculator launcher for CK Core CDE on Wayland and X11.
---

# Quick Launch (`ck-launch`)

`ck-launch` (`CkLaunch` X application class) provides an instant, keyboard-driven 3D-beveled Motif search launcher bound to `Super`, `Super+Space`, and `Alt+F2` in both **CDE (Wayland)** (`dtwm-wayland`) and **CDE (X11 / XLibre)** (`dtwm`).

## Search sources

| Badge | Source | Backend / Contract |
| --- | --- | --- |
| `[Calc]` | **Inline Calculator** | Evaluates arithmetic and scientific expressions (`+`, `-`, `*`, `/`, `%`, `^`, parentheses, `sqrt()`, `sin()`, `cos()`, `tan()`, `abs()`, `ln()`, `log()`, `pi`, `e`, hex `0x...`) live at the top of the result list. Pressing `Enter` copies the result to `CLIPBOARD`. |
| `[Win]` | **Open Windows** | Enumerates mapped windows via `zwlr_foreign_toplevel_manager_v1` under `CDE (Wayland)` and `_NET_CLIENT_LIST` / `WM_STATE` under `CDE (X11 / XLibre)`, activating and focusing the selected window across workspaces via `zwlr_foreign_toplevel_handle_v1.activate` or `_NET_ACTIVE_WINDOW`. |
| `[App]` | **XDG `.desktop` Apps** | Scans `$XDG_DATA_HOME/applications` (`~/.local/share/applications`) ahead of `$XDG_DATA_DIRS` (`/usr/local/share/applications`, `/usr/share/applications`, Flatpak exports, and Snap desktop entries), honoring Desktop File ID override precedence, `NoDisplay=true`, `Hidden=true`, `OnlyShowIn` / `NotShowIn`, `Terminal=true` (`dtterm -e`), and `Exec=` field-code expansion. |
| `[Set]` / `[CDE]` | **CDE Actions & Settings** | Provides direct access to *Application Manager*, *File Manager*, *Style Manager*, *Monitors & Display Scaling*, *System Status*, *Audio Mixer*, *Task Manager*, *Screen Grabber*, *Calculator*, *Terminal*, *Lock Display*, and installed Software Centers (*Ubuntu App Center*, *GNOME Software*, *Synaptic*, or APT update inspection). |

## Keyboard shortcuts

- `Super` (tap), `Super+Space`, or `Alt+F2`: Open or toggle `ck-launch` (singleton IPC via `_CK_LAUNCH_SINGLETON`).
- `Up` / `Down` / `PageUp` / `PageDown`: Move selection through ranked matches while keeping focus in the search input.
- `Enter` / `KP_Enter`: Launch the selected application/action (minting a Wayland `xdg_activation_v1` startup token via `XmWaylandRequestActivationToken` before dismissing `ck-launch` so the launched app raises cleanly and triggers the Front Panel `Busy` indicator), focus the selected window, or copy the calculator result.
- `Escape`: Dismiss `ck-launch`.

## Command-line options

```sh
ck-launch [--toggle | --daemon | --quit | --set-query <query> | --activate-selected]
ck-launch --eval "<expression>"
ck-launch --query "<text>" [--activate]
ck-launch --list-windows
```
