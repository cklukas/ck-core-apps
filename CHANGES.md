# Changes

## 2027-01-02

- **Native build (`scripts/build-native.sh`)**: the tests now also find the CDE libraries of the build's own staging folder. `ck-video-pdf-wayland-test` starts `ck-plasma-1`, which stopped with "libDtSvc.so.2: cannot open shared object file" on machines without an installed CDE, such as GitHub's.

## 2026-12-25

- **Wider CK Core Motif ABI 9 adoption (`ck-coins`, `ck-about`, `ck-view`)**:
  - **`ck-coins` (`src/ck-coins/ck-coins.c`, `Makefile`, `docs/companions/ck-coins.md`)**: Move disk-cache lookup, `flock()` coordination, `libcurl` HTTPS transfers (`CURLOPT_NOSIGNAL` + cancellation-aware `CURLOPT_XFERINFOFUNCTION`), and JSON parsing off the UI thread onto a background worker posting back through `<Xm/Completion.h>` (`XmCompletionChannel`, `XmCompletionToken`, `XmCompletionTarget`), and adopt `XmDockLayout`, `XmHeaderBar` (live status subtitle + trailing **Refresh** action), `XmSplitLayout` (live draggable divider between the coin list and detail pane), and `XmFlexLayout` (footer bar). Harden `parse_coin_from_json()` to tolerate JSON whitespace, stay within each coin's `{ ... }` object, and reject non-finite/negative prices; skip cache reads for already-cancelled workers after `flock()`; and add a bounded condition-variable wait during exit before `curl_global_cleanup()`.
  - **`ck-about` (`src/ck-about/ck-about.c`, `docs/tools/ck-about.md`)**: Adopt `XmDockLayout`, `XmHeaderBar`, and an `XmFlexLayout` trailing **OK** bar around `XmNotebook`; focus **OK** on first `MapNotify`; and install `<Key>osfCancel` / `<Key>Escape` / `<Key>Return` / `<Key>KP_Enter` accelerators across all widget descendants so both `Return`/`Enter` and `Escape` close the window cleanly from initial launch or any tab.
  - **`ck-view` (`src/ck-view/ck-view.c`, `docs/tools/ck-view.md`)**: Adopt `XmDockLayout`, a wrapping `XmFlexLayout` (`XmCreateFlowLayout`) toolbar with height-for-width resize tracking, an `XmOverlayLayout` canvas hosting a pass-through bottom-right zoom/dimensions pill (`XmNoverlayPassThrough = True`, avoiding redundant relayouts on expose events), and an `XmFlexLayout` footer pairing the status bar with a live `10%`–`400%` `XmLabeledScale` zoom slider. Enforce `400×320` minimum shell geometry with shrinkable footer slider so narrow windows never clip the zoom control, and update `XmScrollBar` resources atomically to prevent scrollbar slider-size warnings.
  - Verified visually and interactively (including `Return`/`Escape`, slider drag, pass-through crop over `zoomBadge`, narrow/wide resize, rapid refresh/cancel, and sash drag) under freshly built CK Core CDE (`dtwm`, `7dd3ff5ea544`) and CK Core Motif ABI 9 (`ca1d58bd8417`) across `modern-light` and `modern-dark` profiles and under ASan+UBSan; updated `docs/images/ck-about-1.png` and added `docs/images/ck-coins-1.png` and `docs/images/ck-view-1.png`.
- **`ck-cards` moved to its own repository**: the card game suite (`src/games/ck-cards`), its tests (`ck-cards-core-test`, `-render-test`, `-net-test`, `-audio-test`), documentation and table gallery, the `make ck-cards` and `regen-cards-icons` targets, the `CkCards` action and the `CkCardsCtrl` entry in the Applications subpanel are removed here. The game continues in the `ck-cards` repository, which starts from this repository's revision `ba608b7` and installs its own action, panel entry and icons with `make install-cde-panel`. The shared network library `src/shared/net` stays for Sea Battle and keeps port 24248 reserved for Cards; the entries below describe the game as it was developed here.
- **`ck-cards` animation**: cards now travel. A new deal flies out of the pack, played, moved and drawn cards glide to their place, and cards turn over visibly; the computer waits until the cards have landed. A won patience game ends with the cards leaping off their piles and bouncing across the table with a trail, every other won game with a fountain of cards. **Options → Animations** switches movement off.
- **`ck-cards` sound**: sound effects (shuffle, deal, card, flip, chips, refused move, tip, win, loss) and a quiet piece of background music for each of the games, all computed by a synthesizer in the program (`src/games/ck-cards/audio/`), without sound files. The three Spider levels share one theme that becomes faster with each level. **Options → Sound...** sets music and effects on or off and their volumes; the settings are stored in `ck-cards.conf`. On Linux the output uses the PulseAudio client library (PipeWire included), loaded at run time; without it the game is silent. New environment variables `CK_CARDS_SOUND`, `CK_CARDS_ANIM_SPEED` and `CK_CARDS_PARTY`.
- **`ck-cards` tests**: new `ck-cards-audio-test` in `make check`; `ck-cards-render-test` also checks the animations in every game.
- **`ck-cards`**: a long label on the table (the trump line in Doppelkopf, a seat line such as "East: 1000 [dealer] · folded" in poker) is moved inwards instead of being cut off at the edge of the table.

## 2026-12-21

- **`ck-grab` (`src/ck-grab/ck-grab.c`, `Makefile`, `docs/tools/ck-grab.md`)**:
  - Adopt native CK Core Motif ABI 9 `XmGridLayout`, `XmLabeledScale` (`0 s`–`10 s` Capture Delay with endpoint labels and live readout), and `XmStackLayout` (weighted bottom action bar) in place of the local `src/shared/gridlayout` helper and raw `XmScale`/`XmForm` percentage attachments.
  - Verified visually under CK Core CDE (`dtwm`, `140732ca6fc8`) across `classic`, `modern-light`, and `modern-dark` profiles and under ASan+UBSan; added a live CDE window screenshot to `docs/tools/ck-grab.md`.
- **`ck-magnifier` (`src/ck-magnifier/ck-magnifier.c`, `docs/tools/ck-magnifier.md`)**:
  - Adopt CK Core Motif ABI 9 `XmHeaderBar` (live `100% (Normal)` / `<N>% (Active)` subtitle, trailing `Reset 100%` overflowable action, and `Close`), `XmLabeledScale` (`100%`–`400%` Zoom Factor with `%` units and endpoints), and `XmStackLayout` (vertical body and expanded quick-zoom row: `Zoom -`, `150%`, `200%`, `300%`, `Zoom +`).
  - Size the GUI shell from `root_stack`/`body_stack` preferred geometry (`XmNminWidth` and `XmNminHeight` preserve quick-zoom button labels and header subtitle in `modern-light`/`modern-dark`), sync root `_CK_MAGNIFIER_ZOOM` / `_DT_ACCESSIBILITY_STATE` when resetting to `100%` without a running daemon, reap the double-fork child in `spawn_daemon_background()`, handle `WM_DELETE_WINDOW` with `XmDO_NOTHING` and `XtAppAddSignal` for clean shutdown teardown, and document the updated UI with a live CDE screenshot in `docs/tools/ck-magnifier.md`.

## 2026-12-20

- **`ck-cards` (`src/games/ck-cards/engine/trick/bridge.cpp`, `src/games/ck-cards/engine/bank/poker.cpp`)**:
  - Guard `s.len[ms]` with `ms < kNT` during Bridge rebidding after a `1 NT` opening so `strainOf(mine.front()) == kNT` (`4`) never indexes past `len[4]` under UBSan.
  - Return any cards staged by a departing player in Five-Card Draw back to `hand_[seat]` before `Poker::botTurn()` runs the draw phase, preventing lost staged cards and an ASan container-overflow in `poker::eval()` when evaluating a short hand.
- **Shared game networking (`src/shared/net/ck_net.c`, `tests/ck_net_test.c`)**:
  - Guard `memmove()` / `memcpy()` in `flush_out()`, `ck_net_conn_read()`, and `ck_net_conn_send()` so empty buffers (`c->out == NULL` on a newly connected socket before its first send) never invoke `memmove(NULL, NULL, 0)` (which triggered UBSan `nonnull-attribute` failures in `ck-net-test` under glibc).
  - Copy `struct sockaddr_in` / `struct sockaddr_in6` via `memcpy()` instead of casting `struct sockaddr *` pointers directly, avoiding alignment UB under `-fsanitize=undefined`.
  - Only trim trailing UTF-8 continuation bytes in `build_reply()` when truncation actually occurred so short UTF-8 beacon info strings ending in a multibyte character are preserved intact.
- **Wayland DMA-BUF test harness (`tests/ck_wayland_dmabuf_server.c`)**:
  - Guard `cm_get_desc` and `wp_color_manager_v1_interface.get_image_description` with `#ifdef WP_COLOR_MANAGER_V1_GET_IMAGE_DESCRIPTION_SINCE_VERSION` so `ck-wayland-dmabuf-test` compiles and passes against `wayland-protocols` 1.44 (Debian 13) where `color-management-v1` v1 does not yet define `get_image_description`.
- **`ck-video` (`src/ck-video/ck-video.c`)**:
  - Define `_DEFAULT_SOURCE` alongside `_POSIX_C_SOURCE 200809L` so `realpath()` is declared cleanly under GCC 14 (`-Werror=implicit-function-declaration`) when building against the updated CK Core Motif ABI 9 (`53d2835a8`) and CK Core CDE stack.

## 2026-12-15

- **`ck-browser` extracted to standalone `ck-core-browser` repository**:
  - Removed `src/ck-browser/`, `download_cef.sh`, `tests/ck_browser_*`, `tests/check_download_cef.py`, `data/applications/ck-browser.desktop`, `docs/companions/ck-browser.md`, and CEF/browser rules from `Makefile`, `scripts/build-native.sh`, and `.github/workflows/build.yml` now that **CK Core Browser** (`ck-browser`) is maintained, updated, and packaged independently in `ck-core-browser`.
  - Scoped `tests/ck_wayland_dmabuf_test.cpp` to `ck-view` (`CkViewWaylandSurface`) and updated `ckdocs.yml` / `docs/` links to point to `ck-core-browser`.

## 2026-12-13

- **`ck-browser` / Chromium 158, sandbox hardening, CI & workstation features**:
  - **Chromium 158 / CEF `158.0.7` upgrade & CI build coverage**: parameterize `CEF_DIR` in `Makefile`, add opt-in/cached CEF staging and `ck-browser` compilation to `scripts/build-native.sh` (`CK_BUILD_BROWSER=1` / `CEF_STAGE_DIR`) and `.github/workflows/build.yml`, and verify `ck-browser` natively on CEF `158.0.7` / Chromium `158.0.8127.108` under pure Wayland (`--no-xwayland`).
  - **Sandbox auto-detection & hardening (`sandbox_utils.{h,cpp}`)**: replace unconditional `settings.no_sandbox = 1` in `browser_app.cpp` with automatic detection of unprivileged Linux user namespaces (`unshare(CLONE_NEWUSER)` probe) or a root-owned `04755` setuid `chrome-sandbox`, falling back cleanly to `no_sandbox = 1` when unavailable, when running as root, or when `--no-sandbox` / `CK_BROWSER_NO_SANDBOX=1` is set; covered by `ck-browser-sandbox-test`.
  - **Per-site Cookie & Storage Inspector**: add a filterable Motif **Cookies & Site Data Inspector** (`Edit → Cookies & Site Data...` and `Edit → Preferences... → Privacy → Manage Cookies & Site Data...`) that enumerates cookies via `CefCookieManager::VisitAllCookies`, groups them by normalized site domain, displays cookie attributes, and supports deleting cookies for a selected site or clearing all cookies; covered by `ck-browser-cookie-test`.
  - **Quick Tab Switcher (`Ctrl+Shift+A`)**: add a keyboard-first filterable Motif tab switcher (`Navigate → Switch Tab...` / `Ctrl+Shift+A`) listing open tabs (title + URL) with `Up`/`Down`/`Enter`/`Esc` navigation; covered by `ck-browser-cookie-test`.
  - **Bookmark reordering (`Move Up` / `Move Down`)**: add `move_bookmark_entry_up` / `move_bookmark_entry_down` in `bookmark_manager.{h,cpp}` and **Move Up** / **Move Down** controls in the Bookmark Manager, persisting order to `bookmarks.html` and covered by `ck-browser-bookmark-test`.
  - **Visual download progress percentage**: display an inline progress bar and percentage (`[#####-----]  50%`) alongside byte counts in the Downloads Manager list (`download_utils.{h,cpp}` + `browser_dialogs.cpp`), covered by `ck-browser-download-test`.
- **`ck-browser` / refactor & unit tests**:
  - Extract bookmark dialogs (Add/Edit Bookmark, Bookmark Manager, folder create/rename/delete dialogs), bookmark menu/bar builders, icon helpers, and the bookmark file monitor out of `src/ck-browser/ck-browser.cpp` into `src/ck-browser/bookmark_ui.{h,cpp}`, removing bookmark widget globals and fixing a use-after-free when logging a deleted bookmark folder name.
  - Extract CEF-free URL helpers (`normalize_url`, `extract_host_from_url`, `percent_encode_path`) into `src/ck-browser/url_utils.{h,cpp}` (fixing `user:pass@host` authority parsing in `extract_host_from_url`), make `src/ck-browser/bookmark_manager.{h,cpp}` CEF/Motif-free with proper HTML entity unescaping and case-insensitive Netscape bookmark tag parsing, and centralize cross-module callback declarations in `browser_ui_bridge.h`.
  - Add CEF-free unit tests `ck-browser-bookmark-test` (Netscape bookmark HTML parse/serialize roundtrips, HTML escaping/unescaping, nested folders, base64 icon roundtrips, and tree mutations) and `ck-browser-url-test` (URL normalization, host extraction, path percent-encoding, and UTF-8 display percent-decoding) wired into `make check`.
- **`ck-browser` / `download_cef.sh`**: sort candidate Spotify CEF builds by highest semantic `(chromium_version, cef_version)` instead of picking the first entry by build date, so `./download_cef.sh` selects the latest stable major release (e.g. CEF `158.0.7` / Chromium `158.0.8127.108`) even when an older branch had a more recent patch build. Also check `channel` in `index.json`, support `.tar.xz` archives alongside `.tar.bz2`/`.tar.gz`, add `--dry-run` (plus `CEF_INDEX_FILE` / `CEF_PLATFORM` overrides for offline testing), and wire `tests/check_download_cef.py` into `make check`.

## 2026-12-07

- **`ck-cards`**: network play now covers **every game with more than one seat**; added are Hearts, Pinochle, Schafkopf, Doppelkopf and Bridge (up to four people), Skat and Tarock (up to three), and Rummy, Gin Rummy, Canasta and Cribbage (two):
  - Hearts: the people choose their cards for passing one after the other, each seeing only the own choice. Skat and Tarock: a person who wins the auction takes the skat or talon, discards and names the game. Bridge: a person who is declarer also plays a dummy held by a person. Cribbage: both people lay away for the crib.
  - When a person leaves in the middle of passing, bidding or discarding, the computer finishes that step for the seat. At the end of a match every person reads the own result.
  - `ck-cards-net-test` additionally lets the guests leave at 40 different points of a hand in every shareable game.
- Network play (`src/shared/net`): a player name given with `CK_NET_NAME` is used for that process only and no longer written to `net.conf` by the host and join dialogs.
- Add a **shared network play library** for the games (`src/shared/net`), so hosting, finding and joining a game work and look the same everywhere:
  - `ck_net`: non-blocking, line-framed TCP connections with a per-game maximum line length, a dual-stack listener that moves to the next free port, discovery of hosts on the local network by one UDP beacon for all games (port 24247, `CKNET? 1 <app>`), percent-encoding, address parsing and name cleaning; no X11.
  - `ck_net_ui`: the common menu wording, the **Host Network Game** and **Join Network Game** dialogs (list of found games, manual address, player name kept once for all games in `~/.config/ck-core/net.conf`), and listener, beacon and connections served from the Xt loop without threads.
  - `make check` builds and runs `ck-net-test` (loopback). Documented in `docs/network-play.md`.
- **`ck-cards`**: optional **network play** for twelve games — Whist, Spades, Euchre, Belote, Briscola, Crazy Eights, Mau-Mau, President, Durak, Five-Card Draw, Texas Hold'em and Omaha:
  - **Game > Host Network Game...** opens the running game for others; guests join with **Game > Join Network Game...**, take a computer seat at once (also in the middle of a hand) and hand it back to the computer when they leave. The host chooses the game and deals.
  - Every person sees the table from the own seat with the others' names at their places; a guest is sent only its own and the open cards. Hints and Train Mode work for guests.
  - `CK_CARDS_HOST=1` and `CK_CARDS_JOIN=address` start hosting or joining at once. `make check` runs `ck-cards-net-test`, which plays every shareable game with guests through the wire format.
  - In poker the match now ends when one player holds all chips or no person has chips left.
