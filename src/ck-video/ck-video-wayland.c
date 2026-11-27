#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "ck-video-wayland.h"

#include <Xm/Xm.h>
#include <cairo/cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if defined(CK_HAVE_WAYLAND_SUBSURFACE) && defined(__has_include)
#if __has_include(<Xm/Wayland.h>)
#include <Xm/Wayland.h>
#include <wayland-client.h>
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
#include "viewporter-client-protocol.h"
#endif
#define CK_VIDEO_ENABLE_WAYLAND 1
#endif
#endif

const char *ck_video_wayland_presenter_name(CkVideoPresenterKind kind)
{
    switch (kind) {
        case CK_VIDEO_PRESENTER_WAYLAND_DMABUF:
            return "wayland-dmabuf-zerocopy";
        case CK_VIDEO_PRESENTER_WAYLAND_SHM:
            return "wayland-shm";
        case CK_VIDEO_PRESENTER_X11:
        default:
            return "x11";
    }
}

#ifdef CK_VIDEO_ENABLE_WAYLAND

#define CK_VIDEO_TRANSIENT_BUFS 16
#define CK_VIDEO_SHM_SLOTS      3
#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID 0x00ffffffffffffffULL
#endif

typedef struct {
    struct wl_buffer *wl_buf;
    Boolean in_use;
} CkVideoTransientBuf;

typedef struct {
    struct wl_buffer *wl_buf;
    uint8_t *map_ptr;
    size_t map_size;
    uint32_t stride;
    int width;
    int height;
    uint32_t shm_format;
    Boolean busy;
} CkVideoShmSlot;

struct CkVideoWaylandPresenter {
    Widget widget;
    Display *dpy;
    struct wl_display *wl_dpy;
    struct wl_compositor *wl_comp;
    struct wl_subcompositor *wl_subcomp;
    struct wl_shm *wl_shm;
    struct wp_viewporter *wp_vp;

    struct wl_surface *parent_surf;
    struct wl_surface *vid_surf;
    struct wl_subsurface *vid_subsurf;
    struct wp_viewport *vid_vp;

    struct wl_surface *sub_surf;
    struct wl_subsurface *sub_subsurf;
    struct wp_viewport *sub_vp;

    int canvas_x;
    int canvas_y;
    int canvas_w;
    int canvas_h;
    int vid_rel_x;
    int vid_rel_y;
    int vid_dst_w;
    int vid_dst_h;
    double scale;
    Boolean attached;
    Boolean mapped;
    Boolean sub_mapped;
    Boolean hdr_active_on_surf;

    CkVideoTransientBuf transient_bufs[CK_VIDEO_TRANSIENT_BUFS];
    int next_transient_idx;

    CkVideoShmSlot vid_slots[CK_VIDEO_SHM_SLOTS];
    CkVideoShmSlot sub_slots[CK_VIDEO_SHM_SLOTS];
    int sub_rel_x;
    int sub_rel_y;
    char last_sub_text[384];
    int last_sub_w;
    int last_sub_h;

    CkVideoPresenterKind presenter_kind;
    uint64_t dmabuf_frames;
    uint64_t shm_frames;
    uint64_t hdr_frames;
};

