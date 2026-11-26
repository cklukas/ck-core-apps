#include "wayland_surface.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef CK_HAVE_WAYLAND_SUBSURFACE
#include <Xm/Display.h>
#include <Xm/Wayland.h>
#include <wayland-client.h>
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
#include "viewporter-client-protocol.h"
#endif
#ifdef CK_HAVE_WAYLAND_DMABUF
#include "linux-dmabuf-v1-client-protocol.h"
#endif
#include <errno.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

WaylandBrowserSurface::WaylandBrowserSurface() = default;

WaylandBrowserSurface::~WaylandBrowserSurface()
{
    destroy();
}

bool WaylandBrowserSurface::is_display_wayland(Display *display)
{
#ifdef CK_HAVE_WAYLAND_SUBSURFACE
    if (!display) return false;
    return XmWaylandIsActive(display) == True;
#else
    (void)display;
    return false;
#endif
}

bool WaylandBrowserSurface::supports_dmabuf_format(uint32_t drm_format, uint64_t modifier) const
{
#ifdef CK_HAVE_WAYLAND_SUBSURFACE
    if (!attached_ || !x_display_ || !dmabuf_ || drm_format == 0) return false;
    return XmWaylandHasDmabufFormat(x_display_, drm_format, modifier) == True;
#else
    (void)drm_format;
    (void)modifier;
    return false;
#endif
}

#ifdef CK_HAVE_WAYLAND_SUBSURFACE

namespace {

int create_shm_fd(size_t size)
{
    int fd = -1;
#if defined(__linux__)
    fd = memfd_create("ck-browser-osr", MFD_CLOEXEC);
#endif
    if (fd < 0) {
        char name[64];
        static unsigned long counter = 0;
        std::snprintf(name, sizeof(name), "/ck-browser-osr-%ld-%lu",
                      static_cast<long>(getpid()), ++counter);
        fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            shm_unlink(name);
            int flags = fcntl(fd, F_GETFD);
            if (flags >= 0) {
                fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
            }
        }
    }
    if (fd < 0) return -1;
    int rc;
    do {
        rc = ftruncate(fd, static_cast<off_t>(size));
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

}  // namespace

void WaylandBrowserSurface::handle_buffer_release(void *data, struct wl_buffer *wl_buffer)
{
    (void)wl_buffer;
    auto *slot = static_cast<ShmSlot *>(data);
    if (slot) {
        slot->busy = false;
    }
}

void WaylandBrowserSurface::handle_dmabuf_release(void *data, struct wl_buffer *wl_buffer)
{
    auto *live = static_cast<LiveDmabuf *>(data);
    if (live && live->owner) {
        auto &vec = live->owner->live_dmabuf_buffers_;
        auto it = std::find(vec.begin(), vec.end(), live);
        if (it != vec.end()) {
            vec.erase(it);
        }
    }
    if (wl_buffer) {
        wl_buffer_destroy(wl_buffer);
    }
    delete live;
}

void WaylandBrowserSurface::probe_dmabuf_locked()
{
    const char *disable_env = std::getenv("CK_BROWSER_DISABLE_DMABUF");
    if (disable_env && std::strcmp(disable_env, "1") == 0) {
        dmabuf_ = nullptr;
        dmabuf_version_ = 0;
        dmabuf_owned_ = false;
        return;
    }
    const char *fifo_env = std::getenv("CK_BROWSER_DISABLE_FIFO");
    use_fifo_ = !(fifo_env && std::strcmp(fifo_env, "1") == 0);

    if (dmabuf_) return;
    if (x_display_) {
        struct zwp_linux_dmabuf_v1 *xm_dmabuf = nullptr;
        unsigned int xm_ver = 0;
        if (XmWaylandGetDmabuf(x_display_, &xm_dmabuf, &xm_ver) && xm_dmabuf) {
            dmabuf_ = xm_dmabuf;
            dmabuf_version_ = xm_ver;
            dmabuf_owned_ = false;
            return;
        }
    }
}

bool WaylandBrowserSurface::ensure_popup_surface_locked()
{
    if (popup_wl_surf_ && popup_wl_subsurf_) return true;
    if (!wl_compositor_ || !wl_subcompositor_ || !parent_surf_ || !wl_surf_) return false;

    struct wl_surface *ps = wl_compositor_create_surface(wl_compositor_);
    if (!ps) return false;
    struct wl_region *empty = wl_compositor_create_region(wl_compositor_);
    if (empty) {
        wl_surface_set_input_region(ps, empty);
        wl_region_destroy(empty);
    }
    struct wl_subsurface *sub = wl_subcompositor_get_subsurface(wl_subcompositor_, ps, parent_surf_);
    if (!sub) {
        wl_surface_destroy(ps);
        return false;
    }
    wl_subsurface_set_desync(sub);
    wl_subsurface_place_above(sub, wl_surf_);
    wl_subsurface_set_position(
        sub,
        pos_x_ + static_cast<int>(std::lround(popup_rect_.x * widget_to_dip_scale_)),
        pos_y_ + static_cast<int>(std::lround(popup_rect_.y * widget_to_dip_scale_)));
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp_viewporter_) {
        popup_wp_viewport_ = wp_viewporter_get_viewport(wp_viewporter_, ps);
    }
#endif
    popup_wl_surf_ = ps;
    popup_wl_subsurf_ = sub;
    return true;
}

