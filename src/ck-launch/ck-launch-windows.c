/*
 * ck-launch-windows.c - Dual Wayland (zwlr_foreign_toplevel_manager_v1) and
 *                       X11/XLibre (_NET_CLIENT_LIST / _NET_ACTIVE_WINDOW)
 *                       open-window discovery and focus activation.
 */

#define _GNU_SOURCE
#include "ck-launch-index.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifdef HAVE_WAYLAND_TOPLEVEL
#include <wayland-client.h>
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#endif

static void win_safe_copy(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_sz) len = dst_sz - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

#ifdef HAVE_WAYLAND_TOPLEVEL
typedef struct {
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char title[128];
    char app_id[96];
    bool minimized;
    bool activated;
    bool closed;
} WlTopEntry;

typedef struct {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct zwlr_foreign_toplevel_manager_v1 *mgr;
    int count;
    WlTopEntry entries[CK_LAUNCH_MAX_WINDOWS];
} WlTopCtx;

static void wl_ft_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *title) {
    (void)h;
    WlTopEntry *e = data;
    if (e && title) win_safe_copy(e->title, sizeof(e->title), title);
}

static void wl_ft_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *app_id) {
    (void)h;
    WlTopEntry *e = data;
    if (e && app_id) win_safe_copy(e->app_id, sizeof(e->app_id), app_id);
}

static void wl_ft_out_enter(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
    (void)data; (void)h; (void)o;
}

static void wl_ft_out_leave(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *o) {
    (void)data; (void)h; (void)o;
}

static void wl_ft_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *state) {
    (void)h;
    WlTopEntry *e = data;
    if (!e || !state) return;
    e->minimized = false;
    e->activated = false;
    uint32_t *p;
    wl_array_for_each(p, state) {
        if (*p == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) e->minimized = true;
        if (*p == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) e->activated = true;
    }
}

static void wl_ft_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
    (void)data; (void)h;
}

static void wl_ft_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h) {
    (void)h;
    WlTopEntry *e = data;
    if (e) e->closed = true;
}

static void wl_ft_parent(
    void *data,
    struct zwlr_foreign_toplevel_handle_v1 *h,
    struct zwlr_foreign_toplevel_handle_v1 *parent
) {
    (void)data; (void)h; (void)parent;
}

static const struct zwlr_foreign_toplevel_handle_v1_listener g_ft_listener = {
    .title        = wl_ft_title,
    .app_id       = wl_ft_app_id,
    .output_enter = wl_ft_out_enter,
    .output_leave = wl_ft_out_leave,
    .state        = wl_ft_state,
    .done         = wl_ft_done,
    .closed       = wl_ft_closed,
    .parent       = wl_ft_parent,
};

static void wl_mgr_toplevel(
    void *data,
    struct zwlr_foreign_toplevel_manager_v1 *mgr,
    struct zwlr_foreign_toplevel_handle_v1 *toplevel
) {
    (void)mgr;
    WlTopCtx *ctx = data;
    if (!ctx || ctx->count >= CK_LAUNCH_MAX_WINDOWS) {
        zwlr_foreign_toplevel_handle_v1_destroy(toplevel);
        return;
    }
    WlTopEntry *e = &ctx->entries[ctx->count++];
    memset(e, 0, sizeof(*e));
    e->handle = toplevel;
    zwlr_foreign_toplevel_handle_v1_add_listener(toplevel, &g_ft_listener, e);
}

static void wl_mgr_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *mgr) {
    (void)data; (void)mgr;
}

static const struct zwlr_foreign_toplevel_manager_v1_listener g_mgr_listener = {
    .toplevel = wl_mgr_toplevel,
    .finished = wl_mgr_finished,
};

static void wl_reg_global(
    void *data,
    struct wl_registry *reg,
    uint32_t name,
    const char *iface,
    uint32_t ver
) {
    WlTopCtx *ctx = data;
    if (strcmp(iface, zwlr_foreign_toplevel_manager_v1_interface.name) == 0) {
        uint32_t bind_ver = ver < 3 ? ver : 3;
        ctx->mgr = wl_registry_bind(reg, name, &zwlr_foreign_toplevel_manager_v1_interface, bind_ver);
        zwlr_foreign_toplevel_manager_v1_add_listener(ctx->mgr, &g_mgr_listener, ctx);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !ctx->seat) {
        ctx->seat = wl_registry_bind(reg, name, &wl_seat_interface, 1);
    }
}

