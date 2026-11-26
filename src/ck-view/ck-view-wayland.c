#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "ck-view-wayland.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef CK_HAVE_WAYLAND_SUBSURFACE
#include <Xm/Display.h>
#include <Xm/Wayland.h>
#include <wayland-client.h>
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
#include "viewporter-client-protocol.h"
#endif
#ifdef CK_HAVE_GBM
#include <gbm.h>
#endif
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

const char *ck_view_presenter_kind_name(CkViewPresenterKind kind)
{
    switch (kind) {
        case CK_VIEW_PRESENTER_WAYLAND_DMABUF:
            return "wayland-dmabuf";
        case CK_VIEW_PRESENTER_WAYLAND_SHM:
            return "wayland-shm";
        case CK_VIEW_PRESENTER_X11:
        default:
            return "x11";
    }
}

#ifdef CK_HAVE_WAYLAND_SUBSURFACE

#define CK_DRM_FORMAT_ARGB8888 0x34325241u /* 'A','R','2','4' */
#define CK_DRM_FORMAT_MOD_LINEAR 0ULL

#if defined(__linux__)
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#ifndef MFD_ALLOW_SEALING
#define MFD_ALLOW_SEALING 0x0002U
#endif
#ifndef F_ADD_SEALS
#define F_ADD_SEALS 1033
#endif
#ifndef F_SEAL_SHRINK
#define F_SEAL_SHRINK 0x0002
#endif

struct ck_dma_buf_sync {
    uint64_t flags;
};
#define CK_DMA_BUF_SYNC_WRITE (2ULL << 0)
#define CK_DMA_BUF_SYNC_START (0ULL << 2)
#define CK_DMA_BUF_SYNC_END   (1ULL << 2)
#define CK_DMA_BUF_IOCTL_SYNC _IOW('b', 0, struct ck_dma_buf_sync)

struct ck_udmabuf_create {
    uint32_t memfd;
    uint32_t flags;
    uint64_t offset;
    uint64_t size;
};
#define CK_UDMABUF_FLAGS_CLOEXEC 0x01u
#define CK_UDMABUF_CREATE _IOW('u', 0x42, struct ck_udmabuf_create)

struct ck_drm_mode_create_dumb {
    uint32_t height;
    uint32_t width;
    uint32_t bpp;
    uint32_t flags;
    uint32_t handle;
    uint32_t pitch;
    uint64_t size;
};

struct ck_drm_mode_map_dumb {
    uint32_t handle;
    uint32_t pad;
    uint64_t offset;
};

struct ck_drm_mode_destroy_dumb {
    uint32_t handle;
};

struct ck_drm_prime_handle {
    uint32_t handle;
    uint32_t flags;
    int32_t fd;
};

#define CK_DRM_CLOEXEC O_CLOEXEC
#define CK_DRM_RDWR    O_RDWR
#define CK_DRM_IOCTL_PRIME_HANDLE_TO_FD _IOWR('d', 0x2d, struct ck_drm_prime_handle)
#define CK_DRM_IOCTL_MODE_CREATE_DUMB   _IOWR('d', 0xb2, struct ck_drm_mode_create_dumb)
#define CK_DRM_IOCTL_MODE_MAP_DUMB      _IOWR('d', 0xb3, struct ck_drm_mode_map_dumb)
#define CK_DRM_IOCTL_MODE_DESTROY_DUMB  _IOWR('d', 0xb4, struct ck_drm_mode_destroy_dumb)
#endif /* __linux__ */

typedef enum {
    SLOT_NONE = 0,
    SLOT_SHM = 1,
    SLOT_UDMABUF = 2,
    SLOT_DRM_DUMB = 3,
    SLOT_GBM = 4
} CkViewSlotBacking;

typedef struct {
    CkViewSlotBacking backing;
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
} CkViewSlot;

struct CkViewWaylandSurface {
    Widget widget;
    Display *dpy;
    Boolean attached;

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
    int udmabuf_dev_fd;
    Boolean drm_probed;
#ifdef CK_HAVE_GBM
    struct gbm_device *gbm_dev;
#endif

    int pos_x;
    int pos_y;
    int surf_w;
    int surf_h;
    double scale;

    CkViewSlot slots[2];
    CkViewPresenterKind presenter_kind;
    uint64_t dmabuf_frames;
    uint64_t shm_frames;
};

static void on_wl_buffer_release(void *data, struct wl_buffer *wl_buffer)
{
    (void)wl_buffer;
    CkViewSlot *slot = (CkViewSlot *)data;
    if (slot) {
        slot->busy = False;
    }
}

static const struct wl_buffer_listener kSlotBufListener = {
    on_wl_buffer_release
};

static int create_shm_file(size_t size)
{
    int fd = -1;
#if defined(__linux__)
    fd = memfd_create("ck-view-shm", MFD_CLOEXEC);
#endif
    if (fd < 0) {
        char name[64];
        static unsigned int seq = 0;
        snprintf(name, sizeof(name), "/ck-view-%d-%u", (int)getpid(), ++seq);
        fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            shm_unlink(name);
            int fl = fcntl(fd, F_GETFD);
            if (fl >= 0) fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
        }
    }
    if (fd < 0) return -1;
    while (ftruncate(fd, (off_t)size) < 0) {
        if (errno != EINTR) {
            close(fd);
            return -1;
        }
    }
    return fd;
}

static void probe_dmabuf_devices(CkViewWaylandSurface *ws)
{
    if (!ws || ws->drm_probed) return;
    ws->drm_probed = True;

#if defined(__linux__)
    const char *env_drm = getenv("CK_VIEW_DRM_DEVICE");
    const char *render_candidates[] = {
        (env_drm && strstr(env_drm, "card") == NULL) ? env_drm : NULL,
        "/dev/dri/renderD128",
        "/dev/dri/renderD129",
        NULL
    };
    for (size_t i = 0; i < sizeof(render_candidates) / sizeof(render_candidates[0]); ++i) {
        const char *p = render_candidates[i];
        if (!p || !p[0]) continue;
        int fd = open(p, O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            ws->drm_fd = fd;
#ifdef CK_HAVE_GBM
            ws->gbm_dev = gbm_create_device(fd);
#endif
            break;
        }
    }
    const char *card_candidates[] = {
        (env_drm && strstr(env_drm, "card") != NULL) ? env_drm : NULL,
        "/dev/dri/card0",
        "/dev/dri/card1",
        NULL
    };
    for (size_t i = 0; i < sizeof(card_candidates) / sizeof(card_candidates[0]); ++i) {
        const char *p = card_candidates[i];
        if (!p || !p[0]) continue;
        int fd = open(p, O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            ws->card_fd = fd;
            break;
        }
    }
    ws->udmabuf_dev_fd = open("/dev/udmabuf", O_RDWR | O_CLOEXEC);
#endif
}

