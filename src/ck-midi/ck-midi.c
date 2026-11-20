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

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/inotify.h>
#endif

#include "../shared/about_dialog.h"
#include "../shared/cde_palette.h"
#include "../shared/config_utils.h"
#include "../shared/midi/midi_config.h"
#include "../shared/midi/midi_engine.h"
#include "../shared/midi/midi_icon_layout.h"
#include "../shared/midi/smf_parser.h"
#include "../shared/midi/soundfont_catalog.h"
#include "../shared/session_utils.h"
#include "icons/ck-midi.l.pm"
#include "icons/ck-midi.m.pm"

#define CK_MIDI_VIEW_CONF      "ck-midi.view"
#define CK_MIDI_SINGLETON_ATOM "_CK_MIDI_SINGLETON"
#define CK_MIDI_CLIENT_ATOM    "_CK_MIDI_CLIENT"
#define CK_MIDI_OPEN_ATOM      "_CK_MIDI_OPEN_FILE"
#define CK_MIDI_PATH_ATOM      "_CK_MIDI_OPEN_PATH"
#define CK_MIDI_RELOAD_ATOM    "_CK_MIDI_RELOAD_CONFIG"

#define UI_TICK_MS      50

typedef struct {
    XtAppContext app_ctx;
    Widget toplevel;
    Widget main_form;
    Widget transport_form;

    /* Flicker-free double-buffered 4-line readout & Transport widgets */
    Widget lcd_canvas;
    Pixmap lcd_backbuf;
    Dimension lcd_buf_w;
    Dimension lcd_buf_h;
    GC lcd_gc;
    XmRenderTable lcd_rt;
    Dimension lcd_line_h;
    Pixel lcd_bg;
    Pixel lcd_fg;
    char lcd_lines[4][256];
    bool lcd_dirty;

    Widget seek_scale;
    int last_seek_permille;
    Widget toggle_loop;
    Widget btn_channels;
    Widget menu_toggle_channels;
    Widget menu_toggle_loop;

    /* Collapsible 16-Channel Monitor */
    Widget chan_frame;
    Widget chan_canvas;
    Pixmap chan_static_buf;
    Pixmap chan_backbuf;
    Dimension chan_w;
    Dimension chan_h;
    GC chan_gc;
    int chan_row_h;
    int chan_live_row_h;
    int chan_min_h;
    int chan_btn_w;
    int chan_mute_x;
    int chan_solo_x;
    Dimension compact_h;
    Dimension min_chan_win_h;
    Dimension expanded_h;
    Dimension saved_expanded_h;
    uint64_t ignore_configure_until_ms;
    int pending_programmatic_h;
    XtIntervalId resize_snap_timer;
    int last_cfg_h;
    bool in_user_resize;
    bool resize_started_with_channels;
    bool show_channels;
    bool chan_static_valid;
    bool chan_cache_valid;
    Dimension prev_chan_w;
    Dimension prev_chan_h;
    uint8_t prev_chan_level[16];
    uint8_t prev_chan_program[16];
    bool prev_chan_muted[16];
    bool prev_chan_solo[16];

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
    unsigned int wm_poll_tick;
    bool cached_open_win_icons;
    int cached_wm_icon_w;
    int cached_wm_icon_h;
    bool icon_cache_valid;
    int prev_icon_w;
    int prev_icon_h;
    char prev_icon_mmss[16];
    int prev_icon_bars[8];

    /* Playback state */
    CkMidiConfig cfg;
    char last_resolved_route[256];
    char last_resolved_sf[1024];
    CkMidiEngine *engine;
    CkSmfSong song;
    bool has_song;
    char current_file[PATH_MAX];
    bool user_dragging_seek;
    bool updating_seek_scale;
    CkMidiLiveState last_state;
    XtIntervalId ui_timer;

    /* Live config-change listener */
    char cfg_file_path[1024];
    int cfg_inotify_fd;
    XtInputId cfg_input_id;
    bool cfg_stat_exists;
    time_t cfg_stat_mtime;
    long cfg_stat_nsec;
    off_t cfg_stat_size;
    ino_t cfg_stat_ino;
    unsigned int cfg_poll_tick;

    /* Session & IPC */
    SessionData *session_data;
    char exec_path[PATH_MAX];
    Atom atom_singleton;
    Atom atom_client;
    Atom atom_open_file;
    Atom atom_open_path;
    Atom atom_reload_cfg;
} CkMidiApp;

static CkMidiApp g_app;

enum {
    LCD_LINE_TITLE = 0,
    LCD_LINE_TIME  = 1,
    LCD_LINE_ROUTE = 2,
    LCD_LINE_LYRIC = 3
};

static bool store_lcd_line(int idx, const char *text)
{
    if (idx < 0 || idx >= 4) return false;
    char tmp[sizeof(g_app.lcd_lines[0])];
    snprintf(tmp, sizeof(tmp), "%s", text ? text : "");
    if (strcmp(g_app.lcd_lines[idx], tmp) == 0) {
        return false;
    }
    memcpy(g_app.lcd_lines[idx], tmp, sizeof(tmp));
    g_app.lcd_dirty = true;
    return true;
}

static void draw_lcd_readout(void)
{
    if (!g_app.lcd_canvas || !XtIsRealized(g_app.lcd_canvas)) return;
    Display *dpy = XtDisplay(g_app.lcd_canvas);
    Window win = XtWindow(g_app.lcd_canvas);
    int screen = DefaultScreen(dpy);

    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.lcd_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 60 || h < 20) return;

    if (!g_app.lcd_gc) {
        g_app.lcd_gc = XCreateGC(dpy, win, 0, NULL);
    }

    if (g_app.lcd_backbuf == None || w > g_app.lcd_buf_w || h > g_app.lcd_buf_h) {
        Dimension alloc_w = w > 1024 ? w : 1024;
        Dimension alloc_h = h > 256 ? h : 256;
        Pixmap next_buf = XCreatePixmap(dpy, win, alloc_w, alloc_h,
                                        (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.lcd_backbuf != None) {
            XFreePixmap(dpy, g_app.lcd_backbuf);
        }
        g_app.lcd_backbuf = next_buf;
        g_app.lcd_buf_w = alloc_w;
        g_app.lcd_buf_h = alloc_h;
    }

    XSetForeground(dpy, g_app.lcd_gc, g_app.lcd_bg);
    XFillRectangle(dpy, g_app.lcd_backbuf, g_app.lcd_gc, 0, 0, w, h);

    XSetForeground(dpy, g_app.lcd_gc, g_app.lcd_fg);
    XSetBackground(dpy, g_app.lcd_gc, g_app.lcd_bg);

    int pad_x = 12;
    int pad_y = 8;
    int gap_y = 4;
    int line_h = g_app.lcd_line_h > 0 ? (int)g_app.lcd_line_h : 18;
    Dimension draw_w = w > (Dimension)(2 * pad_x) ? (Dimension)(w - 2 * pad_x) : 1;

    XRectangle clip;
    clip.x = (short)pad_x;
    clip.y = 0;
    clip.width = (unsigned short)draw_w;
    clip.height = (unsigned short)h;

    for (int i = 0; i < 4; ++i) {
        if (!g_app.lcd_lines[i][0]) continue;
        XmString xs = XmStringCreateLocalized(g_app.lcd_lines[i]);
        Position y = (Position)(pad_y + i * (line_h + gap_y));
        XmStringDraw(dpy, g_app.lcd_backbuf, g_app.lcd_rt, xs, g_app.lcd_gc,
                     (Position)pad_x, y, draw_w,
                     XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &clip);
        XmStringFree(xs);
    }

    XCopyArea(dpy, g_app.lcd_backbuf, win, g_app.lcd_gc, 0, 0, w, h, 0, 0);
    g_app.lcd_dirty = false;
}

