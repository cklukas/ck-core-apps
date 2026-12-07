/* ck_net_ui: the Motif side of network play shared by the CK Core games. See ck_net_ui.h. */
#include "ck_net_ui.h"

#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/MessageB.h>
#include <Xm/RowColumn.h>
#include <Xm/SelectioB.h>
#include <Xm/TextF.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../config_utils.h"

#define CK_NET_CONF "net.conf"
#define CK_NET_CONNECT_MS 8000
#define CK_NET_SEARCH_MS 2000

/* ---- language and texts */

static int g_german = -1;

static int german(void)
{
    if (g_german < 0) {
        const char *l = getenv("LC_ALL");
        if (!l || !*l) l = getenv("LC_MESSAGES");
        if (!l || !*l) l = getenv("LANG");
        g_german = l && strncmp(l, "de", 2) == 0;
    }
    return g_german;
}

void ck_net_ui_set_german(int on) { g_german = on ? 1 : 0; }

static const char *T(const char *en, const char *de) { return german() ? de : en; }

const char *ck_net_ui_label(CkNetLabel which)
{
    switch (which) {
    case CK_NET_LABEL_HOST: return T("Host Network Game...", "Netzwerkspiel er\xC3\xB6" "ffnen...");
    case CK_NET_LABEL_JOIN: return T("Join Network Game...", "Netzwerkspiel beitreten...");
    case CK_NET_LABEL_LEAVE: return T("Leave Network Game", "Netzwerkspiel verlassen");
    case CK_NET_LABEL_LOST: return T("The connection to the network game was lost.",
                                     "Die Verbindung zum Netzwerkspiel ist abgebrochen.");
    case CK_NET_LABEL_CONNECTING: return T("Connecting to %s ...", "Verbinde mit %s ...");
    case CK_NET_LABEL_REFUSED: return T("Nobody answers at %s.", "Unter %s antwortet niemand.");
    case CK_NET_LABEL_HOSTING: return T("Network game open on %s, port %d.", "Netzwerkspiel offen auf %s, Port %d.");
    }
    return "";
}

static XmString xms(const char *s) { return XmStringCreateLocalized((char *)(s ? s : "")); }

/* ---- player name */

void ck_net_ui_player_name(char *out, size_t out_len)
{
    const char *env = getenv("CK_NET_NAME");
    char raw[CK_NET_TEXT_MAX] = "";
    if (env && *env) {
        snprintf(raw, sizeof raw, "%s", env);
    } else {
        char *saved = config_read_string(CK_NET_CONF, "player_name", "");
        if (saved) {
            ck_net_decode(saved, raw, sizeof raw);
            free(saved);
        }
    }
    ck_net_clean_name(raw, out, out_len);
}

void ck_net_ui_save_player_name(const char *name)
{
    char clean[CK_NET_NAME_MAX], enc[CK_NET_NAME_MAX * 3 + 2];
    const char *env = getenv("CK_NET_NAME");
    if (env && *env) return; /* a name given for this process only is not kept */
    ck_net_clean_name(name, clean, sizeof clean);
    ck_net_encode(clean, enc, sizeof enc);
    config_write_string(CK_NET_CONF, "player_name", enc);
}

/* ---- message box */

static void destroy_dialog_cb(Widget w, XtPointer client, XtPointer call)
{
    (void)client;
    (void)call;
    XtDestroyWidget(XtParent(w));
}

void ck_net_ui_message(Widget parent, const char *text)
{
    Arg a[4];
    int n = 0;
    XmString title = xms(T("Network Game", "Netzwerkspiel")), msg = xms(text);
    Widget dlg;
    XtSetArg(a[n], XmNdialogTitle, title); n++;
    XtSetArg(a[n], XmNmessageString, msg); n++;
    dlg = XmCreateInformationDialog(parent, (char *)"ckNetMessage", a, n);
    XmStringFree(title);
    XmStringFree(msg);
    XtUnmanageChild(XmMessageBoxGetChild(dlg, XmDIALOG_CANCEL_BUTTON));
    XtUnmanageChild(XmMessageBoxGetChild(dlg, XmDIALOG_HELP_BUTTON));
    XtAddCallback(dlg, XmNokCallback, destroy_dialog_cb, NULL);
    XtManageChild(dlg);
}

/* ---- host dialog */

typedef struct {
    CkNetHostOkFn on_ok;
    void *data;
} HostDialog;

