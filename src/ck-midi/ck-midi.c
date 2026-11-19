/*
 * ck-midi.c — Windows 95-style General MIDI Player for CK Core CDE.
 *
 * Features:
 *   - Single-instance desktop integration (_CK_MIDI_SINGLETON) + live reload
 *   - Dual-backend MIDI playback (FluidSynth .sf2/.sf3 + ALSA Sequencer HW)
 *   - Collapsible 16-Channel General MIDI velocity monitor with Mute / Solo
 *   - High-resolution dynamic CDE desktop icon (32x32, 48x48, 64x64, 96x96)
 *   - Optional headless virtual synth daemon mode (ck-midi --daemon)
 */

#define _POSIX_C_SOURCE 200809L

#include <Dt/Session.h>
#include <Dt/WmSettings.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <Xm/CascadeB.h>
#include <Xm/DialogS.h>
#include <Xm/DrawingA.h>
#include <Xm/FileSB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/MessageB.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/Scale.h>
#include <Xm/Separator.h>
#include <Xm/Text.h>
#include <Xm/ToggleB.h>

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "../shared/about_dialog.h"
#include "../shared/cde_palette.h"
#include "../shared/config_utils.h"
#include "../shared/midi/midi_config.h"
#include "../shared/midi/midi_engine.h"
#include "../shared/midi/midi_icon_layout.h"
#include "../shared/midi/smf_parser.h"
#include "../shared/session_utils.h"
#include "icons/ck-midi.l.pm"
#include "icons/ck-midi.m.pm"

#define CK_MIDI_VIEW_CONF      "ck-midi.view"
#define CK_MIDI_SINGLETON_ATOM "_CK_MIDI_SINGLETON"
#define CK_MIDI_OPEN_ATOM      "_CK_MIDI_OPEN_FILE"
#define CK_MIDI_PATH_ATOM      "_CK_MIDI_OPEN_PATH"
#define CK_MIDI_RELOAD_ATOM    "_CK_MIDI_RELOAD_CONFIG"

#define UI_TICK_MS      50
#define CHAN_ROW_H      18
#define CHAN_CANVAS_H   (16 * CHAN_ROW_H + 8)

typedef struct {
    XtAppContext app_ctx;
    Widget toplevel;
    Widget main_form;

    /* Display & Transport widgets */
    Widget title_label;
    Widget time_label;
    Widget route_label;
    Widget lyric_label;
    Widget seek_scale;
    Widget toggle_loop;
    Widget menu_toggle_channels;
    Widget menu_toggle_loop;

    /* Collapsible 16-Channel Monitor */
    Widget chan_frame;
    Widget chan_canvas;
    Pixmap chan_backbuf;
    Dimension chan_w;
    Dimension chan_h;
    GC chan_gc;
    XFontStruct *chan_font;
    bool show_channels;

    /* Theme colors */
    Pixel col_bg;
    Pixel col_fg;
    Pixel col_top_shadow;
    Pixel col_bot_shadow;
    Pixel col_select;
    Pixel col_meter_on;
    Pixel col_meter_peak;
    Pixel col_mute_active;
    Pixel col_solo_active;

    /* Dynamic Desktop Icon state */
    Pixmap dyn_icon_pixmap;
    GC icon_gc;
    int icon_w;
    int icon_h;
    bool iconified;
    bool using_dyn_icon;
    Window dtwm_win;

    /* Playback state */
    CkMidiConfig cfg;
    CkMidiEngine *engine;
    CkSmfSong song;
    bool has_song;
    char current_file[PATH_MAX];
    bool user_dragging_seek;
    bool updating_seek_scale;
    CkMidiLiveState last_state;
    XtIntervalId ui_timer;

    /* Session & IPC */
    SessionData *session_data;
    char exec_path[PATH_MAX];
    Atom atom_singleton;
    Atom atom_open_file;
    Atom atom_open_path;
    Atom atom_reload_cfg;
} CkMidiApp;

static CkMidiApp g_app;

static void set_label_text(Widget w, const char *text)
{
    if (!w) return;
    XmString xs = XmStringCreateLocalized((char *)(text ? text : ""));
    XtVaSetValues(w, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void format_mm_ss(uint64_t us, char *buf, size_t len)
{
    uint64_t secs = us / 1000000ULL;
    unsigned int mins = (unsigned int)(secs / 60ULL);
    unsigned int rem = (unsigned int)(secs % 60ULL);
    if (mins > 99) mins = 99;
    snprintf(buf, len, "%02u:%02u", mins, rem);
}

static Pixel alloc_named_or_fallback(Display *dpy, Colormap cmap, const char *hex, Pixel fallback)
{
    XColor exact, screen_col;
    if (XAllocNamedColor(dpy, cmap, hex, &screen_col, &exact)) {
        return screen_col.pixel;
    }
    return fallback;
}

static void spawn_detached(const char *prog, const char *arg1, const char *arg2)
{
    char sibling[PATH_MAX];
    const char *use_prog = prog;
    if (prog && strchr(prog, '/') == NULL && g_app.exec_path[0]) {
        snprintf(sibling, sizeof(sibling), "%s", g_app.exec_path);
        char *slash = strrchr(sibling, '/');
        if (slash) {
            *(slash + 1) = '\0';
            strncat(sibling, prog, sizeof(sibling) - strlen(sibling) - 1);
            if (access(sibling, X_OK) == 0) {
                use_prog = sibling;
            }
        }
    }
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        char *argv[4] = { (char *)use_prog, (char *)arg1, (char *)arg2, NULL };
        execvp(argv[0], argv);
        _exit(127);
    }
}

static bool resolve_demo_midi_path(const char *filename, char *out_path, size_t out_len)
{
    char cand[PATH_MAX];
    if (g_app.exec_path[0]) {
        snprintf(cand, sizeof(cand), "%s", g_app.exec_path);
        char *slash = strrchr(cand, '/');
        if (slash) {
            *slash = '\0';
            char rel1[PATH_MAX];
            snprintf(rel1, sizeof(rel1), "%.*s/../share/ck-core/midi/%s",
                     (int)(sizeof(rel1) - 64), cand, filename);
            if (access(rel1, R_OK) == 0) {
                snprintf(out_path, out_len, "%s", rel1);
                return true;
            }
            snprintf(rel1, sizeof(rel1), "%.*s/../../assets/midi/%s",
                     (int)(sizeof(rel1) - 64), cand, filename);
            if (access(rel1, R_OK) == 0) {
                snprintf(out_path, out_len, "%s", rel1);
                return true;
            }
        }
    }
    const char *dirs[] = {
        "assets/midi",
        "/usr/local/share/ck-core/midi",
        "/usr/dt/share/ck-core/midi",
        NULL
    };
    for (int i = 0; dirs[i]; ++i) {
        snprintf(cand, sizeof(cand), "%s/%s", dirs[i], filename);
        if (access(cand, R_OK) == 0) {
            snprintf(out_path, out_len, "%s", cand);
            return true;
        }
    }
    return false;
}

/* ---------- Single-Instance Client Forwarding ---------- */

static bool try_forward_to_existing_instance(const char *midi_file)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return false;

    Atom sel = XInternAtom(dpy, CK_MIDI_SINGLETON_ATOM, False);
    Atom open_atom = XInternAtom(dpy, CK_MIDI_OPEN_ATOM, False);
    Atom path_atom = XInternAtom(dpy, CK_MIDI_PATH_ATOM, False);
    Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);

    Window owner = XGetSelectionOwner(dpy, sel);
    if (owner == None) {
        XCloseDisplay(dpy);
        return false;
    }

    char abs_path[PATH_MAX] = {0};
    if (midi_file && midi_file[0]) {
        if (!realpath(midi_file, abs_path)) {
            snprintf(abs_path, sizeof(abs_path), "%s", midi_file);
        }
        XChangeProperty(dpy, owner, path_atom, utf8, 8, PropModeReplace,
                        (const unsigned char *)abs_path, (int)strlen(abs_path));
    }

    XClientMessageEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ClientMessage;
    ev.window = owner;
    ev.message_type = open_atom;
    ev.format = 32;
    ev.data.l[0] = midi_file && midi_file[0] ? 1 : 0;
    XSendEvent(dpy, owner, False, NoEventMask, (XEvent *)&ev);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return true;
}

