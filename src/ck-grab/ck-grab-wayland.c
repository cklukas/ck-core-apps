/*
 * ck-grab-wayland.c - Wayland zwlr_screencopy_manager_v1 backend for ck-grab.
 */

#include "ck-grab-wayland.h"

#ifdef HAVE_WAYLAND_SCREENCOPY

#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "wlr-screencopy-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "wlr-data-control-unstable-v1-client-protocol.h"
#ifdef HAVE_XDG_OUTPUT_PROTOCOL
#include "xdg-output-unstable-v1-client-protocol.h"
#endif

#define MAX_GRAB_OUTPUTS 16

typedef struct {
    struct wl_output *wl_out;
#ifdef HAVE_XDG_OUTPUT_PROTOCOL
    struct zxdg_output_v1 *xdg_out;
#endif
    int x, y;
    int logical_w, logical_h;
    int mode_w, mode_h;
    int has_xdg_pos;

    /* Screencopy frame state */
    struct zwlr_screencopy_frame_v1 *frame;
    uint32_t fmt;
    uint32_t width, height, stride;
    uint32_t flags;
    int got_buffer_info;
    int buffer_done;
    int copy_sent;
    int ready;
    int failed;

    int shm_fd;
    size_t shm_size;
    void *shm_data;
    struct wl_shm_pool *pool;
    struct wl_buffer *buffer;
} GrabWaylandOutput;

typedef struct {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_shm *shm;
    struct zwlr_screencopy_manager_v1 *screencopy_mgr;
    uint32_t screencopy_ver;
#ifdef HAVE_XDG_OUTPUT_PROTOCOL
    struct zxdg_output_manager_v1 *xdg_out_mgr;
#endif
    GrabWaylandOutput outputs[MAX_GRAB_OUTPUTS];
    int num_outputs;
} GrabWaylandCtx;

static int create_anon_shm_fd(size_t size)
{
    char name[64];
    static unsigned int seq = 0;
    snprintf(name, sizeof(name), "/ck-grab-%d-%u", (int)getpid(), ++seq);
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return -1;
    shm_unlink(name);
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* --- wl_output listener --- */
static void out_geometry(void *data, struct wl_output *wl_out, int32_t x, int32_t y,
                         int32_t phys_w, int32_t phys_h, int32_t subpixel,
                         const char *make, const char *model, int32_t transform)
{
    (void)wl_out; (void)phys_w; (void)phys_h; (void)subpixel;
    (void)make; (void)model; (void)transform;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    if (!o->has_xdg_pos) {
        o->x = x;
        o->y = y;
    }
}

static void out_mode(void *data, struct wl_output *wl_out, uint32_t flags,
                     int32_t width, int32_t height, int32_t refresh)
{
    (void)wl_out; (void)refresh;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    if ((flags & WL_OUTPUT_MODE_CURRENT) || o->mode_w == 0) {
        o->mode_w = width;
        o->mode_h = height;
    }
}

static void out_done(void *data, struct wl_output *wl_out) { (void)data; (void)wl_out; }
static void out_scale(void *data, struct wl_output *wl_out, int32_t factor) { (void)data; (void)wl_out; (void)factor; }
static void out_name(void *data, struct wl_output *wl_out, const char *name) { (void)data; (void)wl_out; (void)name; }
static void out_desc(void *data, struct wl_output *wl_out, const char *desc) { (void)data; (void)wl_out; (void)desc; }

static const struct wl_output_listener out_listener = {
    .geometry = out_geometry,
    .mode = out_mode,
    .done = out_done,
    .scale = out_scale,
    .name = out_name,
    .description = out_desc,
};

#ifdef HAVE_XDG_OUTPUT_PROTOCOL
static void xdg_out_pos(void *data, struct zxdg_output_v1 *xo, int32_t x, int32_t y)
{
    (void)xo;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    o->x = x;
    o->y = y;
    o->has_xdg_pos = 1;
}

static void xdg_out_size(void *data, struct zxdg_output_v1 *xo, int32_t w, int32_t h)
{
    (void)xo;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    o->logical_w = w;
    o->logical_h = h;
}

static void xdg_out_done(void *data, struct zxdg_output_v1 *xo) { (void)data; (void)xo; }
static void xdg_out_name(void *data, struct zxdg_output_v1 *xo, const char *n) { (void)data; (void)xo; (void)n; }
static void xdg_out_desc(void *data, struct zxdg_output_v1 *xo, const char *d) { (void)data; (void)xo; (void)d; }

static const struct zxdg_output_v1_listener xdg_out_listener = {
    .logical_position = xdg_out_pos,
    .logical_size = xdg_out_size,
    .done = xdg_out_done,
    .name = xdg_out_name,
    .description = xdg_out_desc,
};
#endif

/* --- zwlr_screencopy_frame_v1 listener --- */
static void start_frame_copy(GrabWaylandCtx *ctx, GrabWaylandOutput *o)
{
    if (o->copy_sent || o->failed || !o->got_buffer_info) return;
    o->shm_size = (size_t)o->stride * (size_t)o->height;
    if (o->shm_size == 0) {
        o->failed = 1;
        return;
    }
    o->shm_fd = create_anon_shm_fd(o->shm_size);
    if (o->shm_fd < 0) {
        o->failed = 1;
        return;
    }
    o->shm_data = mmap(NULL, o->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, o->shm_fd, 0);
    if (o->shm_data == MAP_FAILED) {
        o->shm_data = NULL;
        close(o->shm_fd);
        o->shm_fd = -1;
        o->failed = 1;
        return;
    }
    o->pool = wl_shm_create_pool(ctx->shm, o->shm_fd, (int32_t)o->shm_size);
    o->buffer = wl_shm_pool_create_buffer(
        o->pool, 0, (int32_t)o->width, (int32_t)o->height, (int32_t)o->stride, o->fmt
    );
    o->copy_sent = 1;
    zwlr_screencopy_frame_v1_copy(o->frame, o->buffer);
}

static void sc_buffer(void *data, struct zwlr_screencopy_frame_v1 *frame,
                      uint32_t format, uint32_t width, uint32_t height, uint32_t stride)
{
    (void)frame;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    if (format == WL_SHM_FORMAT_ARGB8888 || format == WL_SHM_FORMAT_XRGB8888 ||
        format == WL_SHM_FORMAT_ABGR8888 || format == WL_SHM_FORMAT_XBGR8888) {
        o->fmt = format;
        o->width = width;
        o->height = height;
        o->stride = stride;
        o->got_buffer_info = 1;
    }
}

static void sc_flags(void *data, struct zwlr_screencopy_frame_v1 *frame, uint32_t flags)
{
    (void)frame;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    o->flags = flags;
}

static void sc_ready(void *data, struct zwlr_screencopy_frame_v1 *frame,
                     uint32_t tv_sec_hi, uint32_t tv_sec_lo, uint32_t tv_nsec)
{
    (void)frame; (void)tv_sec_hi; (void)tv_sec_lo; (void)tv_nsec;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    o->ready = 1;
}

static void sc_failed(void *data, struct zwlr_screencopy_frame_v1 *frame)
{
    (void)frame;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    o->failed = 1;
}

static void sc_damage(void *data, struct zwlr_screencopy_frame_v1 *frame,
                      uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    (void)data; (void)frame; (void)x; (void)y; (void)w; (void)h;
}

static void sc_dmabuf(void *data, struct zwlr_screencopy_frame_v1 *frame,
                      uint32_t fmt, uint32_t w, uint32_t h)
{
    (void)data; (void)frame; (void)fmt; (void)w; (void)h;
}

static void sc_buffer_done(void *data, struct zwlr_screencopy_frame_v1 *frame)
{
    (void)frame;
    GrabWaylandOutput *o = (GrabWaylandOutput *)data;
    o->buffer_done = 1;
}

static const struct zwlr_screencopy_frame_v1_listener sc_listener = {
    .buffer = sc_buffer,
    .flags = sc_flags,
    .ready = sc_ready,
    .failed = sc_failed,
    .damage = sc_damage,
    .linux_dmabuf = sc_dmabuf,
    .buffer_done = sc_buffer_done,
};

/* --- wl_registry --- */
static void reg_global(void *data, struct wl_registry *reg, uint32_t name,
                       const char *iface, uint32_t version)
{
    GrabWaylandCtx *ctx = (GrabWaylandCtx *)data;
    if (strcmp(iface, wl_shm_interface.name) == 0) {
        ctx->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, zwlr_screencopy_manager_v1_interface.name) == 0) {
        uint32_t v = version < 3 ? version : 3;
        ctx->screencopy_ver = v;
        ctx->screencopy_mgr = wl_registry_bind(reg, name, &zwlr_screencopy_manager_v1_interface, v);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && ctx->num_outputs < MAX_GRAB_OUTPUTS) {
        uint32_t v = version < 4 ? version : 4;
        GrabWaylandOutput *o = &ctx->outputs[ctx->num_outputs++];
        memset(o, 0, sizeof(*o));
        o->shm_fd = -1;
        o->wl_out = wl_registry_bind(reg, name, &wl_output_interface, v);
        wl_output_add_listener(o->wl_out, &out_listener, o);
    }
#ifdef HAVE_XDG_OUTPUT_PROTOCOL
    else if (strcmp(iface, zxdg_output_manager_v1_interface.name) == 0) {
        uint32_t v = version < 3 ? version : 3;
        ctx->xdg_out_mgr = wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, v);
    }
#endif
}

static void reg_remove(void *data, struct wl_registry *reg, uint32_t name)
{
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener reg_listener = {
    .global = reg_global,
    .global_remove = reg_remove,
};

static int lowest_bit_ul(unsigned long v)
{
    int s = 0;
    if (!v) return 0;
    while ((v & 1UL) == 0) { v >>= 1; s++; }
    return s;
}

static int count_bits_ul(unsigned long v)
{
    int c = 0;
    while (v) { c += (int)(v & 1UL); v >>= 1; }
    return c;
}

static unsigned long pack_rgb_for_ximage(const XImage *img, unsigned char r, unsigned char g, unsigned char b)
{
    int rs = lowest_bit_ul(img->red_mask), rb = count_bits_ul(img->red_mask);
    int gs = lowest_bit_ul(img->green_mask), gb = count_bits_ul(img->green_mask);
    int bs = lowest_bit_ul(img->blue_mask), bb = count_bits_ul(img->blue_mask);
    unsigned long rv = rb > 0 ? ((unsigned long)r * ((1UL << rb) - 1UL) + 127U) / 255U : 0;
    unsigned long gv = gb > 0 ? ((unsigned long)g * ((1UL << gb) - 1UL) + 127U) / 255U : 0;
    unsigned long bv = bb > 0 ? ((unsigned long)b * ((1UL << bb) - 1UL) + 127U) / 255U : 0;
    return ((rv << rs) & img->red_mask) | ((gv << gs) & img->green_mask) | ((bv << bs) & img->blue_mask);
}

static int query_active_window_crop(Display *dpy, int include_frame,
                                    int *cx, int *cy, int *cw, int *ch)
{
    if (!dpy) return 0;
    Window root = DefaultRootWindow(dpy);

    /* 1. Prefer dtwm-wayland _DT_ACTIVE_WINDOW_BOX (covers both native Wayland and XWayland windows) */
    Atom box_atom = XInternAtom(dpy, "_DT_ACTIVE_WINDOW_BOX", True);
    if (box_atom != None) {
        Atom actual = None;
        int fmt = 0;
        unsigned long nitems = 0, after = 0;
        unsigned char *data = NULL;
        if (XGetWindowProperty(dpy, root, box_atom, 0, 8, False, AnyPropertyType,
                               &actual, &fmt, &nitems, &after, &data) == Success && data) {
            if (fmt == 32 && nitems >= 8) {
                const long *vals = (const long *)data;
                if (include_frame) {
                    *cx = (int)vals[0]; *cy = (int)vals[1];
                    *cw = (int)vals[2]; *ch = (int)vals[3];
                } else {
                    *cx = (int)vals[4]; *cy = (int)vals[5];
                    *cw = (int)vals[6]; *ch = (int)vals[7];
                }
                XFree(data);
                return (*cw > 0 && *ch > 0) ? 1 : 0;
            } else if (fmt == 8 && nitems >= 32) {
                int32_t vals[8];
                memcpy(vals, data, sizeof(vals));
                if (include_frame) {
                    *cx = (int)vals[0]; *cy = (int)vals[1];
                    *cw = (int)vals[2]; *ch = (int)vals[3];
                } else {
                    *cx = (int)vals[4]; *cy = (int)vals[5];
                    *cw = (int)vals[6]; *ch = (int)vals[7];
                }
                XFree(data);
                return (*cw > 0 && *ch > 0) ? 1 : 0;
            }
            XFree(data);
        }
    }

    /* 2. Fallback: XWayland focused window */
    Window focus = None;
    int revert = 0;
    XGetInputFocus(dpy, &focus, &revert);
    if (focus != None && focus != PointerRoot && focus != root) {
        XWindowAttributes attr;
        Window child = None;
        int rx = 0, ry = 0;
        if (XGetWindowAttributes(dpy, focus, &attr) && attr.map_state == IsViewable &&
            XTranslateCoordinates(dpy, focus, root, 0, 0, &rx, &ry, &child)) {
            *cx = rx; *cy = ry;
            *cw = attr.width; *ch = attr.height;
            return (*cw > 0 && *ch > 0) ? 1 : 0;
        }
    }
    return 0;
}

static void cleanup_wayland_ctx(GrabWaylandCtx *ctx)
{
    for (int i = 0; i < ctx->num_outputs; ++i) {
        GrabWaylandOutput *o = &ctx->outputs[i];
        if (o->frame) zwlr_screencopy_frame_v1_destroy(o->frame);
        if (o->buffer) wl_buffer_destroy(o->buffer);
        if (o->pool) wl_shm_pool_destroy(o->pool);
        if (o->shm_data) munmap(o->shm_data, o->shm_size);
        if (o->shm_fd >= 0) close(o->shm_fd);
#ifdef HAVE_XDG_OUTPUT_PROTOCOL
        if (o->xdg_out) zxdg_output_v1_destroy(o->xdg_out);
#endif
        if (o->wl_out) wl_output_destroy(o->wl_out);
    }
#ifdef HAVE_XDG_OUTPUT_PROTOCOL
    if (ctx->xdg_out_mgr) zxdg_output_manager_v1_destroy(ctx->xdg_out_mgr);
#endif
    if (ctx->screencopy_mgr) zwlr_screencopy_manager_v1_destroy(ctx->screencopy_mgr);
    if (ctx->shm) wl_shm_destroy(ctx->shm);
    if (ctx->registry) wl_registry_destroy(ctx->registry);
    if (ctx->display) wl_display_disconnect(ctx->display);
}

int ck_grab_capture_wayland(Display *dpy,
                            int target_window,
                            int include_frame,
                            int include_cursor,
                            XImage **out_image,
                            int *out_w,
                            int *out_h)
{
    const char *wl_env = getenv("WAYLAND_DISPLAY");
    if (!wl_env || !wl_env[0] || !dpy || !out_image) {
        return 0;
    }

    GrabWaylandCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.display = wl_display_connect(NULL);
    if (!ctx.display) {
        return 0;
    }

    ctx.registry = wl_display_get_registry(ctx.display);
    wl_registry_add_listener(ctx.registry, &reg_listener, &ctx);
    wl_display_roundtrip(ctx.display);

    if (!ctx.shm || !ctx.screencopy_mgr || ctx.num_outputs <= 0) {
        cleanup_wayland_ctx(&ctx);
        return 0;
    }

#ifdef HAVE_XDG_OUTPUT_PROTOCOL
    if (ctx.xdg_out_mgr) {
        for (int i = 0; i < ctx.num_outputs; ++i) {
            ctx.outputs[i].xdg_out = zxdg_output_manager_v1_get_xdg_output(
                ctx.xdg_out_mgr, ctx.outputs[i].wl_out
            );
            zxdg_output_v1_add_listener(ctx.outputs[i].xdg_out, &xdg_out_listener, &ctx.outputs[i]);
        }
    }
#endif
    wl_display_roundtrip(ctx.display);

    /* Request screencopy on every output */
    for (int i = 0; i < ctx.num_outputs; ++i) {
        GrabWaylandOutput *o = &ctx.outputs[i];
        o->frame = zwlr_screencopy_manager_v1_capture_output(
            ctx.screencopy_mgr, include_cursor ? 1 : 0, o->wl_out
        );
        zwlr_screencopy_frame_v1_add_listener(o->frame, &sc_listener, o);
    }

    for (;;) {
        int all_done = 1;
        for (int i = 0; i < ctx.num_outputs; ++i) {
            GrabWaylandOutput *o = &ctx.outputs[i];
            if (!o->copy_sent && o->got_buffer_info && (ctx.screencopy_ver < 3 || o->buffer_done)) {
                start_frame_copy(&ctx, o);
            }
            if (!o->ready && !o->failed) {
                all_done = 0;
            }
        }
        if (all_done) break;
        if (wl_display_dispatch(ctx.display) < 0) {
            cleanup_wayland_ctx(&ctx);
            return 0;
        }
    }

    /* Compute desktop bounding box across ready outputs */
    int desk_w = 0, desk_h = 0;
    int auto_x = 0;
    for (int i = 0; i < ctx.num_outputs; ++i) {
        GrabWaylandOutput *o = &ctx.outputs[i];
        if (!o->ready || !o->shm_data) continue;
        if (i > 0 && !o->has_xdg_pos && o->x == 0 && o->y == 0) {
            o->x = auto_x;
        }
        int ow = (int)o->width;
        int oh = (int)o->height;
        auto_x = o->x + ow;
        if (o->x + ow > desk_w) desk_w = o->x + ow;
        if (o->y + oh > desk_h) desk_h = o->y + oh;
    }
    if (desk_w <= 0 || desk_h <= 0) {
        cleanup_wayland_ctx(&ctx);
        return 0;
    }

    int crop_x = 0, crop_y = 0, crop_w = desk_w, crop_h = desk_h;
    if (target_window) {
        int wx = 0, wy = 0, ww = 0, wh = 0;
        if (!query_active_window_crop(dpy, include_frame, &wx, &wy, &ww, &wh)) {
            cleanup_wayland_ctx(&ctx);
            return 0;
        }
        if (wx < 0) { ww += wx; wx = 0; }
        if (wy < 0) { wh += wy; wy = 0; }
        if (wx + ww > desk_w) ww = desk_w - wx;
        if (wy + wh > desk_h) wh = desk_h - wy;
        if (ww <= 0 || wh <= 0) {
            cleanup_wayland_ctx(&ctx);
            return 0;
        }
        crop_x = wx; crop_y = wy; crop_w = ww; crop_h = wh;
    }

    int scr = DefaultScreen(dpy);
    Visual *vis = DefaultVisual(dpy, scr);
    int depth = DefaultDepth(dpy, scr);
    char *img_bytes = (char *)calloc((size_t)crop_w * (size_t)crop_h, 4);
    if (!img_bytes) {
        cleanup_wayland_ctx(&ctx);
        return 0;
    }

    XImage *ximg = XCreateImage(dpy, vis, (unsigned int)depth, ZPixmap, 0,
                                img_bytes, (unsigned int)crop_w, (unsigned int)crop_h, 32, 0);
    if (!ximg) {
        free(img_bytes);
        cleanup_wayland_ctx(&ctx);
        return 0;
    }

    for (int i = 0; i < ctx.num_outputs; ++i) {
        GrabWaylandOutput *o = &ctx.outputs[i];
        if (!o->ready || !o->shm_data) continue;
        int y_inv = (o->flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT) != 0;
        int is_bgr = (o->fmt == WL_SHM_FORMAT_ABGR8888 || o->fmt == WL_SHM_FORMAT_XBGR8888);

        for (uint32_t sy = 0; sy < o->height; ++sy) {
            int dy = o->y + (int)sy - crop_y;
            if (dy < 0 || dy >= crop_h) continue;
            uint32_t src_row_idx = y_inv ? (o->height - 1u - sy) : sy;
            const uint32_t *srow = (const uint32_t *)((const uint8_t *)o->shm_data + (size_t)src_row_idx * o->stride);

            for (uint32_t sx = 0; sx < o->width; ++sx) {
                int dx = o->x + (int)sx - crop_x;
                if (dx < 0 || dx >= crop_w) continue;
                uint32_t px = srow[sx];
                unsigned char r, g, b;
                if (is_bgr) {
                    r = (unsigned char)(px & 0xFFu);
                    g = (unsigned char)((px >> 8) & 0xFFu);
                    b = (unsigned char)((px >> 16) & 0xFFu);
                } else {
                    r = (unsigned char)((px >> 16) & 0xFFu);
                    g = (unsigned char)((px >> 8) & 0xFFu);
                    b = (unsigned char)(px & 0xFFu);
                }
                XPutPixel(ximg, dx, dy, pack_rgb_for_ximage(ximg, r, g, b));
            }
        }
    }

    cleanup_wayland_ctx(&ctx);
    *out_image = ximg;
    if (out_w) *out_w = crop_w;
    if (out_h) *out_h = crop_h;
    return 1;
}

/* =========================================================================
 * Interactive Region Selection (zwlr_layer_shell_v1 LAYER_OVERLAY)
 * ========================================================================= */

#define WL_BTN_LEFT   0x110u
#define WL_BTN_RIGHT  0x111u
#define WL_KEY_ESC    1u

typedef struct {
    struct wl_display *dpy;
    struct wl_registry *reg;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wl_surface *cursor_surface;
    struct wl_buffer *cursor_buf;
    int cursor_fd;
    void *cursor_map;

    int surf_w, surf_h;
    int configured;
    int shm_fd;
    size_t shm_sz;
    uint32_t *shm_px;
    uint32_t *bright_px;
    uint32_t *dim_px;
    struct wl_shm_pool *pool;
    struct wl_buffer *buffer;

    double cur_x, cur_y;
    int dragging;
    int start_x, start_y;
    int end_x, end_y;
    int done;
    int cancelled;
} GrabRegionWl;

static void region_render_overlay(GrabRegionWl *st)
{
    if (!st->configured || !st->shm_px || !st->dim_px || !st->bright_px) return;
    int w = st->surf_w;
    int h = st->surf_h;
    memcpy(st->shm_px, st->dim_px, (size_t)w * (size_t)h * 4u);

    if (st->dragging) {
        int x0 = st->start_x < st->end_x ? st->start_x : st->end_x;
        int y0 = st->start_y < st->end_y ? st->start_y : st->end_y;
        int x1 = st->start_x > st->end_x ? st->start_x : st->end_x;
        int y1 = st->start_y > st->end_y ? st->start_y : st->end_y;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;

        for (int y = y0; y < y1; ++y) {
            memcpy(st->shm_px + (size_t)y * (size_t)w + x0,
                   st->bright_px + (size_t)y * (size_t)w + x0,
                   (size_t)(x1 - x0) * 4u);
        }

        /* 2px high-contrast CDE gold/white selection rectangle */
        const uint32_t border_col = 0xFFF4C542u;
        for (int t = 0; t < 2; ++t) {
            int ty = y0 + t;
            int by = y1 - 1 - t;
            if (ty >= 0 && ty < h) {
                for (int x = x0; x < x1; ++x) st->shm_px[(size_t)ty * (size_t)w + x] = border_col;
            }
            if (by >= 0 && by < h) {
                for (int x = x0; x < x1; ++x) st->shm_px[(size_t)by * (size_t)w + x] = border_col;
            }
            int lx = x0 + t;
            int rx = x1 - 1 - t;
            if (lx >= 0 && lx < w) {
                for (int y = y0; y < y1; ++y) st->shm_px[(size_t)y * (size_t)w + lx] = border_col;
            }
            if (rx >= 0 && rx < w) {
                for (int y = y0; y < y1; ++y) st->shm_px[(size_t)y * (size_t)w + rx] = border_col;
            }
        }
    }

    wl_surface_attach(st->surface, st->buffer, 0, 0);
    wl_surface_damage_buffer(st->surface, 0, 0, w, h);
    wl_surface_commit(st->surface);
}

static void reg_set_crosshair_cursor(GrabRegionWl *st, uint32_t serial)
{
    if (!st->pointer || !st->compositor || !st->shm) return;
    if (!st->cursor_surface) {
        const int cw = 24, ch = 24;
        size_t sz = (size_t)cw * (size_t)ch * 4u;
        st->cursor_fd = create_anon_shm_fd(sz);
        if (st->cursor_fd < 0) return;
        st->cursor_map = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, st->cursor_fd, 0);
        if (st->cursor_map == MAP_FAILED) {
            st->cursor_map = NULL;
            close(st->cursor_fd);
            st->cursor_fd = -1;
            return;
        }
        uint32_t *cp = (uint32_t *)st->cursor_map;
        memset(cp, 0, sz);
        for (int i = 2; i < cw - 2; ++i) {
            if (i >= 10 && i <= 13) continue;
            cp[11 * cw + i] = 0xFF000000u;
            cp[12 * cw + i] = 0xFFFFFFFFu;
            cp[i * cw + 11] = 0xFF000000u;
            cp[i * cw + 12] = 0xFFFFFFFFu;
        }
        struct wl_shm_pool *cpool = wl_shm_create_pool(st->shm, st->cursor_fd, (int32_t)sz);
        st->cursor_buf = wl_shm_pool_create_buffer(cpool, 0, cw, ch, cw * 4, WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(cpool);
        st->cursor_surface = wl_compositor_create_surface(st->compositor);
        wl_surface_attach(st->cursor_surface, st->cursor_buf, 0, 0);
        wl_surface_damage_buffer(st->cursor_surface, 0, 0, cw, ch);
        wl_surface_commit(st->cursor_surface);
    }
    wl_pointer_set_cursor(st->pointer, serial, st->cursor_surface, 12, 12);
}

static void reg_ptr_enter(void *data, struct wl_pointer *p, uint32_t serial,
                          struct wl_surface *surf, wl_fixed_t sx, wl_fixed_t sy)
{
    (void)p; (void)surf;
    GrabRegionWl *st = (GrabRegionWl *)data;
    st->cur_x = wl_fixed_to_double(sx);
    st->cur_y = wl_fixed_to_double(sy);
    reg_set_crosshair_cursor(st, serial);
}

static void reg_ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *surf)
{
    (void)data; (void)p; (void)serial; (void)surf;
}

static void reg_ptr_motion(void *data, struct wl_pointer *p, uint32_t time,
                           wl_fixed_t sx, wl_fixed_t sy)
{
    (void)p; (void)time;
    GrabRegionWl *st = (GrabRegionWl *)data;
    st->cur_x = wl_fixed_to_double(sx);
    st->cur_y = wl_fixed_to_double(sy);
    if (st->dragging) {
        st->end_x = (int)st->cur_x;
        st->end_y = (int)st->cur_y;
        region_render_overlay(st);
    }
}

static void reg_ptr_button(void *data, struct wl_pointer *p, uint32_t serial,
                           uint32_t time, uint32_t button, uint32_t state)
{
    (void)p; (void)serial; (void)time;
    GrabRegionWl *st = (GrabRegionWl *)data;
    if (button == WL_BTN_RIGHT && state == WL_POINTER_BUTTON_STATE_PRESSED) {
        st->cancelled = 1;
        st->done = 1;
        return;
    }
    if (button == WL_BTN_LEFT) {
        if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
            st->dragging = 1;
            st->start_x = (int)st->cur_x;
            st->start_y = (int)st->cur_y;
            st->end_x = st->start_x;
            st->end_y = st->start_y;
            region_render_overlay(st);
        } else if (state == WL_POINTER_BUTTON_STATE_RELEASED && st->dragging) {
            st->end_x = (int)st->cur_x;
            st->end_y = (int)st->cur_y;
            st->dragging = 0;
            st->done = 1;
        }
    }
}

static void reg_ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v)
{
    (void)d; (void)p; (void)t; (void)a; (void)v;
}
static void reg_ptr_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void reg_ptr_axis_src(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void reg_ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void reg_ptr_axis_disc(void *d, struct wl_pointer *p, uint32_t a, int32_t s) { (void)d; (void)p; (void)a; (void)s; }

static const struct wl_pointer_listener reg_ptr_listener = {
    .enter = reg_ptr_enter,
    .leave = reg_ptr_leave,
    .motion = reg_ptr_motion,
    .button = reg_ptr_button,
    .axis = reg_ptr_axis,
    .frame = reg_ptr_frame,
    .axis_source = reg_ptr_axis_src,
    .axis_stop = reg_ptr_axis_stop,
    .axis_discrete = reg_ptr_axis_disc,
};

static void reg_kbd_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t sz)
{
    (void)d; (void)k; (void)fmt; (void)sz;
    if (fd >= 0) close(fd);
}
static void reg_kbd_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys)
{
    (void)d; (void)k; (void)s; (void)sf; (void)keys;
}
static void reg_kbd_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf)
{
    (void)d; (void)k; (void)s; (void)sf;
}
static void reg_kbd_key(void *data, struct wl_keyboard *k, uint32_t serial,
                        uint32_t time, uint32_t key, uint32_t state)
{
    (void)k; (void)serial; (void)time;
    GrabRegionWl *st = (GrabRegionWl *)data;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED && key == WL_KEY_ESC) {
        st->cancelled = 1;
        st->done = 1;
    }
}
static void reg_kbd_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lck, uint32_t grp)
{
    (void)d; (void)k; (void)s; (void)dep; (void)lat; (void)lck; (void)grp;
}
static void reg_kbd_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t dl)
{
    (void)d; (void)k; (void)r; (void)dl;
}

static const struct wl_keyboard_listener reg_kbd_listener = {
    .keymap = reg_kbd_keymap,
    .enter = reg_kbd_enter,
    .leave = reg_kbd_leave,
    .key = reg_kbd_key,
    .modifiers = reg_kbd_mods,
    .repeat_info = reg_kbd_repeat,
};

static void reg_seat_caps(void *data, struct wl_seat *seat, uint32_t caps)
{
    GrabRegionWl *st = (GrabRegionWl *)data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !st->pointer) {
        st->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(st->pointer, &reg_ptr_listener, st);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !st->keyboard) {
        st->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(st->keyboard, &reg_kbd_listener, st);
    }
}
static void reg_seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }

static const struct wl_seat_listener reg_seat_listener = {
    .capabilities = reg_seat_caps,
    .name = reg_seat_name,
};

static void reg_layer_configure(void *data, struct zwlr_layer_surface_v1 *ls,
                                uint32_t serial, uint32_t width, uint32_t height)
{
    GrabRegionWl *st = (GrabRegionWl *)data;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    if (width == 0 || height == 0) return;

    if (!st->configured || st->surf_w != (int)width || st->surf_h != (int)height) {
        if (st->buffer) { wl_buffer_destroy(st->buffer); st->buffer = NULL; }
        if (st->pool) { wl_shm_pool_destroy(st->pool); st->pool = NULL; }
        if (st->shm_px && st->shm_px != MAP_FAILED) { munmap(st->shm_px, st->shm_sz); st->shm_px = NULL; }
        if (st->shm_fd >= 0) { close(st->shm_fd); st->shm_fd = -1; }
        free(st->bright_px); st->bright_px = NULL;
        free(st->dim_px); st->dim_px = NULL;

        st->surf_w = (int)width;
        st->surf_h = (int)height;
        st->shm_sz = (size_t)width * (size_t)height * 4u;
        st->shm_fd = create_anon_shm_fd(st->shm_sz);
        if (st->shm_fd < 0) {
            st->cancelled = 1;
            st->done = 1;
            return;
        }
        st->shm_px = (uint32_t *)mmap(NULL, st->shm_sz, PROT_READ | PROT_WRITE, MAP_SHARED, st->shm_fd, 0);
        st->bright_px = (uint32_t *)malloc(st->shm_sz);
        st->dim_px = (uint32_t *)malloc(st->shm_sz);
        if (st->shm_px == MAP_FAILED || !st->bright_px || !st->dim_px) {
            st->cancelled = 1;
            st->done = 1;
            return;
        }

        /* Populate bright and dimmed (58% luminance) buffers from frozen_img */
        st->pool = wl_shm_create_pool(st->shm, st->shm_fd, (int32_t)st->shm_sz);
        st->buffer = wl_shm_pool_create_buffer(
            st->pool, 0, (int32_t)width, (int32_t)height, (int32_t)(width * 4u), WL_SHM_FORMAT_XRGB8888
        );
        st->configured = 1;
    }
}

static void reg_layer_closed(void *data, struct zwlr_layer_surface_v1 *ls)
{
    (void)ls;
    GrabRegionWl *st = (GrabRegionWl *)data;
    st->cancelled = 1;
    st->done = 1;
}

static const struct zwlr_layer_surface_v1_listener reg_layer_listener = {
    .configure = reg_layer_configure,
    .closed = reg_layer_closed,
};

static void sel_reg_global(void *data, struct wl_registry *reg, uint32_t name,
                           const char *iface, uint32_t ver)
{
    GrabRegionWl *st = (GrabRegionWl *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        st->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4 ? ver : 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        st->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !st->seat) {
        st->seat = wl_registry_bind(reg, name, &wl_seat_interface, ver < 5 ? ver : 5);
        wl_seat_add_listener(st->seat, &reg_seat_listener, st);
    } else if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
        st->layer_shell = wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, ver < 4 ? ver : 4);
    }
}
static void sel_reg_global_rm(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }

static const struct wl_registry_listener reg_wl_listener = {
    .global = sel_reg_global,
    .global_remove = sel_reg_global_rm,
};

static void unpack_ximg_rgb(const XImage *img, int x, int y,
                            unsigned char *r, unsigned char *g, unsigned char *b)
{
    unsigned long px = XGetPixel((XImage *)img, x, y);
    int rs = lowest_bit_ul(img->red_mask);
    int gs = lowest_bit_ul(img->green_mask);
    int bs = lowest_bit_ul(img->blue_mask);
    int rb = count_bits_ul(img->red_mask);
    int gb = count_bits_ul(img->green_mask);
    int bb = count_bits_ul(img->blue_mask);
    unsigned long rm = rb > 0 ? ((1UL << rb) - 1UL) : 255UL;
    unsigned long gm = gb > 0 ? ((1UL << gb) - 1UL) : 255UL;
    unsigned long bm = bb > 0 ? ((1UL << bb) - 1UL) : 255UL;
    *r = (unsigned char)((((px & img->red_mask) >> rs) * 255UL) / rm);
    *g = (unsigned char)((((px & img->green_mask) >> gs) * 255UL) / gm);
    *b = (unsigned char)((((px & img->blue_mask) >> bs) * 255UL) / bm);
}

static void set_grab_region_prop(Display *x_dpy, const char *val)
{
    if (!x_dpy) return;
    Window root = DefaultRootWindow(x_dpy);
    Atom a = XInternAtom(x_dpy, "_DT_GRAB_REGION_ACTIVE", False);
    XChangeProperty(x_dpy, root, a, XA_STRING, 8, PropModeReplace,
                    (const unsigned char *)val, (int)strlen(val));
    XSync(x_dpy, False);
}

int ck_grab_select_region_wayland(Display *x_dpy,
                                  const XImage *frozen_img,
                                  int *out_x,
                                  int *out_y,
                                  int *out_w,
                                  int *out_h,
                                  int *out_surf_w,
                                  int *out_surf_h)
{
    const char *wl_env = getenv("WAYLAND_DISPLAY");
    if (!wl_env || !wl_env[0] || !frozen_img) return 0;

    GrabRegionWl st;
    memset(&st, 0, sizeof(st));
    st.shm_fd = -1;
    st.cursor_fd = -1;

    st.dpy = wl_display_connect(NULL);
    if (!st.dpy) return 0;

    st.reg = wl_display_get_registry(st.dpy);
    wl_registry_add_listener(st.reg, &reg_wl_listener, &st);
    wl_display_roundtrip(st.dpy);
    wl_display_roundtrip(st.dpy);

    if (!st.compositor || !st.shm || !st.seat || !st.layer_shell) {
        if (st.pointer) wl_pointer_destroy(st.pointer);
        if (st.keyboard) wl_keyboard_destroy(st.keyboard);
        if (st.seat) wl_seat_destroy(st.seat);
        if (st.layer_shell) zwlr_layer_shell_v1_destroy(st.layer_shell);
        if (st.shm) wl_shm_destroy(st.shm);
        if (st.compositor) wl_compositor_destroy(st.compositor);
        if (st.reg) wl_registry_destroy(st.reg);
        wl_display_disconnect(st.dpy);
        return 0;
    }

    st.surface = wl_compositor_create_surface(st.compositor);
    st.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        st.layer_shell, st.surface, NULL,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "ck-grab-region"
    );
    zwlr_layer_surface_v1_set_anchor(
        st.layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
        ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT
    );
    zwlr_layer_surface_v1_set_exclusive_zone(st.layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        st.layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
    );
    zwlr_layer_surface_v1_add_listener(st.layer_surface, &reg_layer_listener, &st);
    wl_surface_commit(st.surface);
    wl_display_roundtrip(st.dpy);

    if (!st.configured || st.cancelled) {
        goto cleanup;
    }

    /* Resample frozen_img into bright_px and dim_px matching logical surface size */
    for (int y = 0; y < st.surf_h; ++y) {
        int sy = (y * frozen_img->height) / st.surf_h;
        if (sy >= frozen_img->height) sy = frozen_img->height - 1;
        for (int x = 0; x < st.surf_w; ++x) {
            int sx = (x * frozen_img->width) / st.surf_w;
            if (sx >= frozen_img->width) sx = frozen_img->width - 1;
            unsigned char r, g, b;
            unpack_ximg_rgb(frozen_img, sx, sy, &r, &g, &b);
            st.bright_px[(size_t)y * (size_t)st.surf_w + x] =
                0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            unsigned char dr = (unsigned char)((r * 55u) / 100u);
            unsigned char dg = (unsigned char)((g * 55u) / 100u);
            unsigned char db = (unsigned char)((b * 55u) / 100u);
            st.dim_px[(size_t)y * (size_t)st.surf_w + x] =
                0xFF000000u | ((uint32_t)dr << 16) | ((uint32_t)dg << 8) | (uint32_t)db;
        }
    }

    region_render_overlay(&st);
    wl_display_roundtrip(st.dpy);
    set_grab_region_prop(x_dpy, "1");

    while (!st.done && wl_display_dispatch(st.dpy) != -1) {
        /* wait for user drag or Escape/right-click cancel */
    }
    set_grab_region_prop(x_dpy, "0");

cleanup:
    {
        int ret = -1;
        int rx = st.start_x < st.end_x ? st.start_x : st.end_x;
        int ry = st.start_y < st.end_y ? st.start_y : st.end_y;
        int rw = abs(st.end_x - st.start_x);
        int rh = abs(st.end_y - st.start_y);
        if (!st.cancelled && st.done && rw >= 2 && rh >= 2) {
            if (out_x) *out_x = rx;
            if (out_y) *out_y = ry;
            if (out_w) *out_w = rw;
            if (out_h) *out_h = rh;
            if (out_surf_w) *out_surf_w = st.surf_w;
            if (out_surf_h) *out_surf_h = st.surf_h;
            ret = 1;
        }

        if (st.cursor_buf) wl_buffer_destroy(st.cursor_buf);
        if (st.cursor_surface) wl_surface_destroy(st.cursor_surface);
        if (st.cursor_map && st.cursor_map != MAP_FAILED) munmap(st.cursor_map, 24u * 24u * 4u);
        if (st.cursor_fd >= 0) close(st.cursor_fd);
        if (st.buffer) wl_buffer_destroy(st.buffer);
        if (st.pool) wl_shm_pool_destroy(st.pool);
        if (st.shm_px && st.shm_px != MAP_FAILED) munmap(st.shm_px, st.shm_sz);
        if (st.shm_fd >= 0) close(st.shm_fd);
        free(st.bright_px);
        free(st.dim_px);
        if (st.layer_surface) zwlr_layer_surface_v1_destroy(st.layer_surface);
        if (st.surface) wl_surface_destroy(st.surface);
        if (st.pointer) wl_pointer_destroy(st.pointer);
        if (st.keyboard) wl_keyboard_destroy(st.keyboard);
        if (st.seat) wl_seat_destroy(st.seat);
        if (st.layer_shell) zwlr_layer_shell_v1_destroy(st.layer_shell);
        if (st.shm) wl_shm_destroy(st.shm);
        if (st.compositor) wl_compositor_destroy(st.compositor);
        if (st.reg) wl_registry_destroy(st.reg);
        wl_display_roundtrip(st.dpy);
        wl_display_disconnect(st.dpy);
        return ret;
    }
}

/* =========================================================================
 * Wayland Clipboard Copy & Paste (zwlr_data_control_v1 + wl_data_device_v1)
 * ========================================================================= */

typedef struct {
    const unsigned char *png_data;
    size_t png_len;
    int cancelled;

    struct wl_seat *seat;
    struct zwlr_data_control_manager_v1 *dc_mgr;
    struct zwlr_data_control_device_v1 *dc_dev;
    struct zwlr_data_control_source_v1 *dc_src;

    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wl_data_device_manager *dd_mgr;
    struct wl_data_device *dd_dev;
    struct wl_data_source *dd_src;
    struct wl_keyboard *kbd;
    uint32_t kbd_serial;

    /* For paste */
    struct zwlr_data_control_offer_v1 *cur_offer;
    struct zwlr_data_control_offer_v1 *sel_offer;
    int offer_has_png;
    int sel_has_png;
    int got_selection;
} GrabClipWl;

static void write_fd_all_close(int fd, const unsigned char *buf, size_t len)
{
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, buf + off, len - off);
        if (w > 0) off += (size_t)w;
        else if (w < 0 && errno == EINTR) continue;
        else break;
    }
    close(fd);
}

static void dc_src_send(void *data, struct zwlr_data_control_source_v1 *src,
                        const char *mime_type, int32_t fd)
{
    (void)src;
    GrabClipWl *c = (GrabClipWl *)data;
    if (mime_type && (strcmp(mime_type, "image/png") == 0 || strcmp(mime_type, "image/x-png") == 0)) {
        write_fd_all_close(fd, c->png_data, c->png_len);
    } else {
        close(fd);
    }
}

static void dc_src_cancelled(void *data, struct zwlr_data_control_source_v1 *src)
{
    (void)src;
    GrabClipWl *c = (GrabClipWl *)data;
    c->cancelled = 1;
}

static const struct zwlr_data_control_source_v1_listener dc_src_listener = {
    .send = dc_src_send,
    .cancelled = dc_src_cancelled,
};

static void dd_src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void dd_src_send(void *data, struct wl_data_source *s, const char *mime_type, int32_t fd)
{
    (void)s;
    GrabClipWl *c = (GrabClipWl *)data;
    if (mime_type && (strcmp(mime_type, "image/png") == 0 || strcmp(mime_type, "image/x-png") == 0)) {
        write_fd_all_close(fd, c->png_data, c->png_len);
    } else {
        close(fd);
    }
}
static void dd_src_cancelled(void *data, struct wl_data_source *s)
{
    (void)s;
    GrabClipWl *c = (GrabClipWl *)data;
    c->cancelled = 1;
}
static void dd_src_dnd_drop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void dd_src_dnd_fin(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void dd_src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }

static const struct wl_data_source_listener dd_src_listener = {
    .target = dd_src_target,
    .send = dd_src_send,
    .cancelled = dd_src_cancelled,
    .dnd_drop_performed = dd_src_dnd_drop,
    .dnd_finished = dd_src_dnd_fin,
    .action = dd_src_action,
};

static void dc_offer_mime(void *data, struct zwlr_data_control_offer_v1 *offer, const char *mime)
{
    GrabClipWl *c = (GrabClipWl *)data;
    if (offer == c->cur_offer && mime && strcmp(mime, "image/png") == 0) {
        c->offer_has_png = 1;
    }
}

static const struct zwlr_data_control_offer_v1_listener dc_offer_listener = {
    .offer = dc_offer_mime,
};

static void dc_dev_data_offer(void *data, struct zwlr_data_control_device_v1 *dev,
                              struct zwlr_data_control_offer_v1 *id)
{
    (void)dev;
    GrabClipWl *c = (GrabClipWl *)data;
    if (c->cur_offer && c->cur_offer != c->sel_offer) {
        zwlr_data_control_offer_v1_destroy(c->cur_offer);
    }
    c->cur_offer = id;
    c->offer_has_png = 0;
    if (id) {
        zwlr_data_control_offer_v1_add_listener(id, &dc_offer_listener, c);
    }
}

static void dc_dev_selection(void *data, struct zwlr_data_control_device_v1 *dev,
                             struct zwlr_data_control_offer_v1 *id)
{
    (void)dev;
    GrabClipWl *c = (GrabClipWl *)data;
    c->sel_offer = id;
    c->sel_has_png = (id && id == c->cur_offer) ? c->offer_has_png : 0;
    c->got_selection = 1;
}

static void dc_dev_finished(void *data, struct zwlr_data_control_device_v1 *dev)
{
    (void)dev;
    GrabClipWl *c = (GrabClipWl *)data;
    c->cancelled = 1;
}

static void dc_dev_primary(void *d, struct zwlr_data_control_device_v1 *dev,
                           struct zwlr_data_control_offer_v1 *id)
{
    (void)d; (void)dev;
    if (id) zwlr_data_control_offer_v1_destroy(id);
}

static const struct zwlr_data_control_device_v1_listener dc_dev_listener = {
    .data_offer = dc_dev_data_offer,
    .selection = dc_dev_selection,
    .finished = dc_dev_finished,
    .primary_selection = dc_dev_primary,
};

static void clip_kbd_keymap(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t s)
{
    (void)d; (void)k; (void)f; (void)s;
    if (fd >= 0) close(fd);
}
static void clip_kbd_enter(void *data, struct wl_keyboard *k, uint32_t serial,
                           struct wl_surface *sf, struct wl_array *keys)
{
    (void)k; (void)sf; (void)keys;
    GrabClipWl *c = (GrabClipWl *)data;
    c->kbd_serial = serial;
}
static void clip_kbd_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) { (void)d; (void)k; (void)s; (void)sf; }
static void clip_kbd_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t key, uint32_t st) { (void)d; (void)k; (void)s; (void)t; (void)key; (void)st; }
static void clip_kbd_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t dep, uint32_t lat, uint32_t lck, uint32_t g) { (void)d; (void)k; (void)s; (void)dep; (void)lat; (void)lck; (void)g; }
static void clip_kbd_rep(void *d, struct wl_keyboard *k, int32_t r, int32_t dl) { (void)d; (void)k; (void)r; (void)dl; }

static const struct wl_keyboard_listener clip_kbd_listener = {
    .keymap = clip_kbd_keymap,
    .enter = clip_kbd_enter,
    .leave = clip_kbd_leave,
    .key = clip_kbd_key,
    .modifiers = clip_kbd_mods,
    .repeat_info = clip_kbd_rep,
};

static void clip_global(void *data, struct wl_registry *reg, uint32_t name,
                        const char *iface, uint32_t ver)
{
    GrabClipWl *c = (GrabClipWl *)data;
    if (strcmp(iface, wl_seat_interface.name) == 0 && !c->seat) {
        c->seat = wl_registry_bind(reg, name, &wl_seat_interface, ver < 5 ? ver : 5);
    } else if (strcmp(iface, zwlr_data_control_manager_v1_interface.name) == 0) {
        c->dc_mgr = wl_registry_bind(reg, name, &zwlr_data_control_manager_v1_interface, ver < 2 ? ver : 2);
    } else if (strcmp(iface, wl_data_device_manager_interface.name) == 0) {
        c->dd_mgr = wl_registry_bind(reg, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
    } else if (strcmp(iface, wl_compositor_interface.name) == 0) {
        c->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4 ? ver : 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        c->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
        c->layer_shell = wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, ver < 4 ? ver : 4);
    }
}
static void clip_global_rm(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }

static const struct wl_registry_listener clip_reg_listener = {
    .global = clip_global,
    .global_remove = clip_global_rm,
};

static void dummy_ls_conf(void *data, struct zwlr_layer_surface_v1 *ls,
                          uint32_t serial, uint32_t w, uint32_t h)
{
    (void)w; (void)h;
    uint32_t *out_ser = (uint32_t *)data;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    *out_ser = serial;
}
static void dummy_ls_closed(void *d, struct zwlr_layer_surface_v1 *ls) { (void)d; (void)ls; }

static const struct zwlr_layer_surface_v1_listener dummy_ls_listener = {
    .configure = dummy_ls_conf,
    .closed = dummy_ls_closed,
};

