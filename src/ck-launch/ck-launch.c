/*
 * ck-launch.c - Super / Alt+F2 Instant Motif Quick-Launcher for CK Core CDE
 *               (Wayland & X11/XLibre).
 */

#define _GNU_SOURCE
#include "ck-launch-index.h"
#include "../shared/about_dialog.h"
#include "../shared/session_utils.h"

#include <Xm/CutPaste.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/MwmUtil.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/Separator.h>
#include <Xm/TextF.h>
#include <Xm/Wayland.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/Xinerama.h>
#include <X11/keysym.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum {
    IPC_CMD_SHOW     = 1,
    IPC_CMD_TOGGLE   = 2,
    IPC_CMD_HIDE     = 3,
    IPC_CMD_RELOAD   = 4,
    IPC_CMD_ACTIVATE = 5,
    IPC_CMD_QUIT     = 6,
    IPC_CMD_SET_QUERY = 7
};

typedef struct {
    XtAppContext app_ctx;
    Display *dpy;
    int screen_num;
    Widget toplevel;
    Widget search_tf;
    Widget results_list;
    Widget count_lbl;
    Widget detail_lbl;

    Atom atom_sel;
    Atom atom_msg;
    Atom atom_query_prop;
    Atom atom_utf8;

    bool visible;
    bool suppress_tf_cb;

    CkLaunchCatalog catalog;
    int win_count;
    CkLaunchItem windows[CK_LAUNCH_MAX_WINDOWS];
    int match_count;
    CkLaunchMatch matches[CK_LAUNCH_MAX_RESULTS];
} CkLaunchApp;

static CkLaunchApp g_app;