/* ---------- Dynamic CDE Desktop Icon (32x32..96x96) ---------- */

static Window find_dtwm_window(Display *dpy)
{
    int screen = DefaultScreen(dpy);
    Window root = RootWindow(dpy, screen);
    Atom info_atom = XInternAtom(dpy, "_MOTIF_WM_INFO", True);
    if (info_atom != None) {
        Atom actual = None;
        int format = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char *data = NULL;
        if (XGetWindowProperty(dpy, root, info_atom, 0, 2, False, AnyPropertyType,
                               &actual, &format, &nitems, &after, &data) == Success &&
            data && format == 32 && nitems >= 2) {
            Window w = (Window)((unsigned long *)data)[1];
            XFree(data);
            return w;
        }
        if (data) XFree(data);
    }
    return None;
}

static bool dtwm_shows_open_window_icons(Display *dpy)
{
    if (!g_app.dtwm_win) g_app.dtwm_win = find_dtwm_window(dpy);
    Atom prop = XInternAtom(dpy, _XA_DT_WM_SETTINGS_V1, True);
    if (prop == None) return false;

    Window targets[2] = { g_app.dtwm_win, RootWindow(dpy, DefaultScreen(dpy)) };
    for (int i = 0; i < 2; ++i) {
        if (targets[i] == None) continue;
        Atom actual = None;
        int format = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char *data = NULL;
        if (XGetWindowProperty(dpy, targets[i], prop, 0, 2, False, XA_CARDINAL,
                               &actual, &format, &nitems, &after, &data) == Success &&
            data && format == 32 && nitems >= 2 && actual == XA_CARDINAL) {
            unsigned long *vals = (unsigned long *)data;
            bool on = (vals[0] == DT_WM_SETTINGS_V1_VERSION) &&
                      ((vals[1] & DT_WM_SETTINGS_V1_SHOW_OPEN_WINDOW_ICONS) != 0);
            XFree(data);
            return on;
        }
        if (data) XFree(data);
    }
    return false;
}

static void query_wm_icon_size(Display *dpy, int *out_w, int *out_h)
{
    int best_w = 48, best_h = 48;
    int count = 0;
    XIconSize *sizes = NULL;
    if (XGetIconSizes(dpy, RootWindow(dpy, DefaultScreen(dpy)), &sizes, &count) &&
        sizes && count > 0) {
        best_w = 0;
        best_h = 0;
        for (int i = 0; i < count; ++i) {
            int w = sizes[i].max_width > 0 ? sizes[i].max_width : sizes[i].min_width;
            int h = sizes[i].max_height > 0 ? sizes[i].max_height : sizes[i].min_height;
            if (w > best_w) best_w = w;
            if (h > best_h) best_h = h;
        }
    }
    if (sizes) XFree(sizes);
    if (best_w < 24) best_w = 48;
    if (best_h < 24) best_h = 48;
    *out_w = best_w;
    *out_h = best_h;
}

/* 3x5 crisp pixel font for 0..9 and ':' */
static const uint8_t DIGIT_3X5[11][5] = {
    { 0x7, 0x5, 0x5, 0x5, 0x7 }, /* 0 */
    { 0x2, 0x6, 0x2, 0x2, 0x7 }, /* 1 */
    { 0x7, 0x1, 0x7, 0x4, 0x7 }, /* 2 */
    { 0x7, 0x1, 0x7, 0x1, 0x7 }, /* 3 */
    { 0x5, 0x5, 0x7, 0x1, 0x1 }, /* 4 */
    { 0x7, 0x4, 0x7, 0x1, 0x7 }, /* 5 */
    { 0x7, 0x4, 0x7, 0x5, 0x7 }, /* 6 */
    { 0x7, 0x1, 0x1, 0x1, 0x1 }, /* 7 */
    { 0x7, 0x5, 0x7, 0x5, 0x7 }, /* 8 */
    { 0x7, 0x5, 0x7, 0x1, 0x7 }, /* 9 */
    { 0x0, 0x2, 0x0, 0x2, 0x0 }  /* : */
};

static void draw_pixel_glyph(Display *dpy, Drawable drw, GC gc, int x, int y, int scale, int idx)
{
    if (idx < 0 || idx > 10) return;
    for (int row = 0; row < 5; ++row) {
        uint8_t bits = DIGIT_3X5[idx][row];
        for (int col = 0; col < 3; ++col) {
            if (bits & (1u << (2 - col))) {
                XFillRectangle(dpy, drw, gc,
                               x + col * scale, y + row * scale,
                               (unsigned int)scale, (unsigned int)scale);
            }
        }
    }
}

