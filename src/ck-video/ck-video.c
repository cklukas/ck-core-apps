/*
 * ck-video.c - Windows 95 mplay32 / ActiveMovie-inspired Video Player for CK Core CDE.
 *
 * Features:
 *   - Direct FFmpeg (libavformat/libavcodec/libswscale/libswresample) A/V playback
 *   - MIT-SHM + double-buffered Pixmap viewport for zero-flicker X11 & Wayland rendering
 *   - 100% edge-to-edge center-cropped live video playback inside minimized CDE desktop
 *     icons (32x32, 48x48, 64x64, 96x96) and open-window icons at 15 FPS
 *   - On-demand 720p / 1080p / 1440p / 4K seamless 240-frame Plasma Demo Video generator
 *     saving into ~/Videos/ ($XDG_VIDEOS_DIR)
 *   - Essential controls: 50%/100%/200%/Fit zoom, DAR/16:9/4:3/Stretch aspect modes,
 *     Fullscreen + Minimal chrome, 0.25x..2.0x speed, frame-step, gapless Loop & A-B repeat,
 *     audio/subtitle track switching + .srt/.vtt sidecars, PNG frame save & clipboard copy,
 *     folder Prev/Next, recent files, single-instance IPC, and CDE -session restore
 */

#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE

#include <Dt/Session.h>
#include <Dt/WmSettings.h>
#include <X11/Intrinsic.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/keysym.h>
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
#include <png.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "../shared/about_dialog.h"
#include "../shared/cde_palette.h"
#include "../shared/config_utils.h"
#include "../shared/session_utils.h"
#include "icons/ck-video.l.pm"
#include "icons/ck-video.m.pm"
#include "ck-video-wayland.h"
#include "plasma_video_gen.h"
#include "video_engine.h"
#include "video_icon_layout.h"

#define CK_VIDEO_CONF_NAME      "ck-video.conf"
#define CK_VIDEO_SINGLETON_ATOM "_CK_VIDEO_SINGLETON"
#define CK_VIDEO_OPEN_ATOM      "_CK_VIDEO_OPEN_FILE"
#define CK_VIDEO_PATH_ATOM      "_CK_VIDEO_OPEN_PATH"

#define UI_TICK_MS      15
#define ICON_MIN_DT_MS  66 /* ~15 FPS live video inside desktop icon */
#define MAX_RECENTS     8

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} PngMemBuf;

typedef struct {
    XtAppContext app_ctx;
    Widget toplevel;
    Widget main_form;
    Widget menubar;
    Widget video_frame;
    Widget video_canvas;
    Widget seek_scale;
    Widget transport_form;
    Widget status_frame;
    Widget status_canvas;

    /* Transport & menu widgets */
    Widget btn_play;
    Widget toggle_loop;
    Widget menu_toggle_loop;
    Widget toggle_mute;
    Widget menu_toggle_mute;
    Widget scale_vol;
    Widget btn_fullscreen;
    Widget menu_toggle_fullscreen;
    Widget menu_toggle_minimal;
    Widget aspect_items[4];
    Widget speed_items[6];
    Widget recent_pulldown;
    Widget audio_tracks_pulldown;
    Widget sub_tracks_pulldown;

    /* MIT-SHM + double-buffered Pixmap viewport + Wayland subsurface presenter */
    CkVideoWaylandPresenter *wl_presenter;
    Pixmap video_backbuf;
    Dimension vbuf_w;
    Dimension vbuf_h;
    GC video_gc;
    bool shm_checked;
    bool shm_ok;
    XShmSegmentInfo shm_info;
    XImage *video_ximg;
    uint8_t *video_ximg_mem;
    int ximg_w;
    int ximg_h;
    uint64_t last_drawn_seq;
    char last_drawn_sub[384];
    Dimension last_canvas_w;
    Dimension last_canvas_h;

    /* Double-buffered status bar readout */
    Pixmap status_backbuf;
    Dimension sbuf_w;
    Dimension sbuf_h;
    GC status_gc;
    XmRenderTable ui_rt;
    Dimension line_h;
    Pixel col_bg;
    Pixel col_fg;
    Pixel col_ts;
    Pixel col_bs;
    Pixel col_sel;
    char status_left[256];
    char status_right[256];
    bool status_dirty;

    /* Double-buffered Plasma Demo Render Modal */
    Widget gen_dialog;
    Widget gen_canvas;
    Pixmap gen_backbuf;
    Dimension gen_buf_w;
    Dimension gen_buf_h;
    GC gen_gc;
    bool gen_win_attrs_set;
    Pixel gen_bg, gen_fg, gen_ts, gen_bs, gen_sel;
    XmRenderTable gen_rt;
    Dimension gen_line_h;
    char gen_line1[256];
    char gen_line2[256];
    int gen_pct;
    uint64_t gen_last_ui_ms;
    bool gen_cancel_requested;
    bool gen_in_progress;

    /* Dynamic 100% edge-to-edge live icon state */
    Pixmap dyn_icon_pixmap;
    GC icon_gc;
    XImage *icon_ximg;
    uint8_t *icon_bgra;
    int icon_w;
    int icon_h;
    bool iconified;
    bool map_unmapped;
    bool using_dyn_icon;
    Window dtwm_win;
    unsigned int wm_poll_tick;
    bool cached_open_win_icons;
    int cached_wm_icon_w;
    int cached_wm_icon_h;
    uint64_t last_icon_update_ms;
    uint64_t last_icon_seq;
    bool last_icon_paused;
    char prev_icon_title[32];

    /* Viewport & window state */
    CkVideoAspectMode aspect_mode;
    bool fullscreen;
    bool minimal_chrome;
    int pre_fs_x, pre_fs_y;
    unsigned int pre_fs_w, pre_fs_h;
    uint64_t last_screensaver_poke_ms;

    /* Playback, folder navigation & recents */
    CkVideoEngine *engine;
    CkVideoMediaInfo media_info;
    CkVideoLiveState live_state;
    char current_file[PATH_MAX];
    bool user_dragging_seek;
    bool updating_seek_scale;
    int last_seek_permille;
    bool updating_vol_scale;
    XtIntervalId ui_timer;

    char **folder_files;
    int folder_count;
    int folder_index;
    char recents[MAX_RECENTS][PATH_MAX];
    int recent_count;

    /* X11 PNG Clipboard */
    uint8_t *clipboard_png;
    size_t clipboard_png_len;
    Atom atom_clipboard;
    Atom atom_targets;
    Atom atom_image_png;

    /* Singleton IPC & Session */
    SessionData *session_data;
    char exec_path[PATH_MAX];
    Atom atom_singleton;
    Atom atom_open_file;
    Atom atom_open_path;
    Atom atom_wm_state;
    Atom atom_state;
    Atom atom_utf8;
} CkVideoApp;

static CkVideoApp g_app;

static void update_ui_tick(bool force_redraw);
static bool open_video_file(const char *path, bool autoplay, bool resize_to_fit);
static void rebuild_recents_menu(void);
static void rebuild_tracks_menus(void);

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void format_time_hms(int64_t us, char *buf, size_t len)
{
    if (us < 0) us = 0;
    int64_t total_sec = us / 1000000LL;
    int hrs = (int)(total_sec / 3600LL);
    int mins = (int)((total_sec % 3600LL) / 60LL);
    int secs = (int)(total_sec % 60LL);
    if (hrs > 0) {
        snprintf(buf, len, "%d:%02d:%02d", hrs, mins, secs);
    } else {
        snprintf(buf, len, "%02d:%02d", mins, secs);
    }
}

/* ---------- Persistent Preferences & Recent Files ---------- */

static void load_preferences(void)
{
    int vol = config_read_int(CK_VIDEO_CONF_NAME, "volume", 85);
    if (vol < 0) vol = 0;
    if (vol > 150) vol = 150;
    ck_video_engine_set_volume(g_app.engine, vol);

    bool loop = config_read_int(CK_VIDEO_CONF_NAME, "loop", 0) != 0;
    ck_video_engine_set_loop(g_app.engine, loop);

    int asp = config_read_int(CK_VIDEO_CONF_NAME, "aspect", 0);
    if (asp >= 0 && asp <= 3) g_app.aspect_mode = (CkVideoAspectMode)asp;

    g_app.recent_count = 0;
    for (int i = 0; i < MAX_RECENTS; ++i) {
        char key[24];
        snprintf(key, sizeof(key), "recent_%d", i);
        char *val = config_read_string(CK_VIDEO_CONF_NAME, key, NULL);
        if (val && val[0]) {
            snprintf(g_app.recents[g_app.recent_count++], PATH_MAX, "%s", val);
        }
        free(val);
    }
}

static void save_preferences(void)
{
    CkVideoLiveState st;
    ck_video_engine_get_state(g_app.engine, &st);
    config_write_int(CK_VIDEO_CONF_NAME, "volume", st.volume_percent);
    config_write_int(CK_VIDEO_CONF_NAME, "loop", st.loop ? 1 : 0);
    config_write_int(CK_VIDEO_CONF_NAME, "aspect", (int)g_app.aspect_mode);
    for (int i = 0; i < MAX_RECENTS; ++i) {
        char key[24];
        snprintf(key, sizeof(key), "recent_%d", i);
        config_write_string(CK_VIDEO_CONF_NAME, key,
                            i < g_app.recent_count ? g_app.recents[i] : "");
    }
}

static void push_recent_file(const char *path)
{
    if (!path || !path[0]) return;
    char canon[PATH_MAX];
    const char *use = realpath(path, canon) ? canon : path;

    int existing = -1;
    for (int i = 0; i < g_app.recent_count; ++i) {
        if (strcmp(g_app.recents[i], use) == 0) {
            existing = i;
            break;
        }
    }
    int limit = existing >= 0 ? existing : (g_app.recent_count < MAX_RECENTS ? g_app.recent_count++ : MAX_RECENTS - 1);
    for (int i = limit; i > 0; --i) {
        memcpy(g_app.recents[i], g_app.recents[i - 1], PATH_MAX);
    }
    snprintf(g_app.recents[0], PATH_MAX, "%s", use);
    save_preferences();
    rebuild_recents_menu();
}

/* ---------- Sibling Video Folder Scanner (PgUp / PgDn) ---------- */

static bool has_video_extension(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    static const char *const exts[] = {
        ".mp4", ".m4v", ".mkv", ".webm", ".mov", ".qt", ".avi",
        ".mpg", ".mpeg", ".ogv", ".flv", ".ts", ".m2ts", ".wmv", ".gif"
    };
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
        if (strcasecmp(dot, exts[i]) == 0) return true;
    }
    return false;
}

static int cmp_cstr_ci(const void *a, const void *b)
{
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcasecmp(sa, sb);
}

static void free_folder_list(void)
{
    for (int i = 0; i < g_app.folder_count; ++i) {
        free(g_app.folder_files[i]);
    }
    free(g_app.folder_files);
    g_app.folder_files = NULL;
    g_app.folder_count = 0;
    g_app.folder_index = -1;
}

static void scan_sibling_videos(const char *filepath)
{
    free_folder_list();
    if (!filepath || !filepath[0]) return;

    char canon[PATH_MAX];
    const char *full = realpath(filepath, canon) ? canon : filepath;
    char dir_path[PATH_MAX];
    snprintf(dir_path, sizeof(dir_path), "%s", full);
    char *slash = strrchr(dir_path, '/');
    if (!slash) return;
    *slash = '\0';
    const char * d_open = dir_path[0] ? dir_path : "/";

    DIR *d = opendir(d_open);
    if (!d) return;

    int cap = 32;
    g_app.folder_files = malloc((size_t)cap * sizeof(char *));
    if (!g_app.folder_files) {
        closedir(d);
        return;
    }

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!has_video_extension(de->d_name)) continue;
        char cand[PATH_MAX];
        int n = snprintf(cand, sizeof(cand), "%s/%s", d_open, de->d_name);
        if (n <= 0 || (size_t)n >= sizeof(cand)) continue;
        struct stat st;
        if (stat(cand, &st) != 0 || !S_ISREG(st.st_mode)) continue;

        if (g_app.folder_count >= cap) {
            cap *= 2;
            char **next = realloc(g_app.folder_files, (size_t)cap * sizeof(char *));
            if (!next) break;
            g_app.folder_files = next;
        }
        g_app.folder_files[g_app.folder_count++] = strdup(cand);
    }
    closedir(d);

    if (g_app.folder_count > 1) {
        qsort(g_app.folder_files, (size_t)g_app.folder_count, sizeof(char *), cmp_cstr_ci);
    }
    for (int i = 0; i < g_app.folder_count; ++i) {
        if (strcmp(g_app.folder_files[i], full) == 0) {
            g_app.folder_index = i;
            break;
        }
    }
}

/* ---------- X11 TrueColor Pixel Packing + MIT-SHM Helper ---------- */

static bool g_shm_x_err = false;
static int shm_err_trap(Display *dpy, XErrorEvent *ev)
{
    (void)dpy;
    (void)ev;
    g_shm_x_err = true;
    return 0;
}

static int mask_shift(unsigned long mask)
{
    int s = 0;
    if (!mask) return 0;
    while ((mask & 1UL) == 0UL) {
        mask >>= 1;
        s++;
    }
    return s;
}

static void repack_bgra_to_ximage(const uint8_t *bgra, int src_stride,
                                  XImage *ximg, int w, int h)
{
    /* Fast path: standard little-endian 24/32-bit TrueColor (R=0xff0000, G=0x00ff00, B=0x0000ff) */
    if (ximg->bits_per_pixel == 32 && ximg->byte_order == LSBFirst &&
        ximg->red_mask == 0xFF0000UL && ximg->green_mask == 0x00FF00UL &&
        ximg->blue_mask == 0x0000FFUL) {
        if (src_stride == ximg->bytes_per_line && (uint8_t *)ximg->data == bgra) {
            return;
        }
        for (int y = 0; y < h; ++y) {
            memcpy(ximg->data + y * ximg->bytes_per_line, bgra + y * src_stride, (size_t)w * 4u);
        }
        return;
    }

    int rs = mask_shift(ximg->red_mask);
    int gs = mask_shift(ximg->green_mask);
    int bs = mask_shift(ximg->blue_mask);
    for (int y = 0; y < h; ++y) {
        const uint8_t *s = bgra + y * src_stride;
        for (int x = 0; x < w; ++x) {
            unsigned long b = s[x * 4 + 0];
            unsigned long g = s[x * 4 + 1];
            unsigned long r = s[x * 4 + 2];
            unsigned long px = ((r << rs) & ximg->red_mask) |
                               ((g << gs) & ximg->green_mask) |
                               ((b << bs) & ximg->blue_mask);
            XPutPixel(ximg, x, y, px);
        }
    }
}

static void destroy_video_ximage(Display *dpy)
{
    if (g_app.video_ximg) {
        if (g_app.shm_ok) {
            XShmDetach(dpy, &g_app.shm_info);
            XDestroyImage(g_app.video_ximg);
            shmdt(g_app.shm_info.shmaddr);
        } else {
            g_app.video_ximg->data = NULL;
            XDestroyImage(g_app.video_ximg);
            free(g_app.video_ximg_mem);
        }
        g_app.video_ximg = NULL;
        g_app.video_ximg_mem = NULL;
        g_app.shm_ok = false;
        g_app.ximg_w = 0;
        g_app.ximg_h = 0;
    }
}