static void host_dialog_cb(Widget w, XtPointer client, XtPointer call)
{
    HostDialog *d = (HostDialog *)client;
    XmSelectionBoxCallbackStruct *cbs = (XmSelectionBoxCallbackStruct *)call;
    if (cbs->reason == XmCR_OK) {
        char *txt = XmTextFieldGetString(XmSelectionBoxGetChild(w, XmDIALOG_TEXT));
        char name[CK_NET_NAME_MAX];
        ck_net_clean_name(txt, name, sizeof name);
        if (txt) XtFree(txt);
        ck_net_ui_save_player_name(name);
        XtUnmanageChild(w);
        if (d->on_ok) d->on_ok(name, d->data);
    }
    XtDestroyWidget(XtParent(w));
    free(d);
}

void ck_net_ui_host_dialog(Widget parent, const char *note, CkNetHostOkFn on_ok, void *data)
{
    Arg a[8];
    int n = 0;
    char name[CK_NET_NAME_MAX], label[600];
    XmString title, lab, value;
    XmString ok = xms(T("Open Game", "Spiel er\xC3\xB6" "ffnen")), cancel = xms(T("Cancel", "Abbrechen"));
    Widget dlg;
    HostDialog *d = (HostDialog *)calloc(1, sizeof *d);
    if (!d) return;
    d->on_ok = on_ok;
    d->data = data;
    ck_net_ui_player_name(name, sizeof name);
    snprintf(label, sizeof label, "%s%s%s\n\n%s", note && *note ? note : "", note && *note ? "\n" : "",
             T("Other players on the local network find the game under\n\"Join Network Game\" and can take a seat at any time.",
               "Andere Spieler im lokalen Netz finden das Spiel unter\n\"Netzwerkspiel beitreten\" und k\xC3\xB6nnen jederzeit Platz nehmen."),
             T("Your name:", "Dein Name:"));
    title = xms(T("Host Network Game", "Netzwerkspiel er\xC3\xB6" "ffnen"));
    lab = XmStringCreateLtoR(label, XmFONTLIST_DEFAULT_TAG);
    value = xms(name);
    XtSetArg(a[n], XmNdialogTitle, title); n++;
    XtSetArg(a[n], XmNselectionLabelString, lab); n++;
    XtSetArg(a[n], XmNtextString, value); n++;
    XtSetArg(a[n], XmNautoUnmanage, False); n++;
    XtSetArg(a[n], XmNokLabelString, ok); n++;
    XtSetArg(a[n], XmNcancelLabelString, cancel); n++;
    dlg = XmCreatePromptDialog(parent, (char *)"ckNetHost", a, n);
    XmStringFree(ok);
    XmStringFree(cancel);
    XmStringFree(title);
    XmStringFree(lab);
    XmStringFree(value);
    XtUnmanageChild(XmSelectionBoxGetChild(dlg, XmDIALOG_HELP_BUTTON));
    XtAddCallback(dlg, XmNokCallback, host_dialog_cb, d);
    XtAddCallback(dlg, XmNcancelCallback, host_dialog_cb, d);
    XtManageChild(dlg);
}

/* ---- join dialog */

typedef struct {
    Widget dlg, name_field;
    XtAppContext ctx;
    CkNetFinder *finder;
    XtInputId input;
    XtIntervalId timer;
    CkNetJoinOkFn on_ok;
    void *data;
    char app[32];
    char shown[CK_NET_MAX_HOSTS][CK_NET_TEXT_MAX * 2 + 96];
    char address[CK_NET_MAX_HOSTS][80];
    int shown_count;
    int default_port;
} JoinDialog;

static void join_item_text(const CkNetHostInfo *h, char *out, size_t out_len)
{
    snprintf(out, out_len, "%s  -  %s  (%s)", h->name, h->info, h->address);
}