static int create_anon_shm_fd(size_t size)
{
    if (size == 0) return -1;
    int fd = -1;
#if defined(__linux__)
    fd = memfd_create("ck-video-wl-shm", MFD_CLOEXEC);
#endif
    if (fd < 0) {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        if (!rt || !rt[0]) rt = "/var/tmp";
        char tmpl[512];
        snprintf(tmpl, sizeof(tmpl), "%s/ck-video-wl-XXXXXX", rt);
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

static void on_transient_buf_release(void *data, struct wl_buffer *wl_buf)
{
    CkVideoTransientBuf *tb = (CkVideoTransientBuf *)data;
    if (tb && tb->wl_buf == wl_buf) {
        tb->wl_buf = NULL;
        tb->in_use = False;
    }
    if (wl_buf) {
        wl_buffer_destroy(wl_buf);
    }
}

static const struct wl_buffer_listener kTransientBufListener = {
    .release = on_transient_buf_release
};

static void on_shm_slot_release(void *data, struct wl_buffer *wl_buf)
{
    (void)wl_buf;
    CkVideoShmSlot *s = (CkVideoShmSlot *)data;
    if (s) s->busy = False;
}

static const struct wl_buffer_listener kShmSlotListener = {
    .release = on_shm_slot_release
};

static void destroy_shm_slot(CkVideoShmSlot *s)
{
    if (!s) return;
    if (s->wl_buf) {
        wl_buffer_destroy(s->wl_buf);
        s->wl_buf = NULL;
    }
    if (s->map_ptr && s->map_size > 0) {
        munmap(s->map_ptr, s->map_size);
    }
    memset(s, 0, sizeof(*s));
}

static Boolean ensure_shm_slot_locked(CkVideoWaylandPresenter *wp,
                                      CkVideoShmSlot *s,
                                      int width, int height,
                                      uint32_t shm_format)
{
    if (!wp || !wp->wl_shm || width <= 0 || height <= 0) return False;
    if (s->wl_buf && s->width == width && s->height == height &&
        s->shm_format == shm_format && s->map_ptr) {
        return True;
    }
    destroy_shm_slot(s);

    uint32_t stride = (uint32_t)width * 4u;
    size_t sz = (size_t)stride * (size_t)height;
    int fd = create_anon_shm_fd(sz);
    if (fd < 0) return False;

    void *ptr = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ptr == MAP_FAILED) {
        close(fd);
        return False;
    }

    struct wl_shm_pool *pool = wl_shm_create_pool(wp->wl_shm, fd, (int32_t)sz);
    close(fd);
    if (!pool) {
        munmap(ptr, sz);
        return False;
    }

    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, width, height, (int32_t)stride, shm_format);
    wl_shm_pool_destroy(pool);
    if (!buf) {
        munmap(ptr, sz);
        return False;
    }

    s->wl_buf = buf;
    s->map_ptr = (uint8_t *)ptr;
    s->map_size = sz;
    s->stride = stride;
    s->width = width;
    s->height = height;
    s->shm_format = shm_format;
    s->busy = False;
    wl_buffer_add_listener(buf, &kShmSlotListener, s);
    return True;
}

static void register_transient_buf_locked(CkVideoWaylandPresenter *wp, struct wl_buffer *buf)
{
    int chosen = -1;
    for (int i = 0; i < CK_VIDEO_TRANSIENT_BUFS; ++i) {
        int idx = (wp->next_transient_idx + i) % CK_VIDEO_TRANSIENT_BUFS;
        if (!wp->transient_bufs[idx].in_use) {
            chosen = idx;
            break;
        }
    }
    if (chosen < 0) {
        chosen = wp->next_transient_idx % CK_VIDEO_TRANSIENT_BUFS;
        if (wp->transient_bufs[chosen].wl_buf) {
            wl_buffer_destroy(wp->transient_bufs[chosen].wl_buf);
            wp->transient_bufs[chosen].wl_buf = NULL;
        }
    }
    wp->next_transient_idx = (chosen + 1) % CK_VIDEO_TRANSIENT_BUFS;
    wp->transient_bufs[chosen].wl_buf = buf;
    wp->transient_bufs[chosen].in_use = True;
    wl_buffer_add_listener(buf, &kTransientBufListener, &wp->transient_bufs[chosen]);
}

static void apply_hdr_metadata_locked(CkVideoWaylandPresenter *wp,
                                      const CkVideoHdrMetadata *hdr)
{
    if (!wp || !wp->dpy || !wp->vid_surf) return;
    if (!hdr || (hdr->transfer_function == CK_VIDEO_COLOR_TF_DEFAULT &&
                 hdr->primaries == CK_VIDEO_COLOR_PRI_DEFAULT &&
                 !hdr->is_hdr)) {
        if (wp->hdr_active_on_surf) {
            XmWaylandSetSurfaceHdrMetadata(wp->dpy, wp->vid_surf, NULL);
            wp->hdr_active_on_surf = False;
        }
        return;
    }

    XmWaylandHdrMetadata xm_hdr;
    memset(&xm_hdr, 0, sizeof(xm_hdr));
    xm_hdr.transfer_function = hdr->transfer_function;
    xm_hdr.primaries = hdr->primaries;
    xm_hdr.has_mastering_display_primaries = hdr->has_mastering_display_primaries ? True : False;
    xm_hdr.display_primaries_rx = hdr->display_primaries_rx;
    xm_hdr.display_primaries_ry = hdr->display_primaries_ry;
    xm_hdr.display_primaries_gx = hdr->display_primaries_gx;
    xm_hdr.display_primaries_gy = hdr->display_primaries_gy;
    xm_hdr.display_primaries_bx = hdr->display_primaries_bx;
    xm_hdr.display_primaries_by = hdr->display_primaries_by;
    xm_hdr.white_point_x = hdr->white_point_x;
    xm_hdr.white_point_y = hdr->white_point_y;
    xm_hdr.has_mastering_luminance = hdr->has_mastering_luminance ? True : False;
    xm_hdr.min_luminance_10000 = hdr->min_luminance_10000;
    xm_hdr.max_luminance = hdr->max_luminance;
    xm_hdr.max_cll = hdr->max_cll;
    xm_hdr.max_fall = hdr->max_fall;

    if (XmWaylandSetSurfaceHdrMetadata(wp->dpy, wp->vid_surf, &xm_hdr)) {
        wp->hdr_active_on_surf = True;
        if (hdr->is_hdr) {
            wp->hdr_frames++;
        }
    }
}

static void paint_subtitle_pill_cairo(cairo_t *cr, int box_w, int box_h,
                                      double y_offset, const char *subtitle_text)
{
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 15.0);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, subtitle_text, &ext);

    double pill_w = ext.width + 24.0;
    if (pill_w > (double)box_w - 8.0) pill_w = (double)box_w - 8.0;
    if (pill_w < 40.0) pill_w = 40.0;
    double pill_x = ((double)box_w - pill_w) * 0.5;
    double pill_y = y_offset;
    double pill_h = (double)box_h;

    cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.78);
    cairo_rectangle(cr, pill_x, pill_y, pill_w, pill_h);
    cairo_fill(cr);

    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 1.0);
    double tx = ((double)box_w - ext.width) * 0.5 - ext.x_bearing;
    double ty = pill_y + (pill_h + ext.height) * 0.5 - 2.0;
    cairo_move_to(cr, tx, ty);
    cairo_show_text(cr, subtitle_text);
}

static Boolean update_subtitle_subsurface_locked(CkVideoWaylandPresenter *wp,
                                                 const CkVideoRect *dst_rect,
                                                 const char *subtitle_text)
{
    if (!wp || !wp->wl_comp || !wp->wl_subcomp || !wp->parent_surf || !wp->vid_surf) return False;

    if (!subtitle_text || !subtitle_text[0]) {
        if (wp->sub_mapped && wp->sub_surf) {
            wl_surface_attach(wp->sub_surf, NULL, 0, 0);
            wl_surface_commit(wp->sub_surf);
            wp->sub_mapped = False;
            wp->last_sub_text[0] = '\0';
            return True;
        }
        return False;
    }

    int avail_w = dst_rect->w > 32 ? (dst_rect->w - 16) : dst_rect->w;
    if (avail_w < 64) avail_w = 64;
    int box_w = avail_w > 720 ? 720 : avail_w;
    int box_h = 38;
    int sub_x = wp->canvas_x + dst_rect->x + (dst_rect->w - box_w) / 2;
    int sub_y = wp->canvas_y + dst_rect->y + dst_rect->h - box_h - 14;
    if (sub_y < wp->canvas_y + 4) sub_y = wp->canvas_y + 4;

    Boolean need_parent_commit = False;
    if (!wp->sub_surf) {
        wp->sub_surf = wl_compositor_create_surface(wp->wl_comp);
        if (!wp->sub_surf) return False;
        struct wl_region *empty = wl_compositor_create_region(wp->wl_comp);
        if (empty) {
            wl_surface_set_input_region(wp->sub_surf, empty);
            wl_region_destroy(empty);
        }
        wp->sub_subsurf = wl_subcompositor_get_subsurface(
            wp->wl_subcomp, wp->sub_surf, wp->parent_surf);
        if (!wp->sub_subsurf) {
            wl_surface_destroy(wp->sub_surf);
            wp->sub_surf = NULL;
            return False;
        }
        wl_subsurface_set_desync(wp->sub_subsurf);
        wl_subsurface_place_above(wp->sub_subsurf, wp->vid_surf);
        wp->sub_rel_x = INT32_MIN;
        wp->sub_rel_y = INT32_MIN;
        need_parent_commit = True;
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
        if (wp->wp_vp) {
            wp->sub_vp = wp_viewporter_get_viewport(wp->wp_vp, wp->sub_surf);
        }
#endif
    }

    if (!wp->sub_mapped || sub_x != wp->sub_rel_x || sub_y != wp->sub_rel_y) {
        wl_subsurface_set_position(wp->sub_subsurf, sub_x, sub_y);
        wl_subsurface_place_above(wp->sub_subsurf, wp->vid_surf);
        wp->sub_rel_x = sub_x;
        wp->sub_rel_y = sub_y;
        need_parent_commit = True;
    }

    if (wp->sub_mapped &&
        wp->last_sub_w == box_w && wp->last_sub_h == box_h &&
        strcmp(wp->last_sub_text, subtitle_text) == 0) {
        return need_parent_commit;
    }

    int phys_w = (int)lround((double)box_w * wp->scale);
    int phys_h = (int)lround((double)box_h * wp->scale);
    if (phys_w < 1) phys_w = 1;
    if (phys_h < 1) phys_h = 1;

    CkVideoShmSlot *slot = !wp->sub_slots[0].busy ? &wp->sub_slots[0]
                         : (!wp->sub_slots[1].busy ? &wp->sub_slots[1]
                         : (!wp->sub_slots[2].busy ? &wp->sub_slots[2] : &wp->sub_slots[0]));
    if (!ensure_shm_slot_locked(wp, slot, phys_w, phys_h, WL_SHM_FORMAT_ARGB8888)) {
        return need_parent_commit;
    }

    memset(slot->map_ptr, 0, slot->map_size);
    cairo_surface_t *cs = cairo_image_surface_create_for_data(
        slot->map_ptr, CAIRO_FORMAT_ARGB32, phys_w, phys_h, (int)slot->stride);
    cairo_t *cr = cairo_create(cs);
    cairo_scale(cr, (double)phys_w / (double)box_w, (double)phys_h / (double)box_h);
    paint_subtitle_pill_cairo(cr, box_w, box_h - 6, 3.0, subtitle_text);

    cairo_destroy(cr);
    cairo_surface_flush(cs);
    cairo_surface_destroy(cs);

    slot->busy = True;
    wl_surface_attach(wp->sub_surf, slot->wl_buf, 0, 0);
    wl_surface_damage_buffer(wp->sub_surf, 0, 0, phys_w, phys_h);
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp->sub_vp) {
        wp_viewport_set_destination(wp->sub_vp, box_w, box_h);
    } else
#endif
    {
        int iscale = (int)lround(wp->scale);
        if (iscale < 1) iscale = 1;
        wl_surface_set_buffer_scale(wp->sub_surf, iscale);
    }
    wl_surface_commit(wp->sub_surf);

    snprintf(wp->last_sub_text, sizeof(wp->last_sub_text), "%s", subtitle_text);
    wp->last_sub_w = box_w;
    wp->last_sub_h = box_h;
    wp->sub_mapped = True;
    return need_parent_commit;
}

static void detach_wayland_surfaces(CkVideoWaylandPresenter *wp)
{
    if (!wp) return;
    Display *dpy = wp->dpy;
    if (dpy && (wp->attached || wp->vid_surf || wp->sub_surf)) {
        XmWaylandLock(dpy);
        for (int i = 0; i < CK_VIDEO_TRANSIENT_BUFS; ++i) {
            if (wp->transient_bufs[i].in_use && wp->transient_bufs[i].wl_buf) {
                wl_buffer_destroy(wp->transient_bufs[i].wl_buf);
                wp->transient_bufs[i].wl_buf = NULL;
                wp->transient_bufs[i].in_use = False;
            }
        }
        for (int i = 0; i < CK_VIDEO_SHM_SLOTS; ++i) {
            destroy_shm_slot(&wp->vid_slots[i]);
            destroy_shm_slot(&wp->sub_slots[i]);
        }

        if (wp->sub_surf) {
            XmWaylandReleaseSurfaceExtensions(dpy, wp->sub_surf);
        }
        if (wp->vid_surf) {
            XmWaylandReleaseSurfaceExtensions(dpy, wp->vid_surf);
        }
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
        if (wp->sub_vp) {
            wp_viewport_destroy(wp->sub_vp);
            wp->sub_vp = NULL;
        }
        if (wp->vid_vp) {
            wp_viewport_destroy(wp->vid_vp);
            wp->vid_vp = NULL;
        }
#endif
        if (wp->sub_subsurf) {
            wl_subsurface_destroy(wp->sub_subsurf);
            wp->sub_subsurf = NULL;
        }
        if (wp->sub_surf) {
            wl_surface_destroy(wp->sub_surf);
            wp->sub_surf = NULL;
        }
        if (wp->vid_subsurf) {
            wl_subsurface_destroy(wp->vid_subsurf);
            wp->vid_subsurf = NULL;
        }
        if (wp->vid_surf) {
            wl_surface_destroy(wp->vid_surf);
            wp->vid_surf = NULL;
        }
        if (wp->wl_dpy) {
            wl_display_flush(wp->wl_dpy);
        }
        XmWaylandUnlock(dpy);
    }

    wp->attached = False;
    wp->mapped = False;
    wp->sub_mapped = False;
    wp->hdr_active_on_surf = False;
    wp->widget = NULL;
    wp->dpy = NULL;
    wp->parent_surf = NULL;
}

static Boolean ensure_attached(CkVideoWaylandPresenter *wp, Widget canvas)
{
    if (!wp || !canvas || !XtIsRealized(canvas)) return False;
    Display *dpy = XtDisplay(canvas);
    if (!dpy || !XmWaylandIsActive(dpy)) return False;

    struct wl_surface *top_surf = NULL;
    int cx = 0, cy = 0, cw = 1, ch = 1;
    double scale = 1.0;
    if (!XmWaylandGetWidgetSurface(canvas, &top_surf, &cx, &cy, &cw, &ch, &scale) || !top_surf) {
        return False;
    }
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;
    if (!(scale > 0.25) || !isfinite(scale)) scale = 1.0;
    double ui_scale = 1.0;
    if (XmGetWidgetScale(canvas, &ui_scale) && ui_scale > scale && isfinite(ui_scale)) {
        scale = ui_scale;
    }

    if (wp->attached && wp->widget == canvas && wp->parent_surf == top_surf) {
        wp->canvas_x = cx;
        wp->canvas_y = cy;
        wp->canvas_w = cw;
        wp->canvas_h = ch;
        wp->scale = scale;
        return True;
    }

    detach_wayland_surfaces(wp);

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

    /* Empty input region so pointer clicks, scroll wheel, and keyboard stay on Motif video_canvas */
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
    wl_subsurface_set_position(sub, cx, cy);

    struct wp_viewport *vp = NULL;
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp_vp) {
        vp = wp_viewporter_get_viewport(wp_vp, child);
    }
#endif
    wl_display_flush(wl_dpy);
    XmWaylandUnlock(dpy);

    wp->widget = canvas;
    wp->dpy = dpy;
    wp->wl_dpy = wl_dpy;
    wp->wl_comp = wl_comp;
    wp->wl_subcomp = wl_subcomp;
    wp->wl_shm = wl_shm;
    wp->wp_vp = wp_vp;
    wp->parent_surf = top_surf;
    wp->vid_surf = child;
    wp->vid_subsurf = sub;
    wp->vid_vp = vp;
    wp->canvas_x = cx;
    wp->canvas_y = cy;
    wp->canvas_w = cw;
    wp->canvas_h = ch;
    wp->vid_rel_x = cx;
    wp->vid_rel_y = cy;
    wp->scale = scale;
    wp->attached = True;
    return True;
}

CkVideoWaylandPresenter *ck_video_wayland_create(void)
{
    CkVideoWaylandPresenter *wp = (CkVideoWaylandPresenter *)calloc(1, sizeof(*wp));
    if (!wp) return NULL;
    wp->presenter_kind = CK_VIDEO_PRESENTER_X11;
    wp->scale = 1.0;
    return wp;
}

void ck_video_wayland_destroy(CkVideoWaylandPresenter *wp)
{
    if (!wp) return;
    detach_wayland_surfaces(wp);
    free(wp);
}

Boolean ck_video_wayland_is_active(Display *dpy)
{
    return dpy ? XmWaylandIsActive(dpy) : False;
}

