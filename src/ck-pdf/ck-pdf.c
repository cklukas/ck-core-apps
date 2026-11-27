#include "ck-pdf.h"
#include "ck-pdf-wayland.h"
#include "../shared/about_dialog.h"
#include "../shared/session_utils.h"
#include "../shared/toolbar_icons.h"

#include <Dt/Dt.h>
#include <Dt/Session.h>
#include <X11/Intrinsic.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <Xm/CascadeBG.h>
#include <Xm/CutPaste.h>
#include <Xm/DialogS.h>
#include <Xm/DrawingA.h>
#include <Xm/FileSB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/LabelG.h>
#include <Xm/List.h>
#include <Xm/Paned.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/RowColumn.h>
#include <Xm/Scale.h>
#include <Xm/ScrollBar.h>
#include <Xm/SeparatoG.h>
#include <Xm/TextF.h>
#include <Xm/ToggleBG.h>
#include <Xm/Xm.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef enum {
    PDF_FIT_WIDTH = 0,
    PDF_FIT_PAGE,
    PDF_FIT_CUSTOM,
} PdfFitMode;

typedef struct {
    XtAppContext app;
    Widget toplevel;
    Widget main_form;
    Widget split_paned;
    Widget outline_frame;
    Widget outline_list;
    Widget view_form;
    Widget canvas;
    Widget hbar;
    Widget vbar;
    Widget page_field;
    Widget page_total_label;
    Widget search_field;
    Widget status_label;
    Widget outline_toggle_btn;
    Widget open_dialog;
    Widget print_dialog;
    Widget print_list;
    Widget print_copies_scale;
    Widget about_shell;

    CkPdfDoc *doc;
    char current_path[PATH_MAX];
    int page_index;
    int page_count;
    double page_pt_w;
    double page_pt_h;

    double zoom;
    PdfFitMode fit_mode;
    int scroll_x;
    int scroll_y;

    cairo_surface_t *rendered_page;
    int rendered_page_index;
    double rendered_scale;
    CkPdfWaylandSurface *wl_surf;

    CkPdfOutlineItem *outline_items;
    int outline_count;
    Boolean outline_visible;
    int outline_width;

    char search_query[128];
    CkPdfSearchMatch *matches;
    int match_count;
    int active_match;

    Boolean selecting_text;
    Boolean has_sel_rect;
    double sel_x1, sel_y1, sel_x2, sel_y2; /* PDF top-left points */
    char *selected_text;

    char **printer_names;
    int printer_count;

    char status_text[512];
    SessionData *session_data;
    char exec_path[PATH_MAX];

    Atom state_atom;
    Atom ipc_atom;
    Atom utf8_atom;
    Atom clipboard_atom;
    Atom targets_atom;
} CkPdfApp;

static CkPdfApp g_pdf;

static void pdf_publish_state(CkPdfApp *p);
static void pdf_redraw(CkPdfApp *p);
static void pdf_update_scrollbars(CkPdfApp *p);
static void pdf_update_status(CkPdfApp *p, const char *msg);
static void pdf_goto_page(CkPdfApp *p, int page_idx);
static Boolean pdf_open_file(CkPdfApp *p, const char *path);

static void json_escape(const char *src, char *dst, size_t dst_len)
{
    if (!dst || dst_len == 0) return;
    size_t j = 0;
    if (src) {
        for (size_t i = 0; src[i] && j + 2 < dst_len; ++i) {
            unsigned char c = (unsigned char)src[i];
            if (c == '"' || c == '\\') {
                if (j + 3 >= dst_len) break;
                dst[j++] = '\\';
                dst[j++] = (char)c;
            } else if (c >= 32) {
                dst[j++] = (char)c;
            } else {
                dst[j++] = ' ';
            }
        }
    }
    dst[j] = '\0';
}

static void init_exec_path(CkPdfApp *p, const char *argv0)
{
    ssize_t len = readlink("/proc/self/exe", p->exec_path, sizeof(p->exec_path) - 1);
    if (len > 0) {
        p->exec_path[len] = '\0';
        return;
    }
    snprintf(p->exec_path, sizeof(p->exec_path), "%s", (argv0 && argv0[0]) ? argv0 : "ck-pdf");
}

static void pdf_invalidate_render(CkPdfApp *p)
{
    if (p->rendered_page) {
        cairo_surface_destroy(p->rendered_page);
        p->rendered_page = NULL;
    }
    p->rendered_page_index = -1;
    p->rendered_scale = 0.0;
    if (p->wl_surf) {
        ck_pdf_wayland_invalidate_tiles(p->wl_surf);
    }
}

static void pdf_compute_zoom(CkPdfApp *p, int cw, int ch)
{
    if (!p->doc || p->page_pt_w <= 1.0 || p->page_pt_h <= 1.0) return;
    if (cw < 32 || ch < 32) return;
    if (p->fit_mode == PDF_FIT_WIDTH) {
        double z = (double)(cw - 28) / p->page_pt_w;
        if (z < 0.2) z = 0.2;
        if (z > 4.0) z = 4.0;
        p->zoom = z;
    } else if (p->fit_mode == PDF_FIT_PAGE) {
        double zx = (double)(cw - 28) / p->page_pt_w;
        double zy = (double)(ch - 28) / p->page_pt_h;
        double z = zx < zy ? zx : zy;
        if (z < 0.2) z = 0.2;
        if (z > 4.0) z = 4.0;
        p->zoom = z;
    }
}

static void pdf_ensure_rendered_page(CkPdfApp *p)
{
    if (!p->doc || p->page_index < 0 || p->page_index >= p->page_count) return;
    if (p->rendered_page && p->rendered_page_index == p->page_index &&
        fabs(p->rendered_scale - p->zoom) < 0.002) {
        return;
    }
    pdf_invalidate_render(p);
    p->rendered_page = ck_pdf_doc_render_page(p->doc, p->page_index, p->zoom);
    p->rendered_page_index = p->page_index;
    p->rendered_scale = p->zoom;
}

static void pdf_set_outline_width(CkPdfApp *p, int width_px)
{
    if (!p || !p->outline_frame) return;
    if (width_px < 110) width_px = 110;
    if (width_px > 650) width_px = 650;
    p->outline_width = width_px;
    XtVaSetValues(p->outline_frame,
                  XmNpreferredPaneSize, (Dimension)width_px,
                  XmNwidth, (Dimension)width_px,
                  NULL);
    pdf_update_scrollbars(p);
    pdf_redraw(p);
    pdf_publish_state(p);
}

static void on_outline_configure(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    (void)w;
    (void)cont;
    if (!ev || ev->type != ConfigureNotify) return;
    CkPdfApp *p = (CkPdfApp *)client;
    if (!p || !p->outline_visible || !XtIsManaged(p->outline_frame)) return;
    if (ev->xconfigure.width >= 110 && ev->xconfigure.width <= 650 &&
        ev->xconfigure.width != p->outline_width) {
        p->outline_width = ev->xconfigure.width;
        pdf_publish_state(p);
    }
}

static void pdf_set_outline_visible(CkPdfApp *p, Boolean vis)
{
    if (!p || !p->outline_frame || !p->view_form) return;
    if (!vis && p->outline_visible && XtIsManaged(p->outline_frame)) {
        Dimension cur_w = 0;
        XtVaGetValues(p->outline_frame, XmNwidth, &cur_w, NULL);
        if (cur_w >= 110 && cur_w <= 650) {
            p->outline_width = (int)cur_w;
        }
    }
    p->outline_visible = vis ? True : False;
    if (p->outline_visible) {
        int pref_w = p->outline_width >= 110 ? p->outline_width : 220;
        XtVaSetValues(p->outline_frame,
                      XmNpreferredPaneSize, (Dimension)pref_w,
                      XmNwidth, (Dimension)pref_w,
                      NULL);
        if (!XtIsManaged(p->outline_frame)) {
            XtManageChild(p->outline_frame);
        }
    } else {
        if (XtIsManaged(p->outline_frame)) {
            XtUnmanageChild(p->outline_frame);
        }
    }
    if (p->outline_toggle_btn) {
        XmToggleButtonGadgetSetState(p->outline_toggle_btn, p->outline_visible, False);
    }
    pdf_update_scrollbars(p);
    pdf_redraw(p);
    pdf_publish_state(p);
}

static void pdf_populate_outline_ui(CkPdfApp *p)
{
    if (!p || !p->outline_list) return;
    XmListDeleteAllItems(p->outline_list);
    if (!p->outline_items || p->outline_count <= 0) return;

    XmString *items = (XmString *)calloc((size_t)p->outline_count, sizeof(XmString));
    if (!items) return;
    for (int i = 0; i < p->outline_count; ++i) {
        char line[320];
        int indent = p->outline_items[i].depth * 2;
        if (indent > 16) indent = 16;
        snprintf(line, sizeof(line), "%*s%s  (p.%d)",
                 indent, "", p->outline_items[i].title,
                 p->outline_items[i].page_index + 1);
        items[i] = XmStringCreateLocalized(line);
    }
    XmListAddItems(p->outline_list, items, p->outline_count, 1);
    for (int i = 0; i < p->outline_count; ++i) XmStringFree(items[i]);
    free(items);
}

