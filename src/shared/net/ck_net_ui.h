/* ck_net_ui: the Motif side of network play, shared by the CK Core games so
 * that hosting and joining look and work the same everywhere.
 *
 *  - the wording of the menu entries,
 *  - the player name, kept once for all games (~/.config/ck-core/net.conf),
 *  - the "Host Network Game" and "Join Network Game" dialogs,
 *  - CkNetHost: a listener plus discovery beacon served from the Xt loop,
 *  - CkNetLink: a connection served from the Xt loop (no threads).
 * The transport itself is ck_net.h; the messages are the game's business.
 */
#ifndef CK_NET_UI_H
#define CK_NET_UI_H

#include <Xm/Xm.h>

#include "ck_net.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Texts are English or German. The language follows LC_ALL / LC_MESSAGES /
 * LANG unless the game sets it (a game with its own language switch). */
void ck_net_ui_set_german(int german);

typedef enum {
    CK_NET_LABEL_HOST,        /* "Host Network Game..." */
    CK_NET_LABEL_JOIN,        /* "Join Network Game..." */
    CK_NET_LABEL_LEAVE,       /* "Leave Network Game" */
    CK_NET_LABEL_LOST,        /* "The connection to the network game was lost." */
    CK_NET_LABEL_CONNECTING,  /* "Connecting to %s ..." */
    CK_NET_LABEL_REFUSED,     /* "Nobody answers at %s." */
    CK_NET_LABEL_HOSTING      /* "Network game open on %s, port %d." */
} CkNetLabel;
const char *ck_net_ui_label(CkNetLabel which);

/* The player's name: CK_NET_NAME from the environment (for tests with two
 * instances), else the saved name, else the login name. */
void ck_net_ui_player_name(char *out, size_t out_len);
/* Keeps the name for all games; does nothing while CK_NET_NAME is set. */
void ck_net_ui_save_player_name(const char *name);

/* A plain message box ("The connection was lost."). */
void ck_net_ui_message(Widget parent, const char *text);

/* ---- dialogs */

/* Asks for the player name before a table is opened. on_ok receives the
 * cleaned name (already saved); nothing is called on Cancel. `note` is an
 * optional sentence of the game shown above the field. */
typedef void (*CkNetHostOkFn)(const char *name, void *data);
void ck_net_ui_host_dialog(Widget parent, const char *note, CkNetHostOkFn on_ok, void *data);

/* Lists the tables of `app` found on the local network (searched again every
 * two seconds while the dialog is open) and takes an address typed by hand.
 * on_ok receives "address:port" and the cleaned, saved player name. */
typedef void (*CkNetJoinOkFn)(const char *address, const char *name, void *data);
void ck_net_ui_join_dialog(Widget parent, const char *app, CkNetJoinOkFn on_ok, void *data);

/* ---- a hosted table: listener and beacon in the Xt loop */

typedef struct CkNetHost CkNetHost;
/* A player has connected. The game takes the connection (usually wrapping it
 * in a CkNetLink) or closes it. */
typedef void (*CkNetJoinedFn)(CkNetHost *host, CkNetConn *conn, void *data);
CkNetHost *ck_net_host_open(XtAppContext app_context, const char *app, int default_port, const char *name,
                            const char *info, size_t max_line, CkNetJoinedFn on_joined, void *data,
                            char *err, size_t err_len);
void ck_net_host_close(CkNetHost *host);
int ck_net_host_port(const CkNetHost *host);
/* Text for the list of the join dialog ("Skat, 2 of 3 seats free"). */
void ck_net_host_set_info(CkNetHost *host, const char *info);
/* A full table is no longer announced and turns further players away. */
void ck_net_host_set_open(CkNetHost *host, int open);
/* "Network game open on 192.168.1.20, port 24248." */
void ck_net_host_summary(const CkNetHost *host, char *out, size_t out_len);

/* ---- a connection in the Xt loop */

typedef struct CkNetLink CkNetLink;
typedef void (*CkNetLinkLineFn)(CkNetLink *link, const char *line, void *data);
/* The connection ended (closed by the other side, error, connect refused or
 * timed out). The link is closed by the library after this call; do not use
 * it any more. Not called after ck_net_link_close(). */
typedef void (*CkNetLinkClosedFn)(CkNetLink *link, void *data);
/* Takes ownership of conn (also one that is still connecting). */
CkNetLink *ck_net_link_new(XtAppContext app_context, CkNetConn *conn, CkNetLinkLineFn on_line,
                           CkNetLinkClosedFn on_closed, void *data);
/* Returns -1 when the line cannot be queued. */
int ck_net_link_send(CkNetLink *link, const char *line);
/* Safe inside the link's own callbacks. */
void ck_net_link_close(CkNetLink *link);
const char *ck_net_link_peer(const CkNetLink *link);
int ck_net_link_connecting(const CkNetLink *link);
void ck_net_link_set_data(CkNetLink *link, void *data);

#ifdef __cplusplus
}
#endif

#endif