static void on_lcd_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    draw_lcd_readout();
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
    }
    return 0;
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

    if (st->playing) {
        if ((g_app.wm_poll_tick++ % 20u) == 0u || g_app.cached_wm_icon_w <= 0) {
            g_app.cached_open_win_icons = dtwm_shows_open_window_icons(dpy);
            query_wm_icon_size(dpy, &g_app.cached_wm_icon_w, &g_app.cached_wm_icon_h);
        }
    }

    bool active = st->playing && (g_app.iconified || g_app.cached_open_win_icons);
    if (!active) {
        if (g_app.using_dyn_icon) {
            int idle_w = 48, idle_h = 48;
            query_wm_icon_size(dpy, &idle_w, &idle_h);
            about_set_window_icon_from_xpm(g_app.toplevel, idle_w <= 32 ? ck_midi_m_pm : ck_midi_l_pm);
            XtVaSetValues(g_app.toplevel, XmNiconName, "MIDI Player", NULL);
            g_app.using_dyn_icon = false;
            g_app.icon_cache_valid = false;
        }
        return;
    }

    int target_w = g_app.cached_wm_icon_w > 0 ? g_app.cached_wm_icon_w : 48;
    int target_h = g_app.cached_wm_icon_h > 0 ? g_app.cached_wm_icon_h : 48;

    CkMidiIconLayout lay;
    ck_midi_compute_icon_layout(target_w, target_h, &lay);

    char mmss[16];
    format_mm_ss(st->position_us, mmss, sizeof(mmss));

    int bars_pct[8] = {0};
    ck_midi_fold_channel_bars(st->channel_level, lay.bar_count, bars_pct);

    if (g_app.using_dyn_icon && g_app.icon_cache_valid &&
        g_app.prev_icon_w == target_w && g_app.prev_icon_h == target_h &&
        strcmp(g_app.prev_icon_mmss, mmss) == 0 &&
        memcmp(g_app.prev_icon_bars, bars_pct, sizeof(bars_pct)) == 0) {
        return;
    }

    if (!g_app.icon_gc) {
        g_app.icon_gc = XCreateGC(dpy, win, 0, NULL);
    }
    if (g_app.dyn_icon_pixmap == None || g_app.icon_w != target_w || g_app.icon_h != target_h) {
        Pixmap next_pix = XCreatePixmap(dpy, win,
                                        (unsigned int)target_w,
                                        (unsigned int)target_h,
                                        (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.dyn_icon_pixmap != None) {
            XFreePixmap(dpy, g_app.dyn_icon_pixmap);
        }
        g_app.dyn_icon_pixmap = next_pix;
        g_app.icon_w = target_w;
        g_app.icon_h = target_h;
    }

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
    if (!g_app.icon_cache_valid || strcmp(g_app.prev_icon_mmss, mmss) != 0) {
        XtVaSetValues(g_app.toplevel, XmNiconName, mmss, NULL);
    }
    g_app.prev_icon_w = target_w;
    g_app.prev_icon_h = target_h;
    snprintf(g_app.prev_icon_mmss, sizeof(g_app.prev_icon_mmss), "%s", mmss);
    memcpy(g_app.prev_icon_bars, bars_pct, sizeof(bars_pct));
    g_app.icon_cache_valid = true;
    g_app.using_dyn_icon = true;
}

/* ---------- 16-Channel General MIDI Canvas ---------- */

static void compute_channel_columns(int canvas_w, int row_h,
                                    int *out_btn_w, int *out_mute_x, int *out_solo_x,
                                    int *out_ch_x, int *out_patch_x, int *out_patch_w,
                                    int *out_meter_x, int *out_meter_w)
{
    int btn_w = row_h - 2;
    if (btn_w < 20) btn_w = 20;
    if (btn_w > 28) btn_w = 28;
    int mute_x = 8;
    int solo_x = mute_x + btn_w + 4;
    int ch_x = solo_x + btn_w + 10;

    int ch_col_w = 52;
    int patch_col_w = 210;
    if (g_app.lcd_rt) {
        XmString ch_xs = XmStringCreateLocalized("Ch 16");
        Dimension cw = XmStringWidth(g_app.lcd_rt, ch_xs);
        XmStringFree(ch_xs);
        if ((int)cw + 8 > ch_col_w) ch_col_w = (int)cw + 8;

        XmString p_xs = XmStringCreateLocalized("Acoustic Grand Piano  ");
        Dimension pw = XmStringWidth(g_app.lcd_rt, p_xs);
        XmStringFree(p_xs);
        if ((int)pw > patch_col_w) patch_col_w = (int)pw;
    }

    int patch_x = ch_x + ch_col_w;
    int min_meter_w = canvas_w / 3;
    if (min_meter_w < 96) min_meter_w = 96;
    if (patch_x + patch_col_w + 10 + min_meter_w + 8 > canvas_w) {
        patch_col_w = canvas_w - patch_x - 10 - min_meter_w - 8;
        if (patch_col_w < 70) patch_col_w = 70;
    }

    int meter_x = patch_x + patch_col_w + 10;
    int meter_w = canvas_w - meter_x - 8;
    if (meter_w < 40) meter_w = 40;

    *out_btn_w = btn_w;
    *out_mute_x = mute_x;
    *out_solo_x = solo_x;
    *out_ch_x = ch_x;
    *out_patch_x = patch_x;
    *out_patch_w = patch_col_w;
    *out_meter_x = meter_x;
    *out_meter_w = meter_w;
}

