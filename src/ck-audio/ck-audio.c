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
#include <X11/XF86keysym.h>
#include <Xm/CascadeB.h>
#include <Xm/DialogS.h>
#include <Xm/DrawingA.h>
#include <Xm/DropSMgr.h>
#include <Xm/DropTrans.h>
#include <Xm/FileSB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/MessageB.h>
#include <Xm/Notebook.h>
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
#include <math.h>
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
#include "audio_mpris.h"
#include "playlist.h"
#include "icons/ck-audio.l.pm"
#include "icons/ck-audio.m.pm"

#define CK_AUDIO_CONF           "ck-audio.conf"
#define CK_AUDIO_PLAYLIST_FILE  "ck-audio.m3u"
#define CK_AUDIO_EQ_PRESET_FILE "ck-audio.eq"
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
    Widget menu_xfade_items[4];
    Widget menu_vis_items[3];
    Widget menu_time_remaining;
    Widget menu_toggle_replaygain;
    Widget menu_toggle_icon_art;

    /* Collapsible 10-Band Interactive Graphic Equalizer */
    Widget eq_frame;
    Widget eq_toggle_on;
    Widget eq_preset_menu;
    Widget eq_preset_opt;
    Widget eq_btn_del_preset;
    Widget eq_canvas;
    Pixmap eq_backbuf;
    Dimension eq_buf_w;
    Dimension eq_buf_h;
    GC eq_gc;
    int eq_drag_col;            /* -1 = none, 0 = preamp, 1..10 = band 0..9 */
    int eq_last_click_col;
    Time eq_last_click_time;
    int eq_slider_top;
    int eq_slider_bot;
    int eq_col_w;
    int eq_col_x0;
    CkAudioCustomEqPreset custom_eq[CK_AUDIO_MAX_CUSTOM_EQ];
    int custom_eq_count;
    int active_custom_eq;       /* -1 if builtin/modified */
    bool eq_updating;

    /* Track Info dialog + Embedded Album Art canvas */
    Widget info_dlg;
    Widget info_text;
    Widget info_art_canvas;
    uint8_t art_rgb[128 * 128 * 3];
    int art_w;
    int art_h;
    bool has_art_cache;
    char art_cached_path[PATH_MAX];

    /* Demos & Radio tabbed dialog */
    Widget demos_dlg;
    Widget demos_notebook;
    Widget demos_info_btn;
    Widget demos_credits_dlg;
    Widget demos_credits_text;
    Widget demos_list;
    Widget demos_desc_label;
    Widget radio_list;
    Widget radio_desc_label;

    /* Open URL dialog */
    Widget url_dlg;
    Widget url_field;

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
    bool replaygain_enabled;
    bool icon_album_art;
    CkCrossfadeMode crossfade_mode;

    /* Playback, Playlist & MPRIS2 state */
    CkMidiConfig midi_cfg;
    CkAudioEngine *engine;
    CkAudioMpris *mpris;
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
    char prev_icon_name[128];
    char playlist_name[128];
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
    Atom atom_xdnd_aware;
    Atom atom_xdnd_enter;
    Atom atom_xdnd_position;
    Atom atom_xdnd_status;
    Atom atom_xdnd_drop;
    Atom atom_xdnd_selection;
    Atom atom_xdnd_finished;
    Atom atom_xdnd_action_copy;
    Atom atom_uri_list;
    Atom atom_resource_mgr;
    Atom atom_customize_data;
    Window xdnd_source_win;
    bool xdnd_has_uri_list;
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

