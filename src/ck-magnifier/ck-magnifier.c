/*
 * ck-magnifier: Companion X11 (XComposite / XFixes) cursor-tracking screen
 * magnifier for CK Core CDE (X11 / XLibre) sessions, linked against CK Core
 * Motif ABI 9.
 */

#define _GNU_SOURCE
#include <X11/Intrinsic.h>
#include <X11/Shell.h>
#include <X11/StringDefs.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/shape.h>

#include <Xm/HeaderBar.h>
#include <Xm/LabeledScale.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/StackLayout.h>
#include <Xm/Xm.h>

#include <errno.h>
#include <locale.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define MAG_MIN_ZOOM 100
#define MAG_MAX_ZOOM 400
#define MAG_STEP_ZOOM 25

enum {
    MAG_CMD_SET_ZOOM = 1,
    MAG_CMD_ZOOM_IN  = 2,
    MAG_CMD_ZOOM_OUT = 3,
    MAG_CMD_RESET    = 4,
    MAG_CMD_QUIT     = 5,
};

typedef struct {
    XtAppContext app;
    Display *dpy;
    int screen;
    Window root;
    int sw, sh;
    int depth;
    Visual *visual;

    Widget shell;
    Widget header_bar;
    Widget zoom_scale;
    bool daemon_mode;
    char self_exe[1024];

    Atom atom_sel;
    Atom atom_cmd;
    Atom atom_zoom;
    Atom atom_mwm_info;
    Atom atom_wm_req;
    Atom atom_a11y_state;

    bool has_composite;
    Window ipc_win;
    Window overlay_win;
    bool overlay_mapped;
    GC copy_gc;
    Pixmap base_bg_pixmap;
    Pixmap work_pixmap;
    int work_w, work_h;
    uint32_t *dst_pixels;
    XImage *dst_img;

    int zoom_pct;
    int last_ptr_x, last_ptr_y;
    XtIntervalId timer_id;
} MagApp;

static volatile sig_atomic_t g_quit_flag = 0;
static volatile bool g_xerror_trapped = false;
static XtSignalId g_sig_id = 0;

static void on_sig(int sig)
{
    (void)sig;
    g_quit_flag = 1;
    if (g_sig_id) {
        XtNoticeSignal(g_sig_id);
    }
}

static void apply_daemon_zoom(MagApp *m, int new_zoom);

static void on_xt_signal(XtPointer client, XtSignalId *id)
{
    MagApp *m = (MagApp *)client;
    (void)id;
    if (!m) return;
    if (m->daemon_mode) {
        apply_daemon_zoom(m, 100);
    }
    XtAppSetExitFlag(m->app);
}

static int trap_xerror(Display *dpy, XErrorEvent *ev)
{
    (void)dpy;
    (void)ev;
    g_xerror_trapped = true;
    return 0;
}

static int clamp_zoom(int z)
{
    if (z < MAG_MIN_ZOOM) return MAG_MIN_ZOOM;
    if (z > MAG_MAX_ZOOM) return MAG_MAX_ZOOM;
    return z;
}

static int read_root_zoom(Display *dpy, Window root, Atom atom_zoom)
{
    Atom act = None;
    int fmt = 0;
    unsigned long nitems = 0, rem = 0;
    unsigned char *data = NULL;
    int z = 100;
    if (XGetWindowProperty(dpy, root, atom_zoom, 0, 1, False, XA_CARDINAL,
                           &act, &fmt, &nitems, &rem, &data) == Success &&
        data && fmt == 32 && nitems >= 1) {
        z = (int)(*(unsigned long *)data);
    }
    if (data) XFree(data);
    return clamp_zoom(z);
}