static void set_xm_label(Widget w, const char *text) {
    if (!w) return;
    XmString xs = XmStringCreateLocalized((char *)(text ? text : ""));
    XtVaSetValues(w, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static const char *kind_badge(CkLaunchKind k) {
    switch (k) {
        case CK_ITEM_CALC:     return "[Calc]";
        case CK_ITEM_WINDOW:   return "[Win] ";
        case CK_ITEM_APP:      return "[App] ";
        case CK_ITEM_SETTINGS: return "[Set] ";
        case CK_ITEM_ACTION:   return "[CDE] ";
        default:               return "[App] ";
    }
}

static void center_launcher_on_active_monitor(void) {
    if (!g_app.dpy || !g_app.toplevel || !XtIsRealized(g_app.toplevel)) return;

    Dimension ww = 620, wh = 390;
    XtVaGetValues(g_app.toplevel, XmNwidth, &ww, XmNheight, &wh, NULL);
    if (ww < 300) ww = 620;
    if (wh < 200) wh = 390;

    int mon_x = 0, mon_y = 0;
    int mon_w = DisplayWidth(g_app.dpy, g_app.screen_num);
    int mon_h = DisplayHeight(g_app.dpy, g_app.screen_num);

    Window root_ret = None, child_ret = None;
    int rx = mon_w / 2, ry = mon_h / 2, wx = 0, wy = 0;
    unsigned int mask = 0;
    XQueryPointer(g_app.dpy, DefaultRootWindow(g_app.dpy), &root_ret, &child_ret, &rx, &ry, &wx, &wy, &mask);

    int event_base = 0, error_base = 0;
    if (XineramaQueryExtension(g_app.dpy, &event_base, &error_base) && XineramaIsActive(g_app.dpy)) {
        int nscreens = 0;
        XineramaScreenInfo *si = XineramaQueryScreens(g_app.dpy, &nscreens);
        if (si && nscreens > 0) {
            for (int i = 0; i < nscreens; ++i) {
                if (rx >= si[i].x_org && rx < si[i].x_org + si[i].width &&
                    ry >= si[i].y_org && ry < si[i].y_org + si[i].height) {
                    mon_x = si[i].x_org;
                    mon_y = si[i].y_org;
                    mon_w = si[i].width;
                    mon_h = si[i].height;
                    break;
                }
            }
            XFree(si);
        }
    }

    Position nx = (Position)(mon_x + (mon_w - (int)ww) / 2);
    Position ny = (Position)(mon_y + (mon_h - (int)wh) / 3);
    if (nx < mon_x + 16) nx = (Position)(mon_x + 16);
    if (ny < mon_y + 24) ny = (Position)(mon_y + 24);

    XtVaSetValues(g_app.toplevel, XmNx, nx, XmNy, ny, NULL);
    XMoveWindow(g_app.dpy, XtWindow(g_app.toplevel), nx, ny);
}

static void update_detail_for_selection(int idx_0based) {
    if (idx_0based < 0 || idx_0based >= g_app.match_count) {
        set_xm_label(g_app.detail_lbl, "Type to search XDG apps, open windows, CDE settings, or math (= 2+2)");
        return;
    }
    const CkLaunchItem *it = &g_app.matches[idx_0based].item;
    char detail[384];
    if (it->kind == CK_ITEM_CALC) {
        snprintf(detail, sizeof(detail), "Result: %s   (Press Enter to copy to clipboard)", it->exec_cmd);
    } else if (it->kind == CK_ITEM_WINDOW) {
        snprintf(detail, sizeof(detail), "%s  --  Press Enter to raise & focus window", it->subtitle);
    } else {
        snprintf(detail, sizeof(detail), "[%s] %s   |   Cmd: %.160s",
                 it->category[0] ? it->category : "Application",
                 it->subtitle[0] ? it->subtitle : it->title,
                 it->exec_cmd);
    }
    set_xm_label(g_app.detail_lbl, detail);
}

static void refresh_results(const char *query_text) {
    g_app.match_count = ck_launch_query(
        &g_app.catalog,
        g_app.windows,
        g_app.win_count,
        query_text ? query_text : "",
        g_app.matches,
        CK_LAUNCH_MAX_RESULTS
    );

    XmListDeleteAllItems(g_app.results_list);
    if (g_app.match_count <= 0) {
        XmString empty_xs = XmStringCreateLocalized("   (No matching applications, windows, or actions)");
        XmListAddItemUnselected(g_app.results_list, empty_xs, 0);
        XmStringFree(empty_xs);
        set_xm_label(g_app.count_lbl, "0 matches");
        update_detail_for_selection(-1);
        return;
    }

    XmString *xitems = calloc((size_t)g_app.match_count, sizeof(XmString));
    if (!xitems) return;

    for (int i = 0; i < g_app.match_count; ++i) {
        const CkLaunchItem *it = &g_app.matches[i].item;
        char row[256];
        if (it->subtitle[0]) {
            snprintf(row, sizeof(row), "%s %-32.32s  --  %.96s",
                     kind_badge(it->kind), it->title, it->subtitle);
        } else {
            snprintf(row, sizeof(row), "%s %s", kind_badge(it->kind), it->title);
        }
        xitems[i] = XmStringCreateLocalized(row);
    }

    XmListAddItemsUnselected(g_app.results_list, xitems, g_app.match_count, 1);
    for (int i = 0; i < g_app.match_count; ++i) {
        XmStringFree(xitems[i]);
    }
    free(xitems);

    XmListSelectPos(g_app.results_list, 1, False);
    XmListSetPos(g_app.results_list, 1);

    char cnt[64];
    snprintf(cnt, sizeof(cnt), "%d match%s", g_app.match_count, g_app.match_count == 1 ? "" : "es");
    set_xm_label(g_app.count_lbl, cnt);
    update_detail_for_selection(0);
}

static void copy_text_to_clipboard(const char *txt) {
    if (!txt || !txt[0] || !g_app.dpy || !g_app.toplevel || !XtIsRealized(g_app.toplevel)) return;

    long item_id = 0;
    XmString clip_label = XmStringCreateLocalized("ck-launch");
    Window win = XtWindow(g_app.toplevel);
    if (XmClipboardStartCopy(g_app.dpy, win, clip_label, CurrentTime, NULL, NULL, &item_id) == XmClipboardSuccess) {
        XmClipboardCopy(g_app.dpy, win, item_id, "STRING", (XtPointer)txt, (unsigned long)strlen(txt), 0, NULL);
        XmClipboardCopy(g_app.dpy, win, item_id, "UTF8_STRING", (XtPointer)txt, (unsigned long)strlen(txt), 0, NULL);
        XmClipboardEndCopy(g_app.dpy, win, item_id);
    }
    XmStringFree(clip_label);

    /* If running under Wayland and wl-copy is present, mirror onto native Wayland clipboard too */
    if (getenv("WAYLAND_DISPLAY") && access("/usr/bin/wl-copy", X_OK) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            execl("/usr/bin/wl-copy", "wl-copy", "--", txt, (char *)NULL);
            _exit(0);
        }
    }
}

static void hide_launcher(void) {
    if (!g_app.toplevel || !XtIsRealized(g_app.toplevel)) return;
    g_app.visible = false;
    XWithdrawWindow(g_app.dpy, XtWindow(g_app.toplevel), g_app.screen_num);
    XFlush(g_app.dpy);
}

static void show_launcher(bool reset_query) {
    if (!g_app.toplevel || !XtIsRealized(g_app.toplevel)) return;
    uint64_t self_xid = (uint64_t)XtWindow(g_app.toplevel);
    g_app.win_count = ck_launch_collect_windows(g_app.dpy, self_xid, g_app.windows, CK_LAUNCH_MAX_WINDOWS);

    if (reset_query && g_app.search_tf) {
        g_app.suppress_tf_cb = true;
        XmTextFieldSetString(g_app.search_tf, "");
        g_app.suppress_tf_cb = false;
    }

    char *q = g_app.search_tf ? XmTextFieldGetString(g_app.search_tf) : NULL;
    refresh_results(q ? q : "");
    if (q) XtFree(q);

    center_launcher_on_active_monitor();
    XtMapWidget(g_app.toplevel);
    XMapRaised(g_app.dpy, XtWindow(g_app.toplevel));
    g_app.visible = true;

    /* Activate self via _NET_ACTIVE_WINDOW so both dtwm and dtwm-wayland grant keyboard focus */
    Atom net_active = XInternAtom(g_app.dpy, "_NET_ACTIVE_WINDOW", False);
    XEvent xev;
    memset(&xev, 0, sizeof(xev));
    xev.xclient.type = ClientMessage;
    xev.xclient.window = XtWindow(g_app.toplevel);
    xev.xclient.message_type = net_active;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = 2;
    xev.xclient.data.l[1] = CurrentTime;
    XSendEvent(g_app.dpy, DefaultRootWindow(g_app.dpy), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &xev);

    XSetInputFocus(g_app.dpy, XtWindow(g_app.toplevel), RevertToPointerRoot, CurrentTime);
    if (g_app.search_tf) {
        XmProcessTraversal(g_app.search_tf, XmTRAVERSE_CURRENT);
    }
    XFlush(g_app.dpy);
}

static int current_selected_index_0based(void) {
    int *pos_list = NULL;
    int pos_cnt = 0;
    int idx = 0;
    if (XmListGetSelectedPos(g_app.results_list, &pos_list, &pos_cnt) && pos_cnt > 0 && pos_list) {
        idx = pos_list[0] - 1;
        XtFree((char *)pos_list);
    }
    if (idx < 0 || idx >= g_app.match_count) return -1;
    return idx;
}

static void activate_selected_match(void) {
    int idx = current_selected_index_0based();
    if (idx < 0) return;

    CkLaunchItem chosen = g_app.matches[idx].item;
    if (chosen.kind == CK_ITEM_CALC) {
        copy_text_to_clipboard(chosen.exec_cmd);
        hide_launcher();
        return;
    }

    if (chosen.kind == CK_ITEM_WINDOW) {
        hide_launcher();
        ck_launch_activate_window(g_app.dpy, &chosen);
    } else {
        char *act_tok = NULL;
        Window src_win = (g_app.toplevel && XtIsRealized(g_app.toplevel))
                             ? XtWindow(g_app.toplevel)
                             : None;
        (void)XmWaylandRequestActivationToken(
            g_app.dpy, src_win, chosen.id[0] ? chosen.id : chosen.title, &act_tok
        );
        hide_launcher();
        ck_launch_spawn_item_with_token(&chosen, act_tok);
        if (act_tok) XtFree(act_tok);
    }
}

static void search_changed_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)client_data; (void)call_data;
    if (g_app.suppress_tf_cb) return;
    char *q = XmTextFieldGetString(w);
    refresh_results(q ? q : "");
    if (q) XtFree(q);
}