static bool resolve_named_demo_playlist_path(const char *fname, char *out_path, size_t out_len)
{
    if (!fname || !fname[0]) return false;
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
    config_write_int(CK_AUDIO_CONF, "replaygain", g_app.replaygain_enabled ? 1 : 0);
    config_write_int(CK_AUDIO_CONF, "icon_album_art", g_app.icon_album_art ? 1 : 0);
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

static void refresh_art_cache_if_needed(const CkAudioLiveState *st)
{
    if (!st || !st->has_track || !st->has_album_art) {
        g_app.has_art_cache = false;
        g_app.art_cached_path[0] = '\0';
        return;
    }
    if (g_app.has_art_cache && strcmp(g_app.art_cached_path, st->path) == 0) {
        return;
    }
    int aw = 0, ah = 0;
    if (ck_audio_engine_copy_album_art(g_app.engine, g_app.art_rgb, sizeof(g_app.art_rgb), &aw, &ah)) {
        g_app.art_w = aw;
        g_app.art_h = ah;
        g_app.has_art_cache = true;
        snprintf(g_app.art_cached_path, sizeof(g_app.art_cached_path), "%s", st->path);
    } else {
        g_app.has_art_cache = false;
        g_app.art_cached_path[0] = '\0';
    }
}

static void draw_rgb24_scaled(Display *dpy, Drawable drw, GC gc,
                              const uint8_t *rgb, int sw, int sh,
                              int dx, int dy, int dw, int dh)
{
    if (!dpy || !rgb || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
    int screen = DefaultScreen(dpy);
    Visual *vis = DefaultVisual(dpy, screen);
    int depth = DefaultDepth(dpy, screen);
    XImage *img = XCreateImage(dpy, vis, (unsigned int)depth, ZPixmap, 0,
                               (char *)calloc((size_t)dw * (size_t)dh, 4u),
                               (unsigned int)dw, (unsigned int)dh, 32, 0);
    if (!img) return;

    for (int y = 0; y < dh; ++y) {
        int sy = (y * sh) / dh;
        if (sy >= sh) sy = sh - 1;
        for (int x = 0; x < dw; ++x) {
            int sx = (x * sw) / dw;
            if (sx >= sw) sx = sw - 1;
            const uint8_t *p = rgb + ((size_t)sy * (size_t)sw + (size_t)sx) * 3u;
            unsigned long r = p[0], g = p[1], b = p[2];
            unsigned long px = ((r << 16) & vis->red_mask) |
                               ((g << 8)  & vis->green_mask) |
                               (b         & vis->blue_mask);
            XPutPixel(img, x, y, px);
        }
    }
    XPutImage(dpy, drw, gc, img, 0, 0, dx, dy, (unsigned int)dw, (unsigned int)dh);
    XDestroyImage(img);
}

static void set_playlist_name_from_path(const char *path)
{
    if (!path || !path[0]) {
        g_app.playlist_name[0] = '\0';
        return;
    }
    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
    if (strcasecmp(base, "bach-masterworks.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "J.S. Bach");
        return;
    }
    if (strcasecmp(base, "smetana-masterworks.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "B. Smetana");
        return;
    }
    if (strcasecmp(base, "mozart-masterworks.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "W.A. Mozart");
        return;
    }
    if (strcasecmp(base, "japan-yatsuhashi-kengyo.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "Y. Kengyo");
        return;
    }
    if (strcasecmp(base, "japan-rentaro-taki.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "R. Taki");
        return;
    }
    if (strcasecmp(base, "japan-classical-tradition.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "Japan Trad.");
        return;
    }
    if (strcasecmp(base, "china-abing.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "Abing");
        return;
    }
    if (strcasecmp(base, "china-liu-tianhua.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "Liu Tianhua");
        return;
    }
    if (strcasecmp(base, "china-classical-tradition.m3u") == 0) {
        snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "China Trad.");
        return;
    }
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%.*s", (int)(sizeof(tmp) - 1), base);
    char *dot = strrchr(tmp, '.');
    if (dot && (strcasecmp(dot, ".m3u") == 0 || strcasecmp(dot, ".m3u8") == 0 ||
                strcasecmp(dot, ".pls") == 0)) {
        *dot = '\0';
    }
    for (char *p = tmp; *p; ++p) {
        if (*p == '_' || *p == '-') *p = ' ';
    }
    snprintf(g_app.playlist_name, sizeof(g_app.playlist_name), "%s", tmp);
}

static void build_icon_title(const CkAudioLiveState *st, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    if (g_app.playlist.count > 1) {
        int idx = (g_app.playlist.current_index >= 0 ? g_app.playlist.current_index + 1 : 1);
        if (g_app.playlist_name[0]) {
            snprintf(out, out_sz, "%d/%zu %.80s", idx, g_app.playlist.count, g_app.playlist_name);
        } else {
            const char *t = (st && st->stream_title[0]) ? st->stream_title :
                            (st && st->title[0]) ? st->title : "";
            if (t[0]) snprintf(out, out_sz, "%d/%zu %.80s", idx, g_app.playlist.count, t);
            else snprintf(out, out_sz, "%d/%zu", idx, g_app.playlist.count);
        }
    } else {
        const char *t = (st && st->stream_title[0]) ? st->stream_title :
                        (st && st->title[0]) ? st->title : "Audio Player";
        snprintf(out, out_sz, "%.*s", (int)(out_sz - 1), t);
    }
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

    refresh_art_cache_if_needed(st);

    if (g_app.icon_album_art && g_app.has_art_cache && g_app.art_w > 0 && g_app.art_h > 0) {
        draw_rgb24_scaled(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                          g_app.art_rgb, g_app.art_w, g_app.art_h,
                          lay.margin, lay.bars_top,
                          target_w - 2 * lay.margin, lay.bars_height);
    } else {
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
    char icon_title[128];
    build_icon_title(st, icon_title, sizeof(icon_title));
    if (!g_app.icon_cache_valid || strcmp(g_app.prev_icon_name, icon_title) != 0) {
        XtVaSetValues(g_app.toplevel, XmNiconName, icon_title, NULL);
        snprintf(g_app.prev_icon_name, sizeof(g_app.prev_icon_name), "%s", icon_title);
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
        if (st->is_stream) {
            snprintf(dur_s, sizeof(dur_s), "LIVE");
        } else {
            format_mm_ss(st->duration_us, dur_s, sizeof(dur_s));
        }
        int tnum = g_app.playlist.current_index >= 0 ? (g_app.playlist.current_index + 1) : 1;
        const char *disp_title = st->stream_title[0] ? st->stream_title : st->title;
        snprintf(line1, sizeof(line1), "%d. %.240s  [%s]", tnum, disp_title, dur_s);

        const char *ch_word = st->channels == 1 ? "Mono" : "Stereo";
        char rate_str[32];
        if (st->sample_rate > 0) snprintf(rate_str, sizeof(rate_str), "%.1f kHz", (double)st->sample_rate / 1000.0);
        else snprintf(rate_str, sizeof(rate_str), "48.0 kHz");

        const char *xf_badge = st->xfade_adaptive_midi ? "  |  MIDI SYNC"
                             : (st->xfade_active ? "  |  XFADE" : "");
        char rg_badge[24] = {0};
        if (st->replaygain_enabled && fabs(st->replaygain_db) >= 0.1) {
            snprintf(rg_badge, sizeof(rg_badge), "  |  RG %+.1f", st->replaygain_db);
        }
        if (st->is_midi) {
            snprintf(line2, sizeof(line2), "[%s]   %.0f BPM   |   %s   |   %s%s",
                     st->format_badge[0] ? st->format_badge : "MIDI",
                     st->current_bpm > 0 ? st->current_bpm : 120.0,
                     rate_str, ch_word, xf_badge);
        } else if (st->is_stream) {
            snprintf(line2, sizeof(line2), "[LIVE %s]   %d kbps   |   %s   |   %s",
                     st->format_badge[0] ? st->format_badge : "STREAM",
                     st->bitrate_kbps > 0 ? st->bitrate_kbps : 128,
                     rate_str, ch_word);
        } else {
            snprintf(line2, sizeof(line2), "[%s]   %d kbps   |   %s   |   %s%s%s",
                     st->format_badge[0] ? st->format_badge : "AUDIO",
                     st->bitrate_kbps > 0 ? st->bitrate_kbps : 128,
                     rate_str, ch_word, rg_badge, xf_badge);
        }

        if (st->last_error[0]) {
            snprintf(line3, sizeof(line3), "Error: %s", st->last_error);
        } else {
            const char *sw = st->playing ? (st->paused ? "Paused" : "Playing") : "Stopped";
            snprintf(line3, sizeof(line3), "%s  -  %s", sw, st->backend_label);
        }

        const char *sub = (st->is_stream && st->title[0]) ? st->title
                          : (st->artist[0] ? st->artist : "CK Core Audio Player");
        snprintf(line4, sizeof(line4), "%.160s   |   Track %d / %zu",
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

static double audio_dpi_scale(Display *dpy);
static void set_vis_mode(CkVisMode mode);
static void set_time_remaining(bool rem);

static void adjust_volume_delta(int delta)
{
    int nv = g_app.volume_percent + delta;
    if (nv < 0) nv = 0;
    if (nv > 100) nv = 100;
    if (nv == g_app.volume_percent) return;
    g_app.volume_percent = nv;
    if (g_app.vol_scale) XmScaleSetValue(g_app.vol_scale, nv);
    ck_audio_engine_set_volume(g_app.engine, nv);
    save_app_config();
}

static void on_lcd_input_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmDrawingAreaCallbackStruct *cbs = (XmDrawingAreaCallbackStruct *)call_data;
    if (!cbs || !cbs->event || cbs->event->type != ButtonPress) return;
    XButtonEvent *bev = &cbs->event->xbutton;
    if (bev->button == Button4) {
        adjust_volume_delta(5);
        return;
    }
    if (bev->button == Button5) {
        adjust_volume_delta(-5);
        return;
    }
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

static bool load_named_demo_playlist(const char *m3u_name, bool autoplay)
{
    char demo_m3u[PATH_MAX];
    if (!resolve_named_demo_playlist_path(m3u_name, demo_m3u, sizeof(demo_m3u))) {
        return false;
    }
    if (!ck_playlist_load_file(&g_app.playlist, demo_m3u, true)) {
        return false;
    }
    set_playlist_name_from_path(demo_m3u);
    refresh_playlist_widget();
    save_user_playlist();
    if (g_app.playlist.count > 0) {
        play_playlist_index(0, autoplay, false);
    }
    return true;
}

static bool load_demo_playlist(bool autoplay)
{
    return load_named_demo_playlist("bach-masterworks.m3u", autoplay);
}

static void open_or_enqueue_path(const char *path, bool enqueue)
{
    if (!path || !path[0]) return;
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        int before = (int)g_app.playlist.count;
        if (!enqueue) {
            ck_playlist_clear(&g_app.playlist);
            set_playlist_name_from_path(path);
        }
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
        if (!enqueue) set_playlist_name_from_path(path);
        refresh_playlist_widget();
        save_user_playlist();
        if (!enqueue && g_app.playlist.count > 0) {
            play_playlist_index(0, true, false);
        }
        return;
    }

    if (!enqueue) {
        ck_playlist_clear(&g_app.playlist);
        g_app.playlist_name[0] = '\0';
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
        unsigned int min_cw = (unsigned int)(560.0 * audio_dpi_scale(dpy));
        unsigned int def_cw = (unsigned int)(620.0 * audio_dpi_scale(dpy));
        unsigned int cw = def_cw, ch = 0, bw = 0, depth = 0;
        if (!XGetGeometry(dpy, win, &rr, &gx, &gy, &cw, &ch, &bw, &depth) || cw < min_cw) cw = def_cw;

        XtVaSetValues(g_app.toplevel, XmNallowShellResize, True, NULL);
        XtVaSetValues(g_app.toplevel, XmNwidth, (Dimension)cw, XmNheight, target_h, NULL);
        XResizeWindow(dpy, win, cw, (unsigned int)target_h);
        XFlush(dpy);
        XtVaSetValues(g_app.toplevel, XmNallowShellResize, False, NULL);
    }

    save_app_config();
}

/* ---------- Mode & DSP Setters ---------- */

static double audio_dpi_scale(Display *dpy)
{
    const char *dpi_str = dpy ? XGetDefault(dpy, "Xft", "dpi") : NULL;
    double dpi = dpi_str ? atof(dpi_str) : 96.0;
    if (dpi < 72.0 || dpi > 384.0) dpi = 96.0;
    double s = dpi / 96.0;
    return s < 1.0 ? 1.0 : s;
}

static XtEventDispatchProc g_prev_prop_dispatch = NULL;
static Atom g_theme_state_atom = None;
static XtIntervalId g_audio_theme_timer = 0;

static void audio_theme_timer_cb(XtPointer cd, XtIntervalId *id)
{
    (void)cd;
    (void)id;
    g_audio_theme_timer = 0;
    if (!g_app.toplevel || !XtIsRealized(g_app.toplevel) || !g_app.deck_form) return;
    Position dy = 0;
    Dimension dh = 0;
    XtWidgetGeometry pref;
    memset(&pref, 0, sizeof(pref));
    XtQueryGeometry(g_app.deck_form, NULL, &pref);
    XtVaGetValues(g_app.deck_form, XmNy, &dy, XmNheight, &dh, NULL);
    Dimension use_h = pref.height > dh ? pref.height : dh;
    Dimension new_base = (Dimension)(dy + use_h + 10);
    if (new_base < 210) new_base = 210;
    if (new_base != g_app.base_h) {
        g_app.base_h = new_base;
        XtVaSetValues(g_app.toplevel, XmNminHeight, (int)g_app.base_h, NULL);
        apply_collapsible_layout(true);
    }
}

static Boolean audio_property_dispatcher(XEvent *ev)
{
    Boolean handled = False;
    if (g_prev_prop_dispatch) handled = g_prev_prop_dispatch(ev);
    if (ev && ev->type == PropertyNotify && g_app.toplevel && g_app.app_ctx &&
        ev->xproperty.window == DefaultRootWindow(XtDisplay(g_app.toplevel)) &&
        ((g_theme_state_atom != None && ev->xproperty.atom == g_theme_state_atom) ||
         ev->xproperty.atom == XA_RESOURCE_MANAGER)) {
        if (g_audio_theme_timer) XtRemoveTimeOut(g_audio_theme_timer);
        g_audio_theme_timer = XtAppAddTimeOut(g_app.app_ctx, 180, audio_theme_timer_cb, NULL);
    }
    return handled;
}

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
    if (mode < CK_CROSSFADE_OFF || mode > CK_CROSSFADE_ADAPTIVE) {
        mode = CK_CROSSFADE_ADAPTIVE;
    }
    g_app.crossfade_mode = mode;
    ck_audio_engine_set_crossfade(g_app.engine, mode);
    for (int i = 0; i < 4; ++i) {
        if (g_app.menu_xfade_items[i]) {
            XmToggleButtonSetState(g_app.menu_xfade_items[i], (i == (int)mode) ? True : False, False);
        }
    }
    save_app_config();
}

static void draw_eq_canvas(void);

static void sync_eq_widgets_from_state(void)
{
    g_app.eq_updating = true;
    if (g_app.eq_toggle_on) XmToggleButtonSetState(g_app.eq_toggle_on, g_app.eq_enabled ? True : False, False);
    if (g_app.eq_btn_del_preset) XtSetSensitive(g_app.eq_btn_del_preset, g_app.active_custom_eq >= 0 ? True : False);
    g_app.eq_updating = false;
    draw_eq_canvas();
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
    if (g_app.show_eq) draw_eq_canvas();
    render_dynamic_icon(st);
    if (g_app.mpris) {
        ck_audio_mpris_update(g_app.mpris, st, g_app.volume_percent,
                              g_app.playlist.shuffle, g_app.playlist.repeat_mode);
        ck_audio_mpris_poll(g_app.mpris);
    }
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

static void on_menu_replaygain_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (!cbs) return;
    g_app.replaygain_enabled = cbs->set ? true : false;
    ck_audio_engine_set_replaygain(g_app.engine, g_app.replaygain_enabled);
    draw_lcd_canvas();
    save_app_config();
}

static void on_menu_icon_art_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (!cbs) return;
    g_app.icon_album_art = cbs->set ? true : false;
    g_app.icon_cache_valid = false;
    render_dynamic_icon(&g_app.last_state);
    save_app_config();
}

/* ---------- Interactive Custom EQ Bars, Response Curve & Custom Presets ---------- */

static void draw_eq_canvas(void)
{
    if (!g_app.show_eq || !g_app.eq_canvas || !XtIsRealized(g_app.eq_canvas)) return;
    Display *dpy = XtDisplay(g_app.eq_canvas);
    Window win = XtWindow(g_app.eq_canvas);
    int screen = DefaultScreen(dpy);

    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.eq_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 200 || h < 110) return;

    if (!g_app.eq_gc) g_app.eq_gc = XCreateGC(dpy, win, 0, NULL);
    if (g_app.eq_backbuf == None || w > g_app.eq_buf_w || h > g_app.eq_buf_h) {
        Dimension aw = w > 1280 ? w : 1280;
        Dimension ah = h > 320 ? h : 320;
        Pixmap nb = XCreatePixmap(dpy, win, aw, ah, (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.eq_backbuf != None) XFreePixmap(dpy, g_app.eq_backbuf);
        g_app.eq_backbuf = nb;
        g_app.eq_buf_w = aw;
        g_app.eq_buf_h = ah;
    }

    const CkAudioLiveState *st = &g_app.last_state;

    /* Match the surrounding Motif EQ panel's exact active CDE palette colors */
    Pixel eq_bg = g_app.col_bg;
    Pixel eq_fg = g_app.col_fg;
    Pixel eq_ts = g_app.col_top_shadow;
    Pixel eq_bs = g_app.col_bot_shadow;
    XtVaGetValues(g_app.eq_canvas,
                  XmNbackground, &eq_bg,
                  XmNforeground, &eq_fg,
                  XmNtopShadowColor, &eq_ts,
                  XmNbottomShadowColor, &eq_bs, NULL);

    /* Outer Motif background */
    XSetForeground(dpy, g_app.eq_gc, eq_bg);
    XFillRectangle(dpy, g_app.eq_backbuf, g_app.eq_gc, 0, 0, w, h);

    /* Top section: Live Frequency-Response Curve Box */
    int pad_x = 8;
    int curve_x = pad_x;
    int curve_y = 2;
    int curve_w = (int)w - 2 * pad_x;
    int curve_h = 40;

    XSetForeground(dpy, g_app.eq_gc, g_app.col_lcd_bg);
    XFillRectangle(dpy, g_app.eq_backbuf, g_app.eq_gc, curve_x, curve_y,
                   (unsigned int)curve_w, (unsigned int)curve_h);
    XSetForeground(dpy, g_app.eq_gc, eq_bs);
    XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, curve_x, curve_y, curve_x + curve_w - 1, curve_y);
    XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, curve_x, curve_y, curve_x, curve_y + curve_h - 1);
    XSetForeground(dpy, g_app.eq_gc, eq_ts);
    XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, curve_x, curve_y + curve_h - 1, curve_x + curve_w - 1, curve_y + curve_h - 1);
    XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, curve_x + curve_w - 1, curve_y, curve_x + curve_w - 1, curve_y + curve_h - 1);

    /* 0 dB center gridline */
    int zero_y = curve_y + curve_h / 2;
    XSetForeground(dpy, g_app.eq_gc, g_app.col_lcd_dim);
    XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, curve_x + 2, zero_y, curve_x + curve_w - 3, zero_y);

    /* Plot smooth composite biquad curve from 40 Hz to 18 kHz (log scale) */
    int n_pts = curve_w - 6;
    if (n_pts > 4 && n_pts <= 1280) {
        XPoint pts[1280];
        double log_lo = log10(40.0);
        double log_hi = log10(18000.0);
        for (int i = 0; i < n_pts; ++i) {
            double frac = (double)i / (double)(n_pts - 1);
            double freq = pow(10.0, log_lo + frac * (log_hi - log_lo));
            double db = g_app.eq_enabled ? ck_audio_engine_eval_eq_db(g_app.engine, freq) : 0.0;
            if (db > 13.0) db = 13.0;
            if (db < -13.0) db = -13.0;
            int py = zero_y - (int)(db * ((double)(curve_h - 6) / 26.0));
            if (py < curve_y + 2) py = curve_y + 2;
            if (py > curve_y + curve_h - 3) py = curve_y + curve_h - 3;
            pts[i].x = (short)(curve_x + 3 + i);
            pts[i].y = (short)py;
        }
        XSetForeground(dpy, g_app.eq_gc, g_app.eq_enabled ? g_app.col_accent : g_app.col_lcd_dim);
        XDrawLines(dpy, g_app.eq_backbuf, g_app.eq_gc, pts, n_pts, CoordModeOrigin);
    }

    /* Lower section: 11 Interactive Custom EQ Columns (Pre + 10 bands) */
    int cols = 11;
    int col_area_w = (int)w - 2 * pad_x;
    int col_w = col_area_w / cols;
    if (col_w < 24) col_w = 24;
    int col_x0 = pad_x + (col_area_w - col_w * cols) / 2;
    int line_h = g_app.lcd_line_h > 0 ? (int)g_app.lcd_line_h : 15;
    int val_y = curve_y + curve_h + 3;
    int slider_top = val_y + line_h + 1;
    int slider_bot = (int)h - line_h - 4;
    if (slider_bot < slider_top + 36) slider_bot = slider_top + 36;

    g_app.eq_col_x0 = col_x0;
    g_app.eq_col_w = col_w;
    g_app.eq_slider_top = slider_top;
    g_app.eq_slider_bot = slider_bot;

    int track_h = slider_bot - slider_top;
    int track_w = col_w > 34 ? 18 : 14;
    int thumb_h = 10;
    int thumb_w = track_w + 6;

    for (int col = 0; col < cols; ++col) {
        int cx = col_x0 + col * col_w;
        int center_x = cx + col_w / 2;
        int tx = center_x - track_w / 2;

        int tenths = (col == 0) ? g_app.eq_preamp_tenths : g_app.eq_band_tenths[col - 1];
        double db = (double)tenths / 10.0;

        /* Live numeric dB readout above bar */
        char db_str[16];
        if (tenths == 0) snprintf(db_str, sizeof(db_str), "0.0");
        else snprintf(db_str, sizeof(db_str), "%+.1f", db);

        XSetForeground(dpy, g_app.eq_gc, eq_fg);
        XmString vxs = XmStringCreateLocalized(db_str);
        XmStringDraw(dpy, g_app.eq_backbuf, g_app.lcd_rt, vxs, g_app.eq_gc,
                     (Position)cx, (Position)val_y, (Dimension)col_w,
                     XmALIGNMENT_CENTER, XmSTRING_DIRECTION_L_TO_R, NULL);
        XmStringFree(vxs);

        /* Recessed dark vertical bar trough */
        XSetForeground(dpy, g_app.eq_gc, g_app.col_lcd_bg);
        XFillRectangle(dpy, g_app.eq_backbuf, g_app.eq_gc, tx, slider_top,
                       (unsigned int)track_w, (unsigned int)track_h);
        XSetForeground(dpy, g_app.eq_gc, eq_bs);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, tx, slider_top, tx + track_w - 1, slider_top);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, tx, slider_top, tx, slider_bot - 1);
        XSetForeground(dpy, g_app.eq_gc, eq_ts);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, tx, slider_bot - 1, tx + track_w - 1, slider_bot - 1);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, tx + track_w - 1, slider_top, tx + track_w - 1, slider_bot - 1);

        /* Live real-time band energy meter rising inside the bar trough! */
        int energy_pct = 0;
        if (col == 0) {
            energy_pct = ((int)st->vis.vu_left + (int)st->vis.vu_right) / 2;
        } else {
            energy_pct = (int)st->vis.eq_levels[col - 1];
        }
        int seg_h = 3, seg_gap = 1, stride = seg_h + seg_gap;
        int inner_h = track_h - 4;
        int max_segs = (inner_h + seg_gap) / stride;
        if (max_segs < 1) max_segs = 1;
        int lit = (energy_pct * max_segs + 50) / 100;
        for (int s = 0; s < lit; ++s) {
            int sy = slider_bot - 2 - (s + 1) * stride + seg_gap;
            if (sy < slider_top + 2) break;
            Pixel scol = g_app.col_meter_low;
            if (s >= (max_segs * 4) / 5) scol = g_app.col_meter_high;
            else if (s >= (max_segs * 3) / 5) scol = g_app.col_meter_mid;
            XSetForeground(dpy, g_app.eq_gc, scol);
            XFillRectangle(dpy, g_app.eq_backbuf, g_app.eq_gc,
                           tx + 2, sy, (unsigned int)(track_w - 4), (unsigned int)seg_h);
        }

        /* 0 dB center tick marks beside the trough */
        int mid_y = slider_top + track_h / 2;
        XSetForeground(dpy, g_app.eq_gc, eq_bs);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, tx - 3, mid_y, tx - 1, mid_y);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, tx + track_w, mid_y, tx + track_w + 2, mid_y);

        /* Interactive 3D Motif-beveled draggable fader thumb */
        double norm = (120.0 - (double)tenths) / 240.0; /* +12 dB at top, -12 dB at bottom */
        int thumb_y = slider_top + (int)(norm * (double)(track_h - thumb_h));
        int thumb_x = center_x - thumb_w / 2;

        XSetForeground(dpy, g_app.eq_gc, eq_bg);
        XFillRectangle(dpy, g_app.eq_backbuf, g_app.eq_gc, thumb_x, thumb_y,
                       (unsigned int)thumb_w, (unsigned int)thumb_h);
        XSetForeground(dpy, g_app.eq_gc, eq_ts);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, thumb_x, thumb_y, thumb_x + thumb_w - 1, thumb_y);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, thumb_x, thumb_y, thumb_x, thumb_y + thumb_h - 1);
        XSetForeground(dpy, g_app.eq_gc, eq_bs);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, thumb_x, thumb_y + thumb_h - 1, thumb_x + thumb_w - 1, thumb_y + thumb_h - 1);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc, thumb_x + thumb_w - 1, thumb_y, thumb_x + thumb_w - 1, thumb_y + thumb_h - 1);

        /* Center grip line on thumb */
        XSetForeground(dpy, g_app.eq_gc, g_app.eq_enabled ? eq_bs : eq_fg);
        XDrawLine(dpy, g_app.eq_backbuf, g_app.eq_gc,
                  thumb_x + 3, thumb_y + thumb_h / 2,
                  thumb_x + thumb_w - 4, thumb_y + thumb_h / 2);

        /* Frequency label underneath */
        const char *flbl = (col == 0) ? "Pre" : CK_AUDIO_EQ_LABELS[col - 1];
        XSetForeground(dpy, g_app.eq_gc, eq_fg);
        XmString fxs = XmStringCreateLocalized((char *)flbl);
        XmStringDraw(dpy, g_app.eq_backbuf, g_app.lcd_rt, fxs, g_app.eq_gc,
                     (Position)cx, (Position)(slider_bot + 2), (Dimension)col_w,
                     XmALIGNMENT_CENTER, XmSTRING_DIRECTION_L_TO_R, NULL);
        XmStringFree(fxs);
    }

    XCopyArea(dpy, g_app.eq_backbuf, win, g_app.eq_gc, 0, 0, w, h, 0, 0);
}