static void notify_wm_or_root_zoom(MagApp *m)
{
    unsigned long val = (unsigned long)m->zoom_pct;
    XChangeProperty(m->dpy, m->root, m->atom_zoom, XA_CARDINAL, 32,
                    PropModeReplace, (const unsigned char *)&val, 1);

    /* Notify dtwm via _DT_WM_REQUEST if running */
    Atom act = None;
    int fmt = 0;
    unsigned long nitems = 0, rem = 0;
    unsigned char *prop = NULL;
    bool sent_wm = false;
    if (XGetWindowProperty(m->dpy, m->root, m->atom_mwm_info, 0, 2, False,
                           AnyPropertyType, &act, &fmt, &nitems, &rem, &prop) == Success &&
        prop && nitems >= 2) {
        Window wm_win = (Window)((unsigned long *)prop)[1];
        if (wm_win != None) {
            char req[96];
            int n = snprintf(req, sizeof(req), "f.set_accessibility zoom_pct=%d", m->zoom_pct);
            int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(trap_xerror);
            g_xerror_trapped = false;
            XChangeProperty(m->dpy, wm_win, m->atom_wm_req, XA_STRING, 8,
                            PropModeAppend, (const unsigned char *)req, n + 1);
            XSync(m->dpy, False);
            if (!g_xerror_trapped) sent_wm = true;
            XSetErrorHandler(old_h);
        }
    }
    if (prop) XFree(prop);

    if (!sent_wm) {
        /* Fallback when running without dtwm: update zoom_pct in _DT_ACCESSIBILITY_STATE */
        unsigned char *st_data = NULL;
        unsigned long st_n = 0;
        char updated[560];
        if (XGetWindowProperty(m->dpy, m->root, m->atom_a11y_state, 0, 256, False,
                               AnyPropertyType, &act, &fmt, &st_n, &rem, &st_data) == Success &&
            st_data && fmt == 8 && st_n > 0) {
            char cur[512];
            size_t cp = st_n < sizeof(cur) - 1 ? st_n : sizeof(cur) - 1;
            memcpy(cur, st_data, cp);
            cur[cp] = '\0';
            char *zp = strstr(cur, "zoom_pct=");
            if (zp) {
                *zp = '\0';
                snprintf(updated, sizeof(updated), "%szoom_pct=%d", cur, m->zoom_pct);
            } else {
                snprintf(updated, sizeof(updated), "%s zoom_pct=%d", cur, m->zoom_pct);
            }
        } else {
            snprintf(updated, sizeof(updated),
                     "sticky=0 latched=0 locked=0 slow=0 slow_ms=300 bounce=0 bounce_ms=300 "
                     "vbell=off vbell_count=0 reduced_motion=0 zoom_pct=%d",
                     m->zoom_pct);
        }
        if (st_data) XFree(st_data);
        XChangeProperty(m->dpy, m->root, m->atom_a11y_state, XA_STRING, 8,
                        PropModeReplace, (const unsigned char *)updated, (int)strlen(updated));
    }
    XFlush(m->dpy);
}

static void capture_base_background(MagApp *m)
{
    if (m->base_bg_pixmap == None) {
        m->base_bg_pixmap = XCreatePixmap(m->dpy, m->root,
                                          (unsigned int)m->sw, (unsigned int)m->sh,
                                          (unsigned int)m->depth);
    }
    XGCValues gcv;
    memset(&gcv, 0, sizeof(gcv));
    gcv.subwindow_mode = IncludeInferiors;
    GC rgc = XCreateGC(m->dpy, m->root, GCSubwindowMode, &gcv);
    XCopyArea(m->dpy, m->root, m->base_bg_pixmap, rgc, 0, 0,
              (unsigned int)m->sw, (unsigned int)m->sh, 0, 0);
    XFreeGC(m->dpy, rgc);
}

static void ensure_overlay_window(MagApp *m)
{
    if (m->overlay_win != None) return;

    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.override_redirect = True;
    swa.save_under = False;
    swa.background_pixel = BlackPixel(m->dpy, m->screen);
    m->overlay_win = XCreateWindow(
        m->dpy, m->root, 0, 0, (unsigned int)m->sw, (unsigned int)m->sh, 0,
        m->depth, InputOutput, m->visual,
        CWOverrideRedirect | CWSaveUnder | CWBackPixel, &swa);

    /* Make overlay 100% click-through via empty XFixes ShapeInput region */
    int fx_ev = 0, fx_err = 0;
    if (XFixesQueryExtension(m->dpy, &fx_ev, &fx_err)) {
        XserverRegion empty = XFixesCreateRegion(m->dpy, NULL, 0);
        XFixesSetWindowShapeRegion(m->dpy, m->overlay_win, ShapeInput, 0, 0, empty);
        XFixesDestroyRegion(m->dpy, empty);
    }

    m->copy_gc = XCreateGC(m->dpy, m->overlay_win, 0, NULL);
    m->dst_pixels = (uint32_t *)calloc((size_t)m->sw * (size_t)m->sh, sizeof(uint32_t));
    if (m->dst_pixels) {
        m->dst_img = XCreateImage(
            m->dpy, m->visual, (unsigned int)m->depth, ZPixmap, 0,
            (char *)m->dst_pixels, (unsigned int)m->sw, (unsigned int)m->sh,
            32, m->sw * 4);
    }
}