static void join_refresh_list(JoinDialog *j)
{
    const int count = ck_net_finder_count(j->finder);
    Widget list = XmSelectionBoxGetChild(j->dlg, XmDIALOG_LIST);
    int same = count == j->shown_count;
    char text[CK_NET_MAX_HOSTS][sizeof j->shown[0]];
    XmString items[CK_NET_MAX_HOSTS];
    for (int i = 0; i < count; ++i) {
        join_item_text(ck_net_finder_host(j->finder, i), text[i], sizeof text[i]);
        same = same && strcmp(text[i], j->shown[i]) == 0;
    }
    if (same) return;
    for (int i = 0; i < count; ++i) {
        const CkNetHostInfo *h = ck_net_finder_host(j->finder, i);
        memcpy(j->shown[i], text[i], sizeof text[i]);
        snprintf(j->address[i], sizeof j->address[i], strchr(h->address, ':') ? "[%s]:%d" : "%s:%d", h->address, h->port);
        items[i] = xms(text[i]);
    }
    XtVaSetValues(list, XmNitems, count ? items : NULL, XmNitemCount, count, NULL);
    for (int i = 0; i < count; ++i) XmStringFree(items[i]);
    /* The first table found is preselected while nothing was typed. */
    if (j->shown_count == 0 && count > 0) {
        char *typed = XmTextFieldGetString(XmSelectionBoxGetChild(j->dlg, XmDIALOG_TEXT));
        if (!typed || !*typed) {
            XmListSelectPos(list, 1, False);
            XmTextFieldSetString(XmSelectionBoxGetChild(j->dlg, XmDIALOG_TEXT), j->shown[0]);
        }
        if (typed) XtFree(typed);
    }
    j->shown_count = count;
}

static void join_input_cb(XtPointer client, int *fd, XtInputId *id)
{
    JoinDialog *j = (JoinDialog *)client;
    (void)fd;
    (void)id;
    ck_net_finder_service(j->finder);
    join_refresh_list(j);
}

static void join_timer_cb(XtPointer client, XtIntervalId *id)
{
    JoinDialog *j = (JoinDialog *)client;
    (void)id;
    ck_net_finder_ask(j->finder);
    j->timer = XtAppAddTimeOut(j->ctx, CK_NET_SEARCH_MS, join_timer_cb, j);
}

static void join_destroy_cb(Widget w, XtPointer client, XtPointer call)
{
    JoinDialog *j = (JoinDialog *)client;
    (void)w;
    (void)call;
    if (j->input) XtRemoveInput(j->input);
    if (j->timer) XtRemoveTimeOut(j->timer);
    ck_net_finder_close(j->finder);
    free(j);
}

static void join_dialog_cb(Widget w, XtPointer client, XtPointer call)
{
    JoinDialog *j = (JoinDialog *)client;
    XmSelectionBoxCallbackStruct *cbs = (XmSelectionBoxCallbackStruct *)call;
    if (cbs->reason == XmCR_APPLY) { /* "Search Again" */
        ck_net_finder_clear(j->finder);
        ck_net_finder_ask(j->finder);
        join_refresh_list(j);
        return;
    }
    if (cbs->reason == XmCR_OK) {
        char *typed = XmTextFieldGetString(XmSelectionBoxGetChild(w, XmDIALOG_TEXT));
        char *who = XmTextFieldGetString(j->name_field);
        char address[300] = "", host[260], name[CK_NET_NAME_MAX];
        int port = j->default_port;
        for (int i = 0; typed && i < j->shown_count; ++i)
            if (strcmp(typed, j->shown[i]) == 0) snprintf(address, sizeof address, "%s", j->address[i]);
        if (!address[0] && typed && ck_net_split_address(typed, host, sizeof host, &port) == 0 && !strchr(host, ' '))
            snprintf(address, sizeof address, strchr(host, ':') ? "[%s]:%d" : "%s:%d", host, port);
        ck_net_clean_name(who, name, sizeof name);
        if (typed) XtFree(typed);
        if (who) XtFree(who);
        if (!address[0]) {
            ck_net_ui_message(w, T("Choose a game from the list or type the address of the host\n(for example 192.168.1.20).",
                                   "W\xC3\xA4hle ein Spiel aus der Liste oder gib die Adresse des Gastgebers ein\n(zum Beispiel 192.168.1.20)."));
            return;
        }
        ck_net_ui_save_player_name(name);
        XtUnmanageChild(w);
        if (j->on_ok) j->on_ok(address, name, j->data);
    }
    XtDestroyWidget(XtParent(w)); /* join_destroy_cb frees the rest */
}

/* Default TCP port of an app, used when an address is typed without one. */
static int app_default_port(const char *app)
{
    if (app && strcmp(app, "ck-seabattle") == 0) return 24247;
    if (app && strcmp(app, "ck-cards") == 0) return 24248;
    return 24247;
}