void WaylandBrowserSurface::hide_popup_surface_locked()
{
    if (!popup_wl_surf_) return;
    wl_surface_attach(popup_wl_surf_, nullptr, 0, 0);
    wl_surface_commit(popup_wl_surf_);
}

void WaylandBrowserSurface::destroy_popup_surface_locked()
{
    if (x_display_ && popup_wl_surf_) {
        XmWaylandReleaseSurfaceExtensions(x_display_, popup_wl_surf_);
    }
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (popup_wp_viewport_) {
        wp_viewport_destroy(popup_wp_viewport_);
        popup_wp_viewport_ = nullptr;
    }
#endif
    if (popup_wl_subsurf_) {
        wl_subsurface_destroy(popup_wl_subsurf_);
        popup_wl_subsurf_ = nullptr;
    }
    if (popup_wl_surf_) {
        wl_surface_destroy(popup_wl_surf_);
        popup_wl_surf_ = nullptr;
    }
}

void WaylandBrowserSurface::destroy_all_dmabuf_buffers_locked()
{
    for (LiveDmabuf *live : live_dmabuf_buffers_) {
        if (!live) continue;
        live->owner = nullptr;
        if (live->buffer) {
            wl_buffer_destroy(live->buffer);
            live->buffer = nullptr;
        }
        delete live;
    }
    live_dmabuf_buffers_.clear();
}

bool WaylandBrowserSurface::attach(Widget widget)
{
    if (!widget || !XtIsRealized(widget)) return false;
    Display *dpy = XtDisplay(widget);
    if (!dpy || !XmWaylandIsActive(dpy)) return false;

    if (attached_ && widget_ == widget) {
        update_geometry();
        return true;
    }
    destroy();

    struct wl_display *wl_dpy = nullptr;
    struct wl_compositor *wl_comp = nullptr;
    struct wl_subcompositor *wl_subcomp = nullptr;
    struct wl_shm *wl_shm = nullptr;
    struct wp_viewporter *wp_vp = nullptr;

    if (!XmWaylandGetDisplayHandles(dpy, &wl_dpy, &wl_comp, &wl_subcomp, &wl_shm, &wp_vp)) {
        fprintf(stderr, "[ck-browser] XmWaylandGetDisplayHandles failed\n");
        return false;
    }
    if (!wl_dpy || !wl_comp || !wl_subcomp || !wl_shm) {
        fprintf(stderr, "[ck-browser] missing required Wayland globals for subsurface\n");
        return false;
    }

    struct wl_surface *top_surf = nullptr;
    int x = 0, y = 0, w = 1, h = 1;
    double scale = 1.0;
    if (!XmWaylandGetWidgetSurface(widget, &top_surf, &x, &y, &w, &h, &scale) || !top_surf) {
        return false;
    }

    XmWaylandLock(dpy);
    struct wl_surface *child_surf = wl_compositor_create_surface(wl_comp);
    if (!child_surf) {
        XmWaylandUnlock(dpy);
        return false;
    }

    /* Empty input region so Motif retains pointer/wheel/keyboard/popup/IME routing. */
    struct wl_region *empty_region = wl_compositor_create_region(wl_comp);
    if (empty_region) {
        wl_surface_set_input_region(child_surf, empty_region);
        wl_region_destroy(empty_region);
    }

    struct wl_subsurface *subsurf = wl_subcompositor_get_subsurface(wl_subcomp, child_surf, top_surf);
    if (!subsurf) {
        wl_surface_destroy(child_surf);
        XmWaylandUnlock(dpy);
        return false;
    }

    wl_subsurface_set_desync(subsurf);
    wl_subsurface_place_above(subsurf, top_surf);
    wl_subsurface_set_position(subsurf, x, y);

    struct wp_viewport *vp = nullptr;
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp_vp) {
        vp = wp_viewporter_get_viewport(wp_vp, child_surf);
    }