static void eq_set_col_tenths(int col, int tenths, bool auto_enable)
{
    if (tenths < -120) tenths = -120;
    if (tenths > 120) tenths = 120;
    if (col == 0) {
        g_app.eq_preamp_tenths = tenths;
        ck_audio_engine_set_eq_preamp(g_app.engine, (double)tenths / 10.0);
    } else if (col >= 1 && col <= CK_AUDIO_EQ_BANDS) {
        g_app.eq_band_tenths[col - 1] = tenths;
        ck_audio_engine_set_eq_band(g_app.engine, col - 1, (double)tenths / 10.0);
    }
    if (auto_enable && !g_app.eq_enabled) {
        g_app.eq_enabled = true;
        ck_audio_engine_set_eq_enabled(g_app.engine, true);
        if (g_app.eq_toggle_on) XmToggleButtonSetState(g_app.eq_toggle_on, True, False);
    }
    g_app.active_custom_eq = -1;
    if (g_app.eq_btn_del_preset) XtSetSensitive(g_app.eq_btn_del_preset, False);
    draw_eq_canvas();
}

static int eq_tenths_from_y(int y)
{
    int top = g_app.eq_slider_top + 5;
    int bot = g_app.eq_slider_bot - 5;
    if (bot <= top) return 0;
    double norm = (double)(y - top) / (double)(bot - top);
    if (norm < 0.0) norm = 0.0;
    if (norm > 1.0) norm = 1.0;
    int tenths = (int)lrint(120.0 - norm * 240.0);
    if (tenths > -6 && tenths < 6) tenths = 0; /* gentle 0 dB center detent */
    return tenths;
}

static void on_eq_canvas_expose_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    draw_eq_canvas();
}

static void on_eq_canvas_input_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmDrawingAreaCallbackStruct *cbs = (XmDrawingAreaCallbackStruct *)call_data;
    if (!cbs || !cbs->event) return;

    if (cbs->event->type == ButtonPress) {
        XButtonEvent *bev = &cbs->event->xbutton;
        if (g_app.eq_col_w <= 0) return;
        int col = (bev->x - g_app.eq_col_x0) / g_app.eq_col_w;
        if (col < 0 || col >= 11) return;

        if (bev->button == Button4 || bev->button == Button5) {
            int cur = (col == 0) ? g_app.eq_preamp_tenths : g_app.eq_band_tenths[col - 1];
            eq_set_col_tenths(col, cur + (bev->button == Button4 ? 10 : -10), true);
            save_app_config();
            return;
        }
        if (bev->button == Button1) {
            /* Double-click snaps band back to 0.0 dB */
            if (col == g_app.eq_last_click_col && (bev->time - g_app.eq_last_click_time) < 350) {
                eq_set_col_tenths(col, 0, false);
                g_app.eq_drag_col = -1;
                g_app.eq_last_click_col = -1;
                save_app_config();
                return;
            }
            g_app.eq_last_click_col = col;
            g_app.eq_last_click_time = bev->time;
            if (bev->y >= g_app.eq_slider_top - 8 && bev->y <= g_app.eq_slider_bot + 8) {
                g_app.eq_drag_col = col;
                eq_set_col_tenths(col, eq_tenths_from_y(bev->y), true);
            }
        }
    } else if (cbs->event->type == ButtonRelease) {
        if (g_app.eq_drag_col >= 0) {
            g_app.eq_drag_col = -1;
            save_app_config();
        }
    }
}

static void on_eq_canvas_motion_eh(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w; (void)cd;
    *cont = True;
    if (!event || event->type != MotionNotify || g_app.eq_drag_col < 0) return;
    eq_set_col_tenths(g_app.eq_drag_col, eq_tenths_from_y(event->xmotion.y), true);
}

static void on_eq_on_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    if (g_app.eq_updating) return;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (!cbs) return;
    g_app.eq_enabled = cbs->set ? true : false;
    ck_audio_engine_set_eq_enabled(g_app.engine, g_app.eq_enabled);
    draw_eq_canvas();
    save_app_config();
}

static void on_eq_preset_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)call_data;
    int idx = (int)(intptr_t)cd;
    int n_builtin = ck_audio_eq_preset_count();
    if (idx < n_builtin) {
        const CkAudioEqPreset *p = ck_audio_eq_preset_get(idx);
        g_app.eq_preamp_tenths = (int)lrint(p->preamp_db * 10.0);
        for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
            g_app.eq_band_tenths[i] = (int)lrint(p->band_db[i] * 10.0);
        }
        g_app.active_custom_eq = -1;
        if (idx != 0) g_app.eq_enabled = true;
    } else {
        int cidx = idx - n_builtin;
        if (cidx >= 0 && cidx < g_app.custom_eq_count) {
            const CkAudioCustomEqPreset *cp = &g_app.custom_eq[cidx];
            g_app.eq_preamp_tenths = (int)lrint(cp->preamp_db * 10.0);
            for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
                g_app.eq_band_tenths[i] = (int)lrint(cp->band_db[i] * 10.0);
            }
            g_app.active_custom_eq = cidx;
            g_app.eq_enabled = true;
        }
    }
    apply_eq_to_engine();
    sync_eq_widgets_from_state();
    save_app_config();
}

static void save_custom_eq_file(void)
{
    char path[PATH_MAX] = {0};
    config_build_path(path, sizeof(path), CK_AUDIO_EQ_PRESET_FILE);
    if (path[0]) {
        ck_audio_custom_eq_save(path, g_app.custom_eq, g_app.custom_eq_count);
    }
}

static Widget add_menu_item(Widget menu, const char *name, const char *label,
                            const char *accel, const char *accel_text,
                            XtCallbackProc cb, XtPointer cd);

static void rebuild_eq_preset_menu(void)
{
    if (!g_app.eq_preset_menu) return;
    WidgetList children = NULL;
    Cardinal nchildren = 0;
    XtVaGetValues(g_app.eq_preset_menu, XmNchildren, &children, XmNnumChildren, &nchildren, NULL);
    for (Cardinal i = 0; i < nchildren; ++i) {
        XtDestroyWidget(children[i]);
    }
    int n_builtin = ck_audio_eq_preset_count();
    for (int i = 0; i < n_builtin; ++i) {
        const CkAudioEqPreset *p = ck_audio_eq_preset_get(i);
        add_menu_item(g_app.eq_preset_menu, "eqPresetItem", p->name, NULL, NULL,
                      on_eq_preset_cb, (XtPointer)(intptr_t)i);
    }
    if (g_app.custom_eq_count > 0) {
        XtVaCreateManagedWidget("eqPresetSep", xmSeparatorWidgetClass, g_app.eq_preset_menu, NULL);
        for (int i = 0; i < g_app.custom_eq_count; ++i) {
            add_menu_item(g_app.eq_preset_menu, "eqCustomItem", g_app.custom_eq[i].name, NULL, NULL,
                          on_eq_preset_cb, (XtPointer)(intptr_t)(n_builtin + i));
        }
    }
}