static void pdf_update_scrollbars(CkPdfApp *p)
{
    if (!p || !p->canvas || !p->hbar || !p->vbar) return;
    Dimension cw_d = 0, ch_d = 0;
    XtVaGetValues(p->canvas, XmNwidth, &cw_d, XmNheight, &ch_d, NULL);
    int cw = (int)cw_d > 0 ? (int)cw_d : 1;
    int ch = (int)ch_d > 0 ? (int)ch_d : 1;

    pdf_compute_zoom(p, cw, ch);

    int dw = p->doc ? (int)ceil(p->page_pt_w * p->zoom) + 24 : cw;
    int dh = p->doc ? (int)ceil(p->page_pt_h * p->zoom) + 24 : ch;
    if (dw < cw) dw = cw;
    if (dh < ch) dh = ch;

    if (p->scroll_x > dw - cw) p->scroll_x = dw - cw;
    if (p->scroll_x < 0) p->scroll_x = 0;
    if (p->scroll_y > dh - ch) p->scroll_y = dh - ch;
    if (p->scroll_y < 0) p->scroll_y = 0;

    XtVaSetValues(p->hbar, XmNminimum, 0, XmNmaximum, dw, NULL);
    XmScrollBarSetValues(p->hbar, p->scroll_x, cw, 32, cw, False);
    XtVaSetValues(p->vbar, XmNminimum, 0, XmNmaximum, dh, NULL);
    XmScrollBarSetValues(p->vbar, p->scroll_y, ch, 32, ch, False);
}

static void pdf_canvas_to_page_pt(CkPdfApp *p, int cx, int cy, double *px, double *py)
{
    Dimension cw_d = 0, ch_d = 0;
    XtVaGetValues(p->canvas, XmNwidth, &cw_d, XmNheight, &ch_d, NULL);
    int cw = (int)cw_d, ch = (int)ch_d;
    double pw = p->page_pt_w * p->zoom;
    double ph = p->page_pt_h * p->zoom;
    double ox = pw + 24 < cw ? floor((cw - pw) * 0.5) : (12.0 - p->scroll_x);
    double oy = ph + 24 < ch ? floor((ch - ph) * 0.5) : (12.0 - p->scroll_y);

    double x = ((double)cx - ox) / p->zoom;
    double y = ((double)cy - oy) / p->zoom;
    if (x < 0.0) x = 0.0;
    if (y < 0.0) y = 0.0;
    if (x > p->page_pt_w) x = p->page_pt_w;
    if (y > p->page_pt_h) y = p->page_pt_h;
    *px = x;
    *py = y;
}

static void pdf_redraw(CkPdfApp *p)
{
    if (!p || !p->canvas || !XtIsRealized(p->canvas)) return;
    Display *dpy = XtDisplay(p->canvas);
    Window win = XtWindow(p->canvas);
    if (!dpy || !win) return;

    Dimension cw_d = 0, ch_d = 0;
    XtVaGetValues(p->canvas, XmNwidth, &cw_d, XmNheight, &ch_d, NULL);
    int cw = (int)cw_d, ch = (int)ch_d;
    if (cw < 8 || ch < 8) return;

    pdf_compute_zoom(p, cw, ch);

    if (p->wl_surf && ck_pdf_wayland_is_active(dpy)) {
        CkPdfWaylandScene sc;
        memset(&sc, 0, sizeof(sc));
        sc.doc = (p->doc && p->page_count > 0) ? p->doc : NULL;
        sc.page_index = p->page_index;
        sc.page_pt_w = p->page_pt_w;
        sc.page_pt_h = p->page_pt_h;
        sc.zoom = p->zoom;
        sc.scroll_x = p->scroll_x;
        sc.scroll_y = p->scroll_y;
        sc.matches = p->matches;
        sc.match_count = p->match_count;
        sc.active_match = p->active_match;
        sc.show_selection = (p->has_sel_rect || p->selecting_text) ? True : False;
        sc.sel_x1 = p->sel_x1;
        sc.sel_y1 = p->sel_y1;
        sc.sel_x2 = p->sel_x2;
        sc.sel_y2 = p->sel_y2;
        if (ck_pdf_wayland_present(p->wl_surf, p->canvas, cw, ch, &sc)) {
            return;
        }
    }

    int screen = DefaultScreen(dpy);
    Pixmap pix = XCreatePixmap(dpy, win, (unsigned int)cw, (unsigned int)ch,
                               (unsigned int)DefaultDepth(dpy, screen));
    cairo_surface_t *surf = cairo_xlib_surface_create(dpy, pix, DefaultVisual(dpy, screen), cw, ch);
    cairo_t *cr = cairo_create(surf);

    /* Document desk background */
    cairo_set_source_rgb(cr, 0.32, 0.34, 0.37);
    cairo_paint(cr);

    if (p->doc && p->page_count > 0) {
        pdf_ensure_rendered_page(p);
        if (p->rendered_page) {
            int pw = cairo_image_surface_get_width(p->rendered_page);
            int ph = cairo_image_surface_get_height(p->rendered_page);
            double ox = pw + 24 < cw ? floor((cw - pw) * 0.5) : (12.0 - p->scroll_x);
            double oy = ph + 24 < ch ? floor((ch - ph) * 0.5) : (12.0 - p->scroll_y);

            /* Drop shadow */
            cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.40);
            cairo_rectangle(cr, ox + 4.0, oy + 4.0, (double)pw, (double)ph);
            cairo_fill(cr);

            cairo_set_source_surface(cr, p->rendered_page, ox, oy);
            cairo_paint(cr);

            cairo_set_source_rgb(cr, 0.15, 0.15, 0.15);
            cairo_set_line_width(cr, 1.0);
            cairo_rectangle(cr, ox + 0.5, oy + 0.5, (double)pw, (double)ph);
            cairo_stroke(cr);

            /* Search match highlights on current page */
            for (int i = 0; i < p->match_count; ++i) {
                if (p->matches[i].page_index != p->page_index) continue;
                double hx = ox + p->matches[i].x1 * p->zoom;
                double hy = oy + p->matches[i].y1 * p->zoom;
                double hw = (p->matches[i].x2 - p->matches[i].x1) * p->zoom;
                double hh = (p->matches[i].y2 - p->matches[i].y1) * p->zoom;
                if (i == p->active_match) {
                    cairo_set_source_rgba(cr, 1.0, 0.62, 0.0, 0.42);
                    cairo_rectangle(cr, hx, hy, hw, hh);
                    cairo_fill_preserve(cr);
                    cairo_set_source_rgb(cr, 0.90, 0.35, 0.0);
                    cairo_set_line_width(cr, 1.8);
                    cairo_stroke(cr);
                } else {
                    cairo_set_source_rgba(cr, 1.0, 0.92, 0.10, 0.38);
                    cairo_rectangle(cr, hx, hy, hw, hh);
                    cairo_fill(cr);
                }
            }

            /* Text selection box */
            if (p->has_sel_rect || p->selecting_text) {
                double x0 = p->sel_x1 < p->sel_x2 ? p->sel_x1 : p->sel_x2;
                double y0 = p->sel_y1 < p->sel_y2 ? p->sel_y1 : p->sel_y2;
                double sw = fabs(p->sel_x2 - p->sel_x1) * p->zoom;
                double sh = fabs(p->sel_y2 - p->sel_y1) * p->zoom;
                if (sw > 1.0 && sh > 1.0) {
                    cairo_set_source_rgba(cr, 0.15, 0.50, 0.95, 0.25);
                    cairo_rectangle(cr, ox + x0 * p->zoom, oy + y0 * p->zoom, sw, sh);
                    cairo_fill_preserve(cr);
                    cairo_set_source_rgb(cr, 0.10, 0.40, 0.85);
                    cairo_set_line_width(cr, 1.2);
                    cairo_stroke(cr);
                }
            }
        }
    } else {
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 14.0);
        cairo_set_source_rgb(cr, 0.88, 0.90, 0.92);
        const char *hint = "Open a PDF document (Ctrl+O)";
        cairo_text_extents_t ext;
        cairo_text_extents(cr, hint, &ext);
        cairo_move_to(cr, (cw - ext.width) * 0.5, (ch + ext.height) * 0.5);
        cairo_show_text(cr, hint);
    }

    cairo_destroy(cr);
    cairo_surface_flush(surf);
    cairo_surface_destroy(surf);

    XCopyArea(dpy, pix, win, DefaultGC(dpy, screen), 0, 0, (unsigned int)cw, (unsigned int)ch, 0, 0);
    XFreePixmap(dpy, pix);
}