#endif
    x_display_ = dpy;
    wl_dpy_ = wl_dpy;
    probe_dmabuf_locked();
    wl_display_flush(wl_dpy);
    XmWaylandUnlock(dpy);

    double ui_scale = 1.0;
    if (!XmGetWidgetScale(widget, &ui_scale) || !(ui_scale > 0.25) || !std::isfinite(ui_scale)) {
        ui_scale = 1.0;
    }
    double surf_scale = (scale > 0.0 && std::isfinite(scale)) ? scale : 1.0;
    double w2d = (surf_scale > 1.05) ? 1.0 : ui_scale;

    widget_ = widget;
    wl_compositor_ = wl_comp;
    wl_subcompositor_ = wl_subcomp;
    wl_shm_ = wl_shm;
    wp_viewporter_ = wp_vp;
    parent_surf_ = top_surf;
    wl_surf_ = child_surf;
    wl_subsurf_ = subsurf;
    wp_viewport_ = vp;
    pos_x_ = x;
    pos_y_ = y;
    surf_w_ = std::max(1, w);
    surf_h_ = std::max(1, h);
    surf_scale_ = surf_scale;
    widget_to_dip_scale_ = w2d;
    scale_ = surf_scale * w2d;
    logical_w_ = std::max(1, static_cast<int>(std::lround(surf_w_ / w2d)));
    logical_h_ = std::max(1, static_cast<int>(std::lround(surf_h_ / w2d)));
    attached_ = true;

    fprintf(stderr,
            "[ck-browser] attached native Wayland subsurface pos=(%d,%d) surf=%dx%d dip=%dx%d scale=%.2f viewporter=%d dmabuf=v%u\n",
            pos_x_, pos_y_, surf_w_, surf_h_, logical_w_, logical_h_, scale_, wp_viewport_ ? 1 : 0, dmabuf_version_);
    return true;
}

void WaylandBrowserSurface::destroy_slot(ShmSlot &slot)
{
    if (slot.buffer) {
        wl_buffer_destroy(slot.buffer);
        slot.buffer = nullptr;
    }
    if (slot.data && slot.size > 0) {
        munmap(slot.data, slot.size);
    }
    slot.data = nullptr;
    slot.size = 0;
    slot.width = 0;
    slot.height = 0;
    slot.busy = false;
}

bool WaylandBrowserSurface::ensure_slot(ShmSlot &slot, int width, int height)
{
    if (width <= 0 || height <= 0 || !wl_shm_) return false;
    if (slot.buffer && slot.width == width && slot.height == height) {
        return true;
    }
    destroy_slot(slot);

    const size_t stride = static_cast<size_t>(width) * 4u;
    const size_t size = stride * static_cast<size_t>(height);
    int fd = create_shm_fd(size);
    if (fd < 0) return false;

    void *mem = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return false;
    }

    struct wl_shm_pool *pool = wl_shm_create_pool(wl_shm_, fd, static_cast<int32_t>(size));
    close(fd);
    if (!pool) {
        munmap(mem, size);
        return false;
    }

    struct wl_buffer *buf = wl_shm_pool_create_buffer(
        pool, 0, width, height, static_cast<int32_t>(stride), WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    if (!buf) {
        munmap(mem, size);
        return false;
    }

    slot.buffer = buf;
    slot.data = static_cast<uint8_t *>(mem);
    slot.size = size;
    slot.width = width;
    slot.height = height;
    slot.busy = false;
    static const struct wl_buffer_listener kBufferListener = {
        WaylandBrowserSurface::handle_buffer_release
    };
    wl_buffer_add_listener(slot.buffer, &kBufferListener, &slot);
    return true;
}