static void on_eq_save_preset_ok_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)call_data;
    Widget field = (Widget)cd;
    char *name = field ? XmTextFieldGetString(field) : NULL;
    if (name && name[0]) {
        /* Sanitize '|' delimiter */
        for (char *p = name; *p; ++p) if (*p == '|') *p = '-';
        int slot = -1;
        for (int i = 0; i < g_app.custom_eq_count; ++i) {
            if (strcasecmp(g_app.custom_eq[i].name, name) == 0) { slot = i; break; }
        }
        if (slot < 0 && g_app.custom_eq_count < CK_AUDIO_MAX_CUSTOM_EQ) {
            slot = g_app.custom_eq_count++;
        }
        if (slot >= 0) {
            snprintf(g_app.custom_eq[slot].name, sizeof(g_app.custom_eq[slot].name), "%s", name);
            g_app.custom_eq[slot].preamp_db = (double)g_app.eq_preamp_tenths / 10.0;
            for (int b = 0; b < CK_AUDIO_EQ_BANDS; ++b) {
                g_app.custom_eq[slot].band_db[b] = (double)g_app.eq_band_tenths[b] / 10.0;
            }
            g_app.active_custom_eq = slot;
            save_custom_eq_file();
            rebuild_eq_preset_menu();
            sync_eq_widgets_from_state();
        }
    }
    if (name) XtFree(name);
    if (field && XtParent(field)) XtUnmanageChild(XtParent(field));
}

static void on_unmanage_client_cb(Widget w, XtPointer cd, XtPointer call_data);

static void on_eq_save_preset_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    static Widget dlg = NULL;
    static Widget field = NULL;
    if (!dlg) {
        Widget shell = XmCreateDialogShell(g_app.toplevel, "saveEqShell", NULL, 0);
        XtVaSetValues(shell, XmNtitle, "Save Custom EQ Preset", NULL);
        dlg = XtVaCreateWidget("saveEqForm", xmFormWidgetClass, shell,
                               XmNmarginWidth, 10, XmNmarginHeight, 10,
                               XmNwidth, 320, NULL);
        XmString lxs = XmStringCreateLocalized("Preset name:");
        Widget lbl = XtVaCreateManagedWidget("saveEqLbl", xmLabelWidgetClass, dlg,
                                             XmNlabelString, lxs,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM, NULL);
        XmStringFree(lxs);
        field = XtVaCreateManagedWidget("saveEqField", xmTextFieldWidgetClass, dlg,
                                        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, lbl, XmNtopOffset, 4,
                                        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
        XmString cxs = XmStringCreateLocalized("Cancel");
        Widget bc = XtVaCreateManagedWidget("saveEqCancel", xmPushButtonWidgetClass, dlg,
                                            XmNlabelString, cxs, XmNmarginWidth, 10,
                                            XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, field, XmNtopOffset, 8,
                                            XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment, XmATTACH_FORM, NULL);
        XmStringFree(cxs);
        XtAddCallback(bc, XmNactivateCallback, on_unmanage_client_cb, dlg);
        XmString sxs = XmStringCreateLocalized("Save");
        Widget bs = XtVaCreateManagedWidget("saveEqOk", xmPushButtonWidgetClass, dlg,
                                            XmNlabelString, sxs, XmNmarginWidth, 12,
                                            XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, field, XmNtopOffset, 8,
                                            XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, bc, XmNrightOffset, 8,
                                            XmNbottomAttachment, XmATTACH_FORM, NULL);
        XmStringFree(sxs);
        XtAddCallback(bs, XmNactivateCallback, on_eq_save_preset_ok_cb, field);
        XtAddCallback(field, XmNactivateCallback, on_eq_save_preset_ok_cb, field);
    }
    XmTextFieldSetString(field, "");
    XtManageChild(dlg);
    XmProcessTraversal(field, XmTRAVERSE_CURRENT);
}

static void on_eq_delete_preset_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    int idx = g_app.active_custom_eq;
    if (idx < 0 || idx >= g_app.custom_eq_count) return;
    if (idx + 1 < g_app.custom_eq_count) {
        memmove(&g_app.custom_eq[idx], &g_app.custom_eq[idx + 1],
                (size_t)(g_app.custom_eq_count - idx - 1) * sizeof(CkAudioCustomEqPreset));
    }
    g_app.custom_eq_count--;
    g_app.active_custom_eq = -1;
    save_custom_eq_file();
    rebuild_eq_preset_menu();
    sync_eq_widgets_from_state();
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
    if (!g_app.pl_list) return;
    int *pos_list = NULL;
    int pos_count = 0;
    if (XmListGetSelectedPos(g_app.pl_list, &pos_list, &pos_count) && pos_count > 0 && pos_list) {
        int *indices = (int *)malloc((size_t)pos_count * sizeof(int));
        if (indices) {
            for (int i = 0; i < pos_count; ++i) indices[i] = pos_list[i] - 1;
            if (ck_playlist_remove_many(&g_app.playlist, indices, (size_t)pos_count) > 0) {
                refresh_playlist_widget();
                save_user_playlist();
            }
            free(indices);
        }
        XtFree((char *)pos_list);
    }
}

static void on_pl_key_eh(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w; (void)cd;
    *cont = True;
    if (!event || event->type != KeyPress) return;
    KeySym ks = XLookupKeysym(&event->xkey, 0);
    if (ks == XK_Delete || ks == XK_BackSpace) {
        on_pl_remove_cb(NULL, NULL, NULL);
        *cont = False;
    }
}

static void on_seek_wheel_eh(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w; (void)cd;
    *cont = True;
    if (!event || event->type != ButtonPress) return;
    if (event->xbutton.button != Button4 && event->xbutton.button != Button5) return;
    if (!g_app.last_state.has_track || g_app.last_state.is_stream) return;
    int64_t delta = (event->xbutton.button == Button4) ? 5000000LL : -5000000LL;
    int64_t target = (int64_t)g_app.last_state.position_us + delta;
    if (target < 0) target = 0;
    ck_audio_engine_seek_us(g_app.engine, (uint64_t)target);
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

/* ---------- Open URL / Stream Dialog (Ctrl+U) ---------- */

static void open_url_action(bool enqueue)
{
    if (!g_app.url_field) return;
    char *url = XmTextFieldGetString(g_app.url_field);
    if (url) {
        char *p = url;
        while (*p == ' ' || *p == '\t') ++p;
        if (p[0]) {
            open_or_enqueue_path(p, enqueue);
        }
        XtFree(url);
    }
    if (g_app.url_dlg) XtUnmanageChild(g_app.url_dlg);
}

static void on_url_play_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    open_url_action(false);
}

static void on_url_enqueue_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    open_url_action(true);
}

static void on_open_url_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (!g_app.url_dlg) {
        Widget shell = XmCreateDialogShell(g_app.toplevel, "openUrlShell", NULL, 0);
        XtVaSetValues(shell, XmNtitle, "Open URL / Internet Radio Stream", NULL);
        g_app.url_dlg = XtVaCreateWidget("urlForm", xmFormWidgetClass, shell,
                                         XmNmarginWidth, 10, XmNmarginHeight, 10,
                                         XmNwidth, 480, NULL);
        XmString lxs = XmStringCreateLocalized("Stream URL (HTTP/HTTPS Icecast, Shoutcast, .m3u, .pls):");
        Widget lbl = XtVaCreateManagedWidget("urlLbl", xmLabelWidgetClass, g_app.url_dlg,
                                             XmNlabelString, lxs,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM, NULL);
        XmStringFree(lxs);

        g_app.url_field = XtVaCreateManagedWidget("urlField", xmTextFieldWidgetClass, g_app.url_dlg,
                                                  XmNtopAttachment, XmATTACH_WIDGET,
                                                  XmNtopWidget, lbl, XmNtopOffset, 6,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  XmNrightAttachment, XmATTACH_FORM, NULL);
        XtAddCallback(g_app.url_field, XmNactivateCallback, on_url_play_cb, NULL);

        XmString cxs = XmStringCreateLocalized("Cancel");
        Widget bc = XtVaCreateManagedWidget("urlCancel", xmPushButtonWidgetClass, g_app.url_dlg,
                                            XmNlabelString, cxs, XmNmarginWidth, 10,
                                            XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.url_field, XmNtopOffset, 10,
                                            XmNrightAttachment, XmATTACH_FORM,
                                            XmNbottomAttachment, XmATTACH_FORM, NULL);
        XmStringFree(cxs);
        XtAddCallback(bc, XmNactivateCallback, on_unmanage_client_cb, g_app.url_dlg);

        XmString exs = XmStringCreateLocalized("Add to Playlist");
        Widget be = XtVaCreateManagedWidget("urlEnq", xmPushButtonWidgetClass, g_app.url_dlg,
                                            XmNlabelString, exs, XmNmarginWidth, 10,
                                            XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.url_field, XmNtopOffset, 10,
                                            XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, bc, XmNrightOffset, 8,
                                            XmNbottomAttachment, XmATTACH_FORM, NULL);
        XmStringFree(exs);
        XtAddCallback(be, XmNactivateCallback, on_url_enqueue_cb, NULL);

        XmString pxs = XmStringCreateLocalized("Play Now");
        Widget bp = XtVaCreateManagedWidget("urlPlay", xmPushButtonWidgetClass, g_app.url_dlg,
                                            XmNlabelString, pxs, XmNmarginWidth, 12,
                                            XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.url_field, XmNtopOffset, 10,
                                            XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, be, XmNrightOffset, 8,
                                            XmNbottomAttachment, XmATTACH_FORM, NULL);
        XmStringFree(pxs);
        XtAddCallback(bp, XmNactivateCallback, on_url_play_cb, NULL);
    }
    XmTextFieldSetString(g_app.url_field, "https://");
    XtManageChild(g_app.url_dlg);
    XmProcessTraversal(g_app.url_field, XmTRAVERSE_CURRENT);
}

/* ---------- Demos & Curated Independent Internet Radio Tabbed Dialog ---------- */

typedef struct {
    const char *m3u_file;
    const char *label;
    const char *description;
} CkDemoPlaylistEntry;

static const CkDemoPlaylistEntry CK_DEMO_PLAYLISTS[9] = {
    {
        "bach-masterworks.m3u",
        "[Germany]  J.S. Bach - Baroque Masterworks (10 MIDI Tracks)",
        "Germany (1685-1750): Prelude BWV 846, Minuets, Inventions, Air, Jesu Joy, Toccata in D Minor."
    },
    {
        "smetana-masterworks.m3u",
        "[Czechia]  Bedrich Smetana - Romantic Masterworks (7 MIDI Tracks)",
        "Czechia (1824-1884): Vltava (Die Moldau) with live river tempo/meter shifts, Vysehrad & Bartered Bride."
    },
    {
        "mozart-masterworks.m3u",
        "[Austria]  W.A. Mozart - Classical Masterworks (9 MIDI Tracks)",
        "Austria (1756-1791): Eine kleine Nachtmusik, Turkish March, Sym. 40, Figaro, Clarinet Adagio & Requiem."
    },
    {
        "japan-yatsuhashi-kengyo.m3u",
        "[Japan]    Yatsuhashi Kengyo - Koto Masterworks (3 MIDI Tracks)",
        "Japan (1614-1685): Rokudan no Shirabe, Midare & Hachidan no Shirabe (Koto & Shakuhachi)."
    },
    {
        "japan-rentaro-taki.m3u",
        "[Japan]    Rentaro Taki - Meiji Classical Works (4 MIDI Tracks)",
        "Japan (1879-1903): Kojo no Tsuki (Moon over the Ruined Castle), Hana, Hakone Hachi-ri & Minuet."
    },
    {
        "japan-classical-tradition.m3u",
        "[Japan]    Edo & Heian Classical Tradition (4 MIDI Tracks)",
        "Japan (Heian/Edo): Sakura Sakura, Etenraku (Gagaku court music), Kuroda Bushi & Edo Komoriuta."
    },
    {
        "china-abing.m3u",
        "[China]    Abing (Hua Yanjun) - Erhu & Pipa Masterworks (4 MIDI Tracks)",
        "China (1893-1950): Erquan Yingyue (Moon Reflected on Second Spring), Ting Song, Han Chun Feng Qu & Da Lang Tao Sha."
    },
    {
        "china-liu-tianhua.m3u",
        "[China]    Liu Tianhua - Erhu Classical Works (4 MIDI Tracks)",
        "China (1895-1932): Liang Xiao, Kong Shan Niao Yu (Birds in Empty Mountain), Bing Zhong Yin & Guang Ming Xing."
    },
    {
        "china-classical-tradition.m3u",
        "[China]    Tang / Ming / Qing Classical Tradition (4 MIDI Tracks)",
        "China (Tang/Ming/Qing): Chun Jiang Hua Yue Ye (Moonlit River in Spring), Mo Li Hua, Gao Shan Liu Shui & Yu Zhou Chang Wan."
    }
};

#define CK_DEMO_PLAYLIST_COUNT 9

static void update_demos_desc(int sel_pos_1based)
{
    if (!g_app.demos_desc_label) return;
    int idx = sel_pos_1based - 1;
    if (idx >= 0 && idx < CK_DEMO_PLAYLIST_COUNT) {
        set_label_text(g_app.demos_desc_label, CK_DEMO_PLAYLISTS[idx].description);
    }
}

static void update_radio_desc(int sel_pos_1based)
{
    if (!g_app.radio_desc_label) return;
    int ridx = sel_pos_1based - 1;
    if (ridx >= 0 && ridx < ck_audio_radio_station_count()) {
        const CkRadioStation *rs = ck_audio_radio_station_get(ridx);
        char desc[320];
        snprintf(desc, sizeof(desc), "%s  -  %s", rs->genre, rs->description);
        set_label_text(g_app.radio_desc_label, desc);
    }
}

