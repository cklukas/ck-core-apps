---
title: Coins (ck-coins)
sidebar_label: Coins
description: Cryptocurrency USD spot-price companion with lock-coordinated disk caching and Xft-rendered live desktop icons.
---

# Coins (`ck-coins`)

`ck-coins` (`CkCoins` X application class) tracks USD spot prices for selected cryptocurrencies via the public CoinGecko REST API and publishes the currently selected asset's symbol and live price onto its X11 desktop icon using anti-aliased `Xft` typography.

![Coins running under CK Core CDE (`dtwm`, `7dd3ff5ea544`) with CK Core Motif ABI 9 (`ca1d58bd8417`)](../images/ck-coins-1.png)

## Main window and menus

The main window composes native CK Core Motif ABI 9 layout managers inside `XmMainWindow`: an `XmDockLayout` frame with a top `XmHeaderBar` (live refresh status subtitle and trailing **Refresh** action), a central `XmSplitLayout` with a live draggable divider between the coin list and detail pane, and a bottom `XmFlexLayout` footer (**Close** action and source label).

- **Coin list (left pane):** Displays tracked coins with their latest formatted USD price (`bitcoin` BTC, `ethereum` ETH, `tether` USDT, `binancecoin` BNB, and `solana` SOL by default). Selecting any row updates both the right-hand detail summary and the desktop window icon immediately.
- **Detail summary (right pane):** Reports `<Name> (<Symbol>)`, local check time and status (`ok` / `fail`), formatted USD price, and the upstream `last_updated_at` timestamp in local time.
- **Controls & menus:**
  - **Refresh** button (in `XmHeaderBar`): Cancels any superseded in-flight fetch via `XmCompletionToken` and dispatches an immediate asynchronous price check.
  - **File → New Window**: Spawns an additional `ck-coins` window (so multiple coins can be pinned as separate live desktop icons simultaneously).
  - **File → Exit** (`Alt+F4`) / **Close** button: Saves session state, cancels any active worker transfer, shuts down the completion channel, and exits cleanly.
  - **Help → About**: Opens the standard tabbed About dialog.

![CK Core CDE desktop showing Coins alongside live desktop icons](../images/dynamic-icons-desktop.png)

## Multi-instance cache and API behavior

To avoid rate-limiting when several `ck-coins` windows are open simultaneously:

- **Endpoint:** Queries `https://api.coingecko.com/api/v3/simple/price` over HTTPS via `libcurl` (`5 s` connect timeout, `10 s` total timeout, gzip/deflate enabled) every **15 minutes**.
- **Shared lock-protected cache:** Stores responses under `$XDG_CACHE_HOME/ck-coins/` (default `~/.cache/ck-coins/`) in `cache-<hash>.json` coordinated with `flock()` (`LOCK_SH` / `LOCK_EX`) and a `900 s` (15-minute) TTL.

## Responsive Xft dynamic icon

`ck-coins` renders its `WM_ICON_SIZE` pixmap with `Xft` (`Sans` / `DejaVu Sans`) both while minimized and while open:

- **`32×32`:** Compact two-row layout (`<SYMBOL>/USD` above the price) so labels never overlap at small icon sizes.
- **`48×48`, `64×64`, and `96×96`:** Three-band layout (coin name top-left, `USD` middle-right, price bottom-right) with automatic font-size fitting; text renders in black after a successful refresh or muted gray (`gray60`) if the last fetch failed.

See [High-resolution dynamic icons](../dynamic-icons.md) for all four icon sizes.

## Command-line options, environment, and session state

```sh
CK_COINS_IDS="bitcoin,ethereum,cardano" ck-coins [-session <session_id>] [Xt options...]
```

| Setting | Purpose |
| --- | --- |
| `-session <id>` | Restores CDE session geometry (`x`, `y`, `w`, `h`) and the selected coin row (`selected_index`). |
| `CK_COINS_IDS` | Comma-separated CoinGecko asset IDs overriding the five built-in default coins. |
| `CK_COINS_DEBUG_ICON` | Non-empty value logs `Xft` slot and font-fitting metrics to `stdout`. |

## Asynchronous refresh (`<Xm/Completion.h>`)

Disk cache lookups, `flock()` coordination, `libcurl` HTTPS transfers (`CURLOPT_NOSIGNAL` + `CURLOPT_XFERINFOFUNCTION` abort checks), and JSON parsing run on a detached background `pthread` and post typed results back onto the Xt UI thread through CK Core Motif ABI 9 `<Xm/Completion.h>` (`XmCompletionChannel`, `XmCompletionToken`, and `XmCompletionTarget`). Triggering a manual **Refresh** cancels any previous in-flight token so stale responses are discarded before touching widgets, and closing the window aborts active transfers cleanly without blocking the UI thread.
