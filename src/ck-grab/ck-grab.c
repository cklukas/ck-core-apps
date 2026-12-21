/*
 * ck-grab.c - Simple screenshot capture UI shell for CK-Core.
 */

#include <Dt/Dt.h>
#include <Dt/Session.h>
#include <Xm/CascadeB.h>
#include <Xm/Form.h>
#include <Xm/GridLayout.h>
#include <Xm/Label.h>
#include <Xm/LabeledScale.h>
#include <Xm/MainW.h>
#include <Xm/MessageB.h>
#include <Xm/FileSB.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/RowColumn.h>
#include <Xm/SeparatoG.h>
#include <Xm/StackLayout.h>
#include <Xm/ToggleB.h>
#include <Xm/Xm.h>
#include <Xm/MwmUtil.h>
#include <X11/extensions/Xfixes.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>
#include <X11/xpm.h>
#include <png.h>

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../shared/about_dialog.h"
#include "../shared/config_utils.h"
#include "../shared/session_utils.h"
#include "ck-grab-camera.pm"
#include "ck-grab-record.h"
#include "ck-grab-wayland.h"

typedef enum {
    TARGET_FULL_SCREEN = 0,
    TARGET_WINDOW = 1,
    TARGET_REGION = 2
} GrabTarget;

typedef enum {
    FORMAT_PNG = 0,
    FORMAT_XPM = 1
} GrabFormat;

typedef struct {
    XtAppContext app;
    Widget toplevel;
    Widget mainw;
    Widget menubar;
    Widget work_form;
    Widget target_option;
    Widget target_item_full;
    Widget target_item_window;
    Widget target_item_region;
    Widget delay_scale;
    Widget include_frame_toggle;
    Widget include_cursor_toggle;
    Widget hide_window_toggle;
    Widget about_shell;
    Widget save_dialog;
    Widget overwrite_dialog;
    Widget format_option;
    Widget format_item_png;
    Widget format_item_xpm;
    Widget create_button;
    Widget record_button;
    Widget record_menu_item;
    Widget record_save_dialog;
    Widget copy_clip_button;
    Widget close_button;
    Widget status_label;
    Widget grid_widget;
    Widget separator;
    Widget button_bar;
    SessionData *session_data;
    GrabTarget target;
    int delay_seconds;
    int include_frame;
    int include_cursor;
    int hide_window;
    GrabFormat format;
    char exec_path[PATH_MAX];
    XImage *capture_image;
    int capture_width;
    int capture_height;
    char *last_dir;
    char *pending_path;
    int shell_locked;
    int has_explicit_crop;
    int crop_x, crop_y, crop_w, crop_h;
    int region_canceled;
    XtIntervalId title_timer_id;
    pid_t record_pid;
    time_t record_start_time;
    XtIntervalId record_timer_id;
    char record_out_path[PATH_MAX];
} GrabApp;

static GrabApp G = {0};

#define GRAB_SETTINGS_FILENAME "ck-grab.view"
#define KEY_TARGET "target"
#define KEY_DELAY "delay"
#define KEY_INCLUDE_FRAME "include_frame"
#define KEY_INCLUDE_CURSOR "include_cursor"
#define KEY_HIDE_WINDOW "hide_window"
#define KEY_FORMAT "format"
#define GRAB_PATHS_FILENAME "ck-grab.paths"
#define KEY_LAST_DIR "last_dir"

static XmString make_string(const char *text)
{
    return XmStringCreateLocalized((String)(text ? text : ""));
}

static void show_error_dialog(const char *title, const char *msg)
{
    if (!G.toplevel) return;

    Arg args[8];
    int n = 0;
    XtSetArg(args[n], XmNdialogStyle, XmDIALOG_FULL_APPLICATION_MODAL); n++;
    Widget dlg = XmCreateErrorDialog(G.toplevel, "error_dialog", args, n);

    Widget helpb = XmMessageBoxGetChild(dlg, XmDIALOG_HELP_BUTTON);
    if (helpb) XtUnmanageChild(helpb);

    XmString s = XmStringCreateLocalized((char *)msg);
    XtVaSetValues(dlg, XmNmessageString, s, NULL);
    XmStringFree(s);

    Widget shell = XtParent(dlg);
    XtVaSetValues(shell, XmNtitle, title ? title : "Error", XmNdeleteResponse, XmUNMAP, NULL);

    XtManageChild(dlg);
}

static void init_exec_path(const char *argv0)
{
    ssize_t len = readlink("/proc/self/exe", G.exec_path, sizeof(G.exec_path) - 1);
    if (len > 0) {
        G.exec_path[len] = '\0';
        return;
    }

    if (argv0 && argv0[0]) {
        if (argv0[0] == '/') {
            strncpy(G.exec_path, argv0, sizeof(G.exec_path) - 1);
            G.exec_path[sizeof(G.exec_path) - 1] = '\0';
            return;
        }

        if (strchr(argv0, '/')) {
            char cwd[PATH_MAX];
            if (getcwd(cwd, sizeof(cwd))) {
                size_t cwd_len = strlen(cwd);
                size_t argv_len = strlen(argv0);
                size_t needed = cwd_len + 1 + argv_len + 1;
                if (needed <= sizeof(G.exec_path)) {
                    memcpy(G.exec_path, cwd, cwd_len);
                    G.exec_path[cwd_len] = '/';
                    memcpy(G.exec_path + cwd_len + 1, argv0, argv_len);
                    G.exec_path[cwd_len + 1 + argv_len] = '\0';
                    return;
                }
            }
        }

        strncpy(G.exec_path, argv0, sizeof(G.exec_path) - 1);
        G.exec_path[sizeof(G.exec_path) - 1] = '\0';
    }
}

static void grab_init_settings_defaults(void)
{
    G.target = TARGET_FULL_SCREEN;
    G.delay_seconds = 0;
    G.include_frame = 1;
    G.include_cursor = 1;
    G.hide_window = 1;
    G.format = FORMAT_PNG;
}