static void render_dynamic_icon(const CkMidiLiveState *st)
{
    if (!XtIsRealized(g_app.toplevel)) return;
    Display *dpy = XtDisplay(g_app.toplevel);
    Window win = XtWindow(g_app.toplevel);
    int screen = DefaultScreen(dpy);

    bool active = st->playing && (g_app.iconified || dtwm_shows_open_window_icons(dpy));
    if (!active) {
        if (g_app.using_dyn_icon) {
            int idle_w = 48, idle_h = 48;
            query_wm_icon_size(dpy, &idle_w, &idle_h);
            about_set_window_icon_from_xpm(g_app.toplevel, idle_w <= 32 ? ck_midi_m_pm : ck_midi_l_pm);
            XtVaSetValues(g_app.toplevel, XmNiconName, "MIDI Player", NULL);
            g_app.using_dyn_icon = false;
        }
        return;
    }

    int target_w = 48, target_h = 48;
    query_wm_icon_size(dpy, &target_w, &target_h);

    if (!g_app.icon_gc) {
        g_app.icon_gc = XCreateGC(dpy, win, 0, NULL);
    }
    if (g_app.dyn_icon_pixmap == None || g_app.icon_w != target_w || g_app.icon_h != target_h) {
        if (g_app.dyn_icon_pixmap != None) {
            XFreePixmap(dpy, g_app.dyn_icon_pixmap);
        }
        g_app.dyn_icon_pixmap = XCreatePixmap(dpy, win,
                                              (unsigned int)target_w,
                                              (unsigned int)target_h,
                                              (unsigned int)DefaultDepth(dpy, screen));
        g_app.icon_w = target_w;
        g_app.icon_h = target_h;
    }

    CkMidiIconLayout lay;
    ck_midi_compute_icon_layout(target_w, target_h, &lay);

    /* Outer beveled tile */
    XSetForeground(dpy, g_app.icon_gc, g_app.col_bg);
    XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, 0, 0,
                   (unsigned int)target_w, (unsigned int)target_h);

    XSetForeground(dpy, g_app.icon_gc, g_app.col_top_shadow);
    XDrawLine(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, 0, 0, target_w - 1, 0);
    XDrawLine(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, 0, 0, 0, target_h - 1);
    XSetForeground(dpy, g_app.icon_gc, g_app.col_bot_shadow);
    XDrawLine(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, 0, target_h - 1, target_w - 1, target_h - 1);
    XDrawLine(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, target_w - 1, 0, target_w - 1, target_h - 1);

    /* Top dark LED time band */
    XSetForeground(dpy, g_app.icon_gc, BlackPixel(dpy, screen));
    XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                   lay.margin, lay.header_y,
                   (unsigned int)(target_w - 2 * lay.margin),
                   (unsigned int)lay.header_h);

    char mmss[16];
    format_mm_ss(st->position_us, mmss, sizeof(mmss));
    int glyph_w = 3 * lay.digit_scale;
    int glyph_gap = lay.digit_scale;
    int total_text_w = 5 * glyph_w + 4 * glyph_gap;
    int tx = (target_w - total_text_w) / 2;
    int ty = lay.header_y + (lay.header_h - 5 * lay.digit_scale) / 2;

    XSetForeground(dpy, g_app.icon_gc, g_app.col_meter_on);
    for (int i = 0; i < 5 && mmss[i]; ++i) {
        int gidx = (mmss[i] == ':') ? 10 : (mmss[i] - '0');
        draw_pixel_glyph(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                         tx + i * (glyph_w + glyph_gap), ty, lay.digit_scale, gidx);
    }

    /* Segmented equalizer bars */
    int bars_pct[8] = {0};
    ck_midi_fold_channel_bars(st->channel_level, lay.bar_count, bars_pct);

    int total_bars_w = lay.bar_count * lay.bar_width + (lay.bar_count - 1) * lay.bar_gap;
    int bx0 = (target_w - total_bars_w) / 2;
    int stride = lay.segment_h + lay.segment_gap;
    int max_segs = (lay.bars_height + lay.segment_gap) / stride;
    if (max_segs < 1) max_segs = 1;

    for (int b = 0; b < lay.bar_count; ++b) {
        int bx = bx0 + b * (lay.bar_width + lay.bar_gap);
        XSetForeground(dpy, g_app.icon_gc, BlackPixel(dpy, screen));
        XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                       bx, lay.bars_top,
                       (unsigned int)lay.bar_width, (unsigned int)lay.bars_height);

        int lit = (bars_pct[b] * max_segs + 50) / 100;
        for (int s = 0; s < lit; ++s) {
            int sy = lay.bars_top + lay.bars_height - (s + 1) * stride + lay.segment_gap;
            if (sy < lay.bars_top) break;
            XSetForeground(dpy, g_app.icon_gc,
                           (s >= (max_segs * 3) / 4) ? g_app.col_meter_peak : g_app.col_meter_on);
            XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                           bx, sy, (unsigned int)lay.bar_width, (unsigned int)lay.segment_h);
        }
    }

    XWMHints *hints = XGetWMHints(dpy, win);
    if (!hints) hints = XAllocWMHints();
    if (hints) {
        hints->flags |= IconPixmapHint;
        hints->flags &= ~IconMaskHint;
        hints->icon_pixmap = g_app.dyn_icon_pixmap;
        hints->icon_mask = None;
        XSetWMHints(dpy, win, hints);
        XFree(hints);
    }
    XtVaSetValues(g_app.toplevel, XmNiconName, mmss, NULL);
    g_app.using_dyn_icon = true;
}

/* ---------- 16-Channel General MIDI Canvas ---------- */

static void draw_channel_monitor(void)
{
    if (!g_app.show_channels || !g_app.chan_canvas || !XtIsRealized(g_app.chan_canvas)) return;
    Display *dpy = XtDisplay(g_app.chan_canvas);
    Window win = XtWindow(g_app.chan_canvas);
    int screen = DefaultScreen(dpy);

    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.chan_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 100) w = 480;
    if (h < CHAN_CANVAS_H) h = CHAN_CANVAS_H;

    if (!g_app.chan_gc) {
        g_app.chan_gc = XCreateGC(dpy, win, 0, NULL);
        g_app.chan_font = XLoadQueryFont(dpy, "-*-helvetica-medium-r-normal-*-12-*");
        if (!g_app.chan_font) g_app.chan_font = XLoadQueryFont(dpy, "fixed");
        if (g_app.chan_font) XSetFont(dpy, g_app.chan_gc, g_app.chan_font->fid);
    }

    if (g_app.chan_backbuf == None || g_app.chan_w != w || g_app.chan_h != h) {
        if (g_app.chan_backbuf != None) XFreePixmap(dpy, g_app.chan_backbuf);
        g_app.chan_backbuf = XCreatePixmap(dpy, win, w, h, (unsigned int)DefaultDepth(dpy, screen));
        g_app.chan_w = w;
        g_app.chan_h = h;
    }

    XSetForeground(dpy, g_app.chan_gc, g_app.col_select);
    XFillRectangle(dpy, g_app.chan_backbuf, g_app.chan_gc, 0, 0, w, h);

    int patch_x = 84;
    int meter_x = 250;
    int meter_w = (int)w - meter_x - 8;
    if (meter_w < 40) meter_w = 40;

    for (int ch = 0; ch < 16; ++ch) {
        int y = 4 + ch * CHAN_ROW_H;
        bool muted = g_app.last_state.channel_muted[ch];
        bool solo = g_app.last_state.channel_solo[ch];

        /* [M] and [S] mini toggle buttons at x=6..24 and x=28..46 */
        XSetForeground(dpy, g_app.chan_gc, muted ? g_app.col_mute_active : g_app.col_bg);
        XFillRectangle(dpy, g_app.chan_backbuf, g_app.chan_gc, 6, y + 1, 18, CHAN_ROW_H - 3);
        XSetForeground(dpy, g_app.chan_gc, g_app.col_fg);
        XDrawRectangle(dpy, g_app.chan_backbuf, g_app.chan_gc, 6, y + 1, 18, CHAN_ROW_H - 3);
        XDrawString(dpy, g_app.chan_backbuf, g_app.chan_gc, 11, y + CHAN_ROW_H - 5, "M", 1);

        XSetForeground(dpy, g_app.chan_gc, solo ? g_app.col_solo_active : g_app.col_bg);
        XFillRectangle(dpy, g_app.chan_backbuf, g_app.chan_gc, 27, y + 1, 18, CHAN_ROW_H - 3);
        XSetForeground(dpy, g_app.chan_gc, g_app.col_fg);
        XDrawRectangle(dpy, g_app.chan_backbuf, g_app.chan_gc, 27, y + 1, 18, CHAN_ROW_H - 3);
        XDrawString(dpy, g_app.chan_backbuf, g_app.chan_gc, 33, y + CHAN_ROW_H - 5, "S", 1);

        /* Channel number + GM patch name */
        char ch_lbl[16];
        snprintf(ch_lbl, sizeof(ch_lbl), "Ch %2d", ch + 1);
        XSetForeground(dpy, g_app.chan_gc, g_app.col_fg);
        XDrawString(dpy, g_app.chan_backbuf, g_app.chan_gc, 50, y + CHAN_ROW_H - 5,
                    ch_lbl, (int)strlen(ch_lbl));

        const char *pname = ck_smf_gm_program_name(g_app.last_state.channel_program[ch], ch == 9);
        char ptrunc[28];
        snprintf(ptrunc, sizeof(ptrunc), "%-24.24s", pname);
        XDrawString(dpy, g_app.chan_backbuf, g_app.chan_gc, patch_x, y + CHAN_ROW_H - 5,
                    ptrunc, (int)strlen(ptrunc));

        /* Velocity bar trough */
        XSetForeground(dpy, g_app.chan_gc, BlackPixel(dpy, screen));
        XFillRectangle(dpy, g_app.chan_backbuf, g_app.chan_gc,
                       meter_x, y + 2, (unsigned int)meter_w, CHAN_ROW_H - 5);

        int fill_w = ((int)g_app.last_state.channel_level[ch] * (meter_w - 2)) / 127;
        if (fill_w > 0 && !muted) {
            XSetForeground(dpy, g_app.chan_gc,
                           fill_w > (meter_w * 3) / 4 ? g_app.col_meter_peak : g_app.col_meter_on);
            XFillRectangle(dpy, g_app.chan_backbuf, g_app.chan_gc,
                           meter_x + 1, y + 3, (unsigned int)fill_w, CHAN_ROW_H - 7);
        }
    }

    XCopyArea(dpy, g_app.chan_backbuf, win, g_app.chan_gc, 0, 0, w, h, 0, 0);
}

