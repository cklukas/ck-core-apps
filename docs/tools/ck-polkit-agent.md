---
title: Polkit Authentication Agent (ck-polkit-agent)
sidebar_label: Polkit Agent
description: Native CK Core Motif ABI 9 PolicyKit authentication agent for CDE (Wayland) and CDE (X11 / XLibre).
---

# Polkit Authentication Agent (`ck-polkit-agent`)

`ck-polkit-agent` (`CkPolkitAgent` X application class) is the native CK Core Motif ABI 9 (`libXm.so.9`) session daemon implementing the FreeDesktop `org.freedesktop.PolicyKit1.AuthenticationAgent` D-Bus interface (`/org/cde/PolicyKit1/AuthenticationAgent`) for both **CDE (Wayland)** (`dtwm-wayland`) and **CDE (X11 / XLibre)** (`dtwm`).

When an unprivileged desktop application or command (`pkexec`, Software Center, disk management, firewall, or system administration tools) requests privileged authorization from `polkitd`, `ck-polkit-agent` presents a centered, 3D-beveled CDE padlock authentication dialog instead of failing silently with *"No authentication agent available"*.

## Architecture and security hardening

- **Polkit 124+ socket activation & classic helper fallback:** Connects first to systemd's `/run/polkit/agent-helper.socket` (`polkit-agent-helper-1 --socket-activated`, sending `<username>\n<cookie>\n` so `SO_PEERPIDFD` verifies the registered agent process directly), and falls back automatically to `/usr/lib/polkit-1/polkit-agent-helper-1 <username>` on classic setuid installations.
- **Process memory hardening:** Calls `prctl(PR_SET_DUMPABLE, 0)` at startup on Linux to prevent core dumps and unprivileged `ptrace` inspection, stores typed responses in fixed-size buffers wiped via volatile byte-zeroing (`ck_polkit_zero_memory`) immediately after submission or cancellation, and masks echo-off prompts with `*` inside `XmTextField`'s `XmNmodifyVerifyCallback`.
- **Logind session & process subject registration:** Registers with `org.freedesktop.PolicyKit1.Authority` using `unix-session` (`XDG_SESSION_ID` or `org.freedesktop.login1.Manager.GetSessionByPID`) and falls back automatically to `unix-process` (`pid`, `/proc/<pid>/stat` field 22 `start-time`, `uid`) in container or non-`logind` environments.
- **Per-display singleton:** Acquires the `_CK_POLKIT_AGENT_OWNER` X11 selection so duplicate startups in `Xsession.wayland`, `dtsession --wayland`, or `Xsession` exit cleanly without conflict.

## Dialog controls and keyboard shortcuts

| Control / Key | Behavior |
| --- | --- |
| **Password (`XmTextField`)** | Receives initial keyboard focus when the modal dialog maps; masks `PAM_PROMPT_ECHO_OFF` input with `*`. |
| **Authenticate** / `Return` | Sends the entered credential to `polkit-agent-helper-1`; retries in-place with an inline status message if `FAILURE` is returned, or completes `BeginAuthentication` on `SUCCESS`. |
| **Cancel** / `Escape` | Closes the helper session, wipes buffered input, unmaps the dialog, and returns `org.freedesktop.PolicyKit1.Error.Cancelled`. |

## Command-line options

```sh
ck-polkit-agent [--status-file <path>] [--check-register] [Xt options...]
```

- `--status-file <path>`: Atomically writes registration metadata (`REGISTERED`, `PID`, `SUBJECT_KIND`, `AGENT_PATH`, `MOTIF_SO`, `DUMPABLE`) once initialized.
- `--check-register`: Connects to D-Bus, verifies `RegisterAuthenticationAgent` + `UnregisterAuthenticationAgent`, prints the chosen subject kind, and exits `0`.