static void render_magnified_frame(MagApp *m)
{
    if (!m->daemon_mode || m->zoom_pct <= 100) return;
    ensure_overlay_window(m);
    if (!m->dst_img || !m->dst_pixels) return;

    Window root_ret = None, child_ret = None;
    int rx = m->sw / 2, ry = m->sh / 2, wx = 0, wy = 0;
    unsigned int mask = 0;
    if (!XQueryPointer(m->dpy, m->root, &root_ret, &child_ret, &rx, &ry, &wx, &wy, &mask)) {
        rx = m->last_ptr_x;
        ry = m->last_ptr_y;
    }
    m->last_ptr_x = rx;
    m->last_ptr_y = ry;

    int src_w = (m->sw * 100) / m->zoom_pct;
    int src_h = (m->sh * 100) / m->zoom_pct;
    if (src_w < 8) src_w = 8;
    if (src_h < 8) src_h = 8;
    if (src_w > m->sw) src_w = m->sw;
    if (src_h > m->sh) src_h = m->sh;

    int clamped_rx = rx < 0 ? 0 : (rx > m->sw ? m->sw : rx);
    int clamped_ry = ry < 0 ? 0 : (ry > m->sh ? m->sh : ry);
    /* Proportional anchor-matched panning so dst pixel (rx, ry) samples root
     * pixel (rx, ry), keeping XFixes click-through aligned 1:1 with the X11
     * hardware cursor across the entire screen at every zoom level. */
    int src_x = (int)(((int64_t)clamped_rx * (int64_t)(m->sw - src_w) + m->sw / 2) /
                      (m->sw > 0 ? m->sw : 1));
    int src_y = (int)(((int64_t)clamped_ry * (int64_t)(m->sh - src_h) + m->sh / 2) /
                      (m->sh > 0 ? m->sh : 1));
    if (src_x < 0) src_x = 0;
    if (src_y < 0) src_y = 0;
    if (src_x + src_w > m->sw) src_x = m->sw - src_w;
    if (src_y + src_h > m->sh) src_y = m->sh - src_h;

    if (m->work_pixmap == None || m->work_w != src_w || m->work_h != src_h) {
        if (m->work_pixmap != None) XFreePixmap(m->dpy, m->work_pixmap);
        m->work_pixmap = XCreatePixmap(m->dpy, m->root,
                                       (unsigned int)src_w, (unsigned int)src_h,
                                       (unsigned int)m->depth);
        m->work_w = src_w;
        m->work_h = src_h;
    }

    if (m->base_bg_pixmap != None) {
        XCopyArea(m->dpy, m->base_bg_pixmap, m->work_pixmap, m->copy_gc,
                  src_x, src_y, (unsigned int)src_w, (unsigned int)src_h, 0, 0);
    } else {
        XSetForeground(m->dpy, m->copy_gc, BlackPixel(m->dpy, m->screen));
        XFillRectangle(m->dpy, m->work_pixmap, m->copy_gc, 0, 0,
                       (unsigned int)src_w, (unsigned int)src_h);
    }

    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(trap_xerror);
    if (m->has_composite) {
        Window qroot = None, qparent = None, *children = NULL;
        unsigned int nchildren = 0;
        if (XQueryTree(m->dpy, m->root, &qroot, &qparent, &children, &nchildren) && children) {
            for (unsigned int i = 0; i < nchildren; ++i) {
                Window cw = children[i];
                if (cw == m->overlay_win || cw == m->ipc_win) continue;
                XWindowAttributes attr;
                g_xerror_trapped = false;
                if (!XGetWindowAttributes(m->dpy, cw, &attr) || g_xerror_trapped) continue;
                if (attr.map_state != IsViewable || attr.class != InputOutput) continue;

                int wx0 = attr.x;
                int wy0 = attr.y;
                int ww = attr.width + 2 * attr.border_width;
                int wh = attr.height + 2 * attr.border_width;
                int ix0 = wx0 > src_x ? wx0 : src_x;
                int iy0 = wy0 > src_y ? wy0 : src_y;
                int ix1 = (wx0 + ww) < (src_x + src_w) ? (wx0 + ww) : (src_x + src_w);
                int iy1 = (wy0 + wh) < (src_y + src_h) ? (wy0 + wh) : (src_y + src_h);
                if (ix1 <= ix0 || iy1 <= iy0) continue;

                g_xerror_trapped = false;
                Pixmap wpix = XCompositeNameWindowPixmap(m->dpy, cw);
                XSync(m->dpy, False);
                if (!g_xerror_trapped && wpix != None) {
                    XCopyArea(m->dpy, wpix, m->work_pixmap, m->copy_gc,
                              ix0 - wx0, iy0 - wy0,
                              (unsigned int)(ix1 - ix0), (unsigned int)(iy1 - iy0),
                              ix0 - src_x, iy0 - src_y);
                    XFreePixmap(m->dpy, wpix);
                }
            }
            XFree(children);
        }
    }

    g_xerror_trapped = false;
    XImage *src_img = XGetImage(m->dpy, m->work_pixmap, 0, 0,
                                (unsigned int)src_w, (unsigned int)src_h,
                                AllPlanes, ZPixmap);
    XSetErrorHandler(old_h);
    if (!src_img) return;

    /* Fast nearest-neighbor scaling from src_img (src_w x src_h) -> dst_img (sw x sh) */
    for (int dy = 0; dy < m->sh; ++dy) {
        int sy = (dy * src_h) / m->sh;
        if (sy >= src_h) sy = src_h - 1;
        for (int dx = 0; dx < m->sw; ++dx) {
            int sx = (dx * src_w) / m->sw;
            if (sx >= src_w) sx = src_w - 1;
            unsigned long px = XGetPixel(src_img, sx, sy);
            XPutPixel(m->dst_img, dx, dy, px);
        }
    }
    XDestroyImage(src_img);

    if (!m->overlay_mapped) {
        XMapRaised(m->dpy, m->overlay_win);
        m->overlay_mapped = true;
    } else {
        XRaiseWindow(m->dpy, m->overlay_win);
    }
    XPutImage(m->dpy, m->overlay_win, m->copy_gc, m->dst_img,
              0, 0, 0, 0, (unsigned int)m->sw, (unsigned int)m->sh);
    XFlush(m->dpy);
}

