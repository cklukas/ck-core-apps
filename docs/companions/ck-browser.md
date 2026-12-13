---
title: Web Browser (ck-browser)
sidebar_label: Web Browser
description: Multi-tab Motif web browser powered by Chromium Embedded Framework with bookmarks bar, find in page, downloads, history, preferences, TLS certificate inspector, and live favicon icons.
---

# Web Browser (`ck-browser`)

`ck-browser` (`CkBrowser` X application class, window title **Internet Web Browser**) embeds Chromium Embedded Framework (CEF) inside a native Motif/CDE shell built on `XmTabStack`. It provides multi-tab browsing, a Netscape-format bookmark manager and bookmarks bar, Find in Page, a Downloads Manager, browsing history with address bar autocomplete, native Motif web dialogs, TLS certificate inspection, Chromium DevTools, CDE session persistence, and dynamic desktop window icons driven by the active tab's favicon.

| `32×32` icon | `48×48` icon | `64×64` icon | `96×96` icon |
| --- | --- | --- | --- |
| ![Browser favicon icon at 32x32](../images/icon-sizes/browser-32.png) | ![Browser favicon icon at 48x48](../images/icon-sizes/browser-48.png) | ![Browser favicon icon at 64x64](../images/icon-sizes/browser-64.png) | ![Browser favicon icon at 96x96](../images/icon-sizes/browser-96.png) |

## Key features

- **Tabbed Motif interface (`XmTabStack`):**
  - Uses proportional scrolled tabs (`XmTABS_SCROLLED` + `XmNtabOverflowMenu = True`) with mouse-wheel tab scrolling, middle-click tab closing, a bounded **Reopen Closed Tab** (`Ctrl+Shift+T`) stack, and a right-hand `<` / `>` / `▾` overflow menu.
  - Closing the last open tab keeps the window open and shows a dedicated **No Open Tabs** Motif start panel with large action buttons plus clickable **Favorites & Recent Sites** quick-launch buttons.
  - **Theme-colored active tabs:** An injected renderer bridge inspects `<meta name="theme-color">` and document background styles to tint the active Motif tab header to match the current site.
  - **Right-click tab menu:** Supports **Reload**, **Duplicate Tab**, **Mute / Unmute Tab** (`[Muted]`), **Pin / Unpin Tab** (`[P]`, protected from Close Tabs to The Right), **Close Tab**, **Close Tabs to The Right**, and **Move Tab to New Window**.
- **Error pages, per-site zoom & Reader Mode:**
  - Shows clean CDE-styled HTML error pages on load failures with a **Try Again** button, and a Motif security warning dialog on invalid TLS certificates with **Go Back (Safe)** and session-only **Proceed Anyway (Unsafe)**.
  - Persists per-site zoom levels (`ck-browser-zoom.tsv`) and restores them automatically per host.
  - Includes **File → Save Page As... (`Ctrl+S`)**, **Edit → Copy Page Link (`Ctrl+Shift+C`)**, and **View → Reader Mode (`Alt+R`)**.
- **Privacy, Speed & Power-User Controls:**
  - **Private Windows (`Ctrl+Shift+N` / `--ck-private`):** Ephemeral session cookies, disabled history logging, and `[Private]` window title.
  - **Opt-in Ad & Tracker Blocker:** Toggleable in `Edit → Preferences... → Privacy` (off by default), combining a built-in domain list with optional `$XDG_CONFIG_HOME/ck-core/ck-browser-blocklist.txt`.
  - **Popup Blocker, Proxy & User-Agent:** Blocks unsolicited popups with `View → Allow Blocked Popups`, and provides **System / Direct / Manual Proxy** and **Custom User-Agent** settings in `Edit → Preferences... → Network`.
- **Single-instance CDE handoff, Drag & Drop & Built-in Help:**
  - Running `ck-browser <url>` while a primary browser window is open forwards the URL over `$XDG_RUNTIME_DIR/ck-browser.sock` to open a new tab and raise the existing window (bypassed with `--ck-new-window` or `--ck-private`).
  - Supports dropping local files from CDE File Manager onto the browser (`CefDragHandler`) and provides a scrollable Motif Quick Reference under **Help → View Help**.
