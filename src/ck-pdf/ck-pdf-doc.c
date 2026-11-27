#include "ck-pdf.h"

#include <glib.h>
#include <poppler.h>

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

struct CkPdfDoc {
    PopplerDocument *poppler_doc;
    int page_count;
    char title[256];
    char path[PATH_MAX];
};

int ck_pdf_doc_open(const char *path, const char *password,
                    CkPdfDoc **out_doc, char *err_buf, size_t err_len)
{
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (!path || !path[0] || !out_doc) return -1;
    *out_doc = NULL;

    char abs_path[PATH_MAX];
    if (!realpath(path, abs_path)) {
        int n;
        if (path[0] == '/') {
            n = snprintf(abs_path, sizeof(abs_path), "%s", path);
        } else {
            char cwd[PATH_MAX];
            if (getcwd(cwd, sizeof(cwd))) {
                n = snprintf(abs_path, sizeof(abs_path), "%s/%s", cwd, path);
            } else {
                n = snprintf(abs_path, sizeof(abs_path), "%s", path);
            }
        }
        if (n < 0 || (size_t)n >= sizeof(abs_path)) {
            if (err_buf && err_len > 0) {
                snprintf(err_buf, err_len, "File path exceeds maximum length");
            }
            return -1;
        }
    }

    GError *gerr = NULL;
    gchar *uri = g_filename_to_uri(abs_path, NULL, &gerr);
    if (!uri) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "%s",
                     (gerr && gerr->message) ? gerr->message : "Invalid file path");
        }
        if (gerr) g_error_free(gerr);
        return -1;
    }

    PopplerDocument *pdoc = poppler_document_new_from_file(uri, password, &gerr);
    g_free(uri);
    if (!pdoc) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "%s",
                     (gerr && gerr->message) ? gerr->message : "Unable to open PDF");
        }
        if (gerr) g_error_free(gerr);
        return -1;
    }

    CkPdfDoc *doc = (CkPdfDoc *)calloc(1, sizeof(CkPdfDoc));
    if (!doc) {
        g_object_unref(pdoc);
        return -1;
    }

    doc->poppler_doc = pdoc;
    doc->page_count = poppler_document_get_n_pages(pdoc);
    memcpy(doc->path, abs_path, strlen(abs_path) + 1);

    gchar *ptitle = poppler_document_get_title(pdoc);
    if (ptitle && ptitle[0]) {
        snprintf(doc->title, sizeof(doc->title), "%s", ptitle);
    } else {
        const char *slash = strrchr(abs_path, '/');
        snprintf(doc->title, sizeof(doc->title), "%.250s", slash ? slash + 1 : abs_path);
    }
    if (ptitle) g_free(ptitle);

    *out_doc = doc;
    return 0;
}

void ck_pdf_doc_close(CkPdfDoc *doc)
{
    if (!doc) return;
    if (doc->poppler_doc) {
        g_object_unref(doc->poppler_doc);
        doc->poppler_doc = NULL;
    }
    free(doc);
}

int ck_pdf_doc_get_page_count(const CkPdfDoc *doc)
{
    return doc ? doc->page_count : 0;
}

const char *ck_pdf_doc_get_title(const CkPdfDoc *doc)
{
    return doc ? doc->title : "";
}

int ck_pdf_doc_get_page_size(const CkPdfDoc *doc, int page_index,
                             double *out_w, double *out_h)
{
    if (!doc || !doc->poppler_doc || page_index < 0 || page_index >= doc->page_count) return -1;
    PopplerPage *page = poppler_document_get_page(doc->poppler_doc, page_index);
    if (!page) return -1;
    double w = 0.0, h = 0.0;
    poppler_page_get_size(page, &w, &h);
    g_object_unref(page);
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return 0;
}

cairo_surface_t *ck_pdf_doc_render_page(const CkPdfDoc *doc,
                                        int page_index,
                                        double scale)
{
    if (!doc || !doc->poppler_doc || page_index < 0 || page_index >= doc->page_count) return NULL;
    if (scale <= 0.05) scale = 0.05;
    if (scale > 8.0) scale = 8.0;

    PopplerPage *page = poppler_document_get_page(doc->poppler_doc, page_index);
    if (!page) return NULL;

    double pw = 0.0, ph = 0.0;
    poppler_page_get_size(page, &pw, &ph);
    int w = (int)ceil(pw * scale);
    int h = (int)ceil(ph * scale);
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t *cr = cairo_create(surf);

    /* Crisp white paper sheet */
    cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
    cairo_paint(cr);

    cairo_scale(cr, scale, scale);
    poppler_page_render(page, cr);

    cairo_destroy(cr);
    g_object_unref(page);
    cairo_surface_flush(surf);
    return surf;
}

