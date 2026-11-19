---
title: Package Installer (ck-pkg-install)
sidebar_label: Package Installer
description: Native Motif on-demand application package installer driving APT, DNF, YUM, Pacman, Zypper, APK, and FreeBSD pkg via Polkit authentication.
---

# Package Installer (`ck-pkg-install`)

`ck-pkg-install` (`CkPkgInstall` X application class) is the native CK Core Motif ABI 9 (`libXm.so.9`) on-demand package installer invoked when a user double-clicks an uninstalled-but-available application entry in the CDE Application Manager.

When `dtappintegrate-xdg` indexes Application Manager groups (`Internet`, `Graphics`, `Office`, `Media_Tools`, `Games`, `Education`, `System`, `Tex`), applications that are not currently installed on disk are checked against the host distribution's package registry:

- **Installed applications** keep their full-color icon and launch directly.
- **Uninstalled applications available in the system package registry** render an automatically desaturated grayscale icon overlaid with a bottom-right blue downward download arrow badge (`↓`), and invoke `ck-pkg-install` on double-click.
- **Uninstalled applications absent from the package registry** (such as discontinued proprietary stubs like `skype` or `nxclient`) are hidden automatically.

## Supported package manager backends

`ck-pkg-install` auto-detects the active system package manager (overridable with `CK_PKG_BACKEND` for testing):

| Backend | Distribution family | Registry query | Privileged install command |
| --- | --- | --- | --- |
| `apt` | Debian, Ubuntu, Linux Mint | `apt-cache policy -- <pkg>` + `apt-cache show` | `pkexec /bin/sh -c 'export DEBIAN_FRONTEND=noninteractive; apt-get install -y -- "$1" \|\| (apt-get update && apt-get install -y -- "$1")' ck-pkg-install <pkg>` |
| `dnf` | Fedora, RHEL 8+, Rocky, AlmaLinux | `dnf info -q -- <pkg>` | `pkexec dnf install -y -- <pkg>` |
| `yum` | RHEL / CentOS 7 | `yum info -q -- <pkg>` | `pkexec yum install -y -- <pkg>` |
| `pacman` | Arch Linux, Manjaro | `pacman -Si -- <pkg>` | `pkexec pacman -S --noconfirm --needed -- <pkg>` |
| `zypper` | openSUSE Leap / Tumbleweed | `zypper --non-interactive info -- <pkg>` | `pkexec zypper --non-interactive install -- <pkg>` |
| `apk` | Alpine Linux | `apk search -e <pkg>` | `pkexec apk add -- <pkg>` |
| `pkg` | FreeBSD | `pkg rquery '%n\|%v\|%c' <pkg>` | `pkexec pkg install -y -- <pkg>` |

Package names are validated against a strict `[A-Za-z0-9][A-Za-z0-9.+_-]*` allowlist before querying or passing `-- <pkg>` to the privileged backend, preventing option or shell injection. Interactive privilege elevation is handled seamlessly by [`ck-polkit-agent`](ck-polkit-agent.md).

## Command-line interface

```sh
ck-pkg-install --pkg <pkg[,alt_pkg...]> [--label <Display Name>] [--exec <launch_cmd>] [--auto-install]
ck-pkg-install --check <pkg[,alt_pkg...]>
```

| Option | Purpose |
| --- | --- |
| `--pkg <spec>` | Comma-separated list of candidate package names to resolve in order (for example `chromium,chromium-browser`). |
| `--label <name>` | Human-readable application title displayed in the Motif window header and prompt. |
| `--exec <cmd>` | Command launched automatically after installation when **Install & Launch** is chosen (or immediately without prompting if the binary was already installed externally). |
| `--auto-install` | Starts the installation immediately once the Motif window maps. |
| `--check <spec>` | Headless probe mode: prints `AVAILABLE\t<backend>\t<matched_pkg>\t<version>` (exit `0`) or `UNAVAILABLE` (exit `1`). |

After a successful installation (`exit 0`), `ck-pkg-install` invokes `/usr/dt/bin/dtappintegrate --xdg`, `dtappgather -r`, and `dtaction ReloadActions` so the Application Manager icon transitions immediately from its grayed download-badge state to its full-color installed icon.
