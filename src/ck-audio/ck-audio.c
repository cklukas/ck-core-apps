/*
 * ck-audio.c — Winamp-inspired Native Motif Audio & MIDI Player for CK Core CDE.
 *
 * Features:
 *   - Native CK Core Motif controls (no bitmap skinning) in a single stacked
 *     window with collapsible 10-Band Graphic Equalizer ([EQ]) and Playlist ([PL])
 *   - Unified 48 kHz stereo DSP pipeline (FFmpeg digital audio + FluidSynth MIDI)
 *   - Smooth equal-power seamless crossfading (Off, Short 1.5s, Standard 4.0s)
 *   - Double-buffered LCD readout: clickable Elapsed/Remaining MM:SS clock,
 *     clickable 16-bar Spectrum Analyzer / Stereo Oscilloscope visualizer,
 *     marquee track title, and codec/bitrate/sample-rate badges
 *   - Full playlist management (.m3u/.m3u8/.pls, +File, +Folder, +Demo, Sort,
 *     Reorder, Shuffle history, Repeat Off/All/One, Jump to Track 'J' dialog)
 *   - Bundled 10-track public-domain J.S. Bach Masterworks MIDI demo playlist
 *   - High-resolution dynamic CDE desktop icon (32x32..96x96)
 *   - Single-instance X11 IPC (_CK_AUDIO_SINGLETON, --enqueue, --new-window)
 */

#define _POSIX_C_SOURCE 200809L

#include <Dt/Session.h>
#include <Dt/WmSettings.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <Xm/CascadeB.h>
#include <Xm/DialogS.h>
#include <Xm/DrawingA.h>
#include <Xm/FileSB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/MessageB.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/Scale.h>
#include <Xm/Separator.h>
#include <Xm/Text.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>

#include <ctype.h>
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
#include "../shared/midi/soundfont_catalog.h"
#include "../shared/session_utils.h"
#include "audio_dsp.h"
#include "audio_engine.h"
#include "audio_icon_layout.h"
#include "playlist.h"
#include "icons/ck-audio.l.pm"
#include "icons/ck-audio.m.pm"

#define CK_AUDIO_CONF           "ck-audio.conf"
#define CK_AUDIO_PLAYLIST_FILE  "ck-audio.m3u"
#define CK_AUDIO_SINGLETON_ATOM "_CK_AUDIO_SINGLETON"
#define CK_AUDIO_CLIENT_ATOM    "_CK_AUDIO_CLIENT"
#define CK_AUDIO_OPEN_ATOM      "_CK_AUDIO_OPEN_FILE"
#define CK_AUDIO_ENQUEUE_ATOM   "_CK_AUDIO_ENQUEUE_FILE"
#define CK_AUDIO_PATH_ATOM      "_CK_AUDIO_OPEN_PATH"
#define CK_MIDI_RELOAD_ATOM     "_CK_MIDI_RELOAD_CONFIG"

#define UI_TICK_MS 50

typedef enum {
    VIS_SPECTRUM = 0,
    VIS_SCOPE    = 1,
    VIS_OFF      = 2
} CkVisMode;

typedef struct {
    XtAppContext app_ctx;
    Widget toplevel;
    Widget main_form;
    Widget deck_form;

    /* Double-buffered LCD & Visualizer */
    Widget lcd_frame;
    Widget lcd_canvas;
    Pixmap lcd_backbuf;
    Dimension lcd_buf_w;
    Dimension lcd_buf_h;
    GC lcd_gc;
    XmRenderTable lcd_rt;
    Dimension lcd_line_h;
    int lcd_clock_x, lcd_clock_y, lcd_clock_w, lcd_clock_h;
    int lcd_vis_x, lcd_vis_y, lcd_vis_w, lcd_vis_h;
    unsigned int marquee_tick;

    /* Main Deck controls */
    Widget vol_scale;
    Widget bal_scale;
    Widget seek_scale;
    Widget toggle_eq;
    Widget toggle_pl;
    Widget toggle_shuffle;
    Widget toggle_repeat;
    Widget menu_toggle_eq;
    Widget menu_toggle_pl;
    Widget menu_toggle_shuffle;
    Widget menu_repeat_items[3];
    Widget menu_xfade_items[3];
    Widget menu_vis_items[3];
    Widget menu_time_remaining;

    /* Collapsible 10-Band Graphic Equalizer */
    Widget eq_frame;
    Widget eq_toggle_on;
    Widget eq_preamp_scale;
    Widget eq_band_scales[CK_AUDIO_EQ_BANDS];
    bool eq_updating;

    /* Collapsible Playlist Editor */
    Widget pl_frame;
    Widget pl_list;
    Widget pl_summary_label;

    /* Jump to Track dialog */
    Widget jump_shell;
    Widget jump_form;
    Widget jump_filter;
    Widget jump_list;
    int *jump_map;
    size_t jump_map_len;
    size_t jump_map_cap;

    /* Theme & LCD colors */
    Pixel col_bg;
    Pixel col_fg;
    Pixel col_top_shadow;
    Pixel col_bot_shadow;
    Pixel col_select;
    Pixel col_lcd_bg;
    Pixel col_lcd_fg;
    Pixel col_lcd_dim;
    Pixel col_meter_low;
    Pixel col_meter_mid;
    Pixel col_meter_high;
    Pixel col_peak;
    Pixel col_accent;

    /* Window layout heights */
    Dimension base_h;
    Dimension eq_h;
    Dimension pl_default_h;
    Dimension saved_pl_h;
    bool show_eq;
    bool show_pl;
    bool eq_enabled;
    int eq_preamp_tenths;
    int eq_band_tenths[CK_AUDIO_EQ_BANDS];
    int volume_percent;
    int balance_percent;
    CkVisMode vis_mode;
    bool time_remaining;
    CkCrossfadeMode crossfade_mode;

    /* Playback & Playlist state */
    CkMidiConfig midi_cfg;
    CkAudioEngine *engine;
    CkAudioPlaylist playlist;
    CkAudioLiveState last_state;
    uint64_t handled_eof_serial;
    uint64_t handled_xfade_serial;
    bool user_dragging_seek;
    bool updating_seek_scale;
    int last_seek_permille;
    XtIntervalId ui_timer;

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
    int prev_icon_peaks[8];

    /* Live MIDI config reload listener */
    char cfg_file_path[1024];
    int cfg_inotify_fd;
    XtInputId cfg_input_id;

    /* Session & IPC */
    SessionData *session_data;
    char exec_path[PATH_MAX];
    Atom atom_singleton;
    Atom atom_client;
    Atom atom_open_file;
    Atom atom_enqueue_file;
    Atom atom_open_path;
    Atom atom_reload_midi;
} CkAudioApp;

static CkAudioApp g_app;

/* 3x5 crisp pixel font for 0..9, ':', '-' */
static const uint8_t DIGIT_3X5[12][5] = {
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
    { 0x0, 0x2, 0x0, 0x2, 0x0 }, /* : */
    { 0x0, 0x0, 0x7, 0x0, 0x0 }  /* - */
};

static void draw_pixel_glyph(Display *dpy, Drawable drw, GC gc, int x, int y, int scale, int idx)
{
    if (idx < 0 || idx > 11) return;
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

static void set_label_text(Widget w, const char *text)
{
    if (!w) return;
    XmString xs = XmStringCreateLocalized((char *)(text ? text : ""));
    XtVaSetValues(w, XmNlabelString, xs, NULL);
    XmStringFree(xs);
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
            if (access(sibling, X_OK) == 0) use_prog = sibling;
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

static bool resolve_demo_playlist_path(char *out_path, size_t out_len)
{
    const char *fname = "bach-masterworks.m3u";
    char cand[PATH_MAX];
    if (g_app.exec_path[0]) {
        snprintf(cand, sizeof(cand), "%s", g_app.exec_path);
        char *slash = strrchr(cand, '/');
        if (slash) {
            *slash = '\0';
            char rel[PATH_MAX];
            snprintf(rel, sizeof(rel), "%.*s/../share/ck-core/midi/%s",
                     (int)(sizeof(rel) - 64), cand, fname);
            if (access(rel, R_OK) == 0) {
                snprintf(out_path, out_len, "%s", rel);
                return true;
            }
            snprintf(rel, sizeof(rel), "%.*s/../../assets/midi/%s",
                     (int)(sizeof(rel) - 64), cand, fname);
            if (access(rel, R_OK) == 0) {
                snprintf(out_path, out_len, "%s", rel);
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
        snprintf(cand, sizeof(cand), "%s/%s", dirs[i], fname);
        if (access(cand, R_OK) == 0) {
            snprintf(out_path, out_len, "%s", cand);
            return true;
        }
    }
    return false;
}

/* ---------- Config & Playlist Persistence ---------- */

static void save_app_config(void)
{
    config_write_int(CK_AUDIO_CONF, "volume", g_app.volume_percent);
    config_write_int(CK_AUDIO_CONF, "balance", g_app.balance_percent);
    config_write_int(CK_AUDIO_CONF, "shuffle", g_app.playlist.shuffle ? 1 : 0);
    config_write_int(CK_AUDIO_CONF, "repeat_mode", (int)g_app.playlist.repeat_mode);
    config_write_int(CK_AUDIO_CONF, "vis_mode", (int)g_app.vis_mode);
    config_write_int(CK_AUDIO_CONF, "time_remaining", g_app.time_remaining ? 1 : 0);
    config_write_int(CK_AUDIO_CONF, "crossfade_mode", (int)g_app.crossfade_mode);
    config_write_int(CK_AUDIO_CONF, "show_eq", g_app.show_eq ? 1 : 0);
    config_write_int(CK_AUDIO_CONF, "show_pl", g_app.show_pl ? 1 : 0);
    config_write_int(CK_AUDIO_CONF, "eq_enabled", g_app.eq_enabled ? 1 : 0);
    config_write_int(CK_AUDIO_CONF, "eq_preamp", g_app.eq_preamp_tenths);
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        char key[32];
        snprintf(key, sizeof(key), "eq_band_%d", i);
        config_write_int(CK_AUDIO_CONF, key, g_app.eq_band_tenths[i]);
    }
    config_write_int(CK_AUDIO_CONF, "current_index", g_app.playlist.current_index);
}

static void save_user_playlist(void)
{
    char ppath[PATH_MAX] = {0};
    config_build_path(ppath, sizeof(ppath), CK_AUDIO_PLAYLIST_FILE);
    if (ppath[0]) {
        ck_playlist_save_file(&g_app.playlist, ppath);
    }
}

/* ---------- Single-Instance Client Forwarding ---------- */

static bool try_forward_to_existing_instance(const char *path, bool enqueue)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return false;

    Atom sel = XInternAtom(dpy, CK_AUDIO_SINGLETON_ATOM, False);
    Atom msg_atom = XInternAtom(dpy, enqueue ? CK_AUDIO_ENQUEUE_ATOM : CK_AUDIO_OPEN_ATOM, False);
    Atom path_atom = XInternAtom(dpy, CK_AUDIO_PATH_ATOM, False);
    Atom utf8 = XInternAtom(dpy, "UTF8_STRING", False);

    Window owner = XGetSelectionOwner(dpy, sel);
    if (owner == None) {
        XCloseDisplay(dpy);
        return false;
    }

    char abs_path[PATH_MAX] = {0};
    if (path && path[0]) {
        if (!realpath(path, abs_path)) {
            snprintf(abs_path, sizeof(abs_path), "%s", path);
        }
        XChangeProperty(dpy, owner, path_atom, utf8, 8, PropModeReplace,
                        (const unsigned char *)abs_path, (int)strlen(abs_path));
    }

    XClientMessageEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ClientMessage;
    ev.window = owner;
    ev.message_type = msg_atom;
    ev.format = 32;
    ev.data.l[0] = (path && path[0]) ? 1 : 0;
    XSendEvent(dpy, owner, False, NoEventMask, (XEvent *)&ev);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return true;
}

/* ---------- Dynamic CDE Desktop Icon (32x32..96x96) ---------- */

static Window find_dtwm_window(Display *dpy)
{
    Window root = RootWindow(dpy, DefaultScreen(dpy));
    Atom info_atom = XInternAtom(dpy, "_MOTIF_WM_INFO", True);
    if (info_atom == None) return None;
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

static void render_dynamic_icon(const CkAudioLiveState *st)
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
            about_set_window_icon_from_xpm(g_app.toplevel, idle_w <= 32 ? ck_audio_m_pm : ck_audio_l_pm);
            XtVaSetValues(g_app.toplevel, XmNiconName, "Audio Player", NULL);
            g_app.using_dyn_icon = false;
            g_app.icon_cache_valid = false;
        }
        return;
    }

    int target_w = g_app.cached_wm_icon_w > 0 ? g_app.cached_wm_icon_w : 48;
    int target_h = g_app.cached_wm_icon_h > 0 ? g_app.cached_wm_icon_h : 48;

    CkAudioIconLayout lay;
    ck_audio_compute_icon_layout(target_w, target_h, &lay);

    char mmss[16];
    format_mm_ss(st->position_us, mmss, sizeof(mmss));

    int bars[8] = {0}, peaks[8] = {0};
    ck_audio_fold_spectrum_bars(st->vis.spectrum, st->vis.peaks, lay.bar_count, bars, peaks);

    if (g_app.using_dyn_icon && g_app.icon_cache_valid &&
        g_app.prev_icon_w == target_w && g_app.prev_icon_h == target_h &&
        strcmp(g_app.prev_icon_mmss, mmss) == 0 &&
        memcmp(g_app.prev_icon_bars, bars, sizeof(bars)) == 0 &&
        memcmp(g_app.prev_icon_peaks, peaks, sizeof(peaks)) == 0) {
        return;
    }

    if (!g_app.icon_gc) g_app.icon_gc = XCreateGC(dpy, win, 0, NULL);
    if (g_app.dyn_icon_pixmap == None || g_app.icon_w != target_w || g_app.icon_h != target_h) {
        Pixmap next_pix = XCreatePixmap(dpy, win, (unsigned int)target_w, (unsigned int)target_h,
                                        (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.dyn_icon_pixmap != None) XFreePixmap(dpy, g_app.dyn_icon_pixmap);
        g_app.dyn_icon_pixmap = next_pix;
        g_app.icon_w = target_w;
        g_app.icon_h = target_h;
    }

    /* Outer CDE beveled tile */
    XSetForeground(dpy, g_app.icon_gc, g_app.col_bg);
    XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, 0, 0, (unsigned int)target_w, (unsigned int)target_h);
    XSetForeground(dpy, g_app.icon_gc, g_app.col_top_shadow);
    XDrawLine(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, 0, 0, target_w - 1, 0);
    XDrawLine(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, 0, 0, 0, target_h - 1);
    XSetForeground(dpy, g_app.icon_gc, g_app.col_bot_shadow);
    XDrawLine(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, 0, target_h - 1, target_w - 1, target_h - 1);
    XDrawLine(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, target_w - 1, 0, target_w - 1, target_h - 1);

    /* Dark LED clock band */
    XSetForeground(dpy, g_app.icon_gc, g_app.col_lcd_bg);
    XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                   lay.margin, lay.header_y,
                   (unsigned int)(target_w - 2 * lay.margin),
                   (unsigned int)lay.header_h);

    int glyph_w = 3 * lay.digit_scale;
    int glyph_gap = lay.digit_scale;
    int total_text_w = 5 * glyph_w + 4 * glyph_gap;
    int tx = (target_w - total_text_w) / 2;
    int ty = lay.header_y + (lay.header_h - 5 * lay.digit_scale) / 2;

    XSetForeground(dpy, g_app.icon_gc, g_app.col_meter_low);
    for (int i = 0; i < 5 && mmss[i]; ++i) {
        int gidx = (mmss[i] == ':') ? 10 : (mmss[i] - '0');
        draw_pixel_glyph(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                         tx + i * (glyph_w + glyph_gap), ty, lay.digit_scale, gidx);
    }

    /* Unified dark LCD spectrum backdrop (no bright gray vertical dividers between bars) */
    XSetForeground(dpy, g_app.icon_gc, g_app.col_lcd_bg);
    XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                   lay.margin, lay.bars_top,
                   (unsigned int)(target_w - 2 * lay.margin),
                   (unsigned int)lay.bars_height);

    int total_bars_w = lay.bar_count * lay.bar_width + (lay.bar_count - 1) * lay.bar_gap;
    int bx0 = (target_w - total_bars_w) / 2;
    int stride = lay.segment_h + lay.segment_gap;
    int inner_top = lay.bars_top + 1;
    int inner_h = lay.bars_height - 2;
    if (inner_h < 4) { inner_top = lay.bars_top; inner_h = lay.bars_height; }
    int max_segs = (inner_h + lay.segment_gap) / stride;
    if (max_segs < 1) max_segs = 1;

    for (int b = 0; b < lay.bar_count; ++b) {
        int bx = bx0 + b * (lay.bar_width + lay.bar_gap);
        int lit = (bars[b] * max_segs + 50) / 100;
        for (int s = 0; s < lit; ++s) {
            int sy = inner_top + inner_h - (s + 1) * stride + lay.segment_gap;
            if (sy < inner_top) break;
            Pixel col = g_app.col_meter_low;
            if (s >= (max_segs * 4) / 5) col = g_app.col_meter_high;
            else if (s >= (max_segs * 3) / 5) col = g_app.col_meter_mid;
            XSetForeground(dpy, g_app.icon_gc, col);
            XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                           bx, sy, (unsigned int)lay.bar_width, (unsigned int)lay.segment_h);
        }
        int pk = (peaks[b] * max_segs + 50) / 100;
        if (pk > 0) {
            int py = inner_top + inner_h - pk * stride + lay.segment_gap;
            if (py >= inner_top && py < inner_top + inner_h) {
                XSetForeground(dpy, g_app.icon_gc, g_app.col_peak);
                XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                               bx, py, (unsigned int)lay.bar_width, 1);
            }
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
    memcpy(g_app.prev_icon_bars, bars, sizeof(bars));
    memcpy(g_app.prev_icon_peaks, peaks, sizeof(peaks));
    g_app.icon_cache_valid = true;
    g_app.using_dyn_icon = true;
}