static void on_chan_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    draw_channel_monitor();
}

static void on_chan_input_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmDrawingAreaCallbackStruct *cbs = (XmDrawingAreaCallbackStruct *)call_data;
    if (!cbs || !cbs->event || cbs->event->type != ButtonPress) return;
    XButtonEvent *bev = &cbs->event->xbutton;
    if (bev->button != Button1) return;

    int ch = (bev->y - 4) / CHAN_ROW_H;
    if (ch < 0 || ch >= 16) return;

    if (bev->x >= 6 && bev->x <= 24) {
        bool next = !g_app.last_state.channel_muted[ch];
        ck_midi_engine_set_channel_mute(g_app.engine, ch, next);
        ck_midi_engine_get_state(g_app.engine, &g_app.last_state);
        draw_channel_monitor();
    } else if (bev->x >= 27 && bev->x <= 45) {
        bool next = !g_app.last_state.channel_solo[ch];
        ck_midi_engine_set_channel_solo(g_app.engine, ch, next);
        ck_midi_engine_get_state(g_app.engine, &g_app.last_state);
        draw_channel_monitor();
    }
}

/* ---------- Song Loading & Transport ---------- */

static const char *find_current_lyric(uint64_t pos_us)
{
    if (!g_app.has_song || g_app.song.text_count == 0) return NULL;
    const char *best = NULL;
    for (size_t i = 0; i < g_app.song.text_count; ++i) {
        if (g_app.song.texts[i].time_us <= pos_us) {
            best = g_app.song.texts[i].text;
        } else {
            break;
        }
    }
    return best;
}

static void update_transport_ui(void)
{
    ck_midi_engine_get_state(g_app.engine, &g_app.last_state);
    const CkMidiLiveState *st = &g_app.last_state;

    char pos_s[16], dur_s[16], time_line[96];
    format_mm_ss(st->position_us, pos_s, sizeof(pos_s));
    format_mm_ss(st->duration_us, dur_s, sizeof(dur_s));
    if (g_app.has_song) {
        snprintf(time_line, sizeof(time_line), "%s / %s   |   %.0f BPM   |   SMF%u",
                 pos_s, dur_s, st->current_bpm, g_app.song.format);
    } else {
        snprintf(time_line, sizeof(time_line), "00:00 / 00:00   |   --- BPM");
    }
    set_label_text(g_app.time_label, time_line);

    char route_line[220];
    if (st->last_error[0]) {
        snprintf(route_line, sizeof(route_line), "Error: %s", st->last_error);
    } else {
        const char *state_word = st->playing ? (st->paused ? "Paused" : "Playing") : "Stopped";
        snprintf(route_line, sizeof(route_line), "%s  -  Output: %s", state_word, st->backend_label);
    }
    set_label_text(g_app.route_label, route_line);

    const char *lyric = find_current_lyric(st->position_us);
    if (lyric && lyric[0]) {
        set_label_text(g_app.lyric_label, lyric);
    } else if (g_app.has_song && g_app.song.copyright[0]) {
        set_label_text(g_app.lyric_label, g_app.song.copyright);
    } else {
        set_label_text(g_app.lyric_label, g_app.has_song ? "General MIDI Sequence Ready" : "Open a .mid file or choose File -> Play Demo");
    }

    if (!g_app.user_dragging_seek && g_app.seek_scale) {
        int permille = 0;
        if (st->duration_us > 0) {
            permille = (int)((st->position_us * 1000ULL) / st->duration_us);
            if (permille > 1000) permille = 1000;
        }
        g_app.updating_seek_scale = true;
        XmScaleSetValue(g_app.seek_scale, permille);
        g_app.updating_seek_scale = false;
    }

    draw_channel_monitor();
    render_dynamic_icon(st);
}

static void ui_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    update_transport_ui();
    g_app.ui_timer = XtAppAddTimeOut(g_app.app_ctx, UI_TICK_MS, ui_timer_cb, NULL);
}

static bool load_midi_file(const char *path, bool autoplay)
{
    CkSmfSong parsed;
    char err[256] = {0};
    if (!ck_smf_parse_file(path, &parsed, err, sizeof(err))) {
        set_label_text(g_app.lyric_label, err[0] ? err : "Failed to parse MIDI file");
        return false;
    }

    ck_midi_engine_stop(g_app.engine);
    ck_smf_free(&g_app.song);
    g_app.song = parsed;
    g_app.has_song = true;

    if (!realpath(path, g_app.current_file)) {
        snprintf(g_app.current_file, sizeof(g_app.current_file), "%s", path);
    }

    ck_midi_engine_load_song(g_app.engine, &g_app.song);
    set_label_text(g_app.title_label, g_app.song.title[0] ? g_app.song.title : path);

    char win_title[320];
    snprintf(win_title, sizeof(win_title), "%s - MIDI Player",
             g_app.song.title[0] ? g_app.song.title : "Untitled");
    XtVaSetValues(g_app.toplevel, XmNtitle, win_title, NULL);

    if (autoplay) {
        ck_midi_engine_play(g_app.engine);
    }
    update_transport_ui();
    return true;
}

/* ---------- Transport & Menu Callbacks ---------- */

static void on_play_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    if (!g_app.has_song) {
        char demo[PATH_MAX];
        if (resolve_demo_midi_path("canyon-horizon.mid", demo, sizeof(demo))) {
            load_midi_file(demo, true);
            return;
        }
    }
    ck_midi_engine_play(g_app.engine);
    update_transport_ui();
}

static void on_pause_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    CkMidiLiveState st;
    ck_midi_engine_get_state(g_app.engine, &st);
    if (st.playing) {
        ck_midi_engine_pause(g_app.engine, !st.paused);
        update_transport_ui();
    }
}

static void on_stop_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    ck_midi_engine_stop(g_app.engine);
    update_transport_ui();
}

static void on_rewind_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    ck_midi_engine_seek_us(g_app.engine, 0);
    update_transport_ui();
}

static void on_seek_drag_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    if (g_app.updating_seek_scale) return;
    g_app.user_dragging_seek = true;
}

static void on_seek_changed_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    if (g_app.updating_seek_scale) return;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    g_app.user_dragging_seek = false;
    if (cbs && g_app.has_song && g_app.song.duration_us > 0) {
        uint64_t target = ((uint64_t)cbs->value * g_app.song.duration_us) / 1000ULL;
        ck_midi_engine_seek_us(g_app.engine, target);
        update_transport_ui();
    }
}

