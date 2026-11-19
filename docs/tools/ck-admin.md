---
title: System Administration (ck-admin)
sidebar_label: System Administration
description: Native Motif XmTabStack console for XDG Default Applications (mimeapps.list), Date/Time & NTP (timedate1), and Hardware Firmware Updates (fwupd).
---

# System Administration (`ck-admin`)

`ck-admin` (`CkAdmin` X application class) provides a native Motif `XmTabStack` system administration console for everyday workstation and laptop configuration across **CDE (Wayland)** and **CDE (X11 / XLibre)**. It is accessible from **Style Manager → Startup**, CDE **Application Manager → System_Admin**, `ck-status`, and `ck-launch`.

## Tabs and subsystems

| Tab | `--tab` slug | Backing interface | Capabilities |
| --- | --- | --- | --- |
| **Default Applications** | `default-apps` | `$XDG_CONFIG_HOME/mimeapps.list` (`~/.config/mimeapps.list`) + XDG `.desktop` directories | Scans installed XDG `.desktop` applications (`~/.local/share/applications`, `/usr/local/share/applications`, `/usr/share/applications`) and updates both `[Default Applications]` and `[Added Associations]` for **Web Browser** (`http`, `https`, `text/html`), **Mail Client** (`mailto`, `message/rfc822`), **File Manager** (`inode/directory`), **Text Editor** (`text/plain`), **PDF Viewer** (`application/pdf`), and **Image Viewer** (`image/png`, `image/jpeg`, `image/webp`) while preserving unrelated MIME entries. |
| **Date, Time & NTP** | `datetime` | `org.freedesktop.timedate1` (`/org/freedesktop/timedate1`) + `/usr/share/zoneinfo/zone1970.tab` | Displays the active IANA timezone, local and UTC wall-clock time, and NTP synchronization status; toggles **Network Time Protocol (NTP)** (`SetNTP`) and applies a selected timezone from a filterable IANA list (`SetTimezone` with interactive Polkit authorization via [`ck-polkit-agent`](ck-polkit-agent.md)). |
| **Firmware Updates** | `firmware` | `org.freedesktop.fwupd` (`/` on `org.freedesktop.fwupd`) | Queries `DaemonVersion`, enumerates hardware firmware devices (`GetDevices`) and available releases (`GetReleases`), highlights field-updatable components with pending firmware updates, and triggers metadata refresh (`RefreshMetadata`). |

## Command-line options

```sh
ck-admin [--tab default-apps|datetime|firmware] [-session <id>]
         [--summary]
         [--set-default <web|mail|files|editor|pdf|image> <app.desktop>]
         [--set-timezone <Area/City>]
         [--set-ntp <0|1>]
         [--fwupd-refresh]
```

- `--tab <name>`: Opens directly on `default-apps`, `datetime`, or `firmware`.
- `-session <id>`: Restores window geometry and the active tab saved during `WM_SAVE_YOURSELF` (`DtSessionSavePath` / `DtSessionRestorePath`).
- `--summary`: Prints a JSON snapshot of current default applications, `timedate1` clock/NTP state, and `fwupd` devices to `stdout`.
- `--set-default`, `--set-timezone`, `--set-ntp`, `--fwupd-refresh`: Non-interactive CLI actions for scripting and headless verification.
