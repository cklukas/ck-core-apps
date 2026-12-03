---
title: System Administration (ck-admin)
sidebar_label: System Administration
description: Native Motif XmTabStack console for XDG Default Applications (mimeapps.list), Date/Time & NTP (timedate1), Hardware Firmware Updates (fwupd), and Users (accountsservice).
---

# System Administration (`ck-admin`)

`ck-admin` (`CkAdmin` X application class) provides a native Motif `XmTabStack` system administration console for everyday workstation and laptop configuration across **CDE (Wayland)** and **CDE (X11 / XLibre)**. It is accessible from **Style Manager → Startup**, CDE **Application Manager → System_Admin**, `ck-status`, and `ck-launch`.

## Tabs and subsystems

| Tab | `--tab` slug | Backing interface | Capabilities |
| --- | --- | --- | --- |
| **Default Applications** | `default-apps` | `$XDG_CONFIG_HOME/mimeapps.list` (`~/.config/mimeapps.list`) + XDG `.desktop` directories | Scans installed XDG `.desktop` applications (`~/.local/share/applications`, `/usr/local/share/applications`, `/usr/share/applications`) and updates both `[Default Applications]` and `[Added Associations]` for **Web Browser** (`http`, `https`, `text/html`), **Mail Client** (`mailto`, `message/rfc822`), **File Manager** (`inode/directory`), **Text Editor** (`text/plain`), **PDF Viewer** (`application/pdf`), and **Image Viewer** (`image/png`, `image/jpeg`, `image/webp`) while preserving unrelated MIME entries. |
| **Date, Time & NTP** | `datetime` | `org.freedesktop.timedate1` (`/org/freedesktop/timedate1`) + `/usr/share/zoneinfo/zone1970.tab` | Displays the active IANA timezone, local and UTC wall-clock time, and NTP synchronization status; toggles **Network Time Protocol (NTP)** (`SetNTP`) and applies a selected timezone from a filterable IANA list (`SetTimezone` with interactive Polkit authorization via [`ck-polkit-agent`](ck-polkit-agent.md)). |
| **Firmware Updates** | `firmware` | `org.freedesktop.fwupd` (`/` on `org.freedesktop.fwupd`) | Queries `DaemonVersion`, enumerates hardware firmware devices (`GetDevices`) and available releases (`GetReleases`), highlights field-updatable components with pending firmware updates, and triggers metadata refresh (`RefreshMetadata`). |
| **Users** | `users` | `org.freedesktop.Accounts` (accountsservice) | Lists the human user accounts (system accounts are hidden) with full name, account type, lock and automatic-login state, home folder, shell and last login. **Add User...** creates a Standard or Administrator account, **Set Password...** changes a password, **Delete User...** removes an account and optionally its home folder, and the full name, **Administrator**, **Account locked** and **Log in automatically** settings are edited in place. |

## Window size

The window opens at the size its content needs: the full tab row with all four
tabs, and the widest label, status line and control row of any tab, measured
in the current font at the current display scale. On the **Default
Applications** tab the selection menus line up after the widest category
label. On a screen too small for that size the window opens at nine tenths of
the screen width and height instead. A size saved with `-session` takes
precedence.

## Users

The **Users** tab needs the `accountsservice` daemon, which Ubuntu and Debian
desktop installations already run. Without it the tab explains what is missing
and every action stays disabled.

Every change goes through accountsservice with interactive authorization
allowed, so [`ck-polkit-agent`](ck-polkit-agent.md) asks for an administrator
password when the system policy requires one. ck-admin waits up to two minutes
for that answer; the window does not redraw while the password prompt is open.

- **Passwords** are hashed inside ck-admin with libxcrypt's default method
  (yescrypt on current distributions) and only the hash is sent to
  accountsservice. The password fields show `*` and keep the typed text out of
  the widget; the buffers are cleared when the dialog closes. Builds without
  libxcrypt (`pkg-config libxcrypt`) leave **Set Password...** disabled; set
  passwords with `passwd(1)` there.
- **New users** get no password unless one is entered in **Add User...**;
  accountsservice then reports the account as locked, and it cannot log in
  until a password is set.
- **Delete User...** keeps the home folder unless **Also delete the home folder
  and all of its files** is checked. `Return` and the initial keyboard focus
  go to **Cancel**.
- **Self-protection:** the account you are logged in with cannot be deleted,
  locked, or changed from Administrator to Standard here, so the session cannot
  lock itself out.
- **User names** must start with a lowercase letter or `_` and use only `a-z`,
  `0-9`, `_` and `-` (at most 32 characters). Full names cannot contain `:` or
  control characters, because they are stored in the `passwd` GECOS field.

## Command-line options

```sh
ck-admin [--tab default-apps|datetime|firmware|users] [-session <id>]
         [--summary]
         [--set-default <web|mail|files|editor|pdf|image> <app.desktop>]
         [--set-timezone <Area/City>]
         [--set-ntp <0|1>]
         [--fwupd-refresh]
```

- `--tab <name>`: Opens directly on `default-apps`, `datetime`, `firmware`, or `users`.
- `-session <id>`: Restores window geometry and the active tab saved during `WM_SAVE_YOURSELF` (`DtSessionSavePath` / `DtSessionRestorePath`).
- `--summary`: Prints a JSON snapshot of current default applications, `timedate1` clock/NTP state, `fwupd` devices, and user accounts (name, full name, UID, administrator, locked, automatic login) to `stdout`.
- `--set-default`, `--set-timezone`, `--set-ntp`, `--fwupd-refresh`: Non-interactive CLI actions for scripting and headless verification.