/* ---------- Double-Buffered Winamp-Style LCD & Visualizer ---------- */

static void draw_lcd_canvas(void)
{
    if (!g_app.lcd_canvas || !XtIsRealized(g_app.lcd_canvas)) return;
    Display *dpy = XtDisplay(g_app.lcd_canvas);
    Window win = XtWindow(g_app.lcd_canvas);
    int screen = DefaultScreen(dpy);

    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.lcd_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 120 || h < 50) return;

    if (!g_app.lcd_gc) g_app.lcd_gc = XCreateGC(dpy, win, 0, NULL);
    if (g_app.lcd_backbuf == None || w > g_app.lcd_buf_w || h > g_app.lcd_buf_h) {
        Dimension aw = w > 1280 ? w : 1280;
        Dimension ah = h > 256 ? h : 256;
        Pixmap nb = XCreatePixmap(dpy, win, aw, ah, (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.lcd_backbuf != None) XFreePixmap(dpy, g_app.lcd_backbuf);
        g_app.lcd_backbuf = nb;
        g_app.lcd_buf_w = aw;
        g_app.lcd_buf_h = ah;
    }

    const CkAudioLiveState *st = &g_app.last_state;

    /* Dark Winamp-inspired LCD backdrop */
    XSetForeground(dpy, g_app.lcd_gc, g_app.col_lcd_bg);
    XFillRectangle(dpy, g_app.lcd_backbuf, g_app.lcd_gc, 0, 0, w, h);

    /* Left zone: LED Clock (top) + Spectrum/Oscilloscope Visualizer (bottom) */
    int left_w = 166;
    if ((int)w < 420) left_w = 138;
    int pad = 8;

    /* Clock box */
    int clk_x = pad;
    int clk_y = pad;
    int clk_w = left_w - pad;
    int clk_h = 30;
    g_app.lcd_clock_x = clk_x;
    g_app.lcd_clock_y = clk_y;
    g_app.lcd_clock_w = clk_w;
    g_app.lcd_clock_h = clk_h;

    /* Status symbol (Play triangle / Pause bars / Stop square) */
    int sym_x = clk_x + 4;
    int sym_y = clk_y + 7;
    if (st->playing && !st->paused) {
        XPoint tri[3] = { { (short)sym_x, (short)sym_y },
                          { (short)sym_x, (short)(sym_y + 12) },
                          { (short)(sym_x + 9), (short)(sym_y + 6) } };
        XSetForeground(dpy, g_app.lcd_gc, g_app.col_meter_low);
        XFillPolygon(dpy, g_app.lcd_backbuf, g_app.lcd_gc, tri, 3, Convex, CoordModeOrigin);
    } else if (st->playing && st->paused) {
        XSetForeground(dpy, g_app.lcd_gc, g_app.col_meter_mid);
        XFillRectangle(dpy, g_app.lcd_backbuf, g_app.lcd_gc, sym_x, sym_y, 3, 12);
        XFillRectangle(dpy, g_app.lcd_backbuf, g_app.lcd_gc, sym_x + 5, sym_y, 3, 12);
    } else {
        XSetForeground(dpy, g_app.lcd_gc, g_app.col_lcd_dim);
        XFillRectangle(dpy, g_app.lcd_backbuf, g_app.lcd_gc, sym_x, sym_y + 2, 9, 9);
    }

    /* Digital MM:SS or -MM:SS clock */
    char clk_str[16] = "00:00";
    if (st->has_track) {
        if (g_app.time_remaining && st->duration_us > 0) {
            uint64_t rem = st->duration_us > st->position_us ? (st->duration_us - st->position_us) : 0;
            char mmss[12];
            format_mm_ss(rem, mmss, sizeof(mmss));
            snprintf(clk_str, sizeof(clk_str), "-%s", mmss);
        } else {
            format_mm_ss(st->position_us, clk_str, sizeof(clk_str));
        }
    }

    int dscale = 4;
    int gw = 3 * dscale;
    int ggap = 3;
    int gx = clk_x + 20;
    int gy = clk_y + 4;
    XSetForeground(dpy, g_app.lcd_gc, st->playing ? g_app.col_meter_low : g_app.col_lcd_dim);
    for (int i = 0; clk_str[i]; ++i) {
        int gidx = -1;
        if (clk_str[i] >= '0' && clk_str[i] <= '9') gidx = clk_str[i] - '0';
        else if (clk_str[i] == ':') gidx = 10;
        else if (clk_str[i] == '-') gidx = 11;
        if (gidx >= 0) {
            draw_pixel_glyph(dpy, g_app.lcd_backbuf, g_app.lcd_gc, gx, gy, dscale, gidx);
            gx += (gidx == 10 ? (2 * dscale) : gw) + ggap;
        }
    }

    /* Visualizer box below clock */
    int vis_x = pad;
    int vis_y = clk_y + clk_h + 6;
    int vis_w = left_w - pad;
    int vis_h = (int)h - vis_y - pad;
    if (vis_h < 20) vis_h = 20;
    g_app.lcd_vis_x = vis_x;
    g_app.lcd_vis_y = vis_y;
    g_app.lcd_vis_w = vis_w;
    g_app.lcd_vis_h = vis_h;

    XSetForeground(dpy, g_app.lcd_gc, g_app.col_lcd_dim);
    XDrawRectangle(dpy, g_app.lcd_backbuf, g_app.lcd_gc, vis_x, vis_y, (unsigned int)vis_w, (unsigned int)vis_h);

    if (g_app.vis_mode == VIS_SPECTRUM) {
        int inner_x = vis_x + 3;
        int inner_y = vis_y + 3;
        int inner_w = vis_w - 6;
        int inner_h = vis_h - 6;
        int nb = CK_AUDIO_SPECTRUM_BANDS;
        int gap = 2;
        int bw = (inner_w - (nb - 1) * gap) / nb;
        if (bw < 3) bw = 3;
        int seg_h = 3;
        int seg_gap = 1;
        int stride = seg_h + seg_gap;
        int max_segs = (inner_h + seg_gap) / stride;
        if (max_segs < 2) max_segs = 2;
        int start_x = inner_x + (inner_w - (nb * bw + (nb - 1) * gap)) / 2;

        for (int b = 0; b < nb; ++b) {
            int bx = start_x + b * (bw + gap);
            int lit = ((int)st->vis.spectrum[b] * max_segs + 50) / 100;
            for (int s = 0; s < lit; ++s) {
                int sy = inner_y + inner_h - (s + 1) * stride + seg_gap;
                if (sy < inner_y) break;
                Pixel col = g_app.col_meter_low;
                if (s >= (max_segs * 4) / 5) col = g_app.col_meter_high;
                else if (s >= (max_segs * 3) / 5) col = g_app.col_meter_mid;
                XSetForeground(dpy, g_app.lcd_gc, col);
                XFillRectangle(dpy, g_app.lcd_backbuf, g_app.lcd_gc, bx, sy, (unsigned int)bw, (unsigned int)seg_h);
            }
            int pk = ((int)st->vis.peaks[b] * max_segs + 50) / 100;
            if (pk > 0) {
                int py = inner_y + inner_h - pk * stride + seg_gap;
                if (py >= inner_y && py < inner_y + inner_h) {
                    XSetForeground(dpy, g_app.lcd_gc, g_app.col_peak);
                    XFillRectangle(dpy, g_app.lcd_backbuf, g_app.lcd_gc, bx, py, (unsigned int)bw, 1);
                }
            }
        }
    } else if (g_app.vis_mode == VIS_SCOPE) {
        int inner_x = vis_x + 3;
        int inner_y = vis_y + 3;
        int inner_w = vis_w - 6;
        int inner_h = vis_h - 6;
        int mid_y = inner_y + inner_h / 2;
        XSetForeground(dpy, g_app.lcd_gc, g_app.col_lcd_dim);
        XDrawLine(dpy, g_app.lcd_backbuf, g_app.lcd_gc, inner_x, mid_y, inner_x + inner_w, mid_y);

        XPoint pts[CK_AUDIO_SCOPE_SAMPLES];
        for (int i = 0; i < CK_AUDIO_SCOPE_SAMPLES; ++i) {
            pts[i].x = (short)(inner_x + (i * inner_w) / (CK_AUDIO_SCOPE_SAMPLES - 1));
            int dy = ((int)st->vis.scope[i] * (inner_h / 2 - 2)) / 100;
            pts[i].y = (short)(mid_y - dy);
        }
        XSetForeground(dpy, g_app.lcd_gc, g_app.col_meter_low);
        XDrawLines(dpy, g_app.lcd_backbuf, g_app.lcd_gc, pts, CK_AUDIO_SCOPE_SAMPLES, CoordModeOrigin);
    }

    /* Vertical divider between left clock/visualizer and right track readout */
    int div_x = left_w + 8;
    XSetForeground(dpy, g_app.lcd_gc, g_app.col_lcd_dim);
    XDrawLine(dpy, g_app.lcd_backbuf, g_app.lcd_gc, div_x, pad, div_x, (int)h - pad);

    /* Right zone: 4 crisp readout lines */
    int rx = div_x + 10;
    int rw = (int)w - rx - pad;
    if (rw < 60) rw = 60;
    int line_h = g_app.lcd_line_h > 0 ? (int)g_app.lcd_line_h : 16;
    int gap_y = 4;
    XRectangle rclip = { (short)rx, 0, (unsigned short)rw, (unsigned short)h };

    char line1[320] = {0};
    char line2[200] = {0};
    char line3[240] = {0};
    char line4[240] = {0};

    if (st->has_track) {
        char dur_s[16];
        format_mm_ss(st->duration_us, dur_s, sizeof(dur_s));
        int tnum = g_app.playlist.current_index >= 0 ? (g_app.playlist.current_index + 1) : 1;
        snprintf(line1, sizeof(line1), "%d. %s  [%s]", tnum, st->title, dur_s);

        const char *ch_word = st->channels == 1 ? "Mono" : "Stereo";
        char rate_str[32];
        if (st->sample_rate > 0) snprintf(rate_str, sizeof(rate_str), "%.1f kHz", (double)st->sample_rate / 1000.0);
        else snprintf(rate_str, sizeof(rate_str), "48.0 kHz");

        const char *xf_badge = st->xfade_active ? "  |  XFADE" : "";
        if (st->is_midi) {
            snprintf(line2, sizeof(line2), "[%s]   %.0f BPM   |   %s   |   %s%s",
                     st->format_badge[0] ? st->format_badge : "MIDI",
                     st->current_bpm > 0 ? st->current_bpm : 120.0,
                     rate_str, ch_word, xf_badge);
        } else {
            snprintf(line2, sizeof(line2), "[%s]   %d kbps   |   %s   |   %s%s",
                     st->format_badge[0] ? st->format_badge : "AUDIO",
                     st->bitrate_kbps > 0 ? st->bitrate_kbps : 128,
                     rate_str, ch_word, xf_badge);
        }

        if (st->last_error[0]) {
            snprintf(line3, sizeof(line3), "Error: %s", st->last_error);
        } else {
            const char *sw = st->playing ? (st->paused ? "Paused" : "Playing") : "Stopped";
            snprintf(line3, sizeof(line3), "%s  -  %s", sw, st->backend_label);
        }

        const char *sub = st->artist[0] ? st->artist : "CK Core Audio Player";
        snprintf(line4, sizeof(line4), "%s   |   Track %d / %zu",
                 sub,
                 g_app.playlist.current_index >= 0 ? (g_app.playlist.current_index + 1) : 0,
                 g_app.playlist.count);
    } else {
        snprintf(line1, sizeof(line1), "CK Core Audio Player");
        snprintf(line2, sizeof(line2), "[READY]   --- kbps   |   48.0 kHz   |   Stereo");
        snprintf(line3, sizeof(line3), "Stopped  -  Press Play or double-click a track");
        snprintf(line4, sizeof(line4), "Playlist: %zu tracks", g_app.playlist.count);
    }

    /* Gentle marquee scroll for long track titles */
    const char *draw_l1 = line1;
    char scroll_buf[360];
    if (g_app.lcd_rt && st->playing && !st->paused) {
        XmString probe = XmStringCreateLocalized(line1);
        Dimension tw = XmStringWidth(g_app.lcd_rt, probe);
        XmStringFree(probe);
        if ((int)tw > rw && strlen(line1) > 12) {
            char doubled[700];
            snprintf(doubled, sizeof(doubled), "%s   ***   %s", line1, line1);
            size_t span = strlen(line1) + 9;
            size_t off = (g_app.marquee_tick / 5u) % span;
            snprintf(scroll_buf, sizeof(scroll_buf), "%s", doubled + off);
            draw_l1 = scroll_buf;
        }
    }

    const char *lines[4] = { draw_l1, line2, line3, line4 };
    Pixel colors[4] = { g_app.col_lcd_fg, g_app.col_accent, g_app.col_meter_low, g_app.col_lcd_dim };

    for (int i = 0; i < 4; ++i) {
        if (!lines[i][0]) continue;
        XSetForeground(dpy, g_app.lcd_gc, colors[i]);
        XmString xs = XmStringCreateLocalized((char *)lines[i]);
        Position y = (Position)(pad + i * (line_h + gap_y));
        XmStringDraw(dpy, g_app.lcd_backbuf, g_app.lcd_rt, xs, g_app.lcd_gc,
                     (Position)rx, y, (Dimension)rw,
                     XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &rclip);
        XmStringFree(xs);
    }

    XCopyArea(dpy, g_app.lcd_backbuf, win, g_app.lcd_gc, 0, 0, w, h, 0, 0);
}