static bool ensure_video_ximage(Display *dpy, int w, int h)
{
    if (w <= 0 || h <= 0) return false;
    if (g_app.video_ximg && g_app.ximg_w == w && g_app.ximg_h == h) {
        return true;
    }
    destroy_video_ximage(dpy);

    int screen = DefaultScreen(dpy);
    Visual *vis = DefaultVisual(dpy, screen);
    unsigned int depth = (unsigned int)DefaultDepth(dpy, screen);

    if (!g_app.shm_checked) {
        g_app.shm_checked = true;
    }

    if (XShmQueryExtension(dpy)) {
        memset(&g_app.shm_info, 0, sizeof(g_app.shm_info));
        XImage *img = XShmCreateImage(dpy, vis, depth, ZPixmap, NULL,
                                      &g_app.shm_info, (unsigned int)w, (unsigned int)h);
        if (img) {
            size_t bytes = (size_t)img->bytes_per_line * (size_t)img->height;
            int shmid = shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
            if (shmid >= 0) {
                void *addr = shmat(shmid, NULL, 0);
                if (addr != (void *)-1) {
                    g_app.shm_info.shmid = shmid;
                    g_app.shm_info.shmaddr = (char *)addr;
                    g_app.shm_info.readOnly = False;
                    img->data = (char *)addr;

                    g_shm_x_err = false;
                    int (*old_h)(Display *, XErrorEvent *) = XSetErrorHandler(shm_err_trap);
                    Status attached = XShmAttach(dpy, &g_app.shm_info);
                    XSync(dpy, False);
                    XSetErrorHandler(old_h);
                    /* Mark segment for automatic kernel cleanup as soon as processes detach */
                    shmctl(shmid, IPC_RMID, NULL);

                    if (attached && !g_shm_x_err) {
                        g_app.video_ximg = img;
                        g_app.video_ximg_mem = (uint8_t *)addr;
                        g_app.shm_ok = true;
                        g_app.ximg_w = w;
                        g_app.ximg_h = h;
                        return true;
                    }
                    shmdt(addr);
                } else {
                    shmctl(shmid, IPC_RMID, NULL);
                }
            }
            img->data = NULL;
            XDestroyImage(img);
        }
    }

    /* Fallback to standard client-memory XImage */
    size_t bytes = (size_t)w * (size_t)h * 4u;
    uint8_t *mem = calloc(1, bytes);
    if (!mem) return false;
    XImage *img = XCreateImage(dpy, vis, depth, ZPixmap, 0, (char *)mem,
                               (unsigned int)w, (unsigned int)h, 32, w * 4);
    if (!img) {
        free(mem);
        return false;
    }
    g_app.video_ximg = img;
    g_app.video_ximg_mem = mem;
    g_app.shm_ok = false;
    g_app.ximg_w = w;
    g_app.ximg_h = h;
    return true;
}

/* ---------- Viewport Rendering (MIT-SHM + Off-Screen Pixmap + Subtitles) ---------- */

static void publish_video_state_property(void)
{
    if (!g_app.toplevel || !XtIsRealized(g_app.toplevel)) return;
    Display *dpy = XtDisplay(g_app.toplevel);
    Window win = XtWindow(g_app.toplevel);
    if (!dpy || !win) return;
    if (g_app.atom_state == None) {
        g_app.atom_state = XInternAtom(dpy, "_CK_VIDEO_STATE", False);
        g_app.atom_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    }
    CkVideoPresenterKind pk = ck_video_wayland_presenter_kind(g_app.wl_presenter);
    char json[1024];
    snprintf(json, sizeof(json),
             "{\"has_media\":%s,\"playing\":%s,\"paused\":%s,\"width\":%d,\"height\":%d,"
             "\"codec\":\"%s\",\"hw_decode\":%s,\"hw_backend\":\"%s\",\"is_hdr\":%s,"
             "\"presenter\":\"%s\",\"device_scale\":%.2f,"
             "\"dmabuf_frames\":%llu,\"shm_frames\":%llu,\"hdr_frames\":%llu,"
             "\"frame_seq\":%llu}",
             g_app.media_info.has_media ? "true" : "false",
             g_app.live_state.playing ? "true" : "false",
             g_app.live_state.paused ? "true" : "false",
             g_app.media_info.width,
             g_app.media_info.height,
             g_app.media_info.video_codec,
             g_app.media_info.hw_decode_active ? "true" : "false",
             g_app.media_info.hw_backend[0] ? g_app.media_info.hw_backend : "software",
             g_app.media_info.is_hdr ? "true" : "false",
             ck_video_wayland_presenter_name(pk),
             ck_video_wayland_scale(g_app.wl_presenter),
             (unsigned long long)ck_video_wayland_dmabuf_frames(g_app.wl_presenter),
             (unsigned long long)ck_video_wayland_shm_frames(g_app.wl_presenter),
             (unsigned long long)ck_video_wayland_hdr_frames(g_app.wl_presenter),
             (unsigned long long)g_app.live_state.frame_seq);
    XChangeProperty(dpy, win, g_app.atom_state, g_app.atom_utf8, 8, PropModeReplace,
                    (const unsigned char *)json, (int)strlen(json));
}

static void draw_video_viewport(bool force)
{
    if (!g_app.video_canvas || !XtIsRealized(g_app.video_canvas)) return;
    Display *dpy = XtDisplay(g_app.video_canvas);
    Window win = XtWindow(g_app.video_canvas);
    int screen = DefaultScreen(dpy);

    Dimension cw = 0, ch = 0;
    XtVaGetValues(g_app.video_canvas, XmNwidth, &cw, XmNheight, &ch, NULL);
    if (cw < 16 || ch < 16) return;

    const CkVideoLiveState *st = &g_app.live_state;
    if (!force &&
        cw == g_app.last_canvas_w && ch == g_app.last_canvas_h &&
        st->frame_seq == g_app.last_drawn_seq &&
        strcmp(st->subtitle_text, g_app.last_drawn_sub) == 0) {
        return;
    }

    if (!g_app.video_gc) {
        g_app.video_gc = XCreateGC(dpy, win, 0, NULL);
    }

    /* Native Wayland subsurface presentation (zero-copy DRM_PRIME -> DMA-BUF + HDR10 + wp_fifo_v1,
     * with 1:1 physical-DPI wl_shm subsurface fallback when CPU decoding is active). */
    if (g_app.media_info.has_media && g_app.media_info.has_video && st->frame_seq > 0 &&
        g_app.wl_presenter && ck_video_wayland_is_active(dpy)) {
        CkVideoRect dst;
        ck_video_compute_viewport_rect(g_app.media_info.width, g_app.media_info.height,
                                       g_app.media_info.sar_num, g_app.media_info.sar_den,
                                       g_app.aspect_mode, (int)cw, (int)ch, &dst);
        if (force || cw != g_app.last_canvas_w || ch != g_app.last_canvas_h) {
            XSetForeground(dpy, g_app.video_gc, BlackPixel(dpy, screen));
            XFillRectangle(dpy, win, g_app.video_gc, 0, 0, cw, ch);
        }
        if (ck_video_wayland_present_engine(g_app.wl_presenter, g_app.video_canvas,
                                            g_app.engine, &dst, st->subtitle_text)) {
            if (st->frame_seq <= 3) {
                ck_video_engine_get_media_info(g_app.engine, &g_app.media_info);
            }
            g_app.last_canvas_w = cw;
            g_app.last_canvas_h = ch;
            g_app.last_drawn_seq = st->frame_seq;
            snprintf(g_app.last_drawn_sub, sizeof(g_app.last_drawn_sub), "%s", st->subtitle_text);
            if (st->frame_seq <= 3 || (st->frame_seq % 30u) == 0u || force) {
                publish_video_state_property();
            }
            return;
        }
    }

    if (g_app.wl_presenter) {
        ck_video_wayland_unmap(g_app.wl_presenter);
    }

    if (g_app.video_backbuf == None || cw != g_app.vbuf_w || ch != g_app.vbuf_h) {
        Pixmap next = XCreatePixmap(dpy, win, cw, ch, (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.video_backbuf != None) XFreePixmap(dpy, g_app.video_backbuf);
        g_app.video_backbuf = next;
        g_app.vbuf_w = cw;
        g_app.vbuf_h = ch;
    }

    bool rendered_video = false;
    if (g_app.media_info.has_media && g_app.media_info.has_video && st->frame_seq > 0) {
        CkVideoRect dst;
        ck_video_compute_viewport_rect(g_app.media_info.width, g_app.media_info.height,
                                       g_app.media_info.sar_num, g_app.media_info.sar_den,
                                       g_app.aspect_mode, (int)cw, (int)ch, &dst);

        if (ensure_video_ximage(dpy, dst.w, dst.h)) {
            bool direct_32 = (g_app.video_ximg->bits_per_pixel == 32 &&
                              g_app.video_ximg->byte_order == LSBFirst &&
                              g_app.video_ximg->red_mask == 0xFF0000UL &&
                              g_app.video_ximg->green_mask == 0x00FF00UL &&
                              g_app.video_ximg->blue_mask == 0x0000FFUL);
            uint8_t *scale_dst = direct_32 ? g_app.video_ximg_mem : malloc((size_t)dst.w * (size_t)dst.h * 4u);
            int scale_stride = direct_32 ? g_app.video_ximg->bytes_per_line : (dst.w * 4);

            if (scale_dst && ck_video_engine_render_bgra(g_app.engine, scale_dst, scale_stride,
                                                         dst.w, dst.h, false)) {
                if (!direct_32) {
                    repack_bgra_to_ximage(scale_dst, scale_stride, g_app.video_ximg, dst.w, dst.h);
                }
                /* Paint black letterbox / pillarbox margins around video rect */
                XSetForeground(dpy, g_app.video_gc, BlackPixel(dpy, screen));
                if (dst.y > 0) {
                    XFillRectangle(dpy, g_app.video_backbuf, g_app.video_gc,
                                   0, 0, cw, (unsigned int)dst.y);
                }
                int bot_y = dst.y + dst.h;
                if (bot_y < (int)ch) {
                    XFillRectangle(dpy, g_app.video_backbuf, g_app.video_gc,
                                   0, bot_y, cw, (unsigned int)((int)ch - bot_y));
                }
                if (dst.x > 0) {
                    XFillRectangle(dpy, g_app.video_backbuf, g_app.video_gc,
                                   0, dst.y, (unsigned int)dst.x, (unsigned int)dst.h);
                }
                int right_x = dst.x + dst.w;
                if (right_x < (int)cw) {
                    XFillRectangle(dpy, g_app.video_backbuf, g_app.video_gc,
                                   right_x, dst.y, (unsigned int)((int)cw - right_x), (unsigned int)dst.h);
                }

                if (g_app.shm_ok) {
                    XShmPutImage(dpy, g_app.video_backbuf, g_app.video_gc, g_app.video_ximg,
                                 0, 0, dst.x, dst.y, (unsigned int)dst.w, (unsigned int)dst.h, False);
                    XSync(dpy, False);
                } else {
                    XPutImage(dpy, g_app.video_backbuf, g_app.video_gc, g_app.video_ximg,
                              0, 0, dst.x, dst.y, (unsigned int)dst.w, (unsigned int)dst.h);
                }
                rendered_video = true;
            }
            if (!direct_32) free(scale_dst);
        }
    }

    if (!rendered_video) {
        XSetForeground(dpy, g_app.video_gc, BlackPixel(dpy, screen));
        XFillRectangle(dpy, g_app.video_backbuf, g_app.video_gc, 0, 0, cw, ch);

        if (g_app.ui_rt) {
            const char *msg = g_app.media_info.has_media
                              ? g_app.media_info.title
                              : "Open a video file (Ctrl+O) or choose File -> Play Demo Video";
            XmString xs = XmStringCreateLocalized((char *)msg);
            XSetForeground(dpy, g_app.video_gc, WhitePixel(dpy, screen));
            Position ty = (Position)((int)ch / 2 - (int)g_app.line_h / 2);
            XmStringDraw(dpy, g_app.video_backbuf, g_app.ui_rt, xs, g_app.video_gc,
                         12, ty, cw > 24 ? (Dimension)(cw - 24) : 1,
                         XmALIGNMENT_CENTER, XmSTRING_DIRECTION_L_TO_R, NULL);
            XmStringFree(xs);
        }
    } else if (st->subtitle_text[0] && g_app.ui_rt) {
        /* Crisp outlined subtitle overlay near bottom of viewport */
        XmString sub_xs = XmStringCreateLtoR((char *)st->subtitle_text, XmFONTLIST_DEFAULT_TAG);
        Dimension sub_w = XmStringWidth(g_app.ui_rt, sub_xs);
        Dimension sub_h = XmStringHeight(g_app.ui_rt, sub_xs);
        int box_w = (int)sub_w + 20;
        if (box_w > (int)cw - 16) box_w = (int)cw - 16;
        int box_h = (int)sub_h + 10;
        int bx = ((int)cw - box_w) / 2;
        int by = (int)ch - box_h - 16;
        if (by < 8) by = 8;

        XSetForeground(dpy, g_app.video_gc, BlackPixel(dpy, screen));
        XFillRectangle(dpy, g_app.video_backbuf, g_app.video_gc,
                       bx, by, (unsigned int)box_w, (unsigned int)box_h);
        XSetForeground(dpy, g_app.video_gc, WhitePixel(dpy, screen));
        XmStringDraw(dpy, g_app.video_backbuf, g_app.ui_rt, sub_xs, g_app.video_gc,
                     (Position)(bx + 10), (Position)(by + 5),
                     (Dimension)(box_w > 20 ? box_w - 20 : 1),
                     XmALIGNMENT_CENTER, XmSTRING_DIRECTION_L_TO_R, NULL);
        XmStringFree(sub_xs);
    }

    XCopyArea(dpy, g_app.video_backbuf, win, g_app.video_gc, 0, 0, cw, ch, 0, 0);
    g_app.last_canvas_w = cw;
    g_app.last_canvas_h = ch;
    g_app.last_drawn_seq = st->frame_seq;
    snprintf(g_app.last_drawn_sub, sizeof(g_app.last_drawn_sub), "%s", st->subtitle_text);
    publish_video_state_property();
}

/* ---------- Double-Buffered Status Bar ---------- */

static void draw_status_bar(void)
{
    if (!g_app.status_canvas || !XtIsRealized(g_app.status_canvas)) return;
    Display *dpy = XtDisplay(g_app.status_canvas);
    Window win = XtWindow(g_app.status_canvas);
    int screen = DefaultScreen(dpy);

    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.status_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 40 || h < 12) return;

    if (!g_app.status_gc) {
        g_app.status_gc = XCreateGC(dpy, win, 0, NULL);
    }
    if (g_app.status_backbuf == None || w > g_app.sbuf_w || h > g_app.sbuf_h) {
        Dimension aw = w > 1024 ? w : 1024;
        Dimension ah = h > 64 ? h : 64;
        Pixmap next = XCreatePixmap(dpy, win, aw, ah, (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.status_backbuf != None) XFreePixmap(dpy, g_app.status_backbuf);
        g_app.status_backbuf = next;
        g_app.sbuf_w = aw;
        g_app.sbuf_h = ah;
    }

    XSetForeground(dpy, g_app.status_gc, g_app.col_bg);
    XFillRectangle(dpy, g_app.status_backbuf, g_app.status_gc, 0, 0, w, h);

    if (g_app.ui_rt) {
        XSetForeground(dpy, g_app.status_gc, g_app.col_fg);
        Position ty = (Position)(((int)h - (int)g_app.line_h) / 2);
        if (ty < 1) ty = 1;
        XRectangle clip = { 4, 0, (unsigned short)(w > 8 ? w - 8 : 1), (unsigned short)h };

        if (g_app.status_left[0]) {
            XmString xs_l = XmStringCreateLocalized(g_app.status_left);
            XmStringDraw(dpy, g_app.status_backbuf, g_app.ui_rt, xs_l, g_app.status_gc,
                         6, ty, w > 12 ? (Dimension)(w - 12) : 1,
                         XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &clip);
            XmStringFree(xs_l);
        }
        if (g_app.status_right[0] && w > 320) {
            XmString xs_r = XmStringCreateLocalized(g_app.status_right);
            XmStringDraw(dpy, g_app.status_backbuf, g_app.ui_rt, xs_r, g_app.status_gc,
                         6, ty, (Dimension)(w - 12),
                         XmALIGNMENT_END, XmSTRING_DIRECTION_L_TO_R, &clip);
            XmStringFree(xs_r);
        }
    }

    XCopyArea(dpy, g_app.status_backbuf, win, g_app.status_gc, 0, 0, w, h, 0, 0);
    g_app.status_dirty = false;
}

static void set_status_strings(const char *left, const char *right)
{
    char nl[sizeof(g_app.status_left)];
    char nr[sizeof(g_app.status_right)];
    snprintf(nl, sizeof(nl), "%s", left ? left : "");
    snprintf(nr, sizeof(nr), "%s", right ? right : "");
    if (strcmp(nl, g_app.status_left) != 0) {
        memcpy(g_app.status_left, nl, sizeof(nl));
        g_app.status_dirty = true;
    }
    if (strcmp(nr, g_app.status_right) != 0) {
        memcpy(g_app.status_right, nr, sizeof(nr));
        g_app.status_dirty = true;
    }
}

/* ---------- 100% Edge-to-Edge Live Video Desktop Icon (32x32..96x96) ---------- */

static Window find_dtwm_window(Display *dpy)
{
    Window root = RootWindow(dpy, DefaultScreen(dpy));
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

static bool query_wm_state_iconic(Display *dpy, Window win)
{
    if (g_app.atom_wm_state == None) {
        g_app.atom_wm_state = XInternAtom(dpy, "WM_STATE", True);
    }
    if (g_app.atom_wm_state == None) return false;

    Atom actual = None;
    int format = 0;
    unsigned long nitems = 0, after = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, win, g_app.atom_wm_state, 0, 2, False,
                           AnyPropertyType, &actual, &format, &nitems, &after, &data) == Success &&
        data) {
        long state = (nitems >= 1) ? ((long *)data)[0] : NormalState;
        XFree(data);
        return (state == IconicState);
    }
    if (data) XFree(data);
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

static void render_dynamic_icon(const CkVideoLiveState *st)
{
    if (!XtIsRealized(g_app.toplevel)) return;
    Display *dpy = XtDisplay(g_app.toplevel);
    Window win = XtWindow(g_app.toplevel);
    int screen = DefaultScreen(dpy);

    if (st->playing && g_app.media_info.has_video) {
        if ((g_app.wm_poll_tick++ % 40u) == 0u || g_app.cached_wm_icon_w <= 0) {
            g_app.cached_open_win_icons = dtwm_shows_open_window_icons(dpy);
            query_wm_icon_size(dpy, &g_app.cached_wm_icon_w, &g_app.cached_wm_icon_h);
            g_app.iconified = g_app.map_unmapped || query_wm_state_iconic(dpy, win);
        }
    }

    bool should_show_live = st->playing && g_app.media_info.has_video && st->frame_seq > 0 &&
                            (g_app.iconified || g_app.cached_open_win_icons);
    if (!should_show_live) {
        if (g_app.using_dyn_icon) {
            int iw = 48, ih = 48;
            query_wm_icon_size(dpy, &iw, &ih);
            about_set_window_icon_from_xpm(g_app.toplevel, iw <= 32 ? ck_video_m_pm : ck_video_l_pm);
            XtVaSetValues(g_app.toplevel, XmNiconName, "Video Player", NULL);
            g_app.using_dyn_icon = false;
            g_app.last_icon_seq = 0;
            g_app.prev_icon_title[0] = '\0';
        }
        return;
    }

    int target_w = g_app.cached_wm_icon_w > 0 ? g_app.cached_wm_icon_w : 48;
    int target_h = g_app.cached_wm_icon_h > 0 ? g_app.cached_wm_icon_h : 48;

    uint64_t t_ms = now_ms();
    bool size_changed = (!g_app.using_dyn_icon || g_app.icon_w != target_w || g_app.icon_h != target_h);
    bool state_changed = (st->paused != g_app.last_icon_paused);
    if (!size_changed && !state_changed) {
        if (st->paused && st->frame_seq == g_app.last_icon_seq) {
            return; /* 0% CPU while paused */
        }
        if (st->frame_seq == g_app.last_icon_seq) {
            return;
        }
        if (t_ms - g_app.last_icon_update_ms < ICON_MIN_DT_MS) {
            return;
        }
    }

    if (!g_app.icon_gc) {
        g_app.icon_gc = XCreateGC(dpy, win, 0, NULL);
    }

    if (g_app.dyn_icon_pixmap == None || g_app.icon_w != target_w || g_app.icon_h != target_h) {
        Pixmap next_pix = XCreatePixmap(dpy, win,
                                        (unsigned int)target_w, (unsigned int)target_h,
                                        (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.dyn_icon_pixmap != None) XFreePixmap(dpy, g_app.dyn_icon_pixmap);
        g_app.dyn_icon_pixmap = next_pix;

        if (g_app.icon_ximg) {
            g_app.icon_ximg->data = NULL;
            XDestroyImage(g_app.icon_ximg);
            g_app.icon_ximg = NULL;
        }
        free(g_app.icon_bgra);
        g_app.icon_bgra = calloc((size_t)target_w * (size_t)target_h, 4u);
        if (g_app.icon_bgra) {
            g_app.icon_ximg = XCreateImage(dpy, DefaultVisual(dpy, screen),
                                           (unsigned int)DefaultDepth(dpy, screen),
                                           ZPixmap, 0, (char *)g_app.icon_bgra,
                                           (unsigned int)target_w, (unsigned int)target_h,
                                           32, target_w * 4);
        }
        g_app.icon_w = target_w;
        g_app.icon_h = target_h;
    }

    if (!g_app.icon_bgra || !g_app.icon_ximg) return;

    /* Scale center-cropped video 100% edge-to-edge into (0, 0, target_w, target_h) */
    uint8_t *tmp_bgra = malloc((size_t)target_w * (size_t)target_h * 4u);
    if (!tmp_bgra) return;
    if (!ck_video_engine_render_bgra(g_app.engine, tmp_bgra, target_w * 4,
                                     target_w, target_h, true /* center_crop_fill */)) {
        free(tmp_bgra);
        return;
    }
    repack_bgra_to_ximage(tmp_bgra, target_w * 4, g_app.icon_ximg, target_w, target_h);
    free(tmp_bgra);

    XPutImage(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, g_app.icon_ximg,
              0, 0, 0, 0, (unsigned int)target_w, (unsigned int)target_h);

    /* Subtle crisp pause bars in bottom-right corner only when paused */
    if (st->paused) {
        int bw = target_w >= 64 ? 4 : 3;
        int bh = target_h >= 64 ? 12 : 8;
        int bx = target_w - (2 * bw + 6);
        int by = target_h - (bh + 4);
        XSetForeground(dpy, g_app.icon_gc, BlackPixel(dpy, screen));
        XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc,
                       bx - 2, by - 2, (unsigned int)(2 * bw + 6), (unsigned int)(bh + 4));
        XSetForeground(dpy, g_app.icon_gc, WhitePixel(dpy, screen));
        XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, bx, by, (unsigned int)bw, (unsigned int)bh);
        XFillRectangle(dpy, g_app.dyn_icon_pixmap, g_app.icon_gc, bx + bw + 2, by, (unsigned int)bw, (unsigned int)bh);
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

    char hms[24], icon_lbl[32];
    format_time_hms(st->position_us, hms, sizeof(hms));
    if (st->paused) {
        snprintf(icon_lbl, sizeof(icon_lbl), "|| %s", hms);
    } else {
        snprintf(icon_lbl, sizeof(icon_lbl), "%s", hms);
    }
    if (strcmp(icon_lbl, g_app.prev_icon_title) != 0) {
        XtVaSetValues(g_app.toplevel, XmNiconName, icon_lbl, NULL);
        snprintf(g_app.prev_icon_title, sizeof(g_app.prev_icon_title), "%s", icon_lbl);
    }

    g_app.last_icon_update_ms = t_ms;
    g_app.last_icon_seq = st->frame_seq;
    g_app.last_icon_paused = st->paused;
    g_app.using_dyn_icon = true;
}

/* ---------- PNG Export & X11 Clipboard Copy ---------- */

static void png_mem_write_cb(png_structp png_ptr, png_bytep data, png_size_t length)
{
    PngMemBuf *b = (PngMemBuf *)png_get_io_ptr(png_ptr);
    if (!b) return;
    if (b->len + length > b->cap) {
        size_t next = b->cap == 0 ? 65536 : b->cap * 2;
        while (next < b->len + length) next *= 2;
        uint8_t *nb = realloc(b->data, next);
        if (!nb) return;
        b->data = nb;
        b->cap = next;
    }
    memcpy(b->data + b->len, data, length);
    b->len += length;
}

static void png_mem_flush_cb(png_structp png_ptr)
{
    (void)png_ptr;
}

static bool encode_rgba_to_png_mem(const uint8_t *rgba, int w, int h,
                                   uint8_t **out_png, size_t *out_len)
{
    PngMemBuf mem = {0};
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png) return false;
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_write_struct(&png, NULL);
        return false;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        free(mem.data);
        return false;
    }
    png_set_write_fn(png, &mem, png_mem_write_cb, png_mem_flush_cb);
    png_set_IHDR(png, info, (png_uint_32)w, (png_uint_32)h, 8,
                 PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    for (int y = 0; y < h; ++y) {
        png_write_row(png, (png_const_bytep)(rgba + (size_t)y * (size_t)w * 4u));
    }
    png_write_end(png, NULL);
    png_destroy_write_struct(&png, &info);

    *out_png = mem.data;
    *out_len = mem.len;
    return mem.len > 0;
}