static int clamp_int(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void grab_load_settings_from_config(void)
{
    G.target = (GrabTarget)clamp_int(config_read_int_map(GRAB_SETTINGS_FILENAME, KEY_TARGET, G.target), 0, 2);
    G.delay_seconds = clamp_int(config_read_int_map(GRAB_SETTINGS_FILENAME, KEY_DELAY, G.delay_seconds), 0, 10);
    G.include_frame = config_read_int_map(GRAB_SETTINGS_FILENAME, KEY_INCLUDE_FRAME, G.include_frame) ? 1 : 0;
    G.include_cursor = config_read_int_map(GRAB_SETTINGS_FILENAME, KEY_INCLUDE_CURSOR, G.include_cursor) ? 1 : 0;
    G.hide_window = config_read_int_map(GRAB_SETTINGS_FILENAME, KEY_HIDE_WINDOW, G.hide_window) ? 1 : 0;
    G.format = (GrabFormat)clamp_int(config_read_int_map(GRAB_SETTINGS_FILENAME, KEY_FORMAT, G.format), 0, 1);
}

static void grab_apply_session_settings(void)
{
    if (!G.session_data) return;
    if (session_data_has(G.session_data, KEY_TARGET)) {
        G.target = (GrabTarget)clamp_int(session_data_get_int(G.session_data, KEY_TARGET, G.target), 0, 2);
    }
    if (session_data_has(G.session_data, KEY_DELAY)) {
        G.delay_seconds = clamp_int(session_data_get_int(G.session_data, KEY_DELAY, G.delay_seconds), 0, 10);
    }
    if (session_data_has(G.session_data, KEY_INCLUDE_FRAME)) {
        G.include_frame = session_data_get_int(G.session_data, KEY_INCLUDE_FRAME, G.include_frame) ? 1 : 0;
    }
    if (session_data_has(G.session_data, KEY_INCLUDE_CURSOR)) {
        G.include_cursor = session_data_get_int(G.session_data, KEY_INCLUDE_CURSOR, G.include_cursor) ? 1 : 0;
    }
    if (session_data_has(G.session_data, KEY_HIDE_WINDOW)) {
        G.hide_window = session_data_get_int(G.session_data, KEY_HIDE_WINDOW, G.hide_window) ? 1 : 0;
    }
    if (session_data_has(G.session_data, KEY_FORMAT)) {
        G.format = (GrabFormat)clamp_int(session_data_get_int(G.session_data, KEY_FORMAT, G.format), 0, 1);
    }
}

static void grab_sync_settings_to_session(void)
{
    if (!G.session_data) return;
    session_data_set_int(G.session_data, KEY_TARGET, G.target);
    session_data_set_int(G.session_data, KEY_DELAY, G.delay_seconds);
    session_data_set_int(G.session_data, KEY_INCLUDE_FRAME, G.include_frame);
    session_data_set_int(G.session_data, KEY_INCLUDE_CURSOR, G.include_cursor);
    session_data_set_int(G.session_data, KEY_HIDE_WINDOW, G.hide_window);
    session_data_set_int(G.session_data, KEY_FORMAT, G.format);
}

static void save_setting_int(const char *key, int value)
{
    config_write_int_map(GRAB_SETTINGS_FILENAME, key, value);
    if (G.session_data) {
        session_data_set_int(G.session_data, key, value);
    }
}

static void free_capture_image(void)
{
    if (G.capture_image) {
        XDestroyImage(G.capture_image);
        G.capture_image = NULL;
    }
    G.capture_width = 0;
    G.capture_height = 0;
}

static int dir_exists(const char *path)
{
    if (!path || !path[0]) return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return S_ISDIR(st.st_mode) ? 1 : 0;
}

static void set_last_dir(const char *path)
{
    if (!path || !path[0]) return;
    if (!dir_exists(path)) return;
    free(G.last_dir);
    G.last_dir = strdup(path);
    if (G.last_dir) {
        config_write_string(GRAB_PATHS_FILENAME, KEY_LAST_DIR, G.last_dir);
    }
}

static int file_exists(const char *path)
{
    if (!path || !path[0]) return 0;
    return access(path, F_OK) == 0;
}

static void init_last_dir(void)
{
    free(G.last_dir);
    G.last_dir = NULL;

    char *saved = config_read_string(GRAB_PATHS_FILENAME, KEY_LAST_DIR, NULL);
    if (saved && dir_exists(saved)) {
        G.last_dir = saved;
        return;
    }
    if (saved) free(saved);

    const char *home = getenv("HOME");
    if (home && dir_exists(home)) {
        G.last_dir = strdup(home);
    }
}

static char *extract_directory(const char *path)
{
    if (!path || !path[0]) return NULL;
    const char *slash = strrchr(path, '/');
    if (!slash) return NULL;
    if (slash == path) {
        return strdup("/");
    }
    size_t len = (size_t)(slash - path);
    char *dir = (char *)malloc(len + 1);
    if (!dir) return NULL;
    memcpy(dir, path, len);
    dir[len] = '\0';
    return dir;
}

typedef struct {
    unsigned long rmask;
    unsigned long gmask;
    unsigned long bmask;
    int rshift;
    int gshift;
    int bshift;
    int rbits;
    int gbits;
    int bbits;
} PixelFormat;

static int count_bits(unsigned long v)
{
    int count = 0;
    while (v) {
        count += (int)(v & 1UL);
        v >>= 1;
    }
    return count;
}

static int lowest_bit(unsigned long v)
{
    int shift = 0;
    if (!v) return 0;
    while ((v & 1UL) == 0) {
        v >>= 1;
        shift++;
    }
    return shift;
}

static PixelFormat get_pixel_format(const XImage *img)
{
    PixelFormat fmt;
    memset(&fmt, 0, sizeof(fmt));
    if (!img) return fmt;
    fmt.rmask = img->red_mask;
    fmt.gmask = img->green_mask;
    fmt.bmask = img->blue_mask;
    fmt.rshift = lowest_bit(fmt.rmask);
    fmt.gshift = lowest_bit(fmt.gmask);
    fmt.bshift = lowest_bit(fmt.bmask);
    fmt.rbits = count_bits(fmt.rmask);
    fmt.gbits = count_bits(fmt.gmask);
    fmt.bbits = count_bits(fmt.bmask);
    return fmt;
}

static unsigned char scale_to_8(unsigned long v, int bits)
{
    if (bits <= 0) return 0;
    unsigned long max = (1UL << bits) - 1UL;
    return (unsigned char)((v * 255UL) / max);
}

static unsigned long scale_from_8(unsigned char v, int bits)
{
    if (bits <= 0) return 0;
    unsigned long max = (1UL << bits) - 1UL;
    return (unsigned long)((v * max + 127U) / 255U);
}

static void pixel_to_rgb(const XImage *img, const PixelFormat *fmt, unsigned long pixel,
                         unsigned char *r, unsigned char *g, unsigned char *b)
{
    if (!img || !fmt || !r || !g || !b) return;
    unsigned long rv = (pixel & fmt->rmask) >> fmt->rshift;
    unsigned long gv = (pixel & fmt->gmask) >> fmt->gshift;
    unsigned long bv = (pixel & fmt->bmask) >> fmt->bshift;
    *r = scale_to_8(rv, fmt->rbits);
    *g = scale_to_8(gv, fmt->gbits);
    *b = scale_to_8(bv, fmt->bbits);
}

static unsigned long rgb_to_pixel(const PixelFormat *fmt,
                                  unsigned char r, unsigned char g, unsigned char b)
{
    unsigned long rv = scale_from_8(r, fmt->rbits) << fmt->rshift;
    unsigned long gv = scale_from_8(g, fmt->gbits) << fmt->gshift;
    unsigned long bv = scale_from_8(b, fmt->bbits) << fmt->bshift;
    return (rv & fmt->rmask) | (gv & fmt->gmask) | (bv & fmt->bmask);
}

static Window get_active_window(Display *dpy)
{
    if (!dpy) return None;
    Window root = DefaultRootWindow(dpy);
    Atom net_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", True);
    if (net_active != None) {
        Atom actual = None;
        int format = 0;
        unsigned long nitems = 0;
        unsigned long bytes_after = 0;
        unsigned char *data = NULL;
        if (XGetWindowProperty(dpy, root, net_active, 0, 1, False,
                               AnyPropertyType, &actual, &format,
                               &nitems, &bytes_after, &data) == Success) {
            if (data) {
                if (nitems >= 1) {
                    Window w = *(Window *)data;
                    XFree(data);
                    if (w != None) return w;
                } else {
                    XFree(data);
                }
            }
        }
    }
    Window focus = None;
    int revert = 0;
    XGetInputFocus(dpy, &focus, &revert);
    return focus;
}

static Window resolve_capture_window(Display *dpy, Window base, int include_frame)
{
    if (!dpy || base == None) return None;
    if (!include_frame) return base;
    Window root = None;
    Window parent = None;
    Window *children = NULL;
    unsigned int count = 0;
    Window current = base;
    Window last = base;

    while (current != None) {
        if (!XQueryTree(dpy, current, &root, &parent, &children, &count)) {
            break;
        }
        if (children) XFree(children);
        if (parent == None || parent == root) {
            break;
        }
        last = parent;
        current = parent;
    }

    return last;
}

static int capture_window_image(Display *dpy, Window win, XImage **out_image,
                                int *out_w, int *out_h)
{
    if (!dpy || win == None || !out_image) return 0;
    XWindowAttributes attrs;
    if (!XGetWindowAttributes(dpy, win, &attrs)) return 0;
    if (attrs.map_state != IsViewable) return 0;
    int w = attrs.width;
    int h = attrs.height;
    if (w <= 0 || h <= 0) return 0;

    XImage *img = XGetImage(dpy, win, 0, 0, (unsigned)w, (unsigned)h, AllPlanes, ZPixmap);
    if (!img) return 0;
    *out_image = img;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return 1;
}

static void overlay_cursor_on_image(Display *dpy, XImage *img, Window win)
{
    if (!dpy || !img || !G.include_cursor) return;
    XFixesCursorImage *cursor = XFixesGetCursorImage(dpy);
    if (!cursor) return;

    Window root = DefaultRootWindow(dpy);
    int wx = 0;
    int wy = 0;
    Window child = None;
    XTranslateCoordinates(dpy, win, root, 0, 0, &wx, &wy, &child);

    int cursor_x = (int)cursor->x - (int)cursor->xhot - wx;
    int cursor_y = (int)cursor->y - (int)cursor->yhot - wy;

    PixelFormat fmt = get_pixel_format(img);
    for (int cy = 0; cy < (int)cursor->height; ++cy) {
        int iy = cursor_y + cy;
        if (iy < 0 || iy >= img->height) continue;
        for (int cx = 0; cx < (int)cursor->width; ++cx) {
            int ix = cursor_x + cx;
            if (ix < 0 || ix >= img->width) continue;

            unsigned long argb = cursor->pixels[cy * cursor->width + cx];
            unsigned char a = (unsigned char)((argb >> 24) & 0xFF);
            if (a == 0) continue;
            unsigned char cr = (unsigned char)((argb >> 16) & 0xFF);
            unsigned char cg = (unsigned char)((argb >> 8) & 0xFF);
            unsigned char cb = (unsigned char)(argb & 0xFF);

            unsigned long dst_pixel = XGetPixel(img, ix, iy);
            unsigned char dr, dg, db;
            pixel_to_rgb(img, &fmt, dst_pixel, &dr, &dg, &db);

            unsigned char nr = (unsigned char)((a * cr + (255 - a) * dr) / 255);
            unsigned char ng = (unsigned char)((a * cg + (255 - a) * dg) / 255);
            unsigned char nb = (unsigned char)((a * cb + (255 - a) * db) / 255);
            unsigned long out = rgb_to_pixel(&fmt, nr, ng, nb);
            XPutPixel(img, ix, iy, out);
        }
    }

    XFree(cursor);
}

static XImage *crop_ximage_scaled(Display *dpy, const XImage *src,
                                  int rx, int ry, int rw, int rh,
                                  int ref_w, int ref_h)
{
    if (!dpy || !src || rw <= 0 || rh <= 0) return NULL;
    if (ref_w <= 0) ref_w = src->width;
    if (ref_h <= 0) ref_h = src->height;

    int sx = (rx * src->width) / ref_w;
    int sy = (ry * src->height) / ref_h;
    int sw = (rw * src->width + ref_w / 2) / ref_w;
    int sh = (rh * src->height + ref_h / 2) / ref_h;

    if (sx < 0) { sw += sx; sx = 0; }
    if (sy < 0) { sh += sy; sy = 0; }
    if (sx + sw > src->width) sw = src->width - sx;
    if (sy + sh > src->height) sh = src->height - sy;
    if (sw <= 0 || sh <= 0) return NULL;

    int scr = DefaultScreen(dpy);
    Visual *vis = DefaultVisual(dpy, scr);
    int depth = DefaultDepth(dpy, scr);
    char *bytes = (char *)calloc((size_t)sw * (size_t)sh, 4);
    if (!bytes) return NULL;

    XImage *dst = XCreateImage(dpy, vis, (unsigned int)depth, ZPixmap, 0,
                               bytes, (unsigned int)sw, (unsigned int)sh, 32, 0);
    if (!dst) {
        free(bytes);
        return NULL;
    }

    for (int y = 0; y < sh; ++y) {
        for (int x = 0; x < sw; ++x) {
            XPutPixel(dst, x, y, XGetPixel((XImage *)src, sx + x, sy + y));
        }
    }
    return dst;
}

static void set_x11_region_active_prop(Display *dpy, const char *val)
{
    if (!dpy) return;
    Window root = DefaultRootWindow(dpy);
    Atom a = XInternAtom(dpy, "_DT_GRAB_REGION_ACTIVE", False);
    XChangeProperty(dpy, root, a, XA_STRING, 8, PropModeReplace,
                    (const unsigned char *)val, (int)strlen(val));
    XSync(dpy, False);
}

static int select_region_x11(Display *dpy, const XImage *frozen_img,
                             int *out_x, int *out_y, int *out_w, int *out_h)
{
    if (!dpy || !frozen_img) return 0;
    int scr = DefaultScreen(dpy);
    Window root = RootWindow(dpy, scr);
    int sw = DisplayWidth(dpy, scr);
    int sh = DisplayHeight(dpy, scr);
    int depth = DefaultDepth(dpy, scr);
    Visual *vis = DefaultVisual(dpy, scr);

    char *dim_bytes = (char *)calloc((size_t)sw * (size_t)sh, 4);
    if (!dim_bytes) return 0;
    XImage *dim_img = XCreateImage(dpy, vis, (unsigned int)depth, ZPixmap, 0,
                                   dim_bytes, (unsigned int)sw, (unsigned int)sh, 32, 0);
    if (!dim_img) {
        free(dim_bytes);
        return 0;
    }

    PixelFormat fmt = get_pixel_format(frozen_img);
    for (int y = 0; y < sh; ++y) {
        int fy = (y * frozen_img->height) / sh;
        if (fy >= frozen_img->height) fy = frozen_img->height - 1;
        for (int x = 0; x < sw; ++x) {
            int fx = (x * frozen_img->width) / sw;
            if (fx >= frozen_img->width) fx = frozen_img->width - 1;
            unsigned char r, g, b;
            pixel_to_rgb(frozen_img, &fmt, XGetPixel((XImage *)frozen_img, fx, fy), &r, &g, &b);
            XPutPixel(dim_img, x, y,
                      rgb_to_pixel(&fmt,
                                   (unsigned char)((r * 55u) / 100u),
                                   (unsigned char)((g * 55u) / 100u),
                                   (unsigned char)((b * 55u) / 100u)));
        }
    }

    XSetWindowAttributes xswa;
    memset(&xswa, 0, sizeof(xswa));
    xswa.override_redirect = True;
    xswa.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                      PointerMotionMask | KeyPressMask;
    Cursor cross = XCreateFontCursor(dpy, XC_crosshair);
    xswa.cursor = cross;

    Window overlay = XCreateWindow(
        dpy, root, 0, 0, (unsigned int)sw, (unsigned int)sh, 0,
        depth, InputOutput, vis,
        CWOverrideRedirect | CWEventMask | CWCursor, &xswa
    );

    Pixmap pm_dim = XCreatePixmap(dpy, overlay, (unsigned int)sw, (unsigned int)sh, (unsigned int)depth);
    Pixmap pm_bright = XCreatePixmap(dpy, overlay, (unsigned int)sw, (unsigned int)sh, (unsigned int)depth);
    Pixmap pm_work = XCreatePixmap(dpy, overlay, (unsigned int)sw, (unsigned int)sh, (unsigned int)depth);
    GC gc = XCreateGC(dpy, overlay, 0, NULL);

    XPutImage(dpy, pm_dim, gc, dim_img, 0, 0, 0, 0, (unsigned int)sw, (unsigned int)sh);
    XPutImage(dpy, pm_bright, gc, (XImage *)frozen_img, 0, 0, 0, 0,
              (unsigned int)(frozen_img->width < sw ? frozen_img->width : sw),
              (unsigned int)(frozen_img->height < sh ? frozen_img->height : sh));
    XDestroyImage(dim_img);

    XColor gold, exact;
    unsigned long border_px = WhitePixel(dpy, scr);
    if (XAllocNamedColor(dpy, DefaultColormap(dpy, scr), "#F4C542", &gold, &exact)) {
        border_px = gold.pixel;
    }

    XSetWindowBackgroundPixmap(dpy, overlay, pm_dim);
    XMapRaised(dpy, overlay);
    XClearWindow(dpy, overlay);
    XSync(dpy, False);

    (void)XGrabPointer(dpy, overlay, False,
                       ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                       GrabModeAsync, GrabModeAsync, overlay, cross, CurrentTime);
    (void)XGrabKeyboard(dpy, overlay, False, GrabModeAsync, GrabModeAsync, CurrentTime);
    set_x11_region_active_prop(dpy, "1");

    int dragging = 0, done = 0, cancelled = 0;
    int sx = 0, sy = 0, ex = 0, ey = 0;

    while (!done) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == KeyPress) {
            KeySym ks = XLookupKeysym(&ev.xkey, 0);
            if (ks == XK_Escape) {
                cancelled = 1;
                done = 1;
            }
        } else if (ev.type == ButtonPress) {
            if (ev.xbutton.button == Button3) {
                cancelled = 1;
                done = 1;
            } else if (ev.xbutton.button == Button1) {
                dragging = 1;
                sx = ex = ev.xbutton.x_root;
                sy = ey = ev.xbutton.y_root;
            }
        } else if (ev.type == MotionNotify && dragging) {
            while (XCheckTypedWindowEvent(dpy, overlay, MotionNotify, &ev)) {
                /* coalesce queued motion events */
            }
            ex = ev.xmotion.x_root;
            ey = ev.xmotion.y_root;
            int x0 = sx < ex ? sx : ex;
            int y0 = sy < ey ? sy : ey;
            int rw = abs(ex - sx);
            int rh = abs(ey - sy);
            XCopyArea(dpy, pm_dim, pm_work, gc, 0, 0, (unsigned int)sw, (unsigned int)sh, 0, 0);
            if (rw > 1 && rh > 1) {
                XCopyArea(dpy, pm_bright, pm_work, gc, x0, y0, (unsigned int)rw, (unsigned int)rh, x0, y0);
                XSetForeground(dpy, gc, border_px);
                XSetLineAttributes(dpy, gc, 2, LineSolid, CapButt, JoinMiter);
                XDrawRectangle(dpy, pm_work, gc, x0, y0, (unsigned int)rw, (unsigned int)rh);
            }
            XCopyArea(dpy, pm_work, overlay, gc, 0, 0, (unsigned int)sw, (unsigned int)sh, 0, 0);
            XFlush(dpy);
        } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1 && dragging) {
            ex = ev.xbutton.x_root;
            ey = ev.xbutton.y_root;
            dragging = 0;
            done = 1;
        }
    }

    set_x11_region_active_prop(dpy, "0");
    XUngrabKeyboard(dpy, CurrentTime);
    XUngrabPointer(dpy, CurrentTime);
    XFreeGC(dpy, gc);
    XFreePixmap(dpy, pm_work);
    XFreePixmap(dpy, pm_bright);
    XFreePixmap(dpy, pm_dim);
    XDestroyWindow(dpy, overlay);
    XFreeCursor(dpy, cross);
    XSync(dpy, False);

    int rx = sx < ex ? sx : ex;
    int ry = sy < ey ? sy : ey;
    int rw = abs(ex - sx);
    int rh = abs(ey - sy);
    if (cancelled || rw < 2 || rh < 2) return 0;
    *out_x = rx;
    *out_y = ry;
    *out_w = rw;
    *out_h = rh;
    return 1;
}