static void on_lcd_expose_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    draw_lcd_canvas();
}

static void set_vis_mode(CkVisMode mode);
static void set_time_remaining(bool rem);

static void on_lcd_input_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmDrawingAreaCallbackStruct *cbs = (XmDrawingAreaCallbackStruct *)call_data;
    if (!cbs || !cbs->event || cbs->event->type != ButtonPress) return;
    XButtonEvent *bev = &cbs->event->xbutton;
    if (bev->button != Button1) return;

    if (bev->x >= g_app.lcd_clock_x && bev->x <= g_app.lcd_clock_x + g_app.lcd_clock_w &&
        bev->y >= g_app.lcd_clock_y && bev->y <= g_app.lcd_clock_y + g_app.lcd_clock_h) {
        set_time_remaining(!g_app.time_remaining);
    } else if (bev->x >= g_app.lcd_vis_x && bev->x <= g_app.lcd_vis_x + g_app.lcd_vis_w &&
               bev->y >= g_app.lcd_vis_y && bev->y <= g_app.lcd_vis_y + g_app.lcd_vis_h) {
        set_vis_mode((CkVisMode)(((int)g_app.vis_mode + 1) % 3));
    }
}

/* ---------- Playlist Widget Synchronization ---------- */

static void refresh_playlist_widget(void)
{
    if (!g_app.pl_list) return;
    XmListDeleteAllItems(g_app.pl_list);

    if (g_app.playlist.count > 0) {
        XmString *items = (XmString *)calloc(g_app.playlist.count, sizeof(XmString));
        if (items) {
            char row[384];
            for (size_t i = 0; i < g_app.playlist.count; ++i) {
                char disp[352];
                ck_playlist_format_display(&g_app.playlist.items[i], (int)i + 1, disp, sizeof(disp));
                const char *prefix = ((int)i == g_app.playlist.current_index) ? "> " : "  ";
                snprintf(row, sizeof(row), "%s%s", prefix, disp);
                items[i] = XmStringCreateLocalized(row);
            }
            XmListAddItemsUnselected(g_app.pl_list, items, (int)g_app.playlist.count, 1);
            for (size_t i = 0; i < g_app.playlist.count; ++i) {
                XmStringFree(items[i]);
            }
            free(items);
            if (g_app.playlist.current_index >= 0 && (size_t)g_app.playlist.current_index < g_app.playlist.count) {
                XmListSelectPos(g_app.pl_list, g_app.playlist.current_index + 1, False);
            }
        }
    }

    uint64_t total_us = ck_playlist_total_duration_us(&g_app.playlist);
    uint64_t secs = total_us / 1000000ULL;
    unsigned int mins = (unsigned int)(secs / 60ULL);
    unsigned int rem = (unsigned int)(secs % 60ULL);
    char sum[96];
    snprintf(sum, sizeof(sum), "%zu %s  |  Total %02u:%02u",
             g_app.playlist.count, g_app.playlist.count == 1 ? "track" : "tracks", mins, rem);
    set_label_text(g_app.pl_summary_label, sum);
}

static int get_selected_playlist_index(void)
{
    if (!g_app.pl_list) return g_app.playlist.current_index;
    int *pos_list = NULL;
    int pos_count = 0;
    int idx = g_app.playlist.current_index;
    if (XmListGetSelectedPos(g_app.pl_list, &pos_list, &pos_count) && pos_count > 0 && pos_list) {
        idx = pos_list[0] - 1;
        XtFree((char *)pos_list);
    }
    return idx;
}

/* ---------- Track Playback & Seamless Crossfade Helpers ---------- */

static void update_window_title(void)
{
    char wt[320];
    if (g_app.last_state.has_track && g_app.last_state.title[0]) {
        snprintf(wt, sizeof(wt), "%s - Audio Player", g_app.last_state.title);
    } else {
        snprintf(wt, sizeof(wt), "Audio Player");
    }
    XtVaSetValues(g_app.toplevel, XmNtitle, wt, NULL);
}

static bool play_playlist_index(int index, bool autoplay, bool allow_crossfade)
{
    if (index < 0 || (size_t)index >= g_app.playlist.count) return false;
    ck_playlist_select(&g_app.playlist, index, true);
    const CkPlaylistItem *it = &g_app.playlist.items[index];

    bool ok;
    if (autoplay && allow_crossfade &&
        g_app.crossfade_mode != CK_CROSSFADE_OFF &&
        g_app.last_state.playing && !g_app.last_state.paused) {
        ok = ck_audio_engine_crossfade_to(g_app.engine, it->path);
    } else {
        ok = ck_audio_engine_load(g_app.engine, it->path);
        if (ok && autoplay) {
            ck_audio_engine_play(g_app.engine);
        }
    }

    ck_audio_engine_get_state(g_app.engine, &g_app.last_state);
    g_app.handled_eof_serial = g_app.last_state.eof_serial;
    g_app.handled_xfade_serial = g_app.last_state.xfade_serial;
    g_app.marquee_tick = 0;
    refresh_playlist_widget();
    update_window_title();
    draw_lcd_canvas();
    save_app_config();
    return ok;
}

static bool load_demo_playlist(bool autoplay)
{
    char demo_m3u[PATH_MAX];
    if (!resolve_demo_playlist_path(demo_m3u, sizeof(demo_m3u))) {
        return false;
    }
    if (!ck_playlist_load_file(&g_app.playlist, demo_m3u, true)) {
        return false;
    }
    refresh_playlist_widget();
    save_user_playlist();
    if (g_app.playlist.count > 0) {
        play_playlist_index(0, autoplay, false);
    }
    return true;
}

static void open_or_enqueue_path(const char *path, bool enqueue)
{
    if (!path || !path[0]) return;
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        int before = (int)g_app.playlist.count;
        if (!enqueue) ck_playlist_clear(&g_app.playlist);
        ck_playlist_add_directory(&g_app.playlist, path, true);
        refresh_playlist_widget();
        save_user_playlist();
        if (!enqueue && g_app.playlist.count > 0) {
            play_playlist_index(0, true, false);
        } else if (before == 0 && g_app.playlist.count > 0) {
            play_playlist_index(0, true, false);
        }
        return;
    }

    if (ck_audio_is_playlist_path(path)) {
        ck_playlist_load_file(&g_app.playlist, path, !enqueue);
        refresh_playlist_widget();
        save_user_playlist();
        if (!enqueue && g_app.playlist.count > 0) {
            play_playlist_index(0, true, false);
        }
        return;
    }

    if (!enqueue) {
        ck_playlist_clear(&g_app.playlist);
    }
    int idx = ck_playlist_add_file(&g_app.playlist, path, NULL, -1);
    refresh_playlist_widget();
    save_user_playlist();
    if (idx >= 0 && (!enqueue || !g_app.last_state.playing)) {
        play_playlist_index(idx, true, enqueue);
    }
}

/* ---------- Collapsible [EQ] & [PL] Layout Engine ---------- */

static void apply_collapsible_layout(bool resize_window)
{
    if (!g_app.deck_form) return;

    /* Detach and reattach eq_frame & pl_frame cleanly below deck_form */
    if (g_app.eq_frame) {
        if (g_app.show_eq) {
            XtVaSetValues(g_app.eq_frame,
                          XmNtopAttachment, XmATTACH_WIDGET,
                          XmNtopWidget, g_app.deck_form,
                          XmNtopOffset, 6,
                          XmNleftAttachment, XmATTACH_FORM,
                          XmNleftOffset, 8,
                          XmNrightAttachment, XmATTACH_FORM,
                          XmNrightOffset, 8,
                          XmNbottomAttachment, g_app.show_pl ? XmATTACH_NONE : XmATTACH_FORM,
                          XmNbottomOffset, 8,
                          NULL);
            if (!XtIsManaged(g_app.eq_frame)) XtManageChild(g_app.eq_frame);
        } else {
            if (XtIsManaged(g_app.eq_frame)) XtUnmanageChild(g_app.eq_frame);
        }
    }

    if (g_app.pl_frame) {
        if (g_app.show_pl) {
            Widget anchor = g_app.show_eq ? g_app.eq_frame : g_app.deck_form;
            XtVaSetValues(g_app.pl_frame,
                          XmNtopAttachment, XmATTACH_WIDGET,
                          XmNtopWidget, anchor,
                          XmNtopOffset, 6,
                          XmNleftAttachment, XmATTACH_FORM,
                          XmNleftOffset, 8,
                          XmNrightAttachment, XmATTACH_FORM,
                          XmNrightOffset, 8,
                          XmNbottomAttachment, XmATTACH_FORM,
                          XmNbottomOffset, 8,
                          NULL);
            if (!XtIsManaged(g_app.pl_frame)) XtManageChild(g_app.pl_frame);
        } else {
            if (XtIsManaged(g_app.pl_frame)) XtUnmanageChild(g_app.pl_frame);
        }
    }

    if (g_app.toggle_eq) XmToggleButtonSetState(g_app.toggle_eq, g_app.show_eq ? True : False, False);
    if (g_app.menu_toggle_eq) XmToggleButtonSetState(g_app.menu_toggle_eq, g_app.show_eq ? True : False, False);
    if (g_app.toggle_pl) XmToggleButtonSetState(g_app.toggle_pl, g_app.show_pl ? True : False, False);
    if (g_app.menu_toggle_pl) XmToggleButtonSetState(g_app.menu_toggle_pl, g_app.show_pl ? True : False, False);

    if (resize_window && XtIsRealized(g_app.toplevel) && g_app.base_h > 0) {
        Dimension target_h = g_app.base_h;
        if (g_app.show_eq) target_h += g_app.eq_h + 6;
        if (g_app.show_pl) target_h += (g_app.saved_pl_h >= 160 ? g_app.saved_pl_h : g_app.pl_default_h) + 6;

        Display *dpy = XtDisplay(g_app.toplevel);
        Window win = XtWindow(g_app.toplevel);
        Window rr = None;
        int gx = 0, gy = 0;
        unsigned int cw = 600, ch = 0, bw = 0, depth = 0;
        if (!XGetGeometry(dpy, win, &rr, &gx, &gy, &cw, &ch, &bw, &depth) || cw < 560u) cw = 600u;

        XtVaSetValues(g_app.toplevel, XmNallowShellResize, True, NULL);
        XtVaSetValues(g_app.toplevel, XmNwidth, (Dimension)cw, XmNheight, target_h, NULL);
        XResizeWindow(dpy, win, cw, (unsigned int)target_h);
        XFlush(dpy);
        XtVaSetValues(g_app.toplevel, XmNallowShellResize, False, NULL);
    }

    save_app_config();
}

/* ---------- Mode & DSP Setters ---------- */

static void set_vis_mode(CkVisMode mode)
{
    g_app.vis_mode = mode;
    for (int i = 0; i < 3; ++i) {
        if (g_app.menu_vis_items[i]) {
            XmToggleButtonSetState(g_app.menu_vis_items[i], (i == (int)mode) ? True : False, False);
        }
    }
    draw_lcd_canvas();
    save_app_config();
}

static void set_time_remaining(bool rem)
{
    g_app.time_remaining = rem;
    if (g_app.menu_time_remaining) {
        XmToggleButtonSetState(g_app.menu_time_remaining, rem ? True : False, False);
    }
    draw_lcd_canvas();
    save_app_config();
}

static void set_shuffle_enabled(bool on)
{
    g_app.playlist.shuffle = on;
    if (g_app.toggle_shuffle) XmToggleButtonSetState(g_app.toggle_shuffle, on ? True : False, False);
    if (g_app.menu_toggle_shuffle) XmToggleButtonSetState(g_app.menu_toggle_shuffle, on ? True : False, False);
    save_app_config();
}

static void set_repeat_mode(CkRepeatMode mode)
{
    g_app.playlist.repeat_mode = mode;
    if (g_app.toggle_repeat) {
        XmToggleButtonSetState(g_app.toggle_repeat, mode != CK_REPEAT_OFF ? True : False, False);
        set_label_text(g_app.toggle_repeat, mode == CK_REPEAT_ONE ? "Rep 1" : "Repeat");
    }
    for (int i = 0; i < 3; ++i) {
        if (g_app.menu_repeat_items[i]) {
            XmToggleButtonSetState(g_app.menu_repeat_items[i], (i == (int)mode) ? True : False, False);
        }
    }
    save_app_config();
}

static void set_crossfade_mode(CkCrossfadeMode mode)
{
    g_app.crossfade_mode = mode;
    ck_audio_engine_set_crossfade(g_app.engine, mode);
    for (int i = 0; i < 3; ++i) {
        if (g_app.menu_xfade_items[i]) {
            XmToggleButtonSetState(g_app.menu_xfade_items[i], (i == (int)mode) ? True : False, False);
        }
    }
    save_app_config();
}

static void sync_eq_widgets_from_state(void)
{
    g_app.eq_updating = true;
    if (g_app.eq_toggle_on) XmToggleButtonSetState(g_app.eq_toggle_on, g_app.eq_enabled ? True : False, False);
    if (g_app.eq_preamp_scale) XmScaleSetValue(g_app.eq_preamp_scale, g_app.eq_preamp_tenths);
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        if (g_app.eq_band_scales[i]) XmScaleSetValue(g_app.eq_band_scales[i], g_app.eq_band_tenths[i]);
    }
    g_app.eq_updating = false;
}