void WaylandBrowserSurface::destroy()
{
    if (!attached_ && !wl_surf_) return;
    Display *dpy = x_display_;
    if (dpy) XmWaylandLock(dpy);
    destroy_all_dmabuf_buffers_locked();
    destroy_popup_surface_locked();
    destroy_slot(slots_[0]);
    destroy_slot(slots_[1]);
#ifdef CK_HAVE_WAYLAND_DMABUF
    if (dmabuf_ && dmabuf_owned_) {
        zwp_linux_dmabuf_v1_destroy(dmabuf_);
    }
#endif
    dmabuf_ = nullptr;
    dmabuf_version_ = 0;
    dmabuf_owned_ = false;
    if (dpy && wl_surf_) {
        XmWaylandReleaseSurfaceExtensions(dpy, wl_surf_);
    }
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp_viewport_) {
        wp_viewport_destroy(wp_viewport_);
        wp_viewport_ = nullptr;
    }
#endif
    if (wl_subsurf_) {
        wl_subsurface_destroy(wl_subsurf_);
        wl_subsurf_ = nullptr;
    }
    if (wl_surf_) {
        wl_surface_destroy(wl_surf_);
        wl_surf_ = nullptr;
    }
    if (wl_dpy_) {
        wl_display_flush(wl_dpy_);
    }
    if (dpy) XmWaylandUnlock(dpy);

    widget_ = nullptr;
    x_display_ = nullptr;
    wl_dpy_ = nullptr;
    wl_compositor_ = nullptr;
    wl_subcompositor_ = nullptr;
    wl_shm_ = nullptr;
    wp_viewporter_ = nullptr;
    parent_surf_ = nullptr;
    attached_ = false;
    view_pixels_.clear();
    view_w_ = 0;
    view_h_ = 0;
    popup_pixels_.clear();
    popup_visible_ = false;
}

bool WaylandBrowserSurface::update_geometry()
{
    if (!attached_ || !widget_ || !x_display_ || !XtIsRealized(widget_)) return false;

    struct wl_surface *top_surf = nullptr;
    int x = 0, y = 0, w = 1, h = 1;
    double scale = 1.0;
    if (!XmWaylandGetWidgetSurface(widget_, &top_surf, &x, &y, &w, &h, &scale) || !top_surf) {
        return false;
    }

    w = std::max(1, w);
    h = std::max(1, h);
    if (scale <= 0.0 || !std::isfinite(scale)) scale = 1.0;

    if (top_surf != parent_surf_) {
        /* Top-level surface recreated; re-attach cleanly. */
        Widget saved = widget_;
        attach(saved);
        return true;
    }

    double ui_scale = 1.0;
    if (!XmGetWidgetScale(widget_, &ui_scale) || !(ui_scale > 0.25) || !std::isfinite(ui_scale)) {
        ui_scale = 1.0;
    }
    double surf_scale = scale;
    double w2d = (surf_scale > 1.05) ? 1.0 : ui_scale;
    double eff_scale = surf_scale * w2d;
    int dip_w = std::max(1, static_cast<int>(std::lround(w / w2d)));
    int dip_h = std::max(1, static_cast<int>(std::lround(h / w2d)));

    bool pos_changed = (x != pos_x_ || y != pos_y_);
    bool size_changed = (w != surf_w_ || h != surf_h_ || dip_w != logical_w_ || dip_h != logical_h_);
    bool scale_changed = (std::fabs(eff_scale - scale_) > 0.001 ||
                          std::fabs(surf_scale - surf_scale_) > 0.001 ||
                          std::fabs(w2d - widget_to_dip_scale_) > 0.001);

    pos_x_ = x;
    pos_y_ = y;
    surf_w_ = w;
    surf_h_ = h;
    logical_w_ = dip_w;
    logical_h_ = dip_h;
    surf_scale_ = surf_scale;
    widget_to_dip_scale_ = w2d;
    scale_ = eff_scale;

    if (pos_changed || size_changed || scale_changed) {
        XmWaylandLock(x_display_);
        if (wl_subsurf_) {
            wl_subsurface_set_position(wl_subsurf_, pos_x_, pos_y_);
        }
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
        if (wp_viewport_ && visible_ && view_w_ > 0 && view_h_ > 0) {
            wp_viewport_set_destination(wp_viewport_, surf_w_, surf_h_);
        }
#endif
        if (wl_surf_) {
            wl_surface_commit(wl_surf_);
        }
        if (wl_dpy_) {
            wl_display_flush(wl_dpy_);
        }
        XmWaylandUnlock(x_display_);
    }

    return size_changed || scale_changed;
}