static int capture_current_image(void)
{
    Display *dpy = XtDisplay(G.toplevel);
    if (!dpy) return 0;

    G.region_canceled = 0;
    free_capture_image();

    int wl_target = (G.target == TARGET_WINDOW) ? 1 : 0;

    /* Under Wayland (WAYLAND_DISPLAY set), prefer zwlr_screencopy_manager_v1
     * so native Wayland windows, server-side CDE frames, backdrops, and cursor
     * are captured alongside rootless XWayland windows. */
    int captured_wayland = ck_grab_capture_wayland(
        dpy,
        wl_target,
        G.include_frame,
        G.include_cursor,
        &G.capture_image,
        &G.capture_width,
        &G.capture_height
    );

    if (!captured_wayland) {
        Window target = None;
        if (G.target == TARGET_FULL_SCREEN || G.target == TARGET_REGION) {
            target = DefaultRootWindow(dpy);
        } else {
            Window active = get_active_window(dpy);
            if (active == None || active == PointerRoot) {
                return 0;
            }
            target = resolve_capture_window(dpy, active, G.include_frame);
        }

        if (!capture_window_image(dpy, target, &G.capture_image, &G.capture_width, &G.capture_height)) {
            return 0;
        }
        overlay_cursor_on_image(dpy, G.capture_image, target);
    }

    if (G.has_explicit_crop) {
        XImage *cropped = crop_ximage_scaled(
            dpy, G.capture_image,
            G.crop_x, G.crop_y, G.crop_w, G.crop_h,
            G.capture_image->width, G.capture_image->height
        );
        if (!cropped) {
            free_capture_image();
            return 0;
        }
        XDestroyImage(G.capture_image);
        G.capture_image = cropped;
        G.capture_width = cropped->width;
        G.capture_height = cropped->height;
        return 1;
    }

    if (G.target == TARGET_REGION) {
        int rx = 0, ry = 0, rw = 0, rh = 0;
        int ref_w = G.capture_image->width;
        int ref_h = G.capture_image->height;
        int sel_rc = ck_grab_select_region_wayland(
            dpy, G.capture_image, &rx, &ry, &rw, &rh, &ref_w, &ref_h
        );
        if (sel_rc == 0) {
            /* Fall back to X11 rubber-band crosshair overlay */
            ref_w = DisplayWidth(dpy, DefaultScreen(dpy));
            ref_h = DisplayHeight(dpy, DefaultScreen(dpy));
            if (!select_region_x11(dpy, G.capture_image, &rx, &ry, &rw, &rh)) {
                G.region_canceled = 1;
                free_capture_image();
                return 0;
            }
        } else if (sel_rc < 0) {
            G.region_canceled = 1;
            free_capture_image();
            return 0;
        }

        XImage *cropped = crop_ximage_scaled(
            dpy, G.capture_image, rx, ry, rw, rh, ref_w, ref_h
        );
        if (!cropped) {
            free_capture_image();
            return 0;
        }
        XDestroyImage(G.capture_image);
        G.capture_image = cropped;
        G.capture_width = cropped->width;
        G.capture_height = cropped->height;
    }

    return 1;
}

static int write_png_file(const char *path, XImage *img)
{
    if (!path || !img) return 0;
    FILE *fp = fopen(path, "wb");
    if (!fp) return 0;

    png_structp png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) {
        fclose(fp);
        return 0;
    }
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_write_struct(&png_ptr, NULL);
        fclose(fp);
        return 0;
    }
    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        fclose(fp);
        return 0;
    }

    png_init_io(png_ptr, fp);
    png_set_IHDR(png_ptr, info_ptr,
                 (png_uint_32)img->width, (png_uint_32)img->height,
                 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(png_ptr, info_ptr);

    PixelFormat fmt = get_pixel_format(img);
    png_bytep row = (png_bytep)malloc((size_t)img->width * 4);
    if (!row) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        fclose(fp);
        return 0;
    }

    for (int y = 0; y < img->height; ++y) {
        png_bytep p = row;
        for (int x = 0; x < img->width; ++x) {
            unsigned long pix = XGetPixel(img, x, y);
            unsigned char r, g, b;
            pixel_to_rgb(img, &fmt, pix, &r, &g, &b);
            *p++ = r;
            *p++ = g;
            *p++ = b;
            *p++ = 255;
        }
        png_write_row(png_ptr, row);
    }
    free(row);

    png_write_end(png_ptr, NULL);
    png_destroy_write_struct(&png_ptr, &info_ptr);
    fclose(fp);
    return 1;
}

typedef struct {
    unsigned char *buf;
    size_t len;
    size_t cap;
    int failed;
} PngMemBuf;

static void png_mem_write_cb(png_structp png_ptr, png_bytep data, png_size_t length)
{
    PngMemBuf *mb = (PngMemBuf *)png_get_io_ptr(png_ptr);
    if (!mb || mb->failed || length == 0) return;
    if (mb->len + length > mb->cap) {
        size_t new_cap = mb->cap ? mb->cap * 2 : 65536;
        while (new_cap < mb->len + length) new_cap *= 2;
        unsigned char *nb = (unsigned char *)realloc(mb->buf, new_cap);
        if (!nb) {
            mb->failed = 1;
            png_error(png_ptr, "out of memory");
            return;
        }
        mb->buf = nb;
        mb->cap = new_cap;
    }
    memcpy(mb->buf + mb->len, data, length);
    mb->len += length;
}

static void png_mem_flush_cb(png_structp png_ptr)
{
    (void)png_ptr;
}

static int encode_png_to_memory(XImage *img, unsigned char **out_buf, size_t *out_len)
{
    if (!img || !out_buf || !out_len) return 0;
    *out_buf = NULL;
    *out_len = 0;

    PngMemBuf mb = {0};
    png_structp png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) return 0;
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_write_struct(&png_ptr, NULL);
        return 0;
    }
    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        free(mb.buf);
        return 0;
    }

    png_set_write_fn(png_ptr, &mb, png_mem_write_cb, png_mem_flush_cb);
    png_set_IHDR(png_ptr, info_ptr,
                 (png_uint_32)img->width, (png_uint_32)img->height,
                 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(png_ptr, info_ptr);

    PixelFormat fmt = get_pixel_format(img);
    png_bytep row = (png_bytep)malloc((size_t)img->width * 4);
    if (!row) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        free(mb.buf);
        return 0;
    }

    for (int y = 0; y < img->height; ++y) {
        png_bytep p = row;
        for (int x = 0; x < img->width; ++x) {
            unsigned long pix = XGetPixel(img, x, y);
            unsigned char r, g, b;
            pixel_to_rgb(img, &fmt, pix, &r, &g, &b);
            *p++ = r;
            *p++ = g;
            *p++ = b;
            *p++ = 255;
        }
        png_write_row(png_ptr, row);
    }
    free(row);

    png_write_end(png_ptr, NULL);
    png_destroy_write_struct(&png_ptr, &info_ptr);
    if (mb.failed || !mb.buf || mb.len == 0) {
        free(mb.buf);
        return 0;
    }
    *out_buf = mb.buf;
    *out_len = mb.len;
    return 1;
}

typedef struct {
    Window requestor;
    Atom property;
    size_t offset;
    int active;
} X11IncrTransfer;

static int x11_ignore_badwindow(Display *dpy, XErrorEvent *ev)
{
    (void)dpy;
    (void)ev;
    return 0;
}

static int copy_png_x11_clipboard(const unsigned char *png_data, size_t png_len)
{
    if (!png_data || png_len == 0) return 0;

    int pipefd[2];
    if (pipe(pipefd) < 0) return 0;

    pid_t pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return 0;
    }

    if (pid == 0) {
        close(pipefd[0]);
        pid_t gpid = fork();
        if (gpid < 0) _exit(1);
        if (gpid > 0) _exit(0);

        setsid();
        /* Close inherited X11/Wayland fds except pipefd[1] before opening fresh display */
        long maxfd = sysconf(_SC_OPEN_MAX);
        if (maxfd < 0 || maxfd > 1024) maxfd = 1024;
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
        }
        for (int fd = 3; fd < (int)maxfd; ++fd) {
            if (fd != pipefd[1]) close(fd);
        }

        Display *dpy = XOpenDisplay(NULL);
        if (!dpy) {
            char fail = '0';
            ssize_t wr = write(pipefd[1], &fail, 1);
            (void)wr;
            close(pipefd[1]);
            _exit(1);
        }
        XSetErrorHandler(x11_ignore_badwindow);

        Window owner = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy),
                                           -100, -100, 1, 1, 0, 0, 0);
        Atom a_clipboard = XInternAtom(dpy, "CLIPBOARD", False);
        Atom a_targets   = XInternAtom(dpy, "TARGETS", False);
        Atom a_timestamp = XInternAtom(dpy, "TIMESTAMP", False);
        Atom a_incr      = XInternAtom(dpy, "INCR", False);
        Atom a_png       = XInternAtom(dpy, "image/png", False);
        Atom a_xpng      = XInternAtom(dpy, "image/x-png", False);

        /* Acquire reliable server timestamp via PropertyNotify */
        Atom a_ts_prop = XInternAtom(dpy, "_CK_GRAB_CLIP_TS", False);
        XSelectInput(dpy, owner, PropertyChangeMask);
        unsigned char dummy = 1;
        XChangeProperty(dpy, owner, a_ts_prop, XA_INTEGER, 8, PropModeReplace, &dummy, 1);
        Time acquire_time = CurrentTime;
        XEvent ts_ev;
        while (1) {
            XNextEvent(dpy, &ts_ev);
            if (ts_ev.type == PropertyNotify && ts_ev.xproperty.window == owner) {
                acquire_time = ts_ev.xproperty.time;
                break;
            }
        }
        XSelectInput(dpy, owner, 0);

        XSetSelectionOwner(dpy, a_clipboard, owner, acquire_time);
        XSync(dpy, False);
        int ok = (XGetSelectionOwner(dpy, a_clipboard) == owner) ? 1 : 0;
        char status = ok ? '1' : '0';
        ssize_t wr = write(pipefd[1], &status, 1);
        (void)wr;
        close(pipefd[1]);
        if (!ok) {
            XDestroyWindow(dpy, owner);
            XCloseDisplay(dpy);
            _exit(1);
        }

        const size_t chunk_max = 196608; /* 192 KiB safe ICCCM chunk */
        X11IncrTransfer incr = {0};

        while (1) {
            XEvent ev;
            XNextEvent(dpy, &ev);

            if (ev.type == SelectionClear && ev.xselectionclear.selection == a_clipboard) {
                break;
            }

            if (ev.type == PropertyNotify && incr.active &&
                ev.xproperty.window == incr.requestor &&
                ev.xproperty.atom == incr.property &&
                ev.xproperty.state == PropertyDelete) {
                if (incr.offset >= png_len) {
                    XChangeProperty(dpy, incr.requestor, incr.property, a_png, 8,
                                    PropModeReplace, (const unsigned char *)"", 0);
                    XSelectInput(dpy, incr.requestor, 0);
                    XFlush(dpy);
                    memset(&incr, 0, sizeof(incr));
                } else {
                    size_t rem = png_len - incr.offset;
                    size_t n = rem > chunk_max ? chunk_max : rem;
                    XChangeProperty(dpy, incr.requestor, incr.property, a_png, 8,
                                    PropModeReplace, png_data + incr.offset, (int)n);
                    incr.offset += n;
                    XFlush(dpy);
                }
                continue;
            }

            if (ev.type == SelectionRequest) {
                XSelectionRequestEvent *req = &ev.xselectionrequest;
                XSelectionEvent resp;
                memset(&resp, 0, sizeof(resp));
                resp.type = SelectionNotify;
                resp.display = req->display;
                resp.requestor = req->requestor;
                resp.selection = req->selection;
                resp.target = req->target;
                resp.property = None;
                resp.time = req->time;

                Atom prop = (req->property != None) ? req->property : req->target;

                if (req->selection == a_clipboard) {
                    if (req->target == a_targets) {
                        Atom targets[4] = { a_targets, a_timestamp, a_png, a_xpng };
                        XChangeProperty(dpy, req->requestor, prop, XA_ATOM, 32,
                                        PropModeReplace, (const unsigned char *)targets, 4);
                        resp.property = prop;
                    } else if (req->target == a_timestamp) {
                        long ts_val = (long)acquire_time;
                        XChangeProperty(dpy, req->requestor, prop, XA_INTEGER, 32,
                                        PropModeReplace, (const unsigned char *)&ts_val, 1);
                        resp.property = prop;
                    } else if (req->target == a_png || req->target == a_xpng) {
                        if (png_len <= chunk_max) {
                            XChangeProperty(dpy, req->requestor, prop, req->target, 8,
                                            PropModeReplace, png_data, (int)png_len);
                            resp.property = prop;
                        } else {
                            long total_sz = (long)png_len;
                            XSelectInput(dpy, req->requestor, PropertyChangeMask);
                            XChangeProperty(dpy, req->requestor, prop, a_incr, 32,
                                            PropModeReplace, (const unsigned char *)&total_sz, 1);
                            incr.requestor = req->requestor;
                            incr.property = prop;
                            incr.offset = 0;
                            incr.active = 1;
                            resp.property = prop;
                        }
                    }
                }

                XSendEvent(dpy, req->requestor, False, 0, (XEvent *)&resp);
                XFlush(dpy);
            }
        }

        XDestroyWindow(dpy, owner);
        XCloseDisplay(dpy);
        _exit(0);
    }

    close(pipefd[1]);
    int wstatus = 0;
    while (waitpid(pid, &wstatus, 0) < 0 && errno == EINTR) {}

    char ready = '0';
    ssize_t rd = read(pipefd[0], &ready, 1);
    close(pipefd[0]);
    return (rd == 1 && ready == '1') ? 1 : 0;
}

