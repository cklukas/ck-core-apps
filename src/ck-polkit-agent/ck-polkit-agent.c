/*
 * ck-polkit-agent.c - Native Motif ABI 9 Polkit Authentication Agent for
 *                     CK Core CDE (Wayland & X11/XLibre).
 */

#define _GNU_SOURCE
#include "ck-polkit-agent.h"

#include <Xm/CascadeBG.h>
#include <Xm/DialogS.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/MwmUtil.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/Separator.h>
#include <Xm/TextF.h>
#include <Xm/Xm.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xinerama.h>
#include <X11/keysym.h>
#include <X11/xpm.h>

#include <dbus/dbus.h>
#include <dlfcn.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <locale.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif
#include <unistd.h>

#define POLKIT_BUS_NAME   "org.freedesktop.PolicyKit1"
#define POLKIT_AUTH_PATH  "/org/freedesktop/PolicyKit1/Authority"
#define POLKIT_AUTH_IFACE "org.freedesktop.PolicyKit1.Authority"
#define POLKIT_AGENT_IFACE "org.freedesktop.PolicyKit1.AuthenticationAgent"
#define CK_AGENT_OBJ_PATH "/org/cde/PolicyKit1/AuthenticationAgent"

static const char *s_padlock_xpm[] = {
    "32 32 6 1",
    " 	c None",
    ".	c #1C2430",
    "+	c #D9B44A",
    "@	c #F6DF8E",
    "#	c #9A7622",
    "$	c #5B6675",
    "          ............          ",
    "        ..$$$$$$$$$$$$..        ",
    "       .$$............$$.       ",
    "      .$$..          ..$$.      ",
    "     .$$.              .$$.     ",
    "     .$$.              .$$.     ",
    "     .$$.              .$$.     ",
    "     .$$.              .$$.     ",
    "     .$$.              .$$.     ",
    "     .$$.              .$$.     ",
    "   ..........................   ",
    "  .@@@@@@@@@@@@@@@@@@@@@@@@@@.  ",
    "  .@++++++++++++++++++++++++#.  ",
    "  .@++++++++++++++++++++++++#.  ",
    "  .@++++++++++....++++++++++#.  ",
    "  .@+++++++++......+++++++++#.  ",
    "  .@+++++++++..@@..+++++++++#.  ",
    "  .@+++++++++......+++++++++#.  ",
    "  .@++++++++++....++++++++++#.  ",
    "  .@+++++++++++..+++++++++++#.  ",
    "  .@+++++++++++..+++++++++++#.  ",
    "  .@+++++++++++..+++++++++++#.  ",
    "  .@+++++++++++..+++++++++++#.  ",
    "  .@++++++++++++++++++++++++#.  ",
    "  .@++++++++++++++++++++++++#.  ",
    "  .@#########################.  ",
    "   ..........................   ",
    "                                ",
    "                                ",
    "                                ",
    "                                ",
    "                                "
};

static const char *s_agent_introspect_xml =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    " \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"org.freedesktop.PolicyKit1.AuthenticationAgent\">\n"
    "    <method name=\"BeginAuthentication\">\n"
    "      <arg name=\"action_id\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"message\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"icon_name\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"details\" type=\"a{ss}\" direction=\"in\"/>\n"
    "      <arg name=\"cookie\" type=\"s\" direction=\"in\"/>\n"
    "      <arg name=\"identities\" type=\"a(sa{sv})\" direction=\"in\"/>\n"
    "    </method>\n"
    "    <method name=\"CancelAuthentication\">\n"
    "      <arg name=\"cookie\" type=\"s\" direction=\"in\"/>\n"
    "    </method>\n"
    "  </interface>\n"
    "</node>\n";

typedef struct {
    XtAppContext app_ctx;
    Display *dpy;
    Window root_win;
    Window owner_win;
    Atom atom_owner;
    Atom atom_dialog_state;

    Widget toplevel;
    Widget form;
    Widget title_lbl;
    Widget msg_lbl;
    Widget action_lbl;
    Widget user_lbl;
    Widget prompt_lbl;
    Widget pass_tf;
    Widget status_lbl;
    Widget auth_btn;
    Widget cancel_btn;
    Pixmap lock_pixmap;

    DBusConnection *bus;
    bool use_session_bus;
    bool registered;
    bool use_session_subject;
    char session_id[128];
    uint64_t proc_start_time;

    /* Active authentication request state */
    DBusMessage *pending_call;
    char cookie[256];
    char action_id[256];
    char message[512];
    CkPolkitIdentity identities[CK_POLKIT_MAX_IDENTITIES];
    int identity_count;
    int selected_identity;

    CkPolkitHelperSession helper;
    XtInputId helper_input_id;
    bool has_helper_input;
    bool awaiting_prompt;
    bool echo_on;
    bool suppress_modify_cb;
    char secret[CK_POLKIT_MAX_SECRET];
    size_t secret_len;
    int attempts;
    Widget outer_frame;
} CkPolkitApp;

static CkPolkitApp g_app;
static int g_sig_pipe[2] = { -1, -1 };

static void on_signal(int sig)
{
    unsigned char b = (unsigned char)sig;
    if (g_sig_pipe[1] >= 0) {
        ssize_t r = write(g_sig_pipe[1], &b, 1);
        (void)r;
    }
}

