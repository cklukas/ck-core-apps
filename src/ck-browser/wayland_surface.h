#ifndef CK_BROWSER_WAYLAND_SURFACE_H
#define CK_BROWSER_WAYLAND_SURFACE_H

#include <Xm/Xm.h>

#include <cstdint>
#include <vector>

#include "wayland_input.h"

struct wl_display;
struct wl_compositor;
struct wl_subcompositor;
struct wl_shm;
struct wl_surface;
struct wl_subsurface;
struct wl_buffer;
struct wp_viewporter;
struct wp_viewport;
struct zwp_linux_dmabuf_v1;

/*
 * Native Wayland wl_subsurface presenter for CEF Off-Screen Rendering (OSR)
 * integrated with libXm's <Xm/Wayland.h> API.
 *
 * Safe to instantiate/call on non-Wayland platforms (becomes a no-op stub).
 */
class WaylandBrowserSurface {
public:
    WaylandBrowserSurface();
    ~WaylandBrowserSurface();

    WaylandBrowserSurface(const WaylandBrowserSurface &) = delete;
    WaylandBrowserSurface &operator=(const WaylandBrowserSurface &) = delete;

    /* Returns true if the Display is backed by libXm's native Wayland runtime. */
    static bool is_display_wayland(Display *display);

    /*
     * Bind to a realized Motif widget (typically tab->browser_area).
     * Creates the child wl_surface + wl_subsurface with an empty input region.
     */
    bool attach(Widget widget);

    /* Detach and release all Wayland objects and shm buffers. */
    void destroy();

    bool is_attached() const { return attached_; }
    bool has_dmabuf() const { return dmabuf_ != nullptr; }
    unsigned int dmabuf_version() const { return dmabuf_version_; }
    bool supports_dmabuf_format(uint32_t drm_format, uint64_t modifier) const;
    uint64_t dmabuf_frames_presented() const { return dmabuf_frames_presented_; }
    uint64_t shm_frames_presented() const { return shm_frames_presented_; }

    /*
     * Re-query XmWaylandGetWidgetSurface() and update subsurface position,
     * logical size, and fractional output scale. Returns true if geometry or
     * scale changed.
     */
    bool update_geometry();

    /* Show or hide the subsurface (e.g. when switching tabs). */
    void set_visible(bool visible);
    bool is_visible() const { return visible_; }

    /* Current CSS DIP bounds & effective CEF device_scale_factor. */
    int logical_width() const { return logical_w_; }
    int logical_height() const { return logical_h_; }
    double scale() const { return scale_; }
    double widget_to_dip_scale() const { return widget_to_dip_scale_; }

    /* Track HTML <select> / popup overlay visibility & rect (logical coords). */
    void set_popup_visible(bool show);
    void set_popup_rect(int x, int y, int width, int height);

    /*
     * Present a CEF OnPaint frame (BGRA8888, matching WL_SHM_FORMAT_ARGB8888
     * on little-endian hosts).
     */
    void present_view(const void *buffer,
                      int width,
                      int height,
                      const std::vector<ck_browser_wayland::PixelRect> &dirty_rects);
    void present_popup(const void *buffer, int width, int height);

    /*
     * Zero-copy DMA-BUF presentation via zwp_linux_dmabuf_v1
     * (CEF OnAcceleratedPaint). Flushes synchronously before returning so CEF
     * can safely recycle the shared texture pool on callback return.
     */
    bool present_dmabuf_view(const ck_browser_wayland::DmabufFrame &frame);
    bool present_dmabuf_popup(const ck_browser_wayland::DmabufFrame &frame);
    bool present_dmabuf_shm_fallback(bool is_popup, const ck_browser_wayland::DmabufFrame &frame);

private:
    struct ShmSlot {
        struct wl_buffer *buffer = nullptr;
        uint8_t *data = nullptr;
        size_t size = 0;
        int width = 0;
        int height = 0;
        bool busy = false;
    };

    struct LiveDmabuf {
        WaylandBrowserSurface *owner = nullptr;
        struct wl_buffer *buffer = nullptr;
    };

    bool ensure_slot(ShmSlot &slot, int width, int height);
    void destroy_slot(ShmSlot &slot);
    void commit_current_frame();
    void probe_dmabuf_locked();
    bool ensure_popup_surface_locked();
    void hide_popup_surface_locked();
    void destroy_popup_surface_locked();
    void destroy_all_dmabuf_buffers_locked();
    bool present_dmabuf_on_surface(struct wl_surface *surf,
                                   struct wp_viewport *vp,
                                   int dst_w,
                                   int dst_h,
                                   const ck_browser_wayland::DmabufFrame &frame);

    static void handle_buffer_release(void *data, struct wl_buffer *wl_buffer);
    static void handle_dmabuf_release(void *data, struct wl_buffer *wl_buffer);

    Widget widget_ = nullptr;
    Display *x_display_ = nullptr;
    bool attached_ = false;
    bool visible_ = true;

    struct wl_display *wl_dpy_ = nullptr;
    struct wl_compositor *wl_compositor_ = nullptr;
    struct wl_subcompositor *wl_subcompositor_ = nullptr;
    struct wl_shm *wl_shm_ = nullptr;
    struct wp_viewporter *wp_viewporter_ = nullptr;
    struct zwp_linux_dmabuf_v1 *dmabuf_ = nullptr;
    unsigned int dmabuf_version_ = 0;
    bool dmabuf_owned_ = false;
    bool use_fifo_ = true;
    uint64_t dmabuf_frames_presented_ = 0;
    uint64_t shm_frames_presented_ = 0;

    struct wl_surface *parent_surf_ = nullptr;
    struct wl_surface *wl_surf_ = nullptr;
    struct wl_subsurface *wl_subsurf_ = nullptr;
    struct wp_viewport *wp_viewport_ = nullptr;

    struct wl_surface *popup_wl_surf_ = nullptr;
    struct wl_subsurface *popup_wl_subsurf_ = nullptr;
    struct wp_viewport *popup_wp_viewport_ = nullptr;

    std::vector<LiveDmabuf *> live_dmabuf_buffers_;

    int pos_x_ = 0;
    int pos_y_ = 0;
    int surf_w_ = 1;
    int surf_h_ = 1;
    int logical_w_ = 1;
    int logical_h_ = 1;
    double surf_scale_ = 1.0;
    double widget_to_dip_scale_ = 1.0;
    double scale_ = 1.0;

    ShmSlot slots_[2];

    std::vector<uint8_t> view_pixels_;
    int view_w_ = 0;
    int view_h_ = 0;

    bool popup_visible_ = false;
    ck_browser_wayland::PixelRect popup_rect_;
    std::vector<uint8_t> popup_pixels_;
    int popup_w_ = 0;
    int popup_h_ = 0;
};

#endif /* CK_BROWSER_WAYLAND_SURFACE_H */