cairo_surface_t *ck_pdf_doc_render_page_tile(const CkPdfDoc *doc,
                                             int page_index,
                                             double phys_scale,
                                             int tile_x,
                                             int tile_y,
                                             int tile_w,
                                             int tile_h)
{
    if (!doc || !doc->poppler_doc || page_index < 0 || page_index >= doc->page_count) return NULL;
    if (tile_w < 1 || tile_h < 1 || tile_x < 0 || tile_y < 0) return NULL;
    if (phys_scale <= 0.05) phys_scale = 0.05;
    if (phys_scale > 16.0) phys_scale = 16.0;

    PopplerPage *page = poppler_document_get_page(doc->poppler_doc, page_index);
    if (!page) return NULL;

    double pw = 0.0, ph = 0.0;
    poppler_page_get_size(page, &pw, &ph);
    int full_w = (int)ceil(pw * phys_scale);
    int full_h = (int)ceil(ph * phys_scale);
    if (full_w < 1) full_w = 1;
    if (full_h < 1) full_h = 1;

    if (tile_x >= full_w || tile_y >= full_h) {
        g_object_unref(page);
        return NULL;
    }

    int eff_w = tile_w;
    int eff_h = tile_h;
    if (tile_x + eff_w > full_w) eff_w = full_w - tile_x;
    if (tile_y + eff_h > full_h) eff_h = full_h - tile_y;

    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, eff_w, eff_h);
    cairo_t *cr = cairo_create(surf);

    /* Crisp white paper sheet */
    cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
    cairo_paint(cr);

    cairo_translate(cr, -(double)tile_x, -(double)tile_y);
    cairo_scale(cr, phys_scale, phys_scale);
    poppler_page_render(page, cr);

    cairo_destroy(cr);
    g_object_unref(page);
    cairo_surface_flush(surf);
    return surf;
}

static void walk_outline_iter(PopplerDocument *pdoc,
                              PopplerIndexIter *iter,
                              int depth,
                              CkPdfOutlineItem **items,
                              int *count,
                              int *cap)
{
    if (!iter) return;
    do {
        PopplerAction *action = poppler_index_iter_get_action(iter);
        if (action) {
            const char *title = NULL;
            int page_idx = -1;
            if (action->type == POPPLER_ACTION_GOTO_DEST) {
                title = action->goto_dest.title;
                PopplerDest *dest = action->goto_dest.dest;
                if (dest) {
                    if (dest->type == POPPLER_DEST_NAMED && dest->named_dest) {
                        PopplerDest *resolved = poppler_document_find_dest(pdoc, dest->named_dest);
                        if (resolved) {
                            if (resolved->page_num >= 1) page_idx = resolved->page_num - 1;
                            poppler_dest_free(resolved);
                        }
                    } else if (dest->page_num >= 1) {
                        page_idx = dest->page_num - 1;
                    }
                }
            } else if (action->any.title) {
                title = action->any.title;
            }

            if (title && title[0]) {
                if (*count >= *cap) {
                    int ncap = *cap ? (*cap * 2) : 32;
                    CkPdfOutlineItem *resized = (CkPdfOutlineItem *)realloc(
                        *items, sizeof(CkPdfOutlineItem) * (size_t)ncap);
                    if (resized) {
                        *items = resized;
                        *cap = ncap;
                    }
                }
                if (*count < *cap) {
                    CkPdfOutlineItem *it = &(*items)[(*count)++];
                    memset(it, 0, sizeof(*it));
                    snprintf(it->title, sizeof(it->title), "%s", title);
                    it->page_index = page_idx >= 0 ? page_idx : 0;
                    it->depth = depth;
                }
            }
            poppler_action_free(action);
        }

        PopplerIndexIter *child = poppler_index_iter_get_child(iter);
        if (child) {
            walk_outline_iter(pdoc, child, depth + 1, items, count, cap);
            poppler_index_iter_free(child);
        }
    } while (poppler_index_iter_next(iter));
}

int ck_pdf_doc_get_outline(const CkPdfDoc *doc,
                           CkPdfOutlineItem **out_items,
                           int *out_count)
{
    if (!out_items || !out_count) return -1;
    *out_items = NULL;
    *out_count = 0;
    if (!doc || !doc->poppler_doc) return -1;

    PopplerIndexIter *iter = poppler_index_iter_new(doc->poppler_doc);
    if (!iter) return 0; /* Valid PDF with no outline */

    CkPdfOutlineItem *items = NULL;
    int count = 0;
    int cap = 0;
    walk_outline_iter(doc->poppler_doc, iter, 0, &items, &count, &cap);
    poppler_index_iter_free(iter);

    *out_items = items;
    *out_count = count;
    return 0;
}

void ck_pdf_free_outline(CkPdfOutlineItem *items)
{
    free(items);
}