static void draw_channel_monitor(bool force)
{
    if (!g_app.show_channels || !g_app.chan_canvas || !XtIsRealized(g_app.chan_canvas)) return;
    Display *dpy = XtDisplay(g_app.chan_canvas);
    Window win = XtWindow(g_app.chan_canvas);
    int screen = DefaultScreen(dpy);

    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.chan_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 100 || h < 24) return;

    bool static_same = g_app.chan_static_valid &&
                       g_app.prev_chan_w == w && g_app.prev_chan_h == h &&
                       memcmp(g_app.prev_chan_program, g_app.last_state.channel_program, 16) == 0 &&
                       memcmp(g_app.prev_chan_muted, g_app.last_state.channel_muted, sizeof(g_app.prev_chan_muted)) == 0 &&
                       memcmp(g_app.prev_chan_solo, g_app.last_state.channel_solo, sizeof(g_app.prev_chan_solo)) == 0;

    if (!force && static_same && g_app.chan_cache_valid &&
        memcmp(g_app.prev_chan_level, g_app.last_state.channel_level, 16) == 0) {
        return;
    }

    if (!g_app.chan_gc) {
        g_app.chan_gc = XCreateGC(dpy, win, 0, NULL);
    }

    if (g_app.chan_backbuf == None || g_app.chan_static_buf == None ||
        g_app.chan_w != w || g_app.chan_h != h) {
        unsigned int depth = (unsigned int)DefaultDepth(dpy, screen);
        Pixmap next_static = XCreatePixmap(dpy, win, w, h, depth);
        Pixmap next_back   = XCreatePixmap(dpy, win, w, h, depth);
        if (g_app.chan_static_buf != None) XFreePixmap(dpy, g_app.chan_static_buf);
        if (g_app.chan_backbuf != None) XFreePixmap(dpy, g_app.chan_backbuf);
        g_app.chan_static_buf = next_static;
        g_app.chan_backbuf = next_back;
        g_app.chan_w = w;
        g_app.chan_h = h;
        static_same = false;
    }

    int base_row_h = g_app.chan_row_h > 0 ? g_app.chan_row_h : 20;
    int row_h = ((int)h - 8) / 16;
    if (row_h < base_row_h) row_h = base_row_h;
    g_app.chan_live_row_h = row_h;

    int btn_w = 20, mute_x = 8, solo_x = 32, ch_x = 60, patch_x = 120, patch_w = 180;
    int meter_x = 310, meter_w = 120;
    compute_channel_columns((int)w, row_h, &btn_w, &mute_x, &solo_x,
                            &ch_x, &patch_x, &patch_w, &meter_x, &meter_w);
    g_app.chan_btn_w = btn_w;
    g_app.chan_mute_x = mute_x;
    g_app.chan_solo_x = solo_x;

    int line_h = g_app.lcd_line_h > 0 ? (int)g_app.lcd_line_h : 16;

    /* Re-render static buttons, channel labels, and GM patch names only when changed */
    if (!static_same) {
        XSetForeground(dpy, g_app.chan_gc, g_app.lcd_bg);
        XFillRectangle(dpy, g_app.chan_static_buf, g_app.chan_gc, 0, 0, w, h);

        XmString xs_m = XmStringCreateLocalized("M");
        XmString xs_s = XmStringCreateLocalized("S");

        for (int ch = 0; ch < 16; ++ch) {
            int y = 4 + ch * row_h;
            if (y + 4 > (int)h) break;
            bool muted = g_app.last_state.channel_muted[ch];
            bool solo = g_app.last_state.channel_solo[ch];
            int btn_h = row_h - 3;
            if (btn_h < 14) btn_h = 14;
            int text_y = y + (row_h - line_h) / 2;
            if (text_y < y) text_y = y;

            /* [M] toggle */
            XSetForeground(dpy, g_app.chan_gc, muted ? g_app.col_mute_active : g_app.col_bg);
            XFillRectangle(dpy, g_app.chan_static_buf, g_app.chan_gc,
                           mute_x, y + 1, (unsigned int)btn_w, (unsigned int)btn_h);
            XSetForeground(dpy, g_app.chan_gc, g_app.col_fg);
            XDrawRectangle(dpy, g_app.chan_static_buf, g_app.chan_gc,
                           mute_x, y + 1, (unsigned int)btn_w, (unsigned int)btn_h);
            XmStringDraw(dpy, g_app.chan_static_buf, g_app.lcd_rt, xs_m, g_app.chan_gc,
                         (Position)mute_x, (Position)text_y, (Dimension)btn_w,
                         XmALIGNMENT_CENTER, XmSTRING_DIRECTION_L_TO_R, NULL);

            /* [S] toggle */
            XSetForeground(dpy, g_app.chan_gc, solo ? g_app.col_solo_active : g_app.col_bg);
            XFillRectangle(dpy, g_app.chan_static_buf, g_app.chan_gc,
                           solo_x, y + 1, (unsigned int)btn_w, (unsigned int)btn_h);
            XSetForeground(dpy, g_app.chan_gc, g_app.col_fg);
            XDrawRectangle(dpy, g_app.chan_static_buf, g_app.chan_gc,
                           solo_x, y + 1, (unsigned int)btn_w, (unsigned int)btn_h);
            XmStringDraw(dpy, g_app.chan_static_buf, g_app.lcd_rt, xs_s, g_app.chan_gc,
                         (Position)solo_x, (Position)text_y, (Dimension)btn_w,
                         XmALIGNMENT_CENTER, XmSTRING_DIRECTION_L_TO_R, NULL);

            /* Channel number */
            char ch_lbl[16];
            snprintf(ch_lbl, sizeof(ch_lbl), "Ch %2d", ch + 1);
            XSetForeground(dpy, g_app.chan_gc, g_app.lcd_fg);
            XmString xs_ch = XmStringCreateLocalized(ch_lbl);
            XmStringDraw(dpy, g_app.chan_static_buf, g_app.lcd_rt, xs_ch, g_app.chan_gc,
                         (Position)ch_x, (Position)text_y, (Dimension)(patch_x - ch_x),
                         XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, NULL);
            XmStringFree(xs_ch);

            /* GM Patch name clipped cleanly to column width */
            const char *pname = ck_smf_gm_program_name(g_app.last_state.channel_program[ch], ch == 9);
            XRectangle pclip = {
                (short)patch_x, (short)y,
                (unsigned short)patch_w, (unsigned short)row_h
            };
            XmString xs_p = XmStringCreateLocalized((char *)pname);
            XmStringDraw(dpy, g_app.chan_static_buf, g_app.lcd_rt, xs_p, g_app.chan_gc,
                         (Position)patch_x, (Position)text_y, (Dimension)patch_w,
                         XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &pclip);
            XmStringFree(xs_p);

            /* Velocity bar trough */
            int trough_h = row_h - 5;
            if (trough_h < 8) trough_h = 8;
            XSetForeground(dpy, g_app.chan_gc, BlackPixel(dpy, screen));
            XFillRectangle(dpy, g_app.chan_static_buf, g_app.chan_gc,
                           meter_x, y + 2, (unsigned int)meter_w, (unsigned int)trough_h);
        }

        XmStringFree(xs_m);
        XmStringFree(xs_s);
        memcpy(g_app.prev_chan_program, g_app.last_state.channel_program, 16);
        memcpy(g_app.prev_chan_muted, g_app.last_state.channel_muted, sizeof(g_app.prev_chan_muted));
        memcpy(g_app.prev_chan_solo, g_app.last_state.channel_solo, sizeof(g_app.prev_chan_solo));
        g_app.prev_chan_w = w;
        g_app.prev_chan_h = h;
        g_app.chan_static_valid = true;
    }

    /* Fast server-side copy of static backdrop + active velocity bars -> atomic XCopyArea */
    XCopyArea(dpy, g_app.chan_static_buf, g_app.chan_backbuf, g_app.chan_gc, 0, 0, w, h, 0, 0);

    for (int ch = 0; ch < 16; ++ch) {
        int y = 4 + ch * row_h;
        if (y + 4 > (int)h) break;
        if (g_app.last_state.channel_muted[ch]) continue;
        int fill_w = ((int)g_app.last_state.channel_level[ch] * (meter_w - 2)) / 127;
        if (fill_w > 0) {
            int bar_h = row_h - 7;
            if (bar_h < 6) bar_h = 6;
            XSetForeground(dpy, g_app.chan_gc,
                           fill_w > (meter_w * 3) / 4 ? g_app.col_meter_peak : g_app.col_meter_on);
            XFillRectangle(dpy, g_app.chan_backbuf, g_app.chan_gc,
                           meter_x + 1, y + 3, (unsigned int)fill_w, (unsigned int)bar_h);
        }
    }

    XCopyArea(dpy, g_app.chan_backbuf, win, g_app.chan_gc, 0, 0, w, h, 0, 0);
    memcpy(g_app.prev_chan_level, g_app.last_state.channel_level, 16);
    g_app.chan_cache_valid = true;
}