static void pdf_publish_state(CkPdfApp *p)
{
    if (!p || !p->toplevel || !XtIsRealized(p->toplevel)) return;
    Display *dpy = XtDisplay(p->toplevel);
    Window win = XtWindow(p->toplevel);
    if (!dpy || !win) return;

    if (p->state_atom == None) {
        p->state_atom = XInternAtom(dpy, "_CK_PDF_STATE", False);
        p->ipc_atom = XInternAtom(dpy, "_CK_PDF_IPC", False);
        p->utf8_atom = XInternAtom(dpy, "UTF8_STRING", False);
    }

    const char *fit_str = p->fit_mode == PDF_FIT_WIDTH ? "width"
                          : (p->fit_mode == PDF_FIT_PAGE ? "page" : "custom");
    char esc_path[PATH_MAX], esc_q[256], esc_sel[512], esc_st[256];
    json_escape(p->current_path, esc_path, sizeof(esc_path));
    json_escape(p->search_query, esc_q, sizeof(esc_q));
    json_escape(p->selected_text ? p->selected_text : "", esc_sel, sizeof(esc_sel));
    json_escape(p->status_text, esc_st, sizeof(esc_st));

    Dimension cur_ow = 0;
    if (p->outline_frame && XtIsManaged(p->outline_frame)) {
        XtVaGetValues(p->outline_frame, XmNwidth, &cur_ow, NULL);
        if (cur_ow >= 110) p->outline_width = (int)cur_ow;
    }

    CkPdfPresenterKind pk = ck_pdf_wayland_presenter_kind(p->wl_surf);
    char json[PATH_MAX + 2304];
    snprintf(json, sizeof(json),
             "{\"loaded\":%s,\"path\":\"%s\",\"page\":%d,\"page_count\":%d,"
             "\"zoom\":%.3f,\"fit_mode\":\"%s\",\"outline_count\":%d,\"outline_visible\":%s,"
             "\"outline_width\":%d,\"search_query\":\"%s\",\"match_count\":%d,\"match_index\":%d,"
             "\"selected_text\":\"%s\",\"status\":\"%s\","
             "\"presenter\":\"%s\",\"device_scale\":%.2f,"
             "\"tile_hits\":%llu,\"tile_misses\":%llu,"
             "\"dmabuf_frames\":%llu,\"shm_frames\":%llu}",
             p->doc ? "true" : "false",
             esc_path,
             p->doc ? (p->page_index + 1) : 0,
             p->page_count,
             p->zoom,
             fit_str,
             p->outline_count,
             p->outline_visible ? "true" : "false",
             p->outline_width,
             esc_q,
             p->match_count,
             p->active_match,
             esc_sel,
             esc_st,
             ck_pdf_wayland_presenter_name(pk),
             ck_pdf_wayland_scale(p->wl_surf),
             (unsigned long long)ck_pdf_wayland_tile_hits(p->wl_surf),
             (unsigned long long)ck_pdf_wayland_tile_misses(p->wl_surf),
             (unsigned long long)ck_pdf_wayland_dmabuf_frames(p->wl_surf),
             (unsigned long long)ck_pdf_wayland_shm_frames(p->wl_surf));

    XChangeProperty(dpy, win, p->state_atom, p->utf8_atom, 8, PropModeReplace,
                    (const unsigned char *)json, (int)strlen(json));
    XFlush(dpy);
}

static void pdf_update_status(CkPdfApp *p, const char *msg)
{
    if (!p || !p->status_label) return;
    char line[512];
    if (p->doc) {
        char match_info[64] = "";
        if (p->search_query[0]) {
            if (p->match_count > 0) {
                snprintf(match_info, sizeof(match_info), " | Match %d/%d",
                         p->active_match + 1, p->match_count);
            } else {
                snprintf(match_info, sizeof(match_info), " | 0 matches");
            }
        }
        snprintf(line, sizeof(line), "%s  |  Page %d of %d  |  %.0f%%%s%s%s",
                 ck_pdf_doc_get_title(p->doc),
                 p->page_index + 1,
                 p->page_count,
                 p->zoom * 100.0,
                 match_info,
                 (msg && msg[0]) ? "  —  " : "",
                 (msg && msg[0]) ? msg : "");
    } else {
        snprintf(line, sizeof(line), "%s", (msg && msg[0]) ? msg : "Ready.");
    }
    snprintf(p->status_text, sizeof(p->status_text), "%s", line);
    XmString xms = XmStringCreateLocalized(line);
    XtVaSetValues(p->status_label, XmNlabelString, xms, NULL);
    XmStringFree(xms);
    pdf_publish_state(p);
}

static void pdf_goto_page(CkPdfApp *p, int page_idx)
{
    if (!p || !p->doc || p->page_count <= 0) return;
    if (page_idx < 0) page_idx = 0;
    if (page_idx >= p->page_count) page_idx = p->page_count - 1;
    p->page_index = page_idx;
    ck_pdf_doc_get_page_size(p->doc, p->page_index, &p->page_pt_w, &p->page_pt_h);
    p->scroll_y = 0;
    p->has_sel_rect = False;

    if (p->page_field) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d", p->page_index + 1);
        XmTextFieldSetString(p->page_field, buf);
    }
    if (p->page_total_label) {
        char buf[48];
        snprintf(buf, sizeof(buf), "/ %d", p->page_count);
        XmString xms = XmStringCreateLocalized(buf);
        XtVaSetValues(p->page_total_label, XmNlabelString, xms, NULL);
        XmStringFree(xms);
    }

    pdf_update_scrollbars(p);
    pdf_redraw(p);
    pdf_update_status(p, NULL);
}

static Boolean pdf_open_file(CkPdfApp *p, const char *path)
{
    if (!p || !path || !path[0]) return False;
    char err[256] = {0};
    CkPdfDoc *doc = NULL;
    if (ck_pdf_doc_open(path, NULL, &doc, err, sizeof(err)) != 0 || !doc) {
        pdf_update_status(p, err[0] ? err : "Failed to open PDF.");
        return False;
    }

    pdf_invalidate_render(p);
    ck_pdf_free_outline(p->outline_items);
    p->outline_items = NULL;
    p->outline_count = 0;
    ck_pdf_free_matches(p->matches);
    p->matches = NULL;
    p->match_count = 0;
    p->active_match = -1;
    p->search_query[0] = '\0';
    free(p->selected_text);
    p->selected_text = NULL;
    ck_pdf_doc_close(p->doc);

    p->doc = doc;
    p->page_count = ck_pdf_doc_get_page_count(doc);
    if (!realpath(path, p->current_path)) {
        snprintf(p->current_path, sizeof(p->current_path), "%s", path);
    }

    (void)ck_pdf_doc_get_outline(doc, &p->outline_items, &p->outline_count);
    pdf_populate_outline_ui(p);
    pdf_set_outline_visible(p, p->outline_count > 0 ? True : False);

    char title[512];
    snprintf(title, sizeof(title), "%s - PDF Viewer", ck_pdf_doc_get_title(doc));
    XtVaSetValues(p->toplevel, XmNtitle, title, XmNiconName, ck_pdf_doc_get_title(doc), NULL);

    pdf_goto_page(p, 0);
    return True;
}

static Boolean pdf_clip_convert(Widget w, Atom *selection, Atom *target,
                                Atom *type_return, XtPointer *value_return,
                                unsigned long *length_return, int *format_return)
{
    (void)w;
    (void)selection;
    if (!g_pdf.selected_text || !g_pdf.selected_text[0]) return False;
    Display *dpy = XtDisplay(g_pdf.toplevel);
    if (g_pdf.targets_atom == None) g_pdf.targets_atom = XInternAtom(dpy, "TARGETS", False);
    if (g_pdf.utf8_atom == None) g_pdf.utf8_atom = XInternAtom(dpy, "UTF8_STRING", False);

    if (*target == g_pdf.targets_atom) {
        Atom *targets = (Atom *)XtMalloc(sizeof(Atom) * 3);
        targets[0] = g_pdf.targets_atom;
        targets[1] = g_pdf.utf8_atom;
        targets[2] = XA_STRING;
        *type_return = XA_ATOM;
        *value_return = (XtPointer)targets;
        *length_return = 3;
        *format_return = 32;
        return True;
    }
    if (*target == g_pdf.utf8_atom || *target == XA_STRING) {
        size_t len = strlen(g_pdf.selected_text);
        char *copy = XtMalloc((Cardinal)(len + 1));
        memcpy(copy, g_pdf.selected_text, len + 1);
        *type_return = *target;
        *value_return = (XtPointer)copy;
        *length_return = (unsigned long)len;
        *format_return = 8;
        return True;
    }
    return False;
}