void ck_video_wayland_unmap(CkVideoWaylandPresenter *wp)
{
    if (!wp || !wp->dpy || !wp->attached) return;
    XmWaylandLock(wp->dpy);
    if (wp->sub_mapped && wp->sub_surf) {
        wl_surface_attach(wp->sub_surf, NULL, 0, 0);
        wl_surface_commit(wp->sub_surf);
        wp->sub_mapped = False;
        wp->last_sub_text[0] = '\0';
    }
    if (wp->mapped && wp->vid_surf) {
        if (wp->hdr_active_on_surf) {
            XmWaylandSetSurfaceHdrMetadata(wp->dpy, wp->vid_surf, NULL);
            wp->hdr_active_on_surf = False;
        }
        wl_surface_attach(wp->vid_surf, NULL, 0, 0);
        wl_surface_commit(wp->vid_surf);
        wp->mapped = False;
    }
    if (wp->wl_dpy) {
        wl_display_flush(wp->wl_dpy);
    }
    XmWaylandUnlock(wp->dpy);
}

Boolean ck_video_wayland_present_dmabuf(CkVideoWaylandPresenter *wp,
                                        Widget canvas,
                                        const CkVideoRect *dst_rect,
                                        const CkVideoDmabufFrame *dmabuf,
                                        const char *subtitle_text)
{
    if (!wp || !canvas || !dst_rect || !dmabuf) return False;
    if (dst_rect->w < 1 || dst_rect->h < 1 ||
        dmabuf->width < 1 || dmabuf->height < 1 ||
        dmabuf->plane_count < 1 || dmabuf->plane_count > CK_VIDEO_MAX_DMABUF_PLANES) {
        return False;
    }

    const char *dis_env = getenv("CK_VIDEO_DISABLE_DMABUF");
    if (dis_env && strcmp(dis_env, "1") == 0) return False;

    if (!ensure_attached(wp, canvas)) return False;
    Display *dpy = wp->dpy;

    uint64_t mod0 = dmabuf->planes[0].modifier;
    Boolean fmt_ok = (mod0 == DRM_FORMAT_MOD_INVALID)
        ? XmWaylandHasDmabufFormat(dpy, dmabuf->drm_format, DRM_FORMAT_MOD_INVALID)
        : XmWaylandHasDmabufFormat(dpy, dmabuf->drm_format, mod0);
    if (!fmt_ok) {
        return False;
    }

    XmWaylandDmabufPlane xm_planes[CK_VIDEO_MAX_DMABUF_PLANES];
    for (int i = 0; i < dmabuf->plane_count; ++i) {
        if (dmabuf->planes[i].fd < 0 || dmabuf->planes[i].modifier != mod0) return False;
        xm_planes[i].fd = dmabuf->planes[i].fd;
        xm_planes[i].offset = dmabuf->planes[i].offset;
        xm_planes[i].stride = dmabuf->planes[i].stride;
        xm_planes[i].modifier = dmabuf->planes[i].modifier;
    }

    XmWaylandLock(dpy);
    struct wl_buffer *wl_buf = NULL;
    if (!XmWaylandImportDmabuf(dpy, xm_planes, dmabuf->plane_count,
                               dmabuf->width, dmabuf->height,
                               dmabuf->drm_format, 0, &wl_buf) || !wl_buf) {
        XmWaylandUnlock(dpy);
        return False;
    }

    register_transient_buf_locked(wp, wl_buf);

    int target_x = wp->canvas_x + dst_rect->x;
    int target_y = wp->canvas_y + dst_rect->y;
    Boolean pos_changed = (!wp->mapped || target_x != wp->vid_rel_x || target_y != wp->vid_rel_y);
    if (pos_changed) {
        wl_subsurface_set_position(wp->vid_subsurf, target_x, target_y);
        wp->vid_rel_x = target_x;
        wp->vid_rel_y = target_y;
    }

    Boolean sub_changed = update_subtitle_subsurface_locked(wp, dst_rect, subtitle_text);
    apply_hdr_metadata_locked(wp, &dmabuf->hdr);
    (void)XmWaylandSetSurfaceFifo(dpy, wp->vid_surf, True, True);

    wl_surface_attach(wp->vid_surf, wl_buf, 0, 0);
    wl_surface_damage_buffer(wp->vid_surf, 0, 0, dmabuf->width, dmabuf->height);
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp->vid_vp) {
        wp_viewport_set_destination(wp->vid_vp, dst_rect->w, dst_rect->h);
    }