void ck_net_ui_join_dialog(Widget parent, const char *app, CkNetJoinOkFn on_ok, void *data)
{
    Arg a[12];
    int n = 0;
    char name[CK_NET_NAME_MAX];
    XmString title, list_label, sel_label, apply, ok, cancel;
    Widget row;
    JoinDialog *j = (JoinDialog *)calloc(1, sizeof *j);
    if (!j) return;
    j->ctx = XtWidgetToApplicationContext(parent);
    j->on_ok = on_ok;
    j->data = data;
    j->default_port = app_default_port(app);
    snprintf(j->app, sizeof j->app, "%s", app ? app : "");
    j->finder = ck_net_finder_open(app, CK_NET_BEACON_PORT);

    title = xms(T("Join Network Game", "Netzwerkspiel beitreten"));
    list_label = xms(T("Games found on the local network:", "Im lokalen Netz gefundene Spiele:"));
    sel_label = xms(T("Game, or address of the host:", "Spiel oder Adresse des Gastgebers:"));
    apply = xms(T("Search Again", "Erneut suchen"));
    ok = xms(T("Join", "Beitreten"));
    cancel = xms(T("Cancel", "Abbrechen"));
    XtSetArg(a[n], XmNdialogTitle, title); n++;
    XtSetArg(a[n], XmNlistLabelString, list_label); n++;
    XtSetArg(a[n], XmNselectionLabelString, sel_label); n++;
    XtSetArg(a[n], XmNapplyLabelString, apply); n++;
    XtSetArg(a[n], XmNokLabelString, ok); n++;
    XtSetArg(a[n], XmNcancelLabelString, cancel); n++;
    XtSetArg(a[n], XmNlistVisibleItemCount, 6); n++;
    XtSetArg(a[n], XmNmustMatch, False); n++;
    XtSetArg(a[n], XmNautoUnmanage, False); n++;
    j->dlg = XmCreateSelectionDialog(parent, (char *)"ckNetJoin", a, n);
    XmStringFree(title);
    XmStringFree(list_label);
    XmStringFree(sel_label);
    XmStringFree(apply);
    XmStringFree(ok);
    XmStringFree(cancel);
    XtUnmanageChild(XmSelectionBoxGetChild(j->dlg, XmDIALOG_HELP_BUTTON));
    XtManageChild(XmSelectionBoxGetChild(j->dlg, XmDIALOG_APPLY_BUTTON));
    /* Wide enough for "name - game, seats (address)". */
    XtVaSetValues(XmSelectionBoxGetChild(j->dlg, XmDIALOG_TEXT), XmNcolumns, 56, NULL);

    /* The work area of the selection box holds the player name. */
    row = XtVaCreateManagedWidget("ckNetName", xmRowColumnWidgetClass, j->dlg, XmNorientation, XmHORIZONTAL, NULL);
    {
        XmString l = xms(T("Your name:", "Dein Name:"));
        XtVaCreateManagedWidget("label", xmLabelWidgetClass, row, XmNlabelString, l, NULL);
        XmStringFree(l);
    }
    ck_net_ui_player_name(name, sizeof name);
    j->name_field = XtVaCreateManagedWidget("name", xmTextFieldWidgetClass, row, XmNcolumns, 24, XmNmaxLength,
                                            CK_NET_NAME_MAX - 1, XmNvalue, name, NULL);

    XtAddCallback(j->dlg, XmNokCallback, join_dialog_cb, j);
    XtAddCallback(j->dlg, XmNapplyCallback, join_dialog_cb, j);
    XtAddCallback(j->dlg, XmNcancelCallback, join_dialog_cb, j);
    XtAddCallback(j->dlg, XmNdestroyCallback, join_destroy_cb, j);
    if (j->finder) {
        j->input = XtAppAddInput(j->ctx, ck_net_finder_fd(j->finder), (XtPointer)XtInputReadMask, join_input_cb, j);
        ck_net_finder_ask(j->finder);
        j->timer = XtAppAddTimeOut(j->ctx, CK_NET_SEARCH_MS, join_timer_cb, j);
    }
    XtManageChild(j->dlg);
}

/* ---- hosted table */

struct CkNetHost {
    XtAppContext ctx;
    CkNetListener *listener;
    CkNetBeacon *beacon;
    XtInputId listen_input, beacon_input;
    CkNetJoinedFn on_joined;
    void *data;
    size_t max_line;
    int open;
    char app[32], name[CK_NET_NAME_MAX], info[CK_NET_TEXT_MAX];
};