- **Navigation toolbar, Bookmarks Bar & status bar:**
  - **Back** / **Forward** (right-click either button for a per-tab session history dropdown), **Reload / Stop**, **Home** (right-click to set blank or current page), live **favicon** badge, **URL entry field** with live bookmark + history autocomplete, quick **Bookmark** status button, and **New Tab (`+`)** button.
  - **First-use search engine prompt:** When non-URL text is entered in the address bar for the first time, `ck-browser` prompts to choose a search engine (DuckDuckGo, Startpage, Wikipedia, Google, or a custom `%s` URL template) or disable auto-search for direct URL/host lookup.
  - **Bookmarks Bar** (`View → Bookmarks Bar`, `Ctrl+Shift+B`, visible by default): Displays pinned favorites with favicons, top-level folder dropdowns, an overflow menu, and right-click actions (`Open in New Tab`, `Edit Bookmark...`, `Remove from Bookmarks Bar`, `Delete Bookmark`).
  - **Status bar** (`View → Status Bar`): Four-part sunken bar showing hover URL / loading progress, a clickable live **Downloads** indicator, a clickable **TLS security status** segment that opens the **Connection & Certificate Details** dialog, and interactive **Zoom** controls (`25%`–`500%`).
- **Find in Page (`Ctrl+F`) & global shortcuts:**
  - Collapsible Motif Find Bar with incremental search, **Prev** / **Next**, **Match Case**, live `N / M` match count (`CefFindHandler`), `Enter` / `Shift+Enter` stepping, and `Esc` dismiss.
  - `CefKeyboardHandler` intercepts browser shortcuts even when focus is inside the embedded Chromium viewport.
- **Downloads Manager & native Motif web dialogs:**
  - Auto-saves downloads to `~/Downloads` (with `file (1).ext` collision numbering) or prompts via `XmFileSelectionDialog` when configured in Preferences.
  - **Downloads Manager (`Ctrl+J`)**: Lists active and completed downloads (with a `"No downloads yet."` empty state) with an inline visual progress bar and percentage (`[#####-----]  50%`) alongside byte counts, plus **Pause / Resume**, **Cancel**, **Open File**, **Show in Folder** (`dtfile` with `xdg-open` fallback), and **Clear Completed**.
  - Native Motif dialogs for JavaScript `alert` / `confirm` / `prompt` / `beforeunload`, `<input type="file">` file choosers, HTTP Basic/Digest authentication (masked password), and site permission requests with a **"Remember for this site"** option. All secondary dialogs wire `Enter` (default action), `Esc` (cancel/close), and `WM_DELETE_WINDOW` consistently.
  - **Unicode & international URL display:** Shares an Xft Unicode `XmRenderTable` across tabs, the address bar, status bar, Bookmarks Bar, Bookmark Manager, History Manager, Downloads Manager, and autocomplete lists, and decodes valid non-ASCII UTF-8 percent-encoded URL paths and queries for readable display while preserving raw URLs for navigation and copy.
- **Browsing History (`Ctrl+H`) & Preferences (`Edit → Preferences...`):**
  - Searchable History Manager backed by `ck-browser-history.tsv` with Open, Open in New Tab, Delete, and Clear History.
  - Tabbed Preferences dialog (**General**, **Search**, **Downloads**, **Privacy**, **Network**) persisted in `ck-browser.conf`, including clearing history, saved site permissions, and opening the **Cookies & Site Data Inspector** (`Edit → Cookies & Site Data...` or `Preferences → Privacy → Manage Cookies & Site Data...`) to filter, inspect, and delete cookies per site or globally.
- **Quick Tab Switcher (`Ctrl+Shift+A`):**
  - Keyboard-driven filterable Motif dialog (`Navigate → Switch Tab...`) listing all open tabs (title + URL) with `Up`/`Down`/`Enter`/`Esc` navigation for fast switching in multi-tab sessions.
- **Bookmarks & live cross-window sync:**
  - Stores bookmarks in standard Netscape HTML format (`bookmarks.html`) with nested folders, inline base64 PNG favicons, **Move Up / Move Down** entry reordering in the Bookmark Manager, and `SHOW_IN_MENU` flags, polling every second to stay synchronized across windows.