static void search_activate_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    activate_selected_match();
}

static void list_select_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs && cbs->item_position >= 1) {
        update_detail_for_selection(cbs->item_position - 1);
    }
}

static void list_dblclick_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    activate_selected_match();
}

static void open_btn_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    activate_selected_match();
}

static void reload_btn_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    if (access("/usr/dt/bin/dtappintegrate", X_OK) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            execl("/usr/dt/bin/dtappintegrate", "dtappintegrate", "--xdg", (char *)NULL);
            _exit(0);
        }
        int st = 0;
        (void)waitpid(pid, &st, 0);
    }
    ck_launch_catalog_load(&g_app.catalog);
    uint64_t self_xid = XtIsRealized(g_app.toplevel) ? (uint64_t)XtWindow(g_app.toplevel) : 0;
    g_app.win_count = ck_launch_collect_windows(g_app.dpy, self_xid, g_app.windows, CK_LAUNCH_MAX_WINDOWS);
    char *q = XmTextFieldGetString(g_app.search_tf);
    refresh_results(q ? q : "");
    if (q) XtFree(q);
}

static void about_btn_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    static Widget about_shell = NULL;
    if (about_shell && XtIsWidget(about_shell)) {
        XtPopup(about_shell, XtGrabNone);
        return;
    }
    Widget nb = about_dialog_build(g_app.toplevel, "aboutLaunch", "About Quick Launch", &about_shell);
    if (nb) {
        about_add_standard_pages(
            nb, 1, "Quick Launch", "CK-Core Quick Launch (ck-launch)",
            "Super / Alt+F2 Instant Application, Open-Window,\n"
            "CDE Settings & Calculator Launcher for Wayland and X11.",
            True
        );
    }
    if (about_shell) XtPopup(about_shell, XtGrabNone);
}