static void host_accept_cb(XtPointer client, int *fd, XtInputId *id)
{
    CkNetHost *h = (CkNetHost *)client;
    (void)fd;
    (void)id;
    for (int i = 0; i < 8; ++i) {
        CkNetConn *c = ck_net_accept(h->listener, h->max_line);
        if (!c) break;
        if (!h->open || !h->on_joined) {
            ck_net_conn_close(c);
            continue;
        }
        h->on_joined(h, c, h->data);
    }
}

static void host_beacon_cb(XtPointer client, int *fd, XtInputId *id)
{
    CkNetHost *h = (CkNetHost *)client;
    (void)fd;
    (void)id;
    ck_net_beacon_service(h->beacon);
}

static void host_beacon_start(CkNetHost *h)
{
    if (h->beacon) return;
    h->beacon = ck_net_beacon_open(h->app, CK_NET_BEACON_PORT, ck_net_listener_port(h->listener), h->name, h->info);
    if (h->beacon)
        h->beacon_input = XtAppAddInput(h->ctx, ck_net_beacon_fd(h->beacon), (XtPointer)XtInputReadMask, host_beacon_cb, h);
}

static void host_beacon_stop(CkNetHost *h)
{
    if (!h->beacon) return;
    XtRemoveInput(h->beacon_input);
    ck_net_beacon_close(h->beacon);
    h->beacon = NULL;
}

CkNetHost *ck_net_host_open(XtAppContext app_context, const char *app, int default_port, const char *name,
                            const char *info, size_t max_line, CkNetJoinedFn on_joined, void *data,
                            char *err, size_t err_len)
{
    CkNetHost *h = (CkNetHost *)calloc(1, sizeof *h);
    if (!h) return NULL;
    h->listener = ck_net_listen(default_port, 20, err, err_len);
    if (!h->listener) {
        free(h);
        return NULL;
    }
    h->ctx = app_context;
    h->on_joined = on_joined;
    h->data = data;
    h->max_line = max_line;
    h->open = 1;
    snprintf(h->app, sizeof h->app, "%s", app ? app : "");
    ck_net_clean_name(name, h->name, sizeof h->name);
    snprintf(h->info, sizeof h->info, "%s", info ? info : "");
    h->listen_input = XtAppAddInput(app_context, ck_net_listener_fd(h->listener), (XtPointer)XtInputReadMask, host_accept_cb, h);
    host_beacon_start(h); /* without a beacon the table is still reachable by address */
    return h;
}

void ck_net_host_close(CkNetHost *h)
{
    if (!h) return;
    host_beacon_stop(h);
    XtRemoveInput(h->listen_input);
    ck_net_listener_close(h->listener);
    free(h);
}

int ck_net_host_port(const CkNetHost *h) { return h ? ck_net_listener_port(h->listener) : 0; }

void ck_net_host_set_info(CkNetHost *h, const char *info)
{
    if (!h) return;
    snprintf(h->info, sizeof h->info, "%s", info ? info : "");
    if (h->beacon) ck_net_beacon_set_info(h->beacon, h->info);
}

void ck_net_host_set_open(CkNetHost *h, int open)
{
    if (!h || h->open == (open != 0)) return;
    h->open = open != 0;
    if (h->open) host_beacon_start(h);
    else host_beacon_stop(h);
}

void ck_net_host_summary(const CkNetHost *h, char *out, size_t out_len)
{
    char addr[256];
    ck_net_local_addresses(addr, sizeof addr);
    snprintf(out, out_len, ck_net_ui_label(CK_NET_LABEL_HOSTING), addr[0] ? addr : "127.0.0.1", ck_net_host_port(h));
}

/* ---- connection in the Xt loop */

struct CkNetLink {
    XtAppContext ctx;
    CkNetConn *conn;
    XtInputId read_input, write_input;
    XtIntervalId connect_timer;
    CkNetLinkLineFn on_line;
    CkNetLinkClosedFn on_closed;
    void *data;
    int busy;  /* inside a callback of this link */
    int dead;  /* close requested while busy */
};

static void link_write_cb(XtPointer client, int *fd, XtInputId *id);

