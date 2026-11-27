#ifndef CK_PDF_H
#define CK_PDF_H

#include <cairo/cairo.h>
#include <stddef.h>

typedef struct CkPdfDoc CkPdfDoc;

typedef struct {
    char title[256];
    int page_index; /* 0-based */
    int depth;
} CkPdfOutlineItem;

typedef struct {
    int page_index; /* 0-based */
    double x1;      /* top-left origin PDF points */
    double y1;
    double x2;
    double y2;
} CkPdfSearchMatch;

int ck_pdf_doc_open(const char *path, const char *password,
                    CkPdfDoc **out_doc, char *err_buf, size_t err_len);
void ck_pdf_doc_close(CkPdfDoc *doc);

int ck_pdf_doc_get_page_count(const CkPdfDoc *doc);
const char *ck_pdf_doc_get_title(const CkPdfDoc *doc);
int ck_pdf_doc_get_page_size(const CkPdfDoc *doc, int page_index,
                             double *out_w, double *out_h);

cairo_surface_t *ck_pdf_doc_render_page(const CkPdfDoc *doc,
                                        int page_index,
                                        double scale);

/* Render a clipped physical-pixel tile [tile_x .. tile_x+tile_w) x [tile_y .. tile_y+tile_h)
 * of `page_index` rasterized at `phys_scale` (zoom * output_scale) without allocating a
 * whole-page bitmap. Clamps tile dimensions at the right/bottom page edge; returns NULL
 * when out of bounds. */
cairo_surface_t *ck_pdf_doc_render_page_tile(const CkPdfDoc *doc,
                                             int page_index,
                                             double phys_scale,
                                             int tile_x,
                                             int tile_y,
                                             int tile_w,
                                             int tile_h);

int ck_pdf_doc_get_outline(const CkPdfDoc *doc,
                           CkPdfOutlineItem **out_items,
                           int *out_count);
void ck_pdf_free_outline(CkPdfOutlineItem *items);

int ck_pdf_doc_search(const CkPdfDoc *doc,
                      const char *query,
                      CkPdfSearchMatch **out_matches,
                      int *out_count);
void ck_pdf_free_matches(CkPdfSearchMatch *matches);

/* If rect_tl is NULL, returns whole page text. Otherwise rect_tl is {x1,y1,x2,y2} in top-left PDF points. */
char *ck_pdf_doc_get_text(const CkPdfDoc *doc,
                          int page_index,
                          const double rect_tl[4]);

int ck_pdf_list_cups_printers(char ***out_names, int *out_count);
void ck_pdf_free_printers(char **names, int count);
int ck_pdf_print_file(const char *pdf_path, const char *printer_name,
                      int copies, char *err_buf, size_t err_len);

#endif /* CK_PDF_H */