static void apply_daemon_zoom(MagApp *m, int new_zoom)
{
    new_zoom = clamp_zoom(new_zoom);
    bool was_unmagnified = (m->zoom_pct <= 100);
    m->zoom_pct = new_zoom;

    if (m->zoom_pct <= 100) {
        if (m->overlay_win != None && m->overlay_mapped) {
            XUnmapWindow(m->dpy, m->overlay_win);
            m->overlay_mapped = false;
        }
    } else {
        if (was_unmagnified && !m->overlay_mapped) {
            capture_base_background(m);
        }
        render_magnified_frame(m);
    }
    notify_wm_or_root_zoom(m);
}

static void on_daemon_tick(XtPointer client, XtIntervalId *id)
{
    MagApp *m = (MagApp *)client;
    (void)id;
    m->timer_id = 0;
    if (g_quit_flag) {
        apply_daemon_zoom(m, 100);
        XtAppSetExitFlag(m->app);
        return;
    }
    if (m->zoom_pct > 100) {
        render_magnified_frame(m);
    }
    m->timer_id = XtAppAddTimeOut(m->app, 33, on_daemon_tick, m);
}

static void on_ipc_event(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    MagApp *m = (MagApp *)client;
    (void)w;
    (void)cont;
    if (!ev) return;
    if (ev->type == SelectionClear && ev->xselectionclear.selection == m->atom_sel) {
        g_quit_flag = 1;
        return;
    }
    if (ev->type == ClientMessage && ev->xclient.message_type == m->atom_cmd) {
        long op = ev->xclient.data.l[0];
        long arg = ev->xclient.data.l[1];
        switch (op) {
        case MAG_CMD_SET_ZOOM:
            apply_daemon_zoom(m, (int)arg);
            break;
        case MAG_CMD_ZOOM_IN:
            apply_daemon_zoom(m, m->zoom_pct + MAG_STEP_ZOOM);
            break;
        case MAG_CMD_ZOOM_OUT:
            apply_daemon_zoom(m, m->zoom_pct - MAG_STEP_ZOOM);
            break;
        case MAG_CMD_RESET:
            apply_daemon_zoom(m, 100);
            break;
        case MAG_CMD_QUIT:
            apply_daemon_zoom(m, 100);
            g_quit_flag = 1;
            XtAppSetExitFlag(m->app);
            break;
        default:
            break;
        }
    }
}

static bool send_ipc_command(Display *dpy, Window root, Atom atom_sel, Atom atom_cmd,
                             long op, long arg)
{
    (void)root;
    Window owner = XGetSelectionOwner(dpy, atom_sel);
    if (owner == None) return false;
    XEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.xclient.type = ClientMessage;
    ev.xclient.window = owner;
    ev.xclient.message_type = atom_cmd;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = op;
    ev.xclient.data.l[1] = arg;
    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(trap_xerror);
    g_xerror_trapped = false;
    XSendEvent(dpy, owner, False, NoEventMask, &ev);
    XSync(dpy, False);
    XSetErrorHandler(old_h);
    return !g_xerror_trapped;
}