static void on_chan_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    draw_channel_monitor(true);
}

static void on_chan_input_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmDrawingAreaCallbackStruct *cbs = (XmDrawingAreaCallbackStruct *)call_data;
    if (!cbs || !cbs->event || cbs->event->type != ButtonPress) return;
    XButtonEvent *bev = &cbs->event->xbutton;
    if (bev->button != Button1) return;

    int row_h = g_app.chan_live_row_h > 0 ? g_app.chan_live_row_h : 20;
    int ch = (bev->y - 4) / row_h;
    if (ch < 0 || ch >= 16) return;

    int btn_w = g_app.chan_btn_w > 0 ? g_app.chan_btn_w : 20;
    int mute_x = g_app.chan_mute_x > 0 ? g_app.chan_mute_x : 8;
    int solo_x = g_app.chan_solo_x > 0 ? g_app.chan_solo_x : 32;

    if (bev->x >= mute_x && bev->x <= mute_x + btn_w) {
        bool next = !g_app.last_state.channel_muted[ch];
        ck_midi_engine_set_channel_mute(g_app.engine, ch, next);
        ck_midi_engine_get_state(g_app.engine, &g_app.last_state);
        draw_channel_monitor(true);
    } else if (bev->x >= solo_x && bev->x <= solo_x + btn_w) {
        bool next = !g_app.last_state.channel_solo[ch];
        ck_midi_engine_set_channel_solo(g_app.engine, ch, next);
        ck_midi_engine_get_state(g_app.engine, &g_app.last_state);
        draw_channel_monitor(true);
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
    store_lcd_line(LCD_LINE_TIME, time_line);

    char route_line[220];
    if (st->last_error[0]) {
        snprintf(route_line, sizeof(route_line), "Error: %s", st->last_error);
    } else {
        const char *state_word = st->playing ? (st->paused ? "Paused" : "Playing") : "Stopped";
        snprintf(route_line, sizeof(route_line), "%s  -  Output: %s", state_word, st->backend_label);
    }
    store_lcd_line(LCD_LINE_ROUTE, route_line);

    const char *lyric = find_current_lyric(st->position_us);
    const char *lyric_text = NULL;
    if (lyric && lyric[0]) {
        lyric_text = lyric;
    } else if (g_app.has_song && g_app.song.copyright[0]) {
        lyric_text = g_app.song.copyright;
    } else {
        lyric_text = g_app.has_song
                     ? "General MIDI Sequence Ready"
                     : "Open a .mid file or choose File -> Play Demo";
    }
    store_lcd_line(LCD_LINE_LYRIC, lyric_text);

    if (g_app.lcd_dirty) {
        draw_lcd_readout();
    }

    if (!g_app.user_dragging_seek && g_app.seek_scale) {
        int permille = 0;
        if (st->duration_us > 0) {
            permille = (int)((st->position_us * 1000ULL) / st->duration_us);
            if (permille > 1000) permille = 1000;
        }
        if (permille != g_app.last_seek_permille) {
            g_app.last_seek_permille = permille;
            g_app.updating_seek_scale = true;
            XmScaleSetValue(g_app.seek_scale, permille);
            g_app.updating_seek_scale = false;
        }
    }

    draw_channel_monitor(false);
    render_dynamic_icon(st);
}

static void ensure_dir_chain(const char *dir_path)
{
    if (!dir_path || !dir_path[0]) return;
    char partial[1024];
    size_t len = strlen(dir_path);
    if (len >= sizeof(partial)) return;
    for (size_t i = 1; i <= len; ++i) {
        if (dir_path[i] == '/' || dir_path[i] == '\0') {
            memcpy(partial, dir_path, i);
            partial[i] = '\0';
            if (partial[0] != '\0') {
                (void)mkdir(partial, 0700);
            }
        }
    }
}

static void snapshot_config_signature(const CkMidiConfig *cfg)
{
    bool is_hw = false;
    ck_midi_describe_resolved_output(cfg, g_app.last_resolved_route,
                                     sizeof(g_app.last_resolved_route), &is_hw);
    g_app.last_resolved_sf[0] = '\0';
    ck_soundfont_resolve_active_path(cfg, g_app.last_resolved_sf,
                                     sizeof(g_app.last_resolved_sf));
}

static void record_cfg_file_stat(void)
{
    if (!g_app.cfg_file_path[0]) return;
    struct stat st;
    if (stat(g_app.cfg_file_path, &st) == 0) {
        g_app.cfg_stat_exists = true;
        g_app.cfg_stat_mtime = st.st_mtime;
#if defined(__linux__) || defined(_POSIX_C_SOURCE)
        g_app.cfg_stat_nsec = st.st_mtim.tv_nsec;
#else
        g_app.cfg_stat_nsec = 0;
#endif
        g_app.cfg_stat_size = st.st_size;
        g_app.cfg_stat_ino = st.st_ino;
    } else {
        g_app.cfg_stat_exists = false;
        g_app.cfg_stat_mtime = 0;
        g_app.cfg_stat_nsec = 0;
        g_app.cfg_stat_size = 0;
        g_app.cfg_stat_ino = 0;
    }
}

static void reload_config_if_changed(void)
{
    record_cfg_file_stat();

    CkMidiConfig next_cfg;
    ck_midi_config_load(&next_cfg);

    char next_route[256] = {0};
    bool is_hw = false;
    ck_midi_describe_resolved_output(&next_cfg, next_route, sizeof(next_route), &is_hw);

    char next_sf[1024] = {0};
    ck_soundfont_resolve_active_path(&next_cfg, next_sf, sizeof(next_sf));

    if (memcmp(&next_cfg, &g_app.cfg, sizeof(CkMidiConfig)) == 0 &&
        strcmp(next_route, g_app.last_resolved_route) == 0 &&
        strcmp(next_sf, g_app.last_resolved_sf) == 0) {
        return;
    }

    g_app.cfg = next_cfg;
    snprintf(g_app.last_resolved_route, sizeof(g_app.last_resolved_route), "%s", next_route);
    snprintf(g_app.last_resolved_sf, sizeof(g_app.last_resolved_sf), "%s", next_sf);

    ck_midi_engine_reload_config(g_app.engine, &g_app.cfg);
    update_transport_ui();
}