- **`ck-seabattle`**: network play now uses the shared network library (`src/shared/net`) instead of its own connection and search code:
  - **Game → Host Network Game...**, **Join Network Game...** and **Leave Network Game** with the dialogs, wording and player name (`~/.config/ck-core/net.conf`, `CK_NET_NAME`) common to all games; the join dialog lists only Sea Battle games and shows the host's rules. **Options → Player Name...**, the `name` setting and `CK_SEABATTLE_NAME` are gone.
  - Hosts are found through the shared `CKNET` question on UDP 24247; the game's own messages and their checks are unchanged. `ck-seabattle-net-test` plays its matches over the library's connections.
- Add **`ck-seabattle`** (`src/games/ck-seabattle`), the fleet game **Sea Battle** (German *Schiffe versenken*, also known as Battleships):
  - Two 10 × 10 grids and the classic fleet (Carrier 5, Battleship 4, Cruiser 3, Submarine 3, Destroyer 2); ships are dragged onto the sea and turned with a right click, or placed at random. Optional rules **Salvo** and **Ships May Touch**.
  - A computer opponent at three levels (random; checkerboard search with hunt and target; probability density) and a computer-against-computer demo. Games played and won per level are kept in `~/.config/ck-core/ck-seabattle.conf`.
  - Vector graphics drawn with Cairo: the own sea in perspective with raised ships, an upright target board with white and red pegs, hit cells with fire and smoke, splashes and explosions, and slowly moving water inside the sea only; the rest of the window follows the desktop palette. Sharp at 100 %–200 % via `XmGetWidgetScale`, on X11 and in the Wayland session. All texts in English and German.
  - Registered as `make ck-seabattle`, in the CDE Applications subpanel (`CkSeaBattleCtrl`, action `CkSeaBattle`, icons `ck-seabattle.{l,m}.pm` from `make regen-seabattle-icons`), and in `make check` (`ck-seabattle-core-test`, `ck-seabattle-render-test`). Documented in `docs/games/ck-seabattle.md`.
- **`ck-seabattle`**: add play for two over the local network:
  - **Game → Host a Network Game** offers a game (TCP port 24247 or the next free one, IPv4 and IPv6); **Game → Join a Network Game...** lists the games found on the local network through a UDP broadcast question and also takes a typed address. Also available as `--host` and `--join ADDRESS[:PORT]`.
  - The host's rules apply; the host fires first, then the sides alternate from battle to battle; **New Game** asks for a rematch. The player name is set under **Options → Player Name...**.
  - Each program keeps its fleet to itself and checks every message of the other side; at the end the shown fleet is compared with the answers given during the battle.
  - New test `ck-seabattle-net-test` in `make check`: message parser, conversation rules, complete matches over a loopback TCP connection, discovery and cheat detection.
- Add **`ck-cards`** (`src/games/ck-cards`), a C++ Motif card game suite next to `ck-mines` and `ck-nibbles`, starting with **Klondike**:
  - One card table for all games: drag and drop, click-to-select, double-click to send a card home, unlimited undo/redo, numbered reproducible deals, per-game statistics in `~/.config/ck-core/ck-cards.conf`.
  - Beginner help for the table and for each game, a **Hint** that marks one good move and gives its reason, and a **Train Mode** that always shows a tip and explains refused moves; all texts in English and German.
  - Vector card faces, court figures, backs and empty places drawn with Cairo at the exact pixel size, following `XmGetWidgetScale` (100 %–200 % and in between, live scale changes) and the window size; presented with `XPutImage` on X11 and in the Wayland session.
  - Registered as `make ck-cards`, in the CDE Applications subpanel (`CkCardsCtrl`, action `CkCards`, icons `ck-cards.{l,m}.pm` from `make regen-cards-icons`), and in `make check` (`ck-cards-core-test`, `ck-cards-render-test`). Documented in `docs/games/ck-cards.md`.
- **`ck-cards`**: add a [table gallery](docs/games/ck-cards-gallery.md) with one picture per game, written by the application itself; `CK_CARDS_PLAY=N` plays N moves by the hints before the window appears, so such pictures can be reproduced.
- **`ck-cards`**: add the poker and banking games and **Cribbage**, completing the set of 33 games:
  - **Five-Card Draw** (limit), **Texas Hold'em** (no limit) and **Omaha** (pot limit) for four players with chips, rising blinds, all-in and side pots; tips state the hand, its estimated chance to win and the price of a call.
  - **Blackjack** with double and split and basic-strategy tips, **Baccarat** (Punto Banco) with the third-card table explained step by step.
  - **Cribbage** for two with a vector peg board, pegging play, Go, the show in three steps, and tips for the crib based on every possible starter card.
  - Chips are drawn as vector stacks. Beginner rules in English and German for all six games.
- **`ck-cards`**: the message area now has several lines. Tips are wrapped to the window width instead of being cut off, train mode shows what happened together with the tip, and a tip that means a button highlights that button.
- **`ck-cards`**: add the melding games **Rummy**, **Gin Rummy** and **Canasta**:
  - Rummy with melds and lay-offs on the table; Gin Rummy with an always-arranged hand, knock, gin, undercut and an open showdown; Canasta for two with 108 cards, wild cards, red and black Threes, the frozen pile, the first-meld minimum, canasta bonuses and the two-canasta rule for going out.
  - Melds are offered as buttons (and by dragging cards onto combinations), so no multi-card selection is needed; hints explain what to draw, meld and discard. Beginner rules in English and German.
  - The deck gains two vector Jokers (red and black).
- **`ck-cards`**: add the shedding games **Crazy Eights**, **Mau-Mau**, **President** and **Durak** on a new shared table engine (`src/games/ck-cards/engine/shed`):
  - Crazy Eights and Mau-Mau with stock, draw and pass, wild cards that name a suit, Mau-Mau's Seven (draw two, can be passed on) and Eight (skip), and penalty scoring to 100; President with sets of equal rank, passing, titles and the card trade between five rounds; Durak for two with trump card, attack, adding by rank, defence, taking and drawing up.
  - Each game has beginner rules, explained refusals and hints with reasons in English and German. Mau-Mau can be played with the German-suited deck.
- **`ck-cards`**: add **Tarock** (Tapp-Tarock for three) and its 54-card pack:
  - Vector faces for the 22 Tarocks (Roman number, rosette, Arabic corner index with a star; Sküs with a jester) and the four Cavalls; pip cards 10–7 in the black suits and Ace–4 in the red ones with the reversed red order.
  - Auction with Pass, Dreier and Solo, the open talon with a choice of either half, putting away three cards (Kings and Tarocks refused), follow suit or play a Tarock, counting in threes (70 points, 36 to win), Pagat ultimo, nine hands. Beginner rules, explained refusals and hints in English and German.
  - `Card` now knows a fifth suit `Trump` and the rank Cavall; `ck-cards-core-test` checks the pack and its 70 points, `ck-cards-render-test` writes a Tarock sheet.
- **`ck-cards`**: add **Pinochle** and **Bridge**:
  - Partnership Pinochle with the 48-card pack, an auction from 250, melds, the strict follow/beat/trump rules and game at 1000. Contract Bridge with a two-step call row (level, then strain), computer partners and opponents bidding a simple natural system, the open dummy played by declarer, and duplicate-style scoring (not vulnerable) over four deals. Both have beginner rules, explained refusals and hints in English and German.
  - An open hand at the side of the table (Bridge dummy, open contracts) is fanned over the full table height so rank and suit of every card are visible; the pile of won tricks moved clear of the hands.
- **`ck-cards`**: add **Skat**, **Schafkopf** and **Doppelkopf**, and a German-suited deck:
  - Skat with the bidding ladder, skat pick-up and discard, suit games, Grand and Null, matadors, Schneider/Schwarz and overbidding; Schafkopf with Sauspiel (called Ace, hidden partner), Wenz and Solo; Doppelkopf with the hidden Re/Kontra parties. Computer players and hints only use what a player at the table can know about the partnerships.
  - **Options → German Cards** draws Acorns, Leaves, Hearts and Bells with Ober and Unter as vector faces for these three games and switches the card names in hints and messages.
  - The trick engine now supports three players, changing alliances, open hands and double packs.