static void apply_eq_to_engine(void)
{
    ck_audio_engine_set_eq_enabled(g_app.engine, g_app.eq_enabled);
    ck_audio_engine_set_eq_preamp(g_app.engine, (double)g_app.eq_preamp_tenths / 10.0);
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        ck_audio_engine_set_eq_band(g_app.engine, i, (double)g_app.eq_band_tenths[i] / 10.0);
    }
}

/* ---------- UI Timer Tick (50 ms) ---------- */

static void ui_timer_cb(XtPointer cd, XtIntervalId *id)
{
    (void)cd; (void)id;
    ck_audio_engine_get_state(g_app.engine, &g_app.last_state);
    const CkAudioLiveState *st = &g_app.last_state;

    if (st->playing && !st->paused) {
        g_app.marquee_tick++;
    }

    /* Seamless end-of-track crossfade trigger */
    if (st->xfade_trigger && st->xfade_serial != g_app.handled_xfade_serial) {
        g_app.handled_xfade_serial = st->xfade_serial;
        int next = ck_playlist_next(&g_app.playlist, false);
        if (next >= 0) {
            play_playlist_index(next, true, true);
        }
    } else if (st->eof_reached && st->eof_serial != g_app.handled_eof_serial) {
        g_app.handled_eof_serial = st->eof_serial;
        int next = ck_playlist_next(&g_app.playlist, false);
        if (next >= 0) {
            play_playlist_index(next, true, false);
        }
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

    draw_lcd_canvas();
    render_dynamic_icon(st);
    g_app.ui_timer = XtAppAddTimeOut(g_app.app_ctx, UI_TICK_MS, ui_timer_cb, NULL);
}

/* ---------- Transport & Control Callbacks ---------- */

static void on_play_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (g_app.last_state.playing && g_app.last_state.paused) {
        ck_audio_engine_pause(g_app.engine, false);
        return;
    }
    if (g_app.last_state.has_track) {
        ck_audio_engine_play(g_app.engine);
        return;
    }
    if (g_app.playlist.count == 0) {
        load_demo_playlist(true);
        return;
    }
    int idx = get_selected_playlist_index();
    if (idx < 0) idx = 0;
    play_playlist_index(idx, true, false);
}

static void on_pause_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (g_app.last_state.playing) {
        ck_audio_engine_pause(g_app.engine, !g_app.last_state.paused);
    }
}

static void on_stop_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    ck_audio_engine_stop(g_app.engine);
}

static void on_prev_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (g_app.playlist.count == 0) return;
    /* Classic Winamp behavior: if > 3s into track, restart track; else previous track */
    if (g_app.last_state.playing && g_app.last_state.position_us > 3000000ULL) {
        ck_audio_engine_seek_us(g_app.engine, 0);
        return;
    }
    int prev = ck_playlist_prev(&g_app.playlist);
    if (prev >= 0) play_playlist_index(prev, true, true);
}

static void on_next_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (g_app.playlist.count == 0) return;
    int next = ck_playlist_next(&g_app.playlist, true);
    if (next >= 0) play_playlist_index(next, true, true);
}

static void on_seek_drag_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (!g_app.updating_seek_scale) g_app.user_dragging_seek = true;
}

static void on_seek_changed_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    if (g_app.updating_seek_scale) return;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    g_app.user_dragging_seek = false;
    if (cbs) g_app.last_seek_permille = cbs->value;
    if (cbs && g_app.last_state.has_track && g_app.last_state.duration_us > 0) {
        uint64_t target = ((uint64_t)cbs->value * g_app.last_state.duration_us) / 1000ULL;
        ck_audio_engine_seek_us(g_app.engine, target);
    }
}

static void on_volume_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    if (!cbs) return;
    g_app.volume_percent = cbs->value;
    ck_audio_engine_set_volume(g_app.engine, g_app.volume_percent);
    if (cbs->reason == XmCR_VALUE_CHANGED) save_app_config();
}

static void on_balance_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)cd;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    if (!cbs) return;
    int val = cbs->value;
    if (val >= -8 && val <= 8 && cbs->reason == XmCR_VALUE_CHANGED) {
        val = 0;
        XmScaleSetValue(w, 0);
    }
    g_app.balance_percent = val;
    ck_audio_engine_set_balance(g_app.engine, g_app.balance_percent);
    if (cbs->reason == XmCR_VALUE_CHANGED) save_app_config();
}

static void on_toggle_eq_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (!cbs) return;
    g_app.show_eq = cbs->set ? true : false;
    apply_collapsible_layout(true);
}

static void on_toggle_pl_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (!cbs) return;
    g_app.show_pl = cbs->set ? true : false;
    apply_collapsible_layout(true);
}

static void on_toggle_shuffle_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs) set_shuffle_enabled(cbs->set ? true : false);
}

static void on_toggle_repeat_btn_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    /* Cycle Off -> Repeat All -> Repeat One -> Off */
    CkRepeatMode next = (CkRepeatMode)(((int)g_app.playlist.repeat_mode + 1) % 3);
    set_repeat_mode(next);
}

static void on_menu_repeat_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && cbs->set) set_repeat_mode((CkRepeatMode)(intptr_t)cd);
}

static void on_menu_xfade_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && cbs->set) set_crossfade_mode((CkCrossfadeMode)(intptr_t)cd);
}

static void on_menu_vis_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && cbs->set) set_vis_mode((CkVisMode)(intptr_t)cd);
}

static void on_menu_time_rem_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs) set_time_remaining(cbs->set ? true : false);
}

/* ---------- Equalizer Callbacks ---------- */

static void on_eq_on_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    if (g_app.eq_updating) return;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (!cbs) return;
    g_app.eq_enabled = cbs->set ? true : false;
    ck_audio_engine_set_eq_enabled(g_app.engine, g_app.eq_enabled);
    save_app_config();
}

static void on_eq_preamp_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    if (g_app.eq_updating) return;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    if (!cbs) return;
    g_app.eq_preamp_tenths = cbs->value;
    ck_audio_engine_set_eq_preamp(g_app.engine, (double)cbs->value / 10.0);
    if (cbs->reason == XmCR_VALUE_CHANGED) save_app_config();
}

static void on_eq_band_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w;
    if (g_app.eq_updating) return;
    int band = (int)(intptr_t)cd;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    if (!cbs || band < 0 || band >= CK_AUDIO_EQ_BANDS) return;
    g_app.eq_band_tenths[band] = cbs->value;
    ck_audio_engine_set_eq_band(g_app.engine, band, (double)cbs->value / 10.0);
    if (cbs->reason == XmCR_VALUE_CHANGED) save_app_config();
}

static void on_eq_preset_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)call_data;
    int idx = (int)(intptr_t)cd;
    const CkAudioEqPreset *p = ck_audio_eq_preset_get(idx);
    g_app.eq_preamp_tenths = (int)(p->preamp_db * 10.0);
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        g_app.eq_band_tenths[i] = (int)(p->band_db[i] * 10.0);
    }
    if (idx != 0) g_app.eq_enabled = true;
    sync_eq_widgets_from_state();
    apply_eq_to_engine();
    save_app_config();
}

/* ---------- Playlist Callbacks ---------- */

static void on_pl_default_action_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (!cbs || cbs->item_position <= 0) return;
    play_playlist_index(cbs->item_position - 1, true, true);
}

static void on_pl_remove_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    int idx = get_selected_playlist_index();
    if (idx >= 0 && ck_playlist_remove(&g_app.playlist, idx)) {
        refresh_playlist_widget();
        save_user_playlist();
    }
}

static void on_pl_clear_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    ck_audio_engine_stop(g_app.engine);
    ck_audio_engine_unload(g_app.engine);
    ck_playlist_clear(&g_app.playlist);
    refresh_playlist_widget();
    save_user_playlist();
    update_window_title();
    draw_lcd_canvas();
}

static void on_pl_move_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)call_data;
    int delta = (int)(intptr_t)cd;
    int idx = get_selected_playlist_index();
    if (idx < 0) return;
    int moved = ck_playlist_move(&g_app.playlist, idx, delta);
    refresh_playlist_widget();
    if (moved >= 0 && (size_t)moved < g_app.playlist.count) {
        XmListSelectPos(g_app.pl_list, moved + 1, False);
    }
    save_user_playlist();
}

static void on_pl_sort_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)call_data;
    ck_playlist_sort(&g_app.playlist, (CkPlaylistSortMode)(intptr_t)cd);
    refresh_playlist_widget();
    save_user_playlist();
}

static void on_pl_demo_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    load_demo_playlist(true);
}

/* ---------- File / Folder / Playlist Dialogs ---------- */

static void on_fsb_cancel_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)cd; (void)call_data;
    XtUnmanageChild(w);
}

static void on_unmanage_client_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)call_data;
    if (cd) XtUnmanageChild((Widget)cd);
}

static void on_open_file_ok_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    bool enqueue = ((intptr_t)cd != 0);
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        open_or_enqueue_path(path, enqueue);
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void show_file_dialog(bool enqueue)
{
    static Widget fsb_open = NULL;
    static Widget fsb_add = NULL;
    Widget *target = enqueue ? &fsb_add : &fsb_open;
    if (!*target) {
        *target = XmCreateFileSelectionDialog(g_app.toplevel,
                                              enqueue ? "addAudioDialog" : "openAudioDialog",
                                              NULL, 0);
        XtVaSetValues(XtParent(*target), XmNtitle,
                      enqueue ? "Add Audio / MIDI File to Playlist" : "Open Audio / MIDI File",
                      NULL);
        XtAddCallback(*target, XmNokCallback, on_open_file_ok_cb, (XtPointer)(intptr_t)(enqueue ? 1 : 0));
        XtAddCallback(*target, XmNcancelCallback, on_fsb_cancel_cb, NULL);
        Widget h = XmFileSelectionBoxGetChild(*target, XmDIALOG_HELP_BUTTON);
        if (h) XtUnmanageChild(h);
    }
    XtManageChild(*target);
}

static void on_open_file_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    show_file_dialog(false);
}

static void on_add_file_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    show_file_dialog(true);
}

static void on_add_folder_ok_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)cd;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *dir = NULL;
    if (cbs && XmStringGetLtoR(cbs->dir, XmFONTLIST_DEFAULT_TAG, &dir) && dir) {
        size_t len = strlen(dir);
        while (len > 1 && dir[len - 1] == '/') dir[--len] = '\0';
        open_or_enqueue_path(dir, true);
        XtFree(dir);
    }
    XtUnmanageChild(w);
}

static void on_add_folder_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    static Widget fsb_dir = NULL;
    if (!fsb_dir) {
        fsb_dir = XmCreateFileSelectionDialog(g_app.toplevel, "addFolderDialog", NULL, 0);
        XtVaSetValues(XtParent(fsb_dir), XmNtitle, "Add Folder to Playlist", NULL);
        XtVaSetValues(fsb_dir, XmNfileTypeMask, XmFILE_DIRECTORY, NULL);
        XtAddCallback(fsb_dir, XmNokCallback, on_add_folder_ok_cb, NULL);
        XtAddCallback(fsb_dir, XmNcancelCallback, on_fsb_cancel_cb, NULL);
        Widget h = XmFileSelectionBoxGetChild(fsb_dir, XmDIALOG_HELP_BUTTON);
        if (h) XtUnmanageChild(h);
    }
    XtManageChild(fsb_dir);
}

static void on_load_list_ok_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)cd;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        if (ck_playlist_load_file(&g_app.playlist, path, true)) {
            refresh_playlist_widget();
            save_user_playlist();
            if (g_app.playlist.count > 0) play_playlist_index(0, true, false);
        }
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_load_list_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    static Widget fsb = NULL;
    if (!fsb) {
        fsb = XmCreateFileSelectionDialog(g_app.toplevel, "loadPlaylistDialog", NULL, 0);
        XtVaSetValues(XtParent(fsb), XmNtitle, "Load Playlist (.m3u / .pls)", NULL);
        XmString pat = XmStringCreateLocalized("*.m3u*");
        XtVaSetValues(fsb, XmNpattern, pat, NULL);
        XmStringFree(pat);
        XtAddCallback(fsb, XmNokCallback, on_load_list_ok_cb, NULL);
        XtAddCallback(fsb, XmNcancelCallback, on_fsb_cancel_cb, NULL);
        Widget h = XmFileSelectionBoxGetChild(fsb, XmDIALOG_HELP_BUTTON);
        if (h) XtUnmanageChild(h);
    }
    XtManageChild(fsb);
}

static void on_save_list_ok_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)cd;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        ck_playlist_save_file(&g_app.playlist, path);
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_save_list_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    static Widget fsb = NULL;
    if (!fsb) {
        fsb = XmCreateFileSelectionDialog(g_app.toplevel, "savePlaylistDialog", NULL, 0);
        XtVaSetValues(XtParent(fsb), XmNtitle, "Save Playlist (.m3u / .pls)", NULL);
        XtAddCallback(fsb, XmNokCallback, on_save_list_ok_cb, NULL);
        XtAddCallback(fsb, XmNcancelCallback, on_fsb_cancel_cb, NULL);
        Widget h = XmFileSelectionBoxGetChild(fsb, XmDIALOG_HELP_BUTTON);
        if (h) XtUnmanageChild(h);
    }
    XtManageChild(fsb);
}

/* ---------- Classic Winamp 'Jump to Track' (J) Dialog ---------- */

static void refresh_jump_list(const char *query)
{
    if (!g_app.jump_list) return;
    if (g_app.playlist.count > g_app.jump_map_cap) {
        size_t nc = g_app.playlist.count < 64 ? 64 : g_app.playlist.count * 2;
        int *tmp = (int *)realloc(g_app.jump_map, nc * sizeof(int));
        if (!tmp) return;
        g_app.jump_map = tmp;
        g_app.jump_map_cap = nc;
    }

    g_app.jump_map_len = ck_playlist_filter_indices(&g_app.playlist, query,
                                                    g_app.jump_map, g_app.jump_map_cap);
    XmListDeleteAllItems(g_app.jump_list);
    if (g_app.jump_map_len == 0) return;

    XmString *items = (XmString *)calloc(g_app.jump_map_len, sizeof(XmString));
    if (!items) return;
    char disp[352];
    for (size_t i = 0; i < g_app.jump_map_len; ++i) {
        int idx = g_app.jump_map[i];
        ck_playlist_format_display(&g_app.playlist.items[idx], idx + 1, disp, sizeof(disp));
        items[i] = XmStringCreateLocalized(disp);
    }
    XmListAddItemsUnselected(g_app.jump_list, items, (int)g_app.jump_map_len, 1);
    for (size_t i = 0; i < g_app.jump_map_len; ++i) XmStringFree(items[i]);
    free(items);
    XmListSelectPos(g_app.jump_list, 1, False);
}

static void on_jump_filter_changed_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)cd; (void)call_data;
    char *txt = XmTextFieldGetString(w);
    refresh_jump_list(txt ? txt : "");
    if (txt) XtFree(txt);
}