static int wait_for_x11_event(Display *dpy, int timeout_ms)
{
    if (XPending(dpy) > 0) return 1;
    int xfd = ConnectionNumber(dpy);
    fd_set rfds;
    FD_ZERO(&rfds);
    FD_SET(xfd, &rfds);
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    int rc = select(xfd + 1, &rfds, NULL, NULL, &tv);
    return (rc > 0) ? 1 : 0;
}

static int paste_png_x11_clipboard(Display *dpy, unsigned char **out_data, size_t *out_len)
{
    if (!dpy || !out_data || !out_len) return 0;
    *out_data = NULL;
    *out_len = 0;

    Atom a_clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    Atom a_png       = XInternAtom(dpy, "image/png", False);
    Atom a_incr      = XInternAtom(dpy, "INCR", False);
    Atom a_prop      = XInternAtom(dpy, "_CK_GRAB_PASTE_DATA", False);

    if (XGetSelectionOwner(dpy, a_clipboard) == None) {
        return 0;
    }

    Window req_win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy),
                                         -100, -100, 1, 1, 0, 0, 0);
    XSelectInput(dpy, req_win, PropertyChangeMask);
    XDeleteProperty(dpy, req_win, a_prop);
    XConvertSelection(dpy, a_clipboard, a_png, a_prop, req_win, CurrentTime);
    XFlush(dpy);

    int got_notify = 0;
    Atom notify_prop = None;
    for (int tries = 0; tries < 30 && !got_notify; ++tries) {
        if (!wait_for_x11_event(dpy, 100)) continue;
        while (XPending(dpy) > 0) {
            XEvent ev;
            XNextEvent(dpy, &ev);
            if (ev.type == SelectionNotify && ev.xselection.requestor == req_win) {
                notify_prop = ev.xselection.property;
                got_notify = 1;
                break;
            }
        }
    }

    if (!got_notify || notify_prop == None) {
        XDestroyWindow(dpy, req_win);
        return 0;
    }

    Atom actual_type = None;
    int actual_format = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop_data = NULL;

    if (XGetWindowProperty(dpy, req_win, a_prop, 0, LONG_MAX / 4, False,
                           AnyPropertyType, &actual_type, &actual_format,
                           &nitems, &bytes_after, &prop_data) != Success) {
        XDestroyWindow(dpy, req_win);
        return 0;
    }

    if (actual_type == a_incr) {
        if (prop_data) XFree(prop_data);
        XDeleteProperty(dpy, req_win, a_prop);
        XFlush(dpy);

        unsigned char *buf = NULL;
        size_t len = 0, cap = 0;
        int done = 0, failed = 0;

        for (int tries = 0; tries < 50 && !done && !failed; ++tries) {
            if (!wait_for_x11_event(dpy, 100)) continue;
            while (XPending(dpy) > 0) {
                XEvent ev;
                XNextEvent(dpy, &ev);
                if (ev.type == PropertyNotify &&
                    ev.xproperty.window == req_win &&
                    ev.xproperty.atom == a_prop &&
                    ev.xproperty.state == PropertyNewValue) {
                    unsigned char *chunk = NULL;
                    Atom ct = None;
                    int cf = 0;
                    unsigned long cn = 0, cb = 0;
                    if (XGetWindowProperty(dpy, req_win, a_prop, 0, LONG_MAX / 4, True,
                                           AnyPropertyType, &ct, &cf, &cn, &cb, &chunk) == Success) {
                        if (cn == 0) {
                            if (chunk) XFree(chunk);
                            done = 1;
                            break;
                        }
                        if (len + cn > cap) {
                            size_t ncap = cap ? cap * 2 : 65536;
                            while (ncap < len + cn) ncap *= 2;
                            unsigned char *nb = (unsigned char *)realloc(buf, ncap);
                            if (!nb) {
                                if (chunk) XFree(chunk);
                                failed = 1;
                                break;
                            }
                            buf = nb;
                            cap = ncap;
                        }
                        memcpy(buf + len, chunk, cn);
                        len += cn;
                        XFree(chunk);
                        XFlush(dpy);
                    }
                }
            }
        }

        XDestroyWindow(dpy, req_win);
        if (!done || failed || !buf || len == 0) {
            free(buf);
            return 0;
        }
        *out_data = buf;
        *out_len = len;
        return 1;
    }

    XDeleteProperty(dpy, req_win, a_prop);
    XDestroyWindow(dpy, req_win);

    if (!prop_data || nitems == 0) {
        if (prop_data) XFree(prop_data);
        return 0;
    }

    unsigned char *copy = (unsigned char *)malloc(nitems);
    if (!copy) {
        XFree(prop_data);
        return 0;
    }
    memcpy(copy, prop_data, nitems);
    XFree(prop_data);
    *out_data = copy;
    *out_len = (size_t)nitems;
    return 1;
}

static int copy_image_to_clipboard(XImage *img)
{
    unsigned char *png_data = NULL;
    size_t png_len = 0;
    if (!encode_png_to_memory(img, &png_data, &png_len)) {
        return 0;
    }

    int ok = 0;
    const char *wl_disp = getenv("WAYLAND_DISPLAY");
    if (wl_disp && wl_disp[0]) {
        ok = ck_grab_copy_png_wayland(png_data, png_len);
    }
    if (!ok) {
        ok = copy_png_x11_clipboard(png_data, png_len);
    }

    free(png_data);
    return ok;
}

static int paste_png_from_clipboard(Display *dpy, const char *out_path)
{
    if (!out_path || !out_path[0]) return 0;
    unsigned char *png_data = NULL;
    size_t png_len = 0;
    int ok = 0;

    const char *wl_disp = getenv("WAYLAND_DISPLAY");
    if (wl_disp && wl_disp[0]) {
        ok = ck_grab_paste_png_wayland(&png_data, &png_len);
    }
    if (!ok && dpy) {
        ok = paste_png_x11_clipboard(dpy, &png_data, &png_len);
    }
    if (!ok || !png_data || png_len == 0) {
        free(png_data);
        return 0;
    }

    FILE *fp = fopen(out_path, "wb");
    if (!fp) {
        free(png_data);
        return 0;
    }
    size_t wr = fwrite(png_data, 1, png_len, fp);
    fclose(fp);
    free(png_data);
    return (wr == png_len) ? 1 : 0;
}

static int write_xpm_file(const char *path, XImage *img)
{
    if (!path || !img) return 0;
    Display *dpy = XtDisplay(G.toplevel);
    if (!dpy) return 0;
    return XpmWriteFileFromImage(dpy, (char *)path, img, NULL, NULL) == XpmSuccess;
}

static const char *format_extension(GrabFormat fmt)
{
    return (fmt == FORMAT_XPM) ? ".xpm" : ".png";
}

static char *ensure_extension(const char *path, GrabFormat fmt)
{
    if (!path) return NULL;
    const char *ext = format_extension(fmt);
    size_t len = strlen(path);
    size_t ext_len = strlen(ext);
    const char *slash = strrchr(path, '/');
    const char *dot = strrchr(path, '.');
    if (dot && (!slash || dot > slash)) {
        return strdup(path);
    }
    size_t out_len = len + ext_len + 1;
    char *out = (char *)malloc(out_len);
    if (!out) return NULL;
    memcpy(out, path, len);
    memcpy(out + len, ext, ext_len + 1);
    return out;
}

static void update_save_dialog_pattern(void)
{
    if (!G.save_dialog) return;
    const char *pattern = (G.format == FORMAT_XPM) ? "*.xpm" : "*.png";
    XmString xm_pattern = make_string(pattern);
    XtVaSetValues(G.save_dialog, XmNpattern, xm_pattern, NULL);
    XmStringFree(xm_pattern);
}

static void on_format_select(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    GrabFormat fmt = (GrabFormat)(intptr_t)client;
    G.format = fmt;
    save_setting_int(KEY_FORMAT, G.format);
    if (G.format_option) {
        XtVaSetValues(G.format_option, XmNmenuHistory,
                      (fmt == FORMAT_XPM) ? G.format_item_xpm : G.format_item_png, NULL);
    }
    update_save_dialog_pattern();
}

static void close_save_dialog(void)
{
    if (!G.save_dialog) return;
    XtUnmanageChild(G.save_dialog);
}

static void close_overwrite_dialog(void)
{
    if (!G.overwrite_dialog) return;
    XtUnmanageChild(G.overwrite_dialog);
}

static void save_pending_path_now(void)
{
    if (!G.pending_path || !G.capture_image) return;
    int ok = 0;
    if (G.format == FORMAT_XPM) {
        ok = write_xpm_file(G.pending_path, G.capture_image);
    } else {
        ok = write_png_file(G.pending_path, G.capture_image);
    }
    if (!ok) {
        show_error_dialog("Save Error", "Failed to save the screenshot.");
        return;
    }
    char *dir = extract_directory(G.pending_path);
    if (dir) {
        set_last_dir(dir);
        free(dir);
    }
    close_save_dialog();
    free_capture_image();
    free(G.pending_path);
    G.pending_path = NULL;
}

static void on_overwrite_yes(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    close_overwrite_dialog();
    save_pending_path_now();
}

static void on_overwrite_no(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    close_overwrite_dialog();
    free(G.pending_path);
    G.pending_path = NULL;
    /* Keep save dialog open for a new filename. */
}

static void on_overwrite_cancel(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    close_overwrite_dialog();
    free(G.pending_path);
    G.pending_path = NULL;
    close_save_dialog();
    free_capture_image();
}

static void show_overwrite_dialog(void)
{
    if (!G.overwrite_dialog) {
        Arg args[8];
        int n = 0;
        XtSetArg(args[n], XmNdialogStyle, XmDIALOG_FULL_APPLICATION_MODAL); n++;
        G.overwrite_dialog = XmCreateQuestionDialog(G.toplevel, "overwrite_dialog", args, n);

        Widget okb = XmMessageBoxGetChild(G.overwrite_dialog, XmDIALOG_OK_BUTTON);
        Widget cancelb = XmMessageBoxGetChild(G.overwrite_dialog, XmDIALOG_CANCEL_BUTTON);
        Widget helpb = XmMessageBoxGetChild(G.overwrite_dialog, XmDIALOG_HELP_BUTTON);
        if (okb) {
            XmString s = XmStringCreateLocalized("Yes");
            XtVaSetValues(okb, XmNlabelString, s, NULL);
            XmStringFree(s);
            XtAddCallback(okb, XmNactivateCallback, on_overwrite_yes, NULL);
        }
        if (cancelb) {
            XmString s = XmStringCreateLocalized("No");
            XtVaSetValues(cancelb, XmNlabelString, s, NULL);
            XmStringFree(s);
        }
        if (helpb) {
            XmString s = XmStringCreateLocalized("Cancel");
            XtVaSetValues(helpb, XmNlabelString, s, NULL);
            XmStringFree(s);
            XtManageChild(helpb);
        }

        XmString s_msg = XmStringCreateLocalized("File exists. Overwrite?");
        XtVaSetValues(G.overwrite_dialog, XmNmessageString, s_msg, NULL);
        XmStringFree(s_msg);

        Widget shell = XtParent(G.overwrite_dialog);
        XtVaSetValues(shell, XmNtitle, "Overwrite File?", XmNdeleteResponse, XmUNMAP, NULL);

        XtAddCallback(G.overwrite_dialog, XmNcancelCallback, on_overwrite_no, NULL);
        XtAddCallback(G.overwrite_dialog, XmNhelpCallback, on_overwrite_cancel, NULL);
    }
    XtManageChild(G.overwrite_dialog);
}