static void set_loop_enabled(bool on)
{
    ck_midi_engine_set_loop(g_app.engine, on);
    if (g_app.toggle_loop)
        XmToggleButtonSetState(g_app.toggle_loop, on ? True : False, False);
    if (g_app.menu_toggle_loop)
        XmToggleButtonSetState(g_app.menu_toggle_loop, on ? True : False, False);
    config_write_int(CK_MIDI_VIEW_CONF, "loop", on ? 1 : 0);
}

static void on_loop_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs) set_loop_enabled(cbs->set ? true : false);
}

static void apply_channel_monitor_visibility(bool show)
{
    g_app.show_channels = show;
    if (g_app.menu_toggle_channels) {
        XmToggleButtonSetState(g_app.menu_toggle_channels, show ? True : False, False);
    }
    if (g_app.chan_frame) {
        if (show) {
            XtManageChild(g_app.chan_frame);
            draw_channel_monitor();
        } else {
            XtUnmanageChild(g_app.chan_frame);
        }
    }
    config_write_int(CK_MIDI_VIEW_CONF, "show_channels", show ? 1 : 0);
}

static void on_toggle_channels_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs) apply_channel_monitor_visibility(cbs->set ? true : false);
}

static void on_file_dialog_ok_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        load_midi_file(path, true);
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_fsb_cancel_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    XtUnmanageChild(w);
}

static void on_unmanage_client_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    if (client_data) XtUnmanageChild((Widget)client_data);
}

static void on_open_file_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget fsb = NULL;
    if (!fsb) {
        fsb = XmCreateFileSelectionDialog(g_app.toplevel, "openMidiDialog", NULL, 0);
        XtVaSetValues(XtParent(fsb), XmNtitle, "Open MIDI File", NULL);
        XmString pat = XmStringCreateLocalized("*.mid*");
        XtVaSetValues(fsb, XmNpattern, pat, NULL);
        XmStringFree(pat);
        XtAddCallback(fsb, XmNokCallback, on_file_dialog_ok_cb, NULL);
        XtAddCallback(fsb, XmNcancelCallback, on_fsb_cancel_cb, NULL);
        Widget help_btn = XmFileSelectionBoxGetChild(fsb, XmDIALOG_HELP_BUTTON);
        if (help_btn) XtUnmanageChild(help_btn);
    }
    XtManageChild(fsb);
}

static void on_play_demo_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)call_data;
    const char *demo_name = (const char *)client_data;
    char path[PATH_MAX];
    if (resolve_demo_midi_path(demo_name, path, sizeof(path))) {
        load_midi_file(path, true);
    } else {
        set_label_text(g_app.lyric_label, "Demo MIDI file not found.");
    }
}

static void on_track_info_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget info_dlg = NULL;
    static Widget info_text = NULL;
    if (!info_dlg) {
        Widget shell = XmCreateDialogShell(g_app.toplevel, "trackInfoShell", NULL, 0);
        XtVaSetValues(shell, XmNtitle, "MIDI Track Information", NULL);
        info_dlg = XtVaCreateWidget("infoForm", xmFormWidgetClass, shell,
                                    XmNmarginWidth, 10, XmNmarginHeight, 10,
                                    XmNwidth, 460, XmNheight, 300, NULL);
        XmString close_xs = XmStringCreateLocalized("Close");
        Widget btn_close = XtVaCreateManagedWidget("btnInfoClose", xmPushButtonWidgetClass, info_dlg,
                                                   XmNlabelString, close_xs,
                                                   XmNbottomAttachment, XmATTACH_FORM,
                                                   XmNrightAttachment, XmATTACH_FORM,
                                                   XmNmarginWidth, 14, NULL);
        XmStringFree(close_xs);
        XtAddCallback(btn_close, XmNactivateCallback, on_unmanage_client_cb, info_dlg);

        Arg targs[8];
        int tn = 0;
        XtSetArg(targs[tn], XmNeditable, False); tn++;
        XtSetArg(targs[tn], XmNeditMode, XmMULTI_LINE_EDIT); tn++;
        XtSetArg(targs[tn], XmNwordWrap, True); tn++;
        info_text = XmCreateScrolledText(info_dlg, "infoText", targs, tn);
        XtVaSetValues(XtParent(info_text),
                      XmNtopAttachment, XmATTACH_FORM,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_WIDGET,
                      XmNbottomWidget, btn_close,
                      XmNbottomOffset, 8,
                      NULL);
        XtManageChild(info_text);
    }

    char buf[8192];
    if (!g_app.has_song) {
        snprintf(buf, sizeof(buf), "No MIDI sequence currently loaded.");
    } else {
        char dur_s[16];
        format_mm_ss(g_app.song.duration_us, dur_s, sizeof(dur_s));
        size_t off = (size_t)snprintf(buf, sizeof(buf),
            "Title: %s\n"
            "File: %s\n"
            "Copyright: %s\n"
            "Format: SMF %u (%u tracks, division %u)\n"
            "Duration: %s  |  Initial Tempo: %.1f BPM\n\n"
            "Text / Lyrics Events:\n",
            g_app.song.title[0] ? g_app.song.title : "(Untitled)",
            g_app.current_file[0] ? g_app.current_file : "(In-memory)",
            g_app.song.copyright[0] ? g_app.song.copyright : "(None)",
            g_app.song.format, g_app.song.track_count, g_app.song.division,
            dur_s, g_app.song.initial_bpm);

        for (size_t i = 0; i < g_app.song.text_count && off + 160 < sizeof(buf); ++i) {
            char ts[16];
            format_mm_ss(g_app.song.texts[i].time_us, ts, sizeof(ts));
            off += (size_t)snprintf(buf + off, sizeof(buf) - off, "[%s] %s\n",
                                    ts, g_app.song.texts[i].text);
        }
        if (g_app.song.text_count == 0 && off + 32 < sizeof(buf)) {
            snprintf(buf + off, sizeof(buf) - off, "(None)\n");
        }
    }
    XmTextSetString(info_text, buf);
    XtManageChild(info_dlg);
}

static void on_open_sound_settings_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    spawn_detached("ck-sound", "--tab", "midi");
}

static void on_open_mixer_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    spawn_detached("ck-mixer", NULL, NULL);
}

static void on_about_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget about_shell = NULL;
    if (!about_shell) {
        Widget nb = about_dialog_build(g_app.toplevel, "aboutMidi", "About MIDI Player", &about_shell);
        about_add_standard_pages(nb, 1, "MIDI Player",
                                 "CK Core MIDI Player",
                                 "General MIDI player with FluidSynth wavetable and ALSA hardware support",
                                 True);
    }
    XtManageChild(about_shell);
    XtPopup(XtParent(about_shell), XtGrabNone);
}

/* ---------- X11 Event Handler (Iconify + IPC Messages) ---------- */