- **`ck-cards`**: add the trick-taking games **Whist**, **Hearts**, **Spades**, **Euchre**, **Briscola** and **Belote** on a shared engine (`src/games/ck-cards/engine/trick`):
  - The computer plays the other hands; bids, trump choice and card passing use a button row below the table, and labels on the table show players, tricks, bids, points, trump and whose turn it is.
  - Hints and Train Mode propose a bid or a card with the reasoning behind it, refused cards are explained (follow suit, spades or hearts not yet broken, Belote's trumping rules), and each game has beginner rules in English and German.
  - The window reserves the button row for games that need one, so the table is never covered.
- **`ck-cards`**: add the remaining patience games **FreeCell**, **Spider** (1, 2 and 4 suits), **Yukon**, **Canfield**, **Golf**, **TriPeaks** and **Pyramid**, each with beginner rules in English and German, explained refusals and hints:
  - Patience hints now come from a bounded best-first search that stops at every face-down card and stock draw, so a hint uses only what the player can see; the reason names the consequence of the move.
  - Every face-up card can be dragged; a card that may not move or is dropped on a wrong place flies back. Dragging works in the Wayland session (pointer motion is tracked without a button grab).
  - The window no longer changes its size when a card is clicked after a manual resize.
  - Fanned columns overlap a little less, so the suit under each rank stays visible.
- **`ck-status`** (`src/ck-status/ck-status.c`): scale the console window (`780×540` base, expanded to fit the 5-tab bar and clamped to screen bounds), header summary strip (`58px` base), power fuel-gauge canvas (`60px` base), Cairo card/gauge font sizes and padding, SNI icon pixmaps (`24px` base), and notification/media/pairing dialogs with `src/shared/dpi_utils.h` (`ck_dpi_get_widget_scale` and `ck_dpi_register_scale_change`). Strengthened `--check-layout` to verify that the tab bar fits without clipping and that `headerCanvas` scales with DPI.

## 2026-12-06

- Round 2 Modern Motif, 2× HiDPI, and live theme-switching fixes across **`ck-mixer`**, **`ck-calc`**, and **`tests/ck_table_selection_test.c`**:
  - **`ck-mixer`** (`src/ck-mixer/ck-mixer.c`): scale initial window dimensions (`720×460`) and device/stream row widths (`650px`) and margins via `src/shared/dpi_utils.h` so the header status line, tab strip, device cards, and volume sliders do not clip at 2× DPI.
  - **`ck-calc`** (`src/ck-calc/ui/prog_mode.c`): blend foreground toward background for programmer-mode unset bits and bit-index labels (instead of using `bottom_shadow`, which is too dark on dark themes), and ensure the active base key (`HEX`/`DEC`/`OCT`/`BIN`) keeps clear background contrast in dark themes.
  - **`tests/ck_table_selection_test.c`**: scale the test shell's 400×300 geometry with `ck_dpi_get_widget_scale()` so all 3 virtual rows fit in the viewport at 192 DPI under Modern Motif.
- Follow-up Modern Motif and live theme-switching fixes across **`ck-character-map`**, **`ck-audio`**, **`ck-tasks`**, **`src/shared/table/table_widget.c`**, and **`ck-todo-gui`**:
  - **`ck-character-map`** (`src/ck-character-map/ck-character-map.c`): use `xmFormWidgetClass` for `controlBar` so `controlRow1`/`controlRow2` cannot collapse or wrap off-screen on cold start in ModernDark, and refresh the glyph grid / sample preview X11 GCs on live `XA_RESOURCE_MANAGER` / `_DT_COLOR_THEME_STATE` theme switches.
  - **`ck-audio`** (`src/ck-audio/ck-audio.c`): attach `transportRc` to `modeRc` (`XmNadjustLast, False`) so `Open...` never wraps onto a clipped second row in Modern Motif, and debounce deck re-measurement on both `XA_RESOURCE_MANAGER` and `_DT_COLOR_THEME_STATE`.
  - **`ck-tasks`** (`src/ck-tasks/ck-tasks-ctrl.c`, `ck-tasks-tab-{processes,applications,users}.c`), **`ck_table.c`** (`src/shared/ck-table/ck_table.c`), and **`table_widget.c`** (`src/shared/table/table_widget.c`): trap transient `BadWindow`/`BadDrawable`/`BadMatch` X errors during foreign-window enumeration so closing windows cannot crash `ck-tasks`; remove hardcoded `48px` heights from bottom action bars so buttons do not clip vertically under Modern Motif at 2× DPI; attach the sort indicator at fixed `18px` width and use explicit `XmNmarginWidth, 0, XmNmarginLeft, 4, XmNmarginRight, 2` on table header buttons so Modern Motif horizontal padding does not clip column titles.
  - **`ck-todo-gui`** (`src/ck-todo-gui/ck-todo-gui.cpp`): stop overriding `laneQuickAdd` `XmNforeground` with `muted_px` before reading its theme foreground (fixing low-contrast placeholder/input text in Classic Default), and watch both `XA_RESOURCE_MANAGER` and `_DT_COLOR_THEME_STATE` for live Kanban refreshes.
- Fix Modern Motif and 2× HiDPI live theme-switching layout and contrast issues across **`ck-character-map`**, **`ck-audio`**, **`ck-tasks`**, **`ck-todo-gui`**, and **`src/shared/table/table_widget.c`**:
  - **`ck-character-map`** (`src/ck-character-map/ck-character-map.c`): size `XmComboBox` controls by `XmNcolumns` instead of fixed pixel `XmNwidth` so they do not expand to 20 columns on live theme changes, give the glyph `XmScrolledWindow` a non-zero initial size, and scale the initial shell geometry via `dpi_utils.h` so the character grid stays visible in Classic and Modern profiles.
  - **`ck-audio`** (`src/ck-audio/ck-audio.c`): scale initial/minimum window width and collapsible EQ/Playlist heights with `Xft.dpi` and re-measure deck height on live `_DT_COLOR_THEME_STATE` changes so menus, transport controls, and the playlist do not clip at 2× DPI or under Modern Motif.
  - **`ck-tasks`** (`src/ck-tasks/ck-tasks-ui.c`) and **`table_widget.c`** (`src/shared/table/table_widget.c`): scale `ck-tasks` initial shell dimensions via `dpi_utils.h` and allow table header `XmPushButtonGadget`s to recompute height with compact top/bottom margins so column headers do not clip vertically under Modern Motif.
  - **`ck-todo-gui`** (`src/ck-todo-gui/ck-todo-gui.cpp`): derive active Kanban lane header and inline quick-add placeholder colors from the active widget background/foreground instead of hardcoded light-mode hex values, and rebuild the Kanban view on live `_DT_COLOR_THEME_STATE` changes.
- Size **`ck-todo-gui`** Kanban inline quick-add footer (`laneFooter` / `laneQuickAdd`) from the DPI-scaled `XmTextField` and `+` button preferred heights (`XtQueryGeometry` with scaled `XmNmarginHeight`), and scale `tbFilterField` vertical margin so text and caret are not vertically clipped at 2× DPI or under Modern Motif.
- Use the dedicated `ck-mines` icon instead of `DtGamesCards` for Minesweeper in `data/cde/ck-core-apps.fp` and `data/cde/ck-core-apps.dt`.
- Fix HiDPI and live X11 DPI scaling in **`ck-sound`** (`src/ck-sound/ck-sound.c`): scale initial and minimum window dimensions (`740×780` / `680×740`, clamped to screen bounds) and the SoundFont `XmList` height (`155px * scale`) using `dpi_utils.h`, and register `ck_dpi_register_scale_change` on the shell so Sound & MIDI controls and lists do not clip at 2× DPI.
- Improve live X11 DPI scaling (`96 -> 192 -> 96` DPI) across **`ck-core-apps`** (`src/shared/dpi_utils.h`, `src/shared/about_dialog.c`, `src/shared/toolbar_icons.c`, `src/ck-about/ck-about.c`, `src/ck-calc/ck-calc.c`, `src/ck-calc/ui/{display_canvas.c,key_face.c,prog_mode.c,prog_mode.h,window_metrics.c}`, `src/games/ck-mines/ck-mines.c`, `src/ck-todo-gui/ck-todo-gui.cpp`):
  - Adds shared DPI scale helpers (`src/shared/dpi_utils.h`) wrapping `XmGetWidgetScale`, `_XmRegisterScaleChange`, and DPI-scalable Motif Xft `XmRenderTable` creation (`XmFONT_IS_XFT`), and updates `src/shared/toolbar_icons.c` to honor `XmGetWidgetScale`.
  - Replaces legacy core X11 `XLoadQueryFont` XLFD/`"fixed"` calls in `src/shared/about_dialog.c` with DPI-scalable Xft `XmRenderTable`s and removes the hardcoded `850`-pixel `XmNmaxWidth` cap in `src/ck-about/ck-about.c` so About dialogs scale cleanly at 2× DPI.
  - Updates **`ck-calc`** (`display_canvas.c`, `key_face.c`, `prog_mode.c`, `window_metrics.c`, `ck-calc.c`) to prefer Xft `XmRenderTable` / `XmStringDraw` and UTF-8 `XmString` key faces at >1× DPI or under Xft render tables, scale display/programmer-bit margins and minimum key height with DPI, synchronize the programmer bit-field height on scale changes, and register `_XmRegisterScaleChange` on the shell.
  - Updates **`ck-mines`** (`src/games/ck-mines/ck-mines.c`) to replace `XLoadQueryFont`/`XDrawString` with a DPI-scaled Xft `XmRenderTable` + `XmStringDraw`, read `XmGetWidgetScale`, and register `_XmRegisterScaleChange` so board cells, LEDs, face button, and shell geometry rescale live.
  - Updates **`ck-todo-gui`** (`src/ck-todo-gui/ck-todo-gui.cpp`) to scale initial window size (clamped to 90% of screen), Kanban lane/card widths, footer/button dimensions, and Side Inspector width with `XmGetWidgetScale`, and rebuild Kanban/inspector layout live via `_XmRegisterScaleChange`.
  - Updates **`ck-coins`** (`src/ck-coins/ck-coins.c`) to scale initial window dimensions, margins, offsets, and bottom button bar height via `src/shared/dpi_utils.h` (`ck_dpi_get_widget_scale`, `ck_dpi_scale_px`, `ck_dpi_scale_dim`, `_XmRegisterScaleChange`), populate `g_info_label` before measuring content width with each widget's own `XmNrenderTable` so `API updated_at (local): ...` is not clipped and price refreshes do not shrink the window to a hardcoded 440px height, and remove the contradictory `XmForm` separator constraint.

- Add Layer 2 **CDE Front Panel drop-in overlay** (`data/cde/ck-core-apps.dt`, `data/cde/ck-core-apps.fp`, `Makefile`, `tests/check_cde_panel.py`, `docs/architecture.md`):
  - Defines all 29 `ACTION Ck*` action records (`CkBrowser`, `CkTodoGui`, `CkAudio`, `CkVideo`, `CkMidi`, `CkMixer`, `CkSound`, `CkPdf`, `CkView`, `CkGrab`, `CkCalc`, `CkCharMap`, `CkAdmin`, `CkTasks`, `CkStatus`, `CkPower`, `CkNetwork`, `CkBluetooth`, `CkNotify`, `CkMagnifier`, `CkLaunch`, `CkSoftwareCenter`, `CkMines`, `CkNibbles`, `CkAbout`, `CkClock`, `CkLoad`, `CkCoins`, `CkEyes`) in `data/cde/ck-core-apps.dt`.
  - Uses CDE's native `DELETE True` and additive `SUBPANEL` / `CONTROL` merging in `data/cde/ck-core-apps.fp` to cleanly overlay on top of standalone `ck-core-cde` `dtwm.fp`: replaces `Printer` (slot 9) with `WebBrowser` (`ck-browser`), replaces `InfoManager`/`Help` (slot 12) with `AudioPlayer` (`ck-audio`), replaces `SwitchBlank` (Switch slot 3) with `Notifications` (`CkNotify`), replaces legacy `dtcalc` in `PersAppsSubpanel` with `ck-calc` plus `ck-character-map`, adds `CompanionsSubpanel`, `ScheduleSubpanel`, `FilesSubpanel`, and `MediaSubpanel`, and extends `SystemSubpanel` and `AppsSubpanel`.
  - Adds `install-cde-panel` and `uninstall-cde-panel` `Makefile` targets installing/removing `/etc/dt/appconfig/types/C/ck-core-apps.{fp,dt}` and `ck-core-apps` XPM panel icons under `/etc/dt/appconfig/icons/C/` (with safe `dtaction ReloadActions` when `DISPLAY` is set and `DESTDIR` is empty), plus `tests/check_cde_panel.py` wired into `make check`.

## 2026-12-04

- Add Round-2 UX, productivity, multi-board, and CK Core CDE dynamic-icon enhancements to **`ck-todo-gui`** (`src/ck-todo-gui/todo_model.{hpp,cpp}`, `src/ck-todo-gui/todo_controller.{hpp,cpp}`, `src/ck-todo-gui/todo_ui_helpers.{hpp,cpp}`, `src/ck-todo-gui/todo_dynamic_icon.{hpp,cpp}`, `src/ck-todo-gui/ck-todo-gui.cpp`, `Makefile`, `tests/ck_todo_gui_test.cpp`, `docs/tools/ck-todo-gui.md`, `docs/dynamic-icons.md`):
  - **Schema-v2-compatible model & controller additions:** Adds `TodoWorkspace::move_lane` / `TodoController::move_lane` for lane reordering within a board and `ArchiveScope::LaneTasks` / `prepare_lane_tasks_archive` / `TodoController::archive_lane_tasks` to archive every task in a lane (writing schema v1 archive files) while keeping the lane itself intact even on a board's sole lane.
  - **Kanban upgrades & non-modal Side Inspector:** Adds inline quick-add `XmTextField` + compact `+` dialog button in every expanded lane footer (with Undo support, focus retention, and auto-scroll), debounced `ConfigureNotify` window-resize lane-height synchronization, source-card dimming during drag and 600 ms landing highlight flash on drop, collapsible lanes (`~48 px` strip accepting drag-and-drop drops), `View → Compact Cards` density mode, and a toggleable non-modal right-hand **Task Inspector** (`Ctrl+I`, `View → Task Inspector`, toolbar toggle) with read-only audit metadata and dirty-tracked Title/Details/Note editing (`Apply` / `Revert` / `Ctrl+S`).
  - **Context menus, due presets, All Boards table & preferences:** Fixes `Priority ▸` cascade alignment using `XmCascadeButton` across popup submenus; adds `Due Date ▸` presets (`Today`, `Tomorrow`, `+7 Days`, `Next Monday`, `Clear`), nested `Move to Board ▸` submenus, `Duplicate Task`, and X11 `CLIPBOARD`/`PRIMARY` `Copy Title` / `Copy Note`; converts Lane `Color ▸` and `Sort Order ▸` to inline cascade submenus with radio checkmarks alongside `Move Lane Left/Right`, `Collapse/Expand Lane`, and `Archive All Tasks in Lane...`; adds Quick Due presets and a `Created / Modified` audit footer to the Task Editor plus cross-board lane selection in the Move dialog; adds cross-board **All Boards** Table scope, tinted `Color` cells, `[Note]` cues, clean `Title` ellipsis, `Ctrl+PgUp`/`Ctrl+PgDn` board switching, and persistent UI-only preferences in `~/.config/ck-core/ck-todo-gui.view` via `config_utils.c`.
  - **Dynamic `WM_HINTS` window icon:** Adds `TodoDynamicIcon` rendering a Cairo CDE-beveled card tile (32×32 to 96×96 per `WM_ICON_SIZE`) with live open task count and red overdue / amber today badge, updated purely on workspace load/mutation/reload (`0%` idle CPU).

## 2026-12-03

- Polish **`ck-todo-gui`** UX, mental-map stability, native context menus, keyboard navigation, Undo/Redo, and shared virtual `CkTable` interactions (`src/shared/ck-table/ck_table.{h,c}`, `src/ck-todo-gui/todo_controller.{hpp,cpp}`, `src/ck-todo-gui/todo_ui_helpers.{hpp,cpp}`, `src/ck-todo-gui/ck-todo-gui.cpp`, `tests/ck_todo_gui_test.cpp`, `tests/ck_table_selection_test.c`, `docs/tools/ck-todo-gui.md`):
  - **Shared virtual `CkTable`:** Adds double-click activation (`ck_table_set_virtual_activate_callback`), `Button3` context menu (`ck_table_set_virtual_context_callback`), `Button4`/`Button5` mouse-wheel scrolling with viewport callback notification, per-cell foreground color (`ck_table_set_virtual_cell_color_callback`), and sorted display-row navigation helpers, verified by `ck-table-selection-test`.
  - **Mental-map preservation & drag-and-drop:** Places each Kanban lane's cards in a per-lane vertical `XmScrolledWindow` with pinned header and `+ Add Task` footer, preserves per-board horizontal/vertical scroll and selection state across rebuilds and board switches, remembers Table sort column/direction, adds 60 ms edge auto-scrolling during drag-and-drop, and auto-reverts transient status bar notices after 4 seconds.
  - **Context menus, Undo/Redo & Table parity:** Adds native Motif `XmCreatePopupMenu` right-click menus for task cards/table rows (`Edit`, `Priority ▸`, `Move to Lane ▸`, `Set Color ▸`, `Archive`, `Delete`) and lane headers/`...` buttons; adds snapshot-based `Ctrl+Z` Undo / `Ctrl+Shift+Z` Redo via `TodoController::restore_workspace`; adds Table double-click editing, wheel scrolling, scannable `YYYY-MM-DD HH:MM` modified timestamps, and color-coded Overdue/Today/Priority cells.
  - **Status clarity, toolbar, keyboard & conflicts:** Drops `[N]` noise on Normal cards, wraps card titles onto 2 lines, always shows `[Note]` alongside details, displays lane/board overdue & today counts, adds crisp text buttons (`Edit`, `Archive`, `Delete`, `Undo`) and `Overdue`/`Today`/`High` quick-filter chips with live `X/Y` match count, adds full menu mnemonics, radio view toggles, complete menu sensitivity gating, Arrow/`Return`/`Delete`/`Esc` keyboard navigation, and non-destructive Task Editor conflict recovery that keeps user drafts open after reloading external `ck-todo` edits.

- Add **`ck-todo-gui`**, a native Motif / CK Core CDE graphical counterpart to `ckUtilities` `ck-todo` (`src/ck-todo-gui/*`, `tests/ck_todo_gui_test.cpp`, `Makefile`, `docs/tools/ck-todo-gui.md`, `docs/apps.md`, `ckdocs.yml`):
  - Reads and writes the exact same UTF-8 JSON workspace (`todo.json` schema v2) in `$XDG_CONFIG_HOME/ck-utilities/todo` (fallback `~/.config/ck-utilities/todo`, override `--data-dir PATH`, plus `--board NAME` and `--demo`), preserving daily pre-mutation backups (`backup/YYYY-MM-DD.json`), internal schema v1 archive records (`archive/YYYY-MM-DDTHH-MM-SS--task-<id>.json`), atomic temp-file + `fsync` + `rename` writes, and optimistic concurrency with live 2-second external-change reload so `ck-todo-gui` and `ck-todo` coexist safely.
  - Provides both a **Kanban Board** view (with fluent pointer drag-and-drop of task cards across lane panes and intra-lane Manual reordering, floating drag ghost, and live drop-target highlighting) and a **Sortable Table** view backed by the shared virtual `CkTable` widget.
  - Adds a standard CK Core icon toolbar (`ck_toolbar_apply_icon`) with board switcher, task actions (`New Task`, `Edit`, `Move`, `Archive`, `Delete`), `Kanban`/`Table` toggles, `Reload`, and live case-insensitive filtering, plus full Board/Lane/Task menus, CDE session persistence, and automated unit tests (`ck-todo-gui-test` in `make check`).

- Fix the **`ck-admin`** window opening too narrow at 200% scale (`src/ck-admin/ck-admin.c`, `src/ck-admin/ck-admin-backend.c`, `tests/ck_admin_test.c`, `docs/tools/ck-admin.md`):
  - The window had a fixed width of 700 pixels, so at 192 DPI the tab row ended in a clipped "Firm…" tab, **Users** was unreachable and the firmware status lines were cut off. It now opens at the size of its content, with every tab and label visible at 96 and 192 DPI, and at most nine tenths of the screen on small displays.
  - The category labels on **Default Applications** ("Web Brow…") no longer get cut off at larger scales, because the selection menus line up after the widest label instead of at a fixed 156-pixel offset, and **Apply Default Applications** no longer stretches to fill the tab's height.
  - The fwupd status messages use `:` instead of an em dash, which showed as "—0" with some fonts. `ck-admin-test` checks both messages.

- Harden **`ck-browser`** stability, CEF packaging, and Motif UX/Unicode polish (`download_cef.sh`, `src/ck-browser/browser_app.cpp`, `src/ck-browser/browser_dialogs.cpp`, `src/ck-browser/browser_ui_bridge.h`, `src/ck-browser/ck-browser.cpp`, `src/ck-browser/history_manager.h`, `src/ck-browser/history_manager.cpp`, `src/ck-browser/history_ui.cpp`, `src/ck-browser/preferences_dialog.cpp`, `src/ck-browser/tab_manager.cpp`, `tests/ck_browser_history_test.cpp`, `docs/companions/ck-browser.md`):
  - **Subprocess exit & dialog-shell safety:** Terminates CEF helper/renderer subprocesses immediately with `_exit(exit_code)` when `CefExecuteProcess` returns `>= 0` (eliminating `*** stack smashing detected ***` aborts after Chromium's zygote stack-canary rotation on fork), replaces all five `(XtCallbackProc)XtDestroyWidget` UB casts with a shell-destroying callback (`ck_browser_destroy_dialog_cb` / `ck_browser_destroy_dialog_widget`), and removes the unused `is_url_parseable()` warning and stale TODO log.
  - **CEF download & staging script (`download_cef.sh`):** Fixes the stale-cache skip bug that bypassed upstream version checks, adds `--version` / `CEF_VERSION` pinning, verifies the upstream SHA-1 digest from `index.json`, excludes the unused `Debug/` tree during extraction, and stages SwiftShader Vulkan libraries (`libvk_swiftshader.so*`, `vk_swiftshader_icd.json`, `libvulkan.so*`) alongside `libcef.so`. Verified against CEF `156.0.33+g4c04358` / Chromium `156.0.8078.114` (`linuxarm64`).
  - **Motif UX & Unicode polish:** Widens the **Downloads** dialog (`780×380`) so all action buttons fit without clipping, shows a clean `"No downloads yet."` empty-state placeholder, and adds a **Show in Folder** (`dtfile` with `xdg-open` fallback) button; wires `Enter` (`XmNdefaultButton`), `Esc` (`XmNcancelButton`), and `WM_DELETE_WINDOW` consistently across secondary dialogs; shares the Xft Unicode `XmRenderTable` across the URL bar, status bar, Bookmarks Bar, Bookmark Manager, History Manager, Downloads Manager, and autocomplete/history menus; and decodes valid non-ASCII UTF-8 percent-encoded URL paths/queries for display (`ck_browser_format_url_for_display`, unit-tested in `ck-browser-history-test`) while preserving raw URLs for navigation and copy.
- Fix the **`ck-tasks`** **Services** tab under `systemd` (`src/ck-tasks/ck-tasks-model.c`, `src/ck-tasks/ck-tasks-tab-services.c`, `src/shared/table/table_widget.c`, `tests/ck_tasks_test.c`, `docs/tools/ck-tasks.md`):
  - **File path** in the service details showed "(none)" for every unit. It now names the unit file systemd loads, searched along the system unit path in systemd's precedence order, with template instances resolved to their `name@.service` template. **Symlink path** shows the alias or mask link, or else the `*.wants` / `*.requires` link that enables the unit.
  - The **Order** column was always empty. Active services are now numbered by their activation time (`ActiveEnterTimestampMonotonic`, fetched in one pipelined D-Bus round trip per refresh) and listed first in that order.
  - The details pane shrank to the width of its "Service details: ..." title, and a long value pushed the **Value** column out of view. The title no longer resizes the pane, and cells of the shared standard table take their width from their column instead of from their text.
  - `ck-tasks-test` checks the order numbers before and after stop, start and restart, and the paths for an enabled vendor unit, a masked unit and a template instance against a fixture unit tree (`CK_TASKS_SYSTEMD_ROOT`).

## 2026-12-02

- Fix the selected row of the **`ck-tasks`** **Processes** table (the shared virtual-mode `CkTable`) drawing as a solid black bar that hid its text: the row is an `XmForm`, which has no `XmNselectColor` resource, so the select color is now derived from the row background with `XmGetColors` (`src/shared/ck-table/ck_table.c`, `tests/ck_table_selection_test.c`, `Makefile`). The new `ck-table-selection-test` runs in `make check` when an X display is available and prints SKIP otherwise.
- Make **Cancel** the default button of the **`ck-tasks`** **Force Kill** confirmation, so `Return` no longer sends `SIGKILL` (`src/ck-tasks/ck-tasks-ctrl.c`, `docs/tools/ck-tasks.md`).
- Fix **`ck-status`** notifications from clients that marshal from introspection data (`gdbus`, dbus-python proxies) showing only "(Notification)" with no body or action buttons: the service now answers `Introspect` for `/org/freedesktop/Notifications`, and `Notify` also accepts `replaces_id` as `int32` (`src/ck-status/ck-status-dbus.c`, `tests/ck_status_test.c`, `docs/companions/ck-status.md`).
- Add a **Users** tab to **`ck-admin`** backed by `org.freedesktop.Accounts` (accountsservice) (`src/ck-admin/ck-admin.c`, `src/ck-admin/ck-admin-backend.c`, `src/ck-admin/ck-admin.h`, `tests/ck_admin_test.c`, `Makefile`, `docs/tools/ck-admin.md`, `docs/apps.md`, `docs/build.md`):
  - Lists human user accounts (system accounts hidden) with full name, account type, lock and automatic-login state, home folder, shell and last login. Adds users (Standard or Administrator), deletes users (the home folder is kept unless chosen, and the confirmation defaults to **Cancel**), sets passwords, and edits the full name, **Administrator**, **Account locked** and **Log in automatically** settings in place. `--tab users` opens the tab and `--summary` now includes the accounts.
  - Every change allows interactive Polkit authorization, so `ck-polkit-agent` prompts when policy requires it. Passwords are hashed locally with libxcrypt's default method, and only the hash is sent over D-Bus. Password fields mask input and clear their buffers on close. Without libxcrypt, **Set Password...** stays disabled.
  - The logged-in account cannot be deleted, locked or demoted from Administrator, and user and full names are validated before anything reaches the bus.
- Fix **`ck-admin`** timezone and NTP changes failing while the Polkit password prompt was still open: privileged `timedate1` calls now wait up to two minutes instead of 2.5 seconds.
- Refresh `README.md` for the current 26-program suite, its CK Core Motif ABI 9 / CK Core CDE requirements and the Wayland and X11 sessions. Remove the obsolete CDE 2.5.3 / Motif 2.3.8 environment and high-DPI caveats, and point build prerequisites at `docs/build.md`. The catalogue count in `docs/apps.md` is corrected from 22 to 26.

## 2026-11-29

- Fix POSIX `/bin/sh` syntax error in `Makefile` `check` target when optional `WL_DMABUF_TEST_TARGET` or `WL_VIDEO_PDF_TEST_TARGET` are empty (hosts without `wayland-scanner` or `wayland-client`).
- Update `tests/ck_midi_test.c` to expect `60.0 BPM` for the upgraded full-length Mutopia `assets/midi/bach-prelude-c.mid` score (matching commit `2cc77f7`).

## 2026-11-27

- Add **dual-runtime `<Xm/Wayland.h>` zero-copy `memfd` / `wl_shm_pool` subsurface presentation** to **`ck-plasma-1`** while preserving full **X11 / XLibre / XWayland `Pixmap` runtime compatibility**, and harden overlong relative path handling in **`ck-pdf`** (`src/demos/plasma/ck-plasma-1.c`, `src/ck-pdf/ck-pdf-doc.c`, `tests/ck_pdf_test.c`, `tests/ck_video_pdf_wayland_test.c`, `tests/check_plasma_x11_runtime.py`, `Makefile`, `docs/games/ck-plasma.md`):
  - Shares a refcounted 6-slot `MAP_SHARED` `memfd` / POSIX shm `wl_shm_pool` (`WL_SHM_FORMAT_XRGB8888`) across `ck-plasma-1`'s forked CPU worker processes via `AF_UNIX` `SCM_RIGHTS` when `XmWaylandIsActive(display)` is true so workers rasterize directly into `wl_buffer` memory at native `dip * scale` physical DPI and present via `<Xm/Wayland.h>` `wl_subsurface` + `wp_viewporter` + `XmWaylandSetSurfaceFifo` (`wp_fifo_v1`) with zero pipe pixel copies, serializes `wl_buffer.release` pool/slot refcounting under `XmWaylandLock`, tears down the Wayland subsurface cleanly to fall back to X11 `Pixmap` presentation if shm pool allocation fails, dispatches tasks exclusively to idle workers, retains the full X11 `Pixmap` + `XPutImage` + `XCopyArea` path when `XmWaylandIsActive(display)` is false, and keeps `XmNiconPixmap` (`xdg-toplevel-icon-v1` / `WM_HINTS` `IconPixmapHint`) active across both runtimes.
  - Rejects `PATH_MAX`-overflowing relative/absolute paths cleanly in `ck_pdf_doc_open` without silent truncation or `-Wformat-truncation` diagnostics, and gates `make all`'s default `ck-browser` target on `third_party/cef/libcef_dll` + `libcef` presence so clean/packaging builds without the external CEF SDK succeed cleanly instead of creating an empty `libcef_dll_wrapper.a`.
- Add **zero-copy `DRM_PRIME` -> `DMA-BUF` + HDR10 (`wp_color_management_surface_v1`) + `wp_fifo_v1` Wayland video playback** to **`ck-video`** and **crisp native-DPI `512×512` Wayland subsurface tile rendering** to **`ck-pdf`** (`src/ck-video/video_engine.h`, `src/ck-video/video_engine.c`, `src/ck-video/ck-video-wayland.h`, `src/ck-video/ck-video-wayland.c`, `src/ck-video/ck-video.c`, `src/ck-pdf/ck-pdf.h`, `src/ck-pdf/ck-pdf-doc.c`, `src/ck-pdf/ck-pdf-wayland.h`, `src/ck-pdf/ck-pdf-wayland.c`, `src/ck-pdf/ck-pdf.c`, `tests/ck_video_test.c`, `tests/ck_pdf_test.c`, `tests/ck_wayland_dmabuf_server.c`, `tests/ck_video_pdf_wayland_test.c`, `Makefile`, `docs/tools/ck-video.md`, `docs/tools/ck-pdf.md`):
  - Probes V4L2-M2M (`*_v4l2m2m` across any `/dev/video*` node), FFmpeg `AV_HWDEVICE_TYPE_DRM`, and `AV_HWDEVICE_TYPE_VAAPI` (with direct `av_hwframe_map` -> `AV_PIX_FMT_DRM_PRIME` derivation and automatic CPU fallback on both `avcodec_send_packet` and initial `avcodec_receive_frame` hardware errors) in `ck-video`, coalesces single-layer and multi-layer VA-API `AVDRMFrameDescriptor` planes (`NV12`, `P010`, `YU12`, `ARGB8888`) with `F_DUPFD_CLOEXEC` and strict explicit-modifier matching, imports them zero-copy via `XmWaylandImportDmabuf`, applies `BT.2020 SMPTE ST 2084 PQ` / `HLG` / `Display-P3` + SMPTE ST 2086 mastering display primaries, luminance, and `MaxCLL`/`MaxFALL` via `XmWaylandSetSurfaceHdrMetadata`, paces presentation via `XmWaylandSetSurfaceFifo`, renders crisp triple-buffered HiDPI `ARGB8888` subtitle overlay subsurfaces above the video subsurface, and preserves live minimized desktop icons and PNG frame capture via `av_hwframe_transfer_data`.
  - Adds clipped physical-DPI tile rasterization (`ck_pdf_doc_render_page_tile`) and a 24-slot `512×512` LRU physical-pixel tile cache (`CkPdfWaylandSurface`) to `ck-pdf`, compositing pages at exact `zoom * output_scale` resolution onto a triple-buffered `DMA-BUF` or `wl_shm` Wayland subsurface (`wp_viewporter` + `XmWaylandSetSurfaceFifo` + synchronized parent subsurface placement commits) without allocating giant whole-page bitmaps at `200%`–`400%` zoom, and publishes `"presenter"`, `"device_scale"`, `"tile_hits"`, and `"tile_misses"` in `_CK_PDF_STATE`.
  - Extends `ck-video-test` and `ck-pdf-test`, and adds a `2×` HiDPI multi-plane `P010` + `wp_color_manager_v1` HDR10 + `wp_fifo_v1` + PDF subsurface tile-cache integration test (`ck-video-pdf-wayland-test`).

## 2026-11-26

- Add **built-in MP4/WebM + PipeWire desktop screen recording** to **`ck-grab`** and **clickable `ActionInvoked` notification action buttons + inline MPRIS2 media transport popup** to **`ck-status`** (`src/ck-grab/ck-grab-record.h`, `src/ck-grab/ck-grab-record.c`, `src/ck-grab/ck-grab.c`, `src/ck-status/ck-status.h`, `src/ck-status/ck-status-hw.c`, `src/ck-status/ck-status-dbus.c`, `src/ck-status/ck-status.c`, `tests/ck_grab_test.c`, `tests/ck_status_test.c`, `Makefile`, `docs/tools/ck-grab.md`, `docs/companions/ck-status.md`):
  - Adds in-process `libavformat`/`libavcodec`/`libswscale` MP4 (`libx264` `yuv420p` + `+faststart`) and WebM (`libvpx-vp9` / `libvpx` `yuv420p`) screen recording to `ck-grab` (`--record <out.mp4|out.webm>`, `--duration`, `--fps`, `--pipewire <node-id>`, `--crop WxH+X+Y`, `--stop-recording`, and GUI **Record Video...** / **Stop (`MM:SS`)** controls), capturing from Wayland `zwlr_screencopy_manager_v1`, display-free `libpipewire-0.3` (`BGRx`/`BGRA`/`RGBx`/`RGBA`/`xRGB`/`ARGB` with zero/corrupt-chunk bounds validation), or X11 with automatic even-dimension alignment and clean `SIGINT` trailer flushing.
  - Parses `org.freedesktop.Notifications.Notify` `actions` (`[key, label, ...]`) and `"resident"` hints in `ck-status`, renders clickable Motif action buttons on both 3D toast banners and the *Notifications & Tray* history list emitting `ActionInvoked(id, action_key)` (plus `"default"` body-click invocation), and adds an inline 3D-beveled **MPRIS2 Media Transport Popup** (`--media-popup`, **Panel → Media Transport Popup**, Front Panel `--gauge` middle-click / context menu, and `_CK_STATUS_IPC`).
- Wire **`<Xm/Wayland.h>` zero-copy `DMA-BUF` (`zwp_linux_dmabuf_v1` v4 feedback) & `wp_fifo_v1` subsurface presentation** across **`ck-browser`** and **`ck-view`** (`src/ck-browser/wayland_surface.h`, `src/ck-browser/wayland_surface.cpp`, `src/ck-browser/browser_app.cpp`, `src/ck-view/ck-view-wayland.h`, `src/ck-view/ck-view-wayland.c`, `src/ck-view/ck-view.c`, `tests/ck_view_test.c`, `tests/ck_wayland_dmabuf_server.c`, `tests/ck_wayland_dmabuf_test.cpp`, `Makefile`, `docs/companions/ck-browser.md`, `docs/tools/ck-view.md`):
  - Replaces `ck-browser`'s private `wl_registry` roundtrip with `XmWaylandGetDmabuf`, validates `(drm_format, modifier)` against `libXm`'s parsed v2–v4 feedback tables via `XmWaylandHasDmabufFormat`, imports 1–4 planes via `XmWaylandImportDmabuf` (with `mmap` + `wl_shm` subsurface fallback when zero-copy import is rejected), configures `--use-gl=angle --use-angle=gles-egl` for Wayland headless OSR with `/dev/dri/renderD*` capability gating, enables `wp_fifo_v1` refresh barrier pacing via `XmWaylandSetSurfaceFifo`, and releases per-surface extensions cleanly via `XmWaylandReleaseSurfaceExtensions`.
  - Adds a native Wayland `wl_subsurface` + `wp_viewporter` presenter (`CkViewWaylandSurface`) to `ck-view` that probes `renderD*` (`libgbm`) separately from `card*` (DRM PRIME dumb buffers) or `/dev/udmabuf` (`DMA_BUF_IOCTL_SYNC` under `CK_VIEW_ALLOW_UDMABUF=1`) imported zero-copy via `XmWaylandImportDmabuf` under `--no-xwayland`, with automatic `wl_shm` subsurface fallback on software compositors, `"presenter"` telemetry in `_CK_VIEW_STATE`, and an automated `zwp_linux_dmabuf_v1` v4 + `wp_fifo_v1` Wayland server/client qualification test (`ck-wayland-dmabuf-test`).

## 2026-11-24

- Wire **Wayland `xdg-activation-v1` startup and single-instance focus tokens** across **`ck-launch`** and **`ck-browser`** (`src/ck-launch/ck-launch.c`, `src/ck-launch/ck-launch-index.h`, `src/ck-launch/ck-launch-index.c`, `src/ck-browser/ipc_server.cpp`, `src/ck-browser/ck-browser.cpp`, `tests/ck_browser_ipc_test.cpp`, `docs/tools/ck-launch.md`):
  - Mints a one-shot `xdg_activation_v1` token via `XmWaylandRequestActivationToken` while `ck-launch` still holds keyboard focus before withdrawing its window, exporting `XDG_ACTIVATION_TOKEN` / `DESKTOP_STARTUP_ID` to spawned XDG applications and CDE actions so `dtwm-wayland` lights the Front Panel `Busy` indicator and raises/focuses the launched window cleanly.
  - Forwards `XDG_ACTIVATION_TOKEN` across `ck-browser`'s single-instance UNIX socket (`ACTIVATE_TOKEN <token>\tOPEN <url>`) and emits `_NET_ACTIVE_WINDOW` on receipt so clicking a link in `dtmail` or opening an HTML file in `dtfile` cleanly unminimizes, switches workspaces, raises, and focuses an already-running `ck-browser` window.

## 2026-11-22

- Support **`1:1` native Retina/HiDPI (`XmGetWidgetScale`) and `--no-xwayland` active-window capture** across **`ck-calc`**, **`ck-grab`**, and **`ck-browser`** (`src/ck-calc/ck-calc.c`, `src/ck-calc/ui/window_metrics.c`, `src/ck-calc/ui/history_panel.c`, `src/ck-grab/ck-grab-wayland.c`, `src/ck-browser/wayland_surface.h`, `src/ck-browser/wayland_surface.cpp`, `src/ck-browser/ck-browser.cpp`):
  - Scales **`ck-calc`** keypad column width, row spacing, fallback metrics, and History panel width by `XmGetWidgetScale`, and refits the window automatically on live output DPI changes (`96`/`120`/`144`/`192` DPI).
  - Accepts native Wayland IPC raw byte payloads (`fmt == 8`, 32 bytes) as well as X11 `XA_CARDINAL` for `_DT_ACTIVE_WINDOW_BOX` in **`ck-grab`**, enabling active-window capture under `dtwm-wayland --no-xwayland`.
  - Combines `XmWaylandGetWidgetSurface` surface bounds with `XmGetWidgetScale` in **`ck-browser`** native Wayland OSR mode so CEF receives CSS DIP view dimensions, `device_scale_factor`, and DIP-translated mouse/popup coordinates while presenting `1:1` physical pixel buffers.
- Fix initial **`Overview`** tab layout in **`ck-status`**
  (`src/ck-status/ck-status.c`, `docs/companions/ck-status.md`) by attaching the
  summary labels, full-width horizontal separators, MPRIS transport controls,
  radio toggles, and action buttons directly top-to-bottom in the `Overview`
  `XmForm` page and populating initial telemetry text before `XtRealizeWidget`,
  preventing `XmRowColumn` height clamping from wrapping lower controls into a
  clipped second column.

## 2026-11-21

- Fix **Connection & Certificate Details** dialog sizing in **`ck-browser`**
  (`src/ck-browser/preferences_dialog.cpp`) by displaying the certificate
  serial number, DER size, and issuer chain count inside a fixed-size
  (`580×360`) scrollable word-wrapped `XmScrolledText` dialog instead of
  hex-encoding the entire DER blob into an unwrapped `XmMessageBox` (which
  exceeded 40,000 px width and could not be mapped on Wayland/XWayland).
- Fix clickable **Security** status bar segment in **`ck-browser`**
  (`src/ck-browser/ui_builder.cpp`, `src/ck-browser/ck-browser.cpp`) by using
  an `XmPushButton` (`statusSecurityBtn`) with `XmNactivateCallback` instead of
  a raw `ButtonPressMask` handler on an `XmFrame` wrapping an `XmLabelGadget`,
  so clicking **Security: TLS (Valid)** reliably opens the **Connection &
  Certificate Details** dialog.
- Fix UTF-8 / non-Latin tab titles (e.g. Cyrillic, CJK, em-dash) in **`ck-browser`**
  (`src/ck-browser/ck-browser.cpp`) by calling `XtSetLanguageProc(NULL, NULL, NULL)`
  before `XtVaAppInitialize` and applying an `XmFONT_IS_XFT` Unicode render table
  to `XmTabStack` / `XmTabBox` so non-Latin-1 page titles render cleanly instead
  of falling back to missing-charset core X11 `iso8859-1` glyphs.
- Add **zero-copy DMA-BUF (`zwp_linux_dmabuf_v1`) GPU acceleration** to **`ck-browser`**
  native Wayland OSR mode (`src/ck-browser/wayland_input.h`,
  `src/ck-browser/wayland_input.cpp`, `src/ck-browser/wayland_surface.h`,
  `src/ck-browser/wayland_surface.cpp`, `src/ck-browser/browser_app.cpp`,
  `src/ck-browser/ck-browser.cpp`, `tests/ck_browser_wayland_input_test.cpp`,
  `docs/companions/ck-browser.md`, `Makefile`):
  - Probes and binds `zwp_linux_dmabuf_v1` (v2–v4) on `libXm`'s `wl_display`
    using an isolated `wl_event_queue` under `XmWaylandLock()`.
  - Enables CEF `shared_texture_enabled` + `CefRenderHandler::OnAcceleratedPaint`
    on real GPU Wayland compositors (importing multi-plane DMA-BUF fds and DRM
    modifiers via `zwp_linux_buffer_params_v1_create_immed` onto the main and
    popup `wl_subsurface`s with zero CPU pixel copies), and falls back
    automatically to `wl_shm` `OnPaint` on `pixman`/software compositors or
    when `CK_BROWSER_DISABLE_DMABUF=1` is set.
  - Adds unit tests for DRM fourcc mapping, 64-bit modifier splitting,
    DMA-BUF frame/plane validation, and `coded_size` / `visible_rect` crop
    resolution in `ck-browser-wayland-input-test`.
- Add **native Wayland (`<Xm/Wayland.h>`) & smart GPU acceleration** to **`ck-browser`**
  (`src/ck-browser/x11_env.h`, `src/ck-browser/x11_env.c`,
  `src/ck-browser/wayland_input.h`, `src/ck-browser/wayland_input.cpp`,
  `src/ck-browser/wayland_surface.h`, `src/ck-browser/wayland_surface.cpp`,
  `src/ck-browser/browser_tab.h`, `src/ck-browser/browser_app.h`,
  `src/ck-browser/browser_app.cpp`, `src/ck-browser/ck-browser.cpp`,
  `tests/ck_browser_env_test.c`, `tests/ck_browser_wayland_input_test.cpp`,
  `docs/companions/ck-browser.md`, `Makefile`):
  - Exports `ck_motif_prefer_x11 = 1` so `libXm`'s Wayland constructor keeps
    windowed X11/XWayland mode when a real `DISPLAY` exists even if
    `CK_MOTIF_BACKEND=wayland` is exported, while automatically activating
    native Wayland mode when `DISPLAY` is unset (`dtwm-wayland --no-xwayland`).
  - Replaces unconditional `--disable-gpu` under Wayland with renderer-aware
    detection (`WLR_RENDERER=pixman`, `DTWM_WAYLAND_RENDERER=pixman`,
    `LIBGL_ALWAYS_SOFTWARE=1`, `CK_BROWSER_ENABLE_GPU=1`,
    `CK_BROWSER_DISABLE_GPU=1`) so real GPU Wayland hosts get hardware
    acceleration.
  - Adds XWayland-free native Wayland rendering via CEF Off-Screen Rendering
    (`CefRenderHandler`) + `wl_subsurface` (`wl_shm` `ARGB8888` double-buffered
    pools + `wp_viewporter` fractional HiDPI scaling + empty input region with
    Motif/X11 mouse, wheel, keyboard, and focus forwarding).
  - Extends `ck-browser-env-test` and adds `ck-browser-wayland-input-test`.
- Add **CDE & Motif desktop integration** to **`ck-browser`**
  (`src/ck-browser/ipc_server.h`, `src/ck-browser/ipc_server.cpp`,
  `src/ck-browser/browser_app.cpp`, `src/ck-browser/ui_builder.h`,
  `src/ck-browser/ui_builder.cpp`, `src/ck-browser/ck-browser.cpp`,
  `tests/ck_browser_ipc_test.cpp`, `docs/companions/ck-browser.md`, `Makefile`):
  - Adds **single-instance tab handoff** over `$XDG_RUNTIME_DIR/ck-browser.sock`
    so invoking `ck-browser <url>` from another CDE app opens a new tab in the
    existing window and raises it (bypassed with `--ck-new-window` or
    `--ck-private`).
  - Adds `CefDragHandler` file-drop support to open local files dropped from CDE
    File Manager, populates live **Favorites & Recent Sites** quick-launch
    buttons on the **No Open Tabs** panel, and replaces the placeholder
    **Help → View Help** dialog with a scrollable Motif Quick Reference.
  - Adds unit test `ck-browser-ipc-test` and updates
    `docs/companions/ck-browser.md`.
- Add **Privacy, Speed & Power-User controls** to **`ck-browser`**
  (`src/ck-browser/content_blocker.h`, `src/ck-browser/content_blocker.cpp`,
  `src/ck-browser/browser_tab.h`, `src/ck-browser/browser_app.h`,
  `src/ck-browser/browser_app.cpp`, `src/ck-browser/preferences_dialog.cpp`,
  `src/ck-browser/ui_builder.cpp`, `src/ck-browser/ck-browser.cpp`,
  `tests/ck_browser_blocker_test.cpp`, `Makefile`):
  - Adds **File → New Private Window (`Ctrl+Shift+N` / `--ck-private`)** with
    ephemeral cookies, disabled history logging, and `[Private]` window title.
  - Adds an opt-in lightweight **Ad & Tracker Blocker** (default off, toggleable
    in `Edit → Preferences... → Privacy`, supporting built-in rules plus
    `$XDG_CONFIG_HOME/ck-core/ck-browser-blocklist.txt`) via
    `CefResourceRequestHandler::OnBeforeResourceLoad`.
  - Adds unsolicited **Popup Blocker** notifications (`View → Allow Blocked
    Popups`), **Proxy** configuration (`System`, `Direct`, `Manual`), **Custom
    User-Agent**, **Clear Per-Site Zoom Levels**, and unit test
    `ck-browser-blocker-test`.
- Add **everyday browsing ergonomics** to **`ck-browser`**
  (`src/ck-browser/zoom_store.h`, `src/ck-browser/zoom_store.cpp`,
  `src/ck-browser/error_pages.h`, `src/ck-browser/error_pages.cpp`,
  `src/ck-browser/browser_tab.h`, `src/ck-browser/tab_manager.h`,
  `src/ck-browser/tab_manager.cpp`, `src/ck-browser/browser_dialogs.h`,
  `src/ck-browser/browser_dialogs.cpp`, `src/ck-browser/ui_builder.cpp`,
  `src/ck-browser/browser_app.cpp`, `src/ck-browser/ck-browser.cpp`,
  `tests/ck_browser_zoom_test.cpp`, `Makefile`):
  - Adds friendly CDE-styled HTML error pages on `CefLoadHandler::OnLoadError`
    with a **Try Again** button, and a Motif security warning dialog on
    `CefRequestHandler::OnCertificateError` with **Go Back (Safe)** and
    session-only **Proceed Anyway (Unsafe)**.
  - Persists per-site zoom levels in `ck-browser-zoom.tsv` and restores them
    automatically when navigating back to a host.
  - Adds **Mute / Unmute Tab** (`[Muted]`), **Duplicate Tab**, and **Pin / Unpin
    Tab** (`[P]`, protected from Close Tabs to The Right) to the tab context
    menu.
  - Adds **File → Save Page As... (`Ctrl+S`)**, **Edit → Copy Page Link
    (`Ctrl+Shift+C`)**, and **View → Reader Mode (`Alt+R`)**, plus unit test
    `ck-browser-zoom-test`.
- Add **Preferences dialog (`Edit → Preferences...`)**, clickable **SSL
  Certificate Inspector**, and updated **`ck-browser`** documentation
  (`src/ck-browser/preferences_dialog.h`, `src/ck-browser/preferences_dialog.cpp`,
  `src/ck-browser/ck-browser.cpp`, `Makefile`,
  `docs/companions/ck-browser.md`):
  - Adds a 4-tab Motif Preferences dialog (**General**, **Search**,
    **Downloads**, **Privacy**) managing homepage, Bookmarks/Status Bar
    visibility, search engine mode/preset/custom template, default download
    directory and prompt behavior, and clearing history, saved permissions, and
    cookies.
  - Makes the status bar's `Security: TLS (...)` segment clickable to inspect
    the active page's X.509 certificate subject, issuer, validity window, and
    SHA-256 fingerprint.
  - Updates `docs/companions/ck-browser.md` with all new UI features, shortcuts,
    and configuration files.
- Add **Browsing History Manager (`Ctrl+H`)**, **first-use search engine
  prompt**, **omnibox autocomplete**, and **Back/Forward history menus** to
  **`ck-browser`** (`src/ck-browser/history_manager.h`,
  `src/ck-browser/history_manager.cpp`, `src/ck-browser/history_ui.h`,
  `src/ck-browser/history_ui.cpp`, `src/ck-browser/ui_builder.cpp`,
  `src/ck-browser/browser_app.cpp`, `src/ck-browser/ck-browser.cpp`,
  `tests/ck_browser_history_test.cpp`, `Makefile`):
  - Records visited URLs and titles in `ck-browser-history.tsv` (deduplicated,
    capped at 5,000 entries) and exposes a searchable Motif History dialog with
    Open, Open in New Tab, Delete, and Clear History.
  - Classifies address bar input into URLs vs. search queries; on the first
    non-URL search (`search_engine_mode=ask`), prompts the user to choose a
    search engine (DuckDuckGo, Startpage, Wikipedia, Google, or custom `%s`
    template) or disable auto-search for direct host/URL lookups.
  - Adds a live bookmark + history autocomplete dropdown beneath the URL field
    and right-click session history dropdowns on the Back and Forward buttons.
  - Adds unit test `ck-browser-history-test` to `make check`.
- Add **Downloads Manager** and **native Motif web dialogs** to **`ck-browser`**
  (`src/ck-browser/download_utils.h`, `src/ck-browser/download_utils.cpp`,
  `src/ck-browser/permission_store.h`, `src/ck-browser/permission_store.cpp`,
  `src/ck-browser/browser_dialogs.h`, `src/ck-browser/browser_dialogs.cpp`,
  `src/ck-browser/ui_builder.h`, `src/ck-browser/ui_builder.cpp`,
  `src/ck-browser/browser_app.cpp`, `src/ck-browser/ck-browser.cpp`,
  `tests/ck_browser_download_test.cpp`, `tests/ck_browser_permission_test.cpp`,
  `Makefile`):
  - Wires `CefDownloadHandler` to auto-save to `~/Downloads` (with `file (1).ext`
    collision numbering, or prompt via `XmFileSelectionDialog` when
    `download_always_ask=1`), adds a non-intrusive live **Downloads** status bar
    indicator, and adds the **Downloads Manager** dialog (`Ctrl+J`) with
    Pause/Resume, Cancel, Open File, and Clear Completed.
  - Wires `CefJSDialogHandler` (`alert`, `confirm`, `prompt`, `beforeunload`),
    `CefDialogHandler` (`<input type="file">` chooser),
    `CefRequestHandler::GetAuthCredentials` (masked-password Motif login dialog),
    and `CefPermissionHandler` (Allow/Deny dialog with a **"Remember for this
    site"** checkbox persisted per-origin in `ck-browser-permissions.tsv`).
  - Adds unit tests `ck-browser-download-test` and `ck-browser-permission-test`
    to `make check`.
- Add **Find in Page (`Ctrl+F`)** and **global CEF keyboard shortcuts** to
  **`ck-browser`** (`src/ck-browser/ui_builder.h`, `src/ck-browser/ui_builder.cpp`,
  `src/ck-browser/browser_ui_bridge.h`, `src/ck-browser/browser_app.cpp`,
  `src/ck-browser/ck-browser.cpp`):
  - Adds a collapsible Motif Find Bar (`Prev`/`Next`, `Match Case`, live
    `N / M` match counter via `CefFindHandler::OnFindResult`, `Enter` /
    `Shift+Enter` stepping, and `Esc` dismiss).
  - Wires `CefKeyboardHandler::OnPreKeyEvent` so browser shortcuts (`Ctrl+F`,
    `Ctrl+T`, `Ctrl+W`, `Ctrl+Shift+T`, `Ctrl+L`, `Ctrl+R`, `F5`, `Ctrl+D`,
    `Ctrl+H`, `Ctrl+J`, `Ctrl+P`, `Ctrl+U`, `Ctrl+Shift+B`, `F11`, `F12`,
    `Ctrl++/-/0`, `Ctrl+Tab`/`Ctrl+Shift+Tab`, `Alt+Left/Right`, and `Esc`)
    work even when keyboard focus is inside the embedded Chromium viewport.
- Add **Phase 1 UI enhancements** to **`ck-browser`** (`src/ck-browser/ui_builder.h`,
  `src/ck-browser/ui_builder.cpp`, `src/ck-browser/tab_manager.h`,
  `src/ck-browser/tab_manager.cpp`, `src/ck-browser/browser_ui_bridge.h`,
  `src/ck-browser/browser_app.h`, `src/ck-browser/browser_app.cpp`,
  `src/ck-browser/ck-browser.cpp`):
  - Adds a default-visible, toggleable **Bookmarks Bar** (`View → Bookmarks Bar`,
    persisted in `ck-browser.conf`) showing pinned favorites with favicons,
    top-level folder dropdowns, overflow menu, and right-click context actions
    (`Open in New Tab`, `Edit Bookmark...`, `Remove from Bookmarks Bar`,
    `Delete Bookmark`).
  - Adds a **Bookmark** quick-status button and **New Tab (`+`)** button to the
    toolbar, middle-click tab closing, and a bounded **Reopen Closed Tab**
    (`Ctrl+Shift+T`) stack.
  - Replaces closing the last tab with a dedicated **No Open Tabs** Motif panel
    offering large action buttons (New Tab, Reopen Closed Tab, Restore Session,
    Bookmark Manager, History, Open Local File) and session info.
  - Adds the **Edit** menu (`Cut`, `Copy`, `Paste`, `Select All`, `Find in Page...`,
    `Preferences...`), **Print...** / **Print to PDF...** in `File`, and
    **Bookmarks Bar** / **Status Bar** / **Full Screen (`F11`)** / **View Page Source**
    / **Developer Tools (`F12`)** in `View`, plus live loading progress readout.
- Fix **`ck-browser`** immediately crashing with an X11 `BadWindow` (`0x1`) error
  when launched from a Wayland CDE session (`XDG_SESSION_TYPE=wayland`, e.g.,
  via Application Manager under `dtwm-wayland` + XWayland)
  (`src/ck-browser/x11_env.h`, `src/ck-browser/x11_env.c`,
  `src/ck-browser/browser_app.h`, `src/ck-browser/browser_app.cpp`,
  `tests/ck_browser_env_test.c`, `Makefile`):
  - Normalizes the process environment before `CefExecuteProcess()` and
    `CefInitialize()` whenever `WAYLAND_DISPLAY`, `XDG_SESSION_TYPE=wayland`, or
    `CK_BROWSER_XWAYLAND=1` is present by setting `XDG_SESSION_TYPE=x11`,
    `GDK_BACKEND=x11`, unsetting `WAYLAND_DISPLAY`, clearing Wayland-only
    `GTK_IM_MODULE` / `QT_IM_MODULE` (and mapping `QT_QPA_PLATFORM=wayland` to
    `xcb`), and exporting `CK_BROWSER_XWAYLAND=1`. This ensures Chromium/CEF
    initializes the X11 Ozone backend (returning a valid X11 child window XID
    for Motif embedding) and prevents GTK's Wayland IM module from segfaulting
    in `gdk_wayland_display_get_wl_display()` when a page focuses a text input.
  - Preserves XWayland GPU fallback (`--disable-gpu`,
    `--disable-gpu-compositing`) and explicit `--ozone-platform=x11` /
    `--ozone-platform-hint=x11` switches across both the initial process and
    child browser windows, and adds unit test coverage in
    `tests/ck_browser_env_test.c`.

## 2026-11-20

- Upgrade the 3 remaining Mutopia **CC-BY-SA 3.0** Bach & Mozart tracks to
  full-length scores, add `assets/midi/CREDITS.md` with full attribution &
  licensing, and add a playlist-tab-scoped **`Info...`** button to
  **File → Demos & Radio...** in **`ck-audio`** (`assets/midi/CREDITS.md`,
  `assets/midi/bach-invention-1-c-bwv772.mid`,
  `assets/midi/bach-air-on-the-g-string-bwv1068.mid`,
  `assets/midi/mozart-sonata-facile-k545.mid`, `assets/midi/mozart-masterworks.m3u`,
  `src/ck-audio/ck-audio.c`, `Makefile`, `docs/tools/ck-audio.md`):
  - Upgrades Bach *Invention No. 1 BWV 772* (`1:06`, Mutopia #40), Bach *Air on
    the G String BWV 1068* (`2:32`, 5 orchestral tracks, Mutopia #242), and
    Mozart *Sonata Facile K. 545* (`2:12`, Mutopia #998) to unmodified
    full-length Mutopia Project MIDI scores with full CC-BY-SA 3.0 attribution.
  - Adds an **`Info...`** button in **File → Demos & Radio...** (enabled on the
    **`Demo Playlists`** tab, disabled on **`Internet Radio`**) opening a
    scrollable `XmScrolledText` dialog listing all demo audio sources,
    typesetters, and licenses.
- Upgrade 11 **`ck-audio`** Bach & Mozart demo MIDI tracks to complete,
  full-length **Public Domain** Mutopia Project scores (`assets/midi/bach-*.mid`,
  `assets/midi/mozart-*.mid`, `assets/midi/mozart-masterworks.m3u`,
  `src/ck-audio/ck-audio.c`, `tests/ck_audio_test.c`, `docs/tools/ck-audio.md`):
  - **J.S. Bach:** full *Prelude in C Major BWV 846* (`2:20`), *Minuets in G
    Major/Minor BWV Anh. 114–115*, *Inventions Nos. 8 & 13*, *Bourrée in E
    Minor BWV 996*, and the complete 9.5-minute Organ *Toccata & Fugue in D
    Minor BWV 565* (`9:32`).
  - **W.A. Mozart:** full *Eine kleine Nachtmusik K. 525* (`5:20`), *Rondo Alla
    Turca K. 331* (`4:15`), *Clarinet Concerto Adagio K. 622* (`5:50`), and
    *Requiem: Dies Irae K. 626* (`1:30`, full SATB + orchestra).
- Add **6 separate Japan & China public-domain classical MIDI playlists**
  (grouped strictly by country & composer, zero mixed composers), expand
  *Vltava (Die Moldau)* to a fuller 9-section programmatic arrangement, and
  split **File → Demos & Radio...** into separate **`Demo Playlists`** and
  **`Internet Radio`** Motif `XmNotebook` tabs
  (`assets/midi/generate_east_asian_playlists.py`,
  `assets/midi/generate_classical_playlists.py`, `assets/midi/japan-*.{mid,m3u}`,
  `assets/midi/china-*.{mid,m3u}`, `src/ck-audio/ck-audio.c`, `Makefile`,
  `tests/ck_audio_test.c`, `docs/tools/ck-audio.md`):
  - **9 country-labeled single-composer/tradition demo playlists:**
    `[Germany] J.S. Bach`, `[Czechia] Bedřich Smetana`, `[Austria] W.A. Mozart`,
    `[Japan] Yatsuhashi Kengyō`, `[Japan] Rentarō Taki`, `[Japan] Edo & Heian
    Classical Tradition`, `[China] Abing (Hua Yanjun)`, `[China] Liu Tianhua`,
    and `[China] Tang / Ming / Qing Classical Tradition`, using authentic GM
    *Koto*, *Shamisen*, *Shakuhachi*, *Taiko Drum*, *Fiddle/Erhu*, and *Flute*
    patches.
  - **Tabbed `Demos & Radio...` dialog:** Native Motif `XmNotebook` with
    separate **`Demo Playlists`** and **`Internet Radio`** tabs sharing
    `Play Now`, `Add to Playlist`, and `Close` actions.
- Add **Bedřich Smetana Masterworks** (7 tracks, featuring *Vltava / Die
  Moldau* with live river tempo & meter shifts) and **W.A. Mozart Masterworks**
  (8 tracks) public-domain MIDI demo playlists to **`ck-audio`**
  (`assets/midi/generate_classical_playlists.py`,
  `assets/midi/smetana-masterworks.m3u`, `assets/midi/mozart-masterworks.m3u`,
  `assets/midi/smetana-*.mid`, `assets/midi/mozart-*.mid`,
  `src/ck-audio/ck-audio.c`, `Makefile`, `tests/ck_audio_test.c`,
  `docs/tools/ck-audio.md`):
  - **File → Demos & Radio...** now offers all three offline classical MIDI
    demo playlists (**J.S. Bach**, **Bedřich Smetana**, and **W.A. Mozart**)
    above the 13 curated independent Internet Radio stations, with matching
    minimized desktop icon titles (`1/7 B. Smetana`, `1/8 W.A. Mozart`).
- Add **Adaptive Crossfade** (new default) to **`ck-audio`** with musical
  beat- and note-density-synchronized MIDI-to-MIDI handovers and short `1.5 s`
  crossfading for digital audio (`src/ck-audio/audio_engine.{c,h}`,
  `src/ck-audio/ck-audio.c`, `tests/ck_audio_test.c`, `docs/tools/ck-audio.md`):
  - **Options → Smooth Crossfade → Adaptive (MIDI Sync / Short Audio, Default)**
    uses a crisp `1.5 s` equal-power crossfade for normal audio files, while
    MIDI-to-MIDI transitions analyze both tracks' tempo (BPM), note density,
    final cadence, and incoming first-note attack to quantize the handover onto
    the beat grid, trim leading silence (preserving Program Change/CC setup),
    and blend the decaying cadence under a crisp on-beat incoming entry
    (`MIDI SYNC` LCD badge).
- Enhance **`ck-audio`** with interactive custom equalizer bars and live
  frequency-response curve, Internet Radio / Icecast streaming, **`Demos &
  Radio...`** dialog, `dtfile` drag-and-drop, `MPRIS2` D-Bus & media-key
  control, playlist multi-select, embedded album art, ReplayGain normalization,
  and live CDE palette sync (`src/ck-audio/ck-audio.c`,
  `src/ck-audio/audio_dsp.{c,h}`, `src/ck-audio/audio_engine.{c,h}`,
  `src/ck-audio/playlist.{c,h}`, `src/ck-audio/audio_mpris.{c,h}`, `Makefile`,
  `tests/ck_audio_test.c`, `docs/tools/ck-audio.md`,
  `docs/images/ck-audio-1.png`):
  - **Interactive custom EQ bars, live frequency-response curve & custom user
    presets:** Replaces static `XmScale` EQ sliders with a double-buffered
    custom Motif `XmDrawingArea` showing a smooth composite frequency-response
    curve (`20 Hz`–`20 kHz`) above 11 interactive columns (`Pre` + `60 Hz`–`16
    kHz`) with live numeric dB readouts, live segmented per-band energy meters
    rising inside each trough during playback, and draggable Motif-beveled
    thumbs (drag, mouse wheel `±1 dB`, double-click reset), plus **`Save...`**
    and **`Delete`** custom user presets stored in `~/.config/ck-core/ck-audio.eq`.
  - **Internet Radio / Shoutcast streaming & `File → Demos & Radio...`:** Adds
    **File → Open URL...** (`Ctrl+U`) for HTTP/HTTPS Icecast/Shoutcast streams
    with live ICY `StreamTitle` marquee updates and `[LIVE]` playlist badges,
    plus **File → Demos & Radio...** combining the 10-track J.S. Bach MIDI demo
    playlist with 13 curated independent listener-supported music radio
    stations (SomaFM, Radio Paradise, Nightride FM, Venice Classic Radio).
  - **Drag-and-drop, `MPRIS2`, media keys, ReplayGain, album art & live CDE
    palette sync:** Adds Xdnd v5 + Motif `XmDropSiteRegister` drop support from
    `dtfile`, `org.mpris.MediaPlayer2.ck_audio` D-Bus service (`libdbus-1`) and
    `XF86Audio*` media-key handling, `XmEXTENDED_SELECT` multi-track removal
    (`Delete`/`BackSpace`), mouse-wheel volume/seek and `Left`/`Right` arrow
    `±5 s` seeking, `REPLAYGAIN_TRACK_GAIN` / `R128_TRACK_GAIN` normalization,
    embedded cover art in **Track Info (`Alt+3`)** and optionally in the dynamic
    desktop icon, and live `RESOURCE_MANAGER` / `CUSTOMIZE_DATA` CDE palette
    synchronization.
- Add **`ck-audio`** Winamp-inspired native CK Core Motif Audio & MIDI Player
  with collapsible 10-band graphic equalizer, playlist editor (`.m3u` / `.pls`),
  smooth equal-power seamless crossfading, real-time spectrum/oscilloscope LCD,
  dynamic CDE desktop icons, and a bundled 10-track public-domain J.S. Bach
  Masterworks MIDI demo playlist (`src/ck-audio/`, `assets/midi/`,
  `data/applications/ck-audio.desktop`, `data/icons/generate-audio-icons.py`,
  `tests/ck_audio_test.c`, `docs/tools/ck-audio.md`, `Makefile`,
  `scripts/build-native.sh`, `ckdocs.yml`, `docs/apps.md`,
  `docs/dynamic-icons.md`):
  - **Classic Winamp layout with native CK Core Motif controls:** Single
    vertically stacked Motif window with double-buffered sunken LCD readout
    (clickable `MM:SS` Elapsed/Remaining LED clock, clickable 16-bar Spectrum
    Analyzer with peak-hold dots / Stereo Oscilloscope / Off visualizer,
    marquee track title, and format/bitrate/BPM/sample-rate badges), horizontal
    **Volume** and **Stereo Balance** scales, full-width timeline scrubber,
    transport controls (`|<<`, `Play`, `Pause`, `Stop`, `>>|`, `Open...`,
    `Shuffle`, `Repeat`, **`[EQ]`**, **`[PL]`**), classic Winamp keyboard
    shortcuts (`Z`/`X`/`C`/`V`/`B`/`S`/`R`/`L`/`J`/`Alt+3`), **Jump to Track**
    live-search dialog, **Track Info** dialog, and single-instance X11 IPC
    (`_CK_AUDIO_SINGLETON`, `--enqueue`, `--demo`, `--new-window`).
  - **Unified 48 kHz stereo DSP, 10-band Graphic EQ & Seamless Crossfading:**
    Decodes digital audio (`.mp3`, `.flac`, `.ogg`, `.opus`, `.wav`, `.m4a`,
    `.aac`, `.aiff`, `.au`, `.wma` via FFmpeg) and synthesizes General MIDI
    (`.mid`, `.midi`, `.kar`, `.rmi` via `libfluidsynth`) through the same
    10-band peaking biquad equalizer (`60 Hz`–`16 kHz` + `Preamp` + 12 presets),
    equal-power cosine/sine seamless crossfader (**Off**, **Short `1.5 s`**,
    **Standard `4.0 s`** default), and visualizer pipeline, with live
    `~/.config/ck-core/midi.conf` SoundFont reload and PipeWire/PulseAudio ->
    ALSA -> headless fallback.
  - **10-track Public-Domain J.S. Bach Masterworks demo playlist:** Bundles 10
    complete Baroque MIDI performances (*Prelude in C Major BWV 846*, *Minuets
    in G Major & G Minor BWV Anh. 114–115*, *Inventions Nos. 1, 8 & 13*,
    *Bourrée in E Minor BWV 996*, *Air on the G String BWV 1068*, *Jesu, Joy of
    Man's Desiring BWV 147*, and *Toccata and Fugue in D Minor BWV 565*) plus
    `assets/midi/bach-masterworks.m3u`, pre-loaded into the expanded playlist on
    first launch.
- Restore minimized windows and bring background windows to the foreground with
  active keyboard focus (`_NET_ACTIVE_WINDOW` + `XtMapWidget` + `XMapRaised`)
  when Front Panel or desktop actions re-invoke already-running single-instance
  **`ck-status`**, **`ck-midi`**, or **`ck-video`** windows
  (`src/ck-status/ck-status.c`, `src/ck-midi/ck-midi.c`,
  `src/ck-video/ck-video.c`).
- Host **`ck-calc`** inside an `XmMainWindow` with a zero-shadow `XmForm` work
  area, profile-aware single-row `menubar` width/height and two-line
  `displayFrame` metrics, and `aboutForm` dialog margins so neither the 6 px
  strip below `menubar`, the area beside `displayFrame`, nor the History panel
  exhibits a partial 1 px `XmBulletinBoard` inner-bevel discontinuity or
  wrapped menubar overflow across Classic CDE, Modern Light/Dark, and High
  Contrast profiles (`src/ck-calc/app_state.h`, `src/ck-calc/ck-calc.c`,
  `src/ck-calc/ui/display_canvas.c`, `src/ck-calc/ui/display_canvas.h`,
  `src/ck-calc/ui/history_panel.c`, `src/ck-calc/ui/history_panel.h`,
  `src/ck-calc/ui/menu_handlers.c`, `src/ck-calc/ui/window_metrics.c`,
  `docs/tools/ck-calc.md`).
- Restore crisp 2 px Classic CDE 3D raised key bevels in **`ck-calc`** when
  switching from Modern or High Contrast profiles back to Classic CDE, clear
  inherited shadow-dither pixmaps in Classic mode, and track `active` /
  `inactive` palette slot changes live (`src/ck-calc/ck-calc.c`,
  `src/ck-calc/ui/keypad_layout.c`, `docs/tools/ck-calc.md`).

## 2026-11-19

- Update **`ck-calc`** live CDE color-palette, CK Core Motif appearance-profile,
  and DPI synchronization (`src/ck-calc/ck-calc.c`,
  `src/ck-calc/calc_faces.h`, `src/ck-calc/calc_faces.c`,
  `src/ck-calc/calc_display.h`, `src/ck-calc/calc_display.c`,
  `docs/tools/ck-calc.md`):
  - Re-query `XmColorObj` palette slots, `XmGetAppearanceProfile`, and active
    display DPI live on `PropertyNotify` (`RESOURCE_MANAGER` and
    `CUSTOMIZE_DATA` `SDT Pixel Set`) so open calculator windows switch cleanly
    between Classic CDE 3D bevels, Modern Motif flat/rounded light & dark
    profiles, and High Contrast without restarting.
  - Render crisp Cairo/Pango anti-aliased mathematical key-face glyphs (`÷`,
    `×`, `−`, `±`, superscripts, radicals, trigonometric inverses) and display
    readouts on transparent surfaces over harmonized modern digit, utility, and
    accent operator key roles, eliminating mismatched bitmap-pixmap rectangles
    across light, dark, and HiDPI scales while preserving classic bitmap faces
    in Classic CDE mode.
- Add **`ck-video`** Windows 95-style FFmpeg multimedia video player with
  100% edge-to-edge center-cropped live desktop icons and on-demand HD–4K
  seamless Plasma demo generation with formula-driven atmospheric audio
  (`src/ck-video/`, `data/applications/ck-video.desktop`,
  `data/icons/generate-video-icons.py`, `tests/ck_video_test.c`,
  `docs/tools/ck-video.md`, `Makefile`, `scripts/build-native.sh`,
  `.github/workflows/build.yml`, `ckdocs.yml`, `docs/apps.md`,
  `docs/dynamic-icons.md`, `docs/build.md`):
  - **FFmpeg playback & X11 `MIT-SHM` engine (`src/ck-video/`):** Decode
    `.mp4`, `.mkv`, `.webm`, `.mov`, `.avi`, `.m4v`, `.mpg`, `.ogv`, `.flv`,
    `.ts`, and `.wmv` via `libavformat`, `libavcodec`, `libswscale`, and
    `libswresample` with X11 `MIT-SHM` (`XShmPutImage`) + off-screen `Pixmap`
    viewport rendering, PipeWire/PulseAudio (`libpulse-simple`) and ALSA PCM
    output (plus headless fallback), single-click video viewport Play/Pause
    toggle, timeline scrubber, fine/coarse seek,
    paused 1-frame step (`.`), `0.25×`–`2.0×` playback speed, gapless EOF
    looping, A–B repeat, `50%`/`100%`/`200%`/`Fit` zoom, `Auto DAR` / `16:9` /
    `4:3` / `Stretch` aspect modes, Fullscreen (`F` / `F11` / **Fullscreen**
    button), Minimal Chrome (`Ctrl+H`), multi-audio & `.srt`/`.vtt`/embedded
    subtitle track selection, PNG frame export & X11 `image/png` clipboard
    copy, folder Prev/Next, single-instance `_CK_VIDEO_SINGLETON` IPC, and CDE
    `-session` save/restore.
  - **Full-bleed dynamic desktop icon (`32×32`–`96×96`):** Query
    `WM_ICON_SIZE` and publish `~15 FPS` (`66 ms`) aspect-fill center-cropped
    `WM_HINTS` icon pixmaps while playing minimized (or under `dtwm`
    open-window icons) so live video fills the entire icon edge-to-edge without
    letterbox bars, freezing at `0%` CPU when paused and reverting to the
    symbolic CRT/filmstrip icon when stopped.
  - **Seamless HD–4K Plasma Demo with quiet esoteric wind soundtrack:**
    **File → Play Demo Video** (`720p`, `1080p`, `1440p`, `4K`, or
    `--demo <preset>`) encodes an exact 1-cycle `240`-frame (`8.000 s` at
    `30 fps`, `sequence_id = 0`) `ck-plasma` animation into `~/Videos/` across
    up to 6 worker threads paired with a quiet (`-18.4 dBFS` peak) `48 kHz`
    stereo esoteric wind soundscape modulated by the 8-iteration plasma wave
    field (sweeping silk-breeze gusts, gliding hollow-canyon wind formants,
    and 2-pass circular velvet canyon reverb with zero pitched oscillators or
    constant hum).
- Add **`ck-pkg-install`** on-demand multi-distro Motif package installer and
  installed-prefix deployment support for **`ck-browser`**
  (`src/ck-pkg-install/`, `tests/ck_pkg_install_test.c`,
  `docs/tools/ck-pkg-install.md`, `src/ck-browser/browser_app.cpp`,
  `data/applications/ck-browser.desktop`, `Makefile`, `ckdocs.yml`,
  `docs/apps.md`, `docs/build.md`):
  - Deliver `ck-pkg-install` (`CkPkgInstall`), driving `apt`, `dnf`, `yum`,
    `pacman`, `zypper`, `apk`, and FreeBSD `pkg` via `pkexec` +
    `ck-polkit-agent` with live non-blocking `XmScrolledText` progress output,
    candidate fallback resolution (`--pkg` / `--check`), automatic post-install
    `dtappintegrate --xdg` Application Manager refresh, and **Install & Launch**
    continuation.
  - Extend `ck-browser` to discover installed CEF `resources/` and
    `resources/locales/` under `<prefix>/lib/ck-browser` (and `CK_CEF_PATH`),
    configure `ozone-platform=x11`, `password-store=basic`, and XWayland-safe
    CEF compositing in `CkCefApp::OnBeforeCommandLineProcessing`, store profile
    cache and logs under `$XDG_CACHE_HOME/ck-core/` when launched outside a
    build tree, and add `make install-browser` plus
    `data/applications/ck-browser.desktop`.
- Add General MIDI music support with the **`ck-sound`** Sound & MIDI Control
  Panel and **`ck-midi`** Windows 95-style General MIDI player
  (`src/shared/midi/`, `src/ck-sound/`, `src/ck-midi/`, `download_soundfont.sh`,
  `assets/midi/`, `tests/ck_midi_test.c`, `docs/tools/ck-sound.md`,
  `docs/tools/ck-midi.md`, `Makefile`, `.ckgit/ci.yml`,
  `.github/workflows/build.yml`):
  - **Dual hardware & software MIDI engine (`src/shared/midi/`):** Bounds-checked
    Standard MIDI File (`SMF` Format 0/1/2) and RIFF `RMID` (`.rmi`) parser,
    automatic ALSA Sequencer (`snd_seq`) hardware MIDI port detection (`auto`
    mode streams real MIDI events and `GM System On` SysEx when hardware is
    attached, falling back to built-in `libfluidsynth` wavetable synthesis when
    disconnected), non-blocking background SoundFont/route hot-swapping that
    preserves active loop playback, controller/patch state, and held notes, and
    headless PCM render fallback when no audio device is available.
  - **`ck-sound` Sound & MIDI Control Panel:** Motif `XmNotebook` applet for
    MIDI output routing, General MIDI SoundFont (`.sf2` / `.sf3`) selection in
    a fixed, invariant list order (curated catalog slots remain in place across
    download, activation, and removal, followed by deterministically sorted
    system banks and custom paths, updated in-place via
    `XmListReplaceItemsPosUnselected`) with immediate persistence and live
    multi-window broadcast (`_CK_MIDI_CLIENT` / `_CK_MIDI_RELOAD_CONFIG`) when
    activating, downloading, importing, or removing SoundFonts or changing
    output modes, ports, Reverb, Chorus, Gain, or the `"CK Core Synth"` virtual
    MIDI port daemon, SHA-256-verified HTTPS catalog downloads (`TimGM6mb.sf2`,
    `FluidR3Mono_GM.sf3`, `MuseScore_General.sf3`, `FluidR3_GM.sf2`,
    `OPL-3_FM_128M.sf2`) with a widened, flicker-free double-buffered
    `XmStringDraw` + sunken 3D progress dialog, built-in **Test MIDI**
    progression, and master ALSA audio controls.
  - **`ck-midi` General MIDI Player:** Single-instance (`_CK_MIDI_SINGLETON`)
    player with realtime `inotify` (`XtAppAddInput`) + `_CK_MIDI_RELOAD_CONFIG`
    configuration listener across all open player windows, compact default
    layout enforced as the `WM_NORMAL_HINTS` minimum window height,
    **Show Channels** / **Hide Channels** transport toggle (`Ctrl+M`, automatic
    channel reveal on vertical window expansion, and automatic channel hide +
    snap back to compact default height whenever resized too small to render all
    16 channels), flicker-free double-buffered `XmStringDraw` + `XCopyArea`
    4-line status readout and two-layer 16-channel GM velocity/patch monitor
    with per-channel Mute/Solo toggles and idle dirty-state gating on both X11
    and Wayland, Track Info & Lyrics viewer, responsive `32×32`–`96×96` dynamic
    CDE desktop icons (`MM:SS` LED clock + equalizer bars), `--daemon` virtual
    synth port mode, CDE `-session` restore, and bundled CC0/Public-Domain demo
    `.mid` tracks.
  - **Out-of-Git SoundFont staging & install rules:** `./download_soundfont.sh`
    (`make stage-soundfont`) fetches and SHA-256-verifies `TimGM6mb.sf2` into
    `third_party/soundfonts/`, and `make install-midi-assets` installs the
    `ck-sound`/`ck-midi` symbolic icons, demo `.mid` files, XDG `.desktop`
    entries (`ck-midi.desktop`, `ck-sound.desktop`, `ck-mixer.desktop`), and
    staged SoundFont; `ck-sound --bell` renders 48 kHz prebuffered classic tone
    or General MIDI note system bells (`~/.dt/beep.conf`) for `dtstyle`,
    `dtwm-wayland`, and `dtwm`, and FluidSynth uses buffered 48 kHz PulseAudio
    output (`period-size=2048`) with clean test-stream teardown.
- Add `ck-magnifier` X11 full-screen magnifier and `CkTable` AT-SPI2 semantic
  table accessibility for **WP-20** (`src/ck-magnifier/ck-magnifier.c`,
  `src/shared/ck-table/ck_table.c`, `src/shared/table/table_widget.{h,c}`,
  `Makefile`, `ckdocs.yml`, `docs/apps.md`, `docs/tools/ck-magnifier.md`,
  `docs/tools/ck-tasks.md`):
  - Deliver `ck-magnifier` (`--daemon`, `--zoom <100..400>`, `--in`, `--out`,
    `--reset`, `--quit`, plus Motif control dialog), compositing redirected X11
    client pixmaps via `XComposite` without self-recursion, using proportional
    anchor-matched viewport panning (`src_x = rx * (sw - src_w) / sw`) with an
    empty `XFixes` `ShapeInput` region so click-through pointer coordinates
    align 1:1 with the hardware cursor, and syncing `_CK_MAGNIFIER_ZOOM` and
    `_DT_ACCESSIBILITY_STATE` with `dtwm`.
  - Register `XmAccessibleProvider` (`XmACCESSIBLE_TABLE`, row
    `XmACCESSIBLE_LIST_ITEM` children, and cell `XmACCESSIBLE_TABLE_CELL`
    children with `Table`, `Text`, `Selection`, and `Action` interfaces) in
    `ck_table.c` whenever `XmAccessibilityGetDefault` returns an active session
    bridge (`XM_ACCESSIBILITY=1`), with clean `XmAccessibilityRemove` teardown.
- Add **`ck-admin`** System Administration console and interactive power
  profiles, idle auto-suspend, and laptop lid/clamshell policy in
  **`ck-status`** (**WP-18**, `src/ck-admin/`, `src/ck-status/`,
  `data/applications/ck-admin.desktop`, `tests/ck_admin_test.c`,
  `tests/ck_status_test.c`, `Makefile`, `ckdocs.yml`, `docs/apps.md`,
  `docs/tools/ck-admin.md`, `docs/companions/ck-status.md`):
  - Add `ck-admin` (`XmTabStack` with `-session` save/restore and `--tab
    default-apps|datetime|firmware`) managing XDG Default Applications in
    `~/.config/mimeapps.list` (`[Default Applications]` and `[Added
    Associations]` for Web Browser, Mail Client, File Manager, Text Editor, PDF
    Viewer, and Image Viewer), Date/Time & NTP via `org.freedesktop.timedate1`
    (`SetTimezone`, `SetNTP`), and hardware firmware status/updates via
    `org.freedesktop.fwupd` (`DaemonVersion`, `GetDevices`, `GetReleases`,
    `RefreshMetadata`).
  - Extend `ck-status` (*Power & Battery* tab and `--daemon` service) with
    interactive **Power Saver** / **Balanced** / **Performance** switching over
    `org.freedesktop.UPower.PowerProfiles` (`net.hadess.PowerProfiles` and
    `/sys/firmware/acpi/platform_profile` fallbacks), separate **On AC** and
    **On Battery** idle auto-suspend selectors, and **Laptop Lid Close** policy
    (*Suspend on Battery / Clamshell when Docked*, *Always Suspend*, *Lock
    Screen Only*, *Do Nothing*) persisted in
    `~/.config/ck-core/power-policy.conf`—enforcing X11 idle auto-suspend
    (`XScreenSaverQueryInfo`), UPower lid clamshell vs. `login1.Manager.Suspend`
    decisions, and session-startup X11 Night Light / VRR RandR restoration
    alongside `dtwm-wayland`.
- Add the icons of the sound control panel and the MIDI player
  (`src/ck-sound/icons/ck-sound.{m,l}.pm`, `src/ck-midi/icons/ck-midi.{m,l}.pm`)
  and the generator that draws them and their CDE counterparts
  (`data/icons/generate-midi-sound-icons.py`).
- `ck-calc`: a caret in Programmer mode, and fixes found by testing every
  menu under the Motif and CDE window managers (`src/ck-calc/`,
  `tests/ck_calc_test.c`, `docs/tools/ck-calc.md`):
  - Programmer formulas are edited at a caret (`Left`, `Right`, `Home`,
    `End`, `Delete`, a click); operators, `NOT ` and `ans` move as one piece.
  - A click on a menu title keeps the menu open. The focus handler pulled
    the keyboard focus back while a menu held it, which closed the menu as
    soon as the button was released.
  - **View → Notation** and **View → Digits** take effect; their items
    could not find the application state.
  - Switching modes or showing the history gives the window its new size
    under a window manager. The window now states its base size, without
    which the Motif window managers never let it become narrower than it
    first was, and it measures its display and keys reliably.
- Make `ck-calc` formulas editable and its display mathematical
  (`src/ck-calc/`, `tests/ck_calc_test.c`, `docs/tools/ck-calc.md`):
  - The display is drawn by the calculator itself (`ui/display_canvas.c`):
    both lines in the notation of the keys (×, ÷, −, π, √, raised
    exponents), a caret, and scrolling of long formulas.
  - Scientific formulas are edited at a cursor (`Left`, `Right`, `Home`,
    `End`, `Delete`, a click), and function names, constants and stored
    values can be typed. `Escape` clears; `A` and `C` clear in Basic mode
    only.
  - Memory keys in Basic mode, in a row of their own.
  - **Constants** menu: store the displayed value under a name, use it in
    formulas like `pi`, kept across sessions in `ck-calc.constants`.
- Extend `ck-calc` into a workstation calculator (`src/ck-calc/`,
  `tests/ck_calc_test.c`, `tests/ck_calc_dd_test.c`, `docs/tools/ck-calc.md`,
  `Makefile`):
  - Numbers are double-doubles of about 31 digits (`logic/ddnum.c`), so the
    digits shown are all correct and decimal arithmetic comes out as typed;
    the library is checked against 203 reference values computed to 40
    digits. A result stays behind the display at full precision, and a
    formula refers to the previous result as `ans`.
  - **View → Notation / Digits**: General, Fixed, Scientific or Engineering
    with 0 to 25 digits.
  - **Programmer mode**: words of 8, 16, 32 or 64 bits, signed or unsigned,
    in base 16, 10, 8 or 2; `AND` `OR` `XOR` `NOT` `NAND` `NOR` `XNOR`,
    shifts and rotates; the value in three bases at once and a clickable
    bit field.
  - **History tape** (`Ctrl+H`): every completed calculation, click to reuse
    the result, copy as text.
  - The window is resizable; the keypad is a grid that scales with it.
  - Copy and paste work in every mode, and no longer disturb the value on
    the display while `COPIED` / `PASTED` is shown.
- Give the `ck-calc` keys mathematical faces (`src/ck-calc/ui/key_face.c`,
  `src/ck-calc/ui/keypad_layout.c`, `docs/tools/ck-calc.md`, `Makefile`):
  - The CDE interface font is a Latin-1 bitmap font without a radical, pi, a
    true minus or raised letters, so faces such as x², ʸ√x, log₁₀, π and
    sin⁻¹ are composed at run time from that font, its next smaller size and
    the Adobe Symbol font, with the radical and its bar drawn as lines.
    Without those fonts the keys keep their text names.
  - The function keys really use a smaller size now: the old code asked the
    server for a size by name and got the same bitmap font rescaled.
- Rework the `ck-calc` window (`src/ck-calc/`, `docs/tools/ck-calc.md`):
  - The display is a sunken field with two lines: the value below, and above
    it the pending Basic-mode operation (`200 *`) or the evaluated formula
    (`2+3 =`), with an `M` indicator while memory holds a value. The separate
    row of angle units is gone; the angle key is labeled with the active unit.
  - `2nd` is a one-shot latch shown as a pressed key in its select color; it
    no longer follows the Shift key, which left it stuck after typing `+`.
  - Menus are **File**, **Edit** (Copy `Ctrl+C`, Paste `Ctrl+V`), **View**,
    **Help**; the backspace key is labeled `Bksp`; the number pad stands a
    little apart from the function keys; the display field lines up with
    the keys.
- Fix `ck-calc` correctness defects in both modes (`src/ck-calc/`,
  `tests/ck_calc_test.c`, `docs/tools/ck-calc.md`, `Makefile`):
  - Basic mode keeps the digits as typed, so `1.05` no longer turns into
    `15`; `+/-` updates the display; `%` only takes a percentage of the
    first operand after `+` or `-`.
  - The formula evaluator gives powers precedence over the sign (`-2^2` is
    `-4`), accepts implied products (`2pi`, `3(4+1)`), a postfix `%`, and
    factorials up to `170!`; hyperbolic functions no longer depend on the
    angle unit; `sin(pi)` and its relatives are exactly zero. Numbers use an
    upper-case `E` for the exponent, so `e` is always the constant.
  - Scientific keys: `pi` and `e` enter the constant by name, `1/x` and
    `+/-` apply to the whole formula, `2nd` no longer relabels `m-`/`mr` or
    turns the root keys into `asin`/`acos`, the top key row is created once,
    and labels are short enough to fit their buttons.
  - Number conversion is independent of the locale's decimal character,
    copy takes a formula's value, `Rand` is seeded, and `(`, `)`, `^`, `!`
    and `Escape` work from the keyboard.
  - `make check` runs the new headless `ck-calc-test`.
- Ship and integrate the 25-icon CDE 16-color toolbar icon set across
  `16x16`, `24x24`, `32x32`, and `48x48` (`data/icons/toolbar/`,
  `data/icons/toolbar/scalable/generate-toolbar-icons.py`,
  `src/shared/toolbar_icons.c`, `src/ck-pdf/ck-pdf.c`, `Makefile`,
  `docs/build.md`):
  - Preserve hard pixel edges (`CAIRO_FILTER_NEAREST` for integer scales),
    embed out-of-tree `CK_TOOLBAR_ICON_BUILD_SRC_DIR` lookup alongside
    `make install-toolbar-icons` / `make uninstall-toolbar-icons`
    (`$(DESTDIR)$(PREFIX)/share/ck-core/icons/toolbar/<size>/`), and compact
    toolbar button margins and `ck-pdf` search/page fields so all 11 PDF
    toolbar icons (including yellow `find-previous` / `find-next` triangles)
    fit cleanly on a single row.
- Add DPI-aware RGBA toolbar icon loading (`src/shared/toolbar_icons.{h,c}`,
  `data/icons/toolbar/{16x16,24x24,32x32,48x48}/`), resizable `XmPaned`
  outline sidebar in **`ck-pdf`**, and scrolled tab-overflow menus
  (`XmNtabOverflowMenu`) in **`ck-tasks`** and **`ck-browser`**:
  - `ck_toolbar_apply_icon()` looks up `<size>/<icon-name>.png` across
    `$CK_TOOLBAR_ICON_DIR`, `data/icons/toolbar`,
    `/usr/{local/,}share/ck-core/icons/toolbar`, and
    `/usr/dt/appconfig/icons/C/toolbar`, alpha-compositing icons onto each
    button's active CDE Motif `XmNbackground` and `XmNarmColor` surfaces and
    preserving text labels whenever an icon asset is not yet installed. Wired
    across all toolbar buttons in `ck-view`, `ck-pdf`, and `ck-browser`.
  - Replace the fixed-width `Contents` outline attachment in `ck-pdf` with a
    horizontal `xmPanedWidgetClass` split (`110..650 px` draggable sash,
    `SET_OUTLINE_WIDTH` IPC, and `outline_width` persisted across CDE
    `-session` save/restore).
  - Configure `XmTabStack` in `ck-tasks` and `ck-browser` with
    `XmNtabMode = XmTABS_SCROLLED`, `XmNtabArrowPlacement = XmTAB_ARROWS_ON_RIGHT`,
    `XmNtabOverflowMenu = True`, and `XmNuniformTabSize = False` so narrow
    windows expose scroll arrows (`<` `>`) plus a drop-down tab list (`▾`)
    instead of clipping tab titles.
- Add **`ck-view`** (`src/ck-view/`, `tests/ck_view_test.c`,
  `data/applications/ck-view.desktop`, `docs/tools/ck-view.md`), a lightweight
  native CK Core Motif ABI 9 image viewer (`gdk-pixbuf-2.0`, `librsvg-2.0`,
  `libwebp`, `cairo`) supporting `PNG`, `JPEG` (with EXIF orientation), `WebP`,
  `SVG`/`SVGZ`, `XPM`, `TIFF`, `BMP`, `GIF`, and `ICO` with fit/1:1/wheel zoom,
  panning, case-insensitive folder Next/Previous navigation, checkerboard alpha
  preview, lossless 90-degree CW/CCW rotation, interactive rubber-band crop,
  `Save` / `Save As...`, `image/png` clipboard copy, **Set as Workspace
  Backdrop** (`~/.dt/backdrops/CkViewBackdrop.pm` + `DtWsmChangeBackdrop`), and
  CDE `-session` save/restore (WP-19).
- Add **`ck-pdf`** (`src/ck-pdf/`, `tests/ck_pdf_test.c`,
  `data/applications/ck-pdf.desktop`, `docs/tools/ck-pdf.md`), a native CK Core
  Motif ABI 9 PDF viewer (`poppler-glib` + `cairo`) featuring crisp fit-width /
  fit-page / custom zoom rendering, a collapsible `XmPanedWindow` **Document
  Outline** sidebar (`PopplerIndexIter`), toolbar page jump, `Ctrl+F`
  full-document search with yellow match highlights and wrap-around navigation,
  glyph-accurate rectangular text selection + clipboard copy (`XmClipboard`,
  X11 `CLIPBOARD`, Wayland `wl-copy`), CUPS queue printing (`lpstat -p` / `lp`),
  and CDE `-session` save/restore (WP-19).
- Upgrade **`ck-tasks`** (`src/ck-tasks/`, `src/shared/ck-table/`,
  `tests/ck_tasks_test.c`, `docs/tools/ck-tasks.md`) into an actionable system
  monitor (WP-19):
  - Add virtual-row click selection and highlighting to `CkTable`
    (`CK_TABLE_MODE_VIRTUAL`), a `Nice` column, **End Process** (`SIGTERM`),
    **Force Kill...** (`SIGKILL` Motif confirmation modal), and **Priority...**
    (`-20..+19` via `setpriority` with `pkexec renice` fallback).
  - Replace the static **Performance** history placeholder with a live 120-sample
    Cairo Xlib oscilloscope (`perfHistoryCanvas`) supporting **Overall chart**
    (CPU% + RAM%) and **Divided per-core chart** (`CPU 0..N-1`, toggled via
    radio buttons or double-click).
  - Replace the static **Networking** preview with live `/proc/net/dev` +
    `/sys/class/net` + `getifaddrs()` RX/TX rate meters and a rolling Cairo
    RX/TX throughput graph.
  - Wire **Services** **Start**, **Stop**, and **Restart** buttons to D-Bus
    `org.freedesktop.systemd1.Manager` (`StartUnit`, `StopUnit`, `RestartUnit`
    with `DBUS_HEADER_FLAG_ALLOW_INTERACTIVE_AUTHORIZATION` and live `ListUnits`
    active/sub-state inspection).
- Upgrade **`ck-mixer`** (`src/ck-mixer/ck-mixer.c`,
  `src/ck-mixer/ck-mixer-pulse.c`, `src/ck-mixer/ck-mixer-pulse.h`,
  `tests/ck_mixer_pulse_test.c`, `docs/tools/ck-mixer.md`) with a full
  PipeWire / PulseAudio (`libpulse`) routing and metering backend alongside its
  classic ALSA (`libasound`) hardware mixer (WP-15):
  - Add segmented views for **Outputs** (default output sink selection, volume,
    mute, port switching), **Input / Mic** (default microphone selection, gain,
    mute, port switching, and a real-time 25-segment green/amber/red LED peak
    level meter driven by `PA_STREAM_PEAK_DETECT`), **Applications** (per-stream
    playback `sink-input` and capture `source-output` volume, mute, and live
    device routing), **Card Profiles** (Bluetooth `a2dp-sink` vs.
    `headset-head-unit` HSP/HFP, HDMI, Pro Audio, and Off profile switching),
    and **ALSA Hardware** (`--tab outputs|inputs|apps|profiles|alsa`,
    `--dump-json`).
  - Synchronize `pa_threaded_mainloop` subscriptions (`SINK`, `SOURCE`,
    `SINK_INPUT`, `SOURCE_OUTPUT`, `CARD`, `SERVER`) into the Motif `XtAppAddInput`
    event loop via a coalesced non-blocking wakeup pipe, add **View → Allow
    Over-Amplification (150%)** and **Show Monitor Input Sources**, and start
    cleanly even when zero hardware ALSA cards are present (`CK_MIXER_NO_ALSA=1`).
- Extend **`ck-status`** (`src/ck-status/ck-status.c`,
  `src/ck-status/ck-status-hw.c`, `src/ck-status/ck-status-dbus.c`,
  `src/ck-status/ck-status.h`, `tests/ck_status_test.c`,
  `docs/companions/ck-status.md`) with native Motif Wi-Fi & VPN onboarding,
  `NetworkManager` `SecretAgent`, built-in `BlueZ` pairing agent, quick audio
  routing summary, and `MPRIS` media transport controls (WP-15):
  - Add inline Motif **Connect to Wi-Fi Network** onboarding dialogs for
    WPA2/WPA3-PSK (`wpa-psk` / `sae`), WPA-Enterprise `802.1X` (`PEAP`/`TTLS`,
    `MSCHAPv2`/`PAP`, identity, anonymous identity, system CA toggle or custom CA
    certificate URI, and password), Open networks, and **Hidden Wi-Fi...** via
    `org.freedesktop.NetworkManager.AddAndActivateConnection`, plus saved
    Wi-Fi and **VPN / WireGuard** profile listing and Connect/Disconnect.
  - Export `/org/freedesktop/NetworkManager/SecretAgent`
    (`org.freedesktop.NetworkManager.SecretAgent`, registered with
    `AgentManager.Register`) to prompt asynchronously for saved Wi-Fi and VPN
    (`a{ss}`) credentials in a native Motif dialog without blocking the UI loop.
  - Export `/org/ckcore/bluez/agent` (`org.bluez.Agent1`, registered as
    `KeyboardDisplay` default agent) with non-blocking Motif numeric-comparison
    (`RequestConfirmation`), PIN/passkey entry (`RequestPinCode` /
    `RequestPasskey`), display code, and service authorization modals alongside
    **Scan Devices** (`StartDiscovery` / `StopDiscovery`), **Pair**, **Trust /
    Untrust**, and **Forget** (`RemoveDevice`).
  - Surface PipeWire/PulseAudio default output & microphone levels and
    `org.mpris.MediaPlayer2.Player` track metadata with **Prev**, **Play /
    Pause**, **Next**, and **Audio & Mic Mixer...** controls on the *Overview*
    tab.
- Add `libpulse-dev` (`-lpulse`) to `Makefile`, `.github/workflows/build.yml`,
  and `docs/build.md`, and add `tests/ck_mixer_pulse_test.c` to `make check`.

## 2026-11-18

- Add **`ck-polkit-agent`**, a native CK Core Motif ABI 9 PolicyKit
  authentication agent (`src/ck-polkit-agent/`,
  `tests/ck_polkit_agent_test.c`, `docs/tools/ck-polkit-agent.md`) implementing
  `org.freedesktop.PolicyKit1.AuthenticationAgent` (`BeginAuthentication`,
  `CancelAuthentication`) over Polkit 124+ `/run/polkit/agent-helper.socket`
  (`polkit-agent-helper-1 --socket-activated`) with classic pipe-spawned helper
  fallback, `PR_SET_DUMPABLE=0` process hardening, volatile secret wiping, and
  CDE padlock modal dialogs for both Wayland and X11 sessions (WP-14).
- Extend **`ck-grab`** (`src/ck-grab/ck-grab.c`, `src/ck-grab/ck-grab-wayland.c`,
  `docs/tools/ck-grab.md`) with interactive **Region (Drag Rectangle)** capture
  (`--region` / `-r`, `--crop X,Y,WxH`; `zwlr_layer_shell_v1` `LAYER_OVERLAY`
  crosshair selector on Wayland and `XGrabPointer` rubber-band crosshair on X11)
  and direct **Copy to Clipboard** (`--clipboard` / `-c` and `--paste-png`,
  publishing `image/png` via `zwlr_data_control_manager_v1` / `wl_data_device`
  on Wayland and `CLIPBOARD` with ICCCM `INCR` support on X11) (WP-14).
- Add **`ck-launch`**, a `Super` / `Alt+F2` keyboard-driven Motif quick-launcher
  (`src/ck-launch/`, `tests/ck_launch_test.c`, `docs/tools/ck-launch.md`) with
  instant fuzzy search across XDG `.desktop` applications (`XDG_DATA_HOME` /
  `XDG_DATA_DIRS` override precedence, Flatpak/Snap directories, `Terminal=true`
  `dtterm` wrapping), open windows (`zwlr_foreign_toplevel_manager_v1` on
  Wayland and `_NET_CLIENT_LIST` / `_NET_ACTIVE_WINDOW` on X11/XLibre), CDE
  settings/actions, Software Center discovery, and inline calculator
  expressions (`=`, `+`, `-`, `*`, `/`, `%`, `^`, `sqrt`, trig/log, hex) (WP-12).
- Add pending package & security update reporting (`CK_STATUS_UPDATES_FILE` /
  `/var/lib/update-notifier/updates-available`) and *Software & Security
  Updates...* / *Quick Launch* actions to `ck-status` (`Overview` tab).

## 2026-11-18

- Include CK-Core CDE copyright, GitHub repository URL
  (`https://github.com/cklukas/ck-core-cde`), and runtime `DtVersion` on the
  *CDE* tab of shared About dialogs (`src/shared/about_dialog.c`,
  `src/ck-about/ck-about.c`).
- Redesign `ck-status` Front Panel gauge (`74×54`) and *Power & Battery* views
  for desktop AC workstations and AA-proportioned laptop batteries
  (`src/ck-status/ck-status.c`, `src/ck-status/ck-status-hw.c`,
  `src/ck-status/ck-status.h`, `src/ck-status/ck-ac-plug-icons.h`,
  `docs/companions/ck-status.md`):
  - Expand `--gauge` / `--pin-gauge` (`CLIENT_GEOMETRY`) from `54×48` to `74×54`
    and omit the redundant outer bevel frame in `--gauge` mode so the three
    recessed instrument wells sit cleanly inside the Front Panel slot.
  - Poll `/proc/stat` CPU activity percentage and `/proc/loadavg` (`1m`, `5m`,
    `15m`) alongside CPU core count, and clip header strip cards so summary
    labels never overflow card borders.
  - Omit battery bars completely on desktop workstations without a battery
    (`!battery.present`), displaying a period-correct 3D CDE AC mains power plug
    icon alongside live CPU activity and system load in both `--gauge` and the
    *Power & Battery* tab.
  - When a battery is present, render a compact AA-proportioned 4-cell battery
    with positive terminal nub on the left and show the AC mains plug icon (when
    charging/AC online), percentage, watt draw, and CPU/load metrics on the
    right.

## 2026-11-17

- Map left-clicks on the Bluetooth half of the top-right `ck-status --gauge`
  quadrant (`src/ck-status/ck-status.c`) directly to `ck-status --tab bluetooth`
  so all four visual regions of the Front Panel status gauge (Wi-Fi/Network,
  Bluetooth, Notifications/Tray, and Power/Battery) open their matching tabs.
- Fix `ck-calc` window height calculation (`src/ck-calc/ck-calc.c`,
  `src/ck-calc/app_state.h`, `src/ck-calc/ui/window_metrics.c`) so Basic and
  Scientific modes size the shell directly to the live menubar, display, optional
  angle bar, and 5-row keypad metrics with symmetric `12 px` outer margins
  instead of falling back to a fixed `360 px` height when `mainForm` had
  `XmRESIZE_NONE`.
- Add `ck-status` (`src/ck-status/`, `docs/companions/ck-status.md`,
  `tests/ck_status_test.c`) on the `x11_wayland` branch: a native CK Core Motif
  ABI 9 workstation and laptop status console, FreeDesktop
  `org.freedesktop.Notifications` banner/history server (with
  `$HOME/.dt/notifications.unread` Front Panel Switch lamp sync and *Do Not
  Disturb*), `org.kde`/`org.freedesktop.StatusNotifierWatcher` background system
  tray host, Power/Battery fuel gauge, NetworkManager + `/sys/class/net` Wi-Fi
  controls, BlueZ Bluetooth controls, responsive `48×48`/`96×96` dynamic window
  icons, and a `54×48` interactive Front Panel `TYPE client` gauge
  (`ck-status --gauge`).
- Add a native Wayland `zwlr_screencopy_manager_v1` capture backend and direct
  `--capture <file>` CLI options (`--window`, `--full-screen`, `--no-frame`,
  `--no-cursor`, `--delay`, `--format png|xpm`) to `ck-grab` so full-screen and
  active-window screenshots capture both native Wayland windows (including
  `dtwm-wayland`'s server-side CDE bevel frames via `_DT_ACTIVE_WINDOW_BOX`) and
  XWayland windows, while preserving the existing X11 `XGetImage` + `XFixes`
  path when `WAYLAND_DISPLAY` is unset.
- Update GitHub Actions workflows (`build.yml`, `pages.yml`) to Node 24
  `actions/checkout@v7` and `actions/upload-artifact@v7`.
- Document `rpi4` `ck-ci-runnerd` sandbox invariants and local `ckgit ci`
  lint/monitoring commands in `docs/ci.md`.

## 2026-11-16

- Add dedicated reference documentation pages for all 14 applications
  (`ck-about`, `ck-calc`, `ck-character-map`, `ck-grab`, `ck-mixer`,
  `ck-tasks`, `ck-clock`, `ck-load`, `ck-eyes`, `ck-coins`, `ck-browser`,
  `ck-mines`, `ck-nibbles` and `ck-plasma-1`) covering command-line options,
  keyboard shortcuts, UI modes, CDE session persistence, XDG configuration
  files, and current limitations.
- Add a shared architecture and persistence guide (`docs/architecture.md`)
  documenting `src/shared/` modules, `dtsession` integration, and the suite's
  `~/.config/ck-core/` and `~/.cache/ck-coins/` file layout.
- Upgrade documentation builds and publication to `ckdocs v0.11.0`: install the
  SHA-256-verified `ckdocs_0.11.0_amd64.deb` release package on GitHub Pages
  and pin the `ck-git-hosting` `v0.11.0` sister revision on `rpi4`.
- Support `v*` release tag runs and target the `primary` server runner in
  `.ckgit/ci.yml`, and link GitHub Releases and `CHANGES.md` from the
  documentation site header.
- Avoid checkout-timestamp races on the committed `src/ck-grab/ck-grab-camera.pm`
  XPM asset during read-only or CI builds (`make regen-grab-icon` regenerates it
  explicitly when `camera.png` changes).
- Align `scripts/build-native.sh` and GitHub/rpi4 CI with the current C23
  CK Core Motif and CK Core CDE stack (`gcc-14` / `g++-14`, isolated
  `en_US.UTF-8` `LOCPATH`, `rpcbind` / `rpcinfo` for ToolTalk `ttsession`
  checks, `dtksh` preflight, `--disable-docs` for the staged CDE dependency
  build, `make check` unit test execution, and host kernel provenance in
  `receipt.txt`).

## 2026-11-02

- Interlink the CK Core Apps, CDE, Motif and ck-core-fs-lib documentation sites
  through their site selectors and front-page project panels.
- Put related CK Core documentation links in the left-side site selector
  rather than the right-side header links.
- Make Clock query dtwm's advertised icon geometry and render responsive,
  readable layouts at both normal 48×48 and increased 96×96 sizes, including
  a compact pixel-digital time band and side-by-side small-date composition.
- Make System Load, Plasma and Browser follow the same dtwm icon-size contract
  instead of publishing fixed 96×96 pixmaps that are cropped at normal size.
- Build the Browser and CEF wrapper as C++20, as required by current CEF
  distributions.
- Build the Browser bookmarks menu once after widget realization and CEF
  initialization, avoiding stale child destruction during startup.
- Add uConsole comparison screenshots of dynamic application icons at both
  normal/increased pairs: 32×32 / 64×64 and 48×48 / 96×96.
- Use a two-row BTC/USD layout at 32×32 so currency and price never overlap.
- Keep the System Load icon label stable at narrow sizes: once the `CPU` prefix
  no longer fits in the actual Motif label font, use percentage-only labels
  until the icon geometry changes.
- Require CK Core Motif ABI 9 at build and runtime, with separate Motif and CDE
  prefixes and a preflight that rejects mismatched headers or libraries.
- Add GitHub and rpi4 CI that build the latest CK Core Motif, CK Core CDE and
  native application suite as one verified cohort.
- Add a ckdocs application catalogue, dynamic-icon reference, build guide and
  CI documentation, with GitHub Pages and rpi4 publication configuration.
- Document all implemented dynamic icons: Clock, System Load, Eyes, Browser,
  Coins and the Plasma demo.
- Cross-link CK Core Apps, CK Core CDE and CK Core Motif from the documentation
  header and front-page project panels.
- Build GitHub Pages and rpi4 documentation with ckdocs v0.10.1.
- Publish rpi4 documentation before starting the longer native stack build.
- Stage CDE under fakeroot so ownership-setting install hooks work in unprivileged
  GitHub and rpi4 CI jobs.
- Preflight the ALSA and LMDB development packages on rpi4 CI runners before
  starting the expensive native dependency build.