#endif
    wl_surface_commit(wp->vid_surf);
    if ((pos_changed || sub_changed || wp->dmabuf_frames < 4) && wp->parent_surf) {
        if (wp->sub_mapped && wp->sub_subsurf) {
            wl_subsurface_place_above(wp->sub_subsurf, wp->vid_surf);
        }
        wl_surface_commit(wp->parent_surf);
    }
    wp->mapped = True;
    wp->vid_dst_w = dst_rect->w;
    wp->vid_dst_h = dst_rect->h;

    wl_display_flush(wp->wl_dpy);
    XmWaylandUnlock(dpy);

    wp->presenter_kind = CK_VIDEO_PRESENTER_WAYLAND_DMABUF;
    wp->dmabuf_frames++;
    return True;
}

Boolean ck_video_wayland_present_engine(CkVideoWaylandPresenter *wp,
                                        Widget canvas,
                                        CkVideoEngine *engine,
                                        const CkVideoRect *dst_rect,
                                        const char *subtitle_text)
{
    if (!wp || !canvas || !engine || !dst_rect || dst_rect->w < 1 || dst_rect->h < 1) {
        return False;
    }
    Display *dpy = XtDisplay(canvas);
    if (!dpy || !XmWaylandIsActive(dpy)) {
        wp->presenter_kind = CK_VIDEO_PRESENTER_X11;
        return False;
    }

    /* 1. Try true zero-copy AV_PIX_FMT_DRM_PRIME -> DMA-BUF import first */
    CkVideoDmabufFrame dmabuf;
    if (ck_video_engine_export_dmabuf(engine, &dmabuf)) {
        Boolean ok = ck_video_wayland_present_dmabuf(wp, canvas, dst_rect, &dmabuf, subtitle_text);
        ck_video_dmabuf_frame_release(&dmabuf);
        if (ok) return True;
    }

    /* 2. Native-DPI 1:1 physical-pixel wl_shm subsurface fallback + HDR10 + wp_fifo_v1 */
    if (!ensure_attached(wp, canvas)) {
        wp->presenter_kind = CK_VIDEO_PRESENTER_X11;
        return False;
    }

    int phys_w = (int)lround((double)dst_rect->w * wp->scale);
    int phys_h = (int)lround((double)dst_rect->h * wp->scale);
    if (phys_w < 1) phys_w = 1;
    if (phys_h < 1) phys_h = 1;

    CkVideoHdrMetadata hdr;
    Boolean have_hdr = ck_video_engine_get_hdr_metadata(engine, &hdr) ? True : False;

    XmWaylandLock(dpy);
    CkVideoShmSlot *slot = !wp->vid_slots[0].busy ? &wp->vid_slots[0]
                         : (!wp->vid_slots[1].busy ? &wp->vid_slots[1]
                         : (!wp->vid_slots[2].busy ? &wp->vid_slots[2] : &wp->vid_slots[0]));
    if (!ensure_shm_slot_locked(wp, slot, phys_w, phys_h, WL_SHM_FORMAT_XRGB8888)) {
        XmWaylandUnlock(dpy);
        return False;
    }
    XmWaylandUnlock(dpy);

    if (!ck_video_engine_render_bgra(engine, slot->map_ptr, (int)slot->stride,
                                     phys_w, phys_h, false)) {
        return False;
    }

    if (subtitle_text && subtitle_text[0] && dst_rect->h >= 48) {
        cairo_surface_t *cs = cairo_image_surface_create_for_data(
            slot->map_ptr, CAIRO_FORMAT_RGB24, phys_w, phys_h, (int)slot->stride);
        cairo_t *cr = cairo_create(cs);
        cairo_scale(cr, (double)phys_w / (double)dst_rect->w,
                    (double)phys_h / (double)dst_rect->h);
        paint_subtitle_pill_cairo(cr, dst_rect->w, 32, (double)dst_rect->h - 46.0, subtitle_text);
        cairo_destroy(cr);
        cairo_surface_flush(cs);
        cairo_surface_destroy(cs);
    }

    XmWaylandLock(dpy);
    int target_x = wp->canvas_x + dst_rect->x;
    int target_y = wp->canvas_y + dst_rect->y;
    Boolean pos_changed = (!wp->mapped || target_x != wp->vid_rel_x || target_y != wp->vid_rel_y);
    if (pos_changed) {
        wl_subsurface_set_position(wp->vid_subsurf, target_x, target_y);
        wp->vid_rel_x = target_x;
        wp->vid_rel_y = target_y;
    }

    Boolean sub_changed = update_subtitle_subsurface_locked(wp, dst_rect, NULL);
    apply_hdr_metadata_locked(wp, have_hdr ? &hdr : NULL);
    (void)XmWaylandSetSurfaceFifo(dpy, wp->vid_surf, True, True);

    slot->busy = True;
    wl_surface_attach(wp->vid_surf, slot->wl_buf, 0, 0);
    wl_surface_damage_buffer(wp->vid_surf, 0, 0, phys_w, phys_h);
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp->vid_vp) {
        wp_viewport_set_destination(wp->vid_vp, dst_rect->w, dst_rect->h);
    } else
