#ifndef CK_VIEW_WAYLAND_H
#define CK_VIEW_WAYLAND_H

#include <X11/Intrinsic.h>
#include <cairo/cairo.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CK_VIEW_PRESENTER_X11 = 0,
    CK_VIEW_PRESENTER_WAYLAND_SHM = 1,
    CK_VIEW_PRESENTER_WAYLAND_DMABUF = 2
} CkViewPresenterKind;

typedef struct CkViewWaylandSurface CkViewWaylandSurface;

typedef void (*CkViewCairoDrawFn)(cairo_t *cr, int logical_w, int logical_h, void *user_data);

CkViewWaylandSurface *ck_view_wayland_surface_create(void);
void ck_view_wayland_surface_destroy(CkViewWaylandSurface *ws);

Boolean ck_view_wayland_is_active(Display *dpy);

/*
 * Render via `draw_fn` into a zero-copy DMA-BUF wl_subsurface (imported with
 * XmWaylandImportDmabuf when zwp_linux_dmabuf_v1 v2-v4 is active and compatible)
 * or a native wl_shm wl_subsurface fallback on software compositors.
 * Returns False on X11/XWayland so the caller uses standard Xlib Cairo output.
 */
Boolean ck_view_wayland_present(CkViewWaylandSurface *ws,
                                Widget canvas,
                                int logical_w,
                                int logical_h,
                                CkViewCairoDrawFn draw_fn,
                                void *user_data);

CkViewPresenterKind ck_view_wayland_presenter_kind(const CkViewWaylandSurface *ws);
const char *ck_view_presenter_kind_name(CkViewPresenterKind kind);
uint64_t ck_view_wayland_dmabuf_frames(const CkViewWaylandSurface *ws);
uint64_t ck_view_wayland_shm_frames(const CkViewWaylandSurface *ws);

/*
 * Test helper: attempt to allocate and map a linear ARGB8888 DMA-BUF via GBM,
 * DRM PRIME dumb buffer, or /dev/udmabuf, write a test pattern, and close it.
 * Returns 1 if a kernel DMA-BUF allocator is accessible on this host, 0 if no
 * GPU/udmabuf device is permitted, or -1 on unexpected error.
 */
int ck_view_wayland_probe_dmabuf_allocator(int width, int height, uint32_t *stride_out);

#ifdef __cplusplus
}
#endif

#endif /* CK_VIEW_WAYLAND_H */
