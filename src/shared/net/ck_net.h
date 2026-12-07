/* ck_net: network play shared by the CK Core games (no X11/Motif dependencies).
 *
 * One player hosts a table, the others join it. The library provides
 *  - line-framed, non-blocking TCP connections (UTF-8 text, one message per
 *    line, a maximum line length chosen by the game),
 *  - a listener that takes the game's default port or the next free one,
 *  - discovery of hosts on the local network by a UDP beacon that all CK
 *    games share (port CK_NET_BEACON_PORT), and
 *  - percent-encoding for text fields inside a line.
 * The messages of a game are the game's own business. Sockets never block:
 * the caller watches the descriptors (XtAppAddInput, see ck_net_ui.h, or
 * poll() in tests) and calls the read/accept functions when they are ready.
 */
#ifndef CK_NET_H
#define CK_NET_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CK_NET_BEACON_PORT 24247
#define CK_NET_BEACON_VERSION 1
#define CK_NET_NAME_MAX 25      /* player names: 24 bytes and the NUL */
#define CK_NET_MAX_HOSTS 32
#define CK_NET_TEXT_MAX 256     /* decoded size of beacon text fields */

typedef struct CkNetConn CkNetConn;
typedef struct CkNetListener CkNetListener;
typedef struct CkNetBeacon CkNetBeacon;
typedef struct CkNetFinder CkNetFinder;

/* ---- connections */

/* Starts connecting to "host", "host:port", "[v6]:port" or a bare IPv6
 * address; default_port is used when the text names none. Nothing blocks:
 * the connection is in progress when this returns (ck_net_conn_connecting).
 * Watch the descriptor for reading and, while ck_net_conn_want_write() is
 * true, for writing. Returns NULL and a short reason in err on failure.
 * max_line is the longest line accepted from the other side. */
CkNetConn *ck_net_connect(const char *address, int default_port, size_t max_line,
                          char *err, size_t err_len);
void ck_net_conn_close(CkNetConn *c);
int ck_net_conn_fd(const CkNetConn *c);
int ck_net_conn_connecting(const CkNetConn *c);
/* True while the connection is being made or bytes are waiting to go out. */
int ck_net_conn_want_write(const CkNetConn *c);
/* Address of the other side ("192.168.1.20"). */
const char *ck_net_conn_peer(const CkNetConn *c);
/* Queues one line (without the newline) and sends what the socket takes.
 * Returns 0, or -1 when the line is not allowed (too long for the queue,
 * contains a newline); a broken connection shows at the next read. */
int ck_net_conn_send(CkNetConn *c, const char *line);
/* The descriptor is writable: finishes connecting and sends queued bytes.
 * Returns 0, or -1 when connecting failed or the connection is broken. */
int ck_net_conn_writable(CkNetConn *c);
/* The descriptor is readable: reads what has arrived and calls on_line for
 * every complete line. Returns 0, or -1 when the other side closed, an error
 * occurred or a line was longer than allowed; the caller then closes the
 * connection. on_line must not close the connection itself; it returns
 * non-zero to stop reading (the rest is delivered by the next call). */
typedef int (*CkNetLineFn)(const char *line, void *data);
int ck_net_conn_read(CkNetConn *c, CkNetLineFn on_line, void *data);

/* ---- listening */

/* Listens on `port`, or on the next free port (at most `tries` ports are
 * tried; port 0 takes any free port). IPv6 and IPv4 where the system allows
 * both. Returns NULL when none is free. Close the listener when the table is
 * full. */
CkNetListener *ck_net_listen(int port, int tries, char *err, size_t err_len);
void ck_net_listener_close(CkNetListener *l);
int ck_net_listener_fd(const CkNetListener *l);
int ck_net_listener_port(const CkNetListener *l);
/* Accepts one waiting connection; NULL when there is none. */
CkNetConn *ck_net_accept(CkNetListener *l, size_t max_line);

/* ---- discovery on the local network
 *
 * Query:  "CKNET? 1 <app>"
 * Answer: "CKNET! 1 <app> <tcp-port> <host name> <info>"   (text fields percent-encoded)
 * <app> names the game ("ck-cards"), so games only find their own tables. */

/* Answers queries for `app` until closed (close it when the table is full).
 * `name` is the host's player name, `info` a free text shown in the list
 * ("Skat, 2 of 3 seats free"). udp_port is CK_NET_BEACON_PORT except in tests. */
CkNetBeacon *ck_net_beacon_open(const char *app, int udp_port, int tcp_port, const char *name, const char *info);
void ck_net_beacon_set_info(CkNetBeacon *b, const char *info);
void ck_net_beacon_close(CkNetBeacon *b);
int ck_net_beacon_fd(const CkNetBeacon *b);
/* Call when the descriptor is readable. */
void ck_net_beacon_service(CkNetBeacon *b);

typedef struct {
    char address[64];
    int port;
    char name[CK_NET_TEXT_MAX];
    char info[CK_NET_TEXT_MAX];
} CkNetHostInfo;

CkNetFinder *ck_net_finder_open(const char *app, int udp_port);
void ck_net_finder_close(CkNetFinder *f);
int ck_net_finder_fd(const CkNetFinder *f);
/* Sends a query to every broadcast address and to this machine. */
void ck_net_finder_ask(CkNetFinder *f);
/* Reads the answers that have arrived; returns the number of hosts known. */
int ck_net_finder_service(CkNetFinder *f);
int ck_net_finder_count(const CkNetFinder *f);
const CkNetHostInfo *ck_net_finder_host(const CkNetFinder *f, int index);
/* Forgets the hosts found so far (before asking again). */
void ck_net_finder_clear(CkNetFinder *f);

/* ---- text fields */

/* Percent-encodes everything but letters, digits and "-_.~" (an empty text
 * becomes "%"). Returns the length written, without the terminating NUL. */
size_t ck_net_encode(const char *text, char *out, size_t out_len);
size_t ck_net_decode(const char *field, char *out, size_t out_len);
/* Splits "host", "host:port", "[v6]:port" or a bare IPv6 address; *port
 * stays unchanged when none is given. Returns 0, or -1 for an empty or
 * malformed address. */
int ck_net_split_address(const char *text, char *host, size_t host_len, int *port);
/* Makes a player name fit for the wire and the screen: no control
 * characters, at most CK_NET_NAME_MAX - 1 bytes without splitting a UTF-8
 * character, never empty (an empty name becomes the login name). */
void ck_net_clean_name(const char *name, char *out, size_t out_len);
/* Addresses of this machine that others can connect to, separated by ", ". */
void ck_net_local_addresses(char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif
