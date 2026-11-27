#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "ck-pdf-wayland.h"

#include <Xm/Xm.h>
#include <cairo/cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#if defined(CK_HAVE_WAYLAND_SUBSURFACE) && defined(__has_include)
#if __has_include(<Xm/Wayland.h>)
#include <Xm/Wayland.h>
#include <wayland-client.h>
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
#include "viewporter-client-protocol.h"
#endif
#ifdef CK_HAVE_GBM
#include <gbm.h>
#endif
#define CK_PDF_ENABLE_WAYLAND 1
#endif
#endif

#define CK_PDF_TILE_CACHE_CAP 24
#define CK_PDF_SLOTS          3

const char *ck_pdf_wayland_presenter_name(CkPdfPresenterKind kind)
{
    switch (kind) {
        case CK_PDF_PRESENTER_WAYLAND_DMABUF:
            return "wayland-subsurface-dmabuf";
        case CK_PDF_PRESENTER_WAYLAND_SHM:
            return "wayland-subsurface-shm";
        case CK_PDF_PRESENTER_X11:
        default:
            return "x11";
    }
}

#ifdef CK_PDF_ENABLE_WAYLAND

#define CK_PDF_DRM_FORMAT_ARGB8888 0x34325241u /* 'A','R','2','4' */
#define CK_PDF_DRM_MOD_LINEAR      0ULL

#if defined(__linux__)
struct ck_pdf_dma_buf_sync {
    uint64_t flags;
};
#define CK_PDF_DMA_BUF_SYNC_WRITE (2ULL << 0)
#define CK_PDF_DMA_BUF_SYNC_START (0ULL << 2)
#define CK_PDF_DMA_BUF_SYNC_END   (1ULL << 2)
#define CK_PDF_DMA_BUF_IOCTL_SYNC _IOW('b', 0, struct ck_pdf_dma_buf_sync)

struct ck_pdf_drm_mode_create_dumb {
    uint32_t height;
    uint32_t width;
    uint32_t bpp;
    uint32_t flags;
    uint32_t handle;
    uint32_t pitch;
    uint64_t size;
};

struct ck_pdf_drm_mode_map_dumb {
    uint32_t handle;
    uint32_t pad;
    uint64_t offset;
};

struct ck_pdf_drm_mode_destroy_dumb {
    uint32_t handle;
};

struct ck_pdf_drm_prime_handle {
    uint32_t handle;
    uint32_t flags;
    int32_t fd;
};

#define CK_PDF_DRM_IOCTL_PRIME_HANDLE_TO_FD _IOWR('d', 0x2d, struct ck_pdf_drm_prime_handle)
#define CK_PDF_DRM_IOCTL_MODE_CREATE_DUMB   _IOWR('d', 0xb2, struct ck_pdf_drm_mode_create_dumb)
#define CK_PDF_DRM_IOCTL_MODE_MAP_DUMB      _IOWR('d', 0xb3, struct ck_pdf_drm_mode_map_dumb)
#define CK_PDF_DRM_IOCTL_MODE_DESTROY_DUMB  _IOWR('d', 0xb4, struct ck_pdf_drm_mode_destroy_dumb)
#endif /* __linux__ */

typedef enum {
    PDF_SLOT_NONE = 0,
    PDF_SLOT_SHM = 1,
    PDF_SLOT_DRM_DUMB = 2,
    PDF_SLOT_GBM = 3
} CkPdfSlotBacking;

typedef struct {
    CkPdfSlotBacking backing;
    struct wl_buffer *wl_buf;
    uint8_t *map_ptr;
    size_t map_size;
    uint32_t stride;
    uint64_t modifier;
    int width;
    int height;
    int dmabuf_fd;
    int drm_owner_fd;
    uint32_t dumb_handle;
#ifdef CK_HAVE_GBM
    struct gbm_bo *bo;
#endif
    Boolean busy;
} CkPdfSlot;

typedef struct {
    const CkPdfDoc *doc;
    int page_index;
    int scale_milli;
    int tx_idx;
    int ty_idx;
    cairo_surface_t *surf;
    uint64_t last_used;
} CkPdfTileEntry;

struct CkPdfWaylandSurface {
    Widget widget;
    Display *dpy;
    Boolean attached;
    Boolean parent_needs_commit;

    struct wl_display *wl_dpy;
    struct wl_compositor *wl_comp;
    struct wl_subcompositor *wl_subcomp;
    struct wl_shm *wl_shm;
    struct wp_viewporter *wp_vp;

    struct wl_surface *parent_surf;
    struct wl_surface *wl_surf;
    struct wl_subsurface *wl_subsurf;
    struct wp_viewport *viewport;

    int drm_fd;
    int card_fd;
    Boolean drm_probed;
#ifdef CK_HAVE_GBM
    struct gbm_device *gbm_dev;
#endif

    int pos_x;
    int pos_y;
    int surf_w;
    int surf_h;
    double scale;

    CkPdfSlot slots[CK_PDF_SLOTS];
    CkPdfTileEntry tiles[CK_PDF_TILE_CACHE_CAP];
    uint64_t tile_clock;

    CkPdfPresenterKind presenter_kind;
    uint64_t tile_hits;
    uint64_t tile_misses;
    uint64_t dmabuf_frames;
    uint64_t shm_frames;
};

static void on_pdf_wl_buf_release(void *data, struct wl_buffer *wl_buf)
{
    (void)wl_buf;
    CkPdfSlot *s = (CkPdfSlot *)data;
    if (s) s->busy = False;
}

static const struct wl_buffer_listener kPdfSlotBufListener = {
    .release = on_pdf_wl_buf_release
};

static int create_pdf_shm_fd(size_t size)
{
    if (size == 0) return -1;
    int fd = -1;
#if defined(__linux__)
    fd = memfd_create("ck-pdf-wl-shm", MFD_CLOEXEC);
#endif
    if (fd < 0) {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        if (!rt || !rt[0]) rt = "/var/tmp";
        char tmpl[512];
        snprintf(tmpl, sizeof(tmpl), "%s/ck-pdf-wl-XXXXXX", rt);
        fd = mkstemp(tmpl);
        if (fd >= 0) {
            unlink(tmpl);
            int fl = fcntl(fd, F_GETFD);
            if (fl >= 0) fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
        }
    }
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void probe_pdf_dmabuf_devices(CkPdfWaylandSurface *ws)
{
    if (!ws || ws->drm_probed) return;
    ws->drm_probed = True;

#if defined(__linux__)
    const char *render_nodes[] = { "/dev/dri/renderD128", "/dev/dri/renderD129", NULL };
    for (int i = 0; render_nodes[i]; ++i) {
        int fd = open(render_nodes[i], O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            ws->drm_fd = fd;
#ifdef CK_HAVE_GBM
            ws->gbm_dev = gbm_create_device(fd);
#endif
            break;
        }
    }
    const char *card_nodes[] = { "/dev/dri/card0", "/dev/dri/card1", NULL };
    for (int i = 0; card_nodes[i]; ++i) {
        int fd = open(card_nodes[i], O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            ws->card_fd = fd;
            break;
        }
    }
#endif
}

static void destroy_pdf_slot(CkPdfSlot *s)
{
    if (!s) return;
    if (s->wl_buf) {
        wl_buffer_destroy(s->wl_buf);
        s->wl_buf = NULL;
    }
    if (s->map_ptr && s->map_size > 0) {
        munmap(s->map_ptr, s->map_size);
    }
    s->map_ptr = NULL;
    s->map_size = 0;
#ifdef CK_HAVE_GBM
    if (s->bo) {
        gbm_bo_destroy(s->bo);
        s->bo = NULL;
    }
#endif
#if defined(__linux__)
    if (s->backing == PDF_SLOT_DRM_DUMB && s->drm_owner_fd >= 0 && s->dumb_handle != 0) {
        struct ck_pdf_drm_mode_destroy_dumb dd;
        memset(&dd, 0, sizeof(dd));
        dd.handle = s->dumb_handle;
        (void)ioctl(s->drm_owner_fd, CK_PDF_DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
    }
#endif
    if (s->dmabuf_fd >= 0) {
        close(s->dmabuf_fd);
        s->dmabuf_fd = -1;
    }
    s->drm_owner_fd = -1;
    s->dumb_handle = 0;
    s->stride = 0;
    s->modifier = 0;
    s->width = 0;
    s->height = 0;
    s->busy = False;
    s->backing = PDF_SLOT_NONE;
}

#if defined(__linux__)
static Boolean alloc_pdf_drm_dumb_backing(int card_fd, int width, int height, CkPdfSlot *out)
{
    if (card_fd < 0 || width <= 0 || height <= 0) return False;
    struct ck_pdf_drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof(cd));
    cd.width = (uint32_t)width;
    cd.height = (uint32_t)height;
    cd.bpp = 32;
    if (ioctl(card_fd, CK_PDF_DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0 ||
        cd.handle == 0 || cd.size == 0) {
        return False;
    }

    struct ck_pdf_drm_mode_map_dumb md;
    memset(&md, 0, sizeof(md));
    md.handle = cd.handle;
    if (ioctl(card_fd, CK_PDF_DRM_IOCTL_MODE_MAP_DUMB, &md) != 0) {
        struct ck_pdf_drm_mode_destroy_dumb dd = { cd.handle };
        (void)ioctl(card_fd, CK_PDF_DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
        return False;
    }

    void *map = mmap(NULL, (size_t)cd.size, PROT_READ | PROT_WRITE,
                     MAP_SHARED, card_fd, (off_t)md.offset);
    if (map == MAP_FAILED) {
        struct ck_pdf_drm_mode_destroy_dumb dd = { cd.handle };
        (void)ioctl(card_fd, CK_PDF_DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
        return False;
    }

    struct ck_pdf_drm_prime_handle ph;
    memset(&ph, 0, sizeof(ph));
    ph.handle = cd.handle;
    ph.flags = O_CLOEXEC | O_RDWR;
    if (ioctl(card_fd, CK_PDF_DRM_IOCTL_PRIME_HANDLE_TO_FD, &ph) != 0 || ph.fd < 0) {
        munmap(map, (size_t)cd.size);
        struct ck_pdf_drm_mode_destroy_dumb dd = { cd.handle };
        (void)ioctl(card_fd, CK_PDF_DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
        return False;
    }

    out->backing = PDF_SLOT_DRM_DUMB;
    out->dmabuf_fd = ph.fd;
    out->drm_owner_fd = card_fd;
    out->dumb_handle = cd.handle;
    out->map_ptr = (uint8_t *)map;
    out->map_size = (size_t)cd.size;
    out->stride = cd.pitch;
    out->modifier = CK_PDF_DRM_MOD_LINEAR;
    out->width = width;
    out->height = height;
    return True;
}
#endif /* __linux__ */

#ifdef CK_HAVE_GBM
static Boolean alloc_pdf_gbm_backing(struct gbm_device *gbm_dev, int width, int height, CkPdfSlot *out)
{
    if (!gbm_dev || width <= 0 || height <= 0) return False;
    struct gbm_bo *bo = gbm_bo_create(
        gbm_dev, (uint32_t)width, (uint32_t)height,
        GBM_FORMAT_ARGB8888, GBM_BO_USE_RENDERING | GBM_BO_USE_LINEAR);
    if (!bo) return False;

    int fd = gbm_bo_get_fd(bo);
    if (fd < 0) {
        gbm_bo_destroy(bo);
        return False;
    }
    uint32_t test_stride = 0;
    void *map_ctx = NULL;
    void *mapped = gbm_bo_map(bo, 0, 0, (uint32_t)width, (uint32_t)height,
                              GBM_BO_TRANSFER_WRITE, &test_stride, &map_ctx);
    if (!mapped) {
        close(fd);
        gbm_bo_destroy(bo);
        return False;
    }
    gbm_bo_unmap(bo, map_ctx);

    out->backing = PDF_SLOT_GBM;
    out->bo = bo;
    out->dmabuf_fd = fd;
    out->stride = gbm_bo_get_stride(bo);
    out->modifier = gbm_bo_get_modifier(bo);
    out->width = width;
    out->height = height;
    return True;
}
#endif /* CK_HAVE_GBM */

static Boolean ensure_pdf_dmabuf_slot_locked(CkPdfWaylandSurface *ws, CkPdfSlot *s, int width, int height)
{
    if (!ws || !ws->dpy || width <= 0 || height <= 0) return False;
    const char *dis = getenv("CK_PDF_DISABLE_DMABUF");
    if (dis && strcmp(dis, "1") == 0) return False;
    if (!XmWaylandGetDmabuf(ws->dpy, NULL, NULL)) return False;
    if (s->wl_buf && s->backing >= PDF_SLOT_DRM_DUMB && s->width == width && s->height == height) {
        return True;
    }

    destroy_pdf_slot(s);
    probe_pdf_dmabuf_devices(ws);

    Boolean allocated = False;
#ifdef CK_HAVE_GBM
    if (!allocated && ws->gbm_dev) {
        if (alloc_pdf_gbm_backing(ws->gbm_dev, width, height, s)) {
            if (XmWaylandHasDmabufFormat(ws->dpy, CK_PDF_DRM_FORMAT_ARGB8888, s->modifier)) {
                allocated = True;
            } else {
                destroy_pdf_slot(s);
            }
        }
    }
#endif
#if defined(__linux__)
    if (!allocated && ws->card_fd >= 0 &&
        XmWaylandHasDmabufFormat(ws->dpy, CK_PDF_DRM_FORMAT_ARGB8888, CK_PDF_DRM_MOD_LINEAR)) {
        if (alloc_pdf_drm_dumb_backing(ws->card_fd, width, height, s)) {
            allocated = True;
        }
    }
#endif
    if (!allocated) return False;

    XmWaylandDmabufPlane plane = {
        .fd = s->dmabuf_fd,
        .offset = 0,
        .stride = s->stride,
        .modifier = s->modifier
    };
    struct wl_buffer *buf = NULL;
    if (!XmWaylandImportDmabuf(ws->dpy, &plane, 1, width, height,
                               CK_PDF_DRM_FORMAT_ARGB8888, 0, &buf) || !buf) {
        destroy_pdf_slot(s);
        return False;
    }
    s->wl_buf = buf;
    s->busy = False;
    wl_buffer_add_listener(buf, &kPdfSlotBufListener, s);
    return True;
}

static Boolean ensure_pdf_shm_slot_locked(CkPdfWaylandSurface *ws, CkPdfSlot *s, int width, int height)
{
    if (!ws || !ws->wl_shm || width <= 0 || height <= 0) return False;
    if (s->wl_buf && s->backing == PDF_SLOT_SHM && s->width == width && s->height == height) {
        return True;
    }
    destroy_pdf_slot(s);

    uint32_t stride = (uint32_t)width * 4u;
    size_t sz = (size_t)stride * (size_t)height;
    int fd = create_pdf_shm_fd(sz);
    if (fd < 0) return False;

    void *ptr = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        return False;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(ws->wl_shm, fd, (int32_t)sz);
    close(fd);
    if (!pool) {
        munmap(ptr, sz);
        return False;
    }
    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, width, height, (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    if (!buf) {
        munmap(ptr, sz);
        return False;
    }

    s->backing = PDF_SLOT_SHM;
    s->wl_buf = buf;
    s->map_ptr = (uint8_t *)ptr;
    s->map_size = sz;
    s->stride = stride;
    s->width = width;
    s->height = height;
    s->busy = False;
    wl_buffer_add_listener(buf, &kPdfSlotBufListener, s);
    return True;
}

static cairo_surface_t *lookup_or_render_tile(CkPdfWaylandSurface *ws,
                                              const CkPdfDoc *doc,
                                              int page_index,
                                              double phys_scale,
                                              int scale_milli,
                                              int tx_idx,
                                              int ty_idx)
{
    for (int i = 0; i < CK_PDF_TILE_CACHE_CAP; ++i) {
        CkPdfTileEntry *e = &ws->tiles[i];
        if (e->surf &&
            e->doc == doc &&
            e->page_index == page_index &&
            e->scale_milli == scale_milli &&
            e->tx_idx == tx_idx &&
            e->ty_idx == ty_idx) {
            e->last_used = ++ws->tile_clock;
            ws->tile_hits++;
            return e->surf;
        }
    }

    cairo_surface_t *rendered = ck_pdf_doc_render_page_tile(
        doc, page_index, phys_scale,
        tx_idx * CK_PDF_TILE_SIZE, ty_idx * CK_PDF_TILE_SIZE,
        CK_PDF_TILE_SIZE, CK_PDF_TILE_SIZE);
    if (!rendered) return NULL;

    ws->tile_misses++;

    int victim = 0;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < CK_PDF_TILE_CACHE_CAP; ++i) {
        if (!ws->tiles[i].surf) {
            victim = i;
            break;
        }
        if (ws->tiles[i].last_used < oldest) {
            oldest = ws->tiles[i].last_used;
            victim = i;
        }
    }

    CkPdfTileEntry *dst = &ws->tiles[victim];
    if (dst->surf) {
        cairo_surface_destroy(dst->surf);
    }
    dst->doc = doc;
    dst->page_index = page_index;
    dst->scale_milli = scale_milli;
    dst->tx_idx = tx_idx;
    dst->ty_idx = ty_idx;
    dst->surf = rendered;
    dst->last_used = ++ws->tile_clock;
    return rendered;
}

static void paint_pdf_scene_physical(CkPdfWaylandSurface *ws,
                                     cairo_t *cr,
                                     int phys_w,
                                     int phys_h,
                                     int logical_w,
                                     int logical_h,
                                     const CkPdfWaylandScene *sc)
{
    double dev_sx = (double)phys_w / (double)(logical_w > 0 ? logical_w : 1);
    double dev_sy = (double)phys_h / (double)(logical_h > 0 ? logical_h : 1);
    double dev_scale = 0.5 * (dev_sx + dev_sy);
    if (dev_scale < 0.25 || !isfinite(dev_scale)) dev_scale = 1.0;

    /* Document desk background */
    cairo_set_source_rgb(cr, 0.32, 0.34, 0.37);
    cairo_paint(cr);

    if (!sc || !sc->doc || sc->page_pt_w <= 1.0 || sc->page_pt_h <= 1.0) {
        cairo_save(cr);
        cairo_scale(cr, dev_sx, dev_sy);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 14.0);
        cairo_set_source_rgb(cr, 0.88, 0.90, 0.92);
        const char *hint = "Open a PDF document (Ctrl+O)";
        cairo_text_extents_t ext;
        cairo_text_extents(cr, hint, &ext);
        cairo_move_to(cr, (logical_w - ext.width) * 0.5, (logical_h + ext.height) * 0.5);
        cairo_show_text(cr, hint);
        cairo_restore(cr);
        return;
    }

    double log_pw = ceil(sc->page_pt_w * sc->zoom);
    double log_ph = ceil(sc->page_pt_h * sc->zoom);
    double log_ox = (log_pw + 24.0 < (double)logical_w)
                    ? floor(((double)logical_w - log_pw) * 0.5)
                    : (12.0 - (double)sc->scroll_x);
    double log_oy = (log_ph + 24.0 < (double)logical_h)
                    ? floor(((double)logical_h - log_ph) * 0.5)
                    : (12.0 - (double)sc->scroll_y);

    double phys_scale = sc->zoom * dev_scale;
    if (phys_scale < 0.05) phys_scale = 0.05;
    if (phys_scale > 16.0) phys_scale = 16.0;
    int scale_milli = (int)lround(phys_scale * 1000.0);

    int phys_pw = (int)ceil(sc->page_pt_w * phys_scale);
    int phys_ph = (int)ceil(sc->page_pt_h * phys_scale);
    int phys_ox = (int)llround(log_ox * dev_sx);
    int phys_oy = (int)llround(log_oy * dev_sy);

    /* Crisp physical-DPI drop shadow */
    double sh_off = round(4.0 * dev_scale);
    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.40);
    cairo_rectangle(cr, (double)phys_ox + sh_off, (double)phys_oy + sh_off,
                    (double)phys_pw, (double)phys_ph);
    cairo_fill(cr);

    /* Visible physical tile range [tx0..tx1] x [ty0..ty1] */
    int vis_x0 = (phys_ox < 0) ? -phys_ox : 0;
    int vis_y0 = (phys_oy < 0) ? -phys_oy : 0;
    int vis_x1 = phys_w - phys_ox;
    int vis_y1 = phys_h - phys_oy;
    if (vis_x1 > phys_pw) vis_x1 = phys_pw;
    if (vis_y1 > phys_ph) vis_y1 = phys_ph;

    if (vis_x1 > vis_x0 && vis_y1 > vis_y0) {
        int tx0 = vis_x0 / CK_PDF_TILE_SIZE;
        int ty0 = vis_y0 / CK_PDF_TILE_SIZE;
        int tx1 = (vis_x1 - 1) / CK_PDF_TILE_SIZE;
        int ty1 = (vis_y1 - 1) / CK_PDF_TILE_SIZE;

        for (int ty = ty0; ty <= ty1; ++ty) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                cairo_surface_t *tsurf = lookup_or_render_tile(
                    ws, sc->doc, sc->page_index, phys_scale, scale_milli, tx, ty);
                if (!tsurf) continue;
                int dst_x = phys_ox + tx * CK_PDF_TILE_SIZE;
                int dst_y = phys_oy + ty * CK_PDF_TILE_SIZE;
                cairo_set_source_surface(cr, tsurf, (double)dst_x, (double)dst_y);
                cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
                cairo_paint(cr);
            }
        }
    }

    /* Crisp 1-physical-pixel page outline */
    cairo_set_source_rgb(cr, 0.15, 0.15, 0.15);
    cairo_set_line_width(cr, fmax(1.0, round(dev_scale)));
    cairo_rectangle(cr, (double)phys_ox + 0.5, (double)phys_oy + 0.5,
                    (double)phys_pw, (double)phys_ph);
    cairo_stroke(cr);

    /* Search match highlights in physical coordinates */
    for (int i = 0; i < sc->match_count && sc->matches; ++i) {
        if (sc->matches[i].page_index != sc->page_index) continue;
        double hx = (double)phys_ox + sc->matches[i].x1 * phys_scale;
        double hy = (double)phys_oy + sc->matches[i].y1 * phys_scale;
        double hw = (sc->matches[i].x2 - sc->matches[i].x1) * phys_scale;
        double hh = (sc->matches[i].y2 - sc->matches[i].y1) * phys_scale;
        if (i == sc->active_match) {
            cairo_set_source_rgba(cr, 1.0, 0.62, 0.0, 0.42);
            cairo_rectangle(cr, hx, hy, hw, hh);
            cairo_fill_preserve(cr);
            cairo_set_source_rgb(cr, 0.90, 0.35, 0.0);
            cairo_set_line_width(cr, 1.8 * dev_scale);
            cairo_stroke(cr);
        } else {
            cairo_set_source_rgba(cr, 1.0, 0.92, 0.10, 0.38);
            cairo_rectangle(cr, hx, hy, hw, hh);
            cairo_fill(cr);
        }
    }

    /* Text selection rubber-band in physical coordinates */
    if (sc->show_selection) {
        double x0 = sc->sel_x1 < sc->sel_x2 ? sc->sel_x1 : sc->sel_x2;
        double y0 = sc->sel_y1 < sc->sel_y2 ? sc->sel_y1 : sc->sel_y2;
        double sw = fabs(sc->sel_x2 - sc->sel_x1) * phys_scale;
        double sh = fabs(sc->sel_y2 - sc->sel_y1) * phys_scale;
        if (sw > 1.0 && sh > 1.0) {
            cairo_set_source_rgba(cr, 0.15, 0.50, 0.95, 0.25);
            cairo_rectangle(cr, (double)phys_ox + x0 * phys_scale,
                            (double)phys_oy + y0 * phys_scale, sw, sh);
            cairo_fill_preserve(cr);
            cairo_set_source_rgb(cr, 0.10, 0.40, 0.85);
            cairo_set_line_width(cr, 1.2 * dev_scale);
            cairo_stroke(cr);
        }
    }
}

static void detach_pdf_wayland_surface(CkPdfWaylandSurface *ws)
{
    if (!ws) return;
    Display *dpy = ws->dpy;
    if (dpy && (ws->attached || ws->wl_surf)) {
        XmWaylandLock(dpy);
        for (int i = 0; i < CK_PDF_SLOTS; ++i) {
            destroy_pdf_slot(&ws->slots[i]);
        }
        if (ws->wl_surf) {
            XmWaylandReleaseSurfaceExtensions(dpy, ws->wl_surf);
        }
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
        if (ws->viewport) {
            wp_viewport_destroy(ws->viewport);
            ws->viewport = NULL;
        }
#endif
        if (ws->wl_subsurf) {
            wl_subsurface_destroy(ws->wl_subsurf);
            ws->wl_subsurf = NULL;
        }
        if (ws->wl_surf) {
            wl_surface_destroy(ws->wl_surf);
            ws->wl_surf = NULL;
        }
        if (ws->wl_dpy) {
            wl_display_flush(ws->wl_dpy);
        }
        XmWaylandUnlock(dpy);
    }
    ws->attached = False;
    ws->parent_needs_commit = False;
    ws->widget = NULL;
    ws->dpy = NULL;
    ws->parent_surf = NULL;
}

static Boolean ensure_pdf_attached(CkPdfWaylandSurface *ws, Widget canvas)
{
    if (!ws || !canvas || !XtIsRealized(canvas)) return False;
    Display *dpy = XtDisplay(canvas);
    if (!dpy || !XmWaylandIsActive(dpy)) return False;

    struct wl_surface *top_surf = NULL;
    int x = 0, y = 0, w = 1, h = 1;
    double scale = 1.0;
    if (!XmWaylandGetWidgetSurface(canvas, &top_surf, &x, &y, &w, &h, &scale) || !top_surf) {
        return False;
    }
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (!(scale > 0.25) || !isfinite(scale)) scale = 1.0;
    double ui_scale = 1.0;
    if (XmGetWidgetScale(canvas, &ui_scale) && ui_scale > scale && isfinite(ui_scale)) {
        scale = ui_scale;
    }

    if (ws->attached && ws->widget == canvas && ws->parent_surf == top_surf) {
        if (x != ws->pos_x || y != ws->pos_y) {
            XmWaylandLock(dpy);
            wl_subsurface_set_position(ws->wl_subsurf, x, y);
            XmWaylandUnlock(dpy);
            ws->pos_x = x;
            ws->pos_y = y;
            ws->parent_needs_commit = True;
        }
        ws->surf_w = w;
        ws->surf_h = h;
        ws->scale = scale;
        return True;
    }

    detach_pdf_wayland_surface(ws);

    struct wl_display *wl_dpy = NULL;
    struct wl_compositor *wl_comp = NULL;
    struct wl_subcompositor *wl_subcomp = NULL;
    struct wl_shm *wl_shm = NULL;
    struct wp_viewporter *wp_vp = NULL;
    if (!XmWaylandGetDisplayHandles(dpy, &wl_dpy, &wl_comp, &wl_subcomp, &wl_shm, &wp_vp) ||
        !wl_dpy || !wl_comp || !wl_subcomp || !wl_shm) {
        return False;
    }

    XmWaylandLock(dpy);
    struct wl_surface *child = wl_compositor_create_surface(wl_comp);
    if (!child) {
        XmWaylandUnlock(dpy);
        return False;
    }

    struct wl_region *empty = wl_compositor_create_region(wl_comp);
    if (empty) {
        wl_surface_set_input_region(child, empty);
        wl_region_destroy(empty);
    }

    struct wl_subsurface *sub = wl_subcompositor_get_subsurface(wl_subcomp, child, top_surf);
    if (!sub) {
        wl_surface_destroy(child);
        XmWaylandUnlock(dpy);
        return False;
    }
    wl_subsurface_set_desync(sub);
    wl_subsurface_place_above(sub, top_surf);
    wl_subsurface_set_position(sub, x, y);

    struct wp_viewport *vp = NULL;
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp_vp) {
        vp = wp_viewporter_get_viewport(wp_vp, child);
    }
#endif
    wl_display_flush(wl_dpy);
    XmWaylandUnlock(dpy);

    ws->widget = canvas;
    ws->dpy = dpy;
    ws->wl_dpy = wl_dpy;
    ws->wl_comp = wl_comp;
    ws->wl_subcomp = wl_subcomp;
    ws->wl_shm = wl_shm;
    ws->wp_vp = wp_vp;
    ws->parent_surf = top_surf;
    ws->wl_surf = child;
    ws->wl_subsurf = sub;
    ws->viewport = vp;
    ws->pos_x = x;
    ws->pos_y = y;
    ws->surf_w = w;
    ws->surf_h = h;
    ws->scale = scale;
    ws->attached = True;
    ws->parent_needs_commit = True;
    return True;
}

CkPdfWaylandSurface *ck_pdf_wayland_surface_create(void)
{
    CkPdfWaylandSurface *ws = (CkPdfWaylandSurface *)calloc(1, sizeof(*ws));
    if (!ws) return NULL;
    ws->drm_fd = -1;
    ws->card_fd = -1;
    for (int i = 0; i < CK_PDF_SLOTS; ++i) {
        ws->slots[i].dmabuf_fd = -1;
        ws->slots[i].drm_owner_fd = -1;
    }
    ws->presenter_kind = CK_PDF_PRESENTER_X11;
    ws->scale = 1.0;
    return ws;
}

void ck_pdf_wayland_invalidate_tiles(CkPdfWaylandSurface *ws)
{
    if (!ws) return;
    for (int i = 0; i < CK_PDF_TILE_CACHE_CAP; ++i) {
        if (ws->tiles[i].surf) {
            cairo_surface_destroy(ws->tiles[i].surf);
        }
        memset(&ws->tiles[i], 0, sizeof(ws->tiles[i]));
    }
}

void ck_pdf_wayland_surface_destroy(CkPdfWaylandSurface *ws)
{
    if (!ws) return;
    ck_pdf_wayland_invalidate_tiles(ws);
    detach_pdf_wayland_surface(ws);
#ifdef CK_HAVE_GBM
    if (ws->gbm_dev) {
        gbm_device_destroy(ws->gbm_dev);
        ws->gbm_dev = NULL;
    }
#endif
    if (ws->drm_fd >= 0) close(ws->drm_fd);
    if (ws->card_fd >= 0) close(ws->card_fd);
    free(ws);
}

Boolean ck_pdf_wayland_is_active(Display *dpy)
{
    return dpy ? XmWaylandIsActive(dpy) : False;
}

Boolean ck_pdf_wayland_present(CkPdfWaylandSurface *ws,
                               Widget canvas,
                               int logical_w,
                               int logical_h,
                               const CkPdfWaylandScene *scene)
{
    if (!ws || !canvas || !scene || logical_w < 1 || logical_h < 1) return False;
    Display *dpy = XtDisplay(canvas);
    if (!dpy || !XmWaylandIsActive(dpy)) {
        ws->presenter_kind = CK_PDF_PRESENTER_X11;
        return False;
    }
    if (!ensure_pdf_attached(ws, canvas)) {
        ws->presenter_kind = CK_PDF_PRESENTER_X11;
        return False;
    }

    int phys_w = (int)lround((double)ws->surf_w * ws->scale);
    int phys_h = (int)lround((double)ws->surf_h * ws->scale);
    if (phys_w < 1) phys_w = 1;
    if (phys_h < 1) phys_h = 1;

    XmWaylandLock(dpy);
    CkPdfSlot *slot = !ws->slots[0].busy ? &ws->slots[0]
                    : (!ws->slots[1].busy ? &ws->slots[1]
                    : (!ws->slots[2].busy ? &ws->slots[2] : &ws->slots[0]));
    Boolean is_dmabuf = ensure_pdf_dmabuf_slot_locked(ws, slot, phys_w, phys_h);
    if (!is_dmabuf && !ensure_pdf_shm_slot_locked(ws, slot, phys_w, phys_h)) {
        XmWaylandUnlock(dpy);
        return False;
    }

    uint8_t *dst_pixels = slot->map_ptr;
    uint32_t dst_stride = slot->stride;
#ifdef CK_HAVE_GBM
    void *gbm_map_ctx = NULL;
    if (slot->backing == PDF_SLOT_GBM && slot->bo) {
        dst_pixels = (uint8_t *)gbm_bo_map(slot->bo, 0, 0,
                                           (uint32_t)phys_w, (uint32_t)phys_h,
                                           GBM_BO_TRANSFER_WRITE,
                                           &dst_stride, &gbm_map_ctx);
    }
#endif
    if (!dst_pixels || dst_stride < (uint32_t)phys_w * 4u) {
        XmWaylandUnlock(dpy);
        return False;
    }

#if defined(__linux__)
    if (slot->backing == PDF_SLOT_DRM_DUMB && slot->dmabuf_fd >= 0) {
        struct ck_pdf_dma_buf_sync sync_start = { CK_PDF_DMA_BUF_SYNC_START | CK_PDF_DMA_BUF_SYNC_WRITE };
        (void)ioctl(slot->dmabuf_fd, CK_PDF_DMA_BUF_IOCTL_SYNC, &sync_start);
    }
#endif

    cairo_surface_t *csurf = cairo_image_surface_create_for_data(
        dst_pixels, CAIRO_FORMAT_ARGB32, phys_w, phys_h, (int)dst_stride);
    cairo_t *cr = cairo_create(csurf);
    paint_pdf_scene_physical(ws, cr, phys_w, phys_h, logical_w, logical_h, scene);
    cairo_destroy(cr);
    cairo_surface_flush(csurf);
    cairo_surface_destroy(csurf);

#if defined(__linux__)
    if (slot->backing == PDF_SLOT_DRM_DUMB && slot->dmabuf_fd >= 0) {
        struct ck_pdf_dma_buf_sync sync_end = { CK_PDF_DMA_BUF_SYNC_END | CK_PDF_DMA_BUF_SYNC_WRITE };
        (void)ioctl(slot->dmabuf_fd, CK_PDF_DMA_BUF_IOCTL_SYNC, &sync_end);
    }
#endif
#ifdef CK_HAVE_GBM
    if (slot->backing == PDF_SLOT_GBM && slot->bo && gbm_map_ctx) {
        gbm_bo_unmap(slot->bo, gbm_map_ctx);
    }
#endif

    slot->busy = True;
    (void)XmWaylandSetSurfaceFifo(dpy, ws->wl_surf, True, True);
    wl_surface_attach(ws->wl_surf, slot->wl_buf, 0, 0);
    wl_surface_damage_buffer(ws->wl_surf, 0, 0, phys_w, phys_h);
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (ws->viewport) {
        wp_viewport_set_destination(ws->viewport, ws->surf_w, ws->surf_h);
    } else
#endif
    {
        int iscale = (int)lround(ws->scale);
        if (iscale < 1) iscale = 1;
        wl_surface_set_buffer_scale(ws->wl_surf, iscale);
    }
    wl_surface_commit(ws->wl_surf);
    if (ws->parent_needs_commit && ws->parent_surf) {
        wl_surface_commit(ws->parent_surf);
        ws->parent_needs_commit = False;
    }
    wl_display_flush(ws->wl_dpy);
    XmWaylandUnlock(dpy);

    if (is_dmabuf) {
        ws->presenter_kind = CK_PDF_PRESENTER_WAYLAND_DMABUF;
        ws->dmabuf_frames++;
    } else {
        ws->presenter_kind = CK_PDF_PRESENTER_WAYLAND_SHM;
        ws->shm_frames++;
    }
    return True;
}