- **Sandbox auto-detection:**
  - Enables Chromium's sandbox automatically when unprivileged Linux user namespaces or a root-owned `04755` setuid `chrome-sandbox` binary are available, and falls back cleanly to `no_sandbox = 1` when restricted (e.g. AppArmor userns restriction, containers, root user, `--no-sandbox`, or `CK_BROWSER_NO_SANDBOX=1`).
- **Context menu, Printing & Developer Tools:**
  - Supports **Print... (`Ctrl+P`)**, **Print to PDF...**, **View Page Source (`Ctrl+U`)**, **Full Screen (`F11`)**, and **Developer Tools (`F12` / `Ctrl+Shift+I` / right-click Inspect)**.
- **Native Wayland & XWayland integration:**
  - Under standard `dtwm-wayland` + `Xwayland`, `ck-browser` declares `ck_motif_prefer_x11` (`<Xm/Wayland.h>`) so windowed X11/Motif embedding stays active even if `CK_MOTIF_BACKEND=wayland` is exported, normalizes Wayland session/IM variables (`XDG_SESSION_TYPE=x11`, `GDK_BACKEND=x11`, clearing Wayland-only `GTK_IM_MODULE`/`QT_IM_MODULE`), and only forces `--disable-gpu` when software rendering is detected (`WLR_RENDERER=pixman`, `DTWM_WAYLAND_RENDERER=pixman`, `LIBGL_ALWAYS_SOFTWARE=1`, missing `libGL`, or `CK_BROWSER_DISABLE_GPU=1`; override with `CK_BROWSER_ENABLE_GPU=1`).
  - Under pure XWayland-free Wayland (`dtwm-wayland --no-xwayland`, where `CK_MOTIF_WAYLAND_ACTIVE=1`), `ck-browser` automatically switches to **CEF Off-Screen Rendering (`CefRenderHandler`)** presented onto a native `wl_subsurface` via `<Xm/Wayland.h>` (`XmWaylandGetDisplayHandles`, `XmWaylandGetWidgetSurface`, `wp_viewporter` fractional HiDPI scaling, and an empty input region so Motif retains pointer, wheel, keyboard, popup menu, and `zwp_text_input_v3` IME routing). On GPU Wayland compositors advertising `zwp_linux_dmabuf_v1` (v2–v4), `ck-browser` queries `libXm`'s parsed `default_feedback` format/modifier tables via `XmWaylandGetDmabuf` / `XmWaylandHasDmabufFormat`, imports 1–4 DMA-BUF planes directly via `XmWaylandImportDmabuf` (`CefRenderHandler::OnAcceleratedPaint` + `shared_texture_enabled`, overrideable with `CK_BROWSER_DISABLE_DMABUF=1`), paces commits with `wp_fifo_v1` (`XmWaylandSetSurfaceFifo`, overrideable with `CK_BROWSER_DISABLE_FIFO=1`), and falls back automatically to double-buffered `wl_shm` `OnPaint` on software/`pixman` compositors.

## Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `Ctrl+N` | **File → New Window** |
| `Ctrl+Shift+N` | **File → New Private Window** |
| `Ctrl+T` | **File → New Tab** |
| `Ctrl+Shift+T` | **File → Reopen Closed Tab** |
| `Ctrl+W` | **File → Close Tab** (also middle-click on tab) |
| `Ctrl+O` | **File → Open File...** (`file://` picker) |
| `Ctrl+S` | **File → Save Page As...** |
| `Ctrl+P` | **File → Print...** |
| `Ctrl+J` | **File → Downloads...** |
| `Alt+F4` | **File → Exit** |
| `Ctrl+X` / `C` / `V` / `A` | **Edit → Cut / Copy / Paste / Select All** |
| `Ctrl+Shift+C` | **Edit → Copy Page Link** |
| `Ctrl+F` | **Edit → Find in Page...** (`Esc` closes Find Bar) |
| `Alt+Left` / `Alt+Right` | **Navigate → Go Back / Go Forward** |
| `Ctrl+R` / `F5` | **Navigate → Reload Page** |
| `Ctrl+L` | **Navigate → Open URL** (focus and select address bar) |
| `Ctrl+Shift+A` | **Navigate → Switch Tab...** (Quick Tab Switcher) |
| `Ctrl+H` | **Navigate → History...** |
| `Ctrl+D` | **Bookmarks → Add Page...** |
| `Ctrl+1` .. `Ctrl+9` | Open the first nine pinned **Bookmarks** menu favorites |
| `Ctrl++` / `Ctrl+-` / `Ctrl+0` | **View → Zoom In / Zoom Out / Reset Zoom** |
| `Ctrl+Shift+B` | **View → Bookmarks Bar** |
| `Alt+R` | **View → Reader Mode** |
| `F11` | **View → Full Screen** |
| `Ctrl+U` | **View → View Page Source** |
| `F12` / `Ctrl+Shift+I` | **View → Developer Tools** |
| `Ctrl+Tab` / `Ctrl+Shift+Tab` | Switch to next / previous tab |