static void spawn_daemon_background(const char *self_exe, int initial_zoom)
{
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            char zbuf[32];
            snprintf(zbuf, sizeof(zbuf), "%d", clamp_zoom(initial_zoom));
            execl(self_exe, self_exe, "--daemon", "--zoom", zbuf, (char *)NULL);
            execlp("ck-magnifier", "ck-magnifier", "--daemon", "--zoom", zbuf, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
        }
    }
}

static int snap_zoom_step(int z)
{
    return clamp_zoom(((z + (MAG_STEP_ZOOM / 2)) / MAG_STEP_ZOOM) * MAG_STEP_ZOOM);
}

static void update_gui_subtitle(MagApp *m, int z)
{
    if (!m->header_bar) return;
    char buf[64];
    if (z <= 100) {
        snprintf(buf, sizeof(buf), "100%% (Normal)");
    } else {
        snprintf(buf, sizeof(buf), "%d%% (Active)", z);
    }
    XmString xs = XmStringCreateLocalized(buf);
    XtVaSetValues(m->header_bar, XmNheaderBarSubtitle, xs, NULL);
    XmStringFree(xs);
}

static void apply_gui_zoom(MagApp *m, int requested_zoom)
{
    int z = snap_zoom_step(requested_zoom);
    m->zoom_pct = z;
    if (m->zoom_scale) {
        XmLabeledScaleSetValue(m->zoom_scale, z, False);
    }
    update_gui_subtitle(m, z);
    if (z <= 100) {
        if (!send_ipc_command(m->dpy, m->root, m->atom_sel, m->atom_cmd, MAG_CMD_RESET, 100)) {
            notify_wm_or_root_zoom(m);
        }
    } else if (!send_ipc_command(m->dpy, m->root, m->atom_sel, m->atom_cmd, MAG_CMD_SET_ZOOM, z)) {
        const char *exe = m->self_exe[0] ? m->self_exe : "ck-magnifier";
        spawn_daemon_background(exe, z);
    }
}

static void on_gui_scale_changed(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    XmLabeledScaleCallbackStruct *cbs = (XmLabeledScaleCallbackStruct *)call;
    (void)w;
    if (!m || !cbs) return;
    apply_gui_zoom(m, cbs->value);
}

static void on_gui_scale_drag(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    XmLabeledScaleCallbackStruct *cbs = (XmLabeledScaleCallbackStruct *)call;
    (void)w;
    if (!m || !cbs) return;
    update_gui_subtitle(m, snap_zoom_step(cbs->value));
}

static void on_gui_reset(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    (void)w;
    (void)call;
    if (!m) return;
    apply_gui_zoom(m, 100);
}

static void on_gui_zoom_out(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    (void)w;
    (void)call;
    if (!m) return;
    apply_gui_zoom(m, m->zoom_pct - MAG_STEP_ZOOM);
}

static void on_gui_zoom_in(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    (void)w;
    (void)call;
    if (!m) return;
    apply_gui_zoom(m, m->zoom_pct + MAG_STEP_ZOOM);
}

static void on_gui_preset_150(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    (void)w;
    (void)call;
    if (!m) return;
    apply_gui_zoom(m, 150);
}

static void on_gui_preset_200(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    (void)w;
    (void)call;
    if (!m) return;
    apply_gui_zoom(m, 200);
}

static void on_gui_preset_300(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    (void)w;
    (void)call;
    if (!m) return;
    apply_gui_zoom(m, 300);
}

static void on_gui_close(Widget w, XtPointer client, XtPointer call)
{
    MagApp *m = (MagApp *)client;
    (void)w;
    (void)call;
    if (!m) return;
    XtAppSetExitFlag(m->app);
}