void WaylandBrowserSurface::set_visible(bool visible)
{
    if (visible_ == visible) return;
    visible_ = visible;
    if (!attached_ || !x_display_ || !wl_surf_) return;

    if (!visible_) {
        XmWaylandLock(x_display_);
        hide_popup_surface_locked();
        wl_surface_attach(wl_surf_, nullptr, 0, 0);
        wl_surface_commit(wl_surf_);
        if (wl_dpy_) wl_display_flush(wl_dpy_);
        XmWaylandUnlock(x_display_);
    } else {
        update_geometry();
        commit_current_frame();
    }
}

void WaylandBrowserSurface::set_popup_visible(bool show)
{
    if (popup_visible_ == show) return;
    popup_visible_ = show;
    if (!show) {
        popup_pixels_.clear();
        popup_w_ = 0;
        popup_h_ = 0;
        if (attached_ && x_display_ && popup_wl_surf_) {
            XmWaylandLock(x_display_);
            hide_popup_surface_locked();
            if (wl_dpy_) wl_display_flush(wl_dpy_);
            XmWaylandUnlock(x_display_);
        }
        commit_current_frame();
    }
}

void WaylandBrowserSurface::set_popup_rect(int x, int y, int width, int height)
{
    popup_rect_.x = x;
    popup_rect_.y = y;
    popup_rect_.width = width;
    popup_rect_.height = height;
}

void WaylandBrowserSurface::present_view(
    const void *buffer,
    int width,
    int height,
    const std::vector<ck_browser_wayland::PixelRect> &dirty_rects)
{
    if (!buffer || width <= 0 || height <= 0) return;

    const size_t total_bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    const auto *src = static_cast<const uint8_t *>(buffer);

    if (view_w_ != width || view_h_ != height || view_pixels_.size() != total_bytes ||
        dirty_rects.empty()) {
        view_w_ = width;
        view_h_ = height;
        view_pixels_.resize(total_bytes);
        std::memcpy(view_pixels_.data(), src, total_bytes);
    } else {
        for (const auto &r : dirty_rects) {
            ck_browser_wayland::blit_bgra_rect(
                view_pixels_.data(), view_w_, view_h_, r.x, r.y,
                src, width, height, r);
        }
    }

    if (attached_ && visible_) {
        commit_current_frame();
    }
}

void WaylandBrowserSurface::present_popup(const void *buffer, int width, int height)
{
    if (!buffer || width <= 0 || height <= 0) return;
    const size_t total_bytes = static_cast<size_t>(width) * static_cast<size_t>(height) * 4u;
    popup_w_ = width;
    popup_h_ = height;
    popup_pixels_.resize(total_bytes);
    std::memcpy(popup_pixels_.data(), buffer, total_bytes);
    popup_visible_ = true;

    if (attached_ && visible_) {
        commit_current_frame();
    }
}