CkPdfPresenterKind ck_pdf_wayland_presenter_kind(const CkPdfWaylandSurface *ws)
{
    return ws ? ws->presenter_kind : CK_PDF_PRESENTER_X11;
}

double ck_pdf_wayland_scale(const CkPdfWaylandSurface *ws)
{
    return ws ? ws->scale : 1.0;
}

uint64_t ck_pdf_wayland_tile_hits(const CkPdfWaylandSurface *ws)
{
    return ws ? ws->tile_hits : 0;
}

uint64_t ck_pdf_wayland_tile_misses(const CkPdfWaylandSurface *ws)
{
    return ws ? ws->tile_misses : 0;
}

uint64_t ck_pdf_wayland_dmabuf_frames(const CkPdfWaylandSurface *ws)
{
    return ws ? ws->dmabuf_frames : 0;
}

uint64_t ck_pdf_wayland_shm_frames(const CkPdfWaylandSurface *ws)
{
    return ws ? ws->shm_frames : 0;
}

#else /* !CK_PDF_ENABLE_WAYLAND */

struct CkPdfWaylandSurface {
    int unused;
};

CkPdfWaylandSurface *ck_pdf_wayland_surface_create(void)
{
    return (CkPdfWaylandSurface *)calloc(1, sizeof(CkPdfWaylandSurface));
}