static void on_save_dialog_ok(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    XmFileSelectionBoxCallbackStruct *cb = (XmFileSelectionBoxCallbackStruct *)call;
    if (!cb || !G.capture_image) {
        close_save_dialog();
        free_capture_image();
        return;
    }
    char *raw_path = NULL;
    if (cb->value) {
        XmStringGetLtoR(cb->value, XmSTRING_DEFAULT_CHARSET, &raw_path);
    }
    if (!raw_path) {
        close_save_dialog();
        free_capture_image();
        return;
    }

    char *path = ensure_extension(raw_path, G.format);
    XtFree(raw_path);
    if (!path) {
        show_error_dialog("Save Error", "Unable to determine output path.");
        return;
    }

    free(G.pending_path);
    G.pending_path = path;
    if (file_exists(G.pending_path)) {
        show_overwrite_dialog();
        return;
    }
    save_pending_path_now();
}

static void on_save_dialog_cancel(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    close_save_dialog();
    free_capture_image();
}

static void show_save_dialog(void)
{
    if (!G.save_dialog) {
        G.save_dialog = XmCreateFileSelectionDialog(G.toplevel, "saveDialog", NULL, 0);
        XtVaSetValues(G.save_dialog, XmNautoUnmanage, False, NULL);
        XtAddCallback(G.save_dialog, XmNokCallback, on_save_dialog_ok, NULL);
        XtAddCallback(G.save_dialog, XmNcancelCallback, on_save_dialog_cancel, NULL);
        XtAddCallback(G.save_dialog, XmNhelpCallback, on_save_dialog_cancel, NULL);
        XtVaSetValues(XtParent(G.save_dialog), XmNtitle, "Save Screenshot As...", NULL);

        Widget work = XmFileSelectionBoxGetChild(G.save_dialog, XmDIALOG_WORK_AREA);
        if (work) {
            Widget format_row = XmCreateForm(work, "formatRow", NULL, 0);
            XtVaSetValues(format_row,
                          XmNfractionBase, 100,
                          XmNleftAttachment, XmATTACH_FORM,
                          XmNrightAttachment, XmATTACH_FORM,
                          NULL);
            XtManageChild(format_row);

            XmString s_format = make_string("Format:");
            Widget format_label = XtVaCreateManagedWidget("formatLabel",
                                                          xmLabelWidgetClass, format_row,
                                                          XmNlabelString, s_format,
                                                          XmNleftAttachment, XmATTACH_FORM,
                                                          XmNalignment, XmALIGNMENT_BEGINNING,
                                                          NULL);
            XmStringFree(s_format);

            Widget format_pd = XmCreatePulldownMenu(format_row, "formatPD", NULL, 0);
            XmString s_png = make_string("PNG");
            G.format_item_png = XtVaCreateManagedWidget("formatPng",
                                                        xmPushButtonWidgetClass, format_pd,
                                                        XmNlabelString, s_png,
                                                        NULL);
            XmStringFree(s_png);
            XtAddCallback(G.format_item_png, XmNactivateCallback, on_format_select,
                          (XtPointer)(intptr_t)FORMAT_PNG);

            XmString s_xpm = make_string("XPM");
            G.format_item_xpm = XtVaCreateManagedWidget("formatXpm",
                                                        xmPushButtonWidgetClass, format_pd,
                                                        XmNlabelString, s_xpm,
                                                        NULL);
            XmStringFree(s_xpm);
            XtAddCallback(G.format_item_xpm, XmNactivateCallback, on_format_select,
                          (XtPointer)(intptr_t)FORMAT_XPM);

            Arg args[4];
            int n = 0;
            XtSetArg(args[n], XmNsubMenuId, format_pd); n++;
            XtSetArg(args[n], XmNmenuHistory,
                     (G.format == FORMAT_XPM) ? G.format_item_xpm : G.format_item_png); n++;
            G.format_option = XmCreateOptionMenu(format_row, "formatOption", args, n);
            XtVaSetValues(G.format_option,
                          XmNleftAttachment, XmATTACH_WIDGET,
                          XmNleftWidget, format_label,
                          XmNleftOffset, 8,
                          XmNrightAttachment, XmATTACH_FORM,
                          NULL);
            XtManageChild(G.format_option);
        }
    }

    if (G.last_dir && dir_exists(G.last_dir)) {
        XmString xm_dir = make_string(G.last_dir);
        XtVaSetValues(G.save_dialog, XmNdirectory, xm_dir, NULL);
        XmStringFree(xm_dir);
    }

    update_save_dialog_pattern();
    XtManageChild(G.save_dialog);
}

static void on_app_exit(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    XtAppSetExitFlag(G.app);
}

static void about_destroy_cb(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    G.about_shell = NULL;
}

static void on_about(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;

    if (G.about_shell && XtIsWidget(G.about_shell)) {
        XtPopup(G.about_shell, XtGrabNone);
        return;
    }

    Widget shell = NULL;
    Widget notebook = about_dialog_build(G.toplevel, "about_dialog", "About Grab", &shell);
    if (!notebook || !shell) return;

    about_add_standard_pages(notebook, 1,
                             "Grab",
                             "Grab - Screenshot Utility",
                             "Capture screenshots of the full screen, active window,\nor interactive region, and save or copy to clipboard.",
                             True);

    XtVaSetValues(shell, XmNwidth, 640, XmNheight, 420, NULL);
    XtAddCallback(shell, XmNdestroyCallback, about_destroy_cb, NULL);

    G.about_shell = shell;
    XtPopup(shell, XtGrabNone);
}

static void update_frame_toggle_sensitivity(void)
{
    Boolean enable = (G.target == TARGET_WINDOW) ? True : False;
    if (G.include_frame_toggle) {
        XtSetSensitive(G.include_frame_toggle, enable);
    }
}

static void on_toggle_changed(Widget w, XtPointer client, XtPointer call)
{
    (void)call;
    const char *key = (const char *)client;
    int set = XmToggleButtonGetState(w) ? 1 : 0;
    if (strcmp(key, KEY_INCLUDE_FRAME) == 0) {
        G.include_frame = set;
    } else if (strcmp(key, KEY_INCLUDE_CURSOR) == 0) {
        G.include_cursor = set;
    } else if (strcmp(key, KEY_HIDE_WINDOW) == 0) {
        G.hide_window = set;
    }
    save_setting_int(key, set);
}

static void on_delay_drag(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    XmLabeledScaleCallbackStruct *cbs = (XmLabeledScaleCallbackStruct *)call;
    if (!cbs) return;
    G.delay_seconds = clamp_int(cbs->value, 0, 10);
}

static void on_delay_changed(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    XmLabeledScaleCallbackStruct *cbs = (XmLabeledScaleCallbackStruct *)call;
    if (!cbs) return;
    G.delay_seconds = clamp_int(cbs->value, 0, 10);
    save_setting_int(KEY_DELAY, G.delay_seconds);
}

static void restore_grab_title_cb(XtPointer client, XtIntervalId *id)
{
    (void)client;
    (void)id;
    G.title_timer_id = 0;
    if (G.toplevel) {
        XtVaSetValues(G.toplevel, XmNtitle, "Grab", NULL);
    }
}

static void on_create_screenshot(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    int hide_now = G.hide_window || (G.target == TARGET_REGION);
    if (hide_now) {
        XtUnmapWidget(G.toplevel);
        XSync(XtDisplay(G.toplevel), False);
    }

    if (G.delay_seconds > 0) {
        sleep((unsigned int)G.delay_seconds);
    }

    if (!capture_current_image()) {
        if (hide_now) {
            XtMapWidget(G.toplevel);
            XSync(XtDisplay(G.toplevel), False);
        }
        if (!G.region_canceled) {
            show_error_dialog("Capture Error", "Failed to capture the requested target.");
        }
        return;
    }

    if (hide_now) {
        XtMapWidget(G.toplevel);
        XSync(XtDisplay(G.toplevel), False);
    }

    show_save_dialog();
}

static void on_copy_to_clipboard(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    int hide_now = G.hide_window || (G.target == TARGET_REGION);
    if (hide_now) {
        XtUnmapWidget(G.toplevel);
        XSync(XtDisplay(G.toplevel), False);
    }

    if (G.delay_seconds > 0) {
        sleep((unsigned int)G.delay_seconds);
    }

    if (!capture_current_image()) {
        if (hide_now) {
            XtMapWidget(G.toplevel);
            XSync(XtDisplay(G.toplevel), False);
        }
        if (!G.region_canceled) {
            show_error_dialog("Capture Error", "Failed to capture the requested target.");
        }
        return;
    }

    int ok = copy_image_to_clipboard(G.capture_image);
    free_capture_image();

    if (hide_now) {
        XtMapWidget(G.toplevel);
        XSync(XtDisplay(G.toplevel), False);
    }

    if (!ok) {
        show_error_dialog("Clipboard Error", "Failed to copy screenshot PNG to the clipboard.");
        return;
    }

    if (G.title_timer_id) {
        XtRemoveTimeOut(G.title_timer_id);
        G.title_timer_id = 0;
    }
    XtVaSetValues(G.toplevel, XmNtitle, "Grab - Copied to Clipboard", NULL);
    G.title_timer_id = XtAppAddTimeOut(G.app, 2500, restore_grab_title_cb, NULL);
}

static int capture_single_video_frame(void *userdata,
                                      XImage **out_image,
                                      int *out_x,
                                      int *out_y,
                                      int *out_w,
                                      int *out_h)
{
    (void)userdata;
    if (!out_image || !out_x || !out_y || !out_w || !out_h || !G.toplevel) return 0;
    Display *dpy = XtDisplay(G.toplevel);
    if (!dpy) return 0;

    *out_image = NULL;
    *out_x = 0;
    *out_y = 0;
    int w = 0, h = 0;
    int wl_target = (G.target == TARGET_WINDOW) ? 1 : 0;

    if (!ck_grab_capture_wayland(dpy, wl_target, G.include_frame, G.include_cursor, out_image, &w, &h)) {
        Window target = None;
        if (G.target == TARGET_FULL_SCREEN || G.target == TARGET_REGION) {
            target = DefaultRootWindow(dpy);
        } else {
            Window active = get_active_window(dpy);
            if (active == None || active == PointerRoot) return 0;
            target = resolve_capture_window(dpy, active, G.include_frame);
        }
        if (!capture_window_image(dpy, target, out_image, &w, &h) || !*out_image) {
            return 0;
        }
        overlay_cursor_on_image(dpy, *out_image, target);
    }

    *out_w = w;
    *out_h = h;
    return (*out_image != NULL && w >= 2 && h >= 2) ? 1 : 0;
}

static int resolve_interactive_record_region(int *out_x, int *out_y, int *out_w, int *out_h)
{
    Display *dpy = XtDisplay(G.toplevel);
    if (!dpy) return 0;
    XImage *frozen = NULL;
    int fw = 0, fh = 0;
    if (!ck_grab_capture_wayland(dpy, 0, 1, 0, &frozen, &fw, &fh)) {
        if (!capture_window_image(dpy, DefaultRootWindow(dpy), &frozen, &fw, &fh) || !frozen) {
            return 0;
        }
    }
    int rx = 0, ry = 0, rw = 0, rh = 0;
    int ref_w = frozen->width, ref_h = frozen->height;
    int sel_rc = ck_grab_select_region_wayland(dpy, frozen, &rx, &ry, &rw, &rh, &ref_w, &ref_h);
    if (sel_rc == 0) {
        ref_w = DisplayWidth(dpy, DefaultScreen(dpy));
        ref_h = DisplayHeight(dpy, DefaultScreen(dpy));
        if (!select_region_x11(dpy, frozen, &rx, &ry, &rw, &rh)) {
            G.region_canceled = 1;
            XDestroyImage(frozen);
            return 0;
        }
    } else if (sel_rc < 0) {
        G.region_canceled = 1;
        XDestroyImage(frozen);
        return 0;
    }

    double sx = ref_w > 0 ? (double)frozen->width / (double)ref_w : 1.0;
    double sy = ref_h > 0 ? (double)frozen->height / (double)ref_h : 1.0;
    *out_x = (int)(rx * sx);
    *out_y = (int)(ry * sy);
    *out_w = (int)(rw * sx);
    *out_h = (int)(rh * sy);
    XDestroyImage(frozen);
    return (*out_w >= 2 && *out_h >= 2) ? 1 : 0;
}

