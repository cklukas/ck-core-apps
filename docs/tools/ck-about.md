---
title: About CK-Core (ck-about)
sidebar_label: About CK-Core
description: Tabbed Motif About dialog reporting CK-Core, CDE, Motif toolkit, and operating system information.
---

# About CK-Core (`ck-about`)

`ck-about` (`CkAbout` X application class, window title **About CK-Core**) is a standalone desktop information utility built on CK Core Motif ABI 9 `XmDockLayout`, `XmHeaderBar`, `XmNotebook`, and a trailing `XmFlexLayout` action bar. It reports version and platform metadata for CK-Core, CDE, CK Core Motif, and the host operating system. The same shared implementation (`src/shared/about_dialog.c`) drives the **Help → About** dialogs across the rest of the CK Core Apps suite.

![About CK-Core running under CK Core CDE (`dtwm`, `7dd3ff5ea544`) with CK Core Motif ABI 9 (`ca1d58bd8417`)](../images/ck-about-1.png)

## Notebook tabs

| Tab | Reported fields | Source |
| --- | --- | --- |
| **About** | CK-Core logo (DPI-scaled `1x`–`4x` from `96 DPI`), title, and copyright | Compiled XPM asset (`src/shared/ck-core.l.pm`) |
| **CDE** | `Version`, `Major / Revision / Update`, `Version Number` | `<Dt/Dt.h>` (`DtVERSION_STRING`, `DtVERSION`, `DtREVISION`, `DtUPDATE_LEVEL`, `DtVERSION_NUMBER`) |
| **Motif** | `Version`, toolkit description, and LGPL v2.1 license summary | `<Xm/Xm.h>` (`XmVERSION_STRING`) |
| **OS** | `Distributor ID`, `Description`, `Release`, `Codename` | `lsb_release -i/-d/-r/-c -s` (falls back to `n/a` when `lsb_release` is not installed) |

## Controls and keyboard navigation

- **`Return` / `Enter`:** Activates the default **OK** button and closes `ck-about`.
- **`Escape` (`osfCancel`):** Closes `ck-about` from any focused widget or notebook tab.
- **Tab traversal:** Standard Motif keyboard navigation switches between notebook tabs and the **OK** button.
- **Initial placement:** Centers itself on the default X11 screen (`400` px minimum width, `320` px minimum height) when launched without prior session geometry.

## Command-line options and session state

```sh
ck-about [-session <session_id>] [Xt options...]
```

- **CDE session state:** Handles `WM_SAVE_YOURSELF` via `DtSessionSavePath` / `DtSessionRestorePath`, preserving window geometry (`x`, `y`, `w`, `h`) and the active 1-based notebook tab (`page`) across CDE logout and login.