void ck_pdf_wayland_surface_destroy(CkPdfWaylandSurface *ws)
{
    free(ws);
}

Boolean ck_pdf_wayland_is_active(Display *dpy)
{
    (void)dpy;
    return False;
}

void ck_pdf_wayland_invalidate_tiles(CkPdfWaylandSurface *ws)
{
    (void)ws;
}

Boolean ck_pdf_wayland_present(CkPdfWaylandSurface *ws,
                               Widget canvas,
                               int logical_w,
                               int logical_h,
                               const CkPdfWaylandScene *scene)
{
    (void)ws; (void)canvas; (void)logical_w; (void)logical_h; (void)scene;
    return False;
}

CkPdfPresenterKind ck_pdf_wayland_presenter_kind(const CkPdfWaylandSurface *ws)
{
    (void)ws;
    return CK_PDF_PRESENTER_X11;
}

double ck_pdf_wayland_scale(const CkPdfWaylandSurface *ws)
{
    (void)ws;
    return 1.0;
}

uint64_t ck_pdf_wayland_tile_hits(const CkPdfWaylandSurface *ws)
{
    (void)ws;
    return 0;
}

uint64_t ck_pdf_wayland_tile_misses(const CkPdfWaylandSurface *ws)
{
    (void)ws;
    return 0;
}

uint64_t ck_pdf_wayland_dmabuf_frames(const CkPdfWaylandSurface *ws)
{
    (void)ws;
    return 0;
}

uint64_t ck_pdf_wayland_shm_frames(const CkPdfWaylandSurface *ws)
{
    (void)ws;
    return 0;
}

#endif /* CK_PDF_ENABLE_WAYLAND */