static void pdf_copy_text_to_clipboard(CkPdfApp *p, const char *txt)
{
    if (!p || !txt || !txt[0]) {
        pdf_update_status(p, "No text selected to copy.");
        return;
    }
    if (p->selected_text != txt) {
        free(p->selected_text);
        p->selected_text = strdup(txt);
    }

    Display *dpy = XtDisplay(p->toplevel);
    Window win = XtWindow(p->toplevel);
    long item_id = 0;
    XmString clip_lbl = XmStringCreateLocalized("ck-pdf");
    if (XmClipboardStartCopy(dpy, win, clip_lbl, CurrentTime, NULL, NULL, &item_id) == XmClipboardSuccess) {
        XmClipboardCopy(dpy, win, item_id, "STRING", (XtPointer)p->selected_text,
                        (unsigned long)strlen(p->selected_text), 0, NULL);
        XmClipboardEndCopy(dpy, win, item_id);
    }
    XmStringFree(clip_lbl);

    if (p->clipboard_atom == None) p->clipboard_atom = XInternAtom(dpy, "CLIPBOARD", False);
    XtOwnSelection(p->toplevel, p->clipboard_atom, CurrentTime, pdf_clip_convert, NULL, NULL);
    XtOwnSelection(p->toplevel, XA_PRIMARY, CurrentTime, pdf_clip_convert, NULL, NULL);

    const char *wl = getenv("WAYLAND_DISPLAY");
    if (wl && wl[0]) {
        int pfd[2];
        if (pipe(pfd) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[1]);
                dup2(pfd[0], STDIN_FILENO);
                close(pfd[0]);
                execlp("wl-copy", "wl-copy", (char *)NULL);
                _exit(127);
            }
            close(pfd[0]);
            if (pid > 0) {
                ssize_t wr = write(pfd[1], p->selected_text, strlen(p->selected_text));
                (void)wr;
                close(pfd[1]);
                int st = 0;
                waitpid(pid, &st, WNOHANG);
            } else {
                close(pfd[1]);
            }
        }
    }

    pdf_update_status(p, "Copied selected text to clipboard.");
}

static void pdf_run_search(CkPdfApp *p, const char *query)
{
    if (!p || !p->doc) return;
    ck_pdf_free_matches(p->matches);
    p->matches = NULL;
    p->match_count = 0;
    p->active_match = -1;
    snprintf(p->search_query, sizeof(p->search_query), "%s", query ? query : "");
    if (p->search_field) {
        char *cur = XmTextFieldGetString(p->search_field);
        if (!cur || strcmp(cur, p->search_query) != 0) {
            XmTextFieldSetString(p->search_field, p->search_query);
        }
        if (cur) XtFree(cur);
    }
    if (!p->search_query[0]) {
        pdf_redraw(p);
        pdf_update_status(p, NULL);
        return;
    }

    (void)ck_pdf_doc_search(p->doc, p->search_query, &p->matches, &p->match_count);
    if (p->match_count > 0) {
        p->active_match = 0;
        for (int i = 0; i < p->match_count; ++i) {
            if (p->matches[i].page_index >= p->page_index) {
                p->active_match = i;
                break;
            }
        }
        pdf_goto_page(p, p->matches[p->active_match].page_index);
    } else {
        pdf_redraw(p);
        pdf_update_status(p, "Phrase not found.");
    }
}

static void pdf_step_match(CkPdfApp *p, int delta)
{
    if (!p || p->match_count <= 0 || !p->matches) return;
    int idx = p->active_match + delta;
    if (idx >= p->match_count) idx = 0;
    if (idx < 0) idx = p->match_count - 1;
    p->active_match = idx;
    if (p->matches[idx].page_index != p->page_index) {
        pdf_goto_page(p, p->matches[idx].page_index);
    } else {
        pdf_redraw(p);
        pdf_update_status(p, NULL);
    }
}

/* --- Callbacks --- */
static void on_canvas_expose(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkPdfApp *p = (CkPdfApp *)client;
    pdf_update_scrollbars(p);
    pdf_redraw(p);
}

static void on_scroll(Widget w, XtPointer client, XtPointer call)
{
    CkPdfApp *p = (CkPdfApp *)client;
    XmScrollBarCallbackStruct *cbs = (XmScrollBarCallbackStruct *)call;
    if (!p || !cbs) return;
    if (w == p->hbar) p->scroll_x = cbs->value;
    else if (w == p->vbar) p->scroll_y = cbs->value;
    pdf_redraw(p);
    pdf_publish_state(p);
}

static void on_canvas_input(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    (void)w;
    (void)cont;
    CkPdfApp *p = (CkPdfApp *)client;
    if (!p || !ev) return;

    if (ev->type == ButtonPress) {
        if (ev->xbutton.button == Button4) {
            if (ev->xbutton.state & ControlMask) {
                p->fit_mode = PDF_FIT_CUSTOM;
                p->zoom = p->zoom * 1.2 < 4.0 ? p->zoom * 1.2 : 4.0;
                pdf_update_scrollbars(p);
                pdf_redraw(p);
                pdf_update_status(p, NULL);
            } else if (p->scroll_y > 0) {
                p->scroll_y -= 56;
                pdf_update_scrollbars(p);
                pdf_redraw(p);
            } else if (p->page_index > 0) {
                pdf_goto_page(p, p->page_index - 1);
            }
        } else if (ev->xbutton.button == Button5) {
            Dimension ch_d = 0;
            XtVaGetValues(p->canvas, XmNheight, &ch_d, NULL);
            int max_sy = (int)ceil(p->page_pt_h * p->zoom) + 24 - (int)ch_d;
            if (ev->xbutton.state & ControlMask) {
                p->fit_mode = PDF_FIT_CUSTOM;
                p->zoom = p->zoom / 1.2 > 0.2 ? p->zoom / 1.2 : 0.2;
                pdf_update_scrollbars(p);
                pdf_redraw(p);
                pdf_update_status(p, NULL);
            } else if (max_sy > 0 && p->scroll_y < max_sy) {
                p->scroll_y += 56;
                pdf_update_scrollbars(p);
                pdf_redraw(p);
            } else if (p->doc && p->page_index + 1 < p->page_count) {
                pdf_goto_page(p, p->page_index + 1);
            }
        } else if (ev->xbutton.button == Button1 && p->doc) {
            p->selecting_text = True;
            p->has_sel_rect = False;
            pdf_canvas_to_page_pt(p, ev->xbutton.x, ev->xbutton.y, &p->sel_x1, &p->sel_y1);
            p->sel_x2 = p->sel_x1;
            p->sel_y2 = p->sel_y1;
            pdf_redraw(p);
        }
    } else if (ev->type == MotionNotify) {
        if (p->selecting_text && p->doc) {
            pdf_canvas_to_page_pt(p, ev->xmotion.x, ev->xmotion.y, &p->sel_x2, &p->sel_y2);
            pdf_redraw(p);
        }
    } else if (ev->type == ButtonRelease) {
        if (p->selecting_text && ev->xbutton.button == Button1 && p->doc) {
            p->selecting_text = False;
            pdf_canvas_to_page_pt(p, ev->xbutton.x, ev->xbutton.y, &p->sel_x2, &p->sel_y2);
            if (fabs(p->sel_x2 - p->sel_x1) > 3.0 && fabs(p->sel_y2 - p->sel_y1) > 3.0) {
                p->has_sel_rect = True;
                double rect[4] = {p->sel_x1, p->sel_y1, p->sel_x2, p->sel_y2};
                free(p->selected_text);
                p->selected_text = ck_pdf_doc_get_text(p->doc, p->page_index, rect);
                pdf_redraw(p);
                pdf_update_status(p, (p->selected_text && p->selected_text[0])
                                         ? "Text selected (press Ctrl+C to copy)."
                                         : "Selection contains no extractable text.");
            } else {
                p->has_sel_rect = False;
                pdf_redraw(p);
            }
        }
    } else if (ev->type == KeyPress) {
        KeySym ks = XLookupKeysym(&ev->xkey, 0);
        if (ks == XK_Next || ks == XK_space) pdf_goto_page(p, p->page_index + 1);
        else if (ks == XK_Prior) pdf_goto_page(p, p->page_index - 1);
        else if (ks == XK_Home) pdf_goto_page(p, 0);
        else if (ks == XK_End && p->doc) pdf_goto_page(p, p->page_count - 1);
        else if (ks == XK_plus || ks == XK_equal) {
            p->fit_mode = PDF_FIT_CUSTOM;
            p->zoom *= 1.2;
            pdf_update_scrollbars(p);
            pdf_redraw(p);
            pdf_update_status(p, NULL);
        } else if (ks == XK_minus) {
            p->fit_mode = PDF_FIT_CUSTOM;
            p->zoom /= 1.2;
            pdf_update_scrollbars(p);
            pdf_redraw(p);
            pdf_update_status(p, NULL);
        } else if ((ks == XK_f || ks == XK_F) && (ev->xkey.state & ControlMask)) {
            if (p->search_field) XmProcessTraversal(p->search_field, XmTRAVERSE_CURRENT);
        } else if ((ks == XK_c || ks == XK_C) && (ev->xkey.state & ControlMask)) {
            pdf_copy_text_to_clipboard(p, p->selected_text);
        } else if (ks == XK_F3) {
            pdf_step_match(p, (ev->xkey.state & ShiftMask) ? -1 : 1);
        }
    }
}