static void set_xm_label(Widget w, const char *txt)
{
    if (!w) return;
    XmString xs = XmStringCreateLocalized((char *)(txt ? txt : ""));
    XtVaSetValues(w, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void publish_dialog_state(bool visible)
{
    if (!g_app.dpy || g_app.root_win == None || g_app.atom_dialog_state == None) return;
    char buf[512];
    const char *user = (g_app.selected_identity >= 0 &&
                        g_app.selected_identity < g_app.identity_count)
                           ? g_app.identities[g_app.selected_identity].username
                           : "";
    snprintf(buf, sizeof(buf), "visible=%d;action=%s;user=%s;attempts=%d",
             visible ? 1 : 0,
             visible ? g_app.action_id : "",
             visible ? user : "",
             g_app.attempts);
    XChangeProperty(g_app.dpy, g_app.root_win, g_app.atom_dialog_state,
                    XA_STRING, 8, PropModeReplace,
                    (const unsigned char *)buf, (int)strlen(buf));
    XFlush(g_app.dpy);
}

static void clear_secret_field(void)
{
    ck_polkit_zero_memory(g_app.secret, sizeof(g_app.secret));
    g_app.secret_len = 0;
    if (g_app.pass_tf) {
        g_app.suppress_modify_cb = true;
        XmTextFieldSetString(g_app.pass_tf, "");
        g_app.suppress_modify_cb = false;
    }
}

static void stop_helper_watch(void)
{
    if (g_app.has_helper_input) {
        XtRemoveInput(g_app.helper_input_id);
        g_app.has_helper_input = false;
    }
    ck_polkit_helper_close(&g_app.helper);
    g_app.awaiting_prompt = false;
}

static void finish_pending_auth(bool success, bool cancelled, const char *err_msg)
{
    stop_helper_watch();
    clear_secret_field();

    if (g_app.outer_frame && XtIsManaged(g_app.outer_frame)) {
        XtUnmanageChild(g_app.outer_frame);
    }
    if (g_app.toplevel && XtIsRealized(g_app.toplevel)) {
        XtPopdown(g_app.toplevel);
    }
    publish_dialog_state(false);

    if (g_app.pending_call && g_app.bus) {
        DBusMessage *reply = NULL;
        if (success) {
            reply = dbus_message_new_method_return(g_app.pending_call);
        } else if (cancelled) {
            reply = dbus_message_new_error(
                g_app.pending_call,
                "org.freedesktop.PolicyKit1.Error.Cancelled",
                err_msg ? err_msg : "Authentication dismissed by user"
            );
        } else {
            reply = dbus_message_new_error(
                g_app.pending_call,
                "org.freedesktop.PolicyKit1.Error.Failed",
                err_msg ? err_msg : "Authentication failed"
            );
        }
        if (reply) {
            dbus_connection_send(g_app.bus, reply, NULL);
            dbus_connection_flush(g_app.bus);
            dbus_message_unref(reply);
        }
        dbus_message_unref(g_app.pending_call);
        g_app.pending_call = NULL;
    }
    g_app.cookie[0] = '\0';
    g_app.action_id[0] = '\0';
    g_app.message[0] = '\0';
    g_app.identity_count = 0;
    g_app.selected_identity = -1;
    g_app.attempts = 0;
}

static bool start_helper_for_current_request(void);

static void on_helper_readable(XtPointer client, int *source, XtInputId *id)
{
    (void)client;
    (void)source;
    (void)id;

    char line[1024];
    for (;;) {
        int rc = ck_polkit_helper_read_line(&g_app.helper, line, sizeof(line));
        if (rc == 0) {
            break;
        }
        if (rc < 0) {
            /* Unexpected EOF before SUCCESS/FAILURE */
            if (g_app.pending_call) {
                set_xm_label(g_app.status_lbl, "Authentication failed. Please try again.");
                stop_helper_watch();
                clear_secret_field();
                if (!start_helper_for_current_request()) {
                    finish_pending_auth(false, false, "Authentication helper unavailable");
                }
            }
            return;
        }

        CkPolkitHelperEvent ev = ck_polkit_parse_helper_line(line);
        switch (ev.kind) {
        case CK_PK_LINE_PROMPT_ECHO_OFF:
            g_app.echo_on = false;
            g_app.awaiting_prompt = true;
            set_xm_label(g_app.prompt_lbl, ev.payload[0] ? ev.payload : "Password:");
            if (g_app.auth_btn) XtSetSensitive(g_app.auth_btn, True);
            if (g_app.pass_tf) {
                XtSetSensitive(g_app.pass_tf, True);
                XmProcessTraversal(g_app.pass_tf, XmTRAVERSE_CURRENT);
            }
            break;
        case CK_PK_LINE_PROMPT_ECHO_ON:
            g_app.echo_on = true;
            g_app.awaiting_prompt = true;
            set_xm_label(g_app.prompt_lbl, ev.payload[0] ? ev.payload : "Response:");
            if (g_app.auth_btn) XtSetSensitive(g_app.auth_btn, True);
            if (g_app.pass_tf) {
                XtSetSensitive(g_app.pass_tf, True);
                XmProcessTraversal(g_app.pass_tf, XmTRAVERSE_CURRENT);
            }
            break;
        case CK_PK_LINE_ERROR_MSG:
        case CK_PK_LINE_TEXT_INFO:
            if (ev.payload[0]) {
                set_xm_label(g_app.status_lbl, ev.payload);
            }
            break;
        case CK_PK_LINE_SUCCESS:
            finish_pending_auth(true, false, NULL);
            return;
        case CK_PK_LINE_FAILURE:
            g_app.attempts++;
            set_xm_label(g_app.status_lbl, "Incorrect password. Please try again.");
            stop_helper_watch();
            clear_secret_field();
            publish_dialog_state(true);
            if (!start_helper_for_current_request()) {
                finish_pending_auth(false, false, "Authentication failed");
            }
            return;
        default:
            break;
        }
    }
}

static bool start_helper_for_current_request(void)
{
    if (g_app.selected_identity < 0 || g_app.selected_identity >= g_app.identity_count) {
        return false;
    }
    const char *username = g_app.identities[g_app.selected_identity].username;
    if (!ck_polkit_helper_open(&g_app.helper, username, g_app.cookie)) {
        return false;
    }
    g_app.helper_input_id = XtAppAddInput(
        g_app.app_ctx,
        g_app.helper.read_fd,
        (XtPointer)XtInputReadMask,
        on_helper_readable,
        NULL
    );
    g_app.has_helper_input = true;
    /* Drain immediately if prompt bytes already arrived on local Unix socket */
    on_helper_readable(NULL, &g_app.helper.read_fd, &g_app.helper_input_id);
    return true;
}

static int ignore_nonfatal_xerror(Display *dpy, XErrorEvent *ev)
{
    (void)dpy;
    (void)ev;
    return 0;
}

static void on_dialog_map_notify(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    (void)client;
    (void)cont;
    if (!ev || ev->type != MapNotify) return;
    Window win = XtWindow(w);
    if (win != None && g_app.dpy) {
        XSetInputFocus(g_app.dpy, win, RevertToPointerRoot, CurrentTime);
    }
    if (g_app.pass_tf) {
        XmProcessTraversal(g_app.pass_tf, XmTRAVERSE_CURRENT);
    }
}

static void center_and_show_dialog(void)
{
    if (!g_app.toplevel) return;
    if (!XtIsRealized(g_app.toplevel)) {
        XtRealizeWidget(g_app.toplevel);
    }

    int mon_x = 0, mon_y = 0;
    int mon_w = DisplayWidth(g_app.dpy, DefaultScreen(g_app.dpy));
    int mon_h = DisplayHeight(g_app.dpy, DefaultScreen(g_app.dpy));

    int event_b = 0, error_b = 0;
    if (XineramaQueryExtension(g_app.dpy, &event_b, &error_b) && XineramaIsActive(g_app.dpy)) {
        int nscr = 0;
        XineramaScreenInfo *si = XineramaQueryScreens(g_app.dpy, &nscr);
        if (si && nscr > 0) {
            mon_x = si[0].x_org;
            mon_y = si[0].y_org;
            mon_w = si[0].width;
            mon_h = si[0].height;
            XFree(si);
        }
    }

    if (g_app.outer_frame && !XtIsManaged(g_app.outer_frame)) {
        XtManageChild(g_app.outer_frame);
    }

    Dimension w = 480, h = 250;
    XtVaGetValues(g_app.toplevel, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 420) w = 480;
    if (h < 200) h = 250;

    Position px = (Position)(mon_x + (mon_w - (int)w) / 2);
    Position py = (Position)(mon_y + (mon_h - (int)h) / 3);
    if (px < mon_x + 16) px = (Position)(mon_x + 16);
    if (py < mon_y + 24) py = (Position)(mon_y + 24);
    XtVaSetValues(g_app.toplevel, XmNx, px, XmNy, py, NULL);

    XtPopup(g_app.toplevel, XtGrabNone);
    Window win = XtWindow(g_app.toplevel);
    if (win != None) {
        Atom dt_wsh = XInternAtom(g_app.dpy, "_DT_WORKSPACE_HINTS", False);
        long wsh[4] = { 1L, 1L, 1L, 0L };
        XChangeProperty(g_app.dpy, win, dt_wsh, dt_wsh, 32, PropModeReplace,
                        (const unsigned char *)wsh, 4);
        Atom net_desk = XInternAtom(g_app.dpy, "_NET_WM_DESKTOP", False);
        unsigned long all_ws = 0xFFFFFFFFUL;
        XChangeProperty(g_app.dpy, win, net_desk, XA_CARDINAL, 32, PropModeReplace,
                        (const unsigned char *)&all_ws, 1);
        Atom net_state = XInternAtom(g_app.dpy, "_NET_WM_STATE", False);
        Atom net_above = XInternAtom(g_app.dpy, "_NET_WM_STATE_ABOVE", False);
        Atom net_modal = XInternAtom(g_app.dpy, "_NET_WM_STATE_MODAL", False);
        Atom states[2] = { net_above, net_modal };
        XChangeProperty(g_app.dpy, win, net_state, XA_ATOM, 32, PropModeReplace,
                        (const unsigned char *)states, 2);
        XMoveWindow(g_app.dpy, win, (int)px, (int)py);
        XMapRaised(g_app.dpy, win);

        /* Also request _NET_ACTIVE_WINDOW for reparenting EWMH window managers */
        XEvent xev;
        memset(&xev, 0, sizeof(xev));
        xev.xclient.type = ClientMessage;
        xev.xclient.window = win;
        xev.xclient.message_type = XInternAtom(g_app.dpy, "_NET_ACTIVE_WINDOW", False);
        xev.xclient.format = 32;
        xev.xclient.data.l[0] = 2L;
        xev.xclient.data.l[1] = CurrentTime;
        XSendEvent(g_app.dpy, g_app.root_win, False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &xev);

        XWindowAttributes wattr;
        if (XGetWindowAttributes(g_app.dpy, win, &wattr) && wattr.map_state == IsViewable) {
            XSetInputFocus(g_app.dpy, win, RevertToPointerRoot, CurrentTime);
        }
        XFlush(g_app.dpy);
    }
    if (g_app.pass_tf) {
        XmProcessTraversal(g_app.pass_tf, XmTRAVERSE_CURRENT);
    }
    publish_dialog_state(true);
}

static void on_authenticate_cb(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    if (!g_app.pending_call || g_app.helper.write_fd < 0) return;

    if (g_app.auth_btn) XtSetSensitive(g_app.auth_btn, False);
    set_xm_label(g_app.status_lbl, "Verifying credentials...");

    bool sent = ck_polkit_helper_send_response(&g_app.helper, g_app.secret);
    clear_secret_field();
    if (!sent) {
        finish_pending_auth(false, false, "Failed communicating with polkit helper");
    }
}

static void on_cancel_cb(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    if (g_app.pending_call) {
        finish_pending_auth(false, true, "Authentication cancelled by user");
    }
}

static void on_pass_modify_verify(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    if (g_app.suppress_modify_cb) return;

    XmTextVerifyCallbackStruct *cbs = (XmTextVerifyCallbackStruct *)call;
    if (!cbs) return;

    long start = cbs->startPos;
    long end = cbs->endPos;
    if (start < 0) start = 0;
    if (end < start) end = start;
    if ((size_t)start > g_app.secret_len) start = (long)g_app.secret_len;
    if ((size_t)end > g_app.secret_len) end = (long)g_app.secret_len;

    size_t del_len = (size_t)(end - start);
    int add_len = (cbs->text && cbs->text->ptr && cbs->text->length > 0)
                      ? cbs->text->length
                      : 0;

    if (g_app.secret_len - del_len + (size_t)add_len >= CK_POLKIT_MAX_SECRET - 1) {
        cbs->doit = False;
        return;
    }

    if (del_len > 0) {
        memmove(g_app.secret + start,
                g_app.secret + end,
                g_app.secret_len - (size_t)end + 1);
        g_app.secret_len -= del_len;
    }

    if (add_len > 0) {
        memmove(g_app.secret + start + add_len,
                g_app.secret + start,
                g_app.secret_len - (size_t)start + 1);
        memcpy(g_app.secret + start, cbs->text->ptr, (size_t)add_len);
        g_app.secret_len += (size_t)add_len;
        g_app.secret[g_app.secret_len] = '\0';

        if (!g_app.echo_on) {
            for (int i = 0; i < add_len; ++i) {
                cbs->text->ptr[i] = '*';
            }
        }
    }
}

static void on_dialog_key_press(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    (void)w;
    (void)client;
    if (!ev || ev->type != KeyPress) return;
    KeySym ks = XLookupKeysym(&ev->xkey, 0);
    if (ks == XK_Escape) {
        *cont = False;
        on_cancel_cb(NULL, NULL, NULL);
    }
}

static void build_auth_dialog(Widget app_shell)
{
    Arg args[16];
    int n = 0;
    XtSetArg(args[n], XmNtitle, "Authentication Required"); n++;
    XtSetArg(args[n], XmNdeleteResponse, XmDO_NOTHING); n++;
    XtSetArg(args[n], XmNmwmFunctions, MWM_FUNC_MOVE | MWM_FUNC_CLOSE); n++;
    XtSetArg(args[n], XmNmwmDecorations, MWM_DECOR_BORDER | MWM_DECOR_TITLE | MWM_DECOR_MENU); n++;
    XtSetArg(args[n], XmNallowShellResize, True); n++;
    g_app.toplevel = XmCreateDialogShell(app_shell, "polkitAuthShell", args, n);

    Atom wm_delete = XmInternAtom(g_app.dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_delete, on_cancel_cb, NULL);
    XtAddEventHandler(g_app.toplevel, StructureNotifyMask, False, on_dialog_map_notify, NULL);

    Widget outer_frame = XtVaCreateWidget(
        "outerFrame", xmFrameWidgetClass, g_app.toplevel,
        XmNshadowType, XmSHADOW_OUT,
        XmNshadowThickness, 2,
        XmNmarginWidth, 14,
        XmNmarginHeight, 12,
        XmNwidth, 480,
        NULL
    );
    g_app.outer_frame = outer_frame;

    g_app.form = XtVaCreateManagedWidget(
        "authForm", xmFormWidgetClass, outer_frame,
        XmNdefaultPosition, False,
        XmNfractionBase, 100,
        XmNhorizontalSpacing, 10,
        XmNverticalSpacing, 8,
        NULL
    );

    /* Padlock icon badge */
    Pixmap mask = None;
    XpmAttributes xpm_attr;
    memset(&xpm_attr, 0, sizeof(xpm_attr));
    xpm_attr.valuemask = XpmCloseness;
    xpm_attr.closeness = 40000;
    if (XpmCreatePixmapFromData(g_app.dpy, g_app.root_win, (char **)s_padlock_xpm,
                                &g_app.lock_pixmap, &mask, &xpm_attr) != XpmSuccess) {
        g_app.lock_pixmap = XmUNSPECIFIED_PIXMAP;
    }
    if (mask != None) XFreePixmap(g_app.dpy, mask);

    Widget icon_lbl = XtVaCreateManagedWidget(
        "lockIcon", xmLabelWidgetClass, g_app.form,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNlabelType, (g_app.lock_pixmap != XmUNSPECIFIED_PIXMAP) ? XmPIXMAP : XmSTRING,
        XmNlabelPixmap, g_app.lock_pixmap,
        XmNmarginWidth, 4,
        XmNmarginHeight, 4,
        NULL
    );

    XmString s_hdr = XmStringCreateLocalized("System Policy Authentication");
    g_app.title_lbl = XtVaCreateManagedWidget(
        "titleLabel", xmLabelWidgetClass, g_app.form,
        XmNlabelString, s_hdr,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, icon_lbl,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    XmStringFree(s_hdr);

    XmString s_msg = XmStringCreateLocalized("Authentication is required to perform this privileged action.");
    g_app.msg_lbl = XtVaCreateManagedWidget(
        "messageLabel", xmLabelWidgetClass, g_app.form,
        XmNlabelString, s_msg,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, g_app.title_lbl,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, icon_lbl,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    XmStringFree(s_msg);

    g_app.action_lbl = XtVaCreateManagedWidget(
        "actionLabel", xmLabelWidgetClass, g_app.form,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, g_app.msg_lbl,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, icon_lbl,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    g_app.user_lbl = XtVaCreateManagedWidget(
        "userLabel", xmLabelWidgetClass, g_app.form,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, g_app.action_lbl,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, icon_lbl,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    XmString s_prompt = XmStringCreateLocalized("Password:");
    g_app.prompt_lbl = XtVaCreateManagedWidget(
        "promptLabel", xmLabelWidgetClass, g_app.form,
        XmNlabelString, s_prompt,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, g_app.user_lbl,
        XmNtopOffset, 10,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    XmStringFree(s_prompt);

    g_app.pass_tf = XtVaCreateManagedWidget(
        "passwordField", xmTextFieldWidgetClass, g_app.form,
        XmNcolumns, 34,
        XmNtopAttachment, XmATTACH_OPPOSITE_WIDGET,
        XmNtopWidget, g_app.prompt_lbl,
        XmNtopOffset, -3,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, g_app.prompt_lbl,
        XmNleftOffset, 10,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    XtAddCallback(g_app.pass_tf, XmNmodifyVerifyCallback, on_pass_modify_verify, NULL);
    XtAddCallback(g_app.pass_tf, XmNactivateCallback, on_authenticate_cb, NULL);
    XtAddEventHandler(g_app.pass_tf, KeyPressMask, False, on_dialog_key_press, NULL);

    XmString s_empty = XmStringCreateLocalized(" ");
    g_app.status_lbl = XtVaCreateManagedWidget(
        "statusLabel", xmLabelWidgetClass, g_app.form,
        XmNlabelString, s_empty,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, g_app.pass_tf,
        XmNtopOffset, 6,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    XmStringFree(s_empty);

    Widget sep = XtVaCreateManagedWidget(
        "sep", xmSeparatorWidgetClass, g_app.form,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, g_app.status_lbl,
        XmNtopOffset, 6,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    XmString s_auth = XmStringCreateLocalized("Authenticate");
    g_app.auth_btn = XtVaCreateManagedWidget(
        "authenticateBtn", xmPushButtonWidgetClass, g_app.form,
        XmNlabelString, s_auth,
        XmNmarginWidth, 14,
        XmNmarginHeight, 5,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, sep,
        XmNtopOffset, 8,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_POSITION,
        XmNleftPosition, 16,
        XmNrightAttachment, XmATTACH_POSITION,
        XmNrightPosition, 48,
        NULL
    );
    XmStringFree(s_auth);
    XtAddCallback(g_app.auth_btn, XmNactivateCallback, on_authenticate_cb, NULL);

    XmString s_cancel = XmStringCreateLocalized("Cancel");
    g_app.cancel_btn = XtVaCreateManagedWidget(
        "cancelBtn", xmPushButtonWidgetClass, g_app.form,
        XmNlabelString, s_cancel,
        XmNmarginWidth, 14,
        XmNmarginHeight, 5,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, sep,
        XmNtopOffset, 8,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_POSITION,
        XmNleftPosition, 54,
        XmNrightAttachment, XmATTACH_POSITION,
        XmNrightPosition, 84,
        NULL
    );
    XmStringFree(s_cancel);
    XtAddCallback(g_app.cancel_btn, XmNactivateCallback, on_cancel_cb, NULL);

    XtVaSetValues(g_app.form,
                  XmNdefaultButton, g_app.auth_btn,
                  XmNcancelButton, g_app.cancel_btn,
                  NULL);
    XtAddEventHandler(g_app.form, KeyPressMask, False, on_dialog_key_press, NULL);
}

/* --- D-Bus Subject & Agent Registration --- */
static void append_dict_sv_string(DBusMessageIter *dict, const char *key, const char *val)
{
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_sv_uint32(DBusMessageIter *dict, const char *key, uint32_t val)
{
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT32, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_sv_int32(DBusMessageIter *dict, const char *key, int32_t val)
{
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "i", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_sv_uint64(DBusMessageIter *dict, const char *key, uint64_t val)
{
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "t", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT64, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_polkit_subject(DBusMessageIter *parent, bool session_subj)
{
    DBusMessageIter st, dict;
    dbus_message_iter_open_container(parent, DBUS_TYPE_STRUCT, NULL, &st);
    if (session_subj) {
        const char *kind = "unix-session";
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &kind);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &dict);
        append_dict_sv_string(&dict, "session-id", g_app.session_id);
        dbus_message_iter_close_container(&st, &dict);
    } else {
        const char *kind = "unix-process";
        dbus_message_iter_append_basic(&st, DBUS_TYPE_STRING, &kind);
        dbus_message_iter_open_container(&st, DBUS_TYPE_ARRAY, "{sv}", &dict);
        append_dict_sv_uint32(&dict, "pid", (uint32_t)getpid());
        append_dict_sv_uint64(&dict, "start-time", g_app.proc_start_time);
        append_dict_sv_int32(&dict, "uid", (int32_t)getuid());
        dbus_message_iter_close_container(&st, &dict);
    }
    dbus_message_iter_close_container(parent, &st);
}

static bool get_dbus_string_property(const char *bus_name,
                                     const char *obj_path,
                                     const char *iface,
                                     const char *prop,
                                     char *out,
                                     size_t out_cap)
{
    if (!g_app.bus || !out || out_cap == 0) return false;
    out[0] = '\0';
    DBusMessage *pm = dbus_message_new_method_call(
        bus_name, obj_path, "org.freedesktop.DBus.Properties", "Get"
    );
    if (!pm) return false;
    dbus_message_append_args(pm, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *prep = dbus_connection_send_with_reply_and_block(g_app.bus, pm, 800, &err);
    dbus_message_unref(pm);
    dbus_error_free(&err);
    if (!prep) return false;

    bool ok = false;
    DBusMessageIter it, var;
    if (dbus_message_iter_init(prep, &it) &&
        dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &var);
        if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
            const char *val = NULL;
            dbus_message_iter_get_basic(&var, &val);
            if (val && val[0]) {
                snprintf(out, out_cap, "%s", val);
                ok = true;
            }
        } else if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRUCT) {
            /* (so) Display tuple on org.freedesktop.login1.User */
            DBusMessageIter st;
            dbus_message_iter_recurse(&var, &st);
            if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_STRING) {
                const char *val = NULL;
                dbus_message_iter_get_basic(&st, &val);
                if (val && val[0]) {
                    snprintf(out, out_cap, "%s", val);
                    ok = true;
                }
            }
        }
    }
    dbus_message_unref(prep);
    return ok;
}

static void discover_logind_session_id(void)
{
    const char *xdg_sid = getenv("XDG_SESSION_ID");
    if (xdg_sid && xdg_sid[0]) {
        snprintf(g_app.session_id, sizeof(g_app.session_id), "%s", xdg_sid);
        return;
    }
    if (!g_app.bus || g_app.use_session_bus) return;

    DBusMessage *m = dbus_message_new_method_call(
        "org.freedesktop.login1",
        "/org/freedesktop/login1",
        "org.freedesktop.login1.Manager",
        "GetSessionByPID"
    );
    if (m) {
        uint32_t pid = (uint32_t)getpid();
        dbus_message_append_args(m, DBUS_TYPE_UINT32, &pid, DBUS_TYPE_INVALID);
        DBusError err;
        dbus_error_init(&err);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_app.bus, m, 800, &err);
        dbus_message_unref(m);
        if (rep) {
            const char *obj_path = NULL;
            if (dbus_message_get_args(rep, &err, DBUS_TYPE_OBJECT_PATH, &obj_path, DBUS_TYPE_INVALID) &&
                obj_path && obj_path[0]) {
                char sid[128] = {0};
                char sclass[64] = {0};
                (void)get_dbus_string_property("org.freedesktop.login1", obj_path,
                                               "org.freedesktop.login1.Session", "Id",
                                               sid, sizeof(sid));
                (void)get_dbus_string_property("org.freedesktop.login1", obj_path,
                                               "org.freedesktop.login1.Session", "Class",
                                               sclass, sizeof(sclass));
                if (sid[0] && strncmp(sclass, "manager", 7) != 0) {
                    snprintf(g_app.session_id, sizeof(g_app.session_id), "%s", sid);
                    dbus_error_free(&err);
                    dbus_message_unref(rep);
                    return;
                }
            }
            dbus_message_unref(rep);
        }
        dbus_error_free(&err);
    }

    /* When launched inside systemd --user (Class=manager / manager-early), adopt the
     * user's primary login1 Display session so pkexec/polkitd matches user sessions. */
    char disp_sid[128] = {0};
    if (get_dbus_string_property("org.freedesktop.login1",
                                 "/org/freedesktop/login1/user/self",
                                 "org.freedesktop.login1.User",
                                 "Display",
                                 disp_sid,
                                 sizeof(disp_sid)) && disp_sid[0]) {
        snprintf(g_app.session_id, sizeof(g_app.session_id), "%s", disp_sid);
    }
}

static bool call_register_subject(bool session_subj)
{
    DBusMessage *msg = dbus_message_new_method_call(
        POLKIT_BUS_NAME,
        POLKIT_AUTH_PATH,
        POLKIT_AUTH_IFACE,
        "RegisterAuthenticationAgent"
    );
    if (!msg) return false;

    const char *loc = setlocale(LC_MESSAGES, NULL);
    if (!loc || !loc[0]) loc = "en_US.UTF-8";
    const char *obj_path = CK_AGENT_OBJ_PATH;

    DBusMessageIter it;
    dbus_message_iter_init_append(msg, &it);
    append_polkit_subject(&it, session_subj);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &loc);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &obj_path);

    DBusError err;
    dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_app.bus, msg, 3000, &err);
    dbus_message_unref(msg);
    if (!rep) {
        dbus_error_free(&err);
        return false;
    }
    dbus_message_unref(rep);
    g_app.registered = true;
    g_app.use_session_subject = session_subj;
    return true;
}

static bool register_polkit_agent(void)
{
    g_app.proc_start_time = ck_polkit_read_proc_start_time(getpid());
    discover_logind_session_id();
    if (g_app.session_id[0] && call_register_subject(true)) {
        return true;
    }
    return call_register_subject(false);
}

static void unregister_polkit_agent(void)
{
    if (!g_app.bus || !g_app.registered) return;
    DBusMessage *msg = dbus_message_new_method_call(
        POLKIT_BUS_NAME,
        POLKIT_AUTH_PATH,
        POLKIT_AUTH_IFACE,
        "UnregisterAuthenticationAgent"
    );
    if (!msg) return;
    const char *obj_path = CK_AGENT_OBJ_PATH;
    DBusMessageIter it;
    dbus_message_iter_init_append(msg, &it);
    append_polkit_subject(&it, g_app.use_session_subject);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &obj_path);

    DBusError err;
    dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_app.bus, msg, 1000, &err);
    dbus_message_unref(msg);
    if (rep) dbus_message_unref(rep);
    dbus_error_free(&err);
    g_app.registered = false;
}

static int parse_polkit_identities(DBusMessageIter *arr_it,
                                   CkPolkitIdentity *out_ids,
                                   int max_ids)
{
    int count = 0;
    while (dbus_message_iter_get_arg_type(arr_it) == DBUS_TYPE_STRUCT && count < max_ids) {
        DBusMessageIter st_it;
        dbus_message_iter_recurse(arr_it, &st_it);
        if (dbus_message_iter_get_arg_type(&st_it) == DBUS_TYPE_STRING) {
            const char *kind = NULL;
            dbus_message_iter_get_basic(&st_it, &kind);
            if (kind && strcmp(kind, "unix-user") == 0 && dbus_message_iter_next(&st_it) &&
                dbus_message_iter_get_arg_type(&st_it) == DBUS_TYPE_ARRAY) {
                DBusMessageIter dict_it;
                dbus_message_iter_recurse(&st_it, &dict_it);
                bool got_uid = false;
                uint32_t uid_val = 0;
                while (dbus_message_iter_get_arg_type(&dict_it) == DBUS_TYPE_DICT_ENTRY) {
                    DBusMessageIter ent_it;
                    dbus_message_iter_recurse(&dict_it, &ent_it);
                    if (dbus_message_iter_get_arg_type(&ent_it) == DBUS_TYPE_STRING) {
                        const char *k = NULL;
                        dbus_message_iter_get_basic(&ent_it, &k);
                        if (k && strcmp(k, "uid") == 0 && dbus_message_iter_next(&ent_it) &&
                            dbus_message_iter_get_arg_type(&ent_it) == DBUS_TYPE_VARIANT) {
                            DBusMessageIter v_it;
                            dbus_message_iter_recurse(&ent_it, &v_it);
                            int vt = dbus_message_iter_get_arg_type(&v_it);
                            if (vt == DBUS_TYPE_UINT32) {
                                dbus_message_iter_get_basic(&v_it, &uid_val);
                                got_uid = true;
                            } else if (vt == DBUS_TYPE_INT32) {
                                int32_t sv = 0;
                                dbus_message_iter_get_basic(&v_it, &sv);
                                if (sv >= 0) {
                                    uid_val = (uint32_t)sv;
                                    got_uid = true;
                                }
                            }
                        }
                    }
                    dbus_message_iter_next(&dict_it);
                }
                if (got_uid) {
                    struct passwd *pw = getpwuid((uid_t)uid_val);
                    if (pw && pw->pw_name && pw->pw_name[0]) {
                        out_ids[count].uid = uid_val;
                        snprintf(out_ids[count].username, sizeof(out_ids[count].username), "%s", pw->pw_name);
                        snprintf(out_ids[count].gecos, sizeof(out_ids[count].gecos), "%s",
                                 (pw->pw_gecos && pw->pw_gecos[0]) ? pw->pw_gecos : pw->pw_name);
                        char *comma = strchr(out_ids[count].gecos, ',');
                        if (comma) *comma = '\0';
                        ++count;
                    }
                }
            }
        }
        dbus_message_iter_next(arr_it);
    }
    return count;
}

static DBusHandlerResult on_agent_dbus_message(DBusConnection *conn,
                                               DBusMessage *msg,
                                               void *user_data)
{
    (void)user_data;

    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            dbus_message_append_args(rep, DBUS_TYPE_STRING, &s_agent_introspect_xml, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    if (dbus_message_is_method_call(msg, POLKIT_AGENT_IFACE, "CancelAuthentication")) {
        const char *cookie = NULL;
        DBusError err;
        dbus_error_init(&err);
        if (dbus_message_get_args(msg, &err, DBUS_TYPE_STRING, &cookie, DBUS_TYPE_INVALID)) {
            if (g_app.pending_call && cookie && strcmp(cookie, g_app.cookie) == 0) {
                finish_pending_auth(false, true, "Authentication cancelled by PolicyKit");
            }
        }
        dbus_error_free(&err);
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    if (dbus_message_is_method_call(msg, POLKIT_AGENT_IFACE, "BeginAuthentication")) {
        if (g_app.pending_call) {
            DBusMessage *busy = dbus_message_new_error(
                msg,
                "org.freedesktop.PolicyKit1.Error.Failed",
                "An authentication dialog is already active"
            );
            if (busy) {
                dbus_connection_send(conn, busy, NULL);
                dbus_message_unref(busy);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        DBusMessageIter it;
        const char *action_id = NULL, *message = NULL, *icon_name = NULL, *cookie = NULL;
        if (!dbus_message_iter_init(msg, &it) ||
            dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) {
            goto bad_args;
        }
        dbus_message_iter_get_basic(&it, &action_id);
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) goto bad_args;
        dbus_message_iter_get_basic(&it, &message);
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) goto bad_args;
        dbus_message_iter_get_basic(&it, &icon_name);
        (void)icon_name;
        /* Skip details a{ss} */
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) goto bad_args;
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_STRING) goto bad_args;
        dbus_message_iter_get_basic(&it, &cookie);
        if (!dbus_message_iter_next(&it) || dbus_message_iter_get_arg_type(&it) != DBUS_TYPE_ARRAY) goto bad_args;

        DBusMessageIter id_arr;
        dbus_message_iter_recurse(&it, &id_arr);
        g_app.identity_count = parse_polkit_identities(&id_arr, g_app.identities, CK_POLKIT_MAX_IDENTITIES);
        g_app.selected_identity = ck_polkit_select_default_identity(
            g_app.identities, g_app.identity_count, getuid()
        );

        if (g_app.selected_identity < 0 || !cookie || !cookie[0]) {
            DBusMessage *no_id = dbus_message_new_error(
                msg,
                "org.freedesktop.PolicyKit1.Error.Failed",
                "No usable unix-user identity supplied for authentication"
            );
            if (no_id) {
                dbus_connection_send(conn, no_id, NULL);
                dbus_message_unref(no_id);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        snprintf(g_app.action_id, sizeof(g_app.action_id), "%s", action_id ? action_id : "");
        snprintf(g_app.message, sizeof(g_app.message), "%s",
                 (message && message[0]) ? message : "Authentication is required to perform this action.");
        snprintf(g_app.cookie, sizeof(g_app.cookie), "%s", cookie);
        g_app.attempts = 0;
        g_app.pending_call = dbus_message_ref(msg);

        char act_line[320];
        snprintf(act_line, sizeof(act_line), "Action:  %s", g_app.action_id);
        char usr_line[320];
        snprintf(usr_line, sizeof(usr_line), "Identity:  %s (UID %u)",
                 g_app.identities[g_app.selected_identity].username,
                 g_app.identities[g_app.selected_identity].uid);

        set_xm_label(g_app.msg_lbl, g_app.message);
        set_xm_label(g_app.action_lbl, act_line);
        set_xm_label(g_app.user_lbl, usr_line);
        set_xm_label(g_app.prompt_lbl, "Password:");
        set_xm_label(g_app.status_lbl, " ");
        clear_secret_field();

        center_and_show_dialog();
        if (!start_helper_for_current_request()) {
            finish_pending_auth(false, false, "Unable to launch polkit-agent-helper-1");
        }
        return DBUS_HANDLER_RESULT_HANDLED;

bad_args:
        {
            DBusMessage *berr = dbus_message_new_error(
                msg, DBUS_ERROR_INVALID_ARGS, "Invalid BeginAuthentication arguments"
            );
            if (berr) {
                dbus_connection_send(conn, berr, NULL);
                dbus_message_unref(berr);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
    }

    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static void dbus_pump_timer_cb(XtPointer client, XtIntervalId *id)
{
    (void)client;
    (void)id;
    if (g_app.bus) {
        dbus_connection_read_write(g_app.bus, 0);
        while (dbus_connection_dispatch(g_app.bus) == DBUS_DISPATCH_DATA_REMAINS) {
            /* drain */
        }
        while (dbus_connection_get_dispatch_status(g_app.bus) == DBUS_DISPATCH_DATA_REMAINS) {
            dbus_connection_dispatch(g_app.bus);
        }
    }
    XtAppAddTimeOut(g_app.app_ctx, 35, dbus_pump_timer_cb, NULL);
}

static void on_dbus_fd_ready(XtPointer client, int *source, XtInputId *id)
{
    (void)client;
    (void)source;
    (void)id;
    if (!g_app.bus) return;
    dbus_connection_read_write(g_app.bus, 0);
    while (dbus_connection_get_dispatch_status(g_app.bus) == DBUS_DISPATCH_DATA_REMAINS) {
        dbus_connection_dispatch(g_app.bus);
    }
}

static void on_signal_pipe_ready(XtPointer client, int *source, XtInputId *id)
{
    (void)client;
    (void)source;
    (void)id;
    unsigned char buf[16];
    while (read(g_sig_pipe[0], buf, sizeof(buf)) > 0) {
        /* drain */
    }
    if (g_app.pending_call) {
        finish_pending_auth(false, true, "Authentication agent shutting down");
    }
    unregister_polkit_agent();
    XtAppSetExitFlag(g_app.app_ctx);
}

static void write_status_file(const char *path)
{
    if (!path || !path[0]) return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    FILE *fp = fopen(tmp, "w");
    if (!fp) return;
    Dl_info dli;
    memset(&dli, 0, sizeof(dli));
    const char *xm_so = (dladdr((const void *)XmCreateDialogShell, &dli) && dli.dli_fname)
                            ? dli.dli_fname
                            : "";
    int dumpable = -1;
#ifdef __linux__
    dumpable = prctl(PR_GET_DUMPABLE, 0, 0, 0, 0);
#endif
    fprintf(fp, "REGISTERED=%d\n", g_app.registered ? 1 : 0);
    fprintf(fp, "PID=%d\n", (int)getpid());
    fprintf(fp, "SUBJECT_KIND=%s\n", g_app.use_session_subject ? "unix-session" : "unix-process");
    fprintf(fp, "AGENT_PATH=%s\n", CK_AGENT_OBJ_PATH);
    fprintf(fp, "MOTIF_SO=%s\n", xm_so);
    fprintf(fp, "DUMPABLE=%d\n", dumpable);
    fclose(fp);
    (void)rename(tmp, path);
}

int main(int argc, char **argv)
{
    const char *status_file = NULL;
    bool check_register_only = false;

#ifdef __linux__
    /* Prevent core dumps or unprivileged ptrace from reading password memory */
    (void)prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
    setlocale(LC_ALL, "");

    int out_argc = 1;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--status-file") == 0 && i + 1 < argc) {
            status_file = argv[++i];
        } else if (strcmp(argv[i], "--check-register") == 0) {
            check_register_only = true;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: ck-polkit-agent [--status-file PATH] [--check-register]\n");
            return 0;
        } else {
            argv[out_argc++] = argv[i];
        }
    }
    argv[out_argc] = NULL;
    argc = out_argc;

    memset(&g_app, 0, sizeof(g_app));
    g_app.helper.read_fd = -1;
    g_app.helper.write_fd = -1;
    g_app.helper.child_pid = -1;
    g_app.selected_identity = -1;

    const char *bus_override = getenv("CK_POLKIT_BUS");
    g_app.use_session_bus = (bus_override && strcmp(bus_override, "session") == 0);

    DBusError derr;
    dbus_error_init(&derr);
    g_app.bus = dbus_bus_get(g_app.use_session_bus ? DBUS_BUS_SESSION : DBUS_BUS_SYSTEM, &derr);
    if (!g_app.bus) {
        fprintf(stderr, "ck-polkit-agent: failed to connect to D-Bus (%s): %s\n",
                g_app.use_session_bus ? "session" : "system",
                derr.message ? derr.message : "unknown");
        dbus_error_free(&derr);
        return 1;
    }
    dbus_connection_set_exit_on_disconnect(g_app.bus, FALSE);

    static const DBusObjectPathVTable vtable = {
        .unregister_function = NULL,
        .message_function = on_agent_dbus_message,
    };
    if (!dbus_connection_register_object_path(g_app.bus, CK_AGENT_OBJ_PATH, &vtable, NULL)) {
        fprintf(stderr, "ck-polkit-agent: failed to register object path %s\n", CK_AGENT_OBJ_PATH);
        return 1;
    }

    if (check_register_only) {
        if (!register_polkit_agent()) {
            fprintf(stderr, "ck-polkit-agent: RegisterAuthenticationAgent failed\n");
            return 1;
        }
        printf("REGISTERED=1 SUBJECT=%s PATH=%s\n",
               g_app.use_session_subject ? "unix-session" : "unix-process",
               CK_AGENT_OBJ_PATH);
        unregister_polkit_agent();
        return 0;
    }

    XtSetLanguageProc(NULL, NULL, NULL);
    Widget app_shell = XtVaAppInitialize(
        &g_app.app_ctx, "CkPolkitAgent", NULL, 0, &argc, argv, NULL,
        XmNmappedWhenManaged, False,
        XmNwidth, 1,
        XmNheight, 1,
        NULL
    );
    XtRealizeWidget(app_shell);

    g_app.dpy = XtDisplay(app_shell);
    XSetErrorHandler(ignore_nonfatal_xerror);
    g_app.root_win = DefaultRootWindow(g_app.dpy);
    g_app.atom_owner = XInternAtom(g_app.dpy, "_CK_POLKIT_AGENT_OWNER", False);
    g_app.atom_dialog_state = XInternAtom(g_app.dpy, "_DT_POLKIT_DIALOG_STATE", False);

    if (XGetSelectionOwner(g_app.dpy, g_app.atom_owner) != None) {
        /* Another ck-polkit-agent instance is already serving this display */
        return 0;
    }
    g_app.owner_win = XCreateSimpleWindow(g_app.dpy, g_app.root_win, -100, -100, 1, 1, 0, 0, 0);
    XSetSelectionOwner(g_app.dpy, g_app.atom_owner, g_app.owner_win, CurrentTime);
    XSync(g_app.dpy, False);

    if (!register_polkit_agent()) {
        fprintf(stderr, "ck-polkit-agent: warning: PolicyKit1 Authority not currently reachable\n");
        return 1;
    }

    build_auth_dialog(app_shell);
    publish_dialog_state(false);
    write_status_file(status_file);

    if (pipe2(g_sig_pipe, O_CLOEXEC | O_NONBLOCK) == 0) {
        signal(SIGHUP, SIG_IGN);
        signal(SIGINT, on_signal);
        signal(SIGTERM, on_signal);
        XtAppAddInput(g_app.app_ctx, g_sig_pipe[0], (XtPointer)XtInputReadMask,
                      on_signal_pipe_ready, NULL);
    }

    int dbus_fd = -1;
    if (dbus_connection_get_unix_fd(g_app.bus, &dbus_fd) && dbus_fd >= 0) {
        XtAppAddInput(g_app.app_ctx, dbus_fd, (XtPointer)XtInputReadMask,
                      on_dbus_fd_ready, NULL);
    }
    XtAppAddTimeOut(g_app.app_ctx, 35, dbus_pump_timer_cb, NULL);

    XtAppMainLoop(g_app.app_ctx);

    clear_secret_field();
    stop_helper_watch();
    unregister_polkit_agent();
    return 0;
}
