#include "wayland_surface.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#ifdef CK_HAVE_WAYLAND_SUBSURFACE
#include <Xm/Wayland.h>
#include <wayland-client.h>
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
#include "viewporter-client-protocol.h"
#endif
#include <errno.h>
#include <fcntl.h>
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
    wl_display_flush(wl_dpy);
    XmWaylandUnlock(dpy);

    widget_ = widget;
    x_display_ = dpy;
    wl_dpy_ = wl_dpy;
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
    logical_w_ = std::max(1, w);
    logical_h_ = std::max(1, h);
    scale_ = (scale > 0.0 && std::isfinite(scale)) ? scale : 1.0;
    attached_ = true;

    fprintf(stderr,
            "[ck-browser] attached native Wayland subsurface pos=(%d,%d) size=%dx%d scale=%.2f viewporter=%d\n",
            pos_x_, pos_y_, logical_w_, logical_h_, scale_, wp_viewport_ ? 1 : 0);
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
    destroy_slot(slots_[0]);
    destroy_slot(slots_[1]);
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

    bool pos_changed = (x != pos_x_ || y != pos_y_);
    bool size_changed = (w != logical_w_ || h != logical_h_);
    bool scale_changed = (std::fabs(scale - scale_) > 0.001);

    pos_x_ = x;
    pos_y_ = y;
    logical_w_ = w;
    logical_h_ = h;
    scale_ = scale;

    if (pos_changed || size_changed || scale_changed) {
        XmWaylandLock(x_display_);
        if (wl_subsurf_) {
            wl_subsurface_set_position(wl_subsurf_, pos_x_, pos_y_);
        }
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
        if (wp_viewport_ && visible_ && view_w_ > 0 && view_h_ > 0) {
            wp_viewport_set_destination(wp_viewport_, logical_w_, logical_h_);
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
        wp_viewport_set_destination(wp_viewport_, logical_w_, logical_h_);
    } else
#endif
    {
        int int_scale = std::max(1, static_cast<int>(std::lround(scale_)));
        wl_surface_set_buffer_scale(wl_surf_, int_scale);
    }
    wl_surface_commit(wl_surf_);
    if (wl_dpy_) {
        wl_display_flush(wl_dpy_);
    }
    XmWaylandUnlock(x_display_);
}

#else /* !CK_HAVE_WAYLAND_SUBSURFACE */

void WaylandBrowserSurface::handle_buffer_release(void *, struct wl_buffer *) {}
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
bool WaylandBrowserSurface::ensure_slot(ShmSlot &, int, int) { return false; }
void WaylandBrowserSurface::destroy_slot(ShmSlot &) {}
void WaylandBrowserSurface::commit_current_frame() {}

#endif /* CK_HAVE_WAYLAND_SUBSURFACE */