static void close_btn_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    hide_launcher();
}

static void wm_delete_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    hide_launcher();
}

static void move_list_selection(int delta) {
    if (g_app.match_count <= 0) return;
    int cur = current_selected_index_0based();
    if (cur < 0) cur = 0;
    int next = cur + delta;
    if (next < 0) next = 0;
    if (next >= g_app.match_count) next = g_app.match_count - 1;
    int pos1 = next + 1;
    XmListSelectPos(g_app.results_list, pos1, False);

    /* Ensure the newly selected item stays scrolled into view */
    int top = 1, vis = 8;
    XtVaGetValues(g_app.results_list, XmNtopItemPosition, &top, XmNvisibleItemCount, &vis, NULL);
    if (vis < 1) vis = 8;
    if (pos1 < top) {
        XmListSetPos(g_app.results_list, pos1);
    } else if (pos1 >= top + vis) {
        XmListSetBottomPos(g_app.results_list, pos1);
    }
    update_detail_for_selection(next);
}

static void key_nav_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)w; (void)client_data;
    if (!ev || ev->type != KeyPress) return;
    KeySym ks = XLookupKeysym(&ev->xkey, 0);
    if (ks == XK_Escape) {
        *cont = False;
        hide_launcher();
    } else if (ks == XK_Down) {
        *cont = False;
        move_list_selection(+1);
    } else if (ks == XK_Up) {
        *cont = False;
        move_list_selection(-1);
    } else if (ks == XK_Page_Down) {
        *cont = False;
        move_list_selection(+6);
    } else if (ks == XK_Page_Up) {
        *cont = False;
        move_list_selection(-6);
    } else if (ks == XK_Return || ks == XK_KP_Enter) {
        *cont = False;
        activate_selected_match();
    }
}

static void ipc_client_msg_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)w; (void)client_data; (void)cont;
    if (!ev || ev->type != ClientMessage) return;
    if (ev->xclient.message_type != g_app.atom_msg) return;

    long cmd = ev->xclient.data.l[0];
    switch (cmd) {
        case IPC_CMD_SHOW:
            show_launcher(true);
            break;
        case IPC_CMD_TOGGLE:
            if (g_app.visible) {
                hide_launcher();
            } else {
                show_launcher(true);
            }
            break;
        case IPC_CMD_HIDE:
            hide_launcher();
            break;
        case IPC_CMD_RELOAD:
            ck_launch_catalog_load(&g_app.catalog);
            if (g_app.visible) show_launcher(false);
            break;
        case IPC_CMD_SET_QUERY: {
            Atom actual = None;
            int fmt = 0;
            unsigned long nitems = 0, after = 0;
            unsigned char *prop = NULL;
            if (XGetWindowProperty(g_app.dpy, XtWindow(g_app.toplevel), g_app.atom_query_prop,
                                   0, 256, False, AnyPropertyType,
                                   &actual, &fmt, &nitems, &after, &prop) == Success && prop) {
                char qbuf[256];
                size_t len = nitems < sizeof(qbuf) - 1 ? (size_t)nitems : sizeof(qbuf) - 1;
                memcpy(qbuf, prop, len);
                qbuf[len] = '\0';
                XFree(prop);
                if (!g_app.visible) show_launcher(false);
                g_app.suppress_tf_cb = true;
                XmTextFieldSetString(g_app.search_tf, qbuf);
                XmTextFieldSetInsertionPosition(g_app.search_tf, (XmTextPosition)strlen(qbuf));
                g_app.suppress_tf_cb = false;
                refresh_results(qbuf);
            }
            break;
        }
        case IPC_CMD_ACTIVATE:
            activate_selected_match();
            break;
        case IPC_CMD_QUIT:
            XtAppSetExitFlag(g_app.app_ctx);
            break;
        default:
            break;
    }
}