static void update_record_ui_state(int recording)
{
    const char *btn_lbl = recording ? "Stop Recording (00:00)" : "Record Video...";
    XmString xs = make_string(btn_lbl);
    if (G.record_button) XtVaSetValues(G.record_button, XmNlabelString, xs, NULL);
    if (G.record_menu_item) XtVaSetValues(G.record_menu_item, XmNlabelString, xs, NULL);
    XmStringFree(xs);
    if (G.create_button) XtSetSensitive(G.create_button, recording ? False : True);
    if (G.copy_clip_button) XtSetSensitive(G.copy_clip_button, recording ? False : True);
}

static void stop_gui_recording(void)
{
    if (G.record_timer_id) {
        XtRemoveTimeOut(G.record_timer_id);
        G.record_timer_id = 0;
    }
    if (G.record_pid > 1) {
        kill(G.record_pid, SIGINT);
        int st = 0;
        for (int i = 0; i < 80; ++i) {
            pid_t r = waitpid(G.record_pid, &st, WNOHANG);
            if (r == G.record_pid || r < 0) break;
            usleep(50000);
        }
        G.record_pid = 0;
    }
    update_record_ui_state(0);
    if (G.title_timer_id) {
        XtRemoveTimeOut(G.title_timer_id);
        G.title_timer_id = 0;
    }
    XtVaSetValues(G.toplevel, XmNtitle, "Grab - Video Saved", NULL);
    G.title_timer_id = XtAppAddTimeOut(G.app, 2500, restore_grab_title_cb, NULL);
}

static void record_watch_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    G.record_timer_id = 0;
    if (G.record_pid <= 1) {
        update_record_ui_state(0);
        return;
    }
    int st = 0;
    pid_t r = waitpid(G.record_pid, &st, WNOHANG);
    if (r == G.record_pid || (r < 0 && errno == ECHILD)) {
        G.record_pid = 0;
        update_record_ui_state(0);
        XtVaSetValues(G.toplevel, XmNtitle, "Grab - Video Saved", NULL);
        G.title_timer_id = XtAppAddTimeOut(G.app, 2500, restore_grab_title_cb, NULL);
        return;
    }
    int secs = (int)(time(NULL) - G.record_start_time);
    if (secs < 0) secs = 0;
    char lbl[64];
    snprintf(lbl, sizeof(lbl), "Stop (%02d:%02d)", secs / 60, secs % 60);
    XmString xs = make_string(lbl);
    if (G.record_button) XtVaSetValues(G.record_button, XmNlabelString, xs, NULL);
    XmStringFree(xs);
    G.record_timer_id = XtAppAddTimeOut(G.app, 500, record_watch_timer_cb, NULL);
}

static void start_gui_recording_to_path(const char *path)
{
    if (!path || !path[0]) return;
    int rx = 0, ry = 0, rw = 0, rh = 0;
    int use_crop = 0;
    if (G.target == TARGET_REGION) {
        if (!resolve_interactive_record_region(&rx, &ry, &rw, &rh)) return;
        use_crop = 1;
    }
    snprintf(G.record_out_path, sizeof(G.record_out_path), "%s", path);

    pid_t pid = fork();
    if (pid < 0) {
        show_error_dialog("Recording Error", "Failed to start background screen recorder.");
        return;
    }
    if (pid == 0) {
        const char *exe = G.exec_path[0] ? G.exec_path : "ck-grab";
        char crop_arg[64];
        char delay_arg[16];
        snprintf(delay_arg, sizeof(delay_arg), "%d", G.delay_seconds);
        const char *argv_rec[18];
        int ac = 0;
        argv_rec[ac++] = exe;
        argv_rec[ac++] = "--record";
        argv_rec[ac++] = G.record_out_path;
        argv_rec[ac++] = "--delay";
        argv_rec[ac++] = delay_arg;
        argv_rec[ac++] = G.include_cursor ? "--include-cursor" : "--no-cursor";
        argv_rec[ac++] = G.include_frame ? "--include-frame" : "--no-frame";
        if (use_crop) {
            snprintf(crop_arg, sizeof(crop_arg), "%d,%d,%dx%d", rx, ry, rw, rh);
            argv_rec[ac++] = "--full-screen";
            argv_rec[ac++] = "--crop";
            argv_rec[ac++] = crop_arg;
        } else if (G.target == TARGET_WINDOW) {
            argv_rec[ac++] = "--window";
        } else {
            argv_rec[ac++] = "--full-screen";
        }
        argv_rec[ac] = NULL;
        execvp(exe, (char *const *)argv_rec);
        _exit(127);
    }

    G.record_pid = pid;
    G.record_start_time = time(NULL);
    update_record_ui_state(1);
    XtVaSetValues(G.toplevel, XmNtitle, "Grab - Recording...", NULL);
    G.record_timer_id = XtAppAddTimeOut(G.app, 500, record_watch_timer_cb, NULL);
}

static void on_record_save_ok(Widget w, XtPointer client, XtPointer call)
{
    (void)client;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call;
    char *chosen = NULL;
    if (cbs && cbs->value && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &chosen) && chosen) {
        char final_path[PATH_MAX];
        const char *ext = strrchr(chosen, '.');
        if (!ext || (strcasecmp(ext, ".mp4") != 0 && strcasecmp(ext, ".webm") != 0)) {
            snprintf(final_path, sizeof(final_path), "%s.mp4", chosen);
        } else {
            snprintf(final_path, sizeof(final_path), "%s", chosen);
        }
        XtFree(chosen);
        XtUnmanageChild(w);
        start_gui_recording_to_path(final_path);
        return;
    }
    if (chosen) XtFree(chosen);
    XtUnmanageChild(w);
}

static void on_record_save_cancel(Widget w, XtPointer client, XtPointer call)
{
    (void)client;
    (void)call;
    XtUnmanageChild(w);
}

static void on_record_video(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)client;
    (void)call;
    if (G.record_pid > 1) {
        stop_gui_recording();
        return;
    }
    if (!ck_grab_record_is_supported()) {
        show_error_dialog("Recording Unavailable",
                          "MP4/WebM screen recording support (libavcodec/libavformat) was not enabled in this build.");
        return;
    }
    if (!G.record_save_dialog) {
        G.record_save_dialog = XmCreateFileSelectionDialog(G.toplevel, "recordSaveDialog", NULL, 0);
        Widget helpb = XmFileSelectionBoxGetChild(G.record_save_dialog, XmDIALOG_HELP_BUTTON);
        if (helpb) XtUnmanageChild(helpb);
        XtVaSetValues(XtParent(G.record_save_dialog), XmNtitle, "Record Desktop Video (.mp4 / .webm)", NULL);
        XtAddCallback(G.record_save_dialog, XmNokCallback, on_record_save_ok, NULL);
        XtAddCallback(G.record_save_dialog, XmNcancelCallback, on_record_save_cancel, NULL);
    }
    char def_file[PATH_MAX];
    const char *dir = (G.last_dir && G.last_dir[0]) ? G.last_dir : ".";
    snprintf(def_file, sizeof(def_file), "%s/screencast.mp4", dir);
    XmString xs_dir = make_string(dir);
    XmString xs_spec = make_string(def_file);
    XtVaSetValues(G.record_save_dialog,
                  XmNdirectory, xs_dir,
                  XmNdirSpec, xs_spec,
                  NULL);
    XmStringFree(xs_dir);
    XmStringFree(xs_spec);
    XtManageChild(G.record_save_dialog);
}

static void on_target_select(Widget w, XtPointer client, XtPointer call)
{
    (void)call;
    GrabTarget target = (GrabTarget)(intptr_t)client;
    G.target = target;

    if (G.target_option) {
        XtVaSetValues(G.target_option, XmNmenuHistory, w, NULL);
    }

    update_frame_toggle_sensitivity();
    save_setting_int(KEY_TARGET, G.target);
}

static void session_save_cb(Widget w, XtPointer client, XtPointer call)
{
    (void)client;
    (void)call;
    if (!G.session_data) return;
    session_capture_geometry(w, G.session_data, "x", "y", "w", "h");
    session_save(w, G.session_data, G.exec_path);
}

static void wm_delete_cb(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    if (G.record_pid > 1) {
        stop_gui_recording();
    }
    XtAppContext app = (XtAppContext)client;
    XtAppSetExitFlag(app);
}

static void create_menu(Widget parent)
{
    Widget menubar = XmCreateMenuBar(parent, "menubar", NULL, 0);

    Widget file_pd = XmCreatePulldownMenu(menubar, "filePD", NULL, 0);
    XtVaCreateManagedWidget("File", xmCascadeButtonWidgetClass, menubar, XmNsubMenuId, file_pd, NULL);

    XmString s_rec_menu = make_string("Record Video...");
    G.record_menu_item = XtVaCreateManagedWidget("recordVideoMenu",
                                                 xmPushButtonWidgetClass, file_pd,
                                                 XmNlabelString, s_rec_menu,
                                                 NULL);
    XmStringFree(s_rec_menu);
    XtAddCallback(G.record_menu_item, XmNactivateCallback, on_record_video, NULL);
    XtVaCreateManagedWidget("fileSep", xmSeparatorGadgetClass, file_pd, NULL);

    XmString s_acc = make_string("Alt+F4");
    Widget mi_exit = XtVaCreateManagedWidget("Exit",
                                             xmPushButtonWidgetClass, file_pd,
                                             XmNaccelerator, "Alt<Key>F4",
                                             XmNacceleratorText, s_acc,
                                             NULL);
    XmStringFree(s_acc);
    XtAddCallback(mi_exit, XmNactivateCallback, on_app_exit, NULL);

    Widget settings_pd = XmCreatePulldownMenu(menubar, "settingsPD", NULL, 0);
    XtVaCreateManagedWidget("Settings", xmCascadeButtonWidgetClass, menubar, XmNsubMenuId, settings_pd, NULL);

    XmString s_frame = make_string("Include Window Frame");
    G.include_frame_toggle = XtVaCreateManagedWidget("includeFrame",
                                                     xmToggleButtonWidgetClass, settings_pd,
                                                     XmNlabelString, s_frame,
                                                     XmNset, G.include_frame ? True : False,
                                                     NULL);
    XmStringFree(s_frame);
    XtAddCallback(G.include_frame_toggle, XmNvalueChangedCallback, on_toggle_changed,
                  (XtPointer)KEY_INCLUDE_FRAME);

    XmString s_cursor = make_string("Include Mouse Cursor");
    G.include_cursor_toggle = XtVaCreateManagedWidget("includeCursor",
                                                      xmToggleButtonWidgetClass, settings_pd,
                                                      XmNlabelString, s_cursor,
                                                      XmNset, G.include_cursor ? True : False,
                                                      NULL);
    XmStringFree(s_cursor);
    XtAddCallback(G.include_cursor_toggle, XmNvalueChangedCallback, on_toggle_changed,
                  (XtPointer)KEY_INCLUDE_CURSOR);

    XmString s_hide = make_string("Hide Grab Window");
    G.hide_window_toggle = XtVaCreateManagedWidget("hideGrabWindow",
                                                   xmToggleButtonWidgetClass, settings_pd,
                                                   XmNlabelString, s_hide,
                                                   XmNset, G.hide_window ? True : False,
                                                   NULL);
    XmStringFree(s_hide);
    XtAddCallback(G.hide_window_toggle, XmNvalueChangedCallback, on_toggle_changed,
                  (XtPointer)KEY_HIDE_WINDOW);

    Widget help_pd = XmCreatePulldownMenu(menubar, "helpPD", NULL, 0);
    Widget help_cas = XtVaCreateManagedWidget("Help", xmCascadeButtonWidgetClass, menubar, XmNsubMenuId, help_pd, NULL);
    XtVaSetValues(menubar, XmNmenuHelpWidget, help_cas, NULL);

    Widget mi_about = XtVaCreateManagedWidget("About", xmPushButtonWidgetClass, help_pd, NULL);
    XtAddCallback(mi_about, XmNactivateCallback, on_about, NULL);

    XtManageChild(menubar);
    G.menubar = menubar;
}