void WaylandBrowserSurface::commit_current_frame()
{
    if (!attached_ || !visible_ || !x_display_ || !wl_surf_ ||
        view_w_ <= 0 || view_h_ <= 0 || view_pixels_.empty()) {
        return;
    }

    XmWaylandLock(x_display_);
    ShmSlot &slot = !slots_[0].busy ? slots_[0] : (!slots_[1].busy ? slots_[1] : slots_[0]);
    if (!ensure_slot(slot, view_w_, view_h_)) {
        XmWaylandUnlock(x_display_);
        return;
    }

    std::memcpy(slot.data, view_pixels_.data(), view_pixels_.size());

    if (popup_visible_ && popup_w_ > 0 && popup_h_ > 0 && !popup_pixels_.empty()) {
        int px = ck_browser_wayland::physical_dimension(popup_rect_.x, scale_);
        int py = ck_browser_wayland::physical_dimension(popup_rect_.y, scale_);
        if (popup_rect_.x == 0) px = 0;
        if (popup_rect_.y == 0) py = 0;
        ck_browser_wayland::blit_bgra_rect(
            slot.data, view_w_, view_h_, px, py,
            popup_pixels_.data(), popup_w_, popup_h_,
            {0, 0, popup_w_, popup_h_});
    }

    slot.busy = true;
    wl_surface_attach(wl_surf_, slot.buffer, 0, 0);
    wl_surface_damage_buffer(wl_surf_, 0, 0, view_w_, view_h_);
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (wp_viewport_) {
        wp_viewport_set_destination(wp_viewport_, surf_w_, surf_h_);
    } else
#endif
    {
        int int_scale = std::max(1, static_cast<int>(std::lround(surf_scale_)));
        wl_surface_set_buffer_scale(wl_surf_, int_scale);
    }
    if (use_fifo_) {
        (void)XmWaylandSetSurfaceFifo(x_display_, wl_surf_, True, True);
    }
    wl_surface_commit(wl_surf_);
    ++shm_frames_presented_;
    if (wl_dpy_) {
        wl_display_flush(wl_dpy_);
    }
    XmWaylandUnlock(x_display_);
}

bool WaylandBrowserSurface::present_dmabuf_on_surface(
    struct wl_surface *surf,
    struct wp_viewport *vp,
    int dst_w,
    int dst_h,
    const ck_browser_wayland::DmabufFrame &frame)
{
    if (!dmabuf_ || !x_display_ || !surf || !wl_dpy_ ||
        !ck_browser_wayland::validate_dmabuf_frame(frame)) {
        return false;
    }

    if (!XmWaylandHasDmabufFormat(x_display_, frame.drm_format, frame.modifier)) {
        return false;
    }

    XmWaylandDmabufPlane xm_planes[ck_browser_wayland::kMaxDmabufPlanes];
    for (int i = 0; i < frame.plane_count; ++i) {
        xm_planes[i].fd = frame.planes[i].fd;
        xm_planes[i].offset = static_cast<uint32_t>(frame.planes[i].offset);
        xm_planes[i].stride = frame.planes[i].stride;
        xm_planes[i].modifier = frame.modifier;
    }

    struct wl_buffer *buf = nullptr;
    if (!XmWaylandImportDmabuf(x_display_,
                               xm_planes,
                               frame.plane_count,
                               frame.width,
                               frame.height,
                               frame.drm_format,
                               0,
                               &buf) || !buf) {
        return false;
    }

    auto *live = new LiveDmabuf();
    live->owner = this;
    live->buffer = buf;
    static const struct wl_buffer_listener kDmabufReleaseListener = {
        WaylandBrowserSurface::handle_dmabuf_release
    };
    wl_buffer_add_listener(buf, &kDmabufReleaseListener, live);
    live_dmabuf_buffers_.push_back(live);

    wl_surface_attach(surf, buf, 0, 0);
    wl_surface_damage_buffer(surf, 0, 0, frame.width, frame.height);
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (vp) {
        if (frame.src_rect.width > 0 && frame.src_rect.height > 0 &&
            (frame.src_rect.x != 0 || frame.src_rect.y != 0 ||
             frame.src_rect.width != frame.width || frame.src_rect.height != frame.height)) {
            wp_viewport_set_source(vp,
                                   wl_fixed_from_int(frame.src_rect.x),
                                   wl_fixed_from_int(frame.src_rect.y),
                                   wl_fixed_from_int(frame.src_rect.width),
                                   wl_fixed_from_int(frame.src_rect.height));
        } else {
            wp_viewport_set_source(vp,
                                   wl_fixed_from_int(-1),
                                   wl_fixed_from_int(-1),
                                   wl_fixed_from_int(-1),
                                   wl_fixed_from_int(-1));
        }
        wp_viewport_set_destination(vp, std::max(1, dst_w), std::max(1, dst_h));
    } else
#endif
    {
        int int_scale = std::max(1, static_cast<int>(std::lround(surf_scale_)));
        wl_surface_set_buffer_scale(surf, int_scale);
    }
    if (use_fifo_ && surf == wl_surf_) {
        (void)XmWaylandSetSurfaceFifo(x_display_, surf, True, True);
    }
    wl_surface_commit(surf);
    ++dmabuf_frames_presented_;
    wl_display_flush(wl_dpy_);
    return true;
}