static void on_outline_select(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    CkPdfApp *p = (CkPdfApp *)client;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call;
    if (!p || !cbs) return;
    int idx = cbs->item_position - 1;
    if (idx >= 0 && idx < p->outline_count) {
        pdf_goto_page(p, p->outline_items[idx].page_index);
    }
}

static void on_page_entry_activate(Widget w, XtPointer client, XtPointer call)
{
    (void)call;
    CkPdfApp *p = (CkPdfApp *)client;
    char *txt = XmTextFieldGetString(w);
    if (txt) {
        int pg = atoi(txt);
        XtFree(txt);
        if (pg >= 1) pdf_goto_page(p, pg - 1);
    }
}

static void on_search_activate(Widget w, XtPointer client, XtPointer call)
{
    (void)call;
    CkPdfApp *p = (CkPdfApp *)client;
    char *txt = XmTextFieldGetString(w);
    if (txt) {
        if (strcmp(txt, p->search_query) == 0 && p->match_count > 0) {
            pdf_step_match(p, 1);
        } else {
            pdf_run_search(p, txt);
        }
        XtFree(txt);
    }
}

static void on_open_ok(Widget w, XtPointer client, XtPointer call)
{
    CkPdfApp *p = (CkPdfApp *)client;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        pdf_open_file(p, path);
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_dialog_cancel(Widget w, XtPointer client, XtPointer call)
{
    (void)client;
    (void)call;
    XtUnmanageChild(w);
}

static void on_cmd_open(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkPdfApp *p = (CkPdfApp *)client;
    if (!p->open_dialog) {
        p->open_dialog = XmCreateFileSelectionDialog(p->toplevel, "pdfOpenDialog", NULL, 0);
        XmString title = XmStringCreateLocalized("Open PDF Document");
        XmString pat = XmStringCreateLocalized("*.pdf");
        XtVaSetValues(p->open_dialog, XmNdialogTitle, title, XmNpattern, pat, NULL);
        XmStringFree(title);
        XmStringFree(pat);
        Widget help = XmFileSelectionBoxGetChild(p->open_dialog, XmDIALOG_HELP_BUTTON);
        if (help) XtUnmanageChild(help);
        XtAddCallback(p->open_dialog, XmNokCallback, on_open_ok, p);
        XtAddCallback(p->open_dialog, XmNcancelCallback, on_dialog_cancel, p);
    }
    XtManageChild(p->open_dialog);
}

static void on_print_submit(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkPdfApp *p = (CkPdfApp *)client;
    if (!p || !p->doc || !p->current_path[0]) return;

    int copies = 1;
    if (p->print_copies_scale) XmScaleGetValue(p->print_copies_scale, &copies);

    const char *printer = "Default";
    int *pos_list = NULL;
    int pos_cnt = 0;
    if (p->print_list && XmListGetSelectedPos(p->print_list, &pos_list, &pos_cnt) && pos_cnt > 0) {
        int idx = pos_list[0] - 1;
        if (idx >= 0 && idx < p->printer_count) printer = p->printer_names[idx];
        XtFree((char *)pos_list);
    }

    if (p->print_dialog) XtUnmanageChild(p->print_dialog);
    char err[256] = {0};
    if (ck_pdf_print_file(p->current_path, printer, copies, err, sizeof(err)) == 0) {
        pdf_update_status(p, "Sent document to printer.");
    } else {
        pdf_update_status(p, err[0] ? err : "Print failed.");
    }
}

static void on_cmd_print(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkPdfApp *p = (CkPdfApp *)client;
    if (!p->doc) {
        pdf_update_status(p, "Open a PDF document before printing.");
        return;
    }

    if (!p->print_dialog) {
        Widget dlg = XmCreateFormDialog(p->toplevel, "pdfPrintDialog", NULL, 0);
        XmString title = XmStringCreateLocalized("Print PDF Document");
        XtVaSetValues(dlg, XmNdialogTitle, title, XmNautoUnmanage, False,
                      XmNmarginWidth, 12, XmNmarginHeight, 12, XmNwidth, 360, NULL);
        XmStringFree(title);

        XmString plbl = XmStringCreateLocalized("CUPS Printer Queue:");
        Widget lbl = XtVaCreateManagedWidget("printLbl", xmLabelGadgetClass, dlg,
                                             XmNlabelString, plbl,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             NULL);
        XmStringFree(plbl);

        p->print_list = XmCreateScrolledList(dlg, "printerList", NULL, 0);
        XtVaSetValues(p->print_list, XmNvisibleItemCount, 5, XmNselectionPolicy, XmSINGLE_SELECT, NULL);
        XtVaSetValues(XtParent(p->print_list),
                      XmNtopAttachment, XmATTACH_WIDGET,
                      XmNtopWidget, lbl,
                      XmNtopOffset, 4,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      NULL);
        XtManageChild(p->print_list);

        XmString clbl = XmStringCreateLocalized("Copies:");
        p->print_copies_scale = XtVaCreateManagedWidget(
            "copiesScale", xmScaleWidgetClass, dlg,
            XmNtitleString, clbl,
            XmNorientation, XmHORIZONTAL,
            XmNminimum, 1,
            XmNmaximum, 20,
            XmNvalue, 1,
            XmNshowValue, True,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, XtParent(p->print_list),
            XmNtopOffset, 8,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL);
        XmStringFree(clbl);

        XmString scancel = XmStringCreateLocalized("Cancel");
        Widget bcancel = XtVaCreateManagedWidget(
            "printCancel", xmPushButtonGadgetClass, dlg,
            XmNlabelString, scancel,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, p->print_copies_scale,
            XmNtopOffset, 12,
            XmNrightAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_FORM,
            XmNmarginWidth, 10,
            NULL);
        XmStringFree(scancel);
        XtAddCallback(bcancel, XmNactivateCallback, on_dialog_cancel, p);

        XmString sprint = XmStringCreateLocalized("Print");
        Widget bprint = XtVaCreateManagedWidget(
            "printOk", xmPushButtonGadgetClass, dlg,
            XmNlabelString, sprint,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, p->print_copies_scale,
            XmNtopOffset, 12,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, bcancel,
            XmNrightOffset, 8,
            XmNbottomAttachment, XmATTACH_FORM,
            XmNmarginWidth, 14,
            NULL);
        XmStringFree(sprint);
        XtAddCallback(bprint, XmNactivateCallback, on_print_submit, p);

        p->print_dialog = dlg;
    }

    ck_pdf_free_printers(p->printer_names, p->printer_count);
    p->printer_names = NULL;
    p->printer_count = 0;
    (void)ck_pdf_list_cups_printers(&p->printer_names, &p->printer_count);

    XmListDeleteAllItems(p->print_list);
    for (int i = 0; i < p->printer_count; ++i) {
        XmString it = XmStringCreateLocalized(p->printer_names[i]);
        XmListAddItemUnselected(p->print_list, it, 0);
        XmStringFree(it);
    }
    if (p->printer_count > 0) XmListSelectPos(p->print_list, 1, False);

    XtManageChild(p->print_dialog);
}

static void on_cmd_prev_page(Widget w, XtPointer c, XtPointer call) { (void)w; (void)call; CkPdfApp *p = (CkPdfApp *)c; pdf_goto_page(p, p->page_index - 1); }
static void on_cmd_next_page(Widget w, XtPointer c, XtPointer call) { (void)w; (void)call; CkPdfApp *p = (CkPdfApp *)c; pdf_goto_page(p, p->page_index + 1); }
static void on_cmd_first_page(Widget w, XtPointer c, XtPointer call) { (void)w; (void)call; pdf_goto_page((CkPdfApp *)c, 0); }
static void on_cmd_last_page(Widget w, XtPointer c, XtPointer call) { (void)w; (void)call; CkPdfApp *p = (CkPdfApp *)c; if (p->doc) pdf_goto_page(p, p->page_count - 1); }

static void on_cmd_zoom_in(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    p->fit_mode = PDF_FIT_CUSTOM;
    if (p->zoom * 1.2 <= 4.0) p->zoom *= 1.2;
    pdf_update_scrollbars(p);
    pdf_redraw(p);
    pdf_update_status(p, NULL);
}

static void on_cmd_zoom_out(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    p->fit_mode = PDF_FIT_CUSTOM;
    if (p->zoom / 1.2 >= 0.2) p->zoom /= 1.2;
    pdf_update_scrollbars(p);
    pdf_redraw(p);
    pdf_update_status(p, NULL);
}

static void on_cmd_fit_width(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    p->fit_mode = PDF_FIT_WIDTH;
    pdf_update_scrollbars(p);
    pdf_redraw(p);
    pdf_update_status(p, NULL);
}

static void on_cmd_fit_page(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    p->fit_mode = PDF_FIT_PAGE;
    pdf_update_scrollbars(p);
    pdf_redraw(p);
    pdf_update_status(p, NULL);
}

static void on_cmd_zoom_100(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    p->fit_mode = PDF_FIT_CUSTOM;
    p->zoom = 1.0;
    pdf_update_scrollbars(p);
    pdf_redraw(p);
    pdf_update_status(p, NULL);
}

static void on_cmd_toggle_outline(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    pdf_set_outline_visible(p, p->outline_visible ? False : True);
}

static void on_cmd_focus_find(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    if (p->search_field) XmProcessTraversal(p->search_field, XmTRAVERSE_CURRENT);
}

static void on_cmd_find_next(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    if (p->match_count == 0 && p->search_field) {
        on_search_activate(p->search_field, p, NULL);
        return;
    }
    pdf_step_match(p, 1);
}

static void on_cmd_find_prev(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    pdf_step_match((CkPdfApp *)c, -1);
}

static void on_cmd_copy_sel(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    pdf_copy_text_to_clipboard(p, p->selected_text);
}

static void on_cmd_copy_page(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    if (!p->doc) return;
    char *txt = ck_pdf_doc_get_text(p->doc, p->page_index, NULL);
    if (txt) {
        free(p->selected_text);
        p->selected_text = txt;
        pdf_copy_text_to_clipboard(p, p->selected_text);
    }
}

static void on_about_destroy(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    ((CkPdfApp *)c)->about_shell = NULL;
}

static void on_cmd_about(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    if (p->about_shell && XtIsWidget(p->about_shell)) {
        XtPopup(p->about_shell, XtGrabNone);
        return;
    }
    Widget shell = NULL;
    Widget nb = about_dialog_build(p->toplevel, "about_ck_pdf", "About PDF Viewer", &shell);
    if (!nb || !shell) return;
    about_add_standard_pages(nb, 1, "PDF Viewer", "CK-Core PDF Viewer",
                             "Lightweight Motif + Poppler document viewer", True);
    XtAddCallback(shell, XmNdestroyCallback, on_about_destroy, p);
    p->about_shell = shell;
    XtPopup(shell, XtGrabNone);
}

static void on_cmd_exit(Widget w, XtPointer c, XtPointer call)
{
    (void)w; (void)call;
    XtAppSetExitFlag(((CkPdfApp *)c)->app);
}

static void on_wm_save(Widget w, XtPointer c, XtPointer call)
{
    (void)call;
    CkPdfApp *p = (CkPdfApp *)c;
    if (!p || !p->session_data) return;
    session_capture_geometry(w, p->session_data, "x", "y", "w", "h");
    if (p->current_path[0]) {
        session_data_set(p->session_data, "file_path", p->current_path);
    }
    session_data_set_int(p->session_data, "page_index", p->page_index);
    session_data_set_int(p->session_data, "fit_mode", (int)p->fit_mode);
    session_data_set_int(p->session_data, "zoom_pct", (int)(p->zoom * 100.0 + 0.5));
    session_data_set_int(p->session_data, "outline_visible", p->outline_visible ? 1 : 0);
    session_data_set_int(p->session_data, "outline_width", p->outline_width >= 110 ? p->outline_width : 220);
    session_save(w, p->session_data, p->exec_path);
}

static void on_property_notify(Widget w, XtPointer c, XEvent *ev, Boolean *cont)
{
    (void)cont;
    if (!ev || ev->type != PropertyNotify || ev->xproperty.state != PropertyNewValue) return;
    CkPdfApp *p = (CkPdfApp *)c;
    Display *dpy = XtDisplay(w);
    if (p->ipc_atom == None) p->ipc_atom = XInternAtom(dpy, "_CK_PDF_IPC", False);
    if (ev->xproperty.atom != p->ipc_atom) return;

    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, after = 0;
    unsigned char *prop = NULL;
    if (XGetWindowProperty(dpy, XtWindow(w), p->ipc_atom, 0, 512, True,
                           AnyPropertyType, &actual, &fmt, &nitems, &after, &prop) != Success || !prop) {
        return;
    }
    char cmd[PATH_MAX + 64];
    size_t clen = nitems < sizeof(cmd) - 1 ? (size_t)nitems : sizeof(cmd) - 1;
    memcpy(cmd, prop, clen);
    cmd[clen] = '\0';
    XFree(prop);

    if (strncmp(cmd, "OPEN ", 5) == 0) {
        pdf_open_file(p, cmd + 5);
    } else if (strncmp(cmd, "GOTO_PAGE ", 10) == 0) {
        pdf_goto_page(p, atoi(cmd + 10) - 1);
    } else if (strcmp(cmd, "NEXT_PAGE") == 0) {
        pdf_goto_page(p, p->page_index + 1);
    } else if (strcmp(cmd, "PREV_PAGE") == 0) {
        pdf_goto_page(p, p->page_index - 1);
    } else if (strcmp(cmd, "ZOOM_IN") == 0) {
        on_cmd_zoom_in(NULL, p, NULL);
    } else if (strcmp(cmd, "ZOOM_OUT") == 0) {
        on_cmd_zoom_out(NULL, p, NULL);
    } else if (strcmp(cmd, "FIT_WIDTH") == 0) {
        on_cmd_fit_width(NULL, p, NULL);
    } else if (strcmp(cmd, "FIT_PAGE") == 0) {
        on_cmd_fit_page(NULL, p, NULL);
    } else if (strncmp(cmd, "SCROLL_Y ", 9) == 0) {
        p->scroll_y = atoi(cmd + 9);
        pdf_update_scrollbars(p);
        pdf_redraw(p);
        pdf_publish_state(p);
    } else if (strcmp(cmd, "TOGGLE_OUTLINE") == 0) {
        on_cmd_toggle_outline(NULL, p, NULL);
    } else if (strncmp(cmd, "SET_OUTLINE_WIDTH ", 18) == 0) {
        pdf_set_outline_width(p, atoi(cmd + 18));
    } else if (strncmp(cmd, "FIND ", 5) == 0) {
        pdf_run_search(p, cmd + 5);
    } else if (strcmp(cmd, "FIND_NEXT") == 0) {
        pdf_step_match(p, 1);
    } else if (strcmp(cmd, "FIND_PREV") == 0) {
        pdf_step_match(p, -1);
    } else if (strcmp(cmd, "SELECT_PAGE_TEXT") == 0) {
        on_cmd_copy_page(NULL, p, NULL);
    } else if (strcmp(cmd, "COPY_SELECTION") == 0) {
        on_cmd_copy_sel(NULL, p, NULL);
    } else if (strncmp(cmd, "PRINT ", 6) == 0) {
        char err[256] = {0};
        if (ck_pdf_print_file(p->current_path, cmd + 6, 1, err, sizeof(err)) == 0) {
            pdf_update_status(p, "Sent document to printer.");
        } else {
            pdf_update_status(p, err);
        }
    }
}

static Widget add_menu_btn(Widget menu, const char *name, const char *label,
                           const char *accel, const char *accel_text,
                           XtCallbackProc cb, XtPointer client)
{
    XmString xms = XmStringCreateLocalized((String)label);
    Widget btn = XtVaCreateManagedWidget(name, xmPushButtonGadgetClass, menu,
                                         XmNlabelString, xms, NULL);
    XmStringFree(xms);
    if (accel && accel_text) {
        XmString acc = XmStringCreateLocalized((String)accel_text);
        XtVaSetValues(btn, XmNaccelerator, accel, XmNacceleratorText, acc, NULL);
        XmStringFree(acc);
    }
    if (cb) XtAddCallback(btn, XmNactivateCallback, cb, client);
    return btn;
}

static Widget add_tool_btn(Widget bar, const char *name, const char *label,
                           const char *icon_name, const char *tooltip,
                           XtCallbackProc cb, XtPointer client)
{
    XmString xms = XmStringCreateLocalized((String)label);
    Widget btn = XtVaCreateManagedWidget(name, xmPushButtonWidgetClass, bar,
                                         XmNlabelString, xms,
                                         XmNmarginWidth, 5,
                                         XmNmarginHeight, 3,
                                         NULL);
    XmStringFree(xms);
    if (icon_name && icon_name[0]) {
        (void)ck_toolbar_apply_icon(btn, icon_name, tooltip ? tooltip : label, 24);
    }
    if (cb) XtAddCallback(btn, XmNactivateCallback, cb, client);
    return btn;
}

static void build_ui(CkPdfApp *p)
{
    XtVaSetValues(p->toplevel,
                  XmNtitle, "PDF Viewer",
                  XmNiconName, "PDF Viewer",
                  XmNwidth, 880,
                  XmNheight, 640,
                  NULL);

    p->main_form = XmCreateForm(p->toplevel, "pdfMainForm", NULL, 0);
    XtManageChild(p->main_form);

    Widget mbar = XmCreateMenuBar(p->main_form, "pdfMenuBar", NULL, 0);
    XtVaSetValues(mbar,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(mbar);

    /* File */
    Widget file_menu = XmCreatePulldownMenu(mbar, "fileMenu", NULL, 0);
    XmString s_file = XmStringCreateLocalized("File");
    XtVaCreateManagedWidget("fileCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_file, XmNsubMenuId, file_menu, NULL);
    XmStringFree(s_file);
    add_menu_btn(file_menu, "open", "Open...", "Ctrl<Key>o", "Ctrl+O", on_cmd_open, p);
    add_menu_btn(file_menu, "print", "Print...", "Ctrl<Key>p", "Ctrl+P", on_cmd_print, p);
    XtVaCreateManagedWidget("fsep", xmSeparatorGadgetClass, file_menu, NULL);
    add_menu_btn(file_menu, "exit", "Exit", "Ctrl<Key>q", "Ctrl+Q", on_cmd_exit, p);

    /* Edit */
    Widget edit_menu = XmCreatePulldownMenu(mbar, "editMenu", NULL, 0);
    XmString s_edit = XmStringCreateLocalized("Edit");
    XtVaCreateManagedWidget("editCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_edit, XmNsubMenuId, edit_menu, NULL);
    XmStringFree(s_edit);
    add_menu_btn(edit_menu, "copySel", "Copy Selected Text", "Ctrl<Key>c", "Ctrl+C", on_cmd_copy_sel, p);
    add_menu_btn(edit_menu, "copyPage", "Copy Whole Page Text", NULL, NULL, on_cmd_copy_page, p);
    XtVaCreateManagedWidget("esep", xmSeparatorGadgetClass, edit_menu, NULL);
    add_menu_btn(edit_menu, "find", "Find in Document...", "Ctrl<Key>f", "Ctrl+F", on_cmd_focus_find, p);
    add_menu_btn(edit_menu, "findNext", "Find Next", "<Key>F3", "F3", on_cmd_find_next, p);
    add_menu_btn(edit_menu, "findPrev", "Find Previous", "Shift<Key>F3", "Shift+F3", on_cmd_find_prev, p);

    /* View */
    Widget view_menu = XmCreatePulldownMenu(mbar, "viewMenu", NULL, 0);
    XmString s_view = XmStringCreateLocalized("View");
    XtVaCreateManagedWidget("viewCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_view, XmNsubMenuId, view_menu, NULL);
    XmStringFree(s_view);
    XmString s_out = XmStringCreateLocalized("Show Document Outline");
    p->outline_toggle_btn = XtVaCreateManagedWidget("outlineToggle", xmToggleButtonGadgetClass, view_menu,
                                                    XmNlabelString, s_out, XmNset, False, NULL);
    XmStringFree(s_out);
    XtAddCallback(p->outline_toggle_btn, XmNvalueChangedCallback, on_cmd_toggle_outline, p);
    XtVaCreateManagedWidget("vsep1", xmSeparatorGadgetClass, view_menu, NULL);
    add_menu_btn(view_menu, "zoomIn", "Zoom In", NULL, "+", on_cmd_zoom_in, p);
    add_menu_btn(view_menu, "zoomOut", "Zoom Out", NULL, "-", on_cmd_zoom_out, p);
    add_menu_btn(view_menu, "fitWidth", "Fit Page Width", NULL, "W", on_cmd_fit_width, p);
    add_menu_btn(view_menu, "fitPage", "Fit Whole Page", NULL, "F", on_cmd_fit_page, p);
    add_menu_btn(view_menu, "zoom100", "Actual Size (100%)", NULL, "1", on_cmd_zoom_100, p);
    XtVaCreateManagedWidget("vsep2", xmSeparatorGadgetClass, view_menu, NULL);
    add_menu_btn(view_menu, "prevPage", "Previous Page", "<Key>Prior", "PgUp", on_cmd_prev_page, p);
    add_menu_btn(view_menu, "nextPage", "Next Page", "<Key>Next", "PgDn", on_cmd_next_page, p);
    add_menu_btn(view_menu, "firstPage", "First Page", "<Key>Home", "Home", on_cmd_first_page, p);
    add_menu_btn(view_menu, "lastPage", "Last Page", "<Key>End", "End", on_cmd_last_page, p);

    /* Help */
    Widget help_menu = XmCreatePulldownMenu(mbar, "helpMenu", NULL, 0);
    XmString s_help = XmStringCreateLocalized("Help");
    Widget hcas = XtVaCreateManagedWidget("helpCascade", xmCascadeButtonGadgetClass, mbar,
                                          XmNlabelString, s_help, XmNsubMenuId, help_menu, NULL);
    XmStringFree(s_help);
    XtVaSetValues(mbar, XmNmenuHelpWidget, hcas, NULL);
    add_menu_btn(help_menu, "about", "About", NULL, NULL, on_cmd_about, p);

    /* Toolbar */
    Widget tframe = XmCreateFrame(p->main_form, "toolbarFrame", NULL, 0);
    XtVaSetValues(tframe,
                  XmNshadowType, XmSHADOW_ETCHED_OUT,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, mbar,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(tframe);

    Widget tbar = XmCreateRowColumn(tframe, "toolbar", NULL, 0);
    XtVaSetValues(tbar,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNadjustLast, False,
                  XmNspacing, 2,
                  XmNmarginWidth, 4,
                  XmNmarginHeight, 2,
                  NULL);
    add_tool_btn(tbar, "tbOpen", "Open", "document-open", "Open PDF Document (Ctrl+O)", on_cmd_open, p);
    add_tool_btn(tbar, "tbPrint", "Print", "document-print", "Print Document (Ctrl+P)", on_cmd_print, p);
    add_tool_btn(tbar, "tbOutline", "Outline", "sidebar-outline", "Show / Hide Document Outline", on_cmd_toggle_outline, p);
    add_tool_btn(tbar, "tbPrev", "<", "go-previous", "Previous Page (PgUp)", on_cmd_prev_page, p);

    p->page_field = XtVaCreateManagedWidget("pageField", xmTextFieldWidgetClass, tbar,
                                            XmNcolumns, 3, XmNvalue, "0", NULL);
    XtAddCallback(p->page_field, XmNactivateCallback, on_page_entry_activate, p);

    XmString stot = XmStringCreateLocalized("/ 0");
    p->page_total_label = XtVaCreateManagedWidget("pageTotal", xmLabelGadgetClass, tbar,
                                                  XmNlabelString, stot, NULL);
    XmStringFree(stot);

    add_tool_btn(tbar, "tbNext", ">", "go-next", "Next Page (PgDn)", on_cmd_next_page, p);
    add_tool_btn(tbar, "tbZOut", "Zoom -", "zoom-out", "Zoom Out (-)", on_cmd_zoom_out, p);
    add_tool_btn(tbar, "tbZIn", "Zoom +", "zoom-in", "Zoom In (+)", on_cmd_zoom_in, p);
    add_tool_btn(tbar, "tbFitW", "Fit W", "zoom-fit-width", "Fit Page Width (W)", on_cmd_fit_width, p);
    add_tool_btn(tbar, "tbFitP", "Fit P", "zoom-fit-page", "Fit Whole Page (F)", on_cmd_fit_page, p);

    XmString sfind = XmStringCreateLocalized("Find:");
    XtVaCreateManagedWidget("findLbl", xmLabelGadgetClass, tbar, XmNlabelString, sfind, NULL);
    XmStringFree(sfind);

    p->search_field = XtVaCreateManagedWidget("searchField", xmTextFieldWidgetClass, tbar,
                                              XmNcolumns, 9, NULL);
    XtAddCallback(p->search_field, XmNactivateCallback, on_search_activate, p);
    add_tool_btn(tbar, "tbFindPrev", "<", "find-previous", "Find Previous Match (Shift+F3)", on_cmd_find_prev, p);
    add_tool_btn(tbar, "tbFindNext", ">", "find-next", "Find Next Match (F3)", on_cmd_find_next, p);
    XtManageChild(tbar);

    /* Status bar */
    Widget sframe = XmCreateFrame(p->main_form, "statusFrame", NULL, 0);
    XtVaSetValues(sframe,
                  XmNshadowType, XmSHADOW_IN,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 6,
                  XmNrightOffset, 6,
                  XmNbottomOffset, 6,
                  NULL);
    XtManageChild(sframe);
    p->status_label = XtVaCreateManagedWidget("statusLabel", xmLabelGadgetClass, sframe,
                                              XmNalignment, XmALIGNMENT_BEGINNING,
                                              XmNmarginWidth, 6,
                                              XmNmarginHeight, 3,
                                              XmNrecomputeSize, False,
                                              NULL);

    /* Horizontal resizable split pane between Outline sidebar and Page canvas */
    p->split_paned = XtVaCreateManagedWidget(
        "pdfSplitPaned", xmPanedWidgetClass, p->main_form,
        XmNorientation, XmHORIZONTAL,
        XmNmarginWidth, 0,
        XmNmarginHeight, 0,
        XmNspacing, 10,
        XmNsashWidth, 8,
        XmNsashHeight, 22,
        XmNsashIndent, -12,
        XmNseparatorOn, True,
        XmNrefigureMode, True,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, tframe,
        XmNbottomAttachment, XmATTACH_WIDGET,
        XmNbottomWidget, sframe,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNtopOffset, 4,
        XmNbottomOffset, 4,
        XmNleftOffset, 6,
        XmNrightOffset, 6,
        NULL);

    /* Collapsible & sash-resizable left Outline sidebar */
    p->outline_frame = XmCreateFrame(p->split_paned, "outlineFrame", NULL, 0);
    XtVaSetValues(p->outline_frame,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  XmNpaneMinimum, 110,
                  XmNpaneMaximum, 650,
                  XmNpreferredPaneSize, (Dimension)(p->outline_width >= 110 ? p->outline_width : 220),
                  XmNskipAdjust, True,
                  XmNallowResize, True,
                  XmNshowSash, True,
                  XmNwidth, (Dimension)(p->outline_width >= 110 ? p->outline_width : 220),
                  NULL);
    XtAddEventHandler(p->outline_frame, StructureNotifyMask, False, on_outline_configure, p);

    Widget oform = XmCreateForm(p->outline_frame, "outlineForm", NULL, 0);
    XtManageChild(oform);
    XmString otitle = XmStringCreateLocalized("Contents");
    Widget olbl = XtVaCreateManagedWidget("outlineTitle", xmLabelGadgetClass, oform,
                                          XmNlabelString, otitle,
                                          XmNalignment, XmALIGNMENT_BEGINNING,
                                          XmNtopAttachment, XmATTACH_FORM,
                                          XmNleftAttachment, XmATTACH_FORM,
                                          XmNrightAttachment, XmATTACH_FORM,
                                          XmNmarginWidth, 6,
                                          XmNmarginHeight, 4,
                                          NULL);
    XmStringFree(otitle);

    p->outline_list = XmCreateScrolledList(oform, "outlineList", NULL, 0);
    XtVaSetValues(p->outline_list, XmNselectionPolicy, XmBROWSE_SELECT, NULL);
    XtVaSetValues(XtParent(p->outline_list),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, olbl,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtAddCallback(p->outline_list, XmNbrowseSelectionCallback, on_outline_select, p);
    XtManageChild(p->outline_list);

    /* Page canvas area */
    p->view_form = XmCreateForm(p->split_paned, "pdfViewForm", NULL, 0);
    XtVaSetValues(p->view_form,
                  XmNpaneMinimum, 220,
                  XmNpaneMaximum, 8192,
                  XmNskipAdjust, False,
                  XmNallowResize, True,
                  XmNshowSash, False,
                  NULL);
    XtManageChild(p->view_form);

    p->vbar = XtVaCreateManagedWidget("vScroll", xmScrollBarWidgetClass, p->view_form,
                                      XmNorientation, XmVERTICAL,
                                      XmNrightAttachment, XmATTACH_FORM,
                                      XmNtopAttachment, XmATTACH_FORM,
                                      XmNbottomAttachment, XmATTACH_FORM,
                                      XmNbottomOffset, 18,
                                      XmNwidth, 18,
                                      NULL);
    p->hbar = XtVaCreateManagedWidget("hScroll", xmScrollBarWidgetClass, p->view_form,
                                      XmNorientation, XmHORIZONTAL,
                                      XmNleftAttachment, XmATTACH_FORM,
                                      XmNrightAttachment, XmATTACH_FORM,
                                      XmNrightOffset, 18,
                                      XmNbottomAttachment, XmATTACH_FORM,
                                      XmNheight, 18,
                                      NULL);
    XtAddCallback(p->hbar, XmNvalueChangedCallback, on_scroll, p);
    XtAddCallback(p->hbar, XmNdragCallback, on_scroll, p);
    XtAddCallback(p->vbar, XmNvalueChangedCallback, on_scroll, p);
    XtAddCallback(p->vbar, XmNdragCallback, on_scroll, p);

    Widget cframe = XmCreateFrame(p->view_form, "pdfCanvasFrame", NULL, 0);
    XtVaSetValues(cframe,
                  XmNshadowType, XmSHADOW_IN,
                  XmNshadowThickness, 2,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_WIDGET,
                  XmNrightWidget, p->vbar,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, p->hbar,
                  NULL);
    XtManageChild(cframe);

    p->canvas = XtVaCreateManagedWidget("pdfCanvas", xmDrawingAreaWidgetClass, cframe,
                                        XmNtraversalOn, True,
                                        NULL);
    XtAddCallback(p->canvas, XmNexposeCallback, on_canvas_expose, p);
    XtAddCallback(p->canvas, XmNresizeCallback, on_canvas_expose, p);
    XtAddEventHandler(p->canvas,
                      ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask,
                      False, on_canvas_input, p);
    XtAddEventHandler(p->toplevel, PropertyChangeMask, False, on_property_notify, p);
}

int main(int argc, char *argv[])
{
    memset(&g_pdf, 0, sizeof(g_pdf));
    g_pdf.zoom = 1.0;
    g_pdf.fit_mode = PDF_FIT_WIDTH;
    g_pdf.outline_width = 220;
    g_pdf.rendered_page_index = -1;
    g_pdf.active_match = -1;
    init_exec_path(&g_pdf, argv[0]);

    XtSetLanguageProc(NULL, NULL, NULL);
    char *session_id = session_parse_argument(&argc, argv);
    g_pdf.session_data = session_data_create(session_id);
    free(session_id);

    g_pdf.toplevel = XtVaAppInitialize(&g_pdf.app, "CkPdf", NULL, 0, &argc, argv, NULL, NULL);
    DtInitialize(XtDisplay(g_pdf.toplevel), g_pdf.toplevel, "ck-pdf", "CkPdf");
    about_set_window_icon_ck_core(g_pdf.toplevel);
    g_pdf.wl_surf = ck_pdf_wayland_surface_create();

    const char *initial_file = (argc > 1 && argv[1] && argv[1][0] != '-') ? argv[1] : NULL;
    Boolean loaded_session = False;
    if (g_pdf.session_data && session_load(g_pdf.toplevel, g_pdf.session_data)) {
        loaded_session = True;
        session_apply_geometry(g_pdf.toplevel, g_pdf.session_data, "x", "y", "w", "h");
        if (session_data_has(g_pdf.session_data, "outline_width")) {
            int ow = session_data_get_int(g_pdf.session_data, "outline_width", 220);
            if (ow >= 110 && ow <= 650) g_pdf.outline_width = ow;
        }
        if (!initial_file) {
            initial_file = session_data_get(g_pdf.session_data, "file_path");
        }
    }

    build_ui(&g_pdf);

    Atom wm_del = XmInternAtom(XtDisplay(g_pdf.toplevel), "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_pdf.toplevel, wm_del, on_cmd_exit, &g_pdf);
    XmActivateWMProtocol(g_pdf.toplevel, wm_del);

    Atom wm_save = XmInternAtom(XtDisplay(g_pdf.toplevel), "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(g_pdf.toplevel, wm_save, on_wm_save, &g_pdf);
    XmActivateWMProtocol(g_pdf.toplevel, wm_save);

    XtRealizeWidget(g_pdf.toplevel);
    if (initial_file && initial_file[0]) {
        if (pdf_open_file(&g_pdf, initial_file) && loaded_session) {
            if (session_data_has(g_pdf.session_data, "fit_mode")) {
                g_pdf.fit_mode = (PdfFitMode)session_data_get_int(g_pdf.session_data, "fit_mode", 0);
                int zpct = session_data_get_int(g_pdf.session_data, "zoom_pct", 100);
                if (g_pdf.fit_mode == PDF_FIT_CUSTOM) g_pdf.zoom = (double)zpct / 100.0;
            }
            if (session_data_has(g_pdf.session_data, "outline_visible")) {
                pdf_set_outline_visible(&g_pdf, session_data_get_int(g_pdf.session_data, "outline_visible", 0) != 0);
            }
            if (session_data_has(g_pdf.session_data, "outline_width")) {
                int ow = session_data_get_int(g_pdf.session_data, "outline_width", 220);
                if (ow >= 110 && ow <= 650) pdf_set_outline_width(&g_pdf, ow);
            }
            int saved_page = session_data_get_int(g_pdf.session_data, "page_index", 0);
            pdf_goto_page(&g_pdf, saved_page);
        }
    } else {
        pdf_update_status(&g_pdf, "Ready.");
    }

    XtAppMainLoop(g_pdf.app);

    pdf_invalidate_render(&g_pdf);
    ck_pdf_wayland_surface_destroy(g_pdf.wl_surf);
    g_pdf.wl_surf = NULL;
    ck_pdf_free_outline(g_pdf.outline_items);
    ck_pdf_free_matches(g_pdf.matches);
    ck_pdf_free_printers(g_pdf.printer_names, g_pdf.printer_count);
    free(g_pdf.selected_text);
    ck_pdf_doc_close(g_pdf.doc);
    session_data_free(g_pdf.session_data);
    return 0;
}
