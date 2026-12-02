---
title: System Status & Notifications (ck-status)
sidebar_label: System Status
description: Workstation and laptop power/battery, native Motif Wi-Fi/VPN onboarding, NetworkManager SecretAgent, BlueZ pairing agent, MPRIS media transport, FreeDesktop Notifications server, StatusNotifier tray, and Front Panel gauge for CK Core CDE.
---

# System Status & Notifications (`ck-status`)

`ck-status` (`CkStatus` X application class) provides modern Linux desktop notifications, `StatusNotifier` background tray hosting, native Wi-Fi/VPN onboarding, Bluetooth discovery and pairing, MPRIS media transport, and laptop/workstation hardware telemetry in an authentic 1995 SunSoft / IBM CDE Motif interface that runs identically on **CDE (Wayland)** and **CDE (X11 / XLibre)**, with a top 4-card recessed telemetry header strip and a single-column `XmForm` *Overview* dashboard alongside dedicated *Notifications & Tray*, *Power & Battery*, *Network & Wi-Fi*, and *Bluetooth* pages.

## Subsystems

| Subsystem | Data source / D-Bus interface | Capabilities |
| --- | --- | --- |
| **Desktop Notifications** | `org.freedesktop.Notifications` (`/org/freedesktop/Notifications`) | Hosts standard Linux notifications (`notify-send`, browsers, mailers), renders clickable notification action buttons (`ActionInvoked` + `"default"` click action + `"resident"` persistence) on both 3D-beveled CDE toast banners and the *Notifications & Tray* history list, supports *Do Not Disturb*, and toggles `$HOME/.dt/notifications.unread` for the Front Panel's central Switch indicator lamp. The service answers `org.freedesktop.DBus.Introspectable`, so typed clients such as `gdbus` marshal `Notify` correctly, and a `replaces_id` sent as `int32` by untyped clients is accepted. |
| **System Tray (`SNI`)** | `org.kde.StatusNotifierWatcher` & `org.freedesktop.StatusNotifierWatcher` (`/StatusNotifierWatcher`) | Hosts modern Linux background tray items, decodes network-byte-order ARGB32 `IconPixmap` icons onto Motif controls, tracks `NameOwnerChanged` disconnects, and dispatches `Activate`, `SecondaryActivate`, and `ContextMenu`. |
| **Power, Profiles & Lid/Idle Policy** | `/sys/class/power_supply/*` + `org.freedesktop.UPower.PowerProfiles` (`net.hadess.PowerProfiles` / `/sys/firmware/acpi/platform_profile` fallback) + `org.freedesktop.UPower` + `org.freedesktop.login1` | Displays an AA-proportioned 4-cell battery, AC mains power plug icon, charge percentage, watt draw, runtime/charge estimate, and CPU/load averages; switches **Power Saver** (`power-saver`), **Balanced** (`balanced`), and **Performance** (`performance`) profiles interactively; configures separate **AC** and **On Battery** idle auto-suspend timers plus **Laptop Lid Close** policy (*Suspend on Battery / Clamshell when Docked*, *Always Suspend*, *Lock Screen Only*, *Do Nothing*) persisted in `~/.config/ck-core/power-policy.conf` and enforced across both `dtwm-wayland` and X11 (`XScreenSaverQueryInfo` + RandR clamshell internal-panel disable vs. `login1.Manager.Suspend`); and restores X11 Night Light CRTC gamma ramps and VRR output properties from `~/.dt/display_ergonomics.conf` at session startup. |
| **Network, Wi-Fi Onboarding & VPN** | `org.freedesktop.NetworkManager` + `org.freedesktop.NetworkManager.SecretAgent` (`/org/freedesktop/NetworkManager/SecretAgent`) | Lists scanned Wi-Fi networks (`[Open]`, `[WPA2/WPA3-PSK]`, `[WPA3-SAE]`, `[WPA-Enterprise 802.1X]`, `[Saved]`) and saved **VPN / WireGuard** profiles; onboards new Personal (`wpa-psk`/`sae`), Enterprise `802.1X` (`PEAP`/`TTLS`, `MSCHAPv2`/`PAP`, identity, CA cert / system CA, password), Open, and **Hidden Wi-Fi** networks via native Motif dialogs (`AddAndActivateConnection`); activates/disconnects VPNs; and answers `SecretAgent.GetSecrets` prompts asynchronously for saved Wi-Fi and VPN (`a{ss}`) connections. |
| **Bluetooth & Pairing Agent** | `org.bluez` (`ObjectManager`, `Adapter1`, `Device1`) + `org.bluez.Agent1` (`/org/ckcore/bluez/agent`) | Registers as the session's `KeyboardDisplay` default BlueZ pairing agent; toggles adapter power and live **Scan Devices** (`StartDiscovery` / `StopDiscovery`); executes **Pair**, **Connect**, **Disconnect**, **Trust / Untrust**, and **Forget** (`RemoveDevice`); and presents non-blocking Motif modals for 6-digit passkey numeric comparison (`RequestConfirmation`), PIN/passkey entry, display codes, and service authorization. |
| **Audio Summary & MPRIS Media** | `libpulse` + `org.mpris.MediaPlayer2.Player` | Displays default PipeWire / PulseAudio output sink and microphone volume/mute status, one-click launch of [`ck-mixer`](../tools/ck-mixer.md), active MPRIS media player track/artist status with **Prev**, **Play / Pause**, and **Next** transport controls on *Overview*, and an inline 3D-beveled **MPRIS2 Media Transport Popup** (`--media-popup`, **Panel → Media Transport Popup**, or middle-click / context menu on the Front Panel `--gauge`). |
| **Software & Security Updates** | `/var/lib/update-notifier/updates-available` (`CK_STATUS_UPDATES_FILE`) | Reports pending package and security update counts on the *Overview* tab and launches the installed Software Center (*Ubuntu App Center*, *Software Updater*, *GNOME Software*, *Synaptic*, or APT terminal inspection). |