static void copy_current_frame_to_clipboard(void)
{
    uint8_t *rgba = NULL;
    int w = 0, h = 0;
    if (!ck_video_engine_capture_rgba(g_app.engine, &rgba, &w, &h)) {
        set_status_strings("No active video frame to copy.", g_app.status_right);
        draw_status_bar();
        return;
    }
    uint8_t *png_bytes = NULL;
    size_t png_len = 0;
    bool ok = encode_rgba_to_png_mem(rgba, w, h, &png_bytes, &png_len);
    free(rgba);
    if (!ok) return;

    free(g_app.clipboard_png);
    g_app.clipboard_png = png_bytes;
    g_app.clipboard_png_len = png_len;

    Display *dpy = XtDisplay(g_app.toplevel);
    XSetSelectionOwner(dpy, g_app.atom_clipboard, XtWindow(g_app.toplevel), CurrentTime);
    set_status_strings("Copied current video frame to clipboard (PNG).", g_app.status_right);
    draw_status_bar();
}

static bool save_current_frame_png(const char *path)
{
    uint8_t *rgba = NULL;
    int w = 0, h = 0;
    if (!ck_video_engine_capture_rgba(g_app.engine, &rgba, &w, &h)) return false;
    uint8_t *png_bytes = NULL;
    size_t png_len = 0;
    bool ok = encode_rgba_to_png_mem(rgba, w, h, &png_bytes, &png_len);
    free(rgba);
    if (!ok) return false;

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        free(png_bytes);
        return false;
    }
    bool wr = (fwrite(png_bytes, 1, png_len, fp) == png_len);
    fclose(fp);
    free(png_bytes);
    return wr;
}

/* ---------- Plasma Demo Render Progress Dialog (Double-Buffered) ---------- */

static void draw_gen_modal(void)
{
    if (!g_app.gen_canvas || !XtIsRealized(g_app.gen_canvas)) return;
    Display *dpy = XtDisplay(g_app.gen_canvas);
    Window win = XtWindow(g_app.gen_canvas);
    int screen = DefaultScreen(dpy);

    if (!g_app.gen_win_attrs_set) {
        XSetWindowAttributes swa;
        swa.bit_gravity = NorthWestGravity;
        swa.background_pixmap = None;
        XChangeWindowAttributes(dpy, win, CWBitGravity | CWBackPixmap, &swa);
        g_app.gen_win_attrs_set = true;
    }

    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.gen_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 60 || h < 20) return;

    if (!g_app.gen_gc) g_app.gen_gc = XCreateGC(dpy, win, 0, NULL);
    if (g_app.gen_backbuf == None || w > g_app.gen_buf_w || h > g_app.gen_buf_h) {
        Dimension aw = w > 1024 ? w : 1024;
        Dimension ah = h > 160 ? h : 160;
        Pixmap next = XCreatePixmap(dpy, win, aw, ah, (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.gen_backbuf != None) XFreePixmap(dpy, g_app.gen_backbuf);
        g_app.gen_backbuf = next;
        g_app.gen_buf_w = aw;
        g_app.gen_buf_h = ah;
    }

    XSetForeground(dpy, g_app.gen_gc, g_app.gen_bg);
    XFillRectangle(dpy, g_app.gen_backbuf, g_app.gen_gc, 0, 0, w, h);
    XSetForeground(dpy, g_app.gen_gc, g_app.gen_fg);

    XmRenderTable rt = g_app.gen_rt ? g_app.gen_rt : g_app.ui_rt;
    int lh = g_app.gen_line_h > 0 ? (int)g_app.gen_line_h : (g_app.line_h > 0 ? (int)g_app.line_h : 18);
    XRectangle clip = { 0, 0, (unsigned short)w, (unsigned short)h };
    if (g_app.gen_line1[0] && rt) {
        XmString xs1 = XmStringCreateLocalized(g_app.gen_line1);
        XmStringDraw(dpy, g_app.gen_backbuf, rt, xs1, g_app.gen_gc,
                     2, 2, (Dimension)(w - 4), XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &clip);
        XmStringFree(xs1);
    }
    if (g_app.gen_line2[0] && rt) {
        XmString xs2 = XmStringCreateLocalized(g_app.gen_line2);
        XmStringDraw(dpy, g_app.gen_backbuf, rt, xs2, g_app.gen_gc,
                     2, (Position)(6 + lh), (Dimension)(w - 4), XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &clip);
        XmStringFree(xs2);
    }

    int bar_y = 2 * lh + 16;
    int bar_h = 20;
    int bar_w = (int)w;
    if (bar_y + bar_h <= (int)h && bar_w > 12) {
        XSetForeground(dpy, g_app.gen_gc, g_app.gen_sel);
        XFillRectangle(dpy, g_app.gen_backbuf, g_app.gen_gc, 2, bar_y + 2,
                       (unsigned int)(bar_w - 4), (unsigned int)(bar_h - 4));
        XSetForeground(dpy, g_app.gen_gc, g_app.gen_bs);
        XDrawLine(dpy, g_app.gen_backbuf, g_app.gen_gc, 0, bar_y, bar_w - 1, bar_y);
        XDrawLine(dpy, g_app.gen_backbuf, g_app.gen_gc, 0, bar_y, 0, bar_y + bar_h - 1);
        XDrawLine(dpy, g_app.gen_backbuf, g_app.gen_gc, 1, bar_y + 1, bar_w - 2, bar_y + 1);
        XDrawLine(dpy, g_app.gen_backbuf, g_app.gen_gc, 1, bar_y + 1, 1, bar_y + bar_h - 2);
        XSetForeground(dpy, g_app.gen_gc, g_app.gen_ts);
        XDrawLine(dpy, g_app.gen_backbuf, g_app.gen_gc, 0, bar_y + bar_h - 1, bar_w - 1, bar_y + bar_h - 1);
        XDrawLine(dpy, g_app.gen_backbuf, g_app.gen_gc, bar_w - 1, bar_y, bar_w - 1, bar_y + bar_h - 1);
        XDrawLine(dpy, g_app.gen_backbuf, g_app.gen_gc, 1, bar_y + bar_h - 2, bar_w - 2, bar_y + bar_h - 2);
        XDrawLine(dpy, g_app.gen_backbuf, g_app.gen_gc, bar_w - 2, bar_y + 1, bar_w - 2, bar_y + bar_h - 2);

        int pct = g_app.gen_pct < 0 ? 0 : (g_app.gen_pct > 100 ? 100 : g_app.gen_pct);
        int fill = ((bar_w - 6) * pct) / 100;
        if (fill > 0) {
            XSetForeground(dpy, g_app.gen_gc, g_app.gen_fg);
            XFillRectangle(dpy, g_app.gen_backbuf, g_app.gen_gc, 3, bar_y + 3,
                           (unsigned int)fill, (unsigned int)(bar_h - 6));
        }
    }

    XCopyArea(dpy, g_app.gen_backbuf, win, g_app.gen_gc, 0, 0, w, h, 0, 0);
    XFlush(dpy);
}

