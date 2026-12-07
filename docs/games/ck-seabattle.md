---
title: Sea Battle (ck-seabattle)
sidebar_label: Sea Battle
description: The classic fleet guessing game on two 10 × 10 grids, against the computer at three levels, against another player on the local network, or as a computer-versus-computer demo, with vector ships and animated water.
---

# Sea Battle (`ck-seabattle`)

`ck-seabattle` (window title **Sea Battle**, German **Schiffe versenken**) is the pen-and-paper game also known as Battleships: each side hides five ships on a 10 × 10 grid and the players take turns firing at coordinates until one fleet is sunk. The window shows your own sea in perspective at the bottom and, upright behind it, the target board on which your shots at the enemy are pegged.

![Sea Battle during a game in a CK Core CDE session](../images/ck-seabattle-1.png)

## Rules

| Ship | Cells |
| --- | --- |
| Carrier | 5 |
| Battleship | 4 |
| Cruiser | 3 |
| Submarine | 3 |
| Destroyer | 2 |

- Ships lie horizontally or vertically, never diagonally, and never overlap.
- A shot is a **miss**, a **hit**, or sinks the ship once all its cells are hit; the message line names the coordinate and the result ("B7: hit", "You sank the Cruiser").
- The side that first sinks all five enemy ships wins. You fire first against the computer.
- **Options → Salvo**: each turn has as many shots as the side still has ships afloat.
- **Options → Ships May Touch**: on by default (the classic rule); switched off, ships need a free cell between them, also diagonally.

## Playing

**Placing ships.** Drag the ships from beside the sea onto it. A right or middle click, the mouse wheel or `R` turns the ship under the pointer; a position that is not allowed is marked red. **Random Placement** places the whole fleet, **Clear** takes it off again, and **Start Battle** becomes available once all five ships are placed.

**Firing.** Click a cell of the target board, or move the yellow aiming frame with the arrow keys and fire with `Space` or `Return`. A white peg marks a miss, a red peg a hit; a sunk enemy ship is drawn on the board. On your own sea, enemy misses leave rings in the water, hits show the struck cell framed in red with a burning hole and smoke, and a sunk ship is drawn as a wreck. The strips next to **Enemy Waters** and **Your Fleet** show which ships of each side are still afloat.

| Menu entry | Key | Action |
| --- | --- | --- |
| **Game → New Game against the Computer** | `F2` | Start a new game with ship placement |
| **Game → Demo: Computer against Computer** | `F3` | Two computer players play game after game |
| **Game → Host a Network Game** | `F5` | Offer a game to another player on the network |
| **Game → Join a Network Game...** | `F6` | Find and join an offered game |
| **Game → Random Placement** | `Ctrl+R` | Place the fleet at random |
| **Game → Start Battle** | `Ctrl+B` | End the placement and begin |
| **Game → Statistics...** | | Games played and won per level |
| **Game → Exit** | `Ctrl+Q` | Close the game |
| **Options → Computer** | | **Easy**, **Medium** or **Hard** |
| **Options → Salvo**, **Ships May Touch** | | Rule variants; they apply from the next game |
| **Options → Animated Water and Effects** | | Switch the animation off or on |
| **Options → Player Name...** | | The name shown to the other player |
| **Help → How to Play** | `F1` | The rules in English or German |

## The computer opponent

| Level | Method | Average shots to sink a fleet |
| --- | --- | --- |
| Easy | Fires at random cells it has not tried. | about 96 |
| Medium | Searches in a checkerboard pattern and, after a hit, tries the neighbouring cells until the ship is sunk. | about 52 |
| Hard | Counts for every cell how many positions of the remaining ships would still fit all hits and misses, and fires at the most likely one. | about 45 |

The computer only knows what a player would know: its own shots and the answers to them.

## Playing over the network

Two players on the same local network can play against each other.

![The Join dialog listing a game found on the network](../images/ck-seabattle-2.png)