#ifdef __linux__
static void on_config_inotify_cb(XtPointer client_data, int *source_fd, XtInputId *id)
{
    (void)client_data;
    (void)id;
    if (!source_fd || *source_fd < 0) return;

    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    bool relevant = false;

    for (;;) {
        ssize_t n = read(*source_fd, buf, sizeof(buf));
        if (n <= 0) break;
        ssize_t off = 0;
        while (off < n) {
            const struct inotify_event *ev = (const struct inotify_event *)(buf + off);
            if ((ev->mask & IN_Q_OVERFLOW) != 0) {
                relevant = true;
            } else if (ev->len > 0 && ev->name[0] != '\0') {
                const char *dot = strrchr(ev->name, '.');
                if (strcmp(ev->name, CK_MIDI_CONF_FILENAME) == 0 ||
                    strcmp(ev->name, "soundfonts.list") == 0 ||
                    (dot && (strcasecmp(dot, ".sf2") == 0 || strcasecmp(dot, ".sf3") == 0))) {
                    relevant = true;
                }
            }
            off += (ssize_t)sizeof(struct inotify_event) + (ssize_t)ev->len;
        }
    }

    if (relevant) {
        reload_config_if_changed();
    }
}
#endif

static void init_config_change_listener(void)
{
    g_app.cfg_inotify_fd = -1;
    config_build_path(g_app.cfg_file_path, sizeof(g_app.cfg_file_path), CK_MIDI_CONF_FILENAME);
    record_cfg_file_stat();

#ifdef __linux__
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd >= 0) {
        const uint32_t mask = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_ATTRIB;
        int watches = 0;

        char cfg_dir[1024];
        snprintf(cfg_dir, sizeof(cfg_dir), "%s", g_app.cfg_file_path);
        char *slash = strrchr(cfg_dir, '/');
        if (slash && slash != cfg_dir) {
            *slash = '\0';
            ensure_dir_chain(cfg_dir);
            if (inotify_add_watch(fd, cfg_dir, mask) >= 0) {
                watches++;
            }
        }

        char sf_dir[1024];
        ck_soundfont_get_user_dir(sf_dir, sizeof(sf_dir));
        if (sf_dir[0]) {
            ensure_dir_chain(sf_dir);
            if (inotify_add_watch(fd, sf_dir, mask) >= 0) {
                watches++;
            }
        }

        if (watches > 0) {
            g_app.cfg_inotify_fd = fd;
            g_app.cfg_input_id = XtAppAddInput(g_app.app_ctx, g_app.cfg_inotify_fd,
                                               (XtPointer)XtInputReadMask,
                                               on_config_inotify_cb, NULL);
        } else {
            close(fd);
        }
    }
#endif
}

static void poll_cfg_stat_fallback(void)
{
    if (g_app.cfg_inotify_fd >= 0 || !g_app.cfg_file_path[0]) return;
    if ((++g_app.cfg_poll_tick % 20u) != 0u) return;

    struct stat st;
    bool exists = (stat(g_app.cfg_file_path, &st) == 0);
    long nsec = 0;
#if defined(__linux__) || defined(_POSIX_C_SOURCE)
    if (exists) nsec = st.st_mtim.tv_nsec;
#endif
    if (exists != g_app.cfg_stat_exists ||
        (exists && (st.st_mtime != g_app.cfg_stat_mtime ||
                    nsec != g_app.cfg_stat_nsec ||
                    st.st_size != g_app.cfg_stat_size ||
                    st.st_ino != g_app.cfg_stat_ino))) {
        reload_config_if_changed();
    }
}

static void ui_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    poll_cfg_stat_fallback();
    update_transport_ui();
    g_app.ui_timer = XtAppAddTimeOut(g_app.app_ctx, UI_TICK_MS, ui_timer_cb, NULL);
}