int ck_grab_copy_png_wayland(const unsigned char *png_data, size_t png_len)
{
    const char *wl_env = getenv("WAYLAND_DISPLAY");
    if (!wl_env || !wl_env[0] || !png_data || png_len == 0) return 0;

    int ready_pipe[2] = { -1, -1 };
    if (pipe(ready_pipe) != 0) return 0;

    pid_t pid = fork();
    if (pid < 0) {
        close(ready_pipe[0]);
        close(ready_pipe[1]);
        return 0;
    }

    if (pid > 0) {
        /* Parent waits for grandchild clipboard registration confirmation */
        close(ready_pipe[1]);
        int st = 0;
        (void)waitpid(pid, &st, 0);
        unsigned char ok = 0;
        ssize_t r = read(ready_pipe[0], &ok, 1);
        close(ready_pipe[0]);
        return (r == 1 && ok == 1) ? 1 : 0;
    }

    /* Double-fork so the clipboard owner is adopted by init/systemd without zombies */
    close(ready_pipe[0]);
    pid_t gpid = fork();
    if (gpid < 0) _exit(1);
    if (gpid > 0) _exit(0);

    setsid();
    unsigned char *owned_png = (unsigned char *)malloc(png_len);
    if (!owned_png) {
        close(ready_pipe[1]);
        _exit(1);
    }
    memcpy(owned_png, png_data, png_len);

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) {
        free(owned_png);
        close(ready_pipe[1]);
        _exit(1);
    }

    GrabClipWl c;
    memset(&c, 0, sizeof(c));
    c.png_data = owned_png;
    c.png_len = png_len;

    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &clip_reg_listener, &c);
    wl_display_roundtrip(dpy);

    int ok_set = 0;
    if (c.seat && c.dc_mgr) {
        c.dc_dev = zwlr_data_control_manager_v1_get_data_device(c.dc_mgr, c.seat);
        zwlr_data_control_device_v1_add_listener(c.dc_dev, &dc_dev_listener, &c);
        c.dc_src = zwlr_data_control_manager_v1_create_data_source(c.dc_mgr);
        zwlr_data_control_source_v1_add_listener(c.dc_src, &dc_src_listener, &c);
        zwlr_data_control_source_v1_offer(c.dc_src, "image/png");
        zwlr_data_control_source_v1_offer(c.dc_src, "image/x-png");
        zwlr_data_control_device_v1_set_selection(c.dc_dev, c.dc_src);
        wl_display_roundtrip(dpy);
        ok_set = 1;
    } else if (c.seat && c.dd_mgr && c.compositor && c.shm && c.layer_shell) {
        /* Fallback via wl_data_device using a transient 1x1 layer surface to obtain serial */
        c.kbd = wl_seat_get_keyboard(c.seat);
        if (c.kbd) wl_keyboard_add_listener(c.kbd, &clip_kbd_listener, &c);
        c.dd_dev = wl_data_device_manager_get_data_device(c.dd_mgr, c.seat);
        c.dd_src = wl_data_device_manager_create_data_source(c.dd_mgr);
        wl_data_source_add_listener(c.dd_src, &dd_src_listener, &c);
        wl_data_source_offer(c.dd_src, "image/png");
        wl_data_source_offer(c.dd_src, "image/x-png");

        uint32_t cfg_ser = 0;
        struct wl_surface *sf = wl_compositor_create_surface(c.compositor);
        struct zwlr_layer_surface_v1 *ls = zwlr_layer_shell_v1_get_layer_surface(
            c.layer_shell, sf, NULL, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "ck-grab-clip"
        );
        zwlr_layer_surface_v1_set_size(ls, 1, 1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(
            ls, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
        );
        zwlr_layer_surface_v1_add_listener(ls, &dummy_ls_listener, &cfg_ser);
        wl_surface_commit(sf);
        wl_display_roundtrip(dpy);

        int fd = create_anon_shm_fd(4);
        if (fd >= 0 && cfg_ser != 0) {
            struct wl_shm_pool *pl = wl_shm_create_pool(c.shm, fd, 4);
            struct wl_buffer *bf = wl_shm_pool_create_buffer(pl, 0, 1, 1, 4, WL_SHM_FORMAT_ARGB8888);
            wl_shm_pool_destroy(pl);
            close(fd);
            wl_surface_attach(sf, bf, 0, 0);
            wl_surface_commit(sf);
            wl_display_roundtrip(dpy);
            wl_display_roundtrip(dpy);
            if (c.kbd_serial != 0) {
                wl_data_device_set_selection(c.dd_dev, c.dd_src, c.kbd_serial);
                wl_display_roundtrip(dpy);
                ok_set = 1;
            }
            zwlr_layer_surface_v1_destroy(ls);
            wl_surface_destroy(sf);
            wl_buffer_destroy(bf);
            wl_display_roundtrip(dpy);
        }
    }

    unsigned char status_byte = ok_set ? 1 : 0;
    ssize_t wr = write(ready_pipe[1], &status_byte, 1);
    (void)wr;
    close(ready_pipe[1]);

    if (!ok_set) {
        free(owned_png);
        wl_display_disconnect(dpy);
        _exit(1);
    }

    int dn = open("/dev/null", O_RDWR);
    if (dn >= 0) {
        dup2(dn, STDIN_FILENO);
        dup2(dn, STDOUT_FILENO);
        dup2(dn, STDERR_FILENO);
        if (dn > 2) close(dn);
    }

    while (!c.cancelled && wl_display_dispatch(dpy) != -1) {
        /* Serve send(image/png, fd) requests until another client claims selection */
    }

    free(owned_png);
    wl_display_disconnect(dpy);
    _exit(0);
}

int ck_grab_paste_png_wayland(unsigned char **out_data, size_t *out_len)
{
    const char *wl_env = getenv("WAYLAND_DISPLAY");
    if (!wl_env || !wl_env[0] || !out_data || !out_len) return 0;

    struct wl_display *dpy = wl_display_connect(NULL);
    if (!dpy) return 0;

    GrabClipWl c;
    memset(&c, 0, sizeof(c));
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &clip_reg_listener, &c);
    wl_display_roundtrip(dpy);

    if (!c.seat || !c.dc_mgr) {
        wl_display_disconnect(dpy);
        return 0;
    }

    c.dc_dev = zwlr_data_control_manager_v1_get_data_device(c.dc_mgr, c.seat);
    zwlr_data_control_device_v1_add_listener(c.dc_dev, &dc_dev_listener, &c);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);

    if (!c.sel_offer || !c.sel_has_png) {
        if (c.sel_offer) zwlr_data_control_offer_v1_destroy(c.sel_offer);
        zwlr_data_control_device_v1_destroy(c.dc_dev);
        zwlr_data_control_manager_v1_destroy(c.dc_mgr);
        wl_seat_destroy(c.seat);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 0;
    }

    int pfd[2] = { -1, -1 };
    if (pipe(pfd) != 0) {
        wl_display_disconnect(dpy);
        return 0;
    }

    zwlr_data_control_offer_v1_receive(c.sel_offer, "image/png", pfd[1]);
    wl_display_flush(dpy);
    close(pfd[1]);

    size_t cap = 65536, len = 0;
    unsigned char *buf = (unsigned char *)malloc(cap);
    if (!buf) {
        close(pfd[0]);
        wl_display_disconnect(dpy);
        return 0;
    }

    for (;;) {
        if (len == cap) {
            size_t ncap = cap * 2;
            unsigned char *nb = (unsigned char *)realloc(buf, ncap);
            if (!nb) {
                free(buf);
                close(pfd[0]);
                wl_display_disconnect(dpy);
                return 0;
            }
            buf = nb;
            cap = ncap;
        }
        ssize_t r = read(pfd[0], buf + len, cap - len);
        if (r > 0) len += (size_t)r;
        else if (r == 0) break;
        else if (errno == EINTR) continue;
        else break;
    }
    close(pfd[0]);

    zwlr_data_control_offer_v1_destroy(c.sel_offer);
    zwlr_data_control_device_v1_destroy(c.dc_dev);
    zwlr_data_control_manager_v1_destroy(c.dc_mgr);
    wl_seat_destroy(c.seat);
    wl_registry_destroy(reg);
    wl_display_disconnect(dpy);

    if (len < 8 || memcmp(buf, "\x89PNG\r\n\x1a\n", 8) != 0) {
        free(buf);
        return 0;
    }
    *out_data = buf;
    *out_len = len;
    return 1;
}

#else /* !HAVE_WAYLAND_SCREENCOPY */

int ck_grab_capture_wayland(Display *dpy,
                            int target_window,
                            int include_frame,
                            int include_cursor,
                            XImage **out_image,
                            int *out_w,
                            int *out_h)
{
    (void)dpy; (void)target_window; (void)include_frame; (void)include_cursor;
    (void)out_image; (void)out_w; (void)out_h;
    return 0;
}

int ck_grab_select_region_wayland(Display *x_dpy,
                                  const XImage *frozen_img,
                                  int *out_x,
                                  int *out_y,
                                  int *out_w,
                                  int *out_h,
                                  int *out_surf_w,
                                  int *out_surf_h)
{
    (void)x_dpy; (void)frozen_img; (void)out_x; (void)out_y; (void)out_w; (void)out_h;
    (void)out_surf_w; (void)out_surf_h;
    return 0;
}

int ck_grab_copy_png_wayland(const unsigned char *png_data, size_t png_len)
{
    (void)png_data; (void)png_len;
    return 0;
}

int ck_grab_paste_png_wayland(unsigned char **out_data, size_t *out_len)
{
    (void)out_data; (void)out_len;
    return 0;
}

#endif /* HAVE_WAYLAND_SCREENCOPY */