static void destroy_slot(CkViewSlot *s)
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
    if (s->backing == SLOT_DRM_DUMB && s->drm_owner_fd >= 0 && s->dumb_handle != 0) {
        struct ck_drm_mode_destroy_dumb dd;
        memset(&dd, 0, sizeof(dd));
        dd.handle = s->dumb_handle;
        (void)ioctl(s->drm_owner_fd, CK_DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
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
    s->backing = SLOT_NONE;
}

#if defined(__linux__)
static Boolean alloc_udmabuf_backing(int udmabuf_dev_fd,
                                     int width,
                                     int height,
                                     CkViewSlot *s)
{
    if (udmabuf_dev_fd < 0 || width <= 0 || height <= 0) return False;
    long pg = sysconf(_SC_PAGESIZE);
    if (pg <= 0) pg = 4096;
    size_t page_sz = (size_t)pg;
    uint32_t stride = (uint32_t)width * 4u;
    size_t raw_sz = (size_t)stride * (size_t)height;
    size_t aligned_sz = (raw_sz + page_sz - 1u) & ~(page_sz - 1u);

    int mfd = memfd_create("ck-view-udmabuf", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (mfd < 0) return False;
    if (ftruncate(mfd, (off_t)aligned_sz) != 0 ||
        fcntl(mfd, F_ADD_SEALS, F_SEAL_SHRINK) != 0) {
        close(mfd);
        return False;
    }

    struct ck_udmabuf_create req;
    memset(&req, 0, sizeof(req));
    req.memfd = (uint32_t)mfd;
    req.flags = CK_UDMABUF_FLAGS_CLOEXEC;
    req.offset = 0;
    req.size = aligned_sz;
    int dfd = ioctl(udmabuf_dev_fd, CK_UDMABUF_CREATE, &req);
    close(mfd);
    if (dfd < 0) return False;

    void *ptr = mmap(NULL, aligned_sz, PROT_READ | PROT_WRITE, MAP_SHARED, dfd, 0);
    if (ptr == MAP_FAILED) {
        close(dfd);
        return False;
    }

    s->backing = SLOT_UDMABUF;
    s->dmabuf_fd = dfd;
    s->map_ptr = (uint8_t *)ptr;
    s->map_size = aligned_sz;
    s->stride = stride;
    s->modifier = CK_DRM_FORMAT_MOD_LINEAR;
    s->width = width;
    s->height = height;
    return True;
}

static Boolean alloc_drm_dumb_backing(int drm_fd,
                                      int width,
                                      int height,
                                      CkViewSlot *s)
{
    if (drm_fd < 0 || width <= 0 || height <= 0) return False;
    struct ck_drm_mode_create_dumb cd;
    memset(&cd, 0, sizeof(cd));
    cd.width = (uint32_t)width;
    cd.height = (uint32_t)height;
    cd.bpp = 32;
    if (ioctl(drm_fd, CK_DRM_IOCTL_MODE_CREATE_DUMB, &cd) != 0 || cd.handle == 0 || cd.size == 0) {
        return False;
    }

    struct ck_drm_prime_handle ph;
    memset(&ph, 0, sizeof(ph));
    ph.handle = cd.handle;
    ph.flags = CK_DRM_CLOEXEC | CK_DRM_RDWR;
    if (ioctl(drm_fd, CK_DRM_IOCTL_PRIME_HANDLE_TO_FD, &ph) != 0 || ph.fd < 0) {
        struct ck_drm_mode_destroy_dumb dd = { cd.handle };
        (void)ioctl(drm_fd, CK_DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
        return False;
    }

    struct ck_drm_mode_map_dumb md;
    memset(&md, 0, sizeof(md));
    md.handle = cd.handle;
    void *ptr = MAP_FAILED;
    if (ioctl(drm_fd, CK_DRM_IOCTL_MODE_MAP_DUMB, &md) == 0) {
        ptr = mmap(NULL, (size_t)cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, (off_t)md.offset);
    }
    if (ptr == MAP_FAILED) {
        ptr = mmap(NULL, (size_t)cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, ph.fd, 0);
    }
    if (ptr == MAP_FAILED) {
        close(ph.fd);
        struct ck_drm_mode_destroy_dumb dd = { cd.handle };
        (void)ioctl(drm_fd, CK_DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
        return False;
    }

    s->backing = SLOT_DRM_DUMB;
    s->dmabuf_fd = ph.fd;
    s->drm_owner_fd = drm_fd;
    s->dumb_handle = cd.handle;
    s->map_ptr = (uint8_t *)ptr;
    s->map_size = (size_t)cd.size;
    s->stride = cd.pitch;
    s->modifier = CK_DRM_FORMAT_MOD_LINEAR;
    s->width = width;
    s->height = height;
    return True;
}
#endif /* __linux__ */

#ifdef CK_HAVE_GBM
static Boolean alloc_gbm_backing(struct gbm_device *gbm_dev,
                                 int width,
                                 int height,
                                 CkViewSlot *s)
{
    if (!gbm_dev || width <= 0 || height <= 0) return False;
    uint32_t flags_list[] = {
        GBM_BO_USE_LINEAR | GBM_BO_USE_RENDERING,
        GBM_BO_USE_LINEAR | GBM_BO_USE_WRITE,
        GBM_BO_USE_RENDERING
    };
    struct gbm_bo *bo = NULL;
    for (size_t i = 0; i < sizeof(flags_list) / sizeof(flags_list[0]); ++i) {
        bo = gbm_bo_create(gbm_dev, (uint32_t)width, (uint32_t)height,
                           GBM_FORMAT_ARGB8888, flags_list[i]);
        if (bo) break;
    }
    if (!bo) return False;

    /* Verify CPU transfer mapping is supported by this driver before committing to GBM */
    uint32_t test_stride = 0;
    void *map_ctx = NULL;
    void *mapped = gbm_bo_map(bo, 0, 0, (uint32_t)width, (uint32_t)height,
                              GBM_BO_TRANSFER_WRITE, &test_stride, &map_ctx);
    if (!mapped) {
        gbm_bo_destroy(bo);
        return False;
    }
    gbm_bo_unmap(bo, map_ctx);

    int dfd = gbm_bo_get_fd(bo);
    if (dfd < 0) {
        gbm_bo_destroy(bo);
        return False;
    }

    s->backing = SLOT_GBM;
    s->bo = bo;
    s->dmabuf_fd = dfd;
    s->stride = gbm_bo_get_stride(bo);
    s->modifier = gbm_bo_get_modifier(bo);
    s->width = width;
    s->height = height;
    return True;
}
#endif /* CK_HAVE_GBM */

static Boolean ensure_dmabuf_slot_locked(CkViewWaylandSurface *ws, CkViewSlot *s, int width, int height)
{
    if (!ws || !ws->dpy || width <= 0 || height <= 0) return False;
    const char *disable = getenv("CK_VIEW_DISABLE_DMABUF");
    if (disable && strcmp(disable, "1") == 0) return False;

    if (!XmWaylandGetDmabuf(ws->dpy, NULL, NULL)) {
        return False;
    }
    if (s->wl_buf && s->backing >= SLOT_UDMABUF && s->width == width && s->height == height) {
        return True;
    }

    destroy_slot(s);
    s->dmabuf_fd = -1;
    s->drm_owner_fd = -1;
    probe_dmabuf_devices(ws);

    Boolean allocated = False;
#ifdef CK_HAVE_GBM
    if (!allocated && ws->gbm_dev) {
        if (alloc_gbm_backing(ws->gbm_dev, width, height, s)) {
            if (XmWaylandHasDmabufFormat(ws->dpy, CK_DRM_FORMAT_ARGB8888, s->modifier)) {
                allocated = True;
            } else {
                destroy_slot(s);
                s->dmabuf_fd = -1;
                s->drm_owner_fd = -1;
            }
        }
    }
#endif
#if defined(__linux__)
    if (!allocated && ws->card_fd >= 0 &&
        XmWaylandHasDmabufFormat(ws->dpy, CK_DRM_FORMAT_ARGB8888, CK_DRM_FORMAT_MOD_LINEAR)) {
        if (alloc_drm_dumb_backing(ws->card_fd, width, height, s)) {
            allocated = True;
        }
    }
    const char *allow_udmabuf = getenv("CK_VIEW_ALLOW_UDMABUF");
    if (!allocated && allow_udmabuf && strcmp(allow_udmabuf, "1") == 0 &&
        ws->udmabuf_dev_fd >= 0 &&
        XmWaylandHasDmabufFormat(ws->dpy, CK_DRM_FORMAT_ARGB8888, CK_DRM_FORMAT_MOD_LINEAR)) {
        if (alloc_udmabuf_backing(ws->udmabuf_dev_fd, width, height, s)) {
            allocated = True;
        }
    }
#endif
    if (!allocated) return False;

    XmWaylandDmabufPlane plane;
    plane.fd = s->dmabuf_fd;
    plane.offset = 0;
    plane.stride = s->stride;
    plane.modifier = s->modifier;

    struct wl_buffer *buf = NULL;
    if (!XmWaylandImportDmabuf(ws->dpy, &plane, 1, width, height,
                               CK_DRM_FORMAT_ARGB8888, 0, &buf) || !buf) {
        destroy_slot(s);
        s->dmabuf_fd = -1;
        s->drm_owner_fd = -1;
        return False;
    }

    s->wl_buf = buf;
    s->busy = False;
    wl_buffer_add_listener(buf, &kSlotBufListener, s);
    return True;
}

static Boolean ensure_shm_slot_locked(CkViewWaylandSurface *ws, CkViewSlot *s, int width, int height)
{
    if (!ws || !ws->wl_shm || width <= 0 || height <= 0) return False;
    if (s->wl_buf && s->backing == SLOT_SHM && s->width == width && s->height == height) {
        return True;
    }
    destroy_slot(s);
    s->dmabuf_fd = -1;
    s->drm_owner_fd = -1;

    uint32_t stride = (uint32_t)width * 4u;
    size_t sz = (size_t)stride * (size_t)height;
    int fd = create_shm_file(sz);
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

    s->backing = SLOT_SHM;
    s->wl_buf = buf;
    s->map_ptr = (uint8_t *)ptr;
    s->map_size = sz;
    s->stride = stride;
    s->width = width;
    s->height = height;
    s->busy = False;
    wl_buffer_add_listener(buf, &kSlotBufListener, s);
    return True;
}

static void detach_wayland_surface(CkViewWaylandSurface *ws)
{
    if (!ws) return;
    Display *dpy = ws->dpy;
    if (dpy && (ws->attached || ws->wl_surf)) {
        XmWaylandLock(dpy);
        destroy_slot(&ws->slots[0]);
        destroy_slot(&ws->slots[1]);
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
    ws->widget = NULL;
    ws->dpy = NULL;
    ws->parent_surf = NULL;
}

static Boolean ensure_attached(CkViewWaylandSurface *ws, Widget canvas)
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
        }
        ws->surf_w = w;
        ws->surf_h = h;
        ws->scale = scale;
        return True;
    }

    detach_wayland_surface(ws);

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
    return True;
}

CkViewWaylandSurface *ck_view_wayland_surface_create(void)
{
    CkViewWaylandSurface *ws = (CkViewWaylandSurface *)calloc(1, sizeof(*ws));
    if (!ws) return NULL;
    ws->drm_fd = -1;
    ws->card_fd = -1;
    ws->udmabuf_dev_fd = -1;
    ws->slots[0].dmabuf_fd = -1;
    ws->slots[0].drm_owner_fd = -1;
    ws->slots[1].dmabuf_fd = -1;
    ws->slots[1].drm_owner_fd = -1;
    ws->presenter_kind = CK_VIEW_PRESENTER_X11;
    ws->scale = 1.0;
    return ws;
}

void ck_view_wayland_surface_destroy(CkViewWaylandSurface *ws)
{
    if (!ws) return;
    detach_wayland_surface(ws);
#ifdef CK_HAVE_GBM
    if (ws->gbm_dev) {
        gbm_device_destroy(ws->gbm_dev);
        ws->gbm_dev = NULL;
    }
#endif
    if (ws->drm_fd >= 0) close(ws->drm_fd);
    if (ws->card_fd >= 0) close(ws->card_fd);
    if (ws->udmabuf_dev_fd >= 0) close(ws->udmabuf_dev_fd);
    free(ws);
}

Boolean ck_view_wayland_is_active(Display *dpy)
{
    if (!dpy) return False;
    return XmWaylandIsActive(dpy);
}

Boolean ck_view_wayland_present(CkViewWaylandSurface *ws,
                                Widget canvas,
                                int logical_w,
                                int logical_h,
                                CkViewCairoDrawFn draw_fn,
                                void *user_data)
{
    if (!ws || !canvas || !draw_fn || logical_w < 1 || logical_h < 1) return False;
    Display *dpy = XtDisplay(canvas);
    if (!dpy || !XmWaylandIsActive(dpy)) {
        ws->presenter_kind = CK_VIEW_PRESENTER_X11;
        return False;
    }
    if (!ensure_attached(ws, canvas)) {
        ws->presenter_kind = CK_VIEW_PRESENTER_X11;
        return False;
    }

    int phys_w = (int)lround((double)ws->surf_w * ws->scale);
    int phys_h = (int)lround((double)ws->surf_h * ws->scale);
    if (phys_w < 1) phys_w = 1;
    if (phys_h < 1) phys_h = 1;

    XmWaylandLock(dpy);
    CkViewSlot *slot = !ws->slots[0].busy ? &ws->slots[0]
                     : (!ws->slots[1].busy ? &ws->slots[1] : &ws->slots[0]);

    Boolean is_dmabuf = ensure_dmabuf_slot_locked(ws, slot, phys_w, phys_h);
    if (!is_dmabuf && !ensure_shm_slot_locked(ws, slot, phys_w, phys_h)) {
        XmWaylandUnlock(dpy);
        return False;
    }

    uint8_t *dst_pixels = slot->map_ptr;
    uint32_t dst_stride = slot->stride;
#ifdef CK_HAVE_GBM
    void *gbm_map_ctx = NULL;
    if (slot->backing == SLOT_GBM && slot->bo) {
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
    if ((slot->backing == SLOT_UDMABUF || slot->backing == SLOT_DRM_DUMB) && slot->dmabuf_fd >= 0) {
        struct ck_dma_buf_sync sync_start = { CK_DMA_BUF_SYNC_START | CK_DMA_BUF_SYNC_WRITE };
        (void)ioctl(slot->dmabuf_fd, CK_DMA_BUF_IOCTL_SYNC, &sync_start);
    }
#endif

    cairo_surface_t *csurf = cairo_image_surface_create_for_data(
        dst_pixels, CAIRO_FORMAT_ARGB32, phys_w, phys_h, (int)dst_stride);
    cairo_t *cr = cairo_create(csurf);
    double sx = (double)phys_w / (double)logical_w;
    double sy = (double)phys_h / (double)logical_h;
    cairo_scale(cr, sx, sy);
    draw_fn(cr, logical_w, logical_h, user_data);
    cairo_destroy(cr);
    cairo_surface_flush(csurf);
    cairo_surface_destroy(csurf);

#if defined(__linux__)
    if ((slot->backing == SLOT_UDMABUF || slot->backing == SLOT_DRM_DUMB) && slot->dmabuf_fd >= 0) {
        struct ck_dma_buf_sync sync_end = { CK_DMA_BUF_SYNC_END | CK_DMA_BUF_SYNC_WRITE };
        (void)ioctl(slot->dmabuf_fd, CK_DMA_BUF_IOCTL_SYNC, &sync_end);
    }
#endif
#ifdef CK_HAVE_GBM
    if (slot->backing == SLOT_GBM && slot->bo && gbm_map_ctx) {
        gbm_bo_unmap(slot->bo, gbm_map_ctx);
    }
#endif

    slot->busy = True;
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
    wl_display_flush(ws->wl_dpy);
    XmWaylandUnlock(dpy);

    if (is_dmabuf) {
        ws->presenter_kind = CK_VIEW_PRESENTER_WAYLAND_DMABUF;
        ws->dmabuf_frames++;
    } else {
        ws->presenter_kind = CK_VIEW_PRESENTER_WAYLAND_SHM;
        ws->shm_frames++;
    }
    return True;
}

CkViewPresenterKind ck_view_wayland_presenter_kind(const CkViewWaylandSurface *ws)
{
    return ws ? ws->presenter_kind : CK_VIEW_PRESENTER_X11;
}

uint64_t ck_view_wayland_dmabuf_frames(const CkViewWaylandSurface *ws)
{
    return ws ? ws->dmabuf_frames : 0;
}

uint64_t ck_view_wayland_shm_frames(const CkViewWaylandSurface *ws)
{
    return ws ? ws->shm_frames : 0;
}

int ck_view_wayland_probe_dmabuf_allocator(int width, int height, uint32_t *stride_out)
{
    if (width <= 0 || height <= 0) return -1;
    CkViewWaylandSurface *ws = ck_view_wayland_surface_create();
    if (!ws) return -1;
    probe_dmabuf_devices(ws);

    CkViewSlot slot;
    memset(&slot, 0, sizeof(slot));
    slot.dmabuf_fd = -1;
    slot.drm_owner_fd = -1;

    Boolean ok = False;
#if defined(__linux__)
    if (!ok && ws->udmabuf_dev_fd >= 0) {
        ok = alloc_udmabuf_backing(ws->udmabuf_dev_fd, width, height, &slot);
    }
#endif
#ifdef CK_HAVE_GBM
    if (!ok && ws->gbm_dev) {
        ok = alloc_gbm_backing(ws->gbm_dev, width, height, &slot);
    }
#endif
#if defined(__linux__)
    if (!ok && ws->card_fd >= 0) {
        ok = alloc_drm_dumb_backing(ws->card_fd, width, height, &slot);
    }
#endif
    if (ok) {
        if (stride_out) *stride_out = slot.stride;
        if (slot.map_ptr && slot.map_size >= 4) {
            slot.map_ptr[0] = 0xAA;
            slot.map_ptr[1] = 0x55;
            slot.map_ptr[2] = 0x33;
            slot.map_ptr[3] = 0xFF;
        }
        destroy_slot(&slot);
        ck_view_wayland_surface_destroy(ws);
        return 1;
    }
    ck_view_wayland_surface_destroy(ws);
    return 0;
}

#else /* !CK_HAVE_WAYLAND_SUBSURFACE */

struct CkViewWaylandSurface {
    int dummy;
};

CkViewWaylandSurface *ck_view_wayland_surface_create(void)
{
    return (CkViewWaylandSurface *)calloc(1, sizeof(CkViewWaylandSurface));
}

void ck_view_wayland_surface_destroy(CkViewWaylandSurface *ws)
{
    free(ws);
}

Boolean ck_view_wayland_is_active(Display *dpy)
{
    (void)dpy;
    return False;
}

Boolean ck_view_wayland_present(CkViewWaylandSurface *ws,
                                Widget canvas,
                                int logical_w,
                                int logical_h,
                                CkViewCairoDrawFn draw_fn,
                                void *user_data)
{
    (void)ws;
    (void)canvas;
    (void)logical_w;
    (void)logical_h;
    (void)draw_fn;
    (void)user_data;
    return False;
}

CkViewPresenterKind ck_view_wayland_presenter_kind(const CkViewWaylandSurface *ws)
{
    (void)ws;
    return CK_VIEW_PRESENTER_X11;
}

uint64_t ck_view_wayland_dmabuf_frames(const CkViewWaylandSurface *ws)
{
    (void)ws;
    return 0;
}

uint64_t ck_view_wayland_shm_frames(const CkViewWaylandSurface *ws)
{
    (void)ws;
    return 0;
}

int ck_view_wayland_probe_dmabuf_allocator(int width, int height, uint32_t *stride_out)
{
    if (width <= 0 || height <= 0) return -1;
    if (stride_out) *stride_out = 0;
    return 0;
}

#endif /* CK_HAVE_WAYLAND_SUBSURFACE */