int main(int argc, char **argv)
{
    bool daemon_mode = false;
    int cli_op = 0;
    int cli_zoom = 100;
    bool has_zoom_arg = false;

    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--daemon")) {
            daemon_mode = true;
        } else if (!strcmp(argv[i], "--zoom") && i + 1 < argc) {
            cli_zoom = clamp_zoom(atoi(argv[++i]));
            has_zoom_arg = true;
            if (!cli_op) cli_op = MAG_CMD_SET_ZOOM;
        } else if (!strcmp(argv[i], "--in")) {
            cli_op = MAG_CMD_ZOOM_IN;
        } else if (!strcmp(argv[i], "--out")) {
            cli_op = MAG_CMD_ZOOM_OUT;
        } else if (!strcmp(argv[i], "--reset")) {
            cli_op = MAG_CMD_RESET;
        } else if (!strcmp(argv[i], "--quit")) {
            cli_op = MAG_CMD_QUIT;
        } else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            printf("Usage: %s [--daemon] [--zoom 100..400] [--in] [--out] [--reset] [--quit]\n",
                   argv[0]);
            return 0;
        }
    }

    setlocale(LC_ALL, "");
    XtSetLanguageProc(NULL, NULL, NULL);

    /* Non-daemon CLI controller commands */
    if (!daemon_mode && cli_op != 0) {
        Display *dpy = XOpenDisplay(NULL);
        if (!dpy) {
            fprintf(stderr, "ck-magnifier: cannot open X11 display\n");
            return 1;
        }
        Window root = DefaultRootWindow(dpy);
        Atom atom_sel = XInternAtom(dpy, "_CK_MAGNIFIER_S0", False);
        Atom atom_cmd = XInternAtom(dpy, "_CK_MAGNIFIER_CMD", False);
        Atom atom_zoom = XInternAtom(dpy, "_CK_MAGNIFIER_ZOOM", False);

        if (send_ipc_command(dpy, root, atom_sel, atom_cmd, cli_op, cli_zoom)) {
            XCloseDisplay(dpy);
            return 0;
        }

        /* No daemon running yet: spawn one if zooming > 100% */
        int cur_z = read_root_zoom(dpy, root, atom_zoom);
        int target_z = 100;
        if (cli_op == MAG_CMD_SET_ZOOM) target_z = cli_zoom;
        else if (cli_op == MAG_CMD_ZOOM_IN) target_z = clamp_zoom(cur_z + MAG_STEP_ZOOM);
        else if (cli_op == MAG_CMD_ZOOM_OUT) target_z = clamp_zoom(cur_z - MAG_STEP_ZOOM);

        if (cli_op != MAG_CMD_QUIT && target_z > 100) {
            char self_path[1024] = {0};
            ssize_t r = readlink("/proc/self/exe", self_path, sizeof(self_path) - 1);
            const char *exe = (r > 0) ? self_path : argv[0];
            spawn_daemon_background(exe, target_z);
            for (int w = 0; w < 40; ++w) {
                usleep(25000);
                if (XGetSelectionOwner(dpy, atom_sel) != None) break;
            }
        } else {
            unsigned long val = 100;
            XChangeProperty(dpy, root, atom_zoom, XA_CARDINAL, 32,
                            PropModeReplace, (const unsigned char *)&val, 1);
            XFlush(dpy);
        }
        XCloseDisplay(dpy);
        return 0;
    }

    MagApp m;
    memset(&m, 0, sizeof(m));
    m.daemon_mode = daemon_mode;
    m.zoom_pct = has_zoom_arg ? cli_zoom : 100;
    {
        ssize_t r = readlink("/proc/self/exe", m.self_exe, sizeof(m.self_exe) - 1);
        if (r > 0) {
            m.self_exe[r] = '\0';
        } else if (argv[0]) {
            snprintf(m.self_exe, sizeof(m.self_exe), "%s", argv[0]);
        }
    }

    int xt_argc = daemon_mode ? 1 : argc;
    char *daemon_argv[2] = { argv[0], NULL };
    char **xt_argv = daemon_mode ? daemon_argv : argv;
    m.shell = XtVaAppInitialize(&m.app, "CkMagnifier", NULL, 0, &xt_argc, xt_argv, NULL,
                                XmNmappedWhenManaged, daemon_mode ? False : True,
                                XmNtitle, "Screen Magnifier",
                                XmNdeleteResponse, XmDO_NOTHING,
                                XmNwidth, daemon_mode ? 1 : 460,
                                XmNheight, daemon_mode ? 1 : 220,
                                NULL);
    g_sig_id = XtAppAddSignal(m.app, on_xt_signal, &m);
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    if (g_quit_flag) {
        XtNoticeSignal(g_sig_id);
    }
    m.dpy = XtDisplay(m.shell);
    m.screen = DefaultScreen(m.dpy);
    m.root = RootWindow(m.dpy, m.screen);
    m.sw = DisplayWidth(m.dpy, m.screen);
    m.sh = DisplayHeight(m.dpy, m.screen);
    m.depth = DefaultDepth(m.dpy, m.screen);
    m.visual = DefaultVisual(m.dpy, m.screen);
    m.last_ptr_x = m.sw / 2;
    m.last_ptr_y = m.sh / 2;

    m.atom_sel = XInternAtom(m.dpy, "_CK_MAGNIFIER_S0", False);
    m.atom_cmd = XInternAtom(m.dpy, "_CK_MAGNIFIER_CMD", False);
    m.atom_zoom = XInternAtom(m.dpy, "_CK_MAGNIFIER_ZOOM", False);
    m.atom_mwm_info = XInternAtom(m.dpy, "_MOTIF_WM_INFO", False);
    m.atom_wm_req = XInternAtom(m.dpy, "_DT_WM_REQUEST", False);
    m.atom_a11y_state = XInternAtom(m.dpy, "_DT_ACCESSIBILITY_STATE", False);

    if (!daemon_mode) {
        int init_z = snap_zoom_step(read_root_zoom(m.dpy, m.root, m.atom_zoom));
        m.zoom_pct = init_z;

        Atom wm_delete = XmInternAtom(m.dpy, "WM_DELETE_WINDOW", False);
        XmAddWMProtocolCallback(m.shell, wm_delete, on_gui_close, &m);
        XmActivateWMProtocol(m.shell, wm_delete);

        Widget root_stack = XmVaCreateManagedStackLayout(
            m.shell, (char *)"magRoot",
            XmNorientation, XmVERTICAL,
            XmNspacing, 0,
            XmNmarginWidth, 0,
            XmNmarginHeight, 0,
            XmNstackCrossAlignment, XmSTACK_CROSS_STRETCH,
            NULL);

        XmString htitle = XmStringCreateLocalized((char *)"Screen Magnifier");
        m.header_bar = XmVaCreateManagedHeaderBar(
            root_stack, (char *)"magHeader",
            XmNheaderBarTitle, htitle,
            XmNheaderBarTitleAlignment, XmHEADER_BAR_TITLE_BEGINNING,
            XmNheaderBarShowDivider, True,
            XmNmarginWidth, 12,
            XmNmarginHeight, 8,
            XmNspacing, 8,
            NULL);
        XmStringFree(htitle);
        update_gui_subtitle(&m, init_z);

        XmString rstr = XmStringCreateLocalized((char *)"Reset 100%");
        Widget rbtn = XtVaCreateManagedWidget(
            "resetBtn", xmPushButtonWidgetClass, m.header_bar,
            XmNlabelString, rstr,
            XmNheaderBarPriority, (unsigned char)1,
            XmNheaderBarOverflowable, True,
            NULL);
        XmStringFree(rstr);
        XmHeaderBarPackEnd(m.header_bar, rbtn);
        XtAddCallback(rbtn, XmNactivateCallback, on_gui_reset, &m);

        XmString cstr = XmStringCreateLocalized((char *)"Close");
        Widget cbtn = XtVaCreateManagedWidget(
            "closeBtn", xmPushButtonWidgetClass, m.header_bar,
            XmNlabelString, cstr,
            XmNheaderBarPriority, (unsigned char)2,
            XmNheaderBarOverflowable, False,
            NULL);
        XmStringFree(cstr);
        XmHeaderBarPackEnd(m.header_bar, cbtn);
        XtAddCallback(cbtn, XmNactivateCallback, on_gui_close, &m);

        Widget body_stack = XmVaCreateManagedStackLayout(
            root_stack, (char *)"magBody",
            XmNorientation, XmVERTICAL,
            XmNspacing, 12,
            XmNmarginWidth, 14,
            XmNmarginHeight, 12,
            XmNstackCrossAlignment, XmSTACK_CROSS_STRETCH,
            XmNstackExpand, True,
            XmNstackWeight, 1,
            NULL);

        XmString stitle = XmStringCreateLocalized((char *)"Zoom Factor");
        m.zoom_scale = XmVaCreateManagedLabeledScale(
            body_stack, (char *)"zoomScale",
            XmNlabelString, stitle,
            XmNorientation, XmHORIZONTAL,
            XmNminimum, MAG_MIN_ZOOM,
            XmNmaximum, MAG_MAX_ZOOM,
            XmNscaleMultiple, MAG_STEP_ZOOM,
            XmNvalue, init_z,
            XmNlabeledScaleUnit, (char *)"%",
            XmNlabeledScaleShowEndpoints, True,
            XmNlabeledScaleShowValue, True,
            NULL);
        XmStringFree(stitle);
        XtAddCallback(m.zoom_scale, XmNlabeledScaleValueChangedCallback,
                      on_gui_scale_changed, &m);
        XtAddCallback(m.zoom_scale, XmNlabeledScaleDragCallback,
                      on_gui_scale_drag, &m);

        Widget quick_row = XmVaCreateManagedStackLayout(
            body_stack, (char *)"quickRow",
            XmNorientation, XmHORIZONTAL,
            XmNspacing, 8,
            XmNmarginWidth, 0,
            XmNmarginHeight, 0,
            XmNstackHomogeneous, False,
            XmNstackCrossAlignment, XmSTACK_CROSS_STRETCH,
            NULL);

        struct {
            const char *name;
            const char *label;
            XtCallbackProc cb;
        } quick_btns[] = {
            { "zoomOutBtn", "Zoom -", on_gui_zoom_out },
            { "zoom150Btn", "150%", on_gui_preset_150 },
            { "zoom200Btn", "200%", on_gui_preset_200 },
            { "zoom300Btn", "300%", on_gui_preset_300 },
            { "zoomInBtn", "Zoom +", on_gui_zoom_in },
        };
        for (size_t i = 0; i < sizeof(quick_btns) / sizeof(quick_btns[0]); ++i) {
            XmString bstr = XmStringCreateLocalized((char *)quick_btns[i].label);
            Widget b = XtVaCreateManagedWidget(
                quick_btns[i].name, xmPushButtonWidgetClass, quick_row,
                XmNlabelString, bstr,
                XmNstackExpand, True,
                XmNstackWeight, 1,
                NULL);
            XmStringFree(bstr);
            XtAddCallback(b, XmNactivateCallback, quick_btns[i].cb, &m);
        }

        XtWidgetGeometry pref, body_pref;
        memset(&pref, 0, sizeof(pref));
        memset(&body_pref, 0, sizeof(body_pref));
        (void)XtQueryGeometry(root_stack, NULL, &pref);
        (void)XtQueryGeometry(body_stack, NULL, &body_pref);
        Dimension init_w = (pref.width > 460) ? pref.width : 460;
        Dimension init_h = (pref.height > 190) ? pref.height : 190;
        Dimension min_w = (body_pref.width > 340) ? body_pref.width : 340;
        if (min_w > init_w) min_w = init_w;
        XtVaSetValues(m.shell,
                      XmNwidth, init_w,
                      XmNheight, init_h,
                      XmNminWidth, min_w,
                      XmNminHeight, init_h,
                      NULL);

        XtRealizeWidget(m.shell);
        XtAppMainLoop(m.app);
        XtDestroyWidget(m.shell);
        XtDestroyApplicationContext(m.app);
        return 0;
    }

    /* Daemon mode */
    XtRealizeWidget(m.shell);
    m.ipc_win = XtWindow(m.shell);
    XtAddEventHandler(m.shell, NoEventMask, True, on_ipc_event, &m);
    XSetSelectionOwner(m.dpy, m.atom_sel, m.ipc_win, CurrentTime);
    if (XGetSelectionOwner(m.dpy, m.atom_sel) != m.ipc_win) {
        return 0;
    }

    int comp_ev = 0, comp_err = 0;
    if (XCompositeQueryExtension(m.dpy, &comp_ev, &comp_err)) {
        int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(trap_xerror);
        g_xerror_trapped = false;
        XCompositeRedirectSubwindows(m.dpy, m.root, CompositeRedirectAutomatic);
        XSync(m.dpy, False);
        m.has_composite = !g_xerror_trapped;
        XSetErrorHandler(old_h);
    }

    capture_base_background(&m);
    apply_daemon_zoom(&m, m.zoom_pct);
    m.timer_id = XtAppAddTimeOut(m.app, 33, on_daemon_tick, &m);
    XtAppMainLoop(m.app);

    if (m.timer_id) XtRemoveTimeOut(m.timer_id);
    if (m.dst_img) {
        m.dst_img->data = NULL;
        XDestroyImage(m.dst_img);
    }
    free(m.dst_pixels);
    if (m.work_pixmap != None) XFreePixmap(m.dpy, m.work_pixmap);
    if (m.base_bg_pixmap != None) XFreePixmap(m.dpy, m.base_bg_pixmap);
    if (m.copy_gc) XFreeGC(m.dpy, m.copy_gc);
    if (m.overlay_win != None) XDestroyWindow(m.dpy, m.overlay_win);
    if (m.has_composite) {
        int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(trap_xerror);
        XCompositeUnredirectSubwindows(m.dpy, m.root, CompositeRedirectAutomatic);
        XSync(m.dpy, False);
        XSetErrorHandler(old_h);
    }
    return 0;
}