static void on_gen_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    draw_gen_modal();
}

static void on_gen_cancel_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    g_app.gen_cancel_requested = true;
}

static void ensure_gen_dialog(void)
{
    if (g_app.gen_dialog) return;
    Widget shell = XmCreateDialogShell(g_app.toplevel, "plasmaGenShell", NULL, 0);
    XtVaSetValues(shell, XmNtitle, "Rendering Plasma Demo Video", NULL);

    Widget form = XtVaCreateWidget("genForm", xmFormWidgetClass, shell,
                                   XmNdialogStyle, XmDIALOG_FULL_APPLICATION_MODAL,
                                   XmNmarginWidth, 16,
                                   XmNmarginHeight, 14,
                                   NULL);

    /* Sample the secondary dialog's own CDE color set (background, foreground, shadows)
     * rather than mainForm's primary color set so the canvas matches the dialog seamlessly. */
    Widget ref_lbl = XtVaCreateWidget("genProbeLabel", xmLabelWidgetClass, form, NULL);
    XmRenderTable probe_rt = NULL;
    XtVaGetValues(ref_lbl,
                  XmNrenderTable, &probe_rt,
                  XmNbackground, &g_app.gen_bg,
                  XmNforeground, &g_app.gen_fg,
                  NULL);
    XmGetColors(XtScreen(form), DefaultColormapOfScreen(XtScreen(form)),
                g_app.gen_bg, NULL, &g_app.gen_ts, &g_app.gen_bs, &g_app.gen_sel);
    if (probe_rt) {
        g_app.gen_rt = XmRenderTableCopy(probe_rt, NULL, 0);
    }
    XmString probe_xs = XmStringCreateLocalized("Rendering 1080p Full HD (1920x1080)  ->  ~/Videos/ck-plasma-demo-1080p.mp4   ");
    g_app.gen_line_h = g_app.gen_rt ? XmStringHeight(g_app.gen_rt, probe_xs) : 18;
    if (g_app.gen_line_h < 14) g_app.gen_line_h = 18;
    Dimension probe_w = g_app.gen_rt ? XmStringWidth(g_app.gen_rt, probe_xs) : 560;
    XmStringFree(probe_xs);
    XtDestroyWidget(ref_lbl);

    Dimension dlg_w = probe_w + 40;
    if (dlg_w < 620) dlg_w = 620;
    XtVaSetValues(form, XmNwidth, dlg_w, NULL);
    Dimension canvas_h = (Dimension)(2 * (int)g_app.gen_line_h + 42);

    g_app.gen_canvas = XtVaCreateManagedWidget("genCanvas", xmDrawingAreaWidgetClass, form,
                                               XmNresizePolicy, XmRESIZE_NONE,
                                               XmNbackground, g_app.gen_bg,
                                               XmNforeground, g_app.gen_fg,
                                               XmNwidth, (Dimension)(dlg_w - 32),
                                               XmNheight, canvas_h,
                                               XmNtopAttachment, XmATTACH_FORM,
                                               XmNleftAttachment, XmATTACH_FORM,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               NULL);
    XtAddCallback(g_app.gen_canvas, XmNexposeCallback, on_gen_expose_cb, NULL);
    XtAddCallback(g_app.gen_canvas, XmNresizeCallback, on_gen_expose_cb, NULL);

    XmString c_xs = XmStringCreateLocalized("Cancel");
    Widget btn_c = XtVaCreateManagedWidget("genCancel", xmPushButtonWidgetClass, form,
                                           XmNlabelString, c_xs,
                                           XmNtopAttachment, XmATTACH_WIDGET,
                                           XmNtopWidget, g_app.gen_canvas,
                                           XmNtopOffset, 12,
                                           XmNbottomAttachment, XmATTACH_FORM,
                                           XmNrightAttachment, XmATTACH_FORM,
                                           XmNmarginWidth, 14,
                                           XmNmarginHeight, 4,
                                           NULL);
    XmStringFree(c_xs);
    XtAddCallback(btn_c, XmNactivateCallback, on_gen_cancel_cb, NULL);
    g_app.gen_dialog = form;
}

static bool plasma_gen_progress_pump(void *user_data, int done_frames, int total_frames)
{
    const CkPlasmaPresetInfo *info = (const CkPlasmaPresetInfo *)user_data;
    int pct = total_frames > 0 ? (done_frames * 100) / total_frames : 0;
    uint64_t t = now_ms();
    if (pct != g_app.gen_pct || done_frames >= total_frames || (t - g_app.gen_last_ui_ms) >= 40ULL) {
        g_app.gen_pct = pct;
        g_app.gen_last_ui_ms = t;
        snprintf(g_app.gen_line2, sizeof(g_app.gen_line2),
                 "Frame %d / %d  (%d%%)  -  %dx%d @ %d fps seamless loop",
                 done_frames, total_frames, pct, info->width, info->height, info->fps);
        draw_gen_modal();
        while (XtAppPending(g_app.app_ctx)) {
            XtAppProcessEvent(g_app.app_ctx, XtIMAll);
        }
    }
    return !g_app.gen_cancel_requested;
}

/* ---------- Window Sizing, Minimal Chrome & Fullscreen ---------- */

static void resize_window_for_zoom(double scale_factor)
{
    if (!g_app.media_info.has_video || g_app.fullscreen) return;
    Display *dpy = XtDisplay(g_app.toplevel);
    int screen = DefaultScreen(dpy);
    int sw = DisplayWidth(dpy, screen);
    int sh = DisplayHeight(dpy, screen);

    int disp_w = 640, disp_h = 360;
    ck_video_compute_display_size(g_app.media_info.width, g_app.media_info.height,
                                  g_app.media_info.sar_num, g_app.media_info.sar_den,
                                  g_app.aspect_mode, &disp_w, &disp_h);

    int target_vw = (int)llround((double)disp_w * scale_factor);
    int target_vh = (int)llround((double)disp_h * scale_factor);

    Dimension cur_w = 0, cur_h = 0, cv_w = 0, cv_h = 0;
    XtVaGetValues(g_app.toplevel, XmNwidth, &cur_w, XmNheight, &cur_h, NULL);
    XtVaGetValues(g_app.video_canvas, XmNwidth, &cv_w, XmNheight, &cv_h, NULL);
    int chrome_w = (cur_w > cv_w) ? ((int)cur_w - (int)cv_w) : 8;
    int chrome_h = (cur_h > cv_h) ? ((int)cur_h - (int)cv_h) : 110;

    int max_vw = sw - chrome_w - 60;
    int max_vh = sh - chrome_h - 110;
    if (target_vw > max_vw || target_vh > max_vh) {
        double fit = fmin((double)max_vw / (double)target_vw,
                          (double)max_vh / (double)target_vh);
        if (fit > 0.1 && fit < 1.0) {
            target_vw = (int)llround((double)target_vw * fit);
            target_vh = (int)llround((double)target_vh * fit);
        }
    }
    int win_w = target_vw + chrome_w;
    int win_h = target_vh + chrome_h;
    if (win_w < 460) win_w = 460;
    if (win_h < 300) win_h = 300;

    XResizeWindow(dpy, XtWindow(g_app.toplevel), (unsigned int)win_w, (unsigned int)win_h);
    XFlush(dpy);
}

static void apply_chrome_visibility(void)
{
    bool show_full = !g_app.fullscreen && !g_app.minimal_chrome;
    bool show_transport = !g_app.fullscreen;

    if (show_full) {
        if (!XtIsManaged(g_app.menubar)) XtManageChild(g_app.menubar);
        if (!XtIsManaged(g_app.status_frame)) XtManageChild(g_app.status_frame);
    } else {
        if (XtIsManaged(g_app.menubar)) XtUnmanageChild(g_app.menubar);
        if (XtIsManaged(g_app.status_frame)) XtUnmanageChild(g_app.status_frame);
    }

    if (show_transport) {
        if (!XtIsManaged(g_app.transport_form)) XtManageChild(g_app.transport_form);
        if (!XtIsManaged(g_app.seek_scale)) XtManageChild(g_app.seek_scale);
    } else {
        if (XtIsManaged(g_app.seek_scale)) XtUnmanageChild(g_app.seek_scale);
        if (XtIsManaged(g_app.transport_form)) XtUnmanageChild(g_app.transport_form);
    }

    XtVaSetValues(g_app.video_frame,
                  XmNshadowThickness, g_app.fullscreen ? 0 : 2,
                  XmNtopAttachment, show_full ? XmATTACH_WIDGET : XmATTACH_FORM,
                  XmNtopWidget, g_app.menubar,
                  XmNtopOffset, g_app.fullscreen ? 0 : 4,
                  XmNleftOffset, g_app.fullscreen ? 0 : 6,
                  XmNrightOffset, g_app.fullscreen ? 0 : 6,
                  XmNbottomAttachment, show_transport ? XmATTACH_WIDGET : XmATTACH_FORM,
                  XmNbottomWidget, g_app.seek_scale,
                  XmNbottomOffset, g_app.fullscreen ? 0 : 4,
                  NULL);

    if (show_transport) {
        XtVaSetValues(g_app.transport_form,
                      XmNbottomAttachment, show_full ? XmATTACH_WIDGET : XmATTACH_FORM,
                      XmNbottomWidget, g_app.status_frame,
                      XmNbottomOffset, show_full ? 4 : 6,
                      NULL);
    }
}

static void set_fullscreen(bool enable)
{
    if (g_app.fullscreen == enable || !XtIsRealized(g_app.toplevel)) return;
    Display *dpy = XtDisplay(g_app.toplevel);
    Window win = XtWindow(g_app.toplevel);
    Window root = DefaultRootWindow(dpy);

    if (enable) {
        Window child = None;
        unsigned int bw = 0, dp = 0;
        Window rr = None;
        int rx = 0, ry = 0;
        XGetGeometry(dpy, win, &rr, &rx, &ry, &g_app.pre_fs_w, &g_app.pre_fs_h, &bw, &dp);
        XTranslateCoordinates(dpy, win, root, 0, 0, &g_app.pre_fs_x, &g_app.pre_fs_y, &child);
    }

    g_app.fullscreen = enable;
    if (g_app.menu_toggle_fullscreen) {
        XmToggleButtonSetState(g_app.menu_toggle_fullscreen, enable ? True : False, False);
    }
    apply_chrome_visibility();

    Atom wm_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom fs_atom  = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
    XEvent xev;
    memset(&xev, 0, sizeof(xev));
    xev.type = ClientMessage;
    xev.xclient.window = win;
    xev.xclient.message_type = wm_state;
    xev.xclient.format = 32;
    xev.xclient.data.l[0] = enable ? 1 : 0;
    xev.xclient.data.l[1] = (long)fs_atom;
    XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &xev);

    if (!enable && g_app.pre_fs_w >= 200 && g_app.pre_fs_h >= 150) {
        XMoveResizeWindow(dpy, win, g_app.pre_fs_x, g_app.pre_fs_y, g_app.pre_fs_w, g_app.pre_fs_h);
    }
    XFlush(dpy);
}

/* ---------- Transport & File Loading ---------- */

static void set_loop_ui_and_engine(bool on)
{
    ck_video_engine_set_loop(g_app.engine, on);
    if (g_app.toggle_loop) XmToggleButtonSetState(g_app.toggle_loop, on ? True : False, False);
    if (g_app.menu_toggle_loop) XmToggleButtonSetState(g_app.menu_toggle_loop, on ? True : False, False);
    save_preferences();
}

static void set_mute_ui_and_engine(bool muted)
{
    ck_video_engine_set_muted(g_app.engine, muted);
    if (g_app.toggle_mute) XmToggleButtonSetState(g_app.toggle_mute, muted ? True : False, False);
    if (g_app.menu_toggle_mute) XmToggleButtonSetState(g_app.menu_toggle_mute, muted ? True : False, False);
}

static bool open_video_file(const char *path, bool autoplay, bool resize_to_fit)
{
    char err[256] = {0};
    if (!ck_video_engine_open(g_app.engine, path, autoplay, err, sizeof(err))) {
        set_status_strings(err[0] ? err : "Failed to open video file.", "");
        draw_status_bar();
        return false;
    }

    if (!realpath(path, g_app.current_file)) {
        snprintf(g_app.current_file, sizeof(g_app.current_file), "%s", path);
    }
    ck_video_engine_get_media_info(g_app.engine, &g_app.media_info);
    scan_sibling_videos(g_app.current_file);
    push_recent_file(g_app.current_file);
    rebuild_tracks_menus();

    char title[320];
    snprintf(title, sizeof(title), "%s - Video Player",
             g_app.media_info.title[0] ? g_app.media_info.title : "Video");
    XtVaSetValues(g_app.toplevel, XmNtitle, title, NULL);

    g_app.last_drawn_seq = 0;
    if (resize_to_fit && g_app.media_info.has_video && !g_app.fullscreen && XtIsRealized(g_app.toplevel)) {
        /* Auto-size sensibly (cap initial open to <= 960x600 so 4K doesn't fill entire desktop) */
        double scale = 1.0;
        if (g_app.media_info.height > 540) {
            scale = 540.0 / (double)g_app.media_info.height;
        }
        resize_window_for_zoom(scale);
    }
    update_ui_tick(true);
    return true;
}

static void play_or_render_plasma_demo(CkPlasmaVideoPreset preset)
{
    if (g_app.gen_in_progress) return;
    const CkPlasmaPresetInfo *info = ck_plasma_get_preset_info(preset);
    char mp4_path[1024];
    ck_plasma_get_demo_video_path(preset, mp4_path, sizeof(mp4_path));

    if (!ck_plasma_demo_is_current(mp4_path)) {
        ensure_gen_dialog();
        g_app.gen_cancel_requested = false;
        g_app.gen_in_progress = true;
        g_app.gen_pct = 0;
        g_app.gen_last_ui_ms = 0;
        const char *slash = strrchr(mp4_path, '/');
        const char *fname = slash ? (slash + 1) : mp4_path;
        snprintf(g_app.gen_line1, sizeof(g_app.gen_line1),
                 "Rendering %.64s  ->  ~/Videos/%.80s",
                 info->menu_label, fname);
        snprintf(g_app.gen_line2, sizeof(g_app.gen_line2),
                 "Frame 0 / %d  (0%%)", info->total_frames);

        XtManageChild(g_app.gen_dialog);
        XSync(XtDisplay(g_app.toplevel), False);
        while (XtAppPending(g_app.app_ctx)) {
            XtAppProcessEvent(g_app.app_ctx, XtIMAll);
        }
        draw_gen_modal();

        char title_tag[128];
        snprintf(title_tag, sizeof(title_tag), "CK Core Plasma Demo (%s)", info->slug);
        char err_msg[256] = {0};
        bool ok = ck_plasma_encode_demo_mp4(info->width, info->height, title_tag,
                                            mp4_path, plasma_gen_progress_pump,
                                            (void *)info, err_msg, sizeof(err_msg));

        XtUnmanageChild(g_app.gen_dialog);
        g_app.gen_in_progress = false;
        if (!ok) {
            set_status_strings(err_msg[0] ? err_msg : "Demo rendering cancelled.", "");
            draw_status_bar();
            return;
        }
    }

    /* Enable seamless loop automatically for the 240-frame C1-periodic Plasma demo */
    set_loop_ui_and_engine(true);
    open_video_file(mp4_path, true, true);
}

/* ---------- UI Timer & Controls Sync ---------- */