#endif
    {
        int iscale = (int)lround(wp->scale);
        if (iscale < 1) iscale = 1;
        wl_surface_set_buffer_scale(wp->vid_surf, iscale);
    }
    wl_surface_commit(wp->vid_surf);
    if ((pos_changed || sub_changed || wp->shm_frames < 4) && wp->parent_surf) {
        wl_surface_commit(wp->parent_surf);
    }
    wp->mapped = True;
    wp->vid_dst_w = dst_rect->w;
    wp->vid_dst_h = dst_rect->h;

    wl_display_flush(wp->wl_dpy);
    XmWaylandUnlock(dpy);

    wp->presenter_kind = CK_VIDEO_PRESENTER_WAYLAND_SHM;
    wp->shm_frames++;
    return True;
}

CkVideoPresenterKind ck_video_wayland_presenter_kind(const CkVideoWaylandPresenter *wp)
{
    return wp ? wp->presenter_kind : CK_VIDEO_PRESENTER_X11;
}

uint64_t ck_video_wayland_dmabuf_frames(const CkVideoWaylandPresenter *wp)
{
    return wp ? wp->dmabuf_frames : 0;
}

uint64_t ck_video_wayland_shm_frames(const CkVideoWaylandPresenter *wp)
{
    return wp ? wp->shm_frames : 0;
}

uint64_t ck_video_wayland_hdr_frames(const CkVideoWaylandPresenter *wp)
{
    return wp ? wp->hdr_frames : 0;
}

double ck_video_wayland_scale(const CkVideoWaylandPresenter *wp)
{
    return wp ? wp->scale : 1.0;
}

#else /* !CK_VIDEO_ENABLE_WAYLAND */

struct CkVideoWaylandPresenter {
    int unused;
};

CkVideoWaylandPresenter *ck_video_wayland_create(void)
{
    return (CkVideoWaylandPresenter *)calloc(1, sizeof(CkVideoWaylandPresenter));
}

void ck_video_wayland_destroy(CkVideoWaylandPresenter *wp)
{
    free(wp);
}

Boolean ck_video_wayland_is_active(Display *dpy)
{
    (void)dpy;
    return False;
}

void ck_video_wayland_unmap(CkVideoWaylandPresenter *wp)
{
    (void)wp;
}

Boolean ck_video_wayland_present_dmabuf(CkVideoWaylandPresenter *wp,
                                        Widget canvas,
                                        const CkVideoRect *dst_rect,
                                        const CkVideoDmabufFrame *dmabuf,
                                        const char *subtitle_text)
{
    (void)wp; (void)canvas; (void)dst_rect; (void)dmabuf; (void)subtitle_text;
    return False;
}

Boolean ck_video_wayland_present_engine(CkVideoWaylandPresenter *wp,
                                        Widget canvas,
                                        CkVideoEngine *engine,
                                        const CkVideoRect *dst_rect,
                                        const char *subtitle_text)
{
    (void)wp; (void)canvas; (void)engine; (void)dst_rect; (void)subtitle_text;
    return False;
}

CkVideoPresenterKind ck_video_wayland_presenter_kind(const CkVideoWaylandPresenter *wp)
{
    (void)wp;
    return CK_VIDEO_PRESENTER_X11;
}

uint64_t ck_video_wayland_dmabuf_frames(const CkVideoWaylandPresenter *wp)
{
    (void)wp;
    return 0;
}

uint64_t ck_video_wayland_shm_frames(const CkVideoWaylandPresenter *wp)
{
    (void)wp;
    return 0;
}

uint64_t ck_video_wayland_hdr_frames(const CkVideoWaylandPresenter *wp)
{
    (void)wp;
    return 0;
}

double ck_video_wayland_scale(const CkVideoWaylandPresenter *wp)
{
    (void)wp;
    return 1.0;
}

#endif /* CK_VIDEO_ENABLE_WAYLAND */