static void build_ui(void)
{
    G.mainw = XtVaCreateManagedWidget("mainw",
                                      xmMainWindowWidgetClass, G.toplevel,
                                      XmNshadowThickness, 0,
                                      XmNnoResize, True,
                                      XmNresizePolicy, XmRESIZE_NONE,
                                      NULL);

    create_menu(G.mainw);

    G.work_form = XtVaCreateManagedWidget("workForm",
                                          xmFormWidgetClass, G.mainw,
                                          XmNfractionBase, 100,
                                          XmNmarginWidth, 12,
                                          XmNmarginHeight, 12,
                                          NULL);

    Widget grid = XmVaCreateManagedGridLayout(G.work_form, (char *)"grabGrid",
                                              XmNgridColumns, 2,
                                              XmNgridColumnGap, 12,
                                              XmNgridRowGap, 12,
                                              XmNmarginWidth, 0,
                                              XmNmarginHeight, 0,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              XmNbottomAttachment, XmATTACH_NONE,
                                              NULL);
    static const XmGridTrackSpec cols[2] = {
        { XmGRID_TRACK_AUTO, 0, 72, 0 },
        { XmGRID_TRACK_FLEX, 1, 240, 0 }
    };
    XmGridLayoutSetColumnTracks(grid, cols, 2);
    G.grid_widget = grid;

    XmString s_target = make_string("Target:");
    Widget target_label = XtVaCreateManagedWidget("targetLabel",
                                                  xmLabelWidgetClass, grid,
                                                  XmNlabelString, s_target,
                                                  XmNalignment, XmALIGNMENT_BEGINNING,
                                                  XmNgridRow, 0,
                                                  XmNgridColumn, 0,
                                                  XmNgridHorizontalAlignment, XmGRID_ALIGN_START,
                                                  XmNgridVerticalAlignment, XmGRID_ALIGN_CENTER,
                                                  NULL);
    XmStringFree(s_target);
    (void)target_label;

    Widget target_pd = XmCreatePulldownMenu(G.work_form, "targetPD", NULL, 0);
    XmString s_full = make_string("Full Screen");
    G.target_item_full = XtVaCreateManagedWidget("targetFull",
                                                 xmPushButtonWidgetClass, target_pd,
                                                 XmNlabelString, s_full,
                                                 NULL);
    XmStringFree(s_full);
    XtAddCallback(G.target_item_full, XmNactivateCallback, on_target_select,
                  (XtPointer)(intptr_t)TARGET_FULL_SCREEN);

    XmString s_window = make_string("Active Window");
    G.target_item_window = XtVaCreateManagedWidget("targetWindow",
                                                   xmPushButtonWidgetClass, target_pd,
                                                   XmNlabelString, s_window,
                                                   NULL);
    XmStringFree(s_window);
    XtAddCallback(G.target_item_window, XmNactivateCallback, on_target_select,
                  (XtPointer)(intptr_t)TARGET_WINDOW);

    XmString s_region = make_string("Region (Drag Rectangle)");
    G.target_item_region = XtVaCreateManagedWidget("targetRegion",
                                                   xmPushButtonWidgetClass, target_pd,
                                                   XmNlabelString, s_region,
                                                   NULL);
    XmStringFree(s_region);
    XtAddCallback(G.target_item_region, XmNactivateCallback, on_target_select,
                  (XtPointer)(intptr_t)TARGET_REGION);

    Widget initial_target_item = G.target_item_full;
    if (G.target == TARGET_WINDOW) {
        initial_target_item = G.target_item_window;
    } else if (G.target == TARGET_REGION) {
        initial_target_item = G.target_item_region;
    }

    Arg opt_args[4];
    int n = 0;
    XtSetArg(opt_args[n], XmNsubMenuId, target_pd); n++;
    XtSetArg(opt_args[n], XmNmenuHistory, initial_target_item); n++;
    G.target_option = XmCreateOptionMenu(grid, "targetOption", opt_args, n);
    XtVaSetValues(G.target_option,
                  XmNmarginWidth, 0,
                  XmNmarginHeight, 0,
                  XmNmarginLeft, 0,
                  XmNmarginRight, 0,
                  XmNspacing, 0,
                  XmNborderWidth, 0,
                  XmNgridRow, 0,
                  XmNgridColumn, 1,
                  XmNgridHorizontalAlignment, XmGRID_ALIGN_STRETCH,
                  XmNgridVerticalAlignment, XmGRID_ALIGN_CENTER,
                  NULL);
    Widget option_label = XmOptionLabelGadget(G.target_option);
    if (option_label) {
        XtUnmanageChild(option_label);
    }
    XtManageChild(G.target_option);

    XmString s_delay = make_string("Capture Delay");
    G.delay_scale = XmVaCreateManagedLabeledScale(grid, (char *)"delayScale",
                                                  XmNlabelString, s_delay,
                                                  XmNorientation, XmHORIZONTAL,
                                                  XmNminimum, 0,
                                                  XmNmaximum, 10,
                                                  XmNvalue, G.delay_seconds,
                                                  XmNlabeledScaleUnit, (char *)" s",
                                                  XmNlabeledScaleShowEndpoints, True,
                                                  XmNlabeledScaleShowValue, True,
                                                  XmNgridRow, 1,
                                                  XmNgridColumn, 0,
                                                  XmNgridColumnSpan, 2,
                                                  XmNgridHorizontalAlignment, XmGRID_ALIGN_STRETCH,
                                                  XmNgridVerticalAlignment, XmGRID_ALIGN_CENTER,
                                                  NULL);
    XmStringFree(s_delay);
    XtAddCallback(G.delay_scale, XmNlabeledScaleValueChangedCallback, on_delay_changed, NULL);
    XtAddCallback(G.delay_scale, XmNlabeledScaleDragCallback, on_delay_drag, NULL);

    Arg sep_args[8];
    int sn = 0;
    XtSetArg(sep_args[sn], XmNleftAttachment, XmATTACH_FORM); sn++;
    XtSetArg(sep_args[sn], XmNrightAttachment, XmATTACH_FORM); sn++;
    XtSetArg(sep_args[sn], XmNleftOffset, -12); sn++;
    XtSetArg(sep_args[sn], XmNrightOffset, -12); sn++;
    XtSetArg(sep_args[sn], XmNtopAttachment, XmATTACH_WIDGET); sn++;
    XtSetArg(sep_args[sn], XmNtopWidget, grid); sn++;
    XtSetArg(sep_args[sn], XmNtopOffset, 10); sn++;
    Widget separator = XmCreateSeparatorGadget(G.work_form, "buttonSeparator", sep_args, sn);
    XtManageChild(separator);
    G.separator = separator;

    Widget btn_bar = XmVaCreateManagedStackLayout(G.work_form, (char *)"actionBar",
                                                  XmNorientation, XmHORIZONTAL,
                                                  XmNspacing, 8,
                                                  XmNmarginWidth, 0,
                                                  XmNmarginHeight, 0,
                                                  XmNstackCrossAlignment, XmSTACK_CROSS_STRETCH,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  XmNrightAttachment, XmATTACH_FORM,
                                                  XmNtopAttachment, XmATTACH_WIDGET,
                                                  XmNtopWidget, separator,
                                                  XmNtopOffset, 10,
                                                  XmNbottomAttachment, XmATTACH_FORM,
                                                  XmNbottomOffset, 6,
                                                  NULL);
    G.button_bar = btn_bar;

    XmString s_create = make_string("Create Screenshot");
    Widget create_btn = XmCreatePushButtonGadget(btn_bar, "createButton", NULL, 0);
    XtVaSetValues(create_btn,
                  XmNlabelString, s_create,
                  XmNmarginWidth, 6,
                  XmNmarginHeight, 6,
                  XmNstackExpand, True,
                  XmNstackWeight, 2,
                  NULL);
    XmStringFree(s_create);
    XtAddCallback(create_btn, XmNactivateCallback, on_create_screenshot, NULL);
    XtManageChild(create_btn);
    G.create_button = create_btn;

    XmString s_record = make_string("Record Video...");
    Widget record_btn = XmCreatePushButtonGadget(btn_bar, "recordVideoButton", NULL, 0);
    XtVaSetValues(record_btn,
                  XmNlabelString, s_record,
                  XmNmarginWidth, 6,
                  XmNmarginHeight, 6,
                  XmNstackExpand, True,
                  XmNstackWeight, 2,
                  NULL);
    XmStringFree(s_record);
    XtAddCallback(record_btn, XmNactivateCallback, on_record_video, NULL);
    XtManageChild(record_btn);
    G.record_button = record_btn;

    XmString s_copy = make_string("Copy to Clipboard");
    Widget copy_btn = XmCreatePushButtonGadget(btn_bar, "copyClipboardButton", NULL, 0);
    XtVaSetValues(copy_btn,
                  XmNlabelString, s_copy,
                  XmNmarginWidth, 6,
                  XmNmarginHeight, 6,
                  XmNstackExpand, True,
                  XmNstackWeight, 2,
                  NULL);
    XmStringFree(s_copy);
    XtAddCallback(copy_btn, XmNactivateCallback, on_copy_to_clipboard, NULL);
    XtManageChild(copy_btn);
    G.copy_clip_button = copy_btn;

    XmString s_close = make_string("Close");
    Widget close_btn = XmCreatePushButtonGadget(btn_bar, "closeButton", NULL, 0);
    XtVaSetValues(close_btn,
                  XmNlabelString, s_close,
                  XmNmarginWidth, 6,
                  XmNmarginHeight, 6,
                  XmNstackExpand, True,
                  XmNstackWeight, 1,
                  NULL);
    XmStringFree(s_close);
    XtAddCallback(close_btn, XmNactivateCallback, on_app_exit, NULL);
    XtManageChild(close_btn);
    G.close_button = close_btn;

    XmMainWindowSetAreas(G.mainw, G.menubar, NULL, NULL, NULL, G.work_form);
    XtVaSetValues(G.work_form,
                  XmNdefaultButton, create_btn,
                  XmNcancelButton, close_btn,
                  NULL);

    update_frame_toggle_sensitivity();
}

static void apply_initial_geometry_from_layout(void)
{
    XtWidgetGeometry preferred;
    memset(&preferred, 0, sizeof(preferred));
    XtGeometryResult result = XtQueryGeometry(G.mainw, NULL, &preferred);
    if (result == XtGeometryYes || result == XtGeometryAlmost) {
        Dimension w = preferred.width;
        Dimension h = preferred.height;
        if (w < 580) w = 580;
        if (w > 0 && h > 0) {
            XtVaSetValues(G.toplevel, XmNwidth, w, XmNheight, h, NULL);
        }
    }
}

static void apply_wm_hints(void)
{
    if (!G.toplevel) return;
    unsigned int funcs = MWM_FUNC_ALL ^ (MWM_FUNC_RESIZE | MWM_FUNC_MAXIMIZE);
    XtVaSetValues(G.toplevel,
                  XmNmwmFunctions, funcs,
                  XmNallowShellResize, False,
                  NULL);
}

static void lock_shell_on_map(Widget w, XtPointer client, XEvent *event, Boolean *cont)
{
    (void)client;
    (void)cont;
    if (!event || event->type != MapNotify) return;
    if (G.shell_locked) return;
    Display *dpy = XtDisplay(w);
    Window win = XtWindow(w);
    if (!dpy || !win) return;

    Dimension w_width = 0;
    Dimension w_height = 0;
    XtVaGetValues(w, XmNwidth, &w_width, XmNheight, &w_height, NULL);

    Dimension mainw_h = 0;
    Dimension menu_h = 0;
    Dimension shell_h = w_height;
    Dimension chrome = 0;
    if (G.mainw) {
        XtVaGetValues(G.mainw, XmNheight, &mainw_h, NULL);
    }
    if (G.menubar) {
        XtVaGetValues(G.menubar, XmNheight, &menu_h, NULL);
    }
    if (shell_h > 0 && mainw_h > 0 && shell_h > mainw_h) {
        chrome = shell_h - mainw_h;
    }

    Dimension desired_shell_h = shell_h;
    if (G.work_form && G.grid_widget && G.separator && G.button_bar) {
        XtWidgetGeometry pref;
        Dimension grid_h = 0;
        Dimension sep_h = 0;
        Dimension btn_h = 0;

        memset(&pref, 0, sizeof(pref));
        if (XtQueryGeometry(G.grid_widget, NULL, &pref) != XtGeometryNo && pref.height > 0) {
            grid_h = pref.height;
        } else {
            XtVaGetValues(G.grid_widget, XmNheight, &grid_h, NULL);
        }

        memset(&pref, 0, sizeof(pref));
        if (XtQueryGeometry(G.separator, NULL, &pref) != XtGeometryNo && pref.height > 0) {
            sep_h = pref.height;
        } else {
            XtVaGetValues(G.separator, XmNheight, &sep_h, NULL);
        }

        memset(&pref, 0, sizeof(pref));
        if (XtQueryGeometry(G.button_bar, NULL, &pref) != XtGeometryNo && pref.height > 0) {
            btn_h = pref.height;
        } else {
            XtVaGetValues(G.button_bar, XmNheight, &btn_h, NULL);
        }

        /* Match layout constants from build_ui */
        const int form_margin = 12;
        const int sep_top = 10;
        const int btn_top = 10;
        const int btn_bottom = 6;

        Dimension form_h = (Dimension)(form_margin * 2 +
                                       grid_h +
                                       sep_top + sep_h +
                                       btn_top + btn_h + btn_bottom);

        Dimension desired_mainw_h = form_h + menu_h;
        desired_shell_h = desired_mainw_h + chrome;

        fprintf(stderr,
                "[ck-grab] sizing: grid_h=%u sep_h=%u btn_h=%u menu_h=%u chrome=%u form_h=%u mainw_h=%u shell_h=%u desired_shell_h=%u\n",
                (unsigned)grid_h,
                (unsigned)sep_h,
                (unsigned)btn_h,
                (unsigned)menu_h,
                (unsigned)chrome,
                (unsigned)form_h,
                (unsigned)desired_mainw_h,
                (unsigned)shell_h,
                (unsigned)desired_shell_h);
    }

    if (w_width < 580) {
        XtVaSetValues(w, XmNwidth, 580, NULL);
        w_width = 580;
    }
    if (desired_shell_h > 0 && desired_shell_h != shell_h) {
        XtVaSetValues(w, XmNheight, desired_shell_h, NULL);
        w_height = desired_shell_h;
    }

    XSizeHints hints;
    hints.min_width = (int)w_width;
    hints.min_height = (int)w_height;
    hints.max_width = hints.min_width;
    hints.max_height = hints.min_height;
    hints.flags = PMinSize | PMaxSize;
    XSetWMNormalHints(dpy, win, &hints);
    G.shell_locked = 1;
}