static void update_play_button_label(bool is_playing_active)
{
    static int prev_mode = -1;
    int mode = is_playing_active ? 1 : 0;
    if (mode == prev_mode || !g_app.btn_play) return;
    prev_mode = mode;
    XmString xs = XmStringCreateLocalized(is_playing_active ? "Pause" : "Play");
    XtVaSetValues(g_app.btn_play, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void update_ui_tick(bool force_redraw)
{
    ck_video_engine_tick(g_app.engine, &g_app.live_state);
    const CkVideoLiveState *st = &g_app.live_state;

    update_play_button_label(st->playing && !st->paused);

    /* Inhibit screensaver every 15s while actively playing unminimized video */
    if (st->playing && !st->paused && !g_app.iconified && XtIsRealized(g_app.toplevel)) {
        uint64_t t = now_ms();
        if (t - g_app.last_screensaver_poke_ms > 15000ULL) {
            XResetScreenSaver(XtDisplay(g_app.toplevel));
            g_app.last_screensaver_poke_ms = t;
        }
    }

    /* Update minimized / open-window live video desktop icon */
    render_dynamic_icon(st);

    /* Skip main-window viewport scaling & status bar redraws completely while minimized! */
    if (g_app.iconified && !force_redraw) {
        return;
    }

    draw_video_viewport(force_redraw);

    if (!g_app.user_dragging_seek && g_app.seek_scale && XtIsManaged(g_app.seek_scale)) {
        int permille = 0;
        if (st->duration_us > 0) {
            permille = (int)((st->position_us * 1000LL) / st->duration_us);
            if (permille < 0) permille = 0;
            if (permille > 1000) permille = 1000;
        }
        if (permille != g_app.last_seek_permille) {
            g_app.last_seek_permille = permille;
            g_app.updating_seek_scale = true;
            XmScaleSetValue(g_app.seek_scale, permille);
            g_app.updating_seek_scale = false;
        }
    }

    char pos_s[24], dur_s[24], left[256], right[256];
    format_time_hms(st->position_us, pos_s, sizeof(pos_s));
    format_time_hms(st->duration_us, dur_s, sizeof(dur_s));

    const char *state_lbl = !st->has_media ? "Ready"
                            : (!st->playing ? "Stopped" : (st->paused ? "Paused" : "Playing"));
    char ab_tag[48] = "";
    if (st->ab_active) {
        snprintf(ab_tag, sizeof(ab_tag), "  [A-B]");
    } else if (st->ab_start_set) {
        snprintf(ab_tag, sizeof(ab_tag), "  [A..]");
    }

    if (st->has_media) {
        if (fabs(st->speed - 1.0) > 0.01) {
            snprintf(left, sizeof(left), "%s   %s / %s   (%.2gx)%s",
                     state_lbl, pos_s, dur_s, st->speed, ab_tag);
        } else {
            snprintf(left, sizeof(left), "%s   %s / %s%s", state_lbl, pos_s, dur_s, ab_tag);
        }
        if (g_app.media_info.has_video) {
            snprintf(right, sizeof(right), "%dx%d  %.2f fps  %s%s%s%s%s",
                     g_app.media_info.width, g_app.media_info.height,
                     g_app.media_info.fps, g_app.media_info.video_codec,
                     g_app.media_info.hw_decode_active ? " [HW]" : "",
                     g_app.media_info.is_hdr ? " [HDR]" : "",
                     g_app.media_info.has_audio ? " / " : "",
                     g_app.media_info.has_audio ? g_app.media_info.audio_codec : "");
        } else {
            snprintf(right, sizeof(right), "Audio Only (%s)", g_app.media_info.audio_codec);
        }
    } else {
        snprintf(left, sizeof(left), "Ready");
        right[0] = '\0';
    }

    set_status_strings(left, right);
    if (g_app.status_dirty || force_redraw) {
        draw_status_bar();
    }
}

static void on_ui_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    update_ui_tick(false);
    g_app.ui_timer = XtAppAddTimeOut(g_app.app_ctx, UI_TICK_MS, on_ui_timer_cb, NULL);
}

/* ---------- Menu & Button Callbacks ---------- */

static void on_play_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    if (!g_app.media_info.has_media) {
        play_or_render_plasma_demo(CK_PLASMA_PRESET_720P);
        return;
    }
    ck_video_engine_toggle_pause(g_app.engine);
    update_ui_tick(true);
}

static void on_stop_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    ck_video_engine_stop(g_app.engine);
    update_ui_tick(true);
}

static void on_step_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    ck_video_engine_step_frame(g_app.engine);
    update_ui_tick(true);
}

static void seek_relative_sec(int delta_sec)
{
    CkVideoLiveState st;
    ck_video_engine_get_state(g_app.engine, &st);
    if (!st.has_media) return;
    ck_video_engine_seek_us(g_app.engine, st.position_us + (int64_t)delta_sec * 1000000LL);
    update_ui_tick(true);
}

static void on_prev_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    CkVideoLiveState st;
    ck_video_engine_get_state(g_app.engine, &st);
    if (st.has_media && st.position_us > 3000000LL) {
        ck_video_engine_seek_us(g_app.engine, 0);
        update_ui_tick(true);
        return;
    }
    if (g_app.folder_count > 1 && g_app.folder_index >= 0) {
        int prev = (g_app.folder_index - 1 + g_app.folder_count) % g_app.folder_count;
        char target[PATH_MAX];
        snprintf(target, sizeof(target), "%s", g_app.folder_files[prev]);
        open_video_file(target, true, false);
    } else if (st.has_media) {
        ck_video_engine_seek_us(g_app.engine, 0);
        update_ui_tick(true);
    }
}

static void on_next_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    if (g_app.folder_count > 1 && g_app.folder_index >= 0) {
        int next = (g_app.folder_index + 1) % g_app.folder_count;
        char target[PATH_MAX];
        snprintf(target, sizeof(target), "%s", g_app.folder_files[next]);
        open_video_file(target, true, false);
    }
}

static void on_seek_drag_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    if (g_app.updating_seek_scale) return;
    g_app.user_dragging_seek = true;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    if (cbs && g_app.media_info.duration_us > 0) {
        int64_t t = ((int64_t)cbs->value * g_app.media_info.duration_us) / 1000LL;
        ck_video_engine_seek_us(g_app.engine, t);
    }
}

static void on_seek_changed_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    if (g_app.updating_seek_scale) return;
    g_app.user_dragging_seek = false;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    if (cbs && g_app.media_info.duration_us > 0) {
        g_app.last_seek_permille = cbs->value;
        int64_t t = ((int64_t)cbs->value * g_app.media_info.duration_us) / 1000LL;
        ck_video_engine_seek_us(g_app.engine, t);
        update_ui_tick(true);
    }
}

static void on_loop_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs) set_loop_ui_and_engine(cbs->set ? true : false);
}

static void on_mute_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs) set_mute_ui_and_engine(cbs->set ? true : false);
}

static void on_vol_scale_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    if (g_app.updating_vol_scale) return;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    if (cbs) {
        ck_video_engine_set_volume(g_app.engine, cbs->value);
        if (cbs->reason == XmCR_VALUE_CHANGED) save_preferences();
    }
}

static void on_fullscreen_btn_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    set_fullscreen(!g_app.fullscreen);
}

static void on_minimal_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs) {
        g_app.minimal_chrome = cbs->set ? true : false;
        apply_chrome_visibility();
    }
}

static void on_zoom_preset_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)call_data;
    int pct = (int)(intptr_t)client_data;
    if (pct > 0) {
        resize_window_for_zoom((double)pct / 100.0);
    } else {
        draw_video_viewport(true);
    }
}

static void on_aspect_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && !cbs->set) return;
    int idx = (int)(intptr_t)client_data;
    g_app.aspect_mode = (CkVideoAspectMode)idx;
    for (int i = 0; i < 4; ++i) {
        if (g_app.aspect_items[i]) {
            XmToggleButtonSetState(g_app.aspect_items[i], (i == idx) ? True : False, False);
        }
    }
    save_preferences();
    draw_video_viewport(true);
}

static void set_playback_speed(double sp)
{
    static const double speeds[6] = { 0.25, 0.5, 1.0, 1.25, 1.5, 2.0 };
    ck_video_engine_set_speed(g_app.engine, sp);
    for (int i = 0; i < 6; ++i) {
        if (g_app.speed_items[i]) {
            XmToggleButtonSetState(g_app.speed_items[i],
                                   fabs(speeds[i] - sp) < 0.05 ? True : False, False);
        }
    }
    update_ui_tick(true);
}

static void on_speed_menu_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && !cbs->set) return;
    static const double speeds[6] = { 0.25, 0.5, 1.0, 1.25, 1.5, 2.0 };
    int idx = (int)(intptr_t)client_data;
    if (idx >= 0 && idx < 6) set_playback_speed(speeds[idx]);
}

static void on_demo_preset_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)call_data;
    CkPlasmaVideoPreset preset = (CkPlasmaVideoPreset)(intptr_t)client_data;
    play_or_render_plasma_demo(preset);
}

static void on_recent_item_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)call_data;
    int idx = (int)(intptr_t)client_data;
    if (idx >= 0 && idx < g_app.recent_count) {
        char path[PATH_MAX];
        snprintf(path, sizeof(path), "%s", g_app.recents[idx]);
        open_video_file(path, true, true);
    }
}

static void on_audio_track_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)call_data;
    int idx = (int)(intptr_t)client_data;
    ck_video_engine_select_audio_track(g_app.engine, idx);
    ck_video_engine_get_media_info(g_app.engine, &g_app.media_info);
    rebuild_tracks_menus();
}

static void on_sub_track_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)call_data;
    int idx = (int)(intptr_t)client_data;
    ck_video_engine_select_subtitle_track(g_app.engine, idx);
    ck_video_engine_get_media_info(g_app.engine, &g_app.media_info);
    rebuild_tracks_menus();
    update_ui_tick(true);
}

/* ---------- File Dialogs (Open Video / Load Subtitles / Save PNG / Stream Info) ---------- */

static void on_unmanage_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data; (void)call_data;
    XtUnmanageChild(w);
}

static void on_open_ok_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        open_video_file(path, true, true);
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_open_dialog_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget fsb = NULL;
    if (!fsb) {
        fsb = XmCreateFileSelectionDialog(g_app.toplevel, "openVideoDialog", NULL, 0);
        XtVaSetValues(XtParent(fsb), XmNtitle, "Open Video File", NULL);
        char vid_dir[1024];
        ck_video_resolve_videos_dir(vid_dir, sizeof(vid_dir));
        if (access(vid_dir, R_OK) == 0) {
            XmString dir_xs = XmStringCreateLocalized(vid_dir);
            XtVaSetValues(fsb, XmNdirectory, dir_xs, NULL);
            XmStringFree(dir_xs);
        }
        XtAddCallback(fsb, XmNokCallback, on_open_ok_cb, NULL);
        XtAddCallback(fsb, XmNcancelCallback, on_unmanage_cb, NULL);
        Widget h = XmFileSelectionBoxGetChild(fsb, XmDIALOG_HELP_BUTTON);
        if (h) XtUnmanageChild(h);
    }
    XtManageChild(fsb);
}

static void on_sub_file_ok_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        if (ck_video_engine_load_external_subtitles(g_app.engine, path)) {
            ck_video_engine_get_media_info(g_app.engine, &g_app.media_info);
            rebuild_tracks_menus();
            set_status_strings("Loaded external subtitle file.", g_app.status_right);
        } else {
            set_status_strings("Could not parse subtitle file (.srt / .vtt).", g_app.status_right);
        }
        draw_status_bar();
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_load_sub_dialog_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget fsb = NULL;
    if (!fsb) {
        fsb = XmCreateFileSelectionDialog(g_app.toplevel, "openSubDialog", NULL, 0);
        XtVaSetValues(XtParent(fsb), XmNtitle, "Load Subtitle File (.srt / .vtt)", NULL);
        XtAddCallback(fsb, XmNokCallback, on_sub_file_ok_cb, NULL);
        XtAddCallback(fsb, XmNcancelCallback, on_unmanage_cb, NULL);
        Widget h = XmFileSelectionBoxGetChild(fsb, XmDIALOG_HELP_BUTTON);
        if (h) XtUnmanageChild(h);
    }
    XtManageChild(fsb);
}

static void on_save_png_ok_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        if (save_current_frame_png(path)) {
            set_status_strings("Saved video frame as PNG.", g_app.status_right);
        } else {
            set_status_strings("Failed to save PNG frame.", g_app.status_right);
        }
        draw_status_bar();
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_save_frame_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget fsb = NULL;
    if (!fsb) {
        fsb = XmCreateFileSelectionDialog(g_app.toplevel, "saveFrameDialog", NULL, 0);
        XtVaSetValues(XtParent(fsb), XmNtitle, "Save Current Video Frame as PNG", NULL);
        XmString pat = XmStringCreateLocalized("*.png");
        XtVaSetValues(fsb, XmNpattern, pat, NULL);
        XmStringFree(pat);
        XtAddCallback(fsb, XmNokCallback, on_save_png_ok_cb, NULL);
        XtAddCallback(fsb, XmNcancelCallback, on_unmanage_cb, NULL);
        Widget h = XmFileSelectionBoxGetChild(fsb, XmDIALOG_HELP_BUTTON);
        if (h) XtUnmanageChild(h);
    }
    XtManageChild(fsb);
}

static void on_copy_frame_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    copy_current_frame_to_clipboard();
}

static void on_close_info_dialog_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)call_data;
    if (client_data) XtUnmanageChild((Widget)client_data);
}

static void on_stream_info_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget info_dlg = NULL;
    static Widget info_txt = NULL;
    if (!info_dlg) {
        Widget shell = XmCreateDialogShell(g_app.toplevel, "videoInfoShell", NULL, 0);
        XtVaSetValues(shell, XmNtitle, "Stream & Codec Information", NULL);
        info_dlg = XtVaCreateWidget("infoForm", xmFormWidgetClass, shell,
                                    XmNmarginWidth, 12, XmNmarginHeight, 12,
                                    XmNwidth, 480, XmNheight, 290, NULL);
        XmString cls_xs = XmStringCreateLocalized("Close");
        Widget btn_cls = XtVaCreateManagedWidget("btnCloseInfo", xmPushButtonWidgetClass, info_dlg,
                                                 XmNlabelString, cls_xs,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 XmNmarginWidth, 14, NULL);
        XmStringFree(cls_xs);
        XtAddCallback(btn_cls, XmNactivateCallback, on_close_info_dialog_cb, info_dlg);

        Arg targs[6];
        int tn = 0;
        XtSetArg(targs[tn], XmNeditable, False); tn++;
        XtSetArg(targs[tn], XmNeditMode, XmMULTI_LINE_EDIT); tn++;
        XtSetArg(targs[tn], XmNwordWrap, True); tn++;
        info_txt = XmCreateScrolledText(info_dlg, "streamInfoText", targs, tn);
        XtVaSetValues(XtParent(info_txt),
                      XmNtopAttachment, XmATTACH_FORM,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_WIDGET,
                      XmNbottomWidget, btn_cls,
                      XmNbottomOffset, 8, NULL);
        XtManageChild(info_txt);
    }

    char buf[2048];
    if (!g_app.media_info.has_media) {
        snprintf(buf, sizeof(buf), "No video file currently loaded.");
    } else {
        ck_video_engine_get_media_info(g_app.engine, &g_app.media_info);
        char dur[32];
        format_time_hms(g_app.media_info.duration_us, dur, sizeof(dur));
        CkVideoPresenterKind pk = ck_video_wayland_presenter_kind(g_app.wl_presenter);
        snprintf(buf, sizeof(buf),
                 "Title: %s\n"
                 "File: %s\n"
                 "Container: %s\n"
                 "Duration: %s   |   Bitrate: %.1f kbps\n\n"
                 "Video Stream:\n"
                 "  Codec: %s (%s)\n"
                 "  Decoder Backend: %s (%s)\n"
                 "  Presenter: %s (%.2fx scale)\n"
                 "  Color / Dynamic Range: %s\n"
                 "  Resolution: %d x %d (SAR %d:%d)\n"
                 "  Frame Rate: %.3f fps\n\n"
                 "Audio Stream:\n"
                 "  Codec: %s (%d channels, %d Hz)\n"
                 "  Tracks: %d audio, %d embedded subtitle%s\n",
                 g_app.media_info.title,
                 g_app.media_info.filepath,
                 g_app.media_info.container_name,
                 dur, (double)g_app.media_info.bit_rate / 1000.0,
                 g_app.media_info.has_video ? g_app.media_info.video_codec : "(None)",
                 g_app.media_info.has_video ? g_app.media_info.pix_fmt_name : "-",
                 g_app.media_info.hw_backend[0] ? g_app.media_info.hw_backend : "software",
                 g_app.media_info.hw_decode_active ? "zero-copy hardware" : "CPU software",
                 ck_video_wayland_presenter_name(pk),
                 ck_video_wayland_scale(g_app.wl_presenter),
                 g_app.media_info.hdr_summary[0] ? g_app.media_info.hdr_summary : "SDR (BT.709 / sRGB)",
                 g_app.media_info.width, g_app.media_info.height,
                 g_app.media_info.sar_num, g_app.media_info.sar_den,
                 g_app.media_info.fps,
                 g_app.media_info.has_audio ? g_app.media_info.audio_codec : "(None)",
                 g_app.media_info.audio_channels, g_app.media_info.audio_sample_rate,
                 g_app.media_info.audio_track_count,
                 g_app.media_info.subtitle_track_count,
                 g_app.media_info.has_external_subtitles ? " + external sidecar" : "");
    }
    XmTextSetString(info_txt, buf);
    XtManageChild(info_dlg);
}

