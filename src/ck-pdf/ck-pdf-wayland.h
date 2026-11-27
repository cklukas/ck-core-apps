#ifndef CK_PDF_WAYLAND_H
#define CK_PDF_WAYLAND_H

#include <X11/Intrinsic.h>
#include <stdint.h>

#include "ck-pdf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CK_PDF_TILE_SIZE 512

typedef enum {
    CK_PDF_PRESENTER_X11 = 0,
    CK_PDF_PRESENTER_WAYLAND_SHM = 1,
    CK_PDF_PRESENTER_WAYLAND_DMABUF = 2
} CkPdfPresenterKind;

typedef struct {
    const CkPdfDoc *doc;
    int page_index;
    double page_pt_w;
    double page_pt_h;
    double zoom;
    int scroll_x;
    int scroll_y;
    const CkPdfSearchMatch *matches;
    int match_count;
    int active_match;
    Boolean show_selection;
    double sel_x1;
    double sel_y1;
    double sel_x2;
    double sel_y2;
} CkPdfWaylandScene;

typedef struct CkPdfWaylandSurface CkPdfWaylandSurface;

CkPdfWaylandSurface *ck_pdf_wayland_surface_create(void);
void ck_pdf_wayland_surface_destroy(CkPdfWaylandSurface *ws);

Boolean ck_pdf_wayland_is_active(Display *dpy);
void ck_pdf_wayland_invalidate_tiles(CkPdfWaylandSurface *ws);

/* Render visible 512x512 physical-DPI tiles at (zoom * output_scale) and composite
 * directly onto a Wayland subsurface (DMA-BUF or wl_shm + wp_viewporter + wp_fifo_v1). */
Boolean ck_pdf_wayland_present(CkPdfWaylandSurface *ws,
                               Widget canvas,
                               int logical_w,
                               int logical_h,
                               const CkPdfWaylandScene *scene);

CkPdfPresenterKind ck_pdf_wayland_presenter_kind(const CkPdfWaylandSurface *ws);
const char *ck_pdf_wayland_presenter_name(CkPdfPresenterKind kind);
double ck_pdf_wayland_scale(const CkPdfWaylandSurface *ws);
uint64_t ck_pdf_wayland_tile_hits(const CkPdfWaylandSurface *ws);
uint64_t ck_pdf_wayland_tile_misses(const CkPdfWaylandSurface *ws);
uint64_t ck_pdf_wayland_dmabuf_frames(const CkPdfWaylandSurface *ws);
uint64_t ck_pdf_wayland_shm_frames(const CkPdfWaylandSurface *ws);

#ifdef __cplusplus
}
#endif

#endif /* CK_PDF_WAYLAND_H */