static bool send_ipc_to_existing(int cmd, const char *opt_query) {
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return false;

    Atom sel = XInternAtom(dpy, "_CK_LAUNCH_SINGLETON", False);
    Atom msg = XInternAtom(dpy, "_CK_LAUNCH_CMD", False);
    Atom qprop = XInternAtom(dpy, "_CK_LAUNCH_QUERY", False);
    Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);

    Window owner = XGetSelectionOwner(dpy, sel);
    if (owner == None) {
        XCloseDisplay(dpy);
        return false;
    }

    if (opt_query) {
        XChangeProperty(dpy, owner, qprop, utf8, 8, PropModeReplace,
                        (const unsigned char *)opt_query, (int)strlen(opt_query));
    }

    XEvent xev;
    memset(&xev, 0, sizeof(xev));
    xev.xclient.type = ClientMessage;
    xev.xclient.window = owner;
    xev.xclient.message_type = msg;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = cmd;
    XSendEvent(dpy, owner, False, NoEventMask, &xev);
    XSync(dpy, False);
    XCloseDisplay(dpy);
    return true;
}

static void build_ui(void) {
    /* MWM border-only framing for crisp 3D CDE launcher look */
    XtVaSetValues(
        g_app.toplevel,
        XmNtitle, "CK-Core Quick Launch",
        XmNiconName, "Quick Launch",
        XmNmwmDecorations, MWM_DECOR_BORDER | MWM_DECOR_TITLE | MWM_DECOR_MENU,
        XmNmwmFunctions, MWM_FUNC_MOVE | MWM_FUNC_CLOSE,
        XmNwidth, 640,
        XmNheight, 400,
        XmNminWidth, 480,
        XmNminHeight, 300,
        NULL
    );

    Widget outer_frame = XtVaCreateManagedWidget(
        "outerFrame", xmFrameWidgetClass, g_app.toplevel,
        XmNshadowType, XmSHADOW_OUT,
        XmNshadowThickness, 2,
        XmNmarginWidth, 10,
        XmNmarginHeight, 10,
        NULL
    );

    Widget form = XtVaCreateManagedWidget(
        "mainForm", xmFormWidgetClass, outer_frame,
        XmNfractionBase, 100,
        NULL
    );

    Widget hdr_lbl = XtVaCreateManagedWidget(
        "hdrLabel", xmLabelWidgetClass, form,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNalignment, XmALIGNMENT_BEGINNING,
        NULL
    );
    set_xm_label(hdr_lbl, "Quick Launch  --  Apps, Open Windows, Settings & Math");

    g_app.count_lbl = XtVaCreateManagedWidget(
        "countLabel", xmLabelWidgetClass, form,
        XmNtopAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNalignment, XmALIGNMENT_END,
        NULL
    );
    set_xm_label(g_app.count_lbl, "");

    g_app.search_tf = XtVaCreateManagedWidget(
        "searchField", xmTextFieldWidgetClass, form,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, hdr_lbl,
        XmNtopOffset, 6,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNmarginHeight, 5,
        XmNmarginWidth, 6,
        NULL
    );
    XtAddCallback(g_app.search_tf, XmNvalueChangedCallback, search_changed_cb, NULL);
    XtAddCallback(g_app.search_tf, XmNactivateCallback, search_activate_cb, NULL);
    XtAddEventHandler(g_app.search_tf, KeyPressMask, False, key_nav_eh, NULL);

    Widget btn_rc = XtVaCreateManagedWidget(
        "btnRow", xmRowColumnWidgetClass, form,
        XmNorientation, XmHORIZONTAL,
        XmNpacking, XmPACK_TIGHT,
        XmNspacing, 8,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    XmString xs_open = XmStringCreateLocalized("Open / Switch (Enter)");
    Widget btn_open = XtVaCreateManagedWidget("btnOpen", xmPushButtonWidgetClass, btn_rc,
                                              XmNlabelString, xs_open, NULL);
    XmStringFree(xs_open);
    XtAddCallback(btn_open, XmNactivateCallback, open_btn_cb, NULL);

    XmString xs_reload = XmStringCreateLocalized("Reload XDG Apps");
    Widget btn_reload = XtVaCreateManagedWidget("btnReload", xmPushButtonWidgetClass, btn_rc,
                                                XmNlabelString, xs_reload, NULL);
    XmStringFree(xs_reload);
    XtAddCallback(btn_reload, XmNactivateCallback, reload_btn_cb, NULL);

    XmString xs_about = XmStringCreateLocalized("About");
    Widget btn_about = XtVaCreateManagedWidget("btnAbout", xmPushButtonWidgetClass, btn_rc,
                                               XmNlabelString, xs_about, NULL);
    XmStringFree(xs_about);
    XtAddCallback(btn_about, XmNactivateCallback, about_btn_cb, NULL);

    XmString xs_close = XmStringCreateLocalized("Close (Esc)");
    Widget btn_close = XtVaCreateManagedWidget("btnClose", xmPushButtonWidgetClass, btn_rc,
                                               XmNlabelString, xs_close, NULL);
    XmStringFree(xs_close);
    XtAddCallback(btn_close, XmNactivateCallback, close_btn_cb, NULL);

    Widget sep = XtVaCreateManagedWidget(
        "bottomSep", xmSeparatorWidgetClass, form,
        XmNbottomAttachment, XmATTACH_WIDGET,
        XmNbottomWidget, btn_rc,
        XmNbottomOffset, 6,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    g_app.detail_lbl = XtVaCreateManagedWidget(
        "detailLabel", xmLabelWidgetClass, form,
        XmNbottomAttachment, XmATTACH_WIDGET,
        XmNbottomWidget, sep,
        XmNbottomOffset, 4,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNalignment, XmALIGNMENT_BEGINNING,
        NULL
    );
    set_xm_label(g_app.detail_lbl, "");

    Arg largs[8];
    int n = 0;
    XtSetArg(largs[n], XmNselectionPolicy, XmBROWSE_SELECT); n++;
    XtSetArg(largs[n], XmNvisibleItemCount, 10); n++;
    XtSetArg(largs[n], XmNlistSizePolicy, XmRESIZE_IF_POSSIBLE); n++;
    g_app.results_list = XmCreateScrolledList(form, "resultsList", largs, n);
    XtVaSetValues(
        XtParent(g_app.results_list),
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, g_app.search_tf,
        XmNtopOffset, 8,
        XmNbottomAttachment, XmATTACH_WIDGET,
        XmNbottomWidget, g_app.detail_lbl,
        XmNbottomOffset, 6,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    XtManageChild(g_app.results_list);
    XtAddCallback(g_app.results_list, XmNbrowseSelectionCallback, list_select_cb, NULL);
    XtAddCallback(g_app.results_list, XmNdefaultActionCallback, list_dblclick_cb, NULL);
    XtAddEventHandler(g_app.results_list, KeyPressMask, False, key_nav_eh, NULL);
}

int main(int argc, char **argv) {
    /* Fast headless CLI modes for scripting & automated Wayland/X11 tests */
    bool opt_toggle = false;
    bool opt_daemon = false;
    const char *opt_gui_query = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: ck-launch [--toggle | --daemon | --quit | --set-query <q> | --activate-selected |\n"
                   "                  --eval <expr> | --query <text> [--activate] | --list-windows]\n");
            return 0;
        } else if (strcmp(argv[i], "--eval") == 0 && i + 1 < argc) {
            char fmt[64];
            double val = 0.0;
            if (!ck_launch_eval_math(argv[i + 1], &val, fmt, sizeof(fmt))) return 1;
            printf("%s\n", fmt);
            return 0;
        } else if (strcmp(argv[i], "--list-windows") == 0) {
            CkLaunchItem wins[CK_LAUNCH_MAX_WINDOWS];
            int nw = ck_launch_collect_windows(NULL, 0, wins, CK_LAUNCH_MAX_WINDOWS);
            for (int w = 0; w < nw; ++w) {
                printf("%s\t%s\t%s\n", wins[w].id, wins[w].title, wins[w].subtitle);
            }
            return 0;
        } else if (strcmp(argv[i], "--query") == 0 && i + 1 < argc) {
            const char *q = argv[++i];
            bool do_act = (i + 1 < argc && strcmp(argv[i + 1], "--activate") == 0);
            CkLaunchCatalog cat;
            ck_launch_catalog_load(&cat);
            CkLaunchItem wins[CK_LAUNCH_MAX_WINDOWS];
            int nw = ck_launch_collect_windows(NULL, 0, wins, CK_LAUNCH_MAX_WINDOWS);
            CkLaunchMatch matches[CK_LAUNCH_MAX_RESULTS];
            int nm = ck_launch_query(&cat, wins, nw, q, matches, CK_LAUNCH_MAX_RESULTS);
            for (int m = 0; m < nm; ++m) {
                printf("%s\t%s\t%s\t%s\n",
                       kind_badge(matches[m].item.kind),
                       matches[m].item.title,
                       matches[m].item.subtitle,
                       matches[m].item.id);
            }
            if (do_act && nm > 0) {
                if (matches[0].item.kind == CK_ITEM_WINDOW) {
                    return ck_launch_activate_window(NULL, &matches[0].item) ? 0 : 1;
                } else if (matches[0].item.kind != CK_ITEM_CALC) {
                    return ck_launch_spawn_item(&matches[0].item) ? 0 : 1;
                }
            }
            return nm > 0 ? 0 : 1;
        } else if (strcmp(argv[i], "--toggle") == 0) {
            opt_toggle = true;
        } else if (strcmp(argv[i], "--daemon") == 0) {
            opt_daemon = true;
        } else if (strcmp(argv[i], "--quit") == 0) {
            return send_ipc_to_existing(IPC_CMD_QUIT, NULL) ? 0 : 0;
        } else if (strcmp(argv[i], "--set-query") == 0 && i + 1 < argc) {
            opt_gui_query = argv[++i];
            if (send_ipc_to_existing(IPC_CMD_SET_QUERY, opt_gui_query)) return 0;
        } else if (strcmp(argv[i], "--activate-selected") == 0) {
            return send_ipc_to_existing(IPC_CMD_ACTIVATE, NULL) ? 0 : 1;
        }
    }

    if (opt_toggle) {
        if (send_ipc_to_existing(IPC_CMD_TOGGLE, NULL)) return 0;
    } else if (!opt_daemon && !opt_gui_query) {
        if (send_ipc_to_existing(IPC_CMD_SHOW, NULL)) return 0;
    }

    XtSetLanguageProc(NULL, NULL, NULL);
    memset(&g_app, 0, sizeof(g_app));

    g_app.toplevel = XtVaAppInitialize(
        &g_app.app_ctx, "CkLaunch", NULL, 0, &argc, argv, NULL,
        XmNmappedWhenManaged, opt_daemon ? False : True,
        NULL
    );
    g_app.dpy = XtDisplay(g_app.toplevel);
    g_app.screen_num = DefaultScreen(g_app.dpy);

    ck_launch_catalog_load(&g_app.catalog);
    build_ui();

    XtRealizeWidget(g_app.toplevel);
    about_set_window_icon_ck_core(g_app.toplevel);

    Atom wm_delete = XmInternAtom(g_app.dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_delete, wm_delete_cb, NULL);

    g_app.atom_sel = XInternAtom(g_app.dpy, "_CK_LAUNCH_SINGLETON", False);
    g_app.atom_msg = XInternAtom(g_app.dpy, "_CK_LAUNCH_CMD", False);
    g_app.atom_query_prop = XInternAtom(g_app.dpy, "_CK_LAUNCH_QUERY", False);
    g_app.atom_utf8 = XInternAtom(g_app.dpy, "UTF8_STRING", False);

    XSetSelectionOwner(g_app.dpy, g_app.atom_sel, XtWindow(g_app.toplevel), CurrentTime);
    XtAddEventHandler(g_app.toplevel, NoEventMask, True, ipc_client_msg_eh, NULL);

    if (!opt_daemon) {
        show_launcher(true);
        if (opt_gui_query) {
            g_app.suppress_tf_cb = true;
            XmTextFieldSetString(g_app.search_tf, (char *)opt_gui_query);
            g_app.suppress_tf_cb = false;
            refresh_results(opt_gui_query);
        }
    }

    XtAppMainLoop(g_app.app_ctx);
    return 0;
}