1. One player chooses **Game → Host a Network Game**. The message line shows the port the game waits on (24247, or one of the next nine if it is taken). Ships can be placed while waiting.
2. The other player chooses **Game → Join a Network Game...**. The dialog lists the games it finds on the local network and asks again every 1.5 seconds; **Search Again** empties the list and starts over. Pick a game and press **Join**, or type the host's name or address, optionally with `:port` (an IPv6 address with a port is written `[address]:port`).
3. Both place their ships and press **Start Battle**; the fleet is then fixed. The battle begins when both are ready. The host fires first in the first battle, the guest in the next, and so on.
4. After a battle both fleets are shown. **New Game** asks the other player for a rematch; any entry of the **Game** menu leaves the network game.

The host's **Salvo** and **Ships May Touch** settings apply to both players. Network games do not count in the statistics.

Finding games works by a broadcast question on UDP port 24247 that waiting hosts answer; it reaches the machines of the local network segment (and other instances on the same machine). Where broadcasts are blocked, type the address. The game itself runs over one TCP connection, IPv4 or IPv6; a firewall on the host must allow the game's TCP port and, for the search, UDP port 24247. The connection is neither encrypted nor authenticated and is meant for a trusted local network.

Each program keeps its own fleet secret and only answers the shots it receives. Every message from the other side is checked (turn order, coordinates, possible answers); a program that breaks the rules of the conversation is disconnected. When the fleets are shown at the end, the game compares the other fleet with the answers it was given and warns if they do not match.

`ck-seabattle --host` offers a game right away and `ck-seabattle --join ADDRESS[:PORT]` joins one.

## Graphics and display scale

Ships, board, pegs and effects are vector graphics drawn with Cairo at the exact pixel size, following `XmGetWidgetScale` (100 %–200 % and steps in between, also when the scale changes while the game runs). The picture is presented with `XPutImage`, so it works on X11 and in the Wayland session. Only the sea shows water; the rest of the window uses the background and text colours of the desktop palette.

The water moves slowly and repeats after 60 seconds. Between events only the sea is repainted, about twelve times per second, and the animation stops while the window is minimized or fully covered.

## Configuration

Settings and statistics are stored in `~/.config/ck-core/ck-seabattle.conf`:

| Key | Meaning |
| --- | --- |
| `level` | Computer level (`0` easy, `1` medium, `2` hard) |
| `salvo`, `touch`, `animate` | The three option toggles (`0` or `1`) |
| `name` | Player name in network games (default: the login name) |
| `played_<level>`, `won_<level>` | Games started and won against each level (`easy`, `medium`, `hard`) |

| Environment variable | Effect |
| --- | --- |
| `CK_SEABATTLE_SCALE` | Float replacing the automatic display scale. |
| `CK_SEABATTLE_LANG` | `de` or `en`, replacing the locale-derived language. |
| `CK_SEABATTLE_SEED` | Number that makes placements and computer shots repeatable. |
| `CK_SEABATTLE_NAME` | Player name for this run, replacing the stored one. |
| `CK_SEABATTLE_PROFILE` | When set, prints paint and present times per frame to standard error. |

```sh
ck-seabattle [--demo] [--demo-shots N] [--host | --join ADDRESS[:PORT]] [--dump-frame FILE.png] [Xt options...]
```

`--demo` starts the computer-against-computer demo, `--demo-shots N` plays `N` shots before the first frame, and `--dump-frame FILE.png` writes the first painted frame to a PNG file and exits.

## Source layout

| Path | Content |
| --- | --- |
| `src/games/ck-seabattle/core` | Boards, rules, match flow and the computer players; no X11 or Motif, tested by `ck-seabattle-core-test` |
| `src/games/ck-seabattle/ui/sea_render.*`, `board_view.*` | Cairo drawing, layout and hit testing; tested by `ck-seabattle-render-test` |
| `src/games/ck-seabattle/net` | Network play without X11: `protocol` (the messages and their validation), `session` (which message is allowed when, and what it does to the match), `peer` (non-blocking TCP), `discovery` (the UDP search); tested by `ck-seabattle-net-test` |
| `src/games/ck-seabattle/ui/main.cpp` | Motif window, menus, dialogs, input and timers; sockets are watched with `XtAppAddInput` |
| `src/games/ck-seabattle/tools/make_icons.cpp` | Generator for `ck-seabattle.{l,m}.pm` (`make regen-seabattle-icons`) |