static void wl_reg_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener g_reg_listener = {
    .global        = wl_reg_global,
    .global_remove = wl_reg_remove,
};

static void wl_ctx_close(WlTopCtx *ctx) {
    if (!ctx) return;
    for (int i = 0; i < ctx->count; ++i) {
        if (ctx->entries[i].handle) {
            zwlr_foreign_toplevel_handle_v1_destroy(ctx->entries[i].handle);
        }
    }
    if (ctx->mgr) zwlr_foreign_toplevel_manager_v1_destroy(ctx->mgr);
    if (ctx->seat) wl_seat_destroy(ctx->seat);
    if (ctx->registry) wl_registry_destroy(ctx->registry);
    if (ctx->display) wl_display_disconnect(ctx->display);
}

static bool wl_ctx_connect(WlTopCtx *ctx) {
    memset(ctx, 0, sizeof(*ctx));
    const char *wd = getenv("WAYLAND_DISPLAY");
    if (!wd || !wd[0]) return false;
    ctx->display = wl_display_connect(NULL);
    if (!ctx->display) return false;
    ctx->registry = wl_display_get_registry(ctx->display);
    wl_registry_add_listener(ctx->registry, &g_reg_listener, ctx);
    wl_display_roundtrip(ctx->display);
    if (!ctx->mgr) {
        wl_ctx_close(ctx);
        return false;
    }
    wl_display_roundtrip(ctx->display);
    wl_display_roundtrip(ctx->display);
    return true;
}
#endif /* HAVE_WAYLAND_TOPLEVEL */

/* -------------------------------------------------------------------------
 * X11 / XLibre _NET_CLIENT_LIST & WM_STATE Window Discovery
 * ------------------------------------------------------------------------- */
static int g_x11_ignore_err(Display *dpy, XErrorEvent *ev) {
    (void)dpy; (void)ev;
    return 0;
}

static bool x11_get_utf8_prop(Display *dpy, Window w, Atom prop, Atom utf8_atom, char *out, size_t out_sz) {
    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, prop, 0, 256, False, AnyPropertyType,
                           &actual, &fmt, &nitems, &bytes_after, &data) != Success || !data) {
        return false;
    }
    bool ok = false;
    if (fmt == 8 && nitems > 0 && (actual == utf8_atom || actual == XA_STRING)) {
        size_t len = nitems < out_sz - 1 ? (size_t)nitems : out_sz - 1;
        memcpy(out, data, len);
        out[len] = '\0';
        ok = out[0] != '\0';
    }
    XFree(data);
    return ok;
}

static void x11_describe_window(Display *dpy, Window w, Atom net_wm_name, Atom utf8_str, CkLaunchItem *out_it) {
    memset(out_it, 0, sizeof(*out_it));
    out_it->kind = CK_ITEM_WINDOW;
    out_it->is_wayland_win = false;
    out_it->x11_window = (uint64_t)w;
    snprintf(out_it->id, sizeof(out_it->id), "x11.0x%lx", (unsigned long)w);
    win_safe_copy(out_it->category, sizeof(out_it->category), "Open Windows");

    if (!x11_get_utf8_prop(dpy, w, net_wm_name, utf8_str, out_it->title, sizeof(out_it->title))) {
        char *wm_name = NULL;
        if (XFetchName(dpy, w, &wm_name) && wm_name) {
            win_safe_copy(out_it->title, sizeof(out_it->title), wm_name);
            XFree(wm_name);
        }
    }

    XClassHint ch = {0};
    if (XGetClassHint(dpy, w, &ch)) {
        snprintf(out_it->subtitle, sizeof(out_it->subtitle), "Open Window (%s)",
                 ch.res_class ? ch.res_class : (ch.res_name ? ch.res_name : "X11"));
        snprintf(out_it->keywords, sizeof(out_it->keywords), "window switch %s %s",
                 ch.res_class ? ch.res_class : "", ch.res_name ? ch.res_name : "");
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
    } else {
        win_safe_copy(out_it->subtitle, sizeof(out_it->subtitle), "Open Window");
        win_safe_copy(out_it->keywords, sizeof(out_it->keywords), "window switch");
    }
}