static int parse_crop_geometry(const char *spec, int *x, int *y, int *w, int *h)
{
    if (!spec || !x || !y || !w || !h) return 0;
    int cx = 0, cy = 0, cw = 0, ch = 0;
    if (sscanf(spec, "%d,%d,%dx%d", &cx, &cy, &cw, &ch) == 4 ||
        sscanf(spec, "%d,%d %dx%d", &cx, &cy, &cw, &ch) == 4 ||
        sscanf(spec, "%dx%d+%d+%d", &cw, &ch, &cx, &cy) == 4) {
        if (cw > 0 && ch > 0 && cx >= 0 && cy >= 0) {
            *x = cx;
            *y = cy;
            *w = cw;
            *h = ch;
            return 1;
        }
    }
    return 0;
}

static void strip_cli_capture_args(int *argc_p, char **argv,
                                   const char **cli_out_path,
                                   const char **cli_record_path,
                                   const char **cli_paste_path,
                                   int *cli_stop_record,
                                   int *cli_duration,
                                   int *cli_fps,
                                   uint32_t *cli_pipewire_node,
                                   int *cli_clipboard,
                                   int *cli_target,
                                   int *cli_frame,
                                   int *cli_cursor,
                                   int *cli_delay,
                                   int *cli_fmt)
{
    int dst = 1;
    int argc = *argc_p;
    for (int i = 1; i < argc; ++i) {
        if ((strcmp(argv[i], "--capture") == 0 || strcmp(argv[i], "-o") == 0) && i + 1 < argc) {
            *cli_out_path = argv[++i];
        } else if (strcmp(argv[i], "--record") == 0 && i + 1 < argc) {
            *cli_record_path = argv[++i];
        } else if (strcmp(argv[i], "--stop-recording") == 0) {
            *cli_stop_record = 1;
        } else if (strcmp(argv[i], "--duration") == 0 && i + 1 < argc) {
            *cli_duration = clamp_int(atoi(argv[++i]), 1, 3600);
        } else if (strcmp(argv[i], "--fps") == 0 && i + 1 < argc) {
            *cli_fps = clamp_int(atoi(argv[++i]), 1, 60);
        } else if (strcmp(argv[i], "--pipewire") == 0 && i + 1 < argc) {
            *cli_pipewire_node = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (strcmp(argv[i], "--paste-png") == 0 && i + 1 < argc) {
            *cli_paste_path = argv[++i];
        } else if (strcmp(argv[i], "--clipboard") == 0 || strcmp(argv[i], "-c") == 0) {
            *cli_clipboard = 1;
        } else if (strcmp(argv[i], "--region") == 0 || strcmp(argv[i], "-r") == 0) {
            *cli_target = (int)TARGET_REGION;
        } else if (strcmp(argv[i], "--crop") == 0 && i + 1 < argc) {
            int cx = 0, cy = 0, cw = 0, ch = 0;
            if (parse_crop_geometry(argv[++i], &cx, &cy, &cw, &ch)) {
                G.has_explicit_crop = 1;
                G.crop_x = cx;
                G.crop_y = cy;
                G.crop_w = cw;
                G.crop_h = ch;
            }
        } else if (strcmp(argv[i], "--window") == 0) {
            *cli_target = (int)TARGET_WINDOW;
        } else if (strcmp(argv[i], "--full-screen") == 0) {
            *cli_target = (int)TARGET_FULL_SCREEN;
        } else if (strcmp(argv[i], "--no-frame") == 0) {
            *cli_frame = 0;
        } else if (strcmp(argv[i], "--include-frame") == 0) {
            *cli_frame = 1;
        } else if (strcmp(argv[i], "--no-cursor") == 0) {
            *cli_cursor = 0;
        } else if (strcmp(argv[i], "--include-cursor") == 0) {
            *cli_cursor = 1;
        } else if (strcmp(argv[i], "--delay") == 0 && i + 1 < argc) {
            *cli_delay = clamp_int(atoi(argv[++i]), 0, 10);
        } else if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            const char *f = argv[++i];
            *cli_fmt = (strcasecmp(f, "xpm") == 0) ? (int)FORMAT_XPM : (int)FORMAT_PNG;
        } else {
            argv[dst++] = argv[i];
        }
    }
    argv[dst] = NULL;
    *argc_p = dst;
}

int main(int argc, char *argv[])
{
    int session_loaded = 0;
    const char *cli_out_path = NULL;
    const char *cli_record_path = NULL;
    const char *cli_paste_path = NULL;
    int cli_stop_record = 0;
    int cli_duration = 0;
    int cli_fps = 25;
    uint32_t cli_pipewire_node = 0;
    int cli_clipboard = 0;
    int cli_target = -1, cli_frame = -1, cli_cursor = -1, cli_delay = -1, cli_fmt = -1;

    XtSetLanguageProc(NULL, NULL, NULL);

    strip_cli_capture_args(&argc, argv, &cli_out_path, &cli_record_path, &cli_paste_path,
                           &cli_stop_record, &cli_duration, &cli_fps, &cli_pipewire_node,
                           &cli_clipboard, &cli_target, &cli_frame, &cli_cursor, &cli_delay, &cli_fmt);

    if (cli_stop_record) {
        if (!ck_grab_stop_active_recording()) {
            fprintf(stderr, "ck-grab: no active screen recording found\n");
            return 1;
        }
        return 0;
    }

    char *session_id = session_parse_argument(&argc, argv);
    G.session_data = session_data_create(session_id);
    free(session_id);
    init_exec_path(argv[0]);

    grab_init_settings_defaults();
    grab_load_settings_from_config();
    init_last_dir();

    if (cli_record_path && cli_record_path[0] &&
        (cli_pipewire_node != 0 ||
         (getenv("CK_GRAB_PIPEWIRE_NODE") && strtoul(getenv("CK_GRAB_PIPEWIRE_NODE"), NULL, 10) > 0)) &&
        (cli_target != (int)TARGET_REGION || G.has_explicit_crop)) {
        int delay_s = (cli_delay >= 0) ? cli_delay : G.delay_seconds;
        if (delay_s > 0) {
            sleep((unsigned int)delay_s);
        }
        CkGrabRecordOptions ropts;
        memset(&ropts, 0, sizeof(ropts));
        ropts.out_path = cli_record_path;
        ropts.fps = cli_fps;
        ropts.duration_sec = cli_duration;
        ropts.pipewire_node = cli_pipewire_node;
        ropts.crop_enabled = G.has_explicit_crop;
        ropts.crop_x = G.crop_x;
        ropts.crop_y = G.crop_y;
        ropts.crop_w = G.crop_w;
        ropts.crop_h = G.crop_h;
        int rok = ck_grab_run_recording(&ropts, NULL, NULL);
        session_data_free(G.session_data);
        free(G.last_dir);
        if (!rok) {
            fprintf(stderr, "ck-grab: failed to record video to %s\n", cli_record_path);
            return 1;
        }
        return 0;
    }

    G.toplevel = XtVaAppInitialize(&G.app, "CkGrab", NULL, 0, &argc, argv, NULL, NULL);
    DtInitialize(XtDisplay(G.toplevel), G.toplevel, "CkGrab", "CkGrab");
    XtVaSetValues(G.toplevel,
                  XmNtitle, "Grab",
                  XmNiconName, "Grab",
                  NULL);

    if (cli_paste_path && cli_paste_path[0]) {
        int ok = paste_png_from_clipboard(XtDisplay(G.toplevel), cli_paste_path);
        session_data_free(G.session_data);
        free(G.last_dir);
        if (!ok) {
            fprintf(stderr, "ck-grab: failed to paste image/png from clipboard\n");
            return 1;
        }
        return 0;
    }

    if (G.session_data && session_load(G.toplevel, G.session_data)) {
        session_loaded = 1;
        grab_apply_session_settings();
    }

    if (cli_target >= 0) G.target = (GrabTarget)cli_target;
    if (cli_frame >= 0) G.include_frame = cli_frame;
    if (cli_cursor >= 0) G.include_cursor = cli_cursor;
    if (cli_delay >= 0) G.delay_seconds = cli_delay;
    if (cli_fmt >= 0) G.format = (GrabFormat)cli_fmt;

    if (cli_record_path && cli_record_path[0]) {
        int rx = G.crop_x, ry = G.crop_y, rw = G.crop_w, rh = G.crop_h;
        int crop_on = G.has_explicit_crop;
        if (G.target == TARGET_REGION && !crop_on && cli_pipewire_node == 0) {
            if (!resolve_interactive_record_region(&rx, &ry, &rw, &rh)) {
                session_data_free(G.session_data);
                free(G.last_dir);
                return G.region_canceled ? 2 : 1;
            }
            crop_on = 1;
        }
        if (G.delay_seconds > 0) {
            sleep((unsigned int)G.delay_seconds);
        }
        CkGrabRecordOptions ropts;
        memset(&ropts, 0, sizeof(ropts));
        ropts.out_path = cli_record_path;
        ropts.fps = cli_fps;
        ropts.duration_sec = cli_duration;
        ropts.pipewire_node = cli_pipewire_node;
        ropts.crop_enabled = crop_on;
        ropts.crop_x = rx;
        ropts.crop_y = ry;
        ropts.crop_w = rw;
        ropts.crop_h = rh;
        int rok = ck_grab_run_recording(&ropts, capture_single_video_frame, NULL);
        session_data_free(G.session_data);
        free(G.last_dir);
        if (!rok) {
            fprintf(stderr, "ck-grab: failed to record video to %s\n", cli_record_path);
            return 1;
        }
        return 0;
    }

    if ((cli_out_path && cli_out_path[0]) || cli_clipboard) {
        if (cli_out_path && cli_out_path[0] && cli_fmt < 0) {
            const char *dot = strrchr(cli_out_path, '.');
            if (dot && strcasecmp(dot, ".xpm") == 0) {
                G.format = FORMAT_XPM;
            }
        }
        if (G.delay_seconds > 0) {
            sleep((unsigned int)G.delay_seconds);
        }
        if (!capture_current_image()) {
            if (!G.region_canceled) {
                fprintf(stderr, "ck-grab: failed to capture requested target\n");
            }
            session_data_free(G.session_data);
            free(G.last_dir);
            return G.region_canceled ? 2 : 1;
        }
        int ok = 1;
        if (cli_out_path && cli_out_path[0]) {
            ok = (G.format == FORMAT_XPM)
                     ? write_xpm_file(cli_out_path, G.capture_image)
                     : write_png_file(cli_out_path, G.capture_image);
            if (!ok) {
                fprintf(stderr, "ck-grab: failed to write %s\n", cli_out_path);
            }
        }
        if (ok && cli_clipboard) {
            ok = copy_image_to_clipboard(G.capture_image);
            if (!ok) {
                fprintf(stderr, "ck-grab: failed to copy image/png to clipboard\n");
            }
        }
        free_capture_image();
        session_data_free(G.session_data);
        free(G.last_dir);
        return ok ? 0 : 1;
    }

    grab_sync_settings_to_session();

    build_ui();

    if (session_loaded && G.session_data) {
        session_apply_geometry(G.toplevel, G.session_data, "x", "y", "w", "h");
    } else {
        apply_initial_geometry_from_layout();
    }
    apply_wm_hints();
    XtAddEventHandler(G.toplevel, StructureNotifyMask, False, lock_shell_on_map, NULL);

    Atom wm_delete = XmInternAtom(XtDisplay(G.toplevel), "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(G.toplevel, wm_delete, wm_delete_cb, (XtPointer)G.app);
    XmActivateWMProtocol(G.toplevel, wm_delete);

    Atom wm_save = XmInternAtom(XtDisplay(G.toplevel), "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(G.toplevel, wm_save, session_save_cb, NULL);
    XmActivateWMProtocol(G.toplevel, wm_save);

    XtRealizeWidget(G.toplevel);
    about_set_window_icon_from_xpm(G.toplevel, ck_grab_camera_pm);
    XtAppMainLoop(G.app);

    session_data_free(G.session_data);
    free(G.last_dir);
    return 0;
}