static void on_about_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget about_shell = NULL;
    if (!about_shell) {
        Widget nb = about_dialog_build(g_app.toplevel, "aboutVideo", "About Video Player", &about_shell);
        about_add_standard_pages(nb, 1, "Video Player",
                                 "CK Core Video Player",
                                 "FFmpeg multimedia video player with live full-bleed minimized desktop icons",
                                 True);
    }
    XtManageChild(about_shell);
    XtPopup(XtParent(about_shell), XtGrabNone);
}

/* ---------- Dynamic Menu Rebuilders ---------- */

static void clear_pulldown_children(Widget pulldown)
{
    if (!pulldown) return;
    WidgetList kids = NULL;
    Cardinal n = 0;
    XtVaGetValues(pulldown, XmNchildren, &kids, XmNnumChildren, &n, NULL);
    while (n > 0) {
        XtDestroyWidget(kids[--n]);
    }
}

static void rebuild_recents_menu(void)
{
    if (!g_app.recent_pulldown) return;
    clear_pulldown_children(g_app.recent_pulldown);
    if (g_app.recent_count == 0) {
        XmString xs = XmStringCreateLocalized("(No recent videos)");
        Widget it = XtVaCreateManagedWidget("recEmpty", xmPushButtonWidgetClass,
                                            g_app.recent_pulldown,
                                            XmNlabelString, xs, XmNsensitive, False, NULL);
        (void)it;
        XmStringFree(xs);
        return;
    }
    for (int i = 0; i < g_app.recent_count; ++i) {
        const char *base = strrchr(g_app.recents[i], '/');
        base = base ? (base + 1) : g_app.recents[i];
        char lbl[160];
        snprintf(lbl, sizeof(lbl), "%d. %.140s", i + 1, base);
        XmString xs = XmStringCreateLocalized(lbl);
        Widget it = XtVaCreateManagedWidget("recItem", xmPushButtonWidgetClass,
                                            g_app.recent_pulldown, XmNlabelString, xs, NULL);
        XmStringFree(xs);
        XtAddCallback(it, XmNactivateCallback, on_recent_item_cb, (XtPointer)(intptr_t)i);
    }
}

static void rebuild_tracks_menus(void)
{
    if (g_app.audio_tracks_pulldown) {
        clear_pulldown_children(g_app.audio_tracks_pulldown);
        if (g_app.media_info.audio_track_count == 0) {
            XmString xs = XmStringCreateLocalized("(No audio tracks)");
            XtVaCreateManagedWidget("audNone", xmPushButtonWidgetClass,
                                    g_app.audio_tracks_pulldown,
                                    XmNlabelString, xs, XmNsensitive, False, NULL);
            XmStringFree(xs);
        } else {
            for (int i = 0; i < g_app.media_info.audio_track_count; ++i) {
                XmString xs = XmStringCreateLocalized(g_app.media_info.audio_tracks[i].label);
                Widget tb = XtVaCreateManagedWidget("audTrack", xmToggleButtonWidgetClass,
                                                    g_app.audio_tracks_pulldown,
                                                    XmNlabelString, xs,
                                                    XmNindicatorType, XmONE_OF_MANY,
                                                    XmNset, (g_app.media_info.active_audio_track == i) ? True : False,
                                                    NULL);
                XmStringFree(xs);
                XtAddCallback(tb, XmNvalueChangedCallback, on_audio_track_cb, (XtPointer)(intptr_t)i);
            }
        }
    }

    if (g_app.sub_tracks_pulldown) {
        clear_pulldown_children(g_app.sub_tracks_pulldown);
        XmString off_xs = XmStringCreateLocalized("Subtitles Off");
        Widget tb_off = XtVaCreateManagedWidget("subOff", xmToggleButtonWidgetClass,
                                                g_app.sub_tracks_pulldown,
                                                XmNlabelString, off_xs,
                                                XmNindicatorType, XmONE_OF_MANY,
                                                XmNset, (g_app.media_info.active_subtitle_track < 0) ? True : False,
                                                NULL);
        XmStringFree(off_xs);
        XtAddCallback(tb_off, XmNvalueChangedCallback, on_sub_track_cb, (XtPointer)(intptr_t)-1);

        for (int i = 0; i < g_app.media_info.subtitle_track_count; ++i) {
            XmString xs = XmStringCreateLocalized(g_app.media_info.subtitle_tracks[i].label);
            Widget tb = XtVaCreateManagedWidget("subTrack", xmToggleButtonWidgetClass,
                                                g_app.sub_tracks_pulldown,
                                                XmNlabelString, xs,
                                                XmNindicatorType, XmONE_OF_MANY,
                                                XmNset, (g_app.media_info.active_subtitle_track == i) ? True : False,
                                                NULL);
            XmStringFree(xs);
            XtAddCallback(tb, XmNvalueChangedCallback, on_sub_track_cb, (XtPointer)(intptr_t)i);
        }

        if (g_app.media_info.has_external_subtitles) {
            const char *base = strrchr(g_app.media_info.external_sub_path, '/');
            base = base ? (base + 1) : g_app.media_info.external_sub_path;
            char lbl[160];
            snprintf(lbl, sizeof(lbl), "External: %.130s", base);
            XmString xs = XmStringCreateLocalized(lbl);
            Widget tb = XtVaCreateManagedWidget("subExt", xmToggleButtonWidgetClass,
                                                g_app.sub_tracks_pulldown,
                                                XmNlabelString, xs,
                                                XmNindicatorType, XmONE_OF_MANY,
                                                XmNset, (g_app.media_info.active_subtitle_track == 100) ? True : False,
                                                NULL);
            XmStringFree(xs);
            XtAddCallback(tb, XmNvalueChangedCallback, on_sub_track_cb, (XtPointer)(intptr_t)100);
        }

        XtVaCreateManagedWidget("subSep", xmSeparatorWidgetClass, g_app.sub_tracks_pulldown, NULL);
        XmString ld_xs = XmStringCreateLocalized("Load Subtitle File (.srt / .vtt)...");
        Widget btn_ld = XtVaCreateManagedWidget("subLoad", xmPushButtonWidgetClass,
                                                g_app.sub_tracks_pulldown, XmNlabelString, ld_xs, NULL);
        XmStringFree(ld_xs);
        XtAddCallback(btn_ld, XmNactivateCallback, on_load_sub_dialog_cb, NULL);
    }
}

/* ---------- Canvas Input, Keyboard Shortcuts & Singleton IPC ---------- */

static void handle_key_press(XKeyEvent *kev)
{
    KeySym ks = XLookupKeysym(kev, 0);
    bool shift = (kev->state & ShiftMask) != 0;
    bool alt   = (kev->state & Mod1Mask) != 0;

    if (alt) {
        if (ks == XK_1) { resize_window_for_zoom(0.5); return; }
        if (ks == XK_2) { resize_window_for_zoom(1.0); return; }
        if (ks == XK_3) { resize_window_for_zoom(2.0); return; }
        if (ks == XK_0) { draw_video_viewport(true); return; }
        if (ks == XK_Return) { set_fullscreen(!g_app.fullscreen); return; }
    }

    switch (ks) {
        case XK_space:
        case XK_k:
            on_play_toggle_cb(NULL, NULL, NULL);
            break;
        case XK_s:
        case XK_S:
            if (!(kev->state & ControlMask)) on_stop_cb(NULL, NULL, NULL);
            break;
        case XK_period:
        case XK_greater:
            on_step_cb(NULL, NULL, NULL);
            break;
        case XK_f:
        case XK_F:
        case XK_F11:
            set_fullscreen(!g_app.fullscreen);
            break;
        case XK_Escape:
            if (g_app.fullscreen) set_fullscreen(false);
            break;
        case XK_m:
        case XK_M:
            set_mute_ui_and_engine(!g_app.live_state.muted);
            break;
        case XK_Left:
            seek_relative_sec(shift ? -1 : -5);
            break;
        case XK_Right:
            seek_relative_sec(shift ? 1 : 5);
            break;
        case XK_Down:
            seek_relative_sec(-30);
            break;
        case XK_Up:
            seek_relative_sec(30);
            break;
        case XK_Home:
            ck_video_engine_seek_us(g_app.engine, 0);
            update_ui_tick(true);
            break;
        case XK_Page_Up:
            on_prev_cb(NULL, NULL, NULL);
            break;
        case XK_Page_Down:
            on_next_cb(NULL, NULL, NULL);
            break;
        case XK_bracketleft: {
            double sp = g_app.live_state.speed - 0.25;
            if (sp < 0.25) sp = 0.25;
            set_playback_speed(sp);
            break;
        }
        case XK_bracketright: {
            double sp = g_app.live_state.speed + 0.25;
            if (sp > 2.0) sp = 2.0;
            set_playback_speed(sp);
            break;
        }
        case XK_BackSpace:
            set_playback_speed(1.0);
            break;
        case XK_a:
        case XK_A:
            ck_video_engine_set_ab_point(g_app.engine);
            update_ui_tick(true);
            break;
        case XK_b:
        case XK_B:
            ck_video_engine_clear_ab(g_app.engine);
            update_ui_tick(true);
            break;
        default:
            break;
    }
}

static void on_video_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    draw_video_viewport(true);
}

static void on_status_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    draw_status_bar();
}

static void on_video_input_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data;
    XmDrawingAreaCallbackStruct *cbs = (XmDrawingAreaCallbackStruct *)call_data;
    if (!cbs || !cbs->event) return;

    if (cbs->event->type == KeyPress) {
        handle_key_press(&cbs->event->xkey);
    }
}

static void on_video_button_press_eh(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w; (void)client_data;
    if (cont) *cont = True;
    if (!event || event->type != ButtonPress) return;

    XButtonEvent *bev = &event->xbutton;
    if (bev->button == Button1) {
        XmProcessTraversal(g_app.video_canvas, XmTRAVERSE_CURRENT);
        if (g_app.media_info.has_media) {
            ck_video_engine_toggle_pause(g_app.engine);
            update_ui_tick(true);
        }
    } else if (bev->button == Button4 || bev->button == Button5) {
        int delta = (bev->button == Button4) ? 5 : -5;
        int v = g_app.live_state.volume_percent + delta;
        if (v < 0) v = 0;
        if (v > 150) v = 150;
        ck_video_engine_set_volume(g_app.engine, v);
        if (g_app.scale_vol) {
            g_app.updating_vol_scale = true;
            XmScaleSetValue(g_app.scale_vol, v);
            g_app.updating_vol_scale = false;
        }
    }
}

static void toplevel_event_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w; (void)client_data;
    *cont = True;
    if (!event) return;

    Display *dpy = XtDisplay(g_app.toplevel);
    Window win = XtWindow(g_app.toplevel);

    if (event->type == UnmapNotify && event->xunmap.window == win) {
        g_app.map_unmapped = true;
        g_app.iconified = true;
        if (g_app.wl_presenter) ck_video_wayland_unmap(g_app.wl_presenter);
    } else if (event->type == MapNotify && event->xmap.window == win) {
        g_app.map_unmapped = false;
        g_app.iconified = false;
        draw_video_viewport(true);
    } else if (event->type == PropertyNotify && event->xproperty.window == win &&
               event->xproperty.atom == g_app.atom_wm_state) {
        g_app.iconified = g_app.map_unmapped || query_wm_state_iconic(dpy, win);
        if (!g_app.iconified) draw_video_viewport(true);
    } else if (event->type == KeyPress) {
        handle_key_press(&event->xkey);
    } else if (event->type == SelectionRequest) {
        XSelectionRequestEvent *req = &event->xselectionrequest;
        XSelectionEvent resp;
        memset(&resp, 0, sizeof(resp));
        resp.type = SelectionNotify;
        resp.requestor = req->requestor;
        resp.selection = req->selection;
        resp.target = req->target;
        resp.time = req->time;
        resp.property = None;

        if (req->selection == g_app.atom_clipboard && g_app.clipboard_png && g_app.clipboard_png_len > 0) {
            Atom prop = req->property != None ? req->property : req->target;
            if (req->target == g_app.atom_targets) {
                Atom targets[2] = { g_app.atom_targets, g_app.atom_image_png };
                XChangeProperty(dpy, req->requestor, prop, XA_ATOM, 32, PropModeReplace,
                                (const unsigned char *)targets, 2);
                resp.property = prop;
            } else if (req->target == g_app.atom_image_png) {
                XChangeProperty(dpy, req->requestor, prop, g_app.atom_image_png, 8, PropModeReplace,
                                g_app.clipboard_png, (int)g_app.clipboard_png_len);
                resp.property = prop;
            }
        }
        XSendEvent(dpy, req->requestor, False, 0, (XEvent *)&resp);
        XFlush(dpy);
    } else if (event->type == ClientMessage && event->xclient.message_type == g_app.atom_open_file) {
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
                                   AnyPropertyType, &actual, &format, &nitems, &after, &prop) == Success &&
                prop && nitems > 0) {
                char path[PATH_MAX];
                size_t n = nitems < sizeof(path) - 1 ? nitems : sizeof(path) - 1;
                memcpy(path, prop, n);
                path[n] = '\0';
                XFree(prop);
                open_video_file(path, true, true);
            } else if (prop) {
                XFree(prop);
            }
        }
    }
}

static bool try_forward_to_existing_instance(const char *video_file)
{
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return false;
    Atom sel = XInternAtom(dpy, CK_VIDEO_SINGLETON_ATOM, True);
    Atom open_a = XInternAtom(dpy, CK_VIDEO_OPEN_ATOM, False);
    Atom path_a = XInternAtom(dpy, CK_VIDEO_PATH_ATOM, False);
    if (sel == None) {
        XCloseDisplay(dpy);
        return false;
    }
    Window owner = XGetSelectionOwner(dpy, sel);
    if (owner == None) {
        XCloseDisplay(dpy);
        return false;
    }
    if (video_file && video_file[0]) {
        char canon[PATH_MAX];
        const char *p = realpath(video_file, canon) ? canon : video_file;
        XChangeProperty(dpy, owner, path_a, XA_STRING, 8, PropModeReplace,
                        (const unsigned char *)p, (int)strlen(p));
    }
    XClientMessageEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ClientMessage;
    ev.window = owner;
    ev.message_type = open_a;
    ev.format = 32;
    ev.data.l[0] = (video_file && video_file[0]) ? 1 : 0;
    XSendEvent(dpy, owner, False, NoEventMask, (XEvent *)&ev);
    XFlush(dpy);
    XCloseDisplay(dpy);
    return true;
}