static Window x11_find_wm_state_client(Display *dpy, Window w, Atom wm_state_atom, int depth) {
    if (depth > 3 || w == None) return None;
    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, w, wm_state_atom, 0, 2, False, wm_state_atom,
                           &actual, &fmt, &nitems, &after, &data) == Success && data) {
        XFree(data);
        if (actual == wm_state_atom && nitems >= 1) return w;
    }
    Window root = None, parent = None, *children = NULL;
    unsigned int nchildren = 0;
    if (!XQueryTree(dpy, w, &root, &parent, &children, &nchildren) || !children) {
        return None;
    }
    Window found = None;
    for (unsigned int i = 0; i < nchildren && found == None; ++i) {
        found = x11_find_wm_state_client(dpy, children[i], wm_state_atom, depth + 1);
    }
    XFree(children);
    return found;
}

int ck_launch_collect_windows(void *x11_dpy, uint64_t self_xid, CkLaunchItem *out_wins, int max_wins) {
    if (!out_wins || max_wins <= 0) return 0;
    int out_n = 0;

#ifdef HAVE_WAYLAND_TOPLEVEL
    WlTopCtx wl_ctx;
    if (wl_ctx_connect(&wl_ctx)) {
        for (int i = 0; i < wl_ctx.count && out_n < max_wins; ++i) {
            const WlTopEntry *e = &wl_ctx.entries[i];
            if (e->closed || !e->title[0]) continue;
            if (strcasecmp(e->app_id, "ck-launch") == 0 ||
                strcasecmp(e->app_id, "CkLaunch") == 0 ||
                strcmp(e->title, "CK-Core Quick Launch") == 0) {
                continue;
            }
            CkLaunchItem *it = &out_wins[out_n++];
            memset(it, 0, sizeof(*it));
            it->kind = CK_ITEM_WINDOW;
            it->is_wayland_win = true;
            it->wl_win_index = i;
            snprintf(it->id, sizeof(it->id), "wl.%d.%s", i, e->app_id);
            win_safe_copy(it->title, sizeof(it->title), e->title);
            snprintf(it->subtitle, sizeof(it->subtitle), "Open Window (%s%s)",
                     e->app_id[0] ? e->app_id : "Wayland",
                     e->minimized ? ", minimized" : "");
            snprintf(it->keywords, sizeof(it->keywords), "window switch %s", e->app_id);
            win_safe_copy(it->category, sizeof(it->category), "Open Windows");
        }
        wl_ctx_close(&wl_ctx);
        if (out_n > 0) return out_n;
    }
#endif

    Display *dpy = (Display *)x11_dpy;
    bool opened_local = false;
    if (!dpy) {
        dpy = XOpenDisplay(NULL);
        if (!dpy) return 0;
        opened_local = true;
    }

    int (*old_eh)(Display *, XErrorEvent *) = XSetErrorHandler(g_x11_ignore_err);
    Window root = DefaultRootWindow(dpy);
    Atom net_client_list = XInternAtom(dpy, "_NET_CLIENT_LIST", False);
    Atom net_wm_name = XInternAtom(dpy, "_NET_WM_NAME", False);
    Atom utf8_str = XInternAtom(dpy, "UTF8_STRING", False);
    Atom wm_state = XInternAtom(dpy, "WM_STATE", False);

    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, after = 0;
    unsigned char *prop = NULL;

    if (XGetWindowProperty(dpy, root, net_client_list, 0, 512, False, XA_WINDOW,
                           &actual, &fmt, &nitems, &after, &prop) == Success &&
        prop && actual == XA_WINDOW && fmt == 32 && nitems > 0) {
        Window *wins = (Window *)prop;
        for (unsigned long i = 0; i < nitems && out_n < max_wins; ++i) {
            if ((uint64_t)wins[i] == self_xid) continue;
            CkLaunchItem it;
            x11_describe_window(dpy, wins[i], net_wm_name, utf8_str, &it);
            if (!it.title[0] || strcmp(it.title, "CK-Core Quick Launch") == 0 ||
                strstr(it.subtitle, "FrontPanel") || strstr(it.subtitle, "dtwm-panel")) {
                continue;
            }
            out_wins[out_n++] = it;
        }
        XFree(prop);
    } else {
        if (prop) XFree(prop);
        Window r2 = None, p2 = None, *children = NULL;
        unsigned int nchildren = 0;
        if (XQueryTree(dpy, root, &r2, &p2, &children, &nchildren) && children) {
            for (unsigned int i = 0; i < nchildren && out_n < max_wins; ++i) {
                XWindowAttributes wa;
                if (!XGetWindowAttributes(dpy, children[i], &wa) || wa.override_redirect) continue;
                Window client = x11_find_wm_state_client(dpy, children[i], wm_state, 0);
                if (client == None || (uint64_t)client == self_xid) continue;
                CkLaunchItem it;
                x11_describe_window(dpy, client, net_wm_name, utf8_str, &it);
                if (!it.title[0] || strcmp(it.title, "CK-Core Quick Launch") == 0 ||
                    strstr(it.subtitle, "FrontPanel") || strstr(it.subtitle, "dtwm-panel")) {
                    continue;
                }
                out_wins[out_n++] = it;
            }
            XFree(children);
        }
    }

    XSetErrorHandler(old_eh);
    if (opened_local) XCloseDisplay(dpy);
    return out_n;
}