static bool load_midi_file(const char *path, bool autoplay)
{
    CkSmfSong parsed;
    char err[256] = {0};
    if (!ck_smf_parse_file(path, &parsed, err, sizeof(err))) {
        if (store_lcd_line(LCD_LINE_LYRIC, err[0] ? err : "Failed to parse MIDI file")) {
            draw_lcd_readout();
        }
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
    store_lcd_line(LCD_LINE_TITLE, g_app.song.title[0] ? g_app.song.title : path);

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
    if (cbs) {
        g_app.last_seek_permille = cbs->value;
    }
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

static void update_channels_button_label(bool show)
{
    if (!g_app.btn_channels) return;
    XmString xs = XmStringCreateLocalized(show ? "Hide Channels" : "Show Channels");
    XtVaSetValues(g_app.btn_channels, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void apply_window_height(Dimension target_h)
{
    if (!g_app.toplevel || !XtIsRealized(g_app.toplevel) || target_h == 0) return;
    Display *dpy = XtDisplay(g_app.toplevel);
    Window win = XtWindow(g_app.toplevel);
    Window root_ret = None;
    int gx = 0, gy = 0;
    unsigned int cur_w = 580, cur_h = 0, gbw = 0, gdepth = 0;
    if (!XGetGeometry(dpy, win, &root_ret, &gx, &gy, &cur_w, &cur_h, &gbw, &gdepth) || cur_w < 540u) {
        cur_w = 580u;
    }

    Dimension xt_h = 0;
    XtVaGetValues(g_app.toplevel, XmNheight, &xt_h, NULL);

    g_app.pending_programmatic_h = (int)target_h;
    g_app.ignore_configure_until_ms = monotonic_ms() + 350ULL;
    XtVaSetValues(g_app.toplevel, XmNallowShellResize, True, NULL);
    if (xt_h == target_h && cur_h != (unsigned int)target_h) {
        XtVaSetValues(g_app.toplevel, XmNheight, (Dimension)(target_h + 1), NULL);
    }
    XtVaSetValues(g_app.toplevel,
                  XmNwidth, (Dimension)cur_w,
                  XmNheight, target_h,
                  NULL);
    XResizeWindow(dpy, win, cur_w, (unsigned int)target_h);
    XFlush(dpy);
    XtVaSetValues(g_app.toplevel, XmNallowShellResize, False, NULL);
}

static void set_channel_monitor_visible(bool show, bool resize_window)
{
    g_app.show_channels = show;
    if (g_app.menu_toggle_channels) {
        XmToggleButtonSetState(g_app.menu_toggle_channels, show ? True : False, False);
    }
    update_channels_button_label(show);

    if (g_app.chan_frame) {
        if (show) {
            if (!XtIsManaged(g_app.chan_frame)) {
                XtManageChild(g_app.chan_frame);
            }
        } else {
            if (XtIsRealized(g_app.toplevel)) {
                Dimension cur_h = 0;
                XtVaGetValues(g_app.toplevel, XmNheight, &cur_h, NULL);
                if (g_app.expanded_h > 0 && cur_h >= g_app.expanded_h) {
                    g_app.saved_expanded_h = cur_h;
                }
            }
            if (XtIsManaged(g_app.chan_frame)) {
                XtUnmanageChild(g_app.chan_frame);
            }
        }
    }

    if (resize_window && g_app.compact_h > 0) {
        Dimension target_h = g_app.compact_h;
        if (show) {
            target_h = (g_app.saved_expanded_h >= g_app.expanded_h)
                       ? g_app.saved_expanded_h
                       : g_app.expanded_h;
        }
        apply_window_height(target_h);
    }

    if (show) {
        draw_channel_monitor(true);
    }
    config_write_int(CK_MIDI_VIEW_CONF, "show_channels", show ? 1 : 0);
}

static void resize_snap_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    g_app.resize_snap_timer = 0;
    if (!g_app.toplevel || !XtIsRealized(g_app.toplevel) || g_app.compact_h == 0) return;

    Display *dpy = XtDisplay(g_app.toplevel);
    Window win = XtWindow(g_app.toplevel);

    /* Wait until the user releases all mouse buttons before snapping window size */
    Window root_ret = None, child_ret = None;
    int rx = 0, ry = 0, wx = 0, wy = 0;
    unsigned int mask = 0;
    if (XQueryPointer(dpy, DefaultRootWindow(dpy), &root_ret, &child_ret,
                      &rx, &ry, &wx, &wy, &mask) &&
        (mask & (Button1Mask | Button2Mask | Button3Mask)) != 0) {
        g_app.resize_snap_timer = XtAppAddTimeOut(g_app.app_ctx, 75, resize_snap_timer_cb, NULL);
        return;
    }

    bool started_expanded = g_app.resize_started_with_channels;
    g_app.in_user_resize = false;

    Window g_root = None;
    int gx = 0, gy = 0;
    unsigned int gw = 0, gh = 0, gbw = 0, gdepth = 0;
    if (!XGetGeometry(dpy, win, &g_root, &gx, &gy, &gw, &gh, &gbw, &gdepth)) {
        return;
    }

    int min_chan_h = g_app.min_chan_win_h > 0 ? (int)g_app.min_chan_win_h : (int)g_app.expanded_h;
    if ((int)gh < min_chan_h) {
        if (!started_expanded && (int)gh >= (int)g_app.compact_h + 96) {
            /* User pulled compact window downward intentionally: snap open to full channel height */
            g_app.saved_expanded_h = 0;
            set_channel_monitor_visible(true, true);
        } else {
            /* Height is too small for proper 16-channel rendering: disable channels & snap to compact_h */
            g_app.saved_expanded_h = 0;
            if (g_app.show_channels) {
                set_channel_monitor_visible(false, true);
            } else if (gh != (unsigned int)g_app.compact_h || gw < 540u) {
                apply_window_height(g_app.compact_h);
            }
        }
    }
}

static void on_toggle_channels_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs) set_channel_monitor_visible(cbs->set ? true : false, true);
}

static void on_btn_channels_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    set_channel_monitor_visible(!g_app.show_channels, true);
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
    } else if (store_lcd_line(LCD_LINE_LYRIC, "Demo MIDI file not found.")) {
        draw_lcd_readout();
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
    } else if (event->type == ConfigureNotify &&
               g_app.toplevel && event->xconfigure.window == XtWindow(g_app.toplevel)) {
        int new_h = event->xconfigure.height;
        if (new_h == g_app.last_cfg_h) {
            return;
        }
        g_app.last_cfg_h = new_h;
        if (g_app.compact_h > 0) {
            int min_chan_h = g_app.min_chan_win_h > 0 ? (int)g_app.min_chan_win_h : (int)g_app.expanded_h;
            if (monotonic_ms() < g_app.ignore_configure_until_ms &&
                (new_h == g_app.pending_programmatic_h || new_h == g_app.pending_programmatic_h + 1)) {
                if (g_app.show_channels && new_h >= (int)g_app.expanded_h) {
                    g_app.saved_expanded_h = (Dimension)new_h;
                }
            } else {
                if (!g_app.in_user_resize) {
                    g_app.in_user_resize = true;
                    g_app.resize_started_with_channels = g_app.show_channels;
                }

                if (new_h >= min_chan_h) {
                    if (new_h >= (int)g_app.expanded_h) {
                        g_app.saved_expanded_h = (Dimension)new_h;
                    }
                    if (!g_app.show_channels) {
                        set_channel_monitor_visible(true, false);
                    }
                } else {
                    /* Height is too small to render all 16 channels properly: auto-disable
                     * channel view immediately and schedule snap to compact_h once released. */
                    if (g_app.show_channels) {
                        g_app.saved_expanded_h = 0;
                        set_channel_monitor_visible(false, false);
                    }
                }

                if (g_app.resize_snap_timer != 0) {
                    XtRemoveTimeOut(g_app.resize_snap_timer);
                    g_app.resize_snap_timer = 0;
                }
                if (new_h != (int)g_app.compact_h && new_h < min_chan_h) {
                    g_app.resize_snap_timer = XtAppAddTimeOut(g_app.app_ctx, 180, resize_snap_timer_cb, NULL);
                } else {
                    g_app.in_user_resize = false;
                }
            }
        }
    } else if (event->type == ClientMessage) {
        Display *dpy = XtDisplay(g_app.toplevel);
        Window win = XtWindow(g_app.toplevel);
        if (event->xclient.message_type == g_app.atom_reload_cfg) {
            reload_config_if_changed();
        } else if (event->xclient.message_type == g_app.atom_open_file) {
            XtMapWidget(g_app.toplevel);
            XMapRaised(dpy, win);
            {
                Atom net_active = XInternAtom(dpy, "_NET_ACTIVE_WINDOW", False);
                XEvent aev;
                memset(&aev, 0, sizeof(aev));
                aev.xclient.type = ClientMessage;
                aev.xclient.window = win;
                aev.xclient.message_type = net_active;
                aev.xclient.format = 32;
                aev.xclient.data.l[0] = 2;
                aev.xclient.data.l[1] = CurrentTime;
                XSendEvent(dpy, DefaultRootWindow(dpy), False,
                           SubstructureRedirectMask | SubstructureNotifyMask, &aev);
                XFlush(dpy);
            }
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
    if (g_app.resize_snap_timer != 0) {
        XtRemoveTimeOut(g_app.resize_snap_timer);
        g_app.resize_snap_timer = 0;
    }
    if (g_app.cfg_input_id != 0) {
        XtRemoveInput(g_app.cfg_input_id);
        g_app.cfg_input_id = 0;
    }
    if (g_app.cfg_inotify_fd >= 0) {
        close(g_app.cfg_inotify_fd);
        g_app.cfg_inotify_fd = -1;
    }
    if (g_app.engine) {
        ck_midi_engine_destroy(g_app.engine);
        g_app.engine = NULL;
    }
    if (g_app.toplevel && XtDisplay(g_app.toplevel)) {
        Display *dpy = XtDisplay(g_app.toplevel);
        if (g_app.lcd_backbuf != None) XFreePixmap(dpy, g_app.lcd_backbuf);
        if (g_app.lcd_gc) XFreeGC(dpy, g_app.lcd_gc);
        if (g_app.chan_static_buf != None) XFreePixmap(dpy, g_app.chan_static_buf);
        if (g_app.chan_backbuf != None) XFreePixmap(dpy, g_app.chan_backbuf);
        if (g_app.chan_gc) XFreeGC(dpy, g_app.chan_gc);
        if (g_app.dyn_icon_pixmap != None) XFreePixmap(dpy, g_app.dyn_icon_pixmap);
        if (g_app.icon_gc) XFreeGC(dpy, g_app.icon_gc);
    }
    if (g_app.lcd_rt) {
        XmRenderTableFree(g_app.lcd_rt);
        g_app.lcd_rt = NULL;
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
    g_app.last_seek_permille = -1;
    ssize_t exe_n = readlink("/proc/self/exe", g_app.exec_path, sizeof(g_app.exec_path) - 1);
    if (exe_n > 0) g_app.exec_path[exe_n] = '\0';
    else snprintf(g_app.exec_path, sizeof(g_app.exec_path), "%s", argv[0]);

    char *session_id = session_parse_argument(&argc, argv);
    bool force_new_window = false;
    const char *initial_file = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--new-window") == 0) {
            force_new_window = true;
        } else if ((strcmp(argv[i], "-geometry") == 0 ||
                    strcmp(argv[i], "-display") == 0 ||
                    strcmp(argv[i], "-name") == 0 ||
                    strcmp(argv[i], "-title") == 0 ||
                    strcmp(argv[i], "-xrm") == 0 ||
                    strcmp(argv[i], "-bg") == 0 ||
                    strcmp(argv[i], "-fg") == 0 ||
                    strcmp(argv[i], "-fn") == 0 ||
                    strcmp(argv[i], "-font") == 0) &&
                   i + 1 < argc) {
            ++i;
        } else if (argv[i][0] != '-' && !initial_file) {
            initial_file = argv[i];
        }
    }

    if (!force_new_window && !session_id && try_forward_to_existing_instance(initial_file)) {
        return 0;
    }

    g_app.session_data = session_data_create(session_id);
    free(session_id);

    g_app.cfg_inotify_fd = -1;
    ck_midi_config_load(&g_app.cfg);
    snapshot_config_signature(&g_app.cfg);
    g_app.engine = ck_midi_engine_create(&g_app.cfg);
    g_app.show_channels = config_read_int(CK_MIDI_VIEW_CONF, "show_channels", 0) != 0;
    bool init_loop = config_read_int(CK_MIDI_VIEW_CONF, "loop", 0) != 0;
    ck_midi_engine_set_loop(g_app.engine, init_loop);

    XtSetLanguageProc(NULL, NULL, NULL);
    g_app.toplevel = XtVaAppInitialize(&g_app.app_ctx, "CkMidi", NULL, 0,
                                       &argc, argv, NULL,
                                       XmNtitle, "MIDI Player",
                                       XmNiconName, "MIDI Player",
                                       XmNallowShellResize, False,
                                       XmNwmTimeout, 60,
                                       XmNminWidth, 540,
                                       XmNminHeight, 210,
                                       NULL);

    Display *dpy = XtDisplay(g_app.toplevel);
    int screen = DefaultScreen(dpy);
    Colormap cmap = DefaultColormap(dpy, screen);

    g_app.main_form = XtVaCreateManagedWidget("mainForm", xmFormWidgetClass, g_app.toplevel,
                                              XmNwidth, 580,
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

    /* Sunken Beveled Readout Panel (Double-Buffered Flicker-Free Canvas) */
    Widget ref_lbl = XtVaCreateWidget("lcdProbeLabel", xmLabelWidgetClass, g_app.main_form, NULL);
    XmRenderTable probe_rt = NULL;
    XtVaGetValues(ref_lbl,
                  XmNrenderTable, &probe_rt,
                  XmNbackground, &g_app.lcd_bg,
                  XmNforeground, &g_app.lcd_fg,
                  NULL);
    if (probe_rt) {
        g_app.lcd_rt = XmRenderTableCopy(probe_rt, NULL, 0);
    }
    XmString probe_xs = XmStringCreateLocalized("Ag09:|/()");
    g_app.lcd_line_h = g_app.lcd_rt ? XmStringHeight(g_app.lcd_rt, probe_xs) : 18;
    if (g_app.lcd_line_h < 14) g_app.lcd_line_h = 18;
    XmStringFree(probe_xs);
    XtDestroyWidget(ref_lbl);

    Dimension lcd_canvas_h = (Dimension)(4 * (int)g_app.lcd_line_h + 3 * 4 + 16);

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
    g_app.lcd_canvas = XtVaCreateManagedWidget("lcdCanvas", xmDrawingAreaWidgetClass, lcd_frame,
                                               XmNresizePolicy, XmRESIZE_NONE,
                                               XmNmarginWidth, 0,
                                               XmNmarginHeight, 0,
                                               XmNbackground, g_app.lcd_bg,
                                               XmNforeground, g_app.lcd_fg,
                                               XmNheight, lcd_canvas_h,
                                               XmNwidth, 500,
                                               NULL);
    XtAddCallback(g_app.lcd_canvas, XmNexposeCallback, on_lcd_expose_cb, NULL);
    XtAddCallback(g_app.lcd_canvas, XmNresizeCallback, on_lcd_expose_cb, NULL);

    store_lcd_line(LCD_LINE_TITLE, "No MIDI File Loaded");
    store_lcd_line(LCD_LINE_TIME,  "00:00 / 00:00   |   --- BPM");
    store_lcd_line(LCD_LINE_ROUTE, "Stopped");
    store_lcd_line(LCD_LINE_LYRIC, "Open a .mid file or choose File -> Play Demo");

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

    /* Transport Controls Bar (fixed single-row height — never stretches vertically) */
    g_app.transport_form = XtVaCreateManagedWidget("transportForm", xmFormWidgetClass, g_app.main_form,
                                                   XmNtopAttachment, XmATTACH_WIDGET,
                                                   XmNtopWidget, g_app.seek_scale,
                                                   XmNtopOffset, 4,
                                                   XmNleftAttachment, XmATTACH_FORM,
                                                   XmNleftOffset, 10,
                                                   XmNrightAttachment, XmATTACH_FORM,
                                                   XmNrightOffset, 10,
                                                   NULL);

    XmString show_probe_xs = XmStringCreateLocalized("Show Channels");
    XmString hide_probe_xs = XmStringCreateLocalized("Hide Channels");
    Dimension show_w = g_app.lcd_rt ? XmStringWidth(g_app.lcd_rt, show_probe_xs) : 110;
    Dimension hide_w = g_app.lcd_rt ? XmStringWidth(g_app.lcd_rt, hide_probe_xs) : 110;
    Dimension ch_btn_w = (show_w > hide_w ? show_w : hide_w) + 22;
    XmStringFree(show_probe_xs);
    XmStringFree(hide_probe_xs);

    XmString init_ch_xs = XmStringCreateLocalized(g_app.show_channels ? "Hide Channels" : "Show Channels");
    g_app.btn_channels = XtVaCreateManagedWidget("btnChannels", xmPushButtonWidgetClass, g_app.transport_form,
                                                 XmNlabelString, init_ch_xs,
                                                 XmNrecomputeSize, False,
                                                 XmNwidth, ch_btn_w,
                                                 XmNmarginWidth, 8,
                                                 XmNmarginHeight, 4,
                                                 XmNtopAttachment, XmATTACH_FORM,
                                                 XmNtopOffset, 3,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNbottomOffset, 3,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 NULL);
    XmStringFree(init_ch_xs);
    XtAddCallback(g_app.btn_channels, XmNactivateCallback, on_btn_channels_cb, NULL);

    Widget transport_rc = XtVaCreateManagedWidget("transportRc", xmRowColumnWidgetClass, g_app.transport_form,
                                                  XmNorientation, XmHORIZONTAL,
                                                  XmNpacking, XmPACK_TIGHT,
                                                  XmNspacing, 6,
                                                  XmNmarginHeight, 3,
                                                  XmNmarginWidth, 0,
                                                  XmNtopAttachment, XmATTACH_FORM,
                                                  XmNbottomAttachment, XmATTACH_FORM,
                                                  XmNleftAttachment, XmATTACH_FORM,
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
                                           XmNmarginWidth, 8,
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
    g_app.chan_row_h = (int)g_app.lcd_line_h + 4;
    if (g_app.chan_row_h < 19) g_app.chan_row_h = 19;
    g_app.chan_live_row_h = g_app.chan_row_h;
    g_app.chan_min_h = 16 * g_app.chan_row_h + 8;

    g_app.chan_frame = XtVaCreateWidget("chanFrame", xmFrameWidgetClass, g_app.main_form,
                                        XmNshadowType, XmSHADOW_IN,
                                        XmNtopAttachment, XmATTACH_WIDGET,
                                        XmNtopWidget, g_app.transport_form,
                                        XmNtopOffset, 8,
                                        XmNleftAttachment, XmATTACH_FORM,
                                        XmNleftOffset, 10,
                                        XmNrightAttachment, XmATTACH_FORM,
                                        XmNrightOffset, 10,
                                        XmNbottomAttachment, XmATTACH_FORM,
                                        XmNbottomOffset, 10,
                                        NULL);
    g_app.chan_canvas = XtVaCreateManagedWidget("chanCanvas", xmDrawingAreaWidgetClass, g_app.chan_frame,
                                                XmNresizePolicy, XmRESIZE_NONE,
                                                XmNmarginWidth, 0,
                                                XmNmarginHeight, 0,
                                                XmNbackground, g_app.lcd_bg,
                                                XmNforeground, g_app.lcd_fg,
                                                XmNheight, (Dimension)g_app.chan_min_h,
                                                XmNwidth, 556,
                                                NULL);
    XtAddCallback(g_app.chan_canvas, XmNexposeCallback, on_chan_expose_cb, NULL);
    XtAddCallback(g_app.chan_canvas, XmNresizeCallback, on_chan_expose_cb, NULL);
    XtAddCallback(g_app.chan_canvas, XmNinputCallback, on_chan_input_cb, NULL);

    if (g_app.show_channels) {
        XtManageChild(g_app.chan_frame);
    }

    /* Restore CDE session if applicable */
    bool restored_session_geom = false;
    if (session_load(g_app.toplevel, g_app.session_data)) {
        session_apply_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
        restored_session_geom = true;
        bool sess_ch = session_data_get_int(g_app.session_data, "show_channels", g_app.show_channels ? 1 : 0) != 0;
        if (sess_ch != g_app.show_channels) set_channel_monitor_visible(sess_ch, false);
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
        Position tf_y = 0;
        Dimension tf_h = 0;
        XtVaGetValues(g_app.transport_form, XmNy, &tf_y, XmNheight, &tf_h, NULL);
        int comp = (int)tf_y + (int)tf_h + 10;
        if (comp < 215) comp = 215;
        g_app.compact_h = (Dimension)comp;
        g_app.expanded_h = (Dimension)(comp + g_app.chan_min_h + 18);
        int min_row_h = (int)g_app.lcd_line_h + 3;
        if (min_row_h < 18) min_row_h = 18;
        g_app.min_chan_win_h = (Dimension)(comp + 16 * min_row_h + 26);
        if (g_app.min_chan_win_h > g_app.expanded_h) {
            g_app.min_chan_win_h = g_app.expanded_h;
        }

        XtVaSetValues(g_app.toplevel,
                      XmNminWidth, 540,
                      XmNminHeight, (int)g_app.compact_h,
                      NULL);

        XSizeHints sh;
        long supplied = 0;
        memset(&sh, 0, sizeof(sh));
        if (!XGetWMNormalHints(dpy, XtWindow(g_app.toplevel), &sh, &supplied)) {
            memset(&sh, 0, sizeof(sh));
        }
        sh.flags |= PMinSize;
        sh.min_width = 540;
        sh.min_height = (int)g_app.compact_h;
        XSetWMNormalHints(dpy, XtWindow(g_app.toplevel), &sh);

        if (!restored_session_geom) {
            apply_window_height(g_app.show_channels ? g_app.expanded_h : g_app.compact_h);
        }
    }
    {
        XSetWindowAttributes swa;
        swa.bit_gravity = NorthWestGravity;
        swa.background_pixmap = None;
        if (g_app.lcd_canvas && XtIsRealized(g_app.lcd_canvas)) {
            XChangeWindowAttributes(dpy, XtWindow(g_app.lcd_canvas),
                                    CWBitGravity | CWBackPixmap, &swa);
        }
        if (g_app.chan_canvas && XtIsRealized(g_app.chan_canvas)) {
            XChangeWindowAttributes(dpy, XtWindow(g_app.chan_canvas),
                                    CWBitGravity | CWBackPixmap, &swa);
        }
    }
    {
        int idle_w = 48, idle_h = 48;
        query_wm_icon_size(dpy, &idle_w, &idle_h);
        about_set_window_icon_from_xpm(g_app.toplevel, idle_w <= 32 ? ck_midi_m_pm : ck_midi_l_pm);
    }

    /* Register singleton selection, multi-window client tag, and live config listener */
    g_app.atom_singleton  = XInternAtom(dpy, CK_MIDI_SINGLETON_ATOM, False);
    g_app.atom_client     = XInternAtom(dpy, CK_MIDI_CLIENT_ATOM, False);
    g_app.atom_open_file  = XInternAtom(dpy, CK_MIDI_OPEN_ATOM, False);
    g_app.atom_open_path  = XInternAtom(dpy, CK_MIDI_PATH_ATOM, False);
    g_app.atom_reload_cfg = XInternAtom(dpy, CK_MIDI_RELOAD_ATOM, False);
    {
        unsigned long marker = 1UL;
        XChangeProperty(dpy, XtWindow(g_app.toplevel), g_app.atom_client,
                        XA_CARDINAL, 32, PropModeReplace,
                        (const unsigned char *)&marker, 1);
    }
    if (!force_new_window) {
        XSetSelectionOwner(dpy, g_app.atom_singleton, XtWindow(g_app.toplevel), CurrentTime);
    }
    XtAddEventHandler(g_app.toplevel, StructureNotifyMask | NoEventMask, True,
                      toplevel_event_handler, NULL);
    init_config_change_listener();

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