static void on_demos_select_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs) update_demos_desc(cbs->item_position);
}

static void on_radio_select_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs) update_radio_desc(cbs->item_position);
}

static void activate_demos_selection(bool enqueue)
{
    int cur_page = 1;
    if (g_app.demos_notebook) {
        XtVaGetValues(g_app.demos_notebook, XmNcurrentPageNumber, &cur_page, NULL);
    }

    if (cur_page == 1) {
        if (!g_app.demos_list) return;
        int *pos = NULL;
        int cnt = 0;
        int sel = 1;
        if (XmListGetSelectedPos(g_app.demos_list, &pos, &cnt) && cnt > 0 && pos) {
            sel = pos[0];
            XtFree((char *)pos);
        }
        int idx = sel - 1;
        if (idx >= 0 && idx < CK_DEMO_PLAYLIST_COUNT) {
            const char *m3u_name = CK_DEMO_PLAYLISTS[idx].m3u_file;
            if (enqueue) {
                char demo_m3u[PATH_MAX];
                if (resolve_named_demo_playlist_path(m3u_name, demo_m3u, sizeof(demo_m3u))) {
                    ck_playlist_load_file(&g_app.playlist, demo_m3u, false);
                    refresh_playlist_widget();
                    save_user_playlist();
                }
            } else {
                load_named_demo_playlist(m3u_name, true);
            }
        }
    } else {
        if (!g_app.radio_list) return;
        int *pos = NULL;
        int cnt = 0;
        int sel = 1;
        if (XmListGetSelectedPos(g_app.radio_list, &pos, &cnt) && cnt > 0 && pos) {
            sel = pos[0];
            XtFree((char *)pos);
        }
        int ridx = sel - 1;
        if (ridx >= 0 && ridx < ck_audio_radio_station_count()) {
            const CkRadioStation *rs = ck_audio_radio_station_get(ridx);
            if (!enqueue) {
                ck_playlist_clear(&g_app.playlist);
                g_app.playlist_name[0] = '\0';
            }
            int idx = ck_playlist_add_file(&g_app.playlist, rs->url, rs->name, -1);
            refresh_playlist_widget();
            save_user_playlist();
            if (idx >= 0 && !enqueue) {
                play_playlist_index(idx, true, false);
            }
        }
    }
    if (!enqueue && g_app.demos_dlg) XtUnmanageChild(g_app.demos_dlg);
}

static void on_demos_play_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    activate_demos_selection(false);
}

static void on_demos_add_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    activate_demos_selection(true);
}

static void on_demos_page_changed_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd;
    XmNotebookCallbackStruct *cbs = (XmNotebookCallbackStruct *)call_data;
    if (g_app.demos_info_btn && cbs) {
        XtSetSensitive(g_app.demos_info_btn, cbs->page_number == 1 ? True : False);
    }
}

static void on_demos_info_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (!g_app.demos_credits_dlg) {
        Widget shell = XmCreateDialogShell(g_app.toplevel, "demosCreditsShell", NULL, 0);
        XtVaSetValues(shell, XmNtitle, "Demo Playlist Audio Sources & Licenses", NULL);
        g_app.demos_credits_dlg = XtVaCreateWidget("demosCreditsForm", xmFormWidgetClass, shell,
                                                   XmNmarginWidth, 10, XmNmarginHeight, 10,
                                                   XmNwidth, 620, XmNheight, 440, NULL);

        XmString cxs = XmStringCreateLocalized("Close");
        Widget bc = XtVaCreateManagedWidget("creditsClose", xmPushButtonWidgetClass, g_app.demos_credits_dlg,
                                            XmNlabelString, cxs, XmNmarginWidth, 12,
                                            XmNbottomAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_FORM, NULL);
        XmStringFree(cxs);
        XtAddCallback(bc, XmNactivateCallback, on_unmanage_client_cb, g_app.demos_credits_dlg);

        Arg targs[8];
        int tn = 0;
        XtSetArg(targs[tn], XmNeditMode, XmMULTI_LINE_EDIT); tn++;
        XtSetArg(targs[tn], XmNeditable, False); tn++;
        XtSetArg(targs[tn], XmNcursorPositionVisible, False); tn++;
        XtSetArg(targs[tn], XmNwordWrap, True); tn++;
        XtSetArg(targs[tn], XmNscrollHorizontal, False); tn++;
        XtSetArg(targs[tn], XmNscrollVertical, True); tn++;
        g_app.demos_credits_text = XmCreateScrolledText(g_app.demos_credits_dlg, "creditsText", targs, tn);
        XtVaSetValues(XtParent(g_app.demos_credits_text),
                      XmNtopAttachment, XmATTACH_FORM,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_WIDGET,
                      XmNbottomWidget, bc, XmNbottomOffset, 8, NULL);
        XtManageChild(g_app.demos_credits_text);
    }

    char credits_path[PATH_MAX] = {0};
    char *buf = NULL;
    if (resolve_named_demo_playlist_path("CREDITS.md", credits_path, sizeof(credits_path))) {
        FILE *fp = fopen(credits_path, "rb");
        if (fp) {
            if (fseek(fp, 0, SEEK_END) == 0) {
                long sz = ftell(fp);
                if (sz > 0 && sz < 262144) {
                    rewind(fp);
                    buf = (char *)malloc((size_t)sz + 1u);
                    if (buf) {
                        size_t rd = fread(buf, 1u, (size_t)sz, fp);
                        buf[rd] = '\0';
                    }
                }
            }
            fclose(fp);
        }
    }

    if (buf && buf[0]) {
        XmTextSetString(g_app.demos_credits_text, buf);
    } else {
        XmTextSetString(g_app.demos_credits_text,
            "CK Core Audio Player - Demo Playlist Sources & Licenses\n\n"
            "All underlying musical compositions are in the Public Domain worldwide.\n\n"
            "1. Mutopia Project (https://www.mutopiaproject.org/):\n"
            "   - Public Domain full scores: Bach BWV 846 (#5), Anh. 114 (#75), Anh. 115 (#76),\n"
            "     BWV 779 (#61), BWV 784 (#59), BWV 996 (#1743), BWV 565 (#1780);\n"
            "     Mozart K. 525 (#900), K. 331 (#108), K. 622 (#1635), K. 626 Dies Irae (#364).\n"
            "   - CC-BY-SA 3.0 (https://creativecommons.org/licenses/by-sa/3.0/), unmodified:\n"
            "     Bach BWV 772 (#40, Maintainer: Jeff Covey),\n"
            "     Bach BWV 1068 Air (#242, Maintainer: Jeff Covey),\n"
            "     Mozart K. 545 Sonata Facile (#998, Maintainer: Alejandro Sierra).\n\n"
            "2. CK Core Clean-Room MIDI Encodings (CC0 1.0 Public Domain):\n"
            "   - Smetana, remaining Mozart/Bach tracks, Japan (Yatsuhashi Kengyo,\n"
            "     Rentaro Taki, Edo/Heian), and China (Abing, Liu Tianhua, Classical).\n");
    }
    free(buf);
    XmTextSetInsertionPosition(g_app.demos_credits_text, 0);
    XtManageChild(g_app.demos_credits_dlg);
}

static void on_demos_radio_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (!g_app.demos_dlg) {
        Widget shell = XmCreateDialogShell(g_app.toplevel, "demosRadioShell", NULL, 0);
        XtVaSetValues(shell, XmNtitle, "Demos & Curated Independent Radio", NULL);
        g_app.demos_dlg = XtVaCreateWidget("demosForm", xmFormWidgetClass, shell,
                                           XmNmarginWidth, 10, XmNmarginHeight, 10,
                                           XmNwidth, 580, XmNheight, 410, NULL);

        XmString ixs = XmStringCreateLocalized("Info...");
        g_app.demos_info_btn = XtVaCreateManagedWidget("demosInfo", xmPushButtonWidgetClass, g_app.demos_dlg,
                                                       XmNlabelString, ixs, XmNmarginWidth, 12,
                                                       XmNbottomAttachment, XmATTACH_FORM,
                                                       XmNleftAttachment, XmATTACH_FORM, NULL);
        XmStringFree(ixs);
        XtAddCallback(g_app.demos_info_btn, XmNactivateCallback, on_demos_info_cb, NULL);

        XmString cxs = XmStringCreateLocalized("Close");
        Widget bc = XtVaCreateManagedWidget("demosClose", xmPushButtonWidgetClass, g_app.demos_dlg,
                                            XmNlabelString, cxs, XmNmarginWidth, 12,
                                            XmNbottomAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_FORM, NULL);
        XmStringFree(cxs);
        XtAddCallback(bc, XmNactivateCallback, on_unmanage_client_cb, g_app.demos_dlg);

        XmString axs = XmStringCreateLocalized("Add to Playlist");
        Widget ba = XtVaCreateManagedWidget("demosAdd", xmPushButtonWidgetClass, g_app.demos_dlg,
                                            XmNlabelString, axs, XmNmarginWidth, 10,
                                            XmNbottomAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, bc, XmNrightOffset, 8, NULL);
        XmStringFree(axs);
        XtAddCallback(ba, XmNactivateCallback, on_demos_add_cb, NULL);

        XmString pxs = XmStringCreateLocalized("Play Now");
        Widget bp = XtVaCreateManagedWidget("demosPlay", xmPushButtonWidgetClass, g_app.demos_dlg,
                                            XmNlabelString, pxs, XmNmarginWidth, 12,
                                            XmNbottomAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, ba, XmNrightOffset, 8, NULL);
        XmStringFree(pxs);
        XtAddCallback(bp, XmNactivateCallback, on_demos_play_cb, NULL);

        /* Native Motif XmNotebook with separate Demo Playlists and Internet Radio tabs */
        g_app.demos_notebook = XtVaCreateManagedWidget("demosNotebook", xmNotebookWidgetClass, g_app.demos_dlg,
                                                       XmNorientation, XmVERTICAL,
                                                       XmNbindingType, XmNONE,
                                                       XmNbackPagePlacement, XmTOP_RIGHT,
                                                       XmNbackPageSize, 0,
                                                       XmNtopAttachment, XmATTACH_FORM,
                                                       XmNleftAttachment, XmATTACH_FORM,
                                                       XmNrightAttachment, XmATTACH_FORM,
                                                       XmNbottomAttachment, XmATTACH_WIDGET,
                                                       XmNbottomWidget, bc, XmNbottomOffset, 8, NULL);
        XtAddCallback(g_app.demos_notebook, XmNpageChangedCallback, on_demos_page_changed_cb, NULL);
        Widget scroller = XtNameToWidget(g_app.demos_notebook, "PageScroller");
        if (scroller) XtUnmanageChild(scroller);

        /* --- Tab 1: Demo Playlists (by Country & Composer) --- */
        Widget demo_page = XtVaCreateManagedWidget("demoPlaylistsPage", xmFormWidgetClass, g_app.demos_notebook,
                                                   XmNnotebookChildType, XmPAGE,
                                                   XmNpageNumber, 1,
                                                   XmNmarginWidth, 8, XmNmarginHeight, 8, NULL);
        XmString t1xs = XmStringCreateLocalized("Demo Playlists");
        XtVaCreateManagedWidget("demoTabBtn", xmPushButtonWidgetClass, g_app.demos_notebook,
                                XmNnotebookChildType, XmMAJOR_TAB,
                                XmNpageNumber, 1,
                                XmNlabelString, t1xs, NULL);
        XmStringFree(t1xs);

        XmString dhxs = XmStringCreateLocalized("Offline public-domain classical MIDI playlists (grouped by country & composer):");
        Widget dhdr = XtVaCreateManagedWidget("demosHdr", xmLabelWidgetClass, demo_page,
                                              XmNlabelString, dhxs,
                                              XmNalignment, XmALIGNMENT_BEGINNING,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM, NULL);
        XmStringFree(dhxs);

        XmString ddxs = XmStringCreateLocalized("");
        g_app.demos_desc_label = XtVaCreateManagedWidget("demosDesc", xmLabelWidgetClass, demo_page,
                                                         XmNlabelString, ddxs,
                                                         XmNalignment, XmALIGNMENT_BEGINNING,
                                                         XmNbottomAttachment, XmATTACH_FORM,
                                                         XmNleftAttachment, XmATTACH_FORM,
                                                         XmNrightAttachment, XmATTACH_FORM, NULL);
        XmStringFree(ddxs);

        Arg dargs[4];
        int dn = 0;
        XtSetArg(dargs[dn], XmNselectionPolicy, XmBROWSE_SELECT); dn++;
        XtSetArg(dargs[dn], XmNvisibleItemCount, 10); dn++;
        g_app.demos_list = XmCreateScrolledList(demo_page, "demosList", dargs, dn);
        XtVaSetValues(XtParent(g_app.demos_list),
                      XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, dhdr, XmNtopOffset, 6,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_WIDGET,
                      XmNbottomWidget, g_app.demos_desc_label, XmNbottomOffset, 6, NULL);
        XtAddCallback(g_app.demos_list, XmNbrowseSelectionCallback, on_demos_select_cb, NULL);
        XtAddCallback(g_app.demos_list, XmNdefaultActionCallback, on_demos_play_cb, NULL);

        XmString ditems[CK_DEMO_PLAYLIST_COUNT];
        for (int i = 0; i < CK_DEMO_PLAYLIST_COUNT; ++i) {
            ditems[i] = XmStringCreateLocalized((char *)CK_DEMO_PLAYLISTS[i].label);
        }
        XmListAddItemsUnselected(g_app.demos_list, ditems, CK_DEMO_PLAYLIST_COUNT, 1);
        for (int i = 0; i < CK_DEMO_PLAYLIST_COUNT; ++i) XmStringFree(ditems[i]);
        XmListSelectPos(g_app.demos_list, 1, False);
        update_demos_desc(1);
        XtManageChild(g_app.demos_list);

        /* --- Tab 2: Curated Independent Internet Radio --- */
        Widget radio_page = XtVaCreateManagedWidget("radioStationsPage", xmFormWidgetClass, g_app.demos_notebook,
                                                    XmNnotebookChildType, XmPAGE,
                                                    XmNpageNumber, 2,
                                                    XmNmarginWidth, 8, XmNmarginHeight, 8, NULL);
        XmString t2xs = XmStringCreateLocalized("Internet Radio");
        XtVaCreateManagedWidget("radioTabBtn", xmPushButtonWidgetClass, g_app.demos_notebook,
                                XmNnotebookChildType, XmMAJOR_TAB,
                                XmNpageNumber, 2,
                                XmNlabelString, t2xs, NULL);
        XmStringFree(t2xs);

        XmString rhxs = XmStringCreateLocalized("Independent, listener-supported Internet Radio stations (Icecast / Shoutcast):");
        Widget rhdr = XtVaCreateManagedWidget("radioHdr", xmLabelWidgetClass, radio_page,
                                              XmNlabelString, rhxs,
                                              XmNalignment, XmALIGNMENT_BEGINNING,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM, NULL);
        XmStringFree(rhxs);

        XmString rdxs = XmStringCreateLocalized("");
        g_app.radio_desc_label = XtVaCreateManagedWidget("radioDesc", xmLabelWidgetClass, radio_page,
                                                         XmNlabelString, rdxs,
                                                         XmNalignment, XmALIGNMENT_BEGINNING,
                                                         XmNbottomAttachment, XmATTACH_FORM,
                                                         XmNleftAttachment, XmATTACH_FORM,
                                                         XmNrightAttachment, XmATTACH_FORM, NULL);
        XmStringFree(rdxs);

        Arg rargs[4];
        int rn = 0;
        XtSetArg(rargs[rn], XmNselectionPolicy, XmBROWSE_SELECT); rn++;
        XtSetArg(rargs[rn], XmNvisibleItemCount, 10); rn++;
        g_app.radio_list = XmCreateScrolledList(radio_page, "radioList", rargs, rn);
        XtVaSetValues(XtParent(g_app.radio_list),
                      XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, rhdr, XmNtopOffset, 6,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_WIDGET,
                      XmNbottomWidget, g_app.radio_desc_label, XmNbottomOffset, 6, NULL);
        XtAddCallback(g_app.radio_list, XmNbrowseSelectionCallback, on_radio_select_cb, NULL);
        XtAddCallback(g_app.radio_list, XmNdefaultActionCallback, on_demos_play_cb, NULL);

        int n_radio = ck_audio_radio_station_count();
        XmString *ritems = (XmString *)calloc((size_t)n_radio, sizeof(XmString));
        if (ritems) {
            for (int i = 0; i < n_radio; ++i) {
                const CkRadioStation *rs = ck_audio_radio_station_get(i);
                char row[256];
                snprintf(row, sizeof(row), "%s  (%s)", rs->name, rs->genre);
                ritems[i] = XmStringCreateLocalized(row);
            }
            XmListAddItemsUnselected(g_app.radio_list, ritems, n_radio, 1);
            for (int i = 0; i < n_radio; ++i) XmStringFree(ritems[i]);
            free(ritems);
            XmListSelectPos(g_app.radio_list, 1, False);
            update_radio_desc(1);
        }
        XtManageChild(g_app.radio_list);
    }
    XtManageChild(g_app.demos_dlg);
}

