---
title: Network play for games
sidebar_label: Network play
description: The shared library behind "Host Network Game" and "Join Network Game" — one way to open, find and join a game for all CK Core games.
---

# Network play for games

Games in `ck-core-apps` that can be played by several people use one shared library, `src/shared/net/`, so that opening, finding and joining a game works and looks the same in every game. One player **hosts**; the others **join** over the local network. Network play is always optional: a game starts as a local game and stays one until one of the menu entries is used.

Games using it: [Sea Battle](games/ck-seabattle.md#network-play), and Cards (`ck-cards`), which has moved to its own repository and carries a copy of this library.

## For players

| Menu entry | What it does |
| --- | --- |
| **Game > Host Network Game...** | Asks for your name and opens the running game for others. The message line shows the address and port. |
| **Game > Join Network Game...** | Lists the games of this kind found on the local network and joins the selected one. A host can also be typed by hand: `192.168.1.20`, `host.example:24250` or `[fe80::1]:24248`. |
| **Game > Leave Network Game** | Leaves the game, or closes it when you are the host. |

- The list in the join dialog is searched again every two seconds; **Search Again** empties it first. Each line shows the host's name, a short description supplied by the game and the address.
- The player name is asked once and kept for all games in `$XDG_CONFIG_HOME/ck-core/net.conf` (default `~/.config/ck-core/net.conf`, key `player_name`). Without a saved name the login name is proposed. Names are limited to 24 bytes; control characters are removed.
- The games talk directly to each other on the local network. Nothing is sent to a server, and there is no encryption or password: host only on a network you trust. A firewall on the host must allow the game's TCP port and UDP port 24247.
- Discovery uses IPv4 broadcast and therefore finds hosts in the same network segment only. A host elsewhere (another segment, IPv6 only) is reached by typing its address.

| Variable | Effect |
| --- | --- |
| `CK_NET_NAME` | Player name for this process, instead of the saved one (two instances on one machine). While it is set, the saved name is not changed. |

## Ports and discovery

| Port | Use |
| --- | --- |
| UDP 24247 | Discovery, shared by all games (`CK_NET_BEACON_PORT`). Several hosts on one machine can answer at the same time. |
| TCP 24247 | Sea Battle (`ck-seabattle`), default. |
| TCP 24248 | Cards (`ck-cards`, in its own repository), default. |

A host listens on its default TCP port or, when that is taken, on one of the next twenty. A joining game broadcasts

```text
CKNET? 1 <app>
```

on UDP 24247 to every broadcast address and to the machine itself, and every host of that `<app>` answers

```text
CKNET! 1 <app> <tcp-port> <name> <info>
```

`<app>` is the program name (`ck-cards`), so a game lists only its own kind. `<name>` and `<info>` are percent-encoded. Answers that do not parse are ignored; at most 32 hosts are listed; a host on the same machine, which answers through the loopback and the network address, is listed once.

## For developers

The library has two parts. Both are plain C and usable from C and C++.

| File | Content |
| --- | --- |
| `src/shared/net/ck_net.h`, `ck_net.c` | Transport without X11: `CkNetConn` (non-blocking TCP, one UTF-8 message per `\n`-terminated line, maximum line length chosen by the game), `CkNetListener` (IPv6 and IPv4, next free port), `CkNetBeacon` and `CkNetFinder` (discovery), percent-encoding, address parsing, name cleaning. |
| `src/shared/net/ck_net_ui.h`, `ck_net_ui.c` | Motif side: the wording of the menu entries (`ck_net_ui_label`), the shared player name, `ck_net_ui_host_dialog`, `ck_net_ui_join_dialog`, `CkNetHost` (listener and beacon served by `XtAppAddInput`) and `CkNetLink` (a connection served by `XtAppAddInput`, with a connect timeout of eight seconds). |
| `tests/ck_net_test.c` | Loopback tests of the transport with `poll()`: framing, long lines, oversize lines, refused connections, busy ports, discovery, text helpers. Built as `ck-net-test` and run by `make check`. |

Nothing blocks and there are no threads. A connection is started with `ck_net_connect()` and is *in progress* when the call returns; `CkNetLink` finishes it from the Xt loop (also when the first line of the host arrives before the socket is reported writable). Sockets are close-on-exec, never raise `SIGPIPE` and use `TCP_NODELAY`.

The messages of a game are the game's own business. By convention the first line of a guest is `HELLO <protocol-version> <percent-encoded name>`, so a host can turn away an incompatible version. A game must treat every line as untrusted input: check ranges, lengths and the state of the game before acting on it.

Makefile variables: `CK_NET_SRCS` (transport), `CK_NET_UI_SRCS` (Motif part) and `CK_NET_HDRS`.

A typical host:

```c
static void joined(CkNetHost *host, CkNetConn *conn, void *data)
{
    CkNetLink *link = ck_net_link_new(app_context, conn, on_line, on_closed, data);
    /* wait for HELLO in on_line, then send the game state */
}

static void host_ok(const char *name, void *data)
{
    char err[160];
    host = ck_net_host_open(app_context, "ck-mygame", 24260, name, "2 of 4 seats free",
                            4096, joined, data, err, sizeof err);
}

ck_net_ui_host_dialog(top, NULL, host_ok, NULL);
```

A typical guest:

```c
static void join_ok(const char *address, const char *name, void *data)
{
    char err[160];
    CkNetConn *conn = ck_net_connect(address, 24260, 4096, err, sizeof err);
    if (conn) link = ck_net_link_new(app_context, conn, on_line, on_closed, data);
    /* ck_net_link_send(link, "HELLO 1 ...") may be called at once; it is sent when connected */
}

ck_net_ui_join_dialog(top, "ck-mygame", join_ok, NULL);
```

When a new game gets a default TCP port, add it to the table above and to `app_default_port()` in `ck_net_ui.c` (the port assumed when an address is typed without one).