/* ---------- Session Save & Clean Exit ---------- */

static void on_save_yourself_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    if (!g_app.session_data) return;
    session_capture_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
    session_data_set_int(g_app.session_data, "aspect", (int)g_app.aspect_mode);
    session_data_set_int(g_app.session_data, "loop", g_app.live_state.loop ? 1 : 0);
    session_data_set_int(g_app.session_data, "volume", g_app.live_state.volume_percent);
    if (g_app.current_file[0]) {
        session_data_set(g_app.session_data, "file", g_app.current_file);
        session_data_set_int(g_app.session_data, "pos_ms",
                             (int)(g_app.live_state.position_us / 1000LL));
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
    save_preferences();
    if (g_app.wl_presenter) {
        ck_video_wayland_destroy(g_app.wl_presenter);
        g_app.wl_presenter = NULL;
    }
    if (g_app.engine) {
        ck_video_engine_destroy(g_app.engine);
        g_app.engine = NULL;
    }
    if (g_app.toplevel && XtDisplay(g_app.toplevel)) {
        Display *dpy = XtDisplay(g_app.toplevel);
        destroy_video_ximage(dpy);
        if (g_app.video_backbuf != None) XFreePixmap(dpy, g_app.video_backbuf);
        if (g_app.video_gc) XFreeGC(dpy, g_app.video_gc);
        if (g_app.status_backbuf != None) XFreePixmap(dpy, g_app.status_backbuf);
        if (g_app.status_gc) XFreeGC(dpy, g_app.status_gc);
        if (g_app.gen_backbuf != None) XFreePixmap(dpy, g_app.gen_backbuf);
        if (g_app.gen_gc) XFreeGC(dpy, g_app.gen_gc);
        if (g_app.dyn_icon_pixmap != None) XFreePixmap(dpy, g_app.dyn_icon_pixmap);
        if (g_app.icon_gc) XFreeGC(dpy, g_app.icon_gc);
        if (g_app.icon_ximg) {
            g_app.icon_ximg->data = NULL;
            XDestroyImage(g_app.icon_ximg);
        }
    }
    free(g_app.icon_bgra);
    free(g_app.clipboard_png);
    free_folder_list();
    if (g_app.ui_rt) XmRenderTableFree(g_app.ui_rt);
    session_data_free(g_app.session_data);
    exit(0);
}

/* ---------- Menu Item Helper ---------- */

static Widget add_menu_btn(Widget parent, const char *name, const char *label,
                           const char *accel, const char *accel_txt,
                           XtCallbackProc cb, XtPointer client_data)
{
    XmString l_xs = XmStringCreateLocalized((char *)label);
    Arg args[8];
    int n = 0;
    XtSetArg(args[n], XmNlabelString, l_xs); n++;
    XmString a_xs = NULL;
    if (accel && accel_txt) {
        a_xs = XmStringCreateLocalized((char *)accel_txt);
        XtSetArg(args[n], XmNaccelerator, (XtArgVal)accel); n++;
        XtSetArg(args[n], XmNacceleratorText, a_xs); n++;
    }
    Widget w = XtCreateManagedWidget(name, xmPushButtonWidgetClass, parent, args, n);
    XmStringFree(l_xs);
    if (a_xs) XmStringFree(a_xs);
    if (cb) XtAddCallback(w, XmNactivateCallback, cb, client_data);
    return w;
}

/* ---------- Main Entry ---------- */

static void on_startup_demo_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    CkPlasmaVideoPreset preset = (CkPlasmaVideoPreset)(intptr_t)client_data;
    play_or_render_plasma_demo(preset);
}