/* ---------- Track Info Dialog (Alt+3 / Ctrl+I) + Embedded Album Art ---------- */

static void draw_info_album_art(void)
{
    if (!g_app.info_art_canvas || !XtIsRealized(g_app.info_art_canvas)) return;
    Display *dpy = XtDisplay(g_app.info_art_canvas);
    Window win = XtWindow(g_app.info_art_canvas);
    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.info_art_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 16 || h < 16) return;

    GC gc = XCreateGC(dpy, win, 0, NULL);
    XSetForeground(dpy, gc, g_app.col_lcd_bg);
    XFillRectangle(dpy, win, gc, 0, 0, w, h);

    refresh_art_cache_if_needed(&g_app.last_state);
    if (g_app.has_art_cache && g_app.art_w > 0 && g_app.art_h > 0) {
        int dw = (int)w - 4, dh = (int)h - 4;
        if (g_app.art_w > g_app.art_h) {
            dh = (dw * g_app.art_h) / g_app.art_w;
        } else {
            dw = (dh * g_app.art_w) / g_app.art_h;
        }
        int dx = ((int)w - dw) / 2;
        int dy = ((int)h - dh) / 2;
        draw_rgb24_scaled(dpy, win, gc, g_app.art_rgb, g_app.art_w, g_app.art_h, dx, dy, dw, dh);
    } else if (g_app.lcd_rt) {
        XSetForeground(dpy, gc, g_app.col_lcd_dim);
        XmString xs = XmStringCreateLocalized("No Cover Art");
        XmStringDraw(dpy, win, g_app.lcd_rt, xs, gc, 4, (Position)(h / 2 - 8),
                     (Dimension)(w - 8), XmALIGNMENT_CENTER, XmSTRING_DIRECTION_L_TO_R, NULL);
        XmStringFree(xs);
    }
    XFreeGC(dpy, gc);
}

static void on_info_art_expose_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    draw_info_album_art();
}