static void toplevel_event_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)client_data;
    *cont = True;
    if (!event) return;

    if (event->type == UnmapNotify) {
        g_app.iconified = true;
    } else if (event->type == MapNotify) {
        g_app.iconified = false;
    } else if (event->type == ClientMessage) {
        Display *dpy = XtDisplay(g_app.toplevel);
        Window win = XtWindow(g_app.toplevel);
        if (event->xclient.message_type == g_app.atom_reload_cfg) {
            ck_midi_config_load(&g_app.cfg);
            ck_midi_engine_reload_config(g_app.engine, &g_app.cfg);
            update_transport_ui();
        } else if (event->xclient.message_type == g_app.atom_open_file) {
            XMapRaised(dpy, win);
            if (event->xclient.data.l[0] != 0) {
                Atom actual = None;
                int format = 0;
                unsigned long nitems = 0, after = 0;
                unsigned char *prop = NULL;
                if (XGetWindowProperty(dpy, win, g_app.atom_open_path, 0, 1024, True,
                                       AnyPropertyType, &actual, &format,
                                       &nitems, &after, &prop) == Success &&
                    prop && nitems > 0) {
                    char path[PATH_MAX];
                    size_t copy_n = nitems < sizeof(path) - 1 ? nitems : sizeof(path) - 1;
                    memcpy(path, prop, copy_n);
                    path[copy_n] = '\0';
                    XFree(prop);
                    load_midi_file(path, true);
                } else if (prop) {
                    XFree(prop);
                }
            }
        }
    }
}

static void on_save_yourself_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    if (!g_app.session_data) return;
    session_capture_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
    session_data_set_int(g_app.session_data, "show_channels", g_app.show_channels ? 1 : 0);
    session_data_set_int(g_app.session_data, "loop", g_app.last_state.loop ? 1 : 0);
    if (g_app.current_file[0]) {
        session_data_set(g_app.session_data, "file", g_app.current_file);
        session_data_set_int(g_app.session_data, "pos_ms",
                             (int)(g_app.last_state.position_us / 1000ULL));
    }
    session_save(g_app.toplevel, g_app.session_data, g_app.exec_path);
}