static void jump_activate_selected(void)
{
    if (!g_app.jump_list || g_app.jump_map_len == 0) return;
    int *pos = NULL;
    int n = 0;
    int sel = 0;
    if (XmListGetSelectedPos(g_app.jump_list, &pos, &n) && n > 0 && pos) {
        sel = pos[0] - 1;
        XtFree((char *)pos);
    }
    if (sel >= 0 && (size_t)sel < g_app.jump_map_len) {
        play_playlist_index(g_app.jump_map[sel], true, true);
    }
    if (g_app.jump_form) XtUnmanageChild(g_app.jump_form);
}

static void on_jump_play_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    jump_activate_selected();
}

static void on_jump_to_track_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (!g_app.jump_form) {
        g_app.jump_shell = XmCreateDialogShell(g_app.toplevel, "jumpShell", NULL, 0);
        XtVaSetValues(g_app.jump_shell, XmNtitle, "Jump to Track", NULL);
        g_app.jump_form = XtVaCreateWidget("jumpForm", xmFormWidgetClass, g_app.jump_shell,
                                           XmNmarginWidth, 10, XmNmarginHeight, 10,
                                           XmNwidth, 460, XmNheight, 300, NULL);

        XmString lbl_xs = XmStringCreateLocalized("Search playlist:");
        Widget lbl = XtVaCreateManagedWidget("jumpLbl", xmLabelWidgetClass, g_app.jump_form,
                                             XmNlabelString, lbl_xs,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM, NULL);
        XmStringFree(lbl_xs);

        g_app.jump_filter = XtVaCreateManagedWidget("jumpFilter", xmTextFieldWidgetClass, g_app.jump_form,
                                                    XmNtopAttachment, XmATTACH_WIDGET,
                                                    XmNtopWidget, lbl,
                                                    XmNtopOffset, 4,
                                                    XmNleftAttachment, XmATTACH_FORM,
                                                    XmNrightAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(g_app.jump_filter, XmNvalueChangedCallback, on_jump_filter_changed_cb, NULL);
        XtAddCallback(g_app.jump_filter, XmNactivateCallback, on_jump_play_cb, NULL);

        XmString c_xs = XmStringCreateLocalized("Close");
        Widget btn_close = XtVaCreateManagedWidget("jumpClose", xmPushButtonWidgetClass, g_app.jump_form,
                                                   XmNlabelString, c_xs,
                                                   XmNmarginWidth, 12,
                                                   XmNbottomAttachment, XmATTACH_FORM,
                                                   XmNrightAttachment, XmATTACH_FORM, NULL);
        XmStringFree(c_xs);
        XtAddCallback(btn_close, XmNactivateCallback, on_unmanage_client_cb, g_app.jump_form);

        XmString p_xs = XmStringCreateLocalized("Jump & Play");
        Widget btn_play = XtVaCreateManagedWidget("jumpPlay", xmPushButtonWidgetClass, g_app.jump_form,
                                                  XmNlabelString, p_xs,
                                                  XmNmarginWidth, 12,
                                                  XmNbottomAttachment, XmATTACH_FORM,
                                                  XmNrightAttachment, XmATTACH_WIDGET,
                                                  XmNrightWidget, btn_close,
                                                  XmNrightOffset, 8, NULL);
        XmStringFree(p_xs);
        XtAddCallback(btn_play, XmNactivateCallback, on_jump_play_cb, NULL);

        Arg args[4];
        int n = 0;
        XtSetArg(args[n], XmNselectionPolicy, XmBROWSE_SELECT); n++;
        XtSetArg(args[n], XmNvisibleItemCount, 10); n++;
        g_app.jump_list = XmCreateScrolledList(g_app.jump_form, "jumpList", args, n);
        XtVaSetValues(XtParent(g_app.jump_list),
                      XmNtopAttachment, XmATTACH_WIDGET,
                      XmNtopWidget, g_app.jump_filter,
                      XmNtopOffset, 6,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_WIDGET,
                      XmNbottomWidget, btn_close,
                      XmNbottomOffset, 8, NULL);
        XtAddCallback(g_app.jump_list, XmNdefaultActionCallback, on_jump_play_cb, NULL);
        XtManageChild(g_app.jump_list);
    }

    XmTextFieldSetString(g_app.jump_filter, "");
    refresh_jump_list("");
    XtManageChild(g_app.jump_form);
    XmProcessTraversal(g_app.jump_filter, XmTRAVERSE_CURRENT);
}

/* ---------- Track Info Dialog (Alt+3 / Ctrl+I) ---------- */

static void on_track_info_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    static Widget info_dlg = NULL;
    static Widget info_text = NULL;
    if (!info_dlg) {
        Widget shell = XmCreateDialogShell(g_app.toplevel, "trackInfoShell", NULL, 0);
        XtVaSetValues(shell, XmNtitle, "Track Information", NULL);
        info_dlg = XtVaCreateWidget("infoForm", xmFormWidgetClass, shell,
                                    XmNmarginWidth, 10, XmNmarginHeight, 10,
                                    XmNwidth, 460, XmNheight, 260, NULL);
        XmString close_xs = XmStringCreateLocalized("Close");
        Widget btn_close = XtVaCreateManagedWidget("btnInfoClose", xmPushButtonWidgetClass, info_dlg,
                                                   XmNlabelString, close_xs,
                                                   XmNbottomAttachment, XmATTACH_FORM,
                                                   XmNrightAttachment, XmATTACH_FORM,
                                                   XmNmarginWidth, 14, NULL);
        XmStringFree(close_xs);
        XtAddCallback(btn_close, XmNactivateCallback, on_unmanage_client_cb, info_dlg);

        Arg targs[6];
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
                      XmNbottomOffset, 8, NULL);
        XtManageChild(info_text);
    }

    char buf[4096];
    const CkAudioLiveState *st = &g_app.last_state;
    if (!st->has_track) {
        snprintf(buf, sizeof(buf), "No track is currently loaded.");
    } else {
        char dur_s[16];
        format_mm_ss(st->duration_us, dur_s, sizeof(dur_s));
        snprintf(buf, sizeof(buf),
                 "Title:       %.255s\n"
                 "Artist/Info: %.159s\n"
                 "Album:       %.159s\n"
                 "File:        %.1024s\n"
                 "Format:      %.23s\n"
                 "Duration:    %.15s\n"
                 "Sample Rate: %d Hz (%s)\n"
                 "%s:     %d\n"
                 "Output:      %.159s\n",
                 st->title[0] ? st->title : "(Untitled)",
                 st->artist[0] ? st->artist : "(None)",
                 st->album[0] ? st->album : "(None)",
                 st->path,
                 st->format_badge[0] ? st->format_badge : "Audio",
                 dur_s,
                 st->sample_rate,
                 st->channels == 1 ? "Mono" : "Stereo",
                 st->is_midi ? "Tempo (BPM)" : "Bitrate (kbps)",
                 st->is_midi ? (int)(st->current_bpm + 0.5) : st->bitrate_kbps,
                 st->backend_label);
    }
    XmTextSetString(info_text, buf);
    XtManageChild(info_dlg);
}

static void on_open_sound_settings_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    spawn_detached("ck-sound", "--tab", "midi");
}

static void on_open_mixer_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    spawn_detached("ck-mixer", NULL, NULL);
}

static void on_about_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    static Widget about_shell = NULL;
    if (!about_shell) {
        Widget nb = about_dialog_build(g_app.toplevel, "aboutAudio", "About Audio Player", &about_shell);
        about_add_standard_pages(nb, 1, "Audio Player",
                                 "CK Core Audio Player",
                                 "Winamp-inspired Motif audio & MIDI player with 10-band EQ, seamless crossfade, and playlists",
                                 True);
    }
    XtManageChild(about_shell);
    XtPopup(XtParent(about_shell), XtGrabNone);
}

/* ---------- Live MIDI Config Reload Listener ---------- */

static void reload_midi_config(void)
{
    CkMidiConfig next_cfg;
    ck_midi_config_load(&next_cfg);
    if (memcmp(&next_cfg, &g_app.midi_cfg, sizeof(CkMidiConfig)) != 0) {
        g_app.midi_cfg = next_cfg;
        ck_audio_engine_reload_midi_config(g_app.engine, &g_app.midi_cfg);
    }
}

#ifdef __linux__
static void on_midi_cfg_inotify_cb(XtPointer cd, int *source_fd, XtInputId *id)
{
    (void)cd; (void)id;
    if (!source_fd || *source_fd < 0) return;
    char buf[2048] __attribute__((aligned(__alignof__(struct inotify_event))));
    bool hit = false;
    for (;;) {
        ssize_t n = read(*source_fd, buf, sizeof(buf));
        if (n <= 0) break;
        hit = true;
    }
    if (hit) reload_midi_config();
}
#endif

static void init_midi_config_listener(void)
{
    g_app.cfg_inotify_fd = -1;
    config_build_path(g_app.cfg_file_path, sizeof(g_app.cfg_file_path), CK_MIDI_CONF_FILENAME);
#ifdef __linux__
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd >= 0) {
        char dir[1024];
        snprintf(dir, sizeof(dir), "%s", g_app.cfg_file_path);
        char *slash = strrchr(dir, '/');
        if (slash && slash != dir) {
            *slash = '\0';
            if (inotify_add_watch(fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE) >= 0) {
                g_app.cfg_inotify_fd = fd;
                g_app.cfg_input_id = XtAppAddInput(g_app.app_ctx, fd, (XtPointer)XtInputReadMask,
                                                   on_midi_cfg_inotify_cb, NULL);
                return;
            }
        }
        close(fd);
    }
#endif
}

/* ---------- Classic Winamp Keyboard Shortcuts & X11 IPC ---------- */

static void toplevel_key_handler(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w; (void)cd;
    *cont = True;
    if (!event || event->type != KeyPress) return;
    XKeyEvent *kev = &event->xkey;
    KeySym ks = XLookupKeysym(kev, 0);

    /* Alt+3 -> Track Info */
    if ((kev->state & Mod1Mask) && ks == XK_3) {
        on_track_info_cb(NULL, NULL, NULL);
        return;
    }
    if (kev->state & (ControlMask | Mod1Mask)) return;

    switch (ks) {
    case XK_z: case XK_Z: on_prev_cb(NULL, NULL, NULL); break;
    case XK_x: case XK_X: on_play_cb(NULL, NULL, NULL); break;
    case XK_c: case XK_C: case XK_space: on_pause_cb(NULL, NULL, NULL); break;
    case XK_v: case XK_V: on_stop_cb(NULL, NULL, NULL); break;
    case XK_b: case XK_B: on_next_cb(NULL, NULL, NULL); break;
    case XK_s: case XK_S: set_shuffle_enabled(!g_app.playlist.shuffle); break;
    case XK_r: case XK_R: on_toggle_repeat_btn_cb(NULL, NULL, NULL); break;
    case XK_l: case XK_L: show_file_dialog(true); break;
    case XK_j: case XK_J: on_jump_to_track_cb(NULL, NULL, NULL); break;
    default: break;
    }
}

static void toplevel_event_handler(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w; (void)cd;
    *cont = True;
    if (!event) return;

    if (event->type == UnmapNotify) {
        g_app.iconified = true;
    } else if (event->type == MapNotify) {
        g_app.iconified = false;
    } else if (event->type == ClientMessage) {
        Display *dpy = XtDisplay(g_app.toplevel);
        Window win = XtWindow(g_app.toplevel);
        if (event->xclient.message_type == g_app.atom_reload_midi) {
            reload_midi_config();
        } else if (event->xclient.message_type == g_app.atom_open_file ||
                   event->xclient.message_type == g_app.atom_enqueue_file) {
            bool enqueue = (event->xclient.message_type == g_app.atom_enqueue_file);
            if (!enqueue) XMapRaised(dpy, win);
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
                    open_or_enqueue_path(path, enqueue);
                } else if (prop) {
                    XFree(prop);
                }
            }
        }
    }
}

static void on_save_yourself_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (!g_app.session_data) return;
    session_capture_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
    session_data_set_int(g_app.session_data, "show_eq", g_app.show_eq ? 1 : 0);
    session_data_set_int(g_app.session_data, "show_pl", g_app.show_pl ? 1 : 0);
    session_data_set_int(g_app.session_data, "volume", g_app.volume_percent);
    session_data_set_int(g_app.session_data, "crossfade", (int)g_app.crossfade_mode);
    session_data_set_int(g_app.session_data, "current_index", g_app.playlist.current_index);
    save_app_config();
    save_user_playlist();
    session_save(g_app.toplevel, g_app.session_data, g_app.exec_path);
}

static void on_quit_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    save_app_config();
    save_user_playlist();

    if (g_app.ui_timer != 0) { XtRemoveTimeOut(g_app.ui_timer); g_app.ui_timer = 0; }
    if (g_app.cfg_input_id != 0) { XtRemoveInput(g_app.cfg_input_id); g_app.cfg_input_id = 0; }
    if (g_app.cfg_inotify_fd >= 0) { close(g_app.cfg_inotify_fd); g_app.cfg_inotify_fd = -1; }
    if (g_app.engine) { ck_audio_engine_destroy(g_app.engine); g_app.engine = NULL; }
    if (g_app.toplevel && XtDisplay(g_app.toplevel)) {
        Display *dpy = XtDisplay(g_app.toplevel);
        if (g_app.lcd_backbuf != None) XFreePixmap(dpy, g_app.lcd_backbuf);
        if (g_app.lcd_gc) XFreeGC(dpy, g_app.lcd_gc);
        if (g_app.dyn_icon_pixmap != None) XFreePixmap(dpy, g_app.dyn_icon_pixmap);
        if (g_app.icon_gc) XFreeGC(dpy, g_app.icon_gc);
    }
    if (g_app.lcd_rt) { XmRenderTableFree(g_app.lcd_rt); g_app.lcd_rt = NULL; }
    free(g_app.jump_map);
    ck_playlist_free(&g_app.playlist);
    session_data_free(g_app.session_data);
    exit(0);
}

/* ---------- Main Window Construction ---------- */

static Widget add_menu_item(Widget menu, const char *name, const char *label,
                            const char *accel, const char *accel_text,
                            XtCallbackProc cb, XtPointer cd)
{
    XmString lxs = XmStringCreateLocalized((char *)label);
    XmString axs = accel_text ? XmStringCreateLocalized((char *)accel_text) : NULL;
    Widget item;
    if (accel && axs) {
        item = XtVaCreateManagedWidget(name, xmPushButtonWidgetClass, menu,
                                       XmNlabelString, lxs,
                                       XmNaccelerator, accel,
                                       XmNacceleratorText, axs, NULL);
    } else {
        item = XtVaCreateManagedWidget(name, xmPushButtonWidgetClass, menu,
                                       XmNlabelString, lxs, NULL);
    }
    XmStringFree(lxs);
    if (axs) XmStringFree(axs);
    if (cb) XtAddCallback(item, XmNactivateCallback, cb, cd);
    return item;
}