## Building CEF and launching `ck-browser`

Because the binary CEF distribution is large, it is fetched on demand outside Git before building `ck-browser`:

```sh
./download_cef.sh                      # downloads highest stable linux64 or linuxarm64 CEF into third_party/cef/ (SHA-1 verified, with SwiftShader Vulkan libs)
./download_cef.sh --dry-run            # prints the resolved CEF archive name and SHA-1 without downloading
./download_cef.sh --version 158.0.7    # optional: pin a specific CEF or Chromium version (or set CEF_VERSION)
make -j6 ck-browser \
  MOTIF_PREFIX=/opt/ck-core-motif \
  CDE_PREFIX=/opt/ck-core-cde \
  CDE_SRC_INC=/path/to/ck-core-cde/cde/include
```

### Command-line options

```sh
ck-browser [-session <id>] [--ck-new-window] [--ck-private] [--ck-open-url=<url>] [--ck-cache-suffix=<suffix>] [<url>] [Xt options...]
```

| Flag | Purpose |
| --- | --- |
| `-session <id>` | Restores CDE session window geometry, active tab index, and up to 100 open tab URLs. |
| `--ck-new-window` | Forces a new browser window instead of forwarding to an existing primary instance. |
| `--ck-private` | Launches a Private window with ephemeral cookies and no history recording. |
| `--ck-open-url=<url>` | Opens the specified URL on startup (used automatically when moving a tab or link to a new window). |
| `--ck-cache-suffix=<suffix>` | Appends `-<suffix>` to CEF's cache path so concurrent multi-window browser processes do not contend on Chromium's cache lock. |
| `--no-sandbox` | Explicitly disables Chromium's sandbox (also configurable via `CK_BROWSER_NO_SANDBOX=1`). |

## Configuration and runtime files

- `$XDG_CONFIG_HOME/ck-core/ck-browser.conf`: UI visibility, search engine mode/preset, download settings, blocker/popup/proxy/User-Agent preferences.
- `$XDG_CONFIG_HOME/ck-core/bookmarks.html` (default `~/.config/ck-core/bookmarks.html`): Netscape bookmark store with embedded favicons.
- `$XDG_CONFIG_HOME/ck-core/ck-browser-permissions.tsv`: Remembered per-origin site permission decisions.
- `$XDG_CONFIG_HOME/ck-core/ck-browser-zoom.tsv`: Remembered per-host zoom levels.
- `$XDG_CONFIG_HOME/ck-core/ck-browser-blocklist.txt`: Optional user domain blocklist for the opt-in ad/tracker blocker.
- `$XDG_CONFIG_HOME/ck-core/ck-browser.homepage`: Custom homepage URL.
- `$XDG_CONFIG_HOME/ck-core/ck-browser.lastsession`: Last closed window's tab list, restorable at any time via **Navigate → Restore Session**.
- `$XDG_DATA_HOME/ck-core/ck-browser-history.tsv`: Persistent browsing history (up to 5,000 deduplicated entries).
- `$XDG_RUNTIME_DIR/ck-browser.sock`: Unix domain socket for single-instance tab handoff.
- `$XDG_CACHE_HOME/ck-core/ck-browser-cache*` (or `./build/ck-browser-cache*` in a build tree) and `ck-browser-cef.log`: CEF profile cache and log.