bool WaylandBrowserSurface::present_dmabuf_view(const ck_browser_wayland::DmabufFrame &frame)
{
    if (!attached_ || !visible_ || !x_display_ || !wl_surf_ || !dmabuf_) {
        return false;
    }
    XmWaylandLock(x_display_);
    bool ok = present_dmabuf_on_surface(wl_surf_, wp_viewport_, surf_w_, surf_h_, frame);
    XmWaylandUnlock(x_display_);
    return ok;
}

bool WaylandBrowserSurface::present_dmabuf_popup(const ck_browser_wayland::DmabufFrame &frame)
{
    if (!attached_ || !visible_ || !x_display_ || !dmabuf_) {
        return false;
    }
    XmWaylandLock(x_display_);
    if (!ensure_popup_surface_locked()) {
        XmWaylandUnlock(x_display_);
        return false;
    }
    wl_subsurface_set_position(
        popup_wl_subsurf_,
        pos_x_ + static_cast<int>(std::lround(popup_rect_.x * widget_to_dip_scale_)),
        pos_y_ + static_cast<int>(std::lround(popup_rect_.y * widget_to_dip_scale_)));
    int dst_w = popup_rect_.width > 0
                    ? std::max(1, static_cast<int>(std::lround(popup_rect_.width * widget_to_dip_scale_)))
                    : frame.width;
    int dst_h = popup_rect_.height > 0
                    ? std::max(1, static_cast<int>(std::lround(popup_rect_.height * widget_to_dip_scale_)))
                    : frame.height;
    bool ok = present_dmabuf_on_surface(popup_wl_surf_, popup_wp_viewport_, dst_w, dst_h, frame);
    XmWaylandUnlock(x_display_);
    return ok;
}

bool WaylandBrowserSurface::present_dmabuf_shm_fallback(
    bool is_popup, const ck_browser_wayland::DmabufFrame &frame)
{
    if (!attached_ || !visible_ || frame.plane_count < 1 || frame.planes[0].fd < 0 ||
        frame.width <= 0 || frame.height <= 0 || frame.planes[0].stride < static_cast<uint32_t>(frame.width) * 4u) {
        return false;
    }
    constexpr uint64_t kModInvalid = 0x00ffffffffffffffULL;
    if (frame.modifier != 0ULL && frame.modifier != kModInvalid) {
        return false;
    }
    const bool is_bgra = (frame.drm_format == ck_browser_wayland::kDrmFormatARGB8888 ||
                          frame.drm_format == 0x34325258u /* XRGB8888 */);
    const bool is_rgba = (frame.drm_format == ck_browser_wayland::kDrmFormatABGR8888 ||
                          frame.drm_format == 0x34324258u /* XBGR8888 */);
    if (!is_bgra && !is_rgba) {
        return false;
    }
    const bool force_opaque = (frame.drm_format == 0x34325258u || frame.drm_format == 0x34324258u);
    const size_t min_bytes = static_cast<size_t>(frame.planes[0].offset) +
                             static_cast<size_t>(frame.height - 1) * static_cast<size_t>(frame.planes[0].stride) +
                             static_cast<size_t>(frame.width) * 4u;
    size_t map_sz = frame.planes[0].size >= min_bytes ? static_cast<size_t>(frame.planes[0].size) : min_bytes;

#if defined(__linux__)
    struct LocalDmaBufSync { uint64_t flags; };
    constexpr unsigned long kSyncIoctl = _IOW('b', 0, LocalDmaBufSync);
    LocalDmaBufSync s0{1ULL /* READ */ | (0ULL << 2) /* START */};
    (void)ioctl(frame.planes[0].fd, kSyncIoctl, &s0);
#endif
    void *mp = mmap(nullptr, map_sz, PROT_READ, MAP_SHARED, frame.planes[0].fd, 0);
    if (mp == MAP_FAILED) {
        return false;
    }
    std::vector<uint8_t> bgra(static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height) * 4u);
    const auto *base = static_cast<const uint8_t *>(mp) + frame.planes[0].offset;
    for (int y = 0; y < frame.height; ++y) {
        const uint8_t *srow = base + static_cast<size_t>(y) * static_cast<size_t>(frame.planes[0].stride);
        uint8_t *drow = bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(frame.width) * 4u;
        if (is_bgra && !force_opaque) {
            std::memcpy(drow, srow, static_cast<size_t>(frame.width) * 4u);
        } else if (is_bgra) {
            for (int x = 0; x < frame.width; ++x) {
                drow[x * 4 + 0] = srow[x * 4 + 0];
                drow[x * 4 + 1] = srow[x * 4 + 1];
                drow[x * 4 + 2] = srow[x * 4 + 2];
                drow[x * 4 + 3] = 0xffu;
            }
        } else {
            for (int x = 0; x < frame.width; ++x) {
                drow[x * 4 + 0] = srow[x * 4 + 2];
                drow[x * 4 + 1] = srow[x * 4 + 1];
                drow[x * 4 + 2] = srow[x * 4 + 0];
                drow[x * 4 + 3] = force_opaque ? 0xffu : srow[x * 4 + 3];
            }
        }
    }
    munmap(mp, map_sz);