int main(int argc, char **argv)
{
    memset(&g_app, 0, sizeof(g_app));
    g_app.last_seek_permille = -1;
    g_app.cfg_inotify_fd = -1;
    ssize_t exe_n = readlink("/proc/self/exe", g_app.exec_path, sizeof(g_app.exec_path) - 1);
    if (exe_n > 0) g_app.exec_path[exe_n] = '\0';
    else snprintf(g_app.exec_path, sizeof(g_app.exec_path), "%s", argv[0]);

    char *session_id = session_parse_argument(&argc, argv);
    bool force_new_window = false;
    bool enqueue_flag = false;
    bool load_demo_flag = false;
    const char *initial_files[64];
    int initial_file_count = 0;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--new-window") == 0) {
            force_new_window = true;
        } else if (strcmp(argv[i], "--enqueue") == 0 || strcmp(argv[i], "-e") == 0) {
            enqueue_flag = true;
        } else if (strcmp(argv[i], "--demo") == 0) {
            load_demo_flag = true;
        } else if ((strcmp(argv[i], "-geometry") == 0 || strcmp(argv[i], "-display") == 0 ||
                    strcmp(argv[i], "-name") == 0 || strcmp(argv[i], "-title") == 0 ||
                    strcmp(argv[i], "-xrm") == 0 || strcmp(argv[i], "-bg") == 0 ||
                    strcmp(argv[i], "-fg") == 0 || strcmp(argv[i], "-fn") == 0 ||
                    strcmp(argv[i], "-font") == 0) && i + 1 < argc) {
            ++i;
        } else if (argv[i][0] != '-' && initial_file_count < 64) {
            initial_files[initial_file_count++] = argv[i];
        }
    }

    if (!force_new_window && !session_id) {
        if (initial_file_count > 0) {
            bool forwarded = false;
            for (int i = 0; i < initial_file_count; ++i) {
                if (try_forward_to_existing_instance(initial_files[i], enqueue_flag || i > 0)) {
                    forwarded = true;
                }
            }
            if (forwarded) return 0;
        } else if (!load_demo_flag && try_forward_to_existing_instance(NULL, false)) {
            return 0;
        }
    }

    g_app.session_data = session_data_create(session_id);
    free(session_id);

    ck_midi_config_load(&g_app.midi_cfg);
    ck_playlist_init(&g_app.playlist);
    g_app.engine = ck_audio_engine_create(&g_app.midi_cfg, false);

    /* Load saved preferences (first-launch defaults: PL expanded, EQ collapsed, Standard 4s Crossfade) */
    g_app.volume_percent  = config_read_int(CK_AUDIO_CONF, "volume", 85);
    g_app.balance_percent = config_read_int(CK_AUDIO_CONF, "balance", 0);
    g_app.playlist.shuffle = config_read_int(CK_AUDIO_CONF, "shuffle", 0) != 0;
    g_app.playlist.repeat_mode = (CkRepeatMode)config_read_int(CK_AUDIO_CONF, "repeat_mode", CK_REPEAT_ALL);
    g_app.vis_mode        = (CkVisMode)config_read_int(CK_AUDIO_CONF, "vis_mode", VIS_SPECTRUM);
    g_app.time_remaining  = config_read_int(CK_AUDIO_CONF, "time_remaining", 0) != 0;
    g_app.crossfade_mode  = (CkCrossfadeMode)config_read_int(CK_AUDIO_CONF, "crossfade_mode", CK_CROSSFADE_STANDARD);
    g_app.show_eq         = config_read_int(CK_AUDIO_CONF, "show_eq", 0) != 0;
    g_app.show_pl         = config_read_int(CK_AUDIO_CONF, "show_pl", 1) != 0;
    g_app.eq_enabled      = config_read_int(CK_AUDIO_CONF, "eq_enabled", 0) != 0;
    g_app.eq_preamp_tenths = config_read_int(CK_AUDIO_CONF, "eq_preamp", 0);
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        char key[32];
        snprintf(key, sizeof(key), "eq_band_%d", i);
        g_app.eq_band_tenths[i] = config_read_int(CK_AUDIO_CONF, key, 0);
    }

    ck_audio_engine_set_volume(g_app.engine, g_app.volume_percent);
    ck_audio_engine_set_balance(g_app.engine, g_app.balance_percent);
    ck_audio_engine_set_crossfade(g_app.engine, g_app.crossfade_mode);
    apply_eq_to_engine();

    XtSetLanguageProc(NULL, NULL, NULL);
    g_app.toplevel = XtVaAppInitialize(&g_app.app_ctx, "CkAudio", NULL, 0,
                                       &argc, argv, NULL,
                                       XmNtitle, "Audio Player",
                                       XmNiconName, "Audio Player",
                                       XmNallowShellResize, False,
                                       XmNwmTimeout, 60,
                                       XmNminWidth, 560,
                                       XmNminHeight, 220,
                                       NULL);

    Display *dpy = XtDisplay(g_app.toplevel);
    int screen = DefaultScreen(dpy);
    Colormap cmap = DefaultColormap(dpy, screen);

    g_app.main_form = XtVaCreateManagedWidget("mainForm", xmFormWidgetClass, g_app.toplevel,
                                              XmNwidth, 600, NULL);

    XtVaGetValues(g_app.main_form,
                  XmNbackground, &g_app.col_bg,
                  XmNforeground, &g_app.col_fg,
                  XmNtopShadowColor, &g_app.col_top_shadow,
                  XmNbottomShadowColor, &g_app.col_bot_shadow, NULL);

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

    g_app.col_lcd_bg     = alloc_named_or_fallback(dpy, cmap, "#10161c", BlackPixel(dpy, screen));
    g_app.col_lcd_fg     = alloc_named_or_fallback(dpy, cmap, "#eef6ff", WhitePixel(dpy, screen));
    g_app.col_lcd_dim    = alloc_named_or_fallback(dpy, cmap, "#7c8e9e", g_app.col_top_shadow);
    g_app.col_meter_low  = alloc_named_or_fallback(dpy, cmap, "#28d868", WhitePixel(dpy, screen));
    g_app.col_meter_mid  = alloc_named_or_fallback(dpy, cmap, "#f2c828", WhitePixel(dpy, screen));
    g_app.col_meter_high = alloc_named_or_fallback(dpy, cmap, "#e84038", WhitePixel(dpy, screen));
    g_app.col_peak       = alloc_named_or_fallback(dpy, cmap, "#ffffff", WhitePixel(dpy, screen));
    g_app.col_accent     = alloc_named_or_fallback(dpy, cmap, "#58c4f4", WhitePixel(dpy, screen));

    /* ---------- Menu Bar ---------- */
    Widget menubar = XmCreateMenuBar(g_app.main_form, "menubar", NULL, 0);
    XtVaSetValues(menubar,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM, NULL);
    XtManageChild(menubar);

    /* File menu */
    Widget file_menu = XmCreatePulldownMenu(menubar, "fileMenu", NULL, 0);
    XmString f_xs = XmStringCreateLocalized("File");
    XtVaCreateManagedWidget("fileCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, f_xs, XmNmnemonic, 'F', XmNsubMenuId, file_menu, NULL);
    XmStringFree(f_xs);
    add_menu_item(file_menu, "miOpen", "Open Audio / MIDI File...", "Ctrl<Key>o", "Ctrl+O", on_open_file_cb, NULL);
    add_menu_item(file_menu, "miAddFile", "Add File to Playlist...", NULL, "L", on_add_file_cb, NULL);
    add_menu_item(file_menu, "miAddFolder", "Add Folder to Playlist...", NULL, NULL, on_add_folder_cb, NULL);
    XtVaCreateManagedWidget("sepF1", xmSeparatorWidgetClass, file_menu, NULL);
    add_menu_item(file_menu, "miDemo", "Load Demo Playlist: J.S. Bach Masterworks", NULL, NULL, on_pl_demo_cb, NULL);
    add_menu_item(file_menu, "miInfo", "Track Info...", "Ctrl<Key>i", "Ctrl+I", on_track_info_cb, NULL);
    XtVaCreateManagedWidget("sepF2", xmSeparatorWidgetClass, file_menu, NULL);
    add_menu_item(file_menu, "miExit", "Exit", "Ctrl<Key>q", "Ctrl+Q", on_quit_cb, NULL);

    /* Play menu */
    Widget play_menu = XmCreatePulldownMenu(menubar, "playMenu", NULL, 0);
    XmString p_xs = XmStringCreateLocalized("Play");
    XtVaCreateManagedWidget("playCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, p_xs, XmNmnemonic, 'P', XmNsubMenuId, play_menu, NULL);
    XmStringFree(p_xs);
    add_menu_item(play_menu, "miPrev", "Previous Track", NULL, "Z", on_prev_cb, NULL);
    add_menu_item(play_menu, "miPlay", "Play", NULL, "X", on_play_cb, NULL);
    add_menu_item(play_menu, "miPause", "Pause / Resume", NULL, "C", on_pause_cb, NULL);
    add_menu_item(play_menu, "miStop", "Stop", NULL, "V", on_stop_cb, NULL);
    add_menu_item(play_menu, "miNext", "Next Track", NULL, "B", on_next_cb, NULL);
    XtVaCreateManagedWidget("sepP1", xmSeparatorWidgetClass, play_menu, NULL);
    add_menu_item(play_menu, "miJump", "Jump to Track...", "Ctrl<Key>j", "J", on_jump_to_track_cb, NULL);

    /* View menu */
    Widget view_menu = XmCreatePulldownMenu(menubar, "viewMenu", NULL, 0);
    XmString v_xs = XmStringCreateLocalized("View");
    XtVaCreateManagedWidget("viewCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, v_xs, XmNmnemonic, 'V', XmNsubMenuId, view_menu, NULL);
    XmStringFree(v_xs);

    XmString eq_xs = XmStringCreateLocalized("10-Band Equalizer");
    XmString eq_acc = XmStringCreateLocalized("Ctrl+E");
    g_app.menu_toggle_eq = XtVaCreateManagedWidget("miEq", xmToggleButtonWidgetClass, view_menu,
                                                   XmNlabelString, eq_xs,
                                                   XmNset, g_app.show_eq ? True : False,
                                                   XmNaccelerator, "Ctrl<Key>e",
                                                   XmNacceleratorText, eq_acc, NULL);
    XmStringFree(eq_xs); XmStringFree(eq_acc);
    XtAddCallback(g_app.menu_toggle_eq, XmNvalueChangedCallback, on_toggle_eq_cb, NULL);

    XmString pl_xs = XmStringCreateLocalized("Playlist Editor");
    XmString pl_acc = XmStringCreateLocalized("Ctrl+P");
    g_app.menu_toggle_pl = XtVaCreateManagedWidget("miPl", xmToggleButtonWidgetClass, view_menu,
                                                   XmNlabelString, pl_xs,
                                                   XmNset, g_app.show_pl ? True : False,
                                                   XmNaccelerator, "Ctrl<Key>p",
                                                   XmNacceleratorText, pl_acc, NULL);
    XmStringFree(pl_xs); XmStringFree(pl_acc);
    XtAddCallback(g_app.menu_toggle_pl, XmNvalueChangedCallback, on_toggle_pl_cb, NULL);

    XtVaCreateManagedWidget("sepV1", xmSeparatorWidgetClass, view_menu, NULL);

    Widget vis_sub = XmCreatePulldownMenu(view_menu, "visSub", NULL, 0);
    XtVaSetValues(vis_sub, XmNradioBehavior, True, NULL);
    XmString vs_xs = XmStringCreateLocalized("Visualizer");
    XtVaCreateManagedWidget("visCascade", xmCascadeButtonWidgetClass, view_menu,
                            XmNlabelString, vs_xs, XmNsubMenuId, vis_sub, NULL);
    XmStringFree(vs_xs);
    const char *vis_names[3] = { "Spectrum Analyzer", "Stereo Oscilloscope", "Off" };
    for (int i = 0; i < 3; ++i) {
        XmString xs = XmStringCreateLocalized((char *)vis_names[i]);
        g_app.menu_vis_items[i] = XtVaCreateManagedWidget("visItem", xmToggleButtonWidgetClass, vis_sub,
                                                          XmNlabelString, xs,
                                                          XmNindicatorType, XmONE_OF_MANY,
                                                          XmNset, (int)g_app.vis_mode == i ? True : False, NULL);
        XmStringFree(xs);
        XtAddCallback(g_app.menu_vis_items[i], XmNvalueChangedCallback, on_menu_vis_cb, (XtPointer)(intptr_t)i);
    }

    XmString tr_xs = XmStringCreateLocalized("Show Remaining Time");
    g_app.menu_time_remaining = XtVaCreateManagedWidget("miTimeRem", xmToggleButtonWidgetClass, view_menu,
                                                        XmNlabelString, tr_xs,
                                                        XmNset, g_app.time_remaining ? True : False, NULL);
    XmStringFree(tr_xs);
    XtAddCallback(g_app.menu_time_remaining, XmNvalueChangedCallback, on_menu_time_rem_cb, NULL);

    /* Playlist menu */
    Widget pl_menu = XmCreatePulldownMenu(menubar, "plMenu", NULL, 0);
    XmString plm_xs = XmStringCreateLocalized("Playlist");
    XtVaCreateManagedWidget("plCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, plm_xs, XmNmnemonic, 'L', XmNsubMenuId, pl_menu, NULL);
    XmStringFree(plm_xs);
    add_menu_item(pl_menu, "miLoadPl", "Load Playlist (.m3u / .pls)...", NULL, NULL, on_load_list_cb, NULL);
    add_menu_item(pl_menu, "miSavePl", "Save Playlist (.m3u / .pls)...", NULL, NULL, on_save_list_cb, NULL);
    XtVaCreateManagedWidget("sepL1", xmSeparatorWidgetClass, pl_menu, NULL);

    Widget sort_sub = XmCreatePulldownMenu(pl_menu, "sortSub", NULL, 0);
    XmString sr_xs = XmStringCreateLocalized("Sort Playlist");
    XtVaCreateManagedWidget("sortCascade", xmCascadeButtonWidgetClass, pl_menu,
                            XmNlabelString, sr_xs, XmNsubMenuId, sort_sub, NULL);
    XmStringFree(sr_xs);
    add_menu_item(sort_sub, "miSortTitle", "By Title", NULL, NULL, on_pl_sort_cb, (XtPointer)CK_SORT_TITLE);
    add_menu_item(sort_sub, "miSortFile", "By Filename", NULL, NULL, on_pl_sort_cb, (XtPointer)CK_SORT_FILENAME);
    add_menu_item(sort_sub, "miSortPath", "By Path", NULL, NULL, on_pl_sort_cb, (XtPointer)CK_SORT_PATH);
    add_menu_item(sort_sub, "miSortDur", "By Duration", NULL, NULL, on_pl_sort_cb, (XtPointer)CK_SORT_DURATION);
    XtVaCreateManagedWidget("sepS1", xmSeparatorWidgetClass, sort_sub, NULL);
    add_menu_item(sort_sub, "miSortRev", "Reverse Order", NULL, NULL, on_pl_sort_cb, (XtPointer)CK_SORT_REVERSE);
    add_menu_item(sort_sub, "miSortRand", "Randomize Order", NULL, NULL, on_pl_sort_cb, (XtPointer)CK_SORT_RANDOMIZE);

    XtVaCreateManagedWidget("sepL2", xmSeparatorWidgetClass, pl_menu, NULL);
    add_menu_item(pl_menu, "miClearPl", "Clear Playlist", NULL, NULL, on_pl_clear_cb, NULL);

    /* Options menu */
    Widget opt_menu = XmCreatePulldownMenu(menubar, "optMenu", NULL, 0);
    XmString op_xs = XmStringCreateLocalized("Options");
    XtVaCreateManagedWidget("optCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, op_xs, XmNmnemonic, 'O', XmNsubMenuId, opt_menu, NULL);
    XmStringFree(op_xs);

    XmString sh_xs = XmStringCreateLocalized("Shuffle");
    g_app.menu_toggle_shuffle = XtVaCreateManagedWidget("miShuffle", xmToggleButtonWidgetClass, opt_menu,
                                                        XmNlabelString, sh_xs,
                                                        XmNset, g_app.playlist.shuffle ? True : False, NULL);
    XmStringFree(sh_xs);
    XtAddCallback(g_app.menu_toggle_shuffle, XmNvalueChangedCallback, on_toggle_shuffle_cb, NULL);

    Widget rep_sub = XmCreatePulldownMenu(opt_menu, "repSub", NULL, 0);
    XtVaSetValues(rep_sub, XmNradioBehavior, True, NULL);
    XmString rp_xs = XmStringCreateLocalized("Repeat");
    XtVaCreateManagedWidget("repCascade", xmCascadeButtonWidgetClass, opt_menu,
                            XmNlabelString, rp_xs, XmNsubMenuId, rep_sub, NULL);
    XmStringFree(rp_xs);
    const char *rep_names[3] = { "Off", "Repeat Playlist", "Repeat Track" };
    for (int i = 0; i < 3; ++i) {
        XmString xs = XmStringCreateLocalized((char *)rep_names[i]);
        g_app.menu_repeat_items[i] = XtVaCreateManagedWidget("repItem", xmToggleButtonWidgetClass, rep_sub,
                                                             XmNlabelString, xs,
                                                             XmNindicatorType, XmONE_OF_MANY,
                                                             XmNset, (int)g_app.playlist.repeat_mode == i ? True : False, NULL);
        XmStringFree(xs);
        XtAddCallback(g_app.menu_repeat_items[i], XmNvalueChangedCallback, on_menu_repeat_cb, (XtPointer)(intptr_t)i);
    }

    Widget xf_sub = XmCreatePulldownMenu(opt_menu, "xfSub", NULL, 0);
    XtVaSetValues(xf_sub, XmNradioBehavior, True, NULL);
    XmString xf_xs = XmStringCreateLocalized("Smooth Crossfade");
    XtVaCreateManagedWidget("xfCascade", xmCascadeButtonWidgetClass, opt_menu,
                            XmNlabelString, xf_xs, XmNsubMenuId, xf_sub, NULL);
    XmStringFree(xf_xs);
    const char *xf_names[3] = { "Off (Gapless)", "Short (1.5 s)", "Standard (4.0 s, Default)" };
    for (int i = 0; i < 3; ++i) {
        XmString xs = XmStringCreateLocalized((char *)xf_names[i]);
        g_app.menu_xfade_items[i] = XtVaCreateManagedWidget("xfItem", xmToggleButtonWidgetClass, xf_sub,
                                                            XmNlabelString, xs,
                                                            XmNindicatorType, XmONE_OF_MANY,
                                                            XmNset, (int)g_app.crossfade_mode == i ? True : False, NULL);
        XmStringFree(xs);
        XtAddCallback(g_app.menu_xfade_items[i], XmNvalueChangedCallback, on_menu_xfade_cb, (XtPointer)(intptr_t)i);
    }

    XtVaCreateManagedWidget("sepO1", xmSeparatorWidgetClass, opt_menu, NULL);
    add_menu_item(opt_menu, "miSoundCfg", "Sound & MIDI Settings...", NULL, NULL, on_open_sound_settings_cb, NULL);
    add_menu_item(opt_menu, "miMixer", "Audio Volume Mixer...", NULL, NULL, on_open_mixer_cb, NULL);

    /* Help menu */
    Widget help_menu = XmCreatePulldownMenu(menubar, "helpMenu", NULL, 0);
    XmString h_xs = XmStringCreateLocalized("Help");
    Widget help_cascade = XtVaCreateManagedWidget("helpCascade", xmCascadeButtonWidgetClass, menubar,
                                                  XmNlabelString, h_xs, XmNmnemonic, 'H',
                                                  XmNsubMenuId, help_menu, NULL);
    XmStringFree(h_xs);
    XtVaSetValues(menubar, XmNmenuHelpWidget, help_cascade, NULL);
    add_menu_item(help_menu, "miAbout", "About Audio Player...", NULL, NULL, on_about_cb, NULL);

    /* Probe render table for LCD text sizing */
    Widget ref_lbl = XtVaCreateWidget("lcdProbe", xmLabelWidgetClass, g_app.main_form, NULL);
    XmRenderTable probe_rt = NULL;
    XtVaGetValues(ref_lbl, XmNrenderTable, &probe_rt, NULL);
    if (probe_rt) g_app.lcd_rt = XmRenderTableCopy(probe_rt, NULL, 0);
    XmString pxs = XmStringCreateLocalized("Ag09:|/()");
    g_app.lcd_line_h = g_app.lcd_rt ? XmStringHeight(g_app.lcd_rt, pxs) : 16;
    if (g_app.lcd_line_h < 14) g_app.lcd_line_h = 16;
    XmStringFree(pxs);
    XtDestroyWidget(ref_lbl);

    /* ---------- Main Player Deck Form ---------- */
    g_app.deck_form = XtVaCreateManagedWidget("deckForm", xmFormWidgetClass, g_app.main_form,
                                              XmNtopAttachment, XmATTACH_WIDGET,
                                              XmNtopWidget, menubar,
                                              XmNtopOffset, 6,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNleftOffset, 8,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              XmNrightOffset, 8, NULL);

    Dimension lcd_h = (Dimension)(4 * (int)g_app.lcd_line_h + 3 * 4 + 18);
    if (lcd_h < 88) lcd_h = 88;
    g_app.lcd_frame = XtVaCreateManagedWidget("lcdFrame", xmFrameWidgetClass, g_app.deck_form,
                                              XmNshadowType, XmSHADOW_IN,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM, NULL);
    g_app.lcd_canvas = XtVaCreateManagedWidget("lcdCanvas", xmDrawingAreaWidgetClass, g_app.lcd_frame,
                                               XmNresizePolicy, XmRESIZE_NONE,
                                               XmNmarginWidth, 0,
                                               XmNmarginHeight, 0,
                                               XmNbackground, g_app.col_lcd_bg,
                                               XmNheight, lcd_h,
                                               XmNwidth, 560, NULL);
    XtAddCallback(g_app.lcd_canvas, XmNexposeCallback, on_lcd_expose_cb, NULL);
    XtAddCallback(g_app.lcd_canvas, XmNresizeCallback, on_lcd_expose_cb, NULL);
    XtAddCallback(g_app.lcd_canvas, XmNinputCallback, on_lcd_input_cb, NULL);

    /* Volume, Stereo Balance & [EQ] [PL] Row */
    Widget sliders_form = XtVaCreateManagedWidget("slidersForm", xmFormWidgetClass, g_app.deck_form,
                                                  XmNtopAttachment, XmATTACH_WIDGET,
                                                  XmNtopWidget, g_app.lcd_frame,
                                                  XmNtopOffset, 6,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  XmNrightAttachment, XmATTACH_FORM, NULL);

    XmString pl_bxs = XmStringCreateLocalized("PL");
    g_app.toggle_pl = XtVaCreateManagedWidget("btnPl", xmToggleButtonWidgetClass, sliders_form,
                                              XmNlabelString, pl_bxs,
                                              XmNindicatorOn, XmINDICATOR_NONE,
                                              XmNfillOnSelect, True,
                                              XmNshadowThickness, 2,
                                              XmNmarginWidth, 8,
                                              XmNmarginHeight, 2,
                                              XmNset, g_app.show_pl ? True : False,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM, NULL);
    XmStringFree(pl_bxs);
    XtAddCallback(g_app.toggle_pl, XmNvalueChangedCallback, on_toggle_pl_cb, NULL);

    XmString eq_bxs = XmStringCreateLocalized("EQ");
    g_app.toggle_eq = XtVaCreateManagedWidget("btnEq", xmToggleButtonWidgetClass, sliders_form,
                                              XmNlabelString, eq_bxs,
                                              XmNindicatorOn, XmINDICATOR_NONE,
                                              XmNfillOnSelect, True,
                                              XmNshadowThickness, 2,
                                              XmNmarginWidth, 8,
                                              XmNmarginHeight, 2,
                                              XmNset, g_app.show_eq ? True : False,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_WIDGET,
                                              XmNrightWidget, g_app.toggle_pl,
                                              XmNrightOffset, 4, NULL);
    XmStringFree(eq_bxs);
    XtAddCallback(g_app.toggle_eq, XmNvalueChangedCallback, on_toggle_eq_cb, NULL);

    XmString v_lxs = XmStringCreateLocalized("Vol:");
    Widget vol_lbl = XtVaCreateManagedWidget("volLbl", xmLabelWidgetClass, sliders_form,
                                             XmNlabelString, v_lxs,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNbottomAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM, NULL);
    XmStringFree(v_lxs);

    g_app.vol_scale = XtVaCreateManagedWidget("volScale", xmScaleWidgetClass, sliders_form,
                                              XmNorientation, XmHORIZONTAL,
                                              XmNminimum, 0, XmNmaximum, 100,
                                              XmNvalue, g_app.volume_percent,
                                              XmNshowValue, False,
                                              XmNscaleWidth, 160,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_WIDGET,
                                              XmNleftWidget, vol_lbl,
                                              XmNleftOffset, 4, NULL);
    XtAddCallback(g_app.vol_scale, XmNdragCallback, on_volume_cb, NULL);
    XtAddCallback(g_app.vol_scale, XmNvalueChangedCallback, on_volume_cb, NULL);

    XmString b_lxs = XmStringCreateLocalized("Bal:");
    Widget bal_lbl = XtVaCreateManagedWidget("balLbl", xmLabelWidgetClass, sliders_form,
                                             XmNlabelString, b_lxs,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNbottomAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_WIDGET,
                                             XmNleftWidget, g_app.vol_scale,
                                             XmNleftOffset, 12, NULL);
    XmStringFree(b_lxs);

    g_app.bal_scale = XtVaCreateManagedWidget("balScale", xmScaleWidgetClass, sliders_form,
                                              XmNorientation, XmHORIZONTAL,
                                              XmNminimum, -100, XmNmaximum, 100,
                                              XmNvalue, g_app.balance_percent,
                                              XmNshowValue, False,
                                              XmNscaleWidth, 110,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_WIDGET,
                                              XmNleftWidget, bal_lbl,
                                              XmNleftOffset, 4, NULL);
    XtAddCallback(g_app.bal_scale, XmNdragCallback, on_balance_cb, NULL);
    XtAddCallback(g_app.bal_scale, XmNvalueChangedCallback, on_balance_cb, NULL);

    /* Timeline Seek Scrubber */
    g_app.seek_scale = XtVaCreateManagedWidget("seekScale", xmScaleWidgetClass, g_app.deck_form,
                                               XmNorientation, XmHORIZONTAL,
                                               XmNminimum, 0, XmNmaximum, 1000,
                                               XmNvalue, 0,
                                               XmNshowValue, False,
                                               XmNtopAttachment, XmATTACH_WIDGET,
                                               XmNtopWidget, sliders_form,
                                               XmNtopOffset, 4,
                                               XmNleftAttachment, XmATTACH_FORM,
                                               XmNrightAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(g_app.seek_scale, XmNdragCallback, on_seek_drag_cb, NULL);
    XtAddCallback(g_app.seek_scale, XmNvalueChangedCallback, on_seek_changed_cb, NULL);

    /* Classic Winamp Transport Bar */
    Widget trans_form = XtVaCreateManagedWidget("transportForm", xmFormWidgetClass, g_app.deck_form,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, g_app.seek_scale,
                                                XmNtopOffset, 4,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                XmNbottomAttachment, XmATTACH_FORM, NULL);

    Widget trans_rc = XtVaCreateManagedWidget("transportRc", xmRowColumnWidgetClass, trans_form,
                                              XmNorientation, XmHORIZONTAL,
                                              XmNpacking, XmPACK_TIGHT,
                                              XmNspacing, 5,
                                              XmNmarginWidth, 0,
                                              XmNmarginHeight, 2,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_FORM, NULL);

    struct { const char *name; const char *lbl; XtCallbackProc cb; } tbtns[] = {
        { "btnPrev",  "|<<",     on_prev_cb },
        { "btnPlay",  "Play",    on_play_cb },
        { "btnPause", "Pause",   on_pause_cb },
        { "btnStop",  "Stop",    on_stop_cb },
        { "btnNext",  ">>|",     on_next_cb },
        { "btnOpen",  "Open...", on_open_file_cb }
    };
    for (size_t i = 0; i < sizeof(tbtns) / sizeof(tbtns[0]); ++i) {
        XmString xs = XmStringCreateLocalized((char *)tbtns[i].lbl);
        Widget b = XtVaCreateManagedWidget(tbtns[i].name, xmPushButtonWidgetClass, trans_rc,
                                           XmNlabelString, xs,
                                           XmNmarginWidth, 8,
                                           XmNmarginHeight, 4, NULL);
        XmStringFree(xs);
        XtAddCallback(b, XmNactivateCallback, tbtns[i].cb, NULL);
    }

    Widget mode_rc = XtVaCreateManagedWidget("modeRc", xmRowColumnWidgetClass, trans_form,
                                             XmNorientation, XmHORIZONTAL,
                                             XmNpacking, XmPACK_TIGHT,
                                             XmNspacing, 6,
                                             XmNmarginWidth, 0,
                                             XmNmarginHeight, 2,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNbottomAttachment, XmATTACH_FORM,
                                             XmNrightAttachment, XmATTACH_FORM, NULL);

    XmString sh_bxs = XmStringCreateLocalized("Shuffle");
    g_app.toggle_shuffle = XtVaCreateManagedWidget("toggleShuffle", xmToggleButtonWidgetClass, mode_rc,
                                                   XmNlabelString, sh_bxs,
                                                   XmNset, g_app.playlist.shuffle ? True : False, NULL);
    XmStringFree(sh_bxs);
    XtAddCallback(g_app.toggle_shuffle, XmNvalueChangedCallback, on_toggle_shuffle_cb, NULL);

    XmString rp_bxs = XmStringCreateLocalized(g_app.playlist.repeat_mode == CK_REPEAT_ONE ? "Rep 1" : "Repeat");
    g_app.toggle_repeat = XtVaCreateManagedWidget("toggleRepeat", xmToggleButtonWidgetClass, mode_rc,
                                                  XmNlabelString, rp_bxs,
                                                  XmNset, g_app.playlist.repeat_mode != CK_REPEAT_OFF ? True : False, NULL);
    XmStringFree(rp_bxs);
    XtAddCallback(g_app.toggle_repeat, XmNvalueChangedCallback, on_toggle_repeat_btn_cb, NULL);

    /* ---------- Collapsible 10-Band Graphic Equalizer Deck ---------- */
    g_app.eq_frame = XtVaCreateWidget("eqFrame", xmFrameWidgetClass, g_app.main_form,
                                      XmNshadowType, XmSHADOW_ETCHED_IN, NULL);
    Widget eq_form = XtVaCreateManagedWidget("eqForm", xmFormWidgetClass, g_app.eq_frame,
                                             XmNmarginWidth, 8, XmNmarginHeight, 6, NULL);

    Widget eq_top = XtVaCreateManagedWidget("eqTop", xmRowColumnWidgetClass, eq_form,
                                            XmNorientation, XmHORIZONTAL,
                                            XmNpacking, XmPACK_TIGHT,
                                            XmNspacing, 8,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_FORM, NULL);

    XmString eq_on_xs = XmStringCreateLocalized("EQ On");
    g_app.eq_toggle_on = XtVaCreateManagedWidget("eqToggleOn", xmToggleButtonWidgetClass, eq_top,
                                                 XmNlabelString, eq_on_xs,
                                                 XmNset, g_app.eq_enabled ? True : False, NULL);
    XmStringFree(eq_on_xs);
    XtAddCallback(g_app.eq_toggle_on, XmNvalueChangedCallback, on_eq_on_cb, NULL);

    Widget preset_pd = XmCreatePulldownMenu(eq_top, "eqPresetMenu", NULL, 0);
    int n_presets = ck_audio_eq_preset_count();
    for (int i = 0; i < n_presets; ++i) {
        const CkAudioEqPreset *p = ck_audio_eq_preset_get(i);
        add_menu_item(preset_pd, "eqPresetItem", p->name, NULL, NULL, on_eq_preset_cb, (XtPointer)(intptr_t)i);
    }
    XmString pr_xs = XmStringCreateLocalized("Preset:");
    Arg pargs[4];
    int pn = 0;
    XtSetArg(pargs[pn], XmNlabelString, pr_xs); pn++;
    XtSetArg(pargs[pn], XmNsubMenuId, preset_pd); pn++;
    Widget preset_opt = XmCreateOptionMenu(eq_top, "eqPresetOpt", pargs, pn);
    XmStringFree(pr_xs);
    XtManageChild(preset_opt);

    XmString rst_xs = XmStringCreateLocalized("Flat / Reset");
    Widget btn_rst = XtVaCreateManagedWidget("eqReset", xmPushButtonWidgetClass, eq_top,
                                             XmNlabelString, rst_xs,
                                             XmNmarginWidth, 8, NULL);
    XmStringFree(rst_xs);
    XtAddCallback(btn_rst, XmNactivateCallback, on_eq_preset_cb, (XtPointer)0);

    Widget eq_sliders = XtVaCreateManagedWidget("eqSliders", xmFormWidgetClass, eq_form,
                                                XmNfractionBase, 11,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, eq_top,
                                                XmNtopOffset, 6,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                XmNbottomAttachment, XmATTACH_FORM, NULL);

    for (int col = 0; col < 11; ++col) {
        Widget col_form = XtVaCreateManagedWidget("eqCol", xmFormWidgetClass, eq_sliders,
                                                  XmNtopAttachment, XmATTACH_FORM,
                                                  XmNbottomAttachment, XmATTACH_FORM,
                                                  XmNleftAttachment, XmATTACH_POSITION,
                                                  XmNleftPosition, col,
                                                  XmNrightAttachment, XmATTACH_POSITION,
                                                  XmNrightPosition, col + 1, NULL);

        const char *lbl_txt = (col == 0) ? "Pre" : CK_AUDIO_EQ_LABELS[col - 1];
        XmString lxs = XmStringCreateLocalized((char *)lbl_txt);
        Widget lbl = XtVaCreateManagedWidget("eqLbl", xmLabelWidgetClass, col_form,
                                             XmNlabelString, lxs,
                                             XmNbottomAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             XmNrightAttachment, XmATTACH_FORM, NULL);
        XmStringFree(lxs);

        int init_val = (col == 0) ? g_app.eq_preamp_tenths : g_app.eq_band_tenths[col - 1];
        Widget sc = XtVaCreateManagedWidget("eqScale", xmScaleWidgetClass, col_form,
                                            XmNorientation, XmVERTICAL,
                                            XmNminimum, -120, XmNmaximum, 120,
                                            XmNvalue, init_val,
                                            XmNshowValue, False,
                                            XmNscaleHeight, 92,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNbottomAttachment, XmATTACH_WIDGET,
                                            XmNbottomWidget, lbl,
                                            XmNbottomOffset, 2,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            XmNleftOffset, 10,
                                            XmNrightAttachment, XmATTACH_FORM,
                                            XmNrightOffset, 10, NULL);
        if (col == 0) {
            g_app.eq_preamp_scale = sc;
            XtAddCallback(sc, XmNdragCallback, on_eq_preamp_cb, NULL);
            XtAddCallback(sc, XmNvalueChangedCallback, on_eq_preamp_cb, NULL);
        } else {
            g_app.eq_band_scales[col - 1] = sc;
            XtAddCallback(sc, XmNdragCallback, on_eq_band_cb, (XtPointer)(intptr_t)(col - 1));
            XtAddCallback(sc, XmNvalueChangedCallback, on_eq_band_cb, (XtPointer)(intptr_t)(col - 1));
        }
    }

    /* ---------- Collapsible Playlist Editor Deck ---------- */
    g_app.pl_frame = XtVaCreateWidget("plFrame", xmFrameWidgetClass, g_app.main_form,
                                      XmNshadowType, XmSHADOW_ETCHED_IN, NULL);
    Widget pl_form = XtVaCreateManagedWidget("plForm", xmFormWidgetClass, g_app.pl_frame,
                                             XmNmarginWidth, 8, XmNmarginHeight, 6, NULL);

    Widget pl_hdr = XtVaCreateManagedWidget("plHdr", xmFormWidgetClass, pl_form,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_FORM, NULL);

    XmString pl_title_xs = XmStringCreateLocalized("Playlist");
    XtVaCreateManagedWidget("plTitleLbl", xmLabelWidgetClass, pl_hdr,
                            XmNlabelString, pl_title_xs,
                            XmNalignment, XmALIGNMENT_BEGINNING,
                            XmNtopAttachment, XmATTACH_FORM,
                            XmNbottomAttachment, XmATTACH_FORM,
                            XmNleftAttachment, XmATTACH_FORM, NULL);
    XmStringFree(pl_title_xs);

    XmString sum_xs = XmStringCreateLocalized("0 tracks  |  Total 00:00");
    g_app.pl_summary_label = XtVaCreateManagedWidget("plSummary", xmLabelWidgetClass, pl_hdr,
                                                     XmNlabelString, sum_xs,
                                                     XmNalignment, XmALIGNMENT_END,
                                                     XmNtopAttachment, XmATTACH_FORM,
                                                     XmNbottomAttachment, XmATTACH_FORM,
                                                     XmNrightAttachment, XmATTACH_FORM, NULL);
    XmStringFree(sum_xs);

    Widget pl_btns = XtVaCreateManagedWidget("plBtns", xmRowColumnWidgetClass, pl_form,
                                             XmNorientation, XmHORIZONTAL,
                                             XmNpacking, XmPACK_TIGHT,
                                             XmNspacing, 5,
                                             XmNmarginWidth, 0,
                                             XmNmarginHeight, 0,
                                             XmNbottomAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             XmNrightAttachment, XmATTACH_FORM, NULL);

    struct { const char *name; const char *lbl; XtCallbackProc cb; XtPointer cd; } pbtns[] = {
        { "plAdd",    "+ File",   on_add_file_cb,   NULL },
        { "plDir",    "+ Folder", on_add_folder_cb, NULL },
        { "plDemo",   "+ Bach",   on_pl_demo_cb,    NULL },
        { "plRem",    "- Rem",    on_pl_remove_cb,  NULL },
        { "plUp",     "Up",       on_pl_move_cb,    (XtPointer)(intptr_t)-1 },
        { "plDown",   "Down",     on_pl_move_cb,    (XtPointer)(intptr_t)1 },
        { "plLoad",   "Load...",  on_load_list_cb,  NULL },
        { "plSave",   "Save...",  on_save_list_cb,  NULL }
    };
    for (size_t i = 0; i < sizeof(pbtns) / sizeof(pbtns[0]); ++i) {
        XmString xs = XmStringCreateLocalized((char *)pbtns[i].lbl);
        Widget b = XtVaCreateManagedWidget(pbtns[i].name, xmPushButtonWidgetClass, pl_btns,
                                           XmNlabelString, xs,
                                           XmNmarginWidth, 7,
                                           XmNmarginHeight, 2, NULL);
        XmStringFree(xs);
        XtAddCallback(b, XmNactivateCallback, pbtns[i].cb, pbtns[i].cd);
    }

    Arg largs[6];
    int ln = 0;
    XtSetArg(largs[ln], XmNselectionPolicy, XmBROWSE_SELECT); ln++;
    XtSetArg(largs[ln], XmNvisibleItemCount, 10); ln++;
    XtSetArg(largs[ln], XmNscrollBarDisplayPolicy, XmAS_NEEDED); ln++;
    g_app.pl_list = XmCreateScrolledList(pl_form, "plList", largs, ln);
    XtVaSetValues(XtParent(g_app.pl_list),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, pl_hdr,
                  XmNtopOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, pl_btns,
                  XmNbottomOffset, 6, NULL);
    XtAddCallback(g_app.pl_list, XmNdefaultActionCallback, on_pl_default_action_cb, NULL);
    XtManageChild(g_app.pl_list);

    apply_collapsible_layout(false);

    /* Restore CDE session if applicable */
    bool restored_geom = false;
    if (session_load(g_app.toplevel, g_app.session_data)) {
        session_apply_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
        restored_geom = true;
        g_app.show_eq = session_data_get_int(g_app.session_data, "show_eq", g_app.show_eq ? 1 : 0) != 0;
        g_app.show_pl = session_data_get_int(g_app.session_data, "show_pl", g_app.show_pl ? 1 : 0) != 0;
        g_app.volume_percent = session_data_get_int(g_app.session_data, "volume", g_app.volume_percent);
        XmScaleSetValue(g_app.vol_scale, g_app.volume_percent);
        ck_audio_engine_set_volume(g_app.engine, g_app.volume_percent);
        apply_collapsible_layout(false);
    }

    XtRealizeWidget(g_app.toplevel);

    /* Measure deck heights for smooth collapsible resizing */
    {
        Position dy = 0;
        Dimension dh = 0;
        XtVaGetValues(g_app.deck_form, XmNy, &dy, XmNheight, &dh, NULL);
        g_app.base_h = (Dimension)(dy + dh + 10);
        if (g_app.base_h < 210) g_app.base_h = 210;
        g_app.eq_h = 158;
        g_app.pl_default_h = 240;
        g_app.saved_pl_h = g_app.pl_default_h;

        XtVaSetValues(g_app.toplevel, XmNminWidth, 560, XmNminHeight, (int)g_app.base_h, NULL);
        if (!restored_geom) {
            apply_collapsible_layout(true);
        }
    }

    /* Flicker-free canvas attributes */
    {
        XSetWindowAttributes swa;
        swa.bit_gravity = NorthWestGravity;
        swa.background_pixmap = None;
        if (g_app.lcd_canvas && XtIsRealized(g_app.lcd_canvas)) {
            XChangeWindowAttributes(dpy, XtWindow(g_app.lcd_canvas),
                                    CWBitGravity | CWBackPixmap, &swa);
        }
    }

    /* Static symbolic icon */
    {
        int iw = 48, ih = 48;
        query_wm_icon_size(dpy, &iw, &ih);
        about_set_window_icon_from_xpm(g_app.toplevel, iw <= 32 ? ck_audio_m_pm : ck_audio_l_pm);
    }

    /* Singleton IPC & WM protocol hooks */
    g_app.atom_singleton    = XInternAtom(dpy, CK_AUDIO_SINGLETON_ATOM, False);
    g_app.atom_client       = XInternAtom(dpy, CK_AUDIO_CLIENT_ATOM, False);
    g_app.atom_open_file    = XInternAtom(dpy, CK_AUDIO_OPEN_ATOM, False);
    g_app.atom_enqueue_file = XInternAtom(dpy, CK_AUDIO_ENQUEUE_ATOM, False);
    g_app.atom_open_path    = XInternAtom(dpy, CK_AUDIO_PATH_ATOM, False);
    g_app.atom_reload_midi  = XInternAtom(dpy, CK_MIDI_RELOAD_ATOM, False);
    {
        unsigned long marker = 1UL;
        XChangeProperty(dpy, XtWindow(g_app.toplevel), g_app.atom_client,
                        XA_CARDINAL, 32, PropModeReplace, (const unsigned char *)&marker, 1);
    }
    if (!force_new_window) {
        XSetSelectionOwner(dpy, g_app.atom_singleton, XtWindow(g_app.toplevel), CurrentTime);
    }
    XtAddEventHandler(g_app.toplevel, StructureNotifyMask | NoEventMask, True, toplevel_event_handler, NULL);
    XtAddEventHandler(g_app.toplevel, KeyPressMask, False, toplevel_key_handler, NULL);
    init_midi_config_listener();

    Atom wm_delete = XmInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_delete, on_quit_cb, NULL);
    Atom wm_save = XmInternAtom(dpy, "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_save, on_save_yourself_cb, NULL);

    /* Populate initial playlist: CLI args -> --demo -> saved playlist -> bundled Bach Masterworks */
    if (initial_file_count > 0) {
        for (int i = 0; i < initial_file_count; ++i) {
            open_or_enqueue_path(initial_files[i], enqueue_flag || i > 0);
        }
    } else if (load_demo_flag) {
        load_demo_playlist(true);
    } else {
        char saved_pl[PATH_MAX] = {0};
        bool loaded_saved = false;
        config_build_path(saved_pl, sizeof(saved_pl), CK_AUDIO_PLAYLIST_FILE);
        if (saved_pl[0] && access(saved_pl, R_OK) == 0) {
            loaded_saved = ck_playlist_load_file(&g_app.playlist, saved_pl, true);
        }
        if (loaded_saved && g_app.playlist.count > 0) {
            int saved_idx = config_read_int(CK_AUDIO_CONF, "current_index", 0);
            if (saved_idx < 0 || (size_t)saved_idx >= g_app.playlist.count) saved_idx = 0;
            play_playlist_index(saved_idx, false, false);
        } else {
            /* First launch: pre-load the 10-track J.S. Bach Masterworks demo playlist */
            load_demo_playlist(false);
        }
    }

    g_app.ui_timer = XtAppAddTimeOut(g_app.app_ctx, UI_TICK_MS, ui_timer_cb, NULL);
    XtAppMainLoop(g_app.app_ctx);
    return 0;
}