bool ck_launch_activate_window(void *x11_dpy, const CkLaunchItem *win_item) {
    if (!win_item || win_item->kind != CK_ITEM_WINDOW) return false;

#ifdef HAVE_WAYLAND_TOPLEVEL
    if (win_item->is_wayland_win) {
        WlTopCtx wl_ctx;
        if (wl_ctx_connect(&wl_ctx)) {
            bool activated = false;
            /* Match by exact title + app_id first, falling back to index */
            int target_idx = -1;
            for (int i = 0; i < wl_ctx.count; ++i) {
                if (!wl_ctx.entries[i].closed &&
                    strcmp(wl_ctx.entries[i].title, win_item->title) == 0) {
                    target_idx = i;
                    if (i == win_item->wl_win_index) break;
                }
            }
            if (target_idx < 0 && win_item->wl_win_index >= 0 && win_item->wl_win_index < wl_ctx.count) {
                target_idx = win_item->wl_win_index;
            }
            if (target_idx >= 0 && wl_ctx.seat && wl_ctx.entries[target_idx].handle) {
                zwlr_foreign_toplevel_handle_v1_activate(wl_ctx.entries[target_idx].handle, wl_ctx.seat);
                wl_display_roundtrip(wl_ctx.display);
                activated = true;
            }
            wl_ctx_close(&wl_ctx);
            if (activated) return true;
        }
    }
#endif

    if (win_item->x11_window == 0) return false;
    Display *dpy = (Display *)x11_dpy;
    bool opened_local = false;
    if (!dpy) {
        dpy = XOpenDisplay(NULL);
        if (!dpy) return false;
        opened_local = true;
    }

    int (*old_eh)(Display *, XErrorEvent *) = XSetErrorHandler(g_x11_ignore_err);
    Window root = DefaultRootWindow(dpy);
    Window target = (Window)win_item->x11_window;
    Atom net_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);

    XEvent xev;
    memset(&xev, 0, sizeof(xev));
    xev.xclient.type = ClientMessage;
    xev.xclient.window = target;
    xev.xclient.message_type = net_active;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = 2; /* Source indication: 2 = pager / user task-switcher */
    xev.xclient.data.l[1] = CurrentTime;
    xev.xclient.data.l[2] = 0;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &xev);

    XMapRaised(dpy, target);
    XSetInputFocus(dpy, target, RevertToPointerRoot, CurrentTime);
    XSync(dpy, False);

    XSetErrorHandler(old_eh);
    if (opened_local) XCloseDisplay(dpy);
    return true;
}