## Front Panel integration and modes

`ck-status` integrates with the genuine CDE Front Panel (`dtwm` and `dtwm-panel`) in three complementary ways:

1. **Central Switch Notification Lamp (`dtwm.fp`):** Slot 3 of the central workspace Switch monitors `$HOME/.dt/notifications.unread` (`MONITOR_TYPE file`), lighting up automatically when unread notifications arrive and launching `ck-status --tab notifications` when clicked.
2. **Slide-Up *System & Hardware* Subpanel (`SystemSubpanel`):** Provides dedicated controls for *System Status*, *Power & Battery*, *Network & Wi-Fi*, *Bluetooth*, *Audio Mixer* (`ck-mixer`), and *Monitors & Display*. Right-clicking any subpanel item and choosing **Copy To Main Panel** promotes it permanently onto the main Front Panel.
3. **Interactive 4-Quadrant Live Gauge (`ck-status --gauge`):** Embeds a borderless `74×54` `TYPE client` (`CLIENT_NAME ck-status-gauge`) instrument cluster in `~/.dt/types/ckstatus_gauge.fp` showing Wi-Fi signal bars, Bluetooth + notification/SNI lamp, and either an AA-proportioned battery + AC plug + percentage (on laptops) or the 3D CDE AC mains plug + live CPU usage percentage (on desktop workstations without a battery). Clicking individual quadrants opens the corresponding tab directly.

## Command-line options

```sh
ck-status [--tab overview|notifications|power|network|bluetooth]
          [--daemon] [--gauge] [--media-popup] [--pin-gauge | --unpin-gauge] [--standalone]
```

- `--daemon`: Starts unmapped as the session notification, `StatusNotifierWatcher`, `NetworkManager` `SecretAgent`, and `BlueZ` `Agent1` service (automatically invoked by `Xsession.wayland` and X11 session startup); subsequent `ck-status --tab <name>` invocations raise and switch the running instance over `org.ckcore.Status`.
- `--gauge`: Runs as a compact `74×54` Front Panel `TYPE client` instrument cluster (`WM_CLASS` `ck-status-gauge`).
- `--pin-gauge` / `--unpin-gauge`: Installs or removes `~/.dt/types/ckstatus_gauge.fp` and reloads the Front Panel.