static void link_free(CkNetLink *l)
{
    if (l->read_input) XtRemoveInput(l->read_input);
    if (l->write_input) XtRemoveInput(l->write_input);
    if (l->connect_timer) XtRemoveTimeOut(l->connect_timer);
    ck_net_conn_close(l->conn);
    free(l);
}

static void link_lost(CkNetLink *l)
{
    if (l->dead) return;
    l->dead = 1;
    l->busy++;
    if (l->on_closed) l->on_closed(l, l->data);
    l->busy--;
    if (!l->busy) link_free(l);
}

/* Watches for "writable" only while something waits to go out. */
static void link_arm_write(CkNetLink *l)
{
    const int want = ck_net_conn_want_write(l->conn);
    if (want && !l->write_input)
        l->write_input = XtAppAddInput(l->ctx, ck_net_conn_fd(l->conn), (XtPointer)XtInputWriteMask, link_write_cb, l);
    else if (!want && l->write_input) {
        XtRemoveInput(l->write_input);
        l->write_input = 0;
    }
}

static void link_connected(CkNetLink *l)
{
    if (!ck_net_conn_connecting(l->conn) && l->connect_timer) {
        XtRemoveTimeOut(l->connect_timer);
        l->connect_timer = 0;
    }
}

static int link_line(const char *line, void *data)
{
    CkNetLink *l = (CkNetLink *)data;
    if (l->dead) return 1;
    if (l->on_line) l->on_line(l, line, l->data);
    return l->dead;
}

static void link_read_cb(XtPointer client, int *fd, XtInputId *id)
{
    CkNetLink *l = (CkNetLink *)client;
    int rc;
    (void)fd;
    (void)id;
    if (l->dead) return;
    l->busy++;
    rc = ck_net_conn_read(l->conn, link_line, l);
    l->busy--;
    if (l->dead) {
        if (!l->busy) link_free(l);
        return;
    }
    link_connected(l);
    if (rc != 0) {
        link_lost(l);
        return;
    }
    link_arm_write(l);
}

static void link_write_cb(XtPointer client, int *fd, XtInputId *id)
{
    CkNetLink *l = (CkNetLink *)client;
    (void)fd;
    (void)id;
    if (l->dead) return;
    if (ck_net_conn_writable(l->conn) != 0) {
        link_lost(l);
        return;
    }
    link_connected(l);
    link_arm_write(l);
}

static void link_timeout_cb(XtPointer client, XtIntervalId *id)
{
    CkNetLink *l = (CkNetLink *)client;
    (void)id;
    l->connect_timer = 0;
    if (ck_net_conn_connecting(l->conn)) link_lost(l);
}

CkNetLink *ck_net_link_new(XtAppContext app_context, CkNetConn *conn, CkNetLinkLineFn on_line,
                           CkNetLinkClosedFn on_closed, void *data)
{
    CkNetLink *l;
    if (!conn) return NULL;
    l = (CkNetLink *)calloc(1, sizeof *l);
    if (!l) {
        ck_net_conn_close(conn);
        return NULL;
    }
    l->ctx = app_context;
    l->conn = conn;
    l->on_line = on_line;
    l->on_closed = on_closed;
    l->data = data;
    l->read_input = XtAppAddInput(app_context, ck_net_conn_fd(conn), (XtPointer)XtInputReadMask, link_read_cb, l);
    if (ck_net_conn_connecting(conn)) l->connect_timer = XtAppAddTimeOut(app_context, CK_NET_CONNECT_MS, link_timeout_cb, l);
    link_arm_write(l);
    return l;
}

int ck_net_link_send(CkNetLink *l, const char *line)
{
    int rc;
    if (!l || l->dead) return -1;
    rc = ck_net_conn_send(l->conn, line);
    link_arm_write(l);
    return rc;
}

void ck_net_link_close(CkNetLink *l)
{
    if (!l || l->dead) return;
    l->dead = 1;
    /* Bytes still queued get one last chance to leave. */
    (void)ck_net_conn_writable(l->conn);
    if (!l->busy) link_free(l);
}

const char *ck_net_link_peer(const CkNetLink *l) { return l ? ck_net_conn_peer(l->conn) : ""; }
int ck_net_link_connecting(const CkNetLink *l) { return l && ck_net_conn_connecting(l->conn); }
void ck_net_link_set_data(CkNetLink *l, void *data)
{
    if (l) l->data = data;
}
