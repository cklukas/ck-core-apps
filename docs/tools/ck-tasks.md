---
title: Task Manager (ck-tasks)
sidebar_label: Task Manager
description: Actionable Motif system monitor with process SIGTERM/SIGKILL/renice controls, live Cairo overall and per-core CPU/RAM history plots, live /proc/net/dev RX/TX throughput meters, and systemd D-Bus service management.
---

# Task Manager (`ck-tasks`)

`ck-tasks` (`TasksManager` X application class, window title **Task Manager**) is an actionable multi-tab system and desktop monitor built on Motif's `XmTabStack` and the shared `CkTable` / `VerticalMeter` widgets.

## Notebook tabs

`ck-tasks` organizes system state across six tabs (opening on **Processes** by default) inside a proportional `XmTabStack` (`XmTABS_SCROLLED` with `XmNtabOverflowMenu = True` so narrow windows show `<` / `>` scroll arrows, mouse-wheel tab scrolling, and a `▾` overflow tab list without clipping tab labels) above a persistent four-segment status bar (`Processes`, `CPU Usage`, `Physical Memory`, and status text):

| Tab | Data sources | Capabilities |
| --- | --- | --- |
| **Applications** | Root X11 client properties (`_NET_CLIENT_LIST*`, `_DT_WM_CLIENT_LIST`, `XQueryTree`) + `/proc` | Lists top-level desktop windows (`Application`, `PID`, `Windows`, `Command`, `Class`) with live text filtering and **Close Window** (`WM_DELETE_WINDOW`). |
| **Processes** | `/proc/<pid>/{stat,status,cmdline,statm}` & `/proc/uptime` | Virtualized, sortable, click-selectable table (`CkTable` in `CK_TABLE_MODE_VIRTUAL`) showing `Image Name`, `PID`, `CPU (%)`, `Memory (MB)`, `Threads`, `Nice`, and `User/Session`, with **Show only my processes**, substring filtering, **End Process** (`SIGTERM`), **Force Kill...** (`SIGKILL` with a Motif confirmation whose default button, and `Return`, is **Cancel**), and **Priority...** (`-20..+19` via `setpriority` with `pkexec renice` fallback). |
| **Services** | `org.freedesktop.systemd1.Manager` (`ListUnits`, `ActiveEnterTimestampMonotonic`) + `systemd` / `BSD rc` / `SysV` unit trees | Displays live active/sub-state (`running`, `stopped`, `failed`, `disabled`), an **Order** column (the `S##` start number under SysV; under `systemd`, active services numbered in the order they were activated since boot, inactive ones blank and sorted by name), unit file inspection, **Show disabled services**, and **Start**, **Stop**, and **Restart** buttons invoking `StartUnit` / `StopUnit` / `RestartUnit` with `DBUS_HEADER_FLAG_ALLOW_INTERACTIVE_AUTHORIZATION` (authenticated seamlessly via [`ck-polkit-agent`](ck-polkit-agent.md)). |
| **Performance** | `/proc/stat` (aggregate + per-core `cpu0..cpuN`), `/proc/meminfo`, `/proc/loadavg` | Displays five segmented `VerticalMeter` columns (`CPU`, `Memory`, `Load 1m`, `Load 5m`, `Load 15m`) alongside a live 120-sample Cairo Xlib oscilloscope plot (`perfHistoryCanvas`) toggleable between **Overall chart** (CPU% + RAM%) and **Divided per-core chart** (`CPU 0..N-1` grid, or double-click canvas). |
| **Networking** | `/proc/net/dev`, `/sys/class/net/<iface>/{operstate,speed}`, `getifaddrs()` | Live RX/TX throughput table (`Interface`, `IPv4`, `RX Rate`, `TX Rate`, `RX Total`, `TX Total`, `Link`) paired with a rolling Cairo RX/TX throughput graph. |
| **Users** | `utmp` (`USER_PROCESS`), `/dev/<tty>`, `/proc/<pid>/stat` | Lists active login sessions (`User`, `TTY`, `Login Time`, `Idle`, `Host`, `PID`) and provides **Logout user (SIGHUP)** with a confirmation dialog (`kill(-pgrp, SIGHUP)`). |

### Service details

Selecting a service opens a details pane under the list with **File path**, **Symlink path** and the unit's state fields. Under `systemd`, **File path** is the unit file systemd loads, found along the system unit search path in its precedence order (`/etc/systemd/system.control`, `/run/systemd/transient`, generator directories, `/etc/systemd/system`, `/run/systemd/system`, `/usr/local/lib/systemd/system`, `/usr/lib/systemd/system`, `/lib/systemd/system`). Template instances such as `getty@tty1` show their `getty@.service` template. **Symlink path** is the alias or mask link in a unit directory when the name is one (a masked unit shows `/dev/null` as its file), and otherwise the first `*.wants` or `*.requires` link in `/etc/systemd/system` that enables the unit.

## Menus

- **File:** **New Window** (spawns another `ck-tasks` process), **Connect to Remote...**, **Exit**.
- **Options:** **Always on Top**, **Update Frequency** (`1s`, `2s` default, `5s`), and **Filter by User** (synchronized with the Processes tab checkbox).
- **View:** **Refresh** (forces an immediate poll) and quick tab switches (**Show Processes**, **Show Performance**, **Show Networking**).
- **Help:** **View Help** and **About**.

## Command-line options and session state

```sh
ck-tasks [-session <session_id>] [Xt options...]
```

- **CDE session state:** Saves and restores window geometry (`x`, `y`, `w`, `h`) and the active tab (`current_tab`) across CDE sessions via `DtSessionSavePath` / `DtSessionRestorePath`.
- **AT-SPI2 accessibility (`XM_ACCESSIBILITY=1`):** Both standard and virtualized `CkTable` instances register semantic `XmACCESSIBLE_TABLE` (`org.a11y.atspi.Table`), `Selection`, and `Action` providers via `XmAccessibilityGetDefault`, exposing live row/column counts, `GetAccessibleAt(row, col)` cell nodes with header-prefixed text, and programmatic row selection over D-Bus.