#if defined(__linux__)
    LocalDmaBufSync s1{1ULL /* READ */ | (1ULL << 2) /* END */};
    (void)ioctl(frame.planes[0].fd, kSyncIoctl, &s1);
#endif

    if (is_popup) {
        present_popup(bgra.data(), frame.width, frame.height);
    } else {
        present_view(bgra.data(), frame.width, frame.height, {});
    }
    return true;
}

#else /* !CK_HAVE_WAYLAND_SUBSURFACE */

void WaylandBrowserSurface::handle_buffer_release(void *, struct wl_buffer *) {}
void WaylandBrowserSurface::handle_dmabuf_release(void *, struct wl_buffer *) {}
bool WaylandBrowserSurface::attach(Widget) { return false; }
void WaylandBrowserSurface::destroy() { attached_ = false; }
bool WaylandBrowserSurface::update_geometry() { return false; }
void WaylandBrowserSurface::set_visible(bool visible) { visible_ = visible; }
void WaylandBrowserSurface::set_popup_visible(bool show) { popup_visible_ = show; }
void WaylandBrowserSurface::set_popup_rect(int x, int y, int w, int h)
{
    popup_rect_ = {x, y, w, h};
}
void WaylandBrowserSurface::present_view(const void *, int, int,
                                         const std::vector<ck_browser_wayland::PixelRect> &) {}
void WaylandBrowserSurface::present_popup(const void *, int, int) {}
bool WaylandBrowserSurface::present_dmabuf_view(const ck_browser_wayland::DmabufFrame &) { return false; }
bool WaylandBrowserSurface::present_dmabuf_popup(const ck_browser_wayland::DmabufFrame &) { return false; }
bool WaylandBrowserSurface::present_dmabuf_shm_fallback(bool, const ck_browser_wayland::DmabufFrame &) { return false; }
bool WaylandBrowserSurface::ensure_slot(ShmSlot &, int, int) { return false; }
void WaylandBrowserSurface::destroy_slot(ShmSlot &) {}
void WaylandBrowserSurface::commit_current_frame() {}
void WaylandBrowserSurface::probe_dmabuf_locked() {}
bool WaylandBrowserSurface::ensure_popup_surface_locked() { return false; }
void WaylandBrowserSurface::hide_popup_surface_locked() {}
void WaylandBrowserSurface::destroy_popup_surface_locked() {}
void WaylandBrowserSurface::destroy_all_dmabuf_buffers_locked() {}
bool WaylandBrowserSurface::present_dmabuf_on_surface(struct wl_surface *, struct wp_viewport *, int, int,
                                                      const ck_browser_wayland::DmabufFrame &) { return false; }

#endif /* CK_HAVE_WAYLAND_SUBSURFACE */