int main(int argc, char **argv)
{
    memset(&g_app, 0, sizeof(g_app));
    g_app.last_seek_permille = -1;
    g_app.folder_index = -1;

    ssize_t exe_n = readlink("/proc/self/exe", g_app.exec_path, sizeof(g_app.exec_path) - 1);
    if (exe_n > 0) g_app.exec_path[exe_n] = '\0';
    else snprintf(g_app.exec_path, sizeof(g_app.exec_path), "%s", argv[0]);

    char *session_id = session_parse_argument(&argc, argv);
    bool force_new_window = false;
    int startup_demo_preset = -1;
    const char *initial_file = NULL;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: ck-video [--new-window] [--demo 720p|1080p|1440p|4k] [FILE]\n");
            free(session_id);
            return 0;
        } else if (strcmp(argv[i], "--new-window") == 0) {
            force_new_window = true;
        } else if (strcmp(argv[i], "--demo") == 0 && i + 1 < argc) {
            const char *p = argv[++i];
            if (strcmp(p, "720p") == 0) startup_demo_preset = (int)CK_PLASMA_PRESET_720P;
            else if (strcmp(p, "1440p") == 0) startup_demo_preset = (int)CK_PLASMA_PRESET_1440P;
            else if (strcmp(p, "4k") == 0 || strcmp(p, "2160p") == 0) startup_demo_preset = (int)CK_PLASMA_PRESET_4K;
            else startup_demo_preset = (int)CK_PLASMA_PRESET_1080P;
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

    if (!force_new_window && !session_id && startup_demo_preset < 0 &&
        try_forward_to_existing_instance(initial_file)) {
        return 0;
    }

    g_app.session_data = session_data_create(session_id);
    free(session_id);

    g_app.engine = ck_video_engine_create();
    g_app.wl_presenter = ck_video_wayland_create();
    load_preferences();
    ck_video_engine_get_state(g_app.engine, &g_app.live_state);

    XtSetLanguageProc(NULL, NULL, NULL);
    g_app.toplevel = XtVaAppInitialize(&g_app.app_ctx, "CkVideo", NULL, 0,
                                       &argc, argv, NULL,
                                       XmNtitle, "Video Player",
                                       XmNiconName, "Video Player",
                                       XmNbaseWidth, 0,
                                       XmNbaseHeight, 0,
                                       XmNwidth, 760,
                                       XmNheight, 520,
                                       XmNminWidth, 460,
                                       XmNminHeight, 290,
                                       NULL);

    Display *dpy = XtDisplay(g_app.toplevel);
    int screen = DefaultScreen(dpy);

    g_app.main_form = XtVaCreateManagedWidget("mainForm", xmFormWidgetClass, g_app.toplevel, NULL);

    Widget probe = XtVaCreateWidget("probeLabel", xmLabelWidgetClass, g_app.main_form, NULL);
    XmRenderTable prt = NULL;
    XtVaGetValues(probe,
                  XmNrenderTable, &prt,
                  XmNbackground, &g_app.col_bg,
                  XmNforeground, &g_app.col_fg,
                  NULL);
    XmGetColors(XtScreen(g_app.main_form), DefaultColormapOfScreen(XtScreen(g_app.main_form)),
                g_app.col_bg, NULL, &g_app.col_ts, &g_app.col_bs, &g_app.col_sel);
    if (prt) g_app.ui_rt = XmRenderTableCopy(prt, NULL, 0);
    XmString pxs = XmStringCreateLocalized("Ag09:|/()");
    g_app.line_h = g_app.ui_rt ? XmStringHeight(g_app.ui_rt, pxs) : 18;
    if (g_app.line_h < 14) g_app.line_h = 18;
    XmStringFree(pxs);
    XtDestroyWidget(probe);

    /* ---------- Menu Bar ---------- */
    g_app.menubar = XmCreateMenuBar(g_app.main_form, "menubar", NULL, 0);
    XtVaSetValues(g_app.menubar,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM, NULL);
    XtManageChild(g_app.menubar);

    /* File Menu */
    Widget file_menu = XmCreatePulldownMenu(g_app.menubar, "fileMenu", NULL, 0);
    XmString f_xs = XmStringCreateLocalized("File");
    XtVaCreateManagedWidget("fileCascade", xmCascadeButtonWidgetClass, g_app.menubar,
                            XmNlabelString, f_xs, XmNmnemonic, 'F', XmNsubMenuId, file_menu, NULL);
    XmStringFree(f_xs);

    add_menu_btn(file_menu, "miOpen", "Open Video...", "Ctrl<Key>o", "Ctrl+O", on_open_dialog_cb, NULL);

    Widget demo_menu = XmCreatePulldownMenu(file_menu, "demoMenu", NULL, 0);
    XmString dm_xs = XmStringCreateLocalized("Play Demo Video");
    XtVaCreateManagedWidget("demoCascade", xmCascadeButtonWidgetClass, file_menu,
                            XmNlabelString, dm_xs, XmNsubMenuId, demo_menu, NULL);
    XmStringFree(dm_xs);
    for (int p = 0; p < 4; ++p) {
        const CkPlasmaPresetInfo *pi = ck_plasma_get_preset_info((CkPlasmaVideoPreset)p);
        add_menu_btn(demo_menu, "miDemo", pi->menu_label, NULL, NULL,
                     on_demo_preset_cb, (XtPointer)(intptr_t)p);
    }

    g_app.recent_pulldown = XmCreatePulldownMenu(file_menu, "recentMenu", NULL, 0);
    XmString rc_xs = XmStringCreateLocalized("Recent Videos");
    XtVaCreateManagedWidget("recentCascade", xmCascadeButtonWidgetClass, file_menu,
                            XmNlabelString, rc_xs, XmNsubMenuId, g_app.recent_pulldown, NULL);
    XmStringFree(rc_xs);
    rebuild_recents_menu();

    XtVaCreateManagedWidget("sepF1", xmSeparatorWidgetClass, file_menu, NULL);
    add_menu_btn(file_menu, "miPrev", "Previous in Folder", "<Key>Prior", "PgUp", on_prev_cb, NULL);
    add_menu_btn(file_menu, "miNext", "Next in Folder", "<Key>Next", "PgDn", on_next_cb, NULL);
    XtVaCreateManagedWidget("sepF2", xmSeparatorWidgetClass, file_menu, NULL);
    add_menu_btn(file_menu, "miSaveFrame", "Save Frame as PNG...", "Ctrl<Key>s", "Ctrl+S", on_save_frame_cb, NULL);
    add_menu_btn(file_menu, "miCopyFrame", "Copy Frame to Clipboard", "Ctrl<Key>c", "Ctrl+C", on_copy_frame_cb, NULL);
    add_menu_btn(file_menu, "miInfo", "Stream & Codec Info...", "Ctrl<Key>i", "Ctrl+I", on_stream_info_cb, NULL);
    XtVaCreateManagedWidget("sepF3", xmSeparatorWidgetClass, file_menu, NULL);
    add_menu_btn(file_menu, "miExit", "Exit", "Ctrl<Key>q", "Ctrl+Q", on_quit_cb, NULL);

    /* View Menu */
    Widget view_menu = XmCreatePulldownMenu(g_app.menubar, "viewMenu", NULL, 0);
    XmString v_xs = XmStringCreateLocalized("View");
    XtVaCreateManagedWidget("viewCascade", xmCascadeButtonWidgetClass, g_app.menubar,
                            XmNlabelString, v_xs, XmNmnemonic, 'V', XmNsubMenuId, view_menu, NULL);
    XmStringFree(v_xs);

    add_menu_btn(view_menu, "miZ50",  "Half Size (50%)",      "Alt<Key>1", "Alt+1", on_zoom_preset_cb, (XtPointer)50);
    add_menu_btn(view_menu, "miZ100", "Original Size (100%)", "Alt<Key>2", "Alt+2", on_zoom_preset_cb, (XtPointer)100);
    add_menu_btn(view_menu, "miZ200", "Double Size (200%)",   "Alt<Key>3", "Alt+3", on_zoom_preset_cb, (XtPointer)200);
    add_menu_btn(view_menu, "miZFit", "Fit to Window",        "Alt<Key>0", "Alt+0", on_zoom_preset_cb, (XtPointer)0);
    XtVaCreateManagedWidget("sepV1", xmSeparatorWidgetClass, view_menu, NULL);

    static const char *const asp_labels[4] = {
        "Aspect: Auto (Native DAR)",
        "Aspect: 16:9 Widescreen",
        "Aspect: 4:3 Standard",
        "Aspect: Stretch to Fill"
    };
    for (int i = 0; i < 4; ++i) {
        XmString axs = XmStringCreateLocalized((char *)asp_labels[i]);
        g_app.aspect_items[i] = XtVaCreateManagedWidget("miAspect", xmToggleButtonWidgetClass, view_menu,
                                                        XmNlabelString, axs,
                                                        XmNindicatorType, XmONE_OF_MANY,
                                                        XmNset, ((int)g_app.aspect_mode == i) ? True : False,
                                                        NULL);
        XmStringFree(axs);
        XtAddCallback(g_app.aspect_items[i], XmNvalueChangedCallback, on_aspect_cb, (XtPointer)(intptr_t)i);
    }

    XtVaCreateManagedWidget("sepV2", xmSeparatorWidgetClass, view_menu, NULL);
    {
        XmString mxs = XmStringCreateLocalized("Minimal Chrome");
        XmString mac = XmStringCreateLocalized("Ctrl+H");
        g_app.menu_toggle_minimal = XtVaCreateManagedWidget("miMinimal", xmToggleButtonWidgetClass, view_menu,
                                                            XmNlabelString, mxs,
                                                            XmNaccelerator, "Ctrl<Key>h",
                                                            XmNacceleratorText, mac, NULL);
        XmStringFree(mxs);
        XmStringFree(mac);
        XtAddCallback(g_app.menu_toggle_minimal, XmNvalueChangedCallback, on_minimal_toggle_cb, NULL);

        XmString fsx = XmStringCreateLocalized("Fullscreen");
        XmString fsa = XmStringCreateLocalized("F11");
        g_app.menu_toggle_fullscreen = XtVaCreateManagedWidget("miFullscreen", xmToggleButtonWidgetClass, view_menu,
                                                               XmNlabelString, fsx,
                                                               XmNaccelerator, "<Key>F11",
                                                               XmNacceleratorText, fsa, NULL);
        XmStringFree(fsx);
        XmStringFree(fsa);
        XtAddCallback(g_app.menu_toggle_fullscreen, XmNvalueChangedCallback, on_fullscreen_btn_cb, NULL);
    }

    /* Play Menu */
    Widget play_menu = XmCreatePulldownMenu(g_app.menubar, "playMenu", NULL, 0);
    XmString p_xs = XmStringCreateLocalized("Play");
    XtVaCreateManagedWidget("playCascade", xmCascadeButtonWidgetClass, g_app.menubar,
                            XmNlabelString, p_xs, XmNmnemonic, 'P', XmNsubMenuId, play_menu, NULL);
    XmStringFree(p_xs);

    add_menu_btn(play_menu, "miPlay", "Play / Pause", NULL, "Space", on_play_toggle_cb, NULL);
    add_menu_btn(play_menu, "miStop", "Stop", NULL, "S", on_stop_cb, NULL);
    add_menu_btn(play_menu, "miStep", "Step 1 Frame", NULL, ".", on_step_cb, NULL);
    XtVaCreateManagedWidget("sepP1", xmSeparatorWidgetClass, play_menu, NULL);

    Widget speed_menu = XmCreatePulldownMenu(play_menu, "speedMenu", NULL, 0);
    XmString sp_xs = XmStringCreateLocalized("Playback Speed");
    XtVaCreateManagedWidget("speedCascade", xmCascadeButtonWidgetClass, play_menu,
                            XmNlabelString, sp_xs, XmNsubMenuId, speed_menu, NULL);
    XmStringFree(sp_xs);
    static const char *const sp_labels[6] = { "0.25x", "0.5x", "1.0x (Normal)", "1.25x", "1.5x", "2.0x" };
    for (int i = 0; i < 6; ++i) {
        XmString sxs = XmStringCreateLocalized((char *)sp_labels[i]);
        g_app.speed_items[i] = XtVaCreateManagedWidget("miSpeed", xmToggleButtonWidgetClass, speed_menu,
                                                       XmNlabelString, sxs,
                                                       XmNindicatorType, XmONE_OF_MANY,
                                                       XmNset, (i == 2) ? True : False, NULL);
        XmStringFree(sxs);
        XtAddCallback(g_app.speed_items[i], XmNvalueChangedCallback, on_speed_menu_cb, (XtPointer)(intptr_t)i);
    }

    {
        XmString lpx = XmStringCreateLocalized("Loop Playback");
        XmString lpa = XmStringCreateLocalized("Ctrl+L");
        g_app.menu_toggle_loop = XtVaCreateManagedWidget("miLoop", xmToggleButtonWidgetClass, play_menu,
                                                         XmNlabelString, lpx,
                                                         XmNset, g_app.live_state.loop ? True : False,
                                                         XmNaccelerator, "Ctrl<Key>l",
                                                         XmNacceleratorText, lpa, NULL);
        XmStringFree(lpx);
        XmStringFree(lpa);
        XtAddCallback(g_app.menu_toggle_loop, XmNvalueChangedCallback, on_loop_cb, NULL);

        XmString mtx = XmStringCreateLocalized("Mute Audio");
        g_app.menu_toggle_mute = XtVaCreateManagedWidget("miMute", xmToggleButtonWidgetClass, play_menu,
                                                         XmNlabelString, mtx, NULL);
        XmStringFree(mtx);
        XtAddCallback(g_app.menu_toggle_mute, XmNvalueChangedCallback, on_mute_cb, NULL);
    }

    /* Tracks Menu */
    Widget tracks_menu = XmCreatePulldownMenu(g_app.menubar, "tracksMenu", NULL, 0);
    XmString tr_xs = XmStringCreateLocalized("Tracks");
    XtVaCreateManagedWidget("tracksCascade", xmCascadeButtonWidgetClass, g_app.menubar,
                            XmNlabelString, tr_xs, XmNmnemonic, 'T', XmNsubMenuId, tracks_menu, NULL);
    XmStringFree(tr_xs);

    g_app.audio_tracks_pulldown = XmCreatePulldownMenu(tracks_menu, "audioTracksMenu", NULL, 0);
    XmString at_xs = XmStringCreateLocalized("Audio Track");
    XtVaCreateManagedWidget("audioTracksCascade", xmCascadeButtonWidgetClass, tracks_menu,
                            XmNlabelString, at_xs, XmNsubMenuId, g_app.audio_tracks_pulldown, NULL);
    XmStringFree(at_xs);

    g_app.sub_tracks_pulldown = XmCreatePulldownMenu(tracks_menu, "subTracksMenu", NULL, 0);
    XmString st_xs = XmStringCreateLocalized("Subtitles");
    XtVaCreateManagedWidget("subTracksCascade", xmCascadeButtonWidgetClass, tracks_menu,
                            XmNlabelString, st_xs, XmNsubMenuId, g_app.sub_tracks_pulldown, NULL);
    XmStringFree(st_xs);
    rebuild_tracks_menus();

    /* Help Menu */
    Widget help_menu = XmCreatePulldownMenu(g_app.menubar, "helpMenu", NULL, 0);
    XmString h_xs = XmStringCreateLocalized("Help");
    Widget help_cas = XtVaCreateManagedWidget("helpCascade", xmCascadeButtonWidgetClass, g_app.menubar,
                                              XmNlabelString, h_xs, XmNmnemonic, 'H', XmNsubMenuId, help_menu, NULL);
    XmStringFree(h_xs);
    XtVaSetValues(g_app.menubar, XmNmenuHelpWidget, help_cas, NULL);
    add_menu_btn(help_menu, "miAbout", "About Video Player...", NULL, NULL, on_about_cb, NULL);

    /* ---------- Bottom Double-Buffered Status Bar ---------- */
    Dimension status_h = (Dimension)((int)g_app.line_h + 8);
    g_app.status_frame = XtVaCreateManagedWidget("statusFrame", xmFrameWidgetClass, g_app.main_form,
                                                 XmNshadowType, XmSHADOW_IN,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNbottomOffset, 4,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNleftOffset, 6,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 XmNrightOffset, 6,
                                                 NULL);
    g_app.status_canvas = XtVaCreateManagedWidget("statusCanvas", xmDrawingAreaWidgetClass, g_app.status_frame,
                                                  XmNresizePolicy, XmRESIZE_NONE,
                                                  XmNheight, status_h,
                                                  XmNbackground, g_app.col_bg,
                                                  XmNforeground, g_app.col_fg,
                                                  NULL);
    XtAddCallback(g_app.status_canvas, XmNexposeCallback, on_status_expose_cb, NULL);
    XtAddCallback(g_app.status_canvas, XmNresizeCallback, on_status_expose_cb, NULL);

    /* ---------- Fixed-Height Single-Row Transport Bar ---------- */
    g_app.transport_form = XtVaCreateManagedWidget("transportForm", xmFormWidgetClass, g_app.main_form,
                                                   XmNbottomAttachment, XmATTACH_WIDGET,
                                                   XmNbottomWidget, g_app.status_frame,
                                                   XmNbottomOffset, 4,
                                                   XmNleftAttachment, XmATTACH_FORM,
                                                   XmNleftOffset, 6,
                                                   XmNrightAttachment, XmATTACH_FORM,
                                                   XmNrightOffset, 6,
                                                   NULL);

    Widget left_rc = XtVaCreateManagedWidget("leftTransportRc", xmRowColumnWidgetClass, g_app.transport_form,
                                             XmNorientation, XmHORIZONTAL,
                                             XmNpacking, XmPACK_TIGHT,
                                             XmNspacing, 5,
                                             XmNmarginHeight, 2,
                                             XmNmarginWidth, 0,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNbottomAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             NULL);

    struct { const char *name; const char *lbl; XtCallbackProc cb; Widget *out; } tbtns[] = {
        { "btnPrev", "|<<",   on_prev_cb,        NULL },
        { "btnPlay", "Pause", on_play_toggle_cb, &g_app.btn_play },
        { "btnStop", "Stop",  on_stop_cb,        NULL },
        { "btnStep", ".|",    on_step_cb,        NULL },
        { "btnNext", ">>|",   on_next_cb,        NULL }
    };
    for (size_t i = 0; i < sizeof(tbtns) / sizeof(tbtns[0]); ++i) {
        XmString bxs = XmStringCreateLocalized((char *)tbtns[i].lbl);
        Widget b = XtVaCreateManagedWidget(tbtns[i].name, xmPushButtonWidgetClass, left_rc,
                                           XmNlabelString, bxs,
                                           XmNmarginWidth, (i == 1) ? 12 : 8,
                                           XmNmarginHeight, 4,
                                           NULL);
        XmStringFree(bxs);
        if (i == 1) {
            XmString play_xs = XmStringCreateLocalized("Play");
            XtVaSetValues(b, XmNrecomputeSize, False, XmNlabelString, play_xs, NULL);
            XmStringFree(play_xs);
        }
        XtAddCallback(b, XmNactivateCallback, tbtns[i].cb, NULL);
        if (tbtns[i].out) *tbtns[i].out = b;
    }

    XmString lp_xs = XmStringCreateLocalized("Loop");
    g_app.toggle_loop = XtVaCreateManagedWidget("toggleLoop", xmToggleButtonWidgetClass, left_rc,
                                                XmNlabelString, lp_xs,
                                                XmNset, g_app.live_state.loop ? True : False,
                                                NULL);
    XmStringFree(lp_xs);
    XtAddCallback(g_app.toggle_loop, XmNvalueChangedCallback, on_loop_cb, NULL);

    /* Right-side Fullscreen + Volume + Mute */
    XmString fs_xs = XmStringCreateLocalized("Fullscreen");
    g_app.btn_fullscreen = XtVaCreateManagedWidget("btnFullscreen", xmPushButtonWidgetClass, g_app.transport_form,
                                                   XmNlabelString, fs_xs,
                                                   XmNmarginWidth, 10,
                                                   XmNmarginHeight, 4,
                                                   XmNtopAttachment, XmATTACH_FORM,
                                                   XmNtopOffset, 2,
                                                   XmNbottomAttachment, XmATTACH_FORM,
                                                   XmNbottomOffset, 2,
                                                   XmNrightAttachment, XmATTACH_FORM,
                                                   NULL);
    XmStringFree(fs_xs);
    XtAddCallback(g_app.btn_fullscreen, XmNactivateCallback, on_fullscreen_btn_cb, NULL);

    g_app.scale_vol = XtVaCreateManagedWidget("scaleVol", xmScaleWidgetClass, g_app.transport_form,
                                              XmNorientation, XmHORIZONTAL,
                                              XmNminimum, 0,
                                              XmNmaximum, 150,
                                              XmNvalue, g_app.live_state.volume_percent,
                                              XmNshowValue, False,
                                              XmNscaleWidth, 95,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNtopOffset, 6,
                                              XmNbottomAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_WIDGET,
                                              XmNrightWidget, g_app.btn_fullscreen,
                                              XmNrightOffset, 8,
                                              NULL);
    XtAddCallback(g_app.scale_vol, XmNdragCallback, on_vol_scale_cb, NULL);
    XtAddCallback(g_app.scale_vol, XmNvalueChangedCallback, on_vol_scale_cb, NULL);

    XmString mt_xs = XmStringCreateLocalized("Mute");
    g_app.toggle_mute = XtVaCreateManagedWidget("toggleMute", xmToggleButtonWidgetClass, g_app.transport_form,
                                                XmNlabelString, mt_xs,
                                                XmNtopAttachment, XmATTACH_FORM,
                                                XmNbottomAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_WIDGET,
                                                XmNrightWidget, g_app.scale_vol,
                                                XmNrightOffset, 6,
                                                NULL);
    XmStringFree(mt_xs);
    XtAddCallback(g_app.toggle_mute, XmNvalueChangedCallback, on_mute_cb, NULL);

    /* ---------- Timeline Scrubber Scale ---------- */
    g_app.seek_scale = XtVaCreateManagedWidget("seekScale", xmScaleWidgetClass, g_app.main_form,
                                               XmNorientation, XmHORIZONTAL,
                                               XmNminimum, 0,
                                               XmNmaximum, 1000,
                                               XmNvalue, 0,
                                               XmNshowValue, False,
                                               XmNbottomAttachment, XmATTACH_WIDGET,
                                               XmNbottomWidget, g_app.transport_form,
                                               XmNbottomOffset, 4,
                                               XmNleftAttachment, XmATTACH_FORM,
                                               XmNleftOffset, 6,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               XmNrightOffset, 6,
                                               NULL);
    XtAddCallback(g_app.seek_scale, XmNdragCallback, on_seek_drag_cb, NULL);
    XtAddCallback(g_app.seek_scale, XmNvalueChangedCallback, on_seek_changed_cb, NULL);

    /* ---------- Sunken 3D Video Viewport ---------- */
    g_app.video_frame = XtVaCreateManagedWidget("videoFrame", xmFrameWidgetClass, g_app.main_form,
                                                XmNshadowType, XmSHADOW_IN,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, g_app.menubar,
                                                XmNtopOffset, 4,
                                                XmNbottomAttachment, XmATTACH_WIDGET,
                                                XmNbottomWidget, g_app.seek_scale,
                                                XmNbottomOffset, 4,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNleftOffset, 6,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                XmNrightOffset, 6,
                                                NULL);
    g_app.video_canvas = XtVaCreateManagedWidget("videoCanvas", xmDrawingAreaWidgetClass, g_app.video_frame,
                                                 XmNresizePolicy, XmRESIZE_NONE,
                                                 XmNbackground, BlackPixel(dpy, screen),
                                                 XmNtraversalOn, True,
                                                 NULL);
    XtAddCallback(g_app.video_canvas, XmNexposeCallback, on_video_expose_cb, NULL);
    XtAddCallback(g_app.video_canvas, XmNresizeCallback, on_video_expose_cb, NULL);
    XtAddCallback(g_app.video_canvas, XmNinputCallback, on_video_input_cb, NULL);
    XtAddEventHandler(g_app.video_canvas, ButtonPressMask, False, on_video_button_press_eh, NULL);

    /* Restore CDE session if present */
    if (session_load(g_app.toplevel, g_app.session_data)) {
        session_apply_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
        g_app.aspect_mode = (CkVideoAspectMode)session_data_get_int(g_app.session_data, "aspect", (int)g_app.aspect_mode);
        bool sess_loop = session_data_get_int(g_app.session_data, "loop", g_app.live_state.loop ? 1 : 0) != 0;
        set_loop_ui_and_engine(sess_loop);
        int sess_vol = session_data_get_int(g_app.session_data, "volume", g_app.live_state.volume_percent);
        ck_video_engine_set_volume(g_app.engine, sess_vol);
        XmScaleSetValue(g_app.scale_vol, sess_vol);
        const char *sess_file = session_data_get(g_app.session_data, "file");
        if (sess_file && sess_file[0] && !initial_file) {
            if (open_video_file(sess_file, false, false)) {
                int pos_ms = session_data_get_int(g_app.session_data, "pos_ms", 0);
                if (pos_ms > 0) ck_video_engine_seek_us(g_app.engine, (int64_t)pos_ms * 1000LL);
            }
        }
    }

    XtRealizeWidget(g_app.toplevel);

    {
        XSetWindowAttributes swa;
        swa.bit_gravity = ForgetGravity;
        swa.background_pixmap = None;
        XChangeWindowAttributes(dpy, XtWindow(g_app.video_canvas), CWBitGravity | CWBackPixmap, &swa);
        swa.bit_gravity = NorthWestGravity;
        XChangeWindowAttributes(dpy, XtWindow(g_app.status_canvas), CWBitGravity | CWBackPixmap, &swa);
    }
    {
        int iw = 48, ih = 48;
        query_wm_icon_size(dpy, &iw, &ih);
        about_set_window_icon_from_xpm(g_app.toplevel, iw <= 32 ? ck_video_m_pm : ck_video_l_pm);
    }

    g_app.atom_singleton = XInternAtom(dpy, CK_VIDEO_SINGLETON_ATOM, False);
    g_app.atom_open_file = XInternAtom(dpy, CK_VIDEO_OPEN_ATOM, False);
    g_app.atom_open_path = XInternAtom(dpy, CK_VIDEO_PATH_ATOM, False);
    g_app.atom_wm_state  = XInternAtom(dpy, "WM_STATE", False);
    g_app.atom_clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    g_app.atom_targets   = XInternAtom(dpy, "TARGETS", False);
    g_app.atom_image_png = XInternAtom(dpy, "image/png", False);

    if (!force_new_window) {
        XSetSelectionOwner(dpy, g_app.atom_singleton, XtWindow(g_app.toplevel), CurrentTime);
    }
    XtAddEventHandler(g_app.toplevel,
                      StructureNotifyMask | PropertyChangeMask | KeyPressMask | NoEventMask,
                      True, toplevel_event_handler, NULL);

    Atom wm_delete = XmInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_delete, on_quit_cb, NULL);
    Atom wm_save = XmInternAtom(dpy, "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_save, on_save_yourself_cb, NULL);

    if (initial_file) {
        open_video_file(initial_file, true, true);
    } else {
        update_ui_tick(true);
        if (startup_demo_preset >= 0) {
            XtAppAddTimeOut(g_app.app_ctx, 120, on_startup_demo_timer_cb,
                            (XtPointer)(intptr_t)startup_demo_preset);
        }
    }

    g_app.ui_timer = XtAppAddTimeOut(g_app.app_ctx, UI_TICK_MS, on_ui_timer_cb, NULL);
    XtAppMainLoop(g_app.app_ctx);
    return 0;
}
