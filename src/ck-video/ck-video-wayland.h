#ifndef CK_VIDEO_WAYLAND_H
#define CK_VIDEO_WAYLAND_H

#include <X11/Intrinsic.h>
#include <stdint.h>

#include "video_engine.h"
#include "video_icon_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CK_VIDEO_PRESENTER_X11 = 0,
    CK_VIDEO_PRESENTER_WAYLAND_SHM = 1,
    CK_VIDEO_PRESENTER_WAYLAND_DMABUF = 2
} CkVideoPresenterKind;

typedef struct CkVideoWaylandPresenter CkVideoWaylandPresenter;

CkVideoWaylandPresenter *ck_video_wayland_create(void);
void ck_video_wayland_destroy(CkVideoWaylandPresenter *wp);

Boolean ck_video_wayland_is_active(Display *dpy);

/* Present a zero-copy DRM_PRIME / DMA-BUF frame directly onto the video subsurface,
 * applying wp_color_management_surface_v1 (BT.2020 PQ / HLG + mastering metadata),
 * wp_fifo_v1 presentation pacing, wp_viewporter scaling, and optional subtitle overlay. */
Boolean ck_video_wayland_present_dmabuf(CkVideoWaylandPresenter *wp,
                                        Widget canvas,
                                        const CkVideoRect *dst_rect,
                                        const CkVideoDmabufFrame *dmabuf,
                                        const char *subtitle_text);

/* Present the engine's current frame on native Wayland: tries zero-copy DRM_PRIME ->
 * XmWaylandImportDmabuf first, falling back to a 1:1 physical-DPI wl_shm subsurface
 * with HDR metadata + wp_fifo_v1 when software decoding is active. */
Boolean ck_video_wayland_present_engine(CkVideoWaylandPresenter *wp,
                                        Widget canvas,
                                        CkVideoEngine *engine,
                                        const CkVideoRect *dst_rect,
                                        const char *subtitle_text);

/* Unmap video and subtitle subsurfaces when playback stops or window unmaps. */
void ck_video_wayland_unmap(CkVideoWaylandPresenter *wp);

CkVideoPresenterKind ck_video_wayland_presenter_kind(const CkVideoWaylandPresenter *wp);
const char *ck_video_wayland_presenter_name(CkVideoPresenterKind kind);
uint64_t ck_video_wayland_dmabuf_frames(const CkVideoWaylandPresenter *wp);
uint64_t ck_video_wayland_shm_frames(const CkVideoWaylandPresenter *wp);
uint64_t ck_video_wayland_hdr_frames(const CkVideoWaylandPresenter *wp);
double ck_video_wayland_scale(const CkVideoWaylandPresenter *wp);

#ifdef __cplusplus
}
#endif

#endif /* CK_VIDEO_WAYLAND_H */