static void on_track_info_cb(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w; (void)cd; (void)call_data;
    if (!g_app.info_dlg) {
        Widget shell = XmCreateDialogShell(g_app.toplevel, "trackInfoShell", NULL, 0);
        XtVaSetValues(shell, XmNtitle, "Track Information", NULL);
        g_app.info_dlg = XtVaCreateWidget("infoForm", xmFormWidgetClass, shell,
                                          XmNmarginWidth, 10, XmNmarginHeight, 10,
                                          XmNwidth, 540, XmNheight, 270, NULL);
        XmString close_xs = XmStringCreateLocalized("Close");
        Widget btn_close = XtVaCreateManagedWidget("btnInfoClose", xmPushButtonWidgetClass, g_app.info_dlg,
                                                   XmNlabelString, close_xs,
                                                   XmNbottomAttachment, XmATTACH_FORM,
                                                   XmNrightAttachment, XmATTACH_FORM,
                                                   XmNmarginWidth, 14, NULL);
        XmStringFree(close_xs);
        XtAddCallback(btn_close, XmNactivateCallback, on_unmanage_client_cb, g_app.info_dlg);

        Widget art_frame = XtVaCreateManagedWidget("infoArtFrame", xmFrameWidgetClass, g_app.info_dlg,
                                                   XmNshadowType, XmSHADOW_IN,
                                                   XmNtopAttachment, XmATTACH_FORM,
                                                   XmNleftAttachment, XmATTACH_FORM, NULL);
        g_app.info_art_canvas = XtVaCreateManagedWidget("infoArtCanvas", xmDrawingAreaWidgetClass, art_frame,
                                                        XmNwidth, 132, XmNheight, 132,
                                                        XmNbackground, g_app.col_lcd_bg, NULL);
        XtAddCallback(g_app.info_art_canvas, XmNexposeCallback, on_info_art_expose_cb, NULL);

        Arg targs[6];
        int tn = 0;
        XtSetArg(targs[tn], XmNeditable, False); tn++;
        XtSetArg(targs[tn], XmNeditMode, XmMULTI_LINE_EDIT); tn++;
        XtSetArg(targs[tn], XmNwordWrap, True); tn++;
        g_app.info_text = XmCreateScrolledText(g_app.info_dlg, "infoText", targs, tn);
        XtVaSetValues(XtParent(g_app.info_text),
                      XmNtopAttachment, XmATTACH_FORM,
                      XmNleftAttachment, XmATTACH_WIDGET,
                      XmNleftWidget, art_frame,
                      XmNleftOffset, 10,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_WIDGET,
                      XmNbottomWidget, btn_close,
                      XmNbottomOffset, 8, NULL);
        XtManageChild(g_app.info_text);
    }

    char buf[4096];
    const CkAudioLiveState *st = &g_app.last_state;
    if (!st->has_track) {
        snprintf(buf, sizeof(buf), "No track is currently loaded.");
    } else {
        char dur_s[16];
        if (st->is_stream) snprintf(dur_s, sizeof(dur_s), "LIVE");
        else format_mm_ss(st->duration_us, dur_s, sizeof(dur_s));
        char rg_s[48];
        if (fabs(st->replaygain_db) >= 0.05) {
            snprintf(rg_s, sizeof(rg_s), "%+.2f dB (%s)",
                     st->replaygain_db, st->replaygain_enabled ? "Applied" : "Bypassed");
        } else {
            snprintf(rg_s, sizeof(rg_s), "None");
        }
        snprintf(buf, sizeof(buf),
                 "Title:       %.255s\n"
                 "Now Playing: %.255s\n"
                 "Artist/Info: %.159s\n"
                 "Album:       %.159s\n"
                 "Location:    %.1024s\n"
                 "Format:      %.23s\n"
                 "Duration:    %.15s\n"
                 "Sample Rate: %d Hz (%s)\n"
                 "%s:     %d\n"
                 "ReplayGain:  %s\n"
                 "Output:      %.159s\n",
                 st->title[0] ? st->title : "(Untitled)",
                 st->stream_title[0] ? st->stream_title : (st->title[0] ? st->title : "(None)"),
                 st->artist[0] ? st->artist : "(None)",
                 st->album[0] ? st->album : "(None)",
                 st->path,
                 st->format_badge[0] ? st->format_badge : "Audio",
                 dur_s,
                 st->sample_rate,
                 st->channels == 1 ? "Mono" : "Stereo",
                 st->is_midi ? "Tempo (BPM)" : "Bitrate (kbps)",
                 st->is_midi ? (int)(st->current_bpm + 0.5) : st->bitrate_kbps,
                 rg_s,
                 st->backend_label);
    }
    XmTextSetString(g_app.info_text, buf);
    XtManageChild(g_app.info_dlg);
    draw_info_album_art();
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

/* ---------- Drag-and-Drop (Xdnd v5 + Motif DropSite for dtfile) ---------- */

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_unescape(const char *src, char *dst, size_t dst_len)
{
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < dst_len; ++i) {
        if (src[i] == '%' && src[i + 1] && src[i + 2]) {
            int hi = hex_val(src[i + 1]);
            int lo = hex_val(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[j++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

static void handle_dropped_uri_list(const char *data, size_t len, bool enqueue_all)
{
    if (!data || len == 0) return;
    char *copy = (char *)malloc(len + 1);
    if (!copy) return;
    memcpy(copy, data, len);
    copy[len] = '\0';

    bool first = true;
    char *saveptr = NULL;
    for (char *line = strtok_r(copy, "\r\n", &saveptr);
         line != NULL;
         line = strtok_r(NULL, "\r\n", &saveptr)) {
        while (*line == ' ' || *line == '\t') ++line;
        if (!line[0] || line[0] == '#') continue;

        char path[PATH_MAX];
        if (strncasecmp(line, "file://", 7) == 0) {
            const char *p = line + 7;
            if (strncasecmp(p, "localhost/", 10) == 0) p += 9;
            url_unescape(p, path, sizeof(path));
        } else {
            snprintf(path, sizeof(path), "%s", line);
        }
        if (path[0]) {
            open_or_enqueue_path(path, enqueue_all || !first);
            first = false;
        }
    }
    free(copy);
}

static void motif_drop_transfer_cb(Widget w, XtPointer cd, Atom *seltype, Atom *type,
                                   XtPointer value, unsigned long *length, int *format)
{
    (void)w; (void)seltype; (void)type; (void)format;
    bool enqueue = ((intptr_t)cd != 0);
    if (value && length && *length > 0) {
        handle_dropped_uri_list((const char *)value, (size_t)*length, enqueue);
    }
    if (value) XtFree((char *)value);
}

static void on_motif_drop_proc(Widget w, XtPointer cd, XtPointer call_data)
{
    (void)w;
    XmDropProcCallbackStruct *cbs = (XmDropProcCallbackStruct *)call_data;
    if (!cbs || !cbs->dragContext) return;
    Display *dpy = XtDisplay(g_app.toplevel);

    XmDropTransferEntryRec entries[2];
    entries[0].target = XInternAtom(dpy, "FILE_NAME", False);
    entries[0].client_data = cd;
    entries[1].target = XA_STRING;
    entries[1].client_data = cd;

    Arg args[4];
    int n = 0;
    XtSetArg(args[n], XmNdropTransfers, entries); n++;
    XtSetArg(args[n], XmNnumDropTransfers, 2); n++;
    XtSetArg(args[n], XmNtransferProc, motif_drop_transfer_cb); n++;
    XmDropTransferStart(cbs->dragContext, args, n);
}

static void register_motif_drop_site(Widget w, bool enqueue)
{
    if (!w) return;
    Display *dpy = XtDisplay(g_app.toplevel);
    Atom targets[2];
    targets[0] = XInternAtom(dpy, "FILE_NAME", False);
    targets[1] = XA_STRING;
    Arg args[6];
    int n = 0;
    XtSetArg(args[n], XmNimportTargets, targets); n++;
    XtSetArg(args[n], XmNnumImportTargets, 2); n++;
    XtSetArg(args[n], XmNdropSiteOperations, XmDROP_COPY | XmDROP_LINK); n++;
    XtSetArg(args[n], XmNdropProc, on_motif_drop_proc); n++;
    XtSetArg(args[n], XmNclientData, (XtPointer)(intptr_t)(enqueue ? 1 : 0)); n++;
    XmDropSiteRegister(w, args, n);
}

/* ---------- Live CDE Palette & Theme Sync ---------- */

static void refresh_cde_palette_live(void)
{
    if (!g_app.toplevel || !XtIsRealized(g_app.toplevel)) return;
    Display *dpy = XtDisplay(g_app.toplevel);
    int screen = DefaultScreen(dpy);
    Colormap cmap = DefaultColormap(dpy, screen);

    CdePalette pal;
    if (cde_palette_read(dpy, screen, cmap, &pal)) {
        g_app.col_bg = pal.set[pal.secondary].bg.pixel;
        g_app.col_fg = pal.set[pal.secondary].fg.pixel;
        g_app.col_top_shadow = pal.set[pal.secondary].ts.pixel;
        g_app.col_bot_shadow = pal.set[pal.secondary].bs.pixel;
        g_app.col_select = pal.set[pal.secondary].sc.pixel;
    } else if (g_app.main_form) {
        XtVaGetValues(g_app.main_form,
                      XmNbackground, &g_app.col_bg,
                      XmNforeground, &g_app.col_fg,
                      XmNtopShadowColor, &g_app.col_top_shadow,
                      XmNbottomShadowColor, &g_app.col_bot_shadow, NULL);
    }
    g_app.icon_cache_valid = false;
    draw_lcd_canvas();
    if (g_app.show_eq) draw_eq_canvas();
    render_dynamic_icon(&g_app.last_state);
}

static void root_property_filter_cb(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w; (void)cd;
    *cont = True;
    if (!event || event->type != PropertyNotify) return;
    if (event->xproperty.atom == g_app.atom_resource_mgr ||
        event->xproperty.atom == g_app.atom_customize_data) {
        refresh_cde_palette_live();
    }
}

/* ---------- MPRIS2 D-Bus Callbacks ---------- */

static void mpris_on_play(void *u) { (void)u; on_play_cb(NULL, NULL, NULL); }
static void mpris_on_pause(void *u) { (void)u; ck_audio_engine_pause(g_app.engine, true); }
static void mpris_on_play_pause(void *u) {
    (void)u;
    if (!g_app.last_state.playing) on_play_cb(NULL, NULL, NULL);
    else on_pause_cb(NULL, NULL, NULL);
}
static void mpris_on_stop(void *u) { (void)u; on_stop_cb(NULL, NULL, NULL); }
static void mpris_on_next(void *u) { (void)u; on_next_cb(NULL, NULL, NULL); }
static void mpris_on_prev(void *u) { (void)u; on_prev_cb(NULL, NULL, NULL); }
static void mpris_on_seek_delta(int64_t off, void *u) {
    (void)u;
    if (!g_app.last_state.has_track || g_app.last_state.is_stream) return;
    int64_t t = (int64_t)g_app.last_state.position_us + off;
    if (t < 0) t = 0;
    ck_audio_engine_seek_us(g_app.engine, (uint64_t)t);
}
static void mpris_on_set_vol(int pct, void *u) {
    (void)u;
    g_app.volume_percent = pct;
    if (g_app.vol_scale) XmScaleSetValue(g_app.vol_scale, pct);
    ck_audio_engine_set_volume(g_app.engine, pct);
    save_app_config();
}
static void mpris_on_set_shuffle(bool sh, void *u) { (void)u; set_shuffle_enabled(sh); }
static void mpris_on_set_repeat(CkRepeatMode m, void *u) { (void)u; set_repeat_mode(m); }
static void mpris_on_raise(void *u) {
    (void)u;
    if (g_app.toplevel && XtIsRealized(g_app.toplevel)) {
        XMapRaised(XtDisplay(g_app.toplevel), XtWindow(g_app.toplevel));
    }
}
static void on_quit_cb(Widget w, XtPointer cd, XtPointer call_data);
static void mpris_on_quit(void *u) { (void)u; on_quit_cb(NULL, NULL, NULL); }

/* ---------- Classic Winamp & Media Key Shortcuts + X11 IPC / Xdnd ---------- */

static void toplevel_key_handler(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w; (void)cd;
    *cont = True;
    if (!event || event->type != KeyPress) return;
    XKeyEvent *kev = &event->xkey;
    KeySym ks = XLookupKeysym(kev, 0);

    /* Hardware media keys (work regardless of Shift/NumLock modifiers) */
    switch (ks) {
    case XF86XK_AudioPlay:  mpris_on_play_pause(NULL); return;
    case XF86XK_AudioPause: on_pause_cb(NULL, NULL, NULL); return;
    case XF86XK_AudioStop:  on_stop_cb(NULL, NULL, NULL); return;
    case XF86XK_AudioNext:  on_next_cb(NULL, NULL, NULL); return;
    case XF86XK_AudioPrev:  on_prev_cb(NULL, NULL, NULL); return;
    default: break;
    }

    /* Alt+3 -> Track Info */
    if ((kev->state & Mod1Mask) && ks == XK_3) {
        on_track_info_cb(NULL, NULL, NULL);
        return;
    }
    if (kev->state & (ControlMask | Mod1Mask)) return;

    switch (ks) {
    case XK_Left:
    case XK_Right: {
        if (g_app.last_state.has_track && !g_app.last_state.is_stream) {
            int64_t step = (kev->state & ShiftMask) ? 30000000LL : 5000000LL;
            if (ks == XK_Left) step = -step;
            int64_t target = (int64_t)g_app.last_state.position_us + step;
            if (target < 0) target = 0;
            ck_audio_engine_seek_us(g_app.engine, (uint64_t)target);
        }
        break;
    }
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

    Display *dpy = XtDisplay(g_app.toplevel);
    Window win = XtWindow(g_app.toplevel);

    if (event->type == UnmapNotify) {
        g_app.iconified = true;
    } else if (event->type == MapNotify) {
        g_app.iconified = false;
    } else if (event->type == SelectionNotify &&
               event->xselection.selection == g_app.atom_xdnd_selection) {
        if (event->xselection.property != None) {
            Atom actual = None;
            int format = 0;
            unsigned long nitems = 0, after = 0;
            unsigned char *prop = NULL;
            if (XGetWindowProperty(dpy, win, event->xselection.property, 0, 65536, True,
                                   AnyPropertyType, &actual, &format, &nitems, &after, &prop) == Success &&
                prop && nitems > 0) {
                handle_dropped_uri_list((const char *)prop, (size_t)nitems, false);
                XFree(prop);
            } else if (prop) {
                XFree(prop);
            }
        }
        if (g_app.xdnd_source_win != None) {
            XClientMessageEvent fin;
            memset(&fin, 0, sizeof(fin));
            fin.type = ClientMessage;
            fin.window = g_app.xdnd_source_win;
            fin.message_type = g_app.atom_xdnd_finished;
            fin.format = 32;
            fin.data.l[0] = (long)win;
            fin.data.l[1] = 1;
            fin.data.l[2] = (long)g_app.atom_xdnd_action_copy;
            XSendEvent(dpy, g_app.xdnd_source_win, False, NoEventMask, (XEvent *)&fin);
            g_app.xdnd_source_win = None;
        }
    } else if (event->type == ClientMessage) {
        if (event->xclient.message_type == g_app.atom_xdnd_enter) {
            g_app.xdnd_source_win = (Window)event->xclient.data.l[0];
            g_app.xdnd_has_uri_list = true;
        } else if (event->xclient.message_type == g_app.atom_xdnd_position) {
            Window src = (Window)event->xclient.data.l[0];
            g_app.xdnd_source_win = src;
            XClientMessageEvent st;
            memset(&st, 0, sizeof(st));
            st.type = ClientMessage;
            st.window = src;
            st.message_type = g_app.atom_xdnd_status;
            st.format = 32;
            st.data.l[0] = (long)win;
            st.data.l[1] = g_app.xdnd_has_uri_list ? 1 : 0;
            st.data.l[4] = (long)g_app.atom_xdnd_action_copy;
            XSendEvent(dpy, src, False, NoEventMask, (XEvent *)&st);
        } else if (event->xclient.message_type == g_app.atom_xdnd_drop) {
            g_app.xdnd_source_win = (Window)event->xclient.data.l[0];
            Time ts = (Time)event->xclient.data.l[2];
            XConvertSelection(dpy, g_app.atom_xdnd_selection, g_app.atom_uri_list,
                              g_app.atom_xdnd_selection, win, ts ? ts : CurrentTime);
        } else if (event->xclient.message_type == g_app.atom_reload_midi) {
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
    if (g_app.mpris) { ck_audio_mpris_destroy(g_app.mpris); g_app.mpris = NULL; }
    if (g_app.engine) { ck_audio_engine_destroy(g_app.engine); g_app.engine = NULL; }
    if (g_app.toplevel && XtDisplay(g_app.toplevel)) {
        Display *dpy = XtDisplay(g_app.toplevel);
        if (g_app.lcd_backbuf != None) XFreePixmap(dpy, g_app.lcd_backbuf);
        if (g_app.lcd_gc) XFreeGC(dpy, g_app.lcd_gc);
        if (g_app.eq_backbuf != None) XFreePixmap(dpy, g_app.eq_backbuf);
        if (g_app.eq_gc) XFreeGC(dpy, g_app.eq_gc);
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
    g_app.eq_drag_col = -1;
    g_app.eq_last_click_col = -1;
    g_app.active_custom_eq = -1;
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
    g_app.replaygain_enabled = config_read_int(CK_AUDIO_CONF, "replaygain", 1) != 0;
    g_app.icon_album_art  = config_read_int(CK_AUDIO_CONF, "icon_album_art", 0) != 0;
    g_app.crossfade_mode  = (CkCrossfadeMode)config_read_int(CK_AUDIO_CONF, "crossfade_mode", CK_CROSSFADE_ADAPTIVE);
    g_app.show_eq         = config_read_int(CK_AUDIO_CONF, "show_eq", 0) != 0;
    g_app.show_pl         = config_read_int(CK_AUDIO_CONF, "show_pl", 1) != 0;
    g_app.eq_enabled      = config_read_int(CK_AUDIO_CONF, "eq_enabled", 0) != 0;
    g_app.eq_preamp_tenths = config_read_int(CK_AUDIO_CONF, "eq_preamp", 0);
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        char key[32];
        snprintf(key, sizeof(key), "eq_band_%d", i);
        g_app.eq_band_tenths[i] = config_read_int(CK_AUDIO_CONF, key, 0);
    }
    {
        char eq_path[PATH_MAX] = {0};
        config_build_path(eq_path, sizeof(eq_path), CK_AUDIO_EQ_PRESET_FILE);
        if (eq_path[0]) {
            g_app.custom_eq_count = ck_audio_custom_eq_load(eq_path, g_app.custom_eq, CK_AUDIO_MAX_CUSTOM_EQ);
        }
    }

    ck_audio_engine_set_volume(g_app.engine, g_app.volume_percent);
    ck_audio_engine_set_balance(g_app.engine, g_app.balance_percent);
    ck_audio_engine_set_crossfade(g_app.engine, g_app.crossfade_mode);
    ck_audio_engine_set_replaygain(g_app.engine, g_app.replaygain_enabled);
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
    double dscale = audio_dpi_scale(dpy);
    Dimension init_w = (Dimension)(620.0 * dscale);

    g_app.main_form = XtVaCreateManagedWidget("mainForm", xmFormWidgetClass, g_app.toplevel,
                                              XmNwidth, init_w, NULL);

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
    add_menu_item(file_menu, "miOpenUrl", "Open URL / Stream...", "Ctrl<Key>u", "Ctrl+U", on_open_url_cb, NULL);
    add_menu_item(file_menu, "miAddFile", "Add File to Playlist...", NULL, "L", on_add_file_cb, NULL);
    add_menu_item(file_menu, "miAddFolder", "Add Folder to Playlist...", NULL, NULL, on_add_folder_cb, NULL);
    XtVaCreateManagedWidget("sepF1", xmSeparatorWidgetClass, file_menu, NULL);
    add_menu_item(file_menu, "miDemos", "Demos & Radio...", NULL, NULL, on_demos_radio_cb, NULL);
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
    const char *xf_names[4] = {
        "Off (Gapless)",
        "Short (1.5 s)",
        "Standard (4.0 s)",
        "Adaptive (MIDI Sync / Short Audio, Default)"
    };
    const int xf_order[4] = {
        CK_CROSSFADE_ADAPTIVE,
        CK_CROSSFADE_SHORT,
        CK_CROSSFADE_STANDARD,
        CK_CROSSFADE_OFF
    };
    for (int j = 0; j < 4; ++j) {
        int i = xf_order[j];
        XmString xs = XmStringCreateLocalized((char *)xf_names[i]);
        g_app.menu_xfade_items[i] = XtVaCreateManagedWidget("xfItem", xmToggleButtonWidgetClass, xf_sub,
                                                            XmNlabelString, xs,
                                                            XmNindicatorType, XmONE_OF_MANY,
                                                            XmNset, (int)g_app.crossfade_mode == i ? True : False, NULL);
        XmStringFree(xs);
        XtAddCallback(g_app.menu_xfade_items[i], XmNvalueChangedCallback, on_menu_xfade_cb, (XtPointer)(intptr_t)i);
    }

    XtVaCreateManagedWidget("sepO1", xmSeparatorWidgetClass, opt_menu, NULL);
    XmString rg_xs = XmStringCreateLocalized("ReplayGain Normalization");
    g_app.menu_toggle_replaygain = XtVaCreateManagedWidget("miReplayGain", xmToggleButtonWidgetClass, opt_menu,
                                                           XmNlabelString, rg_xs,
                                                           XmNset, g_app.replaygain_enabled ? True : False, NULL);
    XmStringFree(rg_xs);
    XtAddCallback(g_app.menu_toggle_replaygain, XmNvalueChangedCallback, on_menu_replaygain_cb, NULL);

    XmString ia_xs = XmStringCreateLocalized("Album Art in Desktop Icon");
    g_app.menu_toggle_icon_art = XtVaCreateManagedWidget("miIconArt", xmToggleButtonWidgetClass, opt_menu,
                                                         XmNlabelString, ia_xs,
                                                         XmNset, g_app.icon_album_art ? True : False, NULL);
    XmStringFree(ia_xs);
    XtAddCallback(g_app.menu_toggle_icon_art, XmNvalueChangedCallback, on_menu_icon_art_cb, NULL);

    XtVaCreateManagedWidget("sepO2", xmSeparatorWidgetClass, opt_menu, NULL);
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
                                              XmNhighlightThickness, 0,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNtopOffset, 0,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNbottomOffset, 5,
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
                                              XmNhighlightThickness, 0,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNtopOffset, 0,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNbottomOffset, 5,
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
    XtAddEventHandler(g_app.seek_scale, ButtonPressMask, False, on_seek_wheel_eh, NULL);

    /* Classic Winamp Transport Bar */
    Widget trans_form = XtVaCreateManagedWidget("transportForm", xmFormWidgetClass, g_app.deck_form,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, g_app.seek_scale,
                                                XmNtopOffset, 4,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                XmNbottomAttachment, XmATTACH_FORM, NULL);

    Widget mode_rc = XtVaCreateManagedWidget("modeRc", xmRowColumnWidgetClass, trans_form,
                                             XmNorientation, XmHORIZONTAL,
                                             XmNpacking, XmPACK_TIGHT,
                                             XmNspacing, 6,
                                             XmNmarginWidth, 0,
                                             XmNmarginHeight, 2,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNbottomAttachment, XmATTACH_FORM,
                                             XmNrightAttachment, XmATTACH_FORM, NULL);

    Widget trans_rc = XtVaCreateManagedWidget("transportRc", xmRowColumnWidgetClass, trans_form,
                                              XmNorientation, XmHORIZONTAL,
                                              XmNpacking, XmPACK_TIGHT,
                                              XmNadjustLast, False,
                                              XmNspacing, 5,
                                              XmNmarginWidth, 0,
                                              XmNmarginHeight, 2,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_WIDGET,
                                              XmNrightWidget, mode_rc,
                                              XmNrightOffset, 8, NULL);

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

    g_app.eq_preset_menu = XmCreatePulldownMenu(eq_top, "eqPresetMenu", NULL, 0);
    rebuild_eq_preset_menu();
    XmString pr_xs = XmStringCreateLocalized("Preset:");
    Arg pargs[4];
    int pn = 0;
    XtSetArg(pargs[pn], XmNlabelString, pr_xs); pn++;
    XtSetArg(pargs[pn], XmNsubMenuId, g_app.eq_preset_menu); pn++;
    g_app.eq_preset_opt = XmCreateOptionMenu(eq_top, "eqPresetOpt", pargs, pn);
    XmStringFree(pr_xs);
    XtManageChild(g_app.eq_preset_opt);

    XmString save_xs = XmStringCreateLocalized("Save...");
    Widget btn_save_eq = XtVaCreateManagedWidget("eqSavePreset", xmPushButtonWidgetClass, eq_top,
                                                 XmNlabelString, save_xs, XmNmarginWidth, 6, NULL);
    XmStringFree(save_xs);
    XtAddCallback(btn_save_eq, XmNactivateCallback, on_eq_save_preset_cb, NULL);

    XmString del_xs = XmStringCreateLocalized("Delete");
    g_app.eq_btn_del_preset = XtVaCreateManagedWidget("eqDelPreset", xmPushButtonWidgetClass, eq_top,
                                                      XmNlabelString, del_xs, XmNmarginWidth, 6,
                                                      XmNsensitive, False, NULL);
    XmStringFree(del_xs);
    XtAddCallback(g_app.eq_btn_del_preset, XmNactivateCallback, on_eq_delete_preset_cb, NULL);

    XmString rst_xs = XmStringCreateLocalized("Flat");
    Widget btn_rst = XtVaCreateManagedWidget("eqReset", xmPushButtonWidgetClass, eq_top,
                                             XmNlabelString, rst_xs, XmNmarginWidth, 8, NULL);
    XmStringFree(rst_xs);
    XtAddCallback(btn_rst, XmNactivateCallback, on_eq_preset_cb, (XtPointer)0);

    /* Custom double-buffered Interactive EQ Bar & Live Frequency-Response Curve Canvas */
    g_app.eq_canvas = XtVaCreateManagedWidget("eqCanvas", xmDrawingAreaWidgetClass, eq_form,
                                              XmNresizePolicy, XmRESIZE_NONE,
                                              XmNmarginWidth, 0,
                                              XmNmarginHeight, 0,
                                              XmNheight, 178,
                                              XmNwidth, 560,
                                              XmNtopAttachment, XmATTACH_WIDGET,
                                              XmNtopWidget, eq_top,
                                              XmNtopOffset, 6,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              XmNbottomAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(g_app.eq_canvas, XmNexposeCallback, on_eq_canvas_expose_cb, NULL);
    XtAddCallback(g_app.eq_canvas, XmNresizeCallback, on_eq_canvas_expose_cb, NULL);
    XtAddCallback(g_app.eq_canvas, XmNinputCallback, on_eq_canvas_input_cb, NULL);
    XtAddEventHandler(g_app.eq_canvas, Button1MotionMask, False, on_eq_canvas_motion_eh, NULL);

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
    XtSetArg(largs[ln], XmNselectionPolicy, XmEXTENDED_SELECT); ln++;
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
    XtAddEventHandler(g_app.pl_list, KeyPressMask, False, on_pl_key_eh, NULL);
    XtManageChild(g_app.pl_list);

    /* Register Motif DropSites on Main Deck LCD (play) and Playlist (enqueue) */
    register_motif_drop_site(g_app.lcd_canvas, false);
    register_motif_drop_site(g_app.pl_list, true);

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
        double dscale = audio_dpi_scale(dpy);
        XtVaGetValues(g_app.deck_form, XmNy, &dy, XmNheight, &dh, NULL);
        g_app.base_h = (Dimension)(dy + dh + 10);
        if (g_app.base_h < 210) g_app.base_h = 210;
        g_app.eq_h = (Dimension)(224.0 * dscale);
        g_app.pl_default_h = (Dimension)(260.0 * dscale);
        g_app.saved_pl_h = g_app.pl_default_h;

        XtVaSetValues(g_app.toplevel,
                      XmNminWidth, (int)(560.0 * dscale),
                      XmNminHeight, (int)g_app.base_h,
                      NULL);
        g_theme_state_atom = XInternAtom(dpy, "_DT_COLOR_THEME_STATE", False);
        g_prev_prop_dispatch =
            XtSetEventDispatcher(dpy, PropertyNotify, audio_property_dispatcher);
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
        if (g_app.eq_canvas && XtIsRealized(g_app.eq_canvas)) {
            XChangeWindowAttributes(dpy, XtWindow(g_app.eq_canvas),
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
    g_app.atom_xdnd_aware       = XInternAtom(dpy, "XdndAware", False);
    g_app.atom_xdnd_enter       = XInternAtom(dpy, "XdndEnter", False);
    g_app.atom_xdnd_position    = XInternAtom(dpy, "XdndPosition", False);
    g_app.atom_xdnd_status      = XInternAtom(dpy, "XdndStatus", False);
    g_app.atom_xdnd_drop        = XInternAtom(dpy, "XdndDrop", False);
    g_app.atom_xdnd_selection   = XInternAtom(dpy, "XdndSelection", False);
    g_app.atom_xdnd_finished    = XInternAtom(dpy, "XdndFinished", False);
    g_app.atom_xdnd_action_copy = XInternAtom(dpy, "XdndActionCopy", False);
    g_app.atom_uri_list         = XInternAtom(dpy, "text/uri-list", False);
    g_app.atom_resource_mgr     = XInternAtom(dpy, "RESOURCE_MANAGER", False);
    g_app.atom_customize_data   = XInternAtom(dpy, "CUSTOMIZE_DATA", False);
    {
        unsigned long marker = 1UL;
        XChangeProperty(dpy, XtWindow(g_app.toplevel), g_app.atom_client,
                        XA_CARDINAL, 32, PropModeReplace, (const unsigned char *)&marker, 1);
        Atom xdnd_ver = 5;
        XChangeProperty(dpy, XtWindow(g_app.toplevel), g_app.atom_xdnd_aware,
                        XA_ATOM, 32, PropModeReplace, (const unsigned char *)&xdnd_ver, 1);
    }
    if (!force_new_window) {
        XSetSelectionOwner(dpy, g_app.atom_singleton, XtWindow(g_app.toplevel), CurrentTime);
    }
    XtAddEventHandler(g_app.toplevel, StructureNotifyMask | PropertyChangeMask | NoEventMask,
                      True, toplevel_event_handler, NULL);
    XtAddEventHandler(g_app.toplevel, KeyPressMask, False, toplevel_key_handler, NULL);
    /* Watch live CDE palette / resource changes on the root window */
    XSelectInput(dpy, RootWindow(dpy, screen), PropertyChangeMask);
    XtRegisterDrawable(dpy, RootWindow(dpy, screen), g_app.toplevel);
    XtAddEventHandler(g_app.toplevel, PropertyChangeMask, False, root_property_filter_cb, NULL);
    init_midi_config_listener();

    /* Start MPRIS2 D-Bus service (org.mpris.MediaPlayer2.ck_audio) */
    {
        CkMprisCallbacks mcbs = {
            .on_play = mpris_on_play,
            .on_pause = mpris_on_pause,
            .on_play_pause = mpris_on_play_pause,
            .on_stop = mpris_on_stop,
            .on_next = mpris_on_next,
            .on_prev = mpris_on_prev,
            .on_seek_delta_us = mpris_on_seek_delta,
            .on_set_volume = mpris_on_set_vol,
            .on_set_shuffle = mpris_on_set_shuffle,
            .on_set_repeat = mpris_on_set_repeat,
            .on_raise = mpris_on_raise,
            .on_quit = mpris_on_quit
        };
        g_app.mpris = ck_audio_mpris_create(&mcbs, NULL);
    }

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