int ck_pdf_doc_search(const CkPdfDoc *doc,
                      const char *query,
                      CkPdfSearchMatch **out_matches,
                      int *out_count)
{
    if (!out_matches || !out_count) return -1;
    *out_matches = NULL;
    *out_count = 0;
    if (!doc || !doc->poppler_doc || !query || !query[0]) return 0;

    CkPdfSearchMatch *matches = NULL;
    int count = 0;
    int cap = 0;

    for (int p = 0; p < doc->page_count; ++p) {
        PopplerPage *page = poppler_document_get_page(doc->poppler_doc, p);
        if (!page) continue;
        double pw = 0.0, ph = 0.0;
        poppler_page_get_size(page, &pw, &ph);

        GList *hits = poppler_page_find_text_with_options(page, query, POPPLER_FIND_DEFAULT);
        for (GList *node = hits; node != NULL; node = node->next) {
            PopplerRectangle *r = (PopplerRectangle *)node->data;
            if (!r) continue;
            if (count >= cap) {
                int ncap = cap ? cap * 2 : 64;
                CkPdfSearchMatch *resized = (CkPdfSearchMatch *)realloc(
                    matches, sizeof(CkPdfSearchMatch) * (size_t)ncap);
                if (!resized) break;
                matches = resized;
                cap = ncap;
            }
            CkPdfSearchMatch *m = &matches[count++];
            m->page_index = p;
            m->x1 = r->x1;
            m->x2 = r->x2;
            /* poppler_page_find_text returns PDF bottom-left Y; convert to top-left Y */
            m->y1 = ph - r->y2;
            m->y2 = ph - r->y1;
            if (m->y1 > m->y2) {
                double tmp = m->y1;
                m->y1 = m->y2;
                m->y2 = tmp;
            }
        }
        g_list_free_full(hits, (GDestroyNotify)poppler_rectangle_free);
        g_object_unref(page);
    }

    *out_matches = matches;
    *out_count = count;
    return 0;
}

void ck_pdf_free_matches(CkPdfSearchMatch *matches)
{
    free(matches);
}

char *ck_pdf_doc_get_text(const CkPdfDoc *doc,
                          int page_index,
                          const double rect_tl[4])
{
    if (!doc || !doc->poppler_doc || page_index < 0 || page_index >= doc->page_count) return NULL;
    PopplerPage *page = poppler_document_get_page(doc->poppler_doc, page_index);
    if (!page) return NULL;

    char *gtxt = NULL;
    if (!rect_tl) {
        gtxt = poppler_page_get_text(page);
    } else {
        PopplerRectangle r;
        r.x1 = rect_tl[0] < rect_tl[2] ? rect_tl[0] : rect_tl[2];
        r.y1 = rect_tl[1] < rect_tl[3] ? rect_tl[1] : rect_tl[3];
        r.x2 = rect_tl[0] > rect_tl[2] ? rect_tl[0] : rect_tl[2];
        r.y2 = rect_tl[1] > rect_tl[3] ? rect_tl[1] : rect_tl[3];
        gtxt = poppler_page_get_selected_text(page, POPPLER_SELECTION_GLYPH, &r);
    }
    g_object_unref(page);
    if (!gtxt) return NULL;
    char *res = strdup(gtxt);
    g_free(gtxt);
    return res;
}

int ck_pdf_list_cups_printers(char ***out_names, int *out_count)
{
    if (!out_names || !out_count) return -1;
    *out_names = NULL;
    *out_count = 0;

    char **names = NULL;
    int count = 0;
    int cap = 0;

    FILE *fp = popen("lpstat -p 2>/dev/null", "r");
    if (fp) {
        char line[512];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "printer ", 8) == 0) {
                char pname[128] = {0};
                if (sscanf(line + 8, "%127s", pname) == 1 && pname[0]) {
                    if (count >= cap) {
                        int ncap = cap ? cap * 2 : 8;
                        char **resized = (char **)realloc(names, sizeof(char *) * (size_t)ncap);
                        if (!resized) break;
                        names = resized;
                        cap = ncap;
                    }
                    names[count++] = strdup(pname);
                }
            }
        }
        pclose(fp);
    }

    if (count == 0) {
        names = (char **)calloc(1, sizeof(char *));
        if (names) {
            names[0] = strdup("Default");
            count = 1;
        }
    }

    *out_names = names;
    *out_count = count;
    return 0;
}

void ck_pdf_free_printers(char **names, int count)
{
    if (!names) return;
    for (int i = 0; i < count; ++i) free(names[i]);
    free(names);
}

int ck_pdf_print_file(const char *pdf_path, const char *printer_name,
                      int copies, char *err_buf, size_t err_len)
{
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (!pdf_path || !pdf_path[0]) return -1;
    if (copies < 1) copies = 1;
    if (copies > 99) copies = 99;

    const char *lp_bin = getenv("CK_PDF_LP_BIN");
    if (!lp_bin || !lp_bin[0]) lp_bin = "lp";

    char copies_str[16];
    snprintf(copies_str, sizeof(copies_str), "%d", copies);

    pid_t pid = fork();
    if (pid < 0) {
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "fork failed: %s", strerror(errno));
        return -1;
    }
    if (pid == 0) {
        if (printer_name && printer_name[0] && strcmp(printer_name, "Default") != 0) {
            execlp(lp_bin, lp_bin, "-d", printer_name, "-n", copies_str, pdf_path, (char *)NULL);
        } else {
            execlp(lp_bin, lp_bin, "-n", copies_str, pdf_path, (char *)NULL);
        }
        _exit(127);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        return 0;
    }
    if (err_buf && err_len > 0) {
        snprintf(err_buf, err_len, "Print command (%s) exited with status %d.",
                 lp_bin, WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    }
    return -1;
}