static void on_quit_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    if (g_app.ui_timer != 0) {
        XtRemoveTimeOut(g_app.ui_timer);
        g_app.ui_timer = 0;
    }
    if (g_app.engine) {
        ck_midi_engine_destroy(g_app.engine);
        g_app.engine = NULL;
    }
    ck_smf_free(&g_app.song);
    session_data_free(g_app.session_data);
    exit(0);
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--daemon") == 0) {
            return ck_midi_run_virtual_daemon();
        }
    }

    memset(&g_app, 0, sizeof(g_app));
    ssize_t exe_n = readlink("/proc/self/exe", g_app.exec_path, sizeof(g_app.exec_path) - 1);
    if (exe_n > 0) g_app.exec_path[exe_n] = '\0';
    else snprintf(g_app.exec_path, sizeof(g_app.exec_path), "%s", argv[0]);

    char *session_id = session_parse_argument(&argc, argv);
    bool force_new_window = false;
    const char *initial_file = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--new-window") == 0) {
            force_new_window = true;
        } else if (argv[i][0] != '-' && !initial_file) {
            initial_file = argv[i];
        }
    }

    if (!force_new_window && !session_id && try_forward_to_existing_instance(initial_file)) {
        return 0;
    }

    g_app.session_data = session_data_create(session_id);
    free(session_id);

    ck_midi_config_load(&g_app.cfg);
    g_app.engine = ck_midi_engine_create(&g_app.cfg);
    g_app.show_channels = config_read_int(CK_MIDI_VIEW_CONF, "show_channels", 0) != 0;
    bool init_loop = config_read_int(CK_MIDI_VIEW_CONF, "loop", 0) != 0;
    ck_midi_engine_set_loop(g_app.engine, init_loop);

    XtSetLanguageProc(NULL, NULL, NULL);
    g_app.toplevel = XtVaAppInitialize(&g_app.app_ctx, "CkMidi", NULL, 0,
                                       &argc, argv, NULL,
                                       XmNtitle, "MIDI Player",
                                       XmNiconName, "MIDI Player",
                                       XmNminWidth, 460,
                                       XmNminHeight, 195,
                                       NULL);

    Display *dpy = XtDisplay(g_app.toplevel);
    int screen = DefaultScreen(dpy);
    Colormap cmap = DefaultColormap(dpy, screen);

    g_app.main_form = XtVaCreateManagedWidget("mainForm", xmFormWidgetClass, g_app.toplevel,
                                              XmNwidth, 500,
                                              NULL);

    XtVaGetValues(g_app.main_form,
                  XmNbackground, &g_app.col_bg,
                  XmNforeground, &g_app.col_fg,
                  XmNtopShadowColor, &g_app.col_top_shadow,
                  XmNbottomShadowColor, &g_app.col_bot_shadow,
                  NULL);

    CdePalette pal;
    if (cde_palette_read(dpy, screen, cmap, &pal)) {
        g_app.col_bg = pal.set[pal.secondary].bg.pixel;
        g_app.col_fg = pal.set[pal.secondary].fg.pixel;
        g_app.col_top_shadow = pal.set[pal.secondary].ts.pixel;
        g_app.col_bot_shadow = pal.set[pal.secondary].bs.pixel;
        g_app.col_select = pal.set[pal.secondary].sc.pixel;
    } else {
        g_app.col_select = g_app.col_bg;
    }
    g_app.col_meter_on   = alloc_named_or_fallback(dpy, cmap, "#26d068", WhitePixel(dpy, screen));
    g_app.col_meter_peak = alloc_named_or_fallback(dpy, cmap, "#f4c828", WhitePixel(dpy, screen));
    g_app.col_mute_active = alloc_named_or_fallback(dpy, cmap, "#d84040", g_app.col_bot_shadow);
    g_app.col_solo_active = alloc_named_or_fallback(dpy, cmap, "#e8b824", g_app.col_top_shadow);

    /* Menu bar */
    Widget menubar = XmCreateMenuBar(g_app.main_form, "menubar", NULL, 0);
    XtVaSetValues(menubar,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(menubar);

    /* File menu */
    Widget file_menu = XmCreatePulldownMenu(menubar, "fileMenu", NULL, 0);
    XmString f_xs = XmStringCreateLocalized("File");
    XtVaCreateManagedWidget("fileCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, f_xs, XmNmnemonic, 'F', XmNsubMenuId, file_menu, NULL);
    XmStringFree(f_xs);

    XmString o_xs = XmStringCreateLocalized("Open MIDI File...");
    XmString o_acc = XmStringCreateLocalized("Ctrl+O");
    Widget mi_open = XtVaCreateManagedWidget("miOpen", xmPushButtonWidgetClass, file_menu,
                                             XmNlabelString, o_xs,
                                             XmNaccelerator, "Ctrl<Key>o",
                                             XmNacceleratorText, o_acc, NULL);
    XmStringFree(o_xs);
    XmStringFree(o_acc);
    XtAddCallback(mi_open, XmNactivateCallback, on_open_file_cb, NULL);

    XtVaCreateManagedWidget("sep1", xmSeparatorWidgetClass, file_menu, NULL);

    XmString d1_xs = XmStringCreateLocalized("Play Demo: Canyon Horizon");
    Widget mi_d1 = XtVaCreateManagedWidget("miDemo1", xmPushButtonWidgetClass, file_menu,
                                           XmNlabelString, d1_xs, NULL);
    XmStringFree(d1_xs);
    XtAddCallback(mi_d1, XmNactivateCallback, on_play_demo_cb, (XtPointer)"canyon-horizon.mid");

    XmString d2_xs = XmStringCreateLocalized("Play Demo: Bach Prelude in C");
    Widget mi_d2 = XtVaCreateManagedWidget("miDemo2", xmPushButtonWidgetClass, file_menu,
                                           XmNlabelString, d2_xs, NULL);
    XmStringFree(d2_xs);
    XtAddCallback(mi_d2, XmNactivateCallback, on_play_demo_cb, (XtPointer)"bach-prelude-c.mid");

    XtVaCreateManagedWidget("sep2", xmSeparatorWidgetClass, file_menu, NULL);

    XmString q_xs = XmStringCreateLocalized("Exit");
    XmString q_acc = XmStringCreateLocalized("Ctrl+Q");
    Widget mi_exit = XtVaCreateManagedWidget("miExit", xmPushButtonWidgetClass, file_menu,
                                             XmNlabelString, q_xs,
                                             XmNaccelerator, "Ctrl<Key>q",
                                             XmNacceleratorText, q_acc, NULL);
    XmStringFree(q_xs);
    XmStringFree(q_acc);
    XtAddCallback(mi_exit, XmNactivateCallback, on_quit_cb, NULL);

    /* View menu */
    Widget view_menu = XmCreatePulldownMenu(menubar, "viewMenu", NULL, 0);
    XmString v_xs = XmStringCreateLocalized("View");
    XtVaCreateManagedWidget("viewCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, v_xs, XmNmnemonic, 'V', XmNsubMenuId, view_menu, NULL);
    XmStringFree(v_xs);

    XmString ch_xs = XmStringCreateLocalized("16-Channel GM Monitor");
    XmString ch_acc = XmStringCreateLocalized("Ctrl+M");
    g_app.menu_toggle_channels = XtVaCreateManagedWidget("miChannels", xmToggleButtonWidgetClass, view_menu,
                                                         XmNlabelString, ch_xs,
                                                         XmNset, g_app.show_channels ? True : False,
                                                         XmNaccelerator, "Ctrl<Key>m",
                                                         XmNacceleratorText, ch_acc, NULL);
    XmStringFree(ch_xs);
    XmStringFree(ch_acc);
    XtAddCallback(g_app.menu_toggle_channels, XmNvalueChangedCallback, on_toggle_channels_cb, NULL);

    XmString ti_xs = XmStringCreateLocalized("Track Info & Lyrics...");
    Widget mi_info = XtVaCreateManagedWidget("miTrackInfo", xmPushButtonWidgetClass, view_menu,
                                             XmNlabelString, ti_xs, NULL);
    XmStringFree(ti_xs);
    XtAddCallback(mi_info, XmNactivateCallback, on_track_info_cb, NULL);

    /* Options menu */
    Widget opt_menu = XmCreatePulldownMenu(menubar, "optMenu", NULL, 0);
    XmString op_xs = XmStringCreateLocalized("Options");
    XtVaCreateManagedWidget("optCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, op_xs, XmNmnemonic, 'O', XmNsubMenuId, opt_menu, NULL);
    XmStringFree(op_xs);

    XmString lp_xs = XmStringCreateLocalized("Loop Playback");
    g_app.menu_toggle_loop = XtVaCreateManagedWidget("miLoop", xmToggleButtonWidgetClass, opt_menu,
                                                     XmNlabelString, lp_xs,
                                                     XmNset, init_loop ? True : False, NULL);
    XmStringFree(lp_xs);
    XtAddCallback(g_app.menu_toggle_loop, XmNvalueChangedCallback, on_loop_toggle_cb, NULL);

    XtVaCreateManagedWidget("sep3", xmSeparatorWidgetClass, opt_menu, NULL);

    XmString ss_xs = XmStringCreateLocalized("Sound & MIDI Settings...");
    Widget mi_snd = XtVaCreateManagedWidget("miSoundSettings", xmPushButtonWidgetClass, opt_menu,
                                            XmNlabelString, ss_xs, NULL);
    XmStringFree(ss_xs);
    XtAddCallback(mi_snd, XmNactivateCallback, on_open_sound_settings_cb, NULL);

    XmString mx_xs = XmStringCreateLocalized("Audio Volume Mixer...");
    Widget mi_mix = XtVaCreateManagedWidget("miMixer", xmPushButtonWidgetClass, opt_menu,
                                            XmNlabelString, mx_xs, NULL);
    XmStringFree(mx_xs);
    XtAddCallback(mi_mix, XmNactivateCallback, on_open_mixer_cb, NULL);

    /* Help menu */
    Widget help_menu = XmCreatePulldownMenu(menubar, "helpMenu", NULL, 0);
    XmString h_xs = XmStringCreateLocalized("Help");
    Widget help_cascade = XtVaCreateManagedWidget("helpCascade", xmCascadeButtonWidgetClass, menubar,
                                                  XmNlabelString, h_xs, XmNmnemonic, 'H',
                                                  XmNsubMenuId, help_menu, NULL);
    XmStringFree(h_xs);
    XtVaSetValues(menubar, XmNmenuHelpWidget, help_cascade, NULL);

    XmString ab_xs = XmStringCreateLocalized("About MIDI Player...");
    Widget mi_about = XtVaCreateManagedWidget("miAbout", xmPushButtonWidgetClass, help_menu,
                                              XmNlabelString, ab_xs, NULL);
    XmStringFree(ab_xs);
    XtAddCallback(mi_about, XmNactivateCallback, on_about_cb, NULL);

    /* Sunken Beveled Readout Panel */
    Widget lcd_frame = XtVaCreateManagedWidget("lcdFrame", xmFrameWidgetClass, g_app.main_form,
                                               XmNshadowType, XmSHADOW_IN,
                                               XmNtopAttachment, XmATTACH_WIDGET,
                                               XmNtopWidget, menubar,
                                               XmNtopOffset, 8,
                                               XmNleftAttachment, XmATTACH_FORM,
                                               XmNleftOffset, 10,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               XmNrightOffset, 10,
                                               NULL);
    Widget lcd_form = XtVaCreateManagedWidget("lcdForm", xmFormWidgetClass, lcd_frame,
                                              XmNmarginWidth, 10,
                                              XmNmarginHeight, 6,
                                              NULL);

    XmString init_l1 = XmStringCreateLocalized("No MIDI File Loaded");
    g_app.title_label = XtVaCreateManagedWidget("titleLabel", xmLabelWidgetClass, lcd_form,
                                                XmNlabelString, init_l1,
                                                XmNalignment, XmALIGNMENT_BEGINNING,
                                                XmNrecomputeSize, False,
                                                XmNtopAttachment, XmATTACH_FORM,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                NULL);
    XmStringFree(init_l1);

    XmString init_l2 = XmStringCreateLocalized("00:00 / 00:00   |   --- BPM");
    g_app.time_label = XtVaCreateManagedWidget("timeLabel", xmLabelWidgetClass, lcd_form,
                                               XmNlabelString, init_l2,
                                               XmNalignment, XmALIGNMENT_BEGINNING,
                                               XmNrecomputeSize, False,
                                               XmNtopAttachment, XmATTACH_WIDGET,
                                               XmNtopWidget, g_app.title_label,
                                               XmNtopOffset, 3,
                                               XmNleftAttachment, XmATTACH_FORM,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               NULL);
    XmStringFree(init_l2);

    XmString init_l3 = XmStringCreateLocalized("Stopped");
    g_app.route_label = XtVaCreateManagedWidget("routeLabel", xmLabelWidgetClass, lcd_form,
                                                XmNlabelString, init_l3,
                                                XmNalignment, XmALIGNMENT_BEGINNING,
                                                XmNrecomputeSize, False,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, g_app.time_label,
                                                XmNtopOffset, 3,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                NULL);
    XmStringFree(init_l3);

    XmString init_l4 = XmStringCreateLocalized("Open a .mid file or choose File -> Play Demo");
    g_app.lyric_label = XtVaCreateManagedWidget("lyricLabel", xmLabelWidgetClass, lcd_form,
                                                XmNlabelString, init_l4,
                                                XmNalignment, XmALIGNMENT_BEGINNING,
                                                XmNrecomputeSize, False,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, g_app.route_label,
                                                XmNtopOffset, 3,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                XmNbottomAttachment, XmATTACH_FORM,
                                                NULL);
    XmStringFree(init_l4);

    /* Seek Scrubber Scale */
    g_app.seek_scale = XtVaCreateManagedWidget("seekScale", xmScaleWidgetClass, g_app.main_form,
                                               XmNorientation, XmHORIZONTAL,
                                               XmNminimum, 0,
                                               XmNmaximum, 1000,
                                               XmNvalue, 0,
                                               XmNshowValue, False,
                                               XmNtopAttachment, XmATTACH_WIDGET,
                                               XmNtopWidget, lcd_frame,
                                               XmNtopOffset, 6,
                                               XmNleftAttachment, XmATTACH_FORM,
                                               XmNleftOffset, 10,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               XmNrightOffset, 10,
                                               NULL);
    XtAddCallback(g_app.seek_scale, XmNdragCallback, on_seek_drag_cb, NULL);
    XtAddCallback(g_app.seek_scale, XmNvalueChangedCallback, on_seek_changed_cb, NULL);

    /* Transport Controls Bar */
    Widget transport_rc = XtVaCreateManagedWidget("transportRc", xmRowColumnWidgetClass, g_app.main_form,
                                                  XmNorientation, XmHORIZONTAL,
                                                  XmNpacking, XmPACK_TIGHT,
                                                  XmNspacing, 8,
                                                  XmNtopAttachment, XmATTACH_WIDGET,
                                                  XmNtopWidget, g_app.seek_scale,
                                                  XmNtopOffset, 4,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  XmNleftOffset, 10,
                                                  NULL);

    struct { const char *name; const char *label; XtCallbackProc cb; } btns[] = {
        { "btnRewind", "|<<",     on_rewind_cb },
        { "btnPlay",   "Play",    on_play_cb },
        { "btnPause",  "Pause",   on_pause_cb },
        { "btnStop",   "Stop",    on_stop_cb },
        { "btnOpen",   "Open...", on_open_file_cb }
    };
    for (size_t i = 0; i < sizeof(btns) / sizeof(btns[0]); ++i) {
        XmString bxs = XmStringCreateLocalized((char *)btns[i].label);
        Widget b = XtVaCreateManagedWidget(btns[i].name, xmPushButtonWidgetClass, transport_rc,
                                           XmNlabelString, bxs,
                                           XmNmarginWidth, 10,
                                           XmNmarginHeight, 4,
                                           NULL);
        XmStringFree(bxs);
        XtAddCallback(b, XmNactivateCallback, btns[i].cb, NULL);
    }

    XmString loop_xs = XmStringCreateLocalized("Loop");
    g_app.toggle_loop = XtVaCreateManagedWidget("toggleLoop", xmToggleButtonWidgetClass, transport_rc,
                                                XmNlabelString, loop_xs,
                                                XmNset, init_loop ? True : False,
                                                NULL);
    XmStringFree(loop_xs);
    XtAddCallback(g_app.toggle_loop, XmNvalueChangedCallback, on_loop_toggle_cb, NULL);

    /* Collapsible 16-Channel GM Monitor Frame */
    g_app.chan_frame = XtVaCreateWidget("chanFrame", xmFrameWidgetClass, g_app.main_form,
                                        XmNshadowType, XmSHADOW_IN,
                                        XmNtopAttachment, XmATTACH_WIDGET,
                                        XmNtopWidget, transport_rc,
                                        XmNtopOffset, 6,
                                        XmNleftAttachment, XmATTACH_FORM,
                                        XmNleftOffset, 10,
                                        XmNrightAttachment, XmATTACH_FORM,
                                        XmNrightOffset, 10,
                                        XmNbottomAttachment, XmATTACH_FORM,
                                        XmNbottomOffset, 10,
                                        NULL);
    g_app.chan_canvas = XtVaCreateManagedWidget("chanCanvas", xmDrawingAreaWidgetClass, g_app.chan_frame,
                                                XmNheight, CHAN_CANVAS_H,
                                                XmNwidth, 540,
                                                NULL);
    XtAddCallback(g_app.chan_canvas, XmNexposeCallback, on_chan_expose_cb, NULL);
    XtAddCallback(g_app.chan_canvas, XmNinputCallback, on_chan_input_cb, NULL);

    if (g_app.show_channels) {
        XtManageChild(g_app.chan_frame);
    } else {
        XtVaSetValues(transport_rc, XmNbottomAttachment, XmATTACH_FORM, XmNbottomOffset, 8, NULL);
    }

    /* Restore CDE session if applicable */
    if (session_load(g_app.toplevel, g_app.session_data)) {
        session_apply_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
        bool sess_ch = session_data_get_int(g_app.session_data, "show_channels", g_app.show_channels ? 1 : 0) != 0;
        if (sess_ch != g_app.show_channels) apply_channel_monitor_visibility(sess_ch);
        bool sess_loop = session_data_get_int(g_app.session_data, "loop", init_loop ? 1 : 0) != 0;
        set_loop_enabled(sess_loop);
        const char *sess_file = session_data_get(g_app.session_data, "file");
        if (sess_file && sess_file[0] && !initial_file) {
            if (load_midi_file(sess_file, false)) {
                int pos_ms = session_data_get_int(g_app.session_data, "pos_ms", 0);
                if (pos_ms > 0) ck_midi_engine_seek_us(g_app.engine, (uint64_t)pos_ms * 1000ULL);
            }
        }
    }

    XtRealizeWidget(g_app.toplevel);
    {
        int idle_w = 48, idle_h = 48;
        query_wm_icon_size(dpy, &idle_w, &idle_h);
        about_set_window_icon_from_xpm(g_app.toplevel, idle_w <= 32 ? ck_midi_m_pm : ck_midi_l_pm);
    }

    /* Register singleton selection + event listener */
    g_app.atom_singleton  = XInternAtom(dpy, CK_MIDI_SINGLETON_ATOM, False);
    g_app.atom_open_file  = XInternAtom(dpy, CK_MIDI_OPEN_ATOM, False);
    g_app.atom_open_path  = XInternAtom(dpy, CK_MIDI_PATH_ATOM, False);
    g_app.atom_reload_cfg = XInternAtom(dpy, CK_MIDI_RELOAD_ATOM, False);
    if (!force_new_window) {
        XSetSelectionOwner(dpy, g_app.atom_singleton, XtWindow(g_app.toplevel), CurrentTime);
    }
    XtAddEventHandler(g_app.toplevel, StructureNotifyMask | NoEventMask, True,
                      toplevel_event_handler, NULL);

    Atom wm_delete = XmInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_delete, on_quit_cb, NULL);
    Atom wm_save = XmInternAtom(dpy, "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_save, on_save_yourself_cb, NULL);

    if (initial_file) {
        load_midi_file(initial_file, true);
    } else {
        update_transport_ui();
    }

    g_app.ui_timer = XtAppAddTimeOut(g_app.app_ctx, UI_TICK_MS, ui_timer_cb, NULL);
    XtAppMainLoop(g_app.app_ctx);
    return 0;
}
