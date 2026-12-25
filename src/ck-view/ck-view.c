#include "ck-view.h"
#include "ck-view-wayland.h"
#include "../shared/about_dialog.h"
#include "../shared/session_utils.h"
#include "../shared/toolbar_icons.h"

#include <Dt/Dt.h>
#include <Dt/Session.h>
#include <Dt/Wsm.h>
#include <X11/Intrinsic.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <Xm/CascadeBG.h>
#include <Xm/DockLayout.h>
#include <Xm/DrawingA.h>
#include <Xm/FileSB.h>
#include <Xm/FlexLayout.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/LabelG.h>
#include <Xm/LabeledScale.h>
#include <Xm/OverlayLayout.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/RowColumn.h>
#include <Xm/ScrollBar.h>
#include <Xm/SeparatoG.h>
#include <Xm/ToggleBG.h>
#include <Xm/Xm.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    XtAppContext app;
    Widget toplevel;
    Widget main_form;
    Widget toolbar_frame;
    Widget toolbar;
    Widget overlay;
    Widget canvas;
    Widget zoom_badge;
    Widget hbar;
    Widget vbar;
    Widget status_label;
    Widget zoom_scale;
    Widget about_shell;
    Widget open_dialog;
    Widget save_dialog;
    Dimension last_toolbar_h;
    Boolean syncing_zoom_scale;
    Boolean badge_visible;
    int last_scale_pct;
    char last_badge_text[128];

    CkViewImage current_img;
    CkViewImage original_img;
    cairo_surface_t *cairo_img;
    unsigned char *cairo_argb_buf;
    CkViewWaylandSurface *wl_surface;

    char current_path[PATH_MAX];
    char last_backdrop_path[PATH_MAX];
    char status_text[512];
    char **folder_paths;
    int folder_count;
    int folder_index;

    double zoom;
    Boolean fit_mode;
    Boolean checkerboard;
    Boolean modified;
    int scroll_x;
    int scroll_y;

    Boolean dragging_crop;
    Boolean has_crop_rect;
    int crop_start_ix, crop_start_iy;
    int crop_end_ix, crop_end_iy;

    Boolean panning;
    int pan_last_x, pan_last_y;

    unsigned char *clipboard_png;
    size_t clipboard_png_len;

    SessionData *session_data;
    char exec_path[PATH_MAX];

    Atom state_atom;
    Atom ipc_atom;
    Atom utf8_atom;
    Atom clipboard_atom;
    Atom targets_atom;
    Atom png_atom;
} CkViewApp;

static CkViewApp g_app;

static void view_publish_state(CkViewApp *v);
static void view_redraw(CkViewApp *v);
static void view_update_scrollbars(CkViewApp *v);
static void view_sync_zoom_controls(CkViewApp *v);
static void view_update_status_bar(CkViewApp *v, const char *msg);
static Boolean view_load_file(CkViewApp *v, const char *path);
static void view_set_zoom(CkViewApp *v, double new_zoom, Boolean fit);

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

static void init_exec_path(CkViewApp *v, const char *argv0)
{
    ssize_t len = readlink("/proc/self/exe", v->exec_path, sizeof(v->exec_path) - 1);
    if (len > 0) {
        v->exec_path[len] = '\0';
        return;
    }
    snprintf(v->exec_path, sizeof(v->exec_path), "%s", (argv0 && argv0[0]) ? argv0 : "ck-view");
}

static void view_rebuild_cairo_surface(CkViewApp *v)
{
    if (v->cairo_img) {
        cairo_surface_destroy(v->cairo_img);
        v->cairo_img = NULL;
    }
    free(v->cairo_argb_buf);
    v->cairo_argb_buf = NULL;

    if (!v->current_img.rgba || v->current_img.width <= 0 || v->current_img.height <= 0) {
        return;
    }

    int w = v->current_img.width;
    int h = v->current_img.height;
    int stride = cairo_format_stride_for_width(CAIRO_FORMAT_ARGB32, w);
    unsigned char *buf = (unsigned char *)calloc(1, (size_t)stride * (size_t)h);
    if (!buf) return;

    for (int y = 0; y < h; ++y) {
        const unsigned char *src = v->current_img.rgba + (size_t)y * (size_t)w * 4U;
        uint32_t *dst = (uint32_t *)(buf + y * stride);
        for (int x = 0; x < w; ++x) {
            unsigned int r = src[x * 4 + 0];
            unsigned int g = src[x * 4 + 1];
            unsigned int b = src[x * 4 + 2];
            unsigned int a = src[x * 4 + 3];
            unsigned int pr = (r * a + 127U) / 255U;
            unsigned int pg = (g * a + 127U) / 255U;
            unsigned int pb = (b * a + 127U) / 255U;
            dst[x] = (a << 24) | (pr << 16) | (pg << 8) | pb;
        }
    }

    v->cairo_argb_buf = buf;
    v->cairo_img = cairo_image_surface_create_for_data(buf, CAIRO_FORMAT_ARGB32, w, h, stride);
}

static void view_compute_effective_zoom(CkViewApp *v, int cw, int ch)
{
    if (!v->current_img.rgba || v->current_img.width <= 0 || v->current_img.height <= 0) return;
    if (v->fit_mode && cw > 16 && ch > 16) {
        double zx = (double)(cw - 16) / (double)v->current_img.width;
        double zy = (double)(ch - 16) / (double)v->current_img.height;
        double z = zx < zy ? zx : zy;
        if (z > 1.0) z = 1.0; /* fit shrinks oversized images without blurring tiny icons */
        if (z < 0.02) z = 0.02;
        v->zoom = z;
    }
}

static void view_get_normalized_crop(const CkViewApp *v, int *ox, int *oy, int *ow, int *oh)
{
    int x0 = v->crop_start_ix < v->crop_end_ix ? v->crop_start_ix : v->crop_end_ix;
    int y0 = v->crop_start_iy < v->crop_end_iy ? v->crop_start_iy : v->crop_end_iy;
    int x1 = v->crop_start_ix > v->crop_end_ix ? v->crop_start_ix : v->crop_end_ix;
    int y1 = v->crop_start_iy > v->crop_end_iy ? v->crop_start_iy : v->crop_end_iy;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > v->current_img.width) x1 = v->current_img.width;
    if (y1 > v->current_img.height) y1 = v->current_img.height;
    *ox = x0;
    *oy = y0;
    *ow = x1 > x0 ? (x1 - x0) : 0;
    *oh = y1 > y0 ? (y1 - y0) : 0;
}

static void view_canvas_to_image_coords(CkViewApp *v, int cx, int cy, int *ix, int *iy)
{
    Dimension cw_d = 0, ch_d = 0;
    XtVaGetValues(v->canvas, XmNwidth, &cw_d, XmNheight, &ch_d, NULL);
    int cw = (int)cw_d, ch = (int)ch_d;
    double dw = (double)v->current_img.width * v->zoom;
    double dh = (double)v->current_img.height * v->zoom;
    double ox = dw < cw ? ((cw - dw) * 0.5) : -(double)v->scroll_x;
    double oy = dh < ch ? ((ch - dh) * 0.5) : -(double)v->scroll_y;
    int px = (int)floor(((double)cx - ox) / v->zoom);
    int py = (int)floor(((double)cy - oy) / v->zoom);
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    if (px > v->current_img.width) px = v->current_img.width;
    if (py > v->current_img.height) py = v->current_img.height;
    *ix = px;
    *iy = py;
}

static void view_update_scrollbars(CkViewApp *v)
{
    if (!v || !v->canvas || !v->hbar || !v->vbar) return;
    Dimension cw_d = 0, ch_d = 0;
    XtVaGetValues(v->canvas, XmNwidth, &cw_d, XmNheight, &ch_d, NULL);
    int cw = (int)cw_d > 0 ? (int)cw_d : 1;
    int ch = (int)ch_d > 0 ? (int)ch_d : 1;

    view_compute_effective_zoom(v, cw, ch);

    int dw = v->current_img.rgba ? (int)ceil(v->current_img.width * v->zoom) : cw;
    int dh = v->current_img.rgba ? (int)ceil(v->current_img.height * v->zoom) : ch;
    if (dw < cw) dw = cw;
    if (dh < ch) dh = ch;

    if (v->scroll_x > dw - cw) v->scroll_x = dw - cw;
    if (v->scroll_x < 0) v->scroll_x = 0;
    if (v->scroll_y > dh - ch) v->scroll_y = dh - ch;
    if (v->scroll_y < 0) v->scroll_y = 0;

    XtVaSetValues(v->hbar,
                  XmNminimum, 0,
                  XmNmaximum, dw,
                  XmNvalue, v->scroll_x,
                  XmNsliderSize, cw,
                  XmNincrement, 24,
                  XmNpageIncrement, cw,
                  NULL);

    XtVaSetValues(v->vbar,
                  XmNminimum, 0,
                  XmNmaximum, dh,
                  XmNvalue, v->scroll_y,
                  XmNsliderSize, ch,
                  XmNincrement, 24,
                  XmNpageIncrement, ch,
                  NULL);
}

static void view_draw_canvas_cairo(cairo_t *cr, int cw, int ch, void *user_data)
{
    CkViewApp *v = (CkViewApp *)user_data;
    if (!cr || !v) return;

    /* Neutral dark backdrop */
    cairo_set_source_rgb(cr, 0.16, 0.17, 0.19);
    cairo_paint(cr);

    if (v->cairo_img && v->current_img.width > 0 && v->current_img.height > 0) {
        double dw = (double)v->current_img.width * v->zoom;
        double dh = (double)v->current_img.height * v->zoom;
        double ox = dw < cw ? floor((cw - dw) * 0.5) : -(double)v->scroll_x;
        double oy = dh < ch ? floor((ch - dh) * 0.5) : -(double)v->scroll_y;

        if (v->checkerboard) {
            cairo_save(cr);
            cairo_rectangle(cr, ox, oy, dw, dh);
            cairo_clip(cr);
            int tile = 12;
            int start_tx = (int)floor(ox / tile);
            int end_tx = (int)ceil((ox + dw) / tile);
            int start_ty = (int)floor(oy / tile);
            int end_ty = (int)ceil((oy + dh) / tile);
            if (start_tx < 0) start_tx = 0;
            if (start_ty < 0) start_ty = 0;
            if (end_tx > cw / tile + 2) end_tx = cw / tile + 2;
            if (end_ty > ch / tile + 2) end_ty = ch / tile + 2;
            for (int ty = start_ty; ty < end_ty; ++ty) {
                for (int tx = start_tx; tx < end_tx; ++tx) {
                    double shade = ((tx + ty) & 1) ? 0.62 : 0.78;
                    cairo_set_source_rgb(cr, shade, shade, shade);
                    cairo_rectangle(cr, tx * tile, ty * tile, tile, tile);
                    cairo_fill(cr);
                }
            }
            cairo_restore(cr);
        }

        cairo_save(cr);
        cairo_translate(cr, ox, oy);
        cairo_scale(cr, v->zoom, v->zoom);
        cairo_set_source_surface(cr, v->cairo_img, 0.0, 0.0);
        cairo_pattern_set_filter(cairo_get_source(cr),
                                 v->zoom >= 3.0 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BILINEAR);
        cairo_paint(cr);
        cairo_restore(cr);

        /* Subtle border around image bounds */
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.55);
        cairo_set_line_width(cr, 1.0);
        cairo_rectangle(cr, ox + 0.5, oy + 0.5, dw, dh);
        cairo_stroke(cr);

        if (v->has_crop_rect || v->dragging_crop) {
            int rx = 0, ry = 0, rw = 0, rh = 0;
            view_get_normalized_crop(v, &rx, &ry, &rw, &rh);
            if (rw > 0 && rh > 0) {
                double sx = ox + rx * v->zoom;
                double sy = oy + ry * v->zoom;
                double sw = rw * v->zoom;
                double sh = rh * v->zoom;
                cairo_set_source_rgba(cr, 0.15, 0.65, 1.0, 0.22);
                cairo_rectangle(cr, sx, sy, sw, sh);
                cairo_fill(cr);

                double dashes[] = {5.0, 3.0};
                cairo_set_dash(cr, dashes, 2, 0.0);
                cairo_set_source_rgb(cr, 1.0, 0.92, 0.25);
                cairo_set_line_width(cr, 1.5);
                cairo_rectangle(cr, sx + 0.5, sy + 0.5, sw, sh);
                cairo_stroke(cr);
            }
        }
    } else {
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
        cairo_set_font_size(cr, 14.0);
        cairo_set_source_rgb(cr, 0.78, 0.80, 0.84);
        const char *hint = "Open an image (Ctrl+O) — PNG, JPEG, WebP, SVG, XPM, TIFF";
        cairo_text_extents_t ext;
        cairo_text_extents(cr, hint, &ext);
        cairo_move_to(cr, (cw - ext.width) * 0.5, (ch + ext.height) * 0.5);
        cairo_show_text(cr, hint);
    }
}

static void view_redraw(CkViewApp *v)
{
    if (!v || !v->canvas || !XtIsRealized(v->canvas)) return;
    Display *dpy = XtDisplay(v->canvas);
    Window win = XtWindow(v->canvas);
    if (!dpy || !win) return;

    Dimension cw_d = 0, ch_d = 0;
    XtVaGetValues(v->canvas, XmNwidth, &cw_d, XmNheight, &ch_d, NULL);
    int cw = (int)cw_d;
    int ch = (int)ch_d;
    if (cw < 8 || ch < 8) return;

    view_compute_effective_zoom(v, cw, ch);

    if (v->wl_surface && ck_view_wayland_is_active(dpy)) {
        CkViewPresenterKind prev = ck_view_wayland_presenter_kind(v->wl_surface);
        if (ck_view_wayland_present(v->wl_surface, v->canvas, cw, ch, view_draw_canvas_cairo, v)) {
            if (ck_view_wayland_presenter_kind(v->wl_surface) != prev) {
                view_publish_state(v);
            }
            return;
        }
    }

    int screen = DefaultScreen(dpy);
    Pixmap pix = XCreatePixmap(dpy, win, (unsigned int)cw, (unsigned int)ch,
                               (unsigned int)DefaultDepth(dpy, screen));
    cairo_surface_t *surf = cairo_xlib_surface_create(dpy, pix, DefaultVisual(dpy, screen), cw, ch);
    cairo_t *cr = cairo_create(surf);

    view_draw_canvas_cairo(cr, cw, ch, v);

    cairo_destroy(cr);
    cairo_surface_flush(surf);
    cairo_surface_destroy(surf);

    XCopyArea(dpy, pix, win, DefaultGC(dpy, screen), 0, 0, (unsigned int)cw, (unsigned int)ch, 0, 0);
    XFreePixmap(dpy, pix);
}

static void view_sync_zoom_controls(CkViewApp *v)
{
    if (!v) return;
    int pct = (int)llround(v->zoom * 100.0);
    if (pct < 1) pct = 1;

    if (v->zoom_scale) {
        int clamped = pct;
        if (clamped < 10) clamped = 10;
        if (clamped > 400) clamped = 400;
        if (clamped != v->last_scale_pct) {
            v->last_scale_pct = clamped;
            v->syncing_zoom_scale = True;
            XmLabeledScaleSetValue(v->zoom_scale, clamped, False);
            v->syncing_zoom_scale = False;
        }
    }

    if (v->overlay && v->zoom_badge) {
        if (v->current_img.rgba && v->current_img.width > 0 && v->current_img.height > 0) {
            char badge[128];
            Boolean text_changed = False;
            snprintf(badge, sizeof(badge), "%s%d%%  |  %dx%d",
                     v->fit_mode ? "Fit " : "",
                     pct,
                     v->current_img.width,
                     v->current_img.height);
            if (strcmp(badge, v->last_badge_text) != 0) {
                snprintf(v->last_badge_text, sizeof(v->last_badge_text), "%s", badge);
                XmString xms = XmStringCreateLocalized(badge);
                XtVaSetValues(v->zoom_badge, XmNlabelString, xms, NULL);
                XmStringFree(xms);
                text_changed = True;
            }
            if (!v->badge_visible) {
                v->badge_visible = True;
                XmOverlayLayoutSetChildVisible(v->overlay, v->zoom_badge, True);
            } else if (text_changed) {
                XmOverlayLayoutRelayout(v->overlay);
            }
        } else {
            v->last_badge_text[0] = '\0';
            if (v->badge_visible) {
                v->badge_visible = False;
                XmOverlayLayoutSetChildVisible(v->overlay, v->zoom_badge, False);
            }
        }
    }
}

static void view_update_status_bar(CkViewApp *v, const char *msg)
{
    if (!v || !v->status_label) return;
    view_sync_zoom_controls(v);
    char line[512];
    if (v->current_img.rgba) {
        const char *slash = strrchr(v->current_path, '/');
        const char *base = slash ? slash + 1 : (v->current_path[0] ? v->current_path : "(untitled)");
        char folder_part[48] = "";
        if (v->folder_count > 0 && v->folder_index >= 0) {
            snprintf(folder_part, sizeof(folder_part), " [%d/%d]", v->folder_index + 1, v->folder_count);
        }
        char crop_part[64] = "";
        if (v->has_crop_rect) {
            int cx = 0, cy = 0, cw = 0, ch = 0;
            view_get_normalized_crop(v, &cx, &cy, &cw, &ch);
            if (cw > 0 && ch > 0) {
                snprintf(crop_part, sizeof(crop_part), " | Crop: %dx%d", cw, ch);
            }
        }
        snprintf(line, sizeof(line), "%.180s%s%s  |  %dx%d px (%s)  |  %.0f%%%s%s%.160s",
                 base,
                 v->modified ? " *" : "",
                 folder_part,
                 v->current_img.width,
                 v->current_img.height,
                 v->current_img.format_name[0] ? v->current_img.format_name : "IMG",
                 v->zoom * 100.0,
                 crop_part,
                 (msg && msg[0]) ? "  —  " : "",
                 (msg && msg[0]) ? msg : "");
    } else {
        snprintf(line, sizeof(line), "%s", (msg && msg[0]) ? msg : "Ready.");
    }
    snprintf(v->status_text, sizeof(v->status_text), "%s", line);
    XmString xms = XmStringCreateLocalized(line);
    XtVaSetValues(v->status_label, XmNlabelString, xms, NULL);
    XmStringFree(xms);
    view_publish_state(v);
}

static void view_publish_state(CkViewApp *v)
{
    if (!v || !v->toplevel || !XtIsRealized(v->toplevel)) return;
    Display *dpy = XtDisplay(v->toplevel);
    Window win = XtWindow(v->toplevel);
    if (!dpy || !win) return;

    if (v->state_atom == None) {
        v->state_atom = XInternAtom(dpy, "_CK_VIEW_STATE", False);
        v->ipc_atom = XInternAtom(dpy, "_CK_VIEW_IPC", False);
        v->utf8_atom = XInternAtom(dpy, "UTF8_STRING", False);
    }

    char esc_path[PATH_MAX], esc_bdrop[PATH_MAX], esc_status[256];
    json_escape(v->current_path, esc_path, sizeof(esc_path));
    json_escape(v->last_backdrop_path, esc_bdrop, sizeof(esc_bdrop));
    json_escape(v->status_text, esc_status, sizeof(esc_status));

    CkViewPresenterKind pkind = ck_view_wayland_presenter_kind(v->wl_surface);
    char json[PATH_MAX * 2 + 1152];
    snprintf(json, sizeof(json),
             "{\"loaded\":%s,\"path\":\"%s\",\"width\":%d,\"height\":%d,"
             "\"format\":\"%s\",\"zoom\":%.3f,\"fit_mode\":%s,"
             "\"folder_index\":%d,\"folder_count\":%d,\"modified\":%s,"
             "\"presenter\":\"%s\",\"dmabuf_frames\":%llu,\"shm_frames\":%llu,"
             "\"backdrop_path\":\"%s\",\"status\":\"%s\"}",
             v->current_img.rgba ? "true" : "false",
             esc_path,
             v->current_img.width,
             v->current_img.height,
             v->current_img.format_name,
             v->zoom,
             v->fit_mode ? "true" : "false",
             v->folder_index,
             v->folder_count,
             v->modified ? "true" : "false",
             ck_view_presenter_kind_name(pkind),
             (unsigned long long)ck_view_wayland_dmabuf_frames(v->wl_surface),
             (unsigned long long)ck_view_wayland_shm_frames(v->wl_surface),
             esc_bdrop,
             esc_status);

    XChangeProperty(dpy, win, v->state_atom, v->utf8_atom, 8, PropModeReplace,
                    (const unsigned char *)json, (int)strlen(json));
    XFlush(dpy);
}

static Boolean view_load_file(CkViewApp *v, const char *path)
{
    if (!v || !path || !path[0]) return False;
    char err_buf[256] = {0};
    CkViewImage loaded;
    ck_view_image_init(&loaded);
    if (ck_view_image_load(path, &loaded, err_buf, sizeof(err_buf)) != 0) {
        view_update_status_bar(v, err_buf[0] ? err_buf : "Failed to load image.");
        return False;
    }

    ck_view_image_free(&v->current_img);
    v->current_img = loaded;
    ck_view_image_clone(&v->current_img, &v->original_img);

    if (!realpath(path, v->current_path)) {
        snprintf(v->current_path, sizeof(v->current_path), "%s", path);
    }

    ck_view_free_folder_images(v->folder_paths, v->folder_count);
    v->folder_paths = NULL;
    v->folder_count = 0;
    v->folder_index = -1;
    (void)ck_view_scan_folder_images(v->current_path, &v->folder_paths, &v->folder_count, &v->folder_index);

    v->modified = False;
    v->has_crop_rect = False;
    v->dragging_crop = False;
    v->scroll_x = 0;
    v->scroll_y = 0;
    v->fit_mode = True;

    const char *slash = strrchr(v->current_path, '/');
    const char *base = slash ? slash + 1 : v->current_path;
    char title[512];
    snprintf(title, sizeof(title), "%s - Image Viewer", base);
    XtVaSetValues(v->toplevel, XmNtitle, title, XmNiconName, base, NULL);

    view_rebuild_cairo_surface(v);
    view_update_scrollbars(v);
    view_redraw(v);
    view_update_status_bar(v, NULL);
    return True;
}

static void view_step_folder(CkViewApp *v, int delta)
{
    if (!v || v->folder_count <= 0 || !v->folder_paths) return;
    int idx = v->folder_index;
    if (idx < 0) idx = 0;
    idx = (idx + delta) % v->folder_count;
    if (idx < 0) idx += v->folder_count;
    char next_path[PATH_MAX];
    snprintf(next_path, sizeof(next_path), "%s", v->folder_paths[idx]);
    view_load_file(v, next_path);
}

static void view_set_zoom(CkViewApp *v, double new_zoom, Boolean fit)
{
    if (!v) return;
    v->fit_mode = fit;
    if (!fit) {
        if (new_zoom < 0.05) new_zoom = 0.05;
        if (new_zoom > 16.0) new_zoom = 16.0;
        v->zoom = new_zoom;
    }
    view_update_scrollbars(v);
    view_redraw(v);
    view_update_status_bar(v, NULL);
}

static void view_do_rotate(CkViewApp *v, int clockwise)
{
    if (!v || !v->current_img.rgba) return;
    if (ck_view_image_rotate_90(&v->current_img, clockwise) == 0) {
        v->modified = True;
        v->has_crop_rect = False;
        view_rebuild_cairo_surface(v);
        view_update_scrollbars(v);
        view_redraw(v);
        view_update_status_bar(v, clockwise ? "Rotated 90 deg right." : "Rotated 90 deg left.");
    }
}

static void view_do_crop(CkViewApp *v, int x, int y, int w, int h)
{
    if (!v || !v->current_img.rgba) return;
    if (ck_view_image_crop(&v->current_img, x, y, w, h) == 0) {
        v->modified = True;
        v->has_crop_rect = False;
        v->dragging_crop = False;
        view_rebuild_cairo_surface(v);
        view_update_scrollbars(v);
        view_redraw(v);
        view_update_status_bar(v, "Cropped image.");
    } else {
        view_update_status_bar(v, "Drag a rectangle on the image first to crop.");
    }
}

static Boolean clipboard_convert_proc(Widget w, Atom *selection, Atom *target,
                                      Atom *type_return, XtPointer *value_return,
                                      unsigned long *length_return, int *format_return)
{
    (void)w;
    (void)selection;
    if (!g_app.clipboard_png || g_app.clipboard_png_len == 0) return False;
    Display *dpy = XtDisplay(g_app.toplevel);
    if (g_app.targets_atom == None) g_app.targets_atom = XInternAtom(dpy, "TARGETS", False);
    if (g_app.png_atom == None) g_app.png_atom = XInternAtom(dpy, "image/png", False);

    if (*target == g_app.targets_atom) {
        Atom *targets = (Atom *)XtMalloc(sizeof(Atom) * 2);
        targets[0] = g_app.targets_atom;
        targets[1] = g_app.png_atom;
        *type_return = XA_ATOM;
        *value_return = (XtPointer)targets;
        *length_return = 2;
        *format_return = 32;
        return True;
    }
    if (*target == g_app.png_atom) {
        char *copy = XtMalloc((Cardinal)g_app.clipboard_png_len);
        memcpy(copy, g_app.clipboard_png, g_app.clipboard_png_len);
        *type_return = g_app.png_atom;
        *value_return = (XtPointer)copy;
        *length_return = (unsigned long)g_app.clipboard_png_len;
        *format_return = 8;
        return True;
    }
    return False;
}

static void view_copy_image_clipboard(CkViewApp *v)
{
    if (!v || !v->current_img.rgba) return;
    unsigned char *png = NULL;
    size_t len = 0;
    if (ck_view_image_encode_png_bytes(&v->current_img, &png, &len) != 0) {
        view_update_status_bar(v, "Failed to encode PNG for clipboard.");
        return;
    }
    free(v->clipboard_png);
    v->clipboard_png = png;
    v->clipboard_png_len = len;

    Display *dpy = XtDisplay(v->toplevel);
    if (v->clipboard_atom == None) v->clipboard_atom = XInternAtom(dpy, "CLIPBOARD", False);
    XtOwnSelection(v->toplevel, v->clipboard_atom, CurrentTime, clipboard_convert_proc, NULL, NULL);

    /* Also push to Wayland clipboard if wl-copy is available on live Wayland */
    const char *wl = getenv("WAYLAND_DISPLAY");
    if (wl && wl[0]) {
        int pfd[2];
        if (pipe(pfd) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[1]);
                dup2(pfd[0], STDIN_FILENO);
                close(pfd[0]);
                execlp("wl-copy", "wl-copy", "--type", "image/png", (char *)NULL);
                _exit(127);
            }
            close(pfd[0]);
            if (pid > 0) {
                ssize_t wr = write(pfd[1], png, len);
                (void)wr;
                close(pfd[1]);
                int st = 0;
                waitpid(pid, &st, WNOHANG);
            } else {
                close(pfd[1]);
            }
        }
    }

    view_update_status_bar(v, "Copied image to clipboard.");
}

static void view_set_backdrop(CkViewApp *v)
{
    if (!v || !v->current_img.rgba) {
        view_update_status_bar(v, "Open an image before setting backdrop.");
        return;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) home = "/tmp";
    char dt_dir[PATH_MAX], bd_dir[PATH_MAX], pm_path[PATH_MAX];
    snprintf(dt_dir, sizeof(dt_dir), "%s/.dt", home);
    snprintf(bd_dir, sizeof(bd_dir), "%s/.dt/backdrops", home);
    (void)mkdir(dt_dir, 0755);
    (void)mkdir(bd_dir, 0755);

    const char *stem = "CkViewBackdrop";
    snprintf(pm_path, sizeof(pm_path), "%s/%s.pm", bd_dir, stem);

    char err_buf[256] = {0};
    if (ck_view_image_write_xpm(&v->current_img, pm_path, 1280, err_buf, sizeof(err_buf)) != 0) {
        view_update_status_bar(v, err_buf[0] ? err_buf : "Failed writing backdrop XPM.");
        return;
    }

    snprintf(v->last_backdrop_path, sizeof(v->last_backdrop_path), "%s", pm_path);
    Display *dpy = XtDisplay(v->toplevel);
    DtWsmChangeBackdrop(dpy, DefaultRootWindow(dpy), (char *)stem, None);
    XFlush(dpy);
    view_update_status_bar(v, "Applied image as current workspace backdrop.");
}

/* --- Callbacks --- */
static void on_canvas_expose(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    view_update_scrollbars(v);
    view_sync_zoom_controls(v);
    view_redraw(v);
}

static void on_zoom_scale_changed(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    CkViewApp *v = (CkViewApp *)client;
    XmLabeledScaleCallbackStruct *cbs = (XmLabeledScaleCallbackStruct *)call;
    if (!v || !cbs || v->syncing_zoom_scale) return;
    v->last_scale_pct = cbs->value;
    view_set_zoom(v, (double)cbs->value / 100.0, False);
}

static void view_sync_toolbar_wrap_height(CkViewApp *v, Dimension dock_w)
{
    if (!v || !v->toolbar_frame || !v->toolbar || dock_w < 32) return;
    Dimension fshadow = 0;
    XtVaGetValues(v->toolbar_frame, XmNshadowThickness, &fshadow, NULL);
    long inner_w = (long)dock_w - 2L * (long)fshadow;
    if (inner_w < 24L) inner_w = 24L;

    XtWidgetGeometry req = {0}, rep = {0};
    req.request_mode = CWWidth;
    req.width = (Dimension)inner_w;
    XtQueryGeometry(v->toolbar, &req, &rep);

    Dimension bar_h = (rep.request_mode & CWHeight) ? rep.height : 32;
    Dimension frame_h = (Dimension)(bar_h + 2U * fshadow);
    if (frame_h < 24) frame_h = 24;
    if (frame_h != v->last_toolbar_h) {
        v->last_toolbar_h = frame_h;
        XtVaSetValues(v->toolbar_frame,
                      XmNdockMinHeight, frame_h,
                      XmNdockMaxHeight, frame_h,
                      NULL);
    }
}

static void on_dock_configure(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    (void)w;
    (void)cont;
    CkViewApp *v = (CkViewApp *)client;
    if (!v || !ev || ev->type != ConfigureNotify) return;
    if (ev->xconfigure.width > 0) {
        view_sync_toolbar_wrap_height(v, (Dimension)ev->xconfigure.width);
    }
}

static void on_scroll_changed(Widget w, XtPointer client, XtPointer call)
{
    CkViewApp *v = (CkViewApp *)client;
    XmScrollBarCallbackStruct *cbs = (XmScrollBarCallbackStruct *)call;
    if (!v || !cbs) return;
    if (w == v->hbar) v->scroll_x = cbs->value;
    else if (w == v->vbar) v->scroll_y = cbs->value;
    view_redraw(v);
}

static void on_canvas_input(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    (void)w;
    (void)cont;
    CkViewApp *v = (CkViewApp *)client;
    if (!v || !ev) return;

    if (ev->type == ButtonPress) {
        if (ev->xbutton.button == Button4) {
            if (ev->xbutton.state & ControlMask) view_set_zoom(v, v->zoom * 1.25, False);
            else {
                v->scroll_y -= 48;
                view_update_scrollbars(v);
                view_redraw(v);
            }
        } else if (ev->xbutton.button == Button5) {
            if (ev->xbutton.state & ControlMask) view_set_zoom(v, v->zoom / 1.25, False);
            else {
                v->scroll_y += 48;
                view_update_scrollbars(v);
                view_redraw(v);
            }
        } else if (ev->xbutton.button == Button2 ||
                   (ev->xbutton.button == Button1 && (ev->xbutton.state & ShiftMask))) {
            v->panning = True;
            v->pan_last_x = ev->xbutton.x;
            v->pan_last_y = ev->xbutton.y;
        } else if (ev->xbutton.button == Button1 && v->current_img.rgba) {
            v->dragging_crop = True;
            v->has_crop_rect = False;
            view_canvas_to_image_coords(v, ev->xbutton.x, ev->xbutton.y,
                                        &v->crop_start_ix, &v->crop_start_iy);
            v->crop_end_ix = v->crop_start_ix;
            v->crop_end_iy = v->crop_start_iy;
            view_redraw(v);
        }
    } else if (ev->type == MotionNotify) {
        if (v->panning) {
            int dx = ev->xmotion.x - v->pan_last_x;
            int dy = ev->xmotion.y - v->pan_last_y;
            v->pan_last_x = ev->xmotion.x;
            v->pan_last_y = ev->xmotion.y;
            v->scroll_x -= dx;
            v->scroll_y -= dy;
            view_update_scrollbars(v);
            view_redraw(v);
        } else if (v->dragging_crop && v->current_img.rgba) {
            view_canvas_to_image_coords(v, ev->xmotion.x, ev->xmotion.y,
                                        &v->crop_end_ix, &v->crop_end_iy);
            view_redraw(v);
        }
    } else if (ev->type == ButtonRelease) {
        if (v->panning && (ev->xbutton.button == Button2 || ev->xbutton.button == Button1)) {
            v->panning = False;
        } else if (v->dragging_crop && ev->xbutton.button == Button1) {
            v->dragging_crop = False;
            view_canvas_to_image_coords(v, ev->xbutton.x, ev->xbutton.y,
                                        &v->crop_end_ix, &v->crop_end_iy);
            int rx = 0, ry = 0, rw = 0, rh = 0;
            view_get_normalized_crop(v, &rx, &ry, &rw, &rh);
            v->has_crop_rect = (rw >= 4 && rh >= 4) ? True : False;
            view_redraw(v);
            view_update_status_bar(v, v->has_crop_rect ? "Crop area selected (press C or Crop to apply)." : NULL);
        }
    } else if (ev->type == KeyPress) {
        KeySym ks = XLookupKeysym(&ev->xkey, 0);
        if (ks == XK_plus || ks == XK_equal || ks == XK_KP_Add) view_set_zoom(v, v->zoom * 1.25, False);
        else if (ks == XK_minus || ks == XK_KP_Subtract) view_set_zoom(v, v->zoom / 1.25, False);
        else if (ks == XK_f || ks == XK_F) view_set_zoom(v, 1.0, True);
        else if (ks == XK_1 || ks == XK_0) view_set_zoom(v, 1.0, False);
        else if (ks == XK_Right || ks == XK_Next) view_step_folder(v, 1);
        else if (ks == XK_Left || ks == XK_Prior) view_step_folder(v, -1);
        else if (ks == XK_r) view_do_rotate(v, 1);
        else if (ks == XK_l || ks == XK_R) view_do_rotate(v, 0);
        else if (ks == XK_c || ks == XK_C) {
            if (ev->xkey.state & ControlMask) {
                view_copy_image_clipboard(v);
            } else if (v->has_crop_rect) {
                int rx = 0, ry = 0, rw = 0, rh = 0;
                view_get_normalized_crop(v, &rx, &ry, &rw, &rh);
                view_do_crop(v, rx, ry, rw, rh);
            }
        }
    }
}

static void on_open_ok(Widget w, XtPointer client, XtPointer call)
{
    CkViewApp *v = (CkViewApp *)client;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        view_load_file(v, path);
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_save_ok(Widget w, XtPointer client, XtPointer call)
{
    CkViewApp *v = (CkViewApp *)client;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        char err[256] = {0};
        if (ck_view_image_save(&v->current_img, path, NULL, err, sizeof(err)) == 0) {
            snprintf(v->current_path, sizeof(v->current_path), "%s", path);
            v->modified = False;
            view_update_status_bar(v, "Saved image.");
        } else {
            view_update_status_bar(v, err[0] ? err : "Save failed.");
        }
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
    CkViewApp *v = (CkViewApp *)client;
    if (!v->open_dialog) {
        v->open_dialog = XmCreateFileSelectionDialog(v->toplevel, "viewOpenDialog", NULL, 0);
        XmString title = XmStringCreateLocalized("Open Image");
        XtVaSetValues(v->open_dialog, XmNdialogTitle, title, NULL);
        XmStringFree(title);
        Widget help = XmFileSelectionBoxGetChild(v->open_dialog, XmDIALOG_HELP_BUTTON);
        if (help) XtUnmanageChild(help);
        XtAddCallback(v->open_dialog, XmNokCallback, on_open_ok, v);
        XtAddCallback(v->open_dialog, XmNcancelCallback, on_dialog_cancel, v);
    }
    XtManageChild(v->open_dialog);
}

static void on_cmd_save_as(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    if (!v->current_img.rgba) return;
    if (!v->save_dialog) {
        v->save_dialog = XmCreateFileSelectionDialog(v->toplevel, "viewSaveDialog", NULL, 0);
        XmString title = XmStringCreateLocalized("Save Image As");
        XtVaSetValues(v->save_dialog, XmNdialogTitle, title, NULL);
        XmStringFree(title);
        Widget help = XmFileSelectionBoxGetChild(v->save_dialog, XmDIALOG_HELP_BUTTON);
        if (help) XtUnmanageChild(help);
        XtAddCallback(v->save_dialog, XmNokCallback, on_save_ok, v);
        XtAddCallback(v->save_dialog, XmNcancelCallback, on_dialog_cancel, v);
    }
    XtManageChild(v->save_dialog);
}

static void on_cmd_save(Widget w, XtPointer client, XtPointer call)
{
    CkViewApp *v = (CkViewApp *)client;
    if (!v || !v->current_img.rgba) return;
    if (!v->current_path[0]) {
        on_cmd_save_as(w, client, call);
        return;
    }
    char err[256] = {0};
    if (ck_view_image_save(&v->current_img, v->current_path, NULL, err, sizeof(err)) == 0) {
        v->modified = False;
        view_update_status_bar(v, "Saved.");
    } else {
        view_update_status_bar(v, err[0] ? err : "Save failed.");
    }
}

static void on_cmd_prev(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; view_step_folder((CkViewApp *)client, -1); }
static void on_cmd_next(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; view_step_folder((CkViewApp *)client, 1); }
static void on_cmd_zoom_in(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; CkViewApp *v = (CkViewApp *)client; view_set_zoom(v, v->zoom * 1.25, False); }
static void on_cmd_zoom_out(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; CkViewApp *v = (CkViewApp *)client; view_set_zoom(v, v->zoom / 1.25, False); }
static void on_cmd_zoom_fit(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; view_set_zoom((CkViewApp *)client, 1.0, True); }
static void on_cmd_zoom_100(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; view_set_zoom((CkViewApp *)client, 1.0, False); }
static void on_cmd_rot_cw(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; view_do_rotate((CkViewApp *)client, 1); }
static void on_cmd_rot_ccw(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; view_do_rotate((CkViewApp *)client, 0); }
static void on_cmd_copy(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; view_copy_image_clipboard((CkViewApp *)client); }
static void on_cmd_backdrop(Widget w, XtPointer client, XtPointer call) { (void)w; (void)call; view_set_backdrop((CkViewApp *)client); }

static void on_cmd_crop(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    if (!v || !v->has_crop_rect) {
        view_update_status_bar(v, "Drag a selection box on the image first.");
        return;
    }
    int rx = 0, ry = 0, rw = 0, rh = 0;
    view_get_normalized_crop(v, &rx, &ry, &rw, &rh);
    view_do_crop(v, rx, ry, rw, rh);
}

static void on_cmd_reset(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    if (!v || !v->original_img.rgba) return;
    if (ck_view_image_clone(&v->original_img, &v->current_img) == 0) {
        v->modified = False;
        v->has_crop_rect = False;
        view_rebuild_cairo_surface(v);
        view_update_scrollbars(v);
        view_redraw(v);
        view_update_status_bar(v, "Reverted unsaved edits.");
    }
}

static void on_toggle_checker(Widget w, XtPointer client, XtPointer call)
{
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    v->checkerboard = XmToggleButtonGadgetGetState(w);
    view_redraw(v);
}

static void on_about_destroy(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    v->about_shell = NULL;
}

static void on_cmd_about(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    if (v->about_shell && XtIsWidget(v->about_shell)) {
        XtPopup(v->about_shell, XtGrabNone);
        return;
    }
    Widget shell = NULL;
    Widget nb = about_dialog_build(v->toplevel, "about_ck_view", "About Image Viewer", &shell);
    if (!nb || !shell) return;
    about_add_standard_pages(nb, 1, "Image Viewer", "CK-Core Image Viewer",
                             "Fast Motif image viewer & crop/backdrop tool", True);
    XtAddCallback(shell, XmNdestroyCallback, on_about_destroy, v);
    v->about_shell = shell;
    XtPopup(shell, XtGrabNone);
}

static void on_cmd_exit(Widget w, XtPointer client, XtPointer call)
{
    (void)w;
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    XtAppSetExitFlag(v->app);
}

static void on_wm_save(Widget w, XtPointer client, XtPointer call)
{
    (void)call;
    CkViewApp *v = (CkViewApp *)client;
    if (!v || !v->session_data) return;
    session_capture_geometry(w, v->session_data, "x", "y", "w", "h");
    if (v->current_path[0]) {
        session_data_set(v->session_data, "file_path", v->current_path);
    }
    session_data_set_int(v->session_data, "fit_mode", v->fit_mode ? 1 : 0);
    session_data_set_int(v->session_data, "zoom_pct", (int)(v->zoom * 100.0 + 0.5));
    session_save(w, v->session_data, v->exec_path);
}

static void on_property_notify(Widget w, XtPointer client, XEvent *ev, Boolean *cont)
{
    (void)cont;
    if (!ev || ev->type != PropertyNotify || ev->xproperty.state != PropertyNewValue) return;
    CkViewApp *v = (CkViewApp *)client;
    Display *dpy = XtDisplay(w);
    if (v->ipc_atom == None) v->ipc_atom = XInternAtom(dpy, "_CK_VIEW_IPC", False);
    if (ev->xproperty.atom != v->ipc_atom) return;

    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, after = 0;
    unsigned char *prop = NULL;
    if (XGetWindowProperty(dpy, XtWindow(w), v->ipc_atom, 0, 512, True,
                           AnyPropertyType, &actual, &fmt, &nitems, &after, &prop) != Success || !prop) {
        return;
    }
    char cmd[PATH_MAX + 64];
    size_t clen = nitems < sizeof(cmd) - 1 ? (size_t)nitems : sizeof(cmd) - 1;
    memcpy(cmd, prop, clen);
    cmd[clen] = '\0';
    XFree(prop);

    if (strncmp(cmd, "OPEN ", 5) == 0) {
        view_load_file(v, cmd + 5);
    } else if (strncmp(cmd, "SAVE ", 5) == 0) {
        char err[256] = {0};
        if (ck_view_image_save(&v->current_img, cmd + 5, NULL, err, sizeof(err)) == 0) {
            snprintf(v->current_path, sizeof(v->current_path), "%s", cmd + 5);
            v->modified = False;
            view_update_status_bar(v, "Saved.");
        } else {
            view_update_status_bar(v, err);
        }
    } else if (strcmp(cmd, "NEXT") == 0) {
        view_step_folder(v, 1);
    } else if (strcmp(cmd, "PREV") == 0) {
        view_step_folder(v, -1);
    } else if (strcmp(cmd, "ROTATE_CW") == 0) {
        view_do_rotate(v, 1);
    } else if (strcmp(cmd, "ROTATE_CCW") == 0) {
        view_do_rotate(v, 0);
    } else if (strncmp(cmd, "CROP ", 5) == 0) {
        int x = 0, y = 0, cw = 0, ch = 0;
        if (sscanf(cmd + 5, "%d %d %d %d", &x, &y, &cw, &ch) == 4) {
            view_do_crop(v, x, y, cw, ch);
        }
    } else if (strcmp(cmd, "ZOOM_IN") == 0) {
        view_set_zoom(v, v->zoom * 1.25, False);
    } else if (strcmp(cmd, "ZOOM_OUT") == 0) {
        view_set_zoom(v, v->zoom / 1.25, False);
    } else if (strcmp(cmd, "ZOOM_FIT") == 0) {
        view_set_zoom(v, 1.0, True);
    } else if (strcmp(cmd, "ZOOM_100") == 0) {
        view_set_zoom(v, 1.0, False);
    } else if (strcmp(cmd, "SET_BACKDROP") == 0) {
        view_set_backdrop(v);
    } else if (strcmp(cmd, "COPY_IMAGE") == 0) {
        view_copy_image_clipboard(v);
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
                                         XmNmarginWidth, 6,
                                         XmNmarginHeight, 3,
                                         NULL);
    XmStringFree(xms);
    if (icon_name && icon_name[0]) {
        (void)ck_toolbar_apply_icon(btn, icon_name, tooltip ? tooltip : label, 24);
    }
    if (cb) XtAddCallback(btn, XmNactivateCallback, cb, client);
    return btn;
}

static void build_ui(CkViewApp *v)
{
    XtVaSetValues(v->toplevel,
                  XmNtitle, "Image Viewer",
                  XmNiconName, "Image Viewer",
                  XmNwidth, 820,
                  XmNheight, 580,
                  XmNminWidth, 400,
                  XmNminHeight, 320,
                  NULL);

    v->main_form = XmVaCreateManagedDockLayout(v->toplevel, (char *)"viewMainDock",
                                               XmNspacing, 0,
                                               XmNmarginWidth, 0,
                                               XmNmarginHeight, 0,
                                               XmNdockCornerPolicy, XmDOCK_CORNER_HORIZONTAL_FIRST,
                                               XmNdockMinCenterWidth, 220,
                                               XmNdockMinCenterHeight, 160,
                                               NULL);
    XtAddEventHandler(v->main_form, StructureNotifyMask, False, on_dock_configure, v);

    Widget mbar = XmCreateMenuBar(v->main_form, "viewMenuBar", NULL, 0);
    XtVaSetValues(mbar,
                  XmNdockArea, XmDOCK_AREA_TOP,
                  NULL);
    XtManageChild(mbar);

    /* File menu */
    Widget file_menu = XmCreatePulldownMenu(mbar, "fileMenu", NULL, 0);
    XmString s_file = XmStringCreateLocalized("File");
    XtVaCreateManagedWidget("fileCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_file, XmNsubMenuId, file_menu, NULL);
    XmStringFree(s_file);
    add_menu_btn(file_menu, "open", "Open...", "Ctrl<Key>o", "Ctrl+O", on_cmd_open, v);
    add_menu_btn(file_menu, "save", "Save", "Ctrl<Key>s", "Ctrl+S", on_cmd_save, v);
    add_menu_btn(file_menu, "saveAs", "Save As...", NULL, NULL, on_cmd_save_as, v);
    XtVaCreateManagedWidget("sep1", xmSeparatorGadgetClass, file_menu, NULL);
    add_menu_btn(file_menu, "prev", "Previous in Folder", "<Key>Prior", "PgUp", on_cmd_prev, v);
    add_menu_btn(file_menu, "next", "Next in Folder", "<Key>Next", "PgDn", on_cmd_next, v);
    XtVaCreateManagedWidget("sep2", xmSeparatorGadgetClass, file_menu, NULL);
    add_menu_btn(file_menu, "backdrop", "Set as Workspace Backdrop", NULL, NULL, on_cmd_backdrop, v);
    XtVaCreateManagedWidget("sep3", xmSeparatorGadgetClass, file_menu, NULL);
    add_menu_btn(file_menu, "exit", "Exit", "Ctrl<Key>q", "Ctrl+Q", on_cmd_exit, v);

    /* Edit menu */
    Widget edit_menu = XmCreatePulldownMenu(mbar, "editMenu", NULL, 0);
    XmString s_edit = XmStringCreateLocalized("Edit");
    XtVaCreateManagedWidget("editCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_edit, XmNsubMenuId, edit_menu, NULL);
    XmStringFree(s_edit);
    add_menu_btn(edit_menu, "copy", "Copy Image", "Ctrl<Key>c", "Ctrl+C", on_cmd_copy, v);
    XtVaCreateManagedWidget("esep1", xmSeparatorGadgetClass, edit_menu, NULL);
    add_menu_btn(edit_menu, "rotCw", "Rotate 90 Right", NULL, "R", on_cmd_rot_cw, v);
    add_menu_btn(edit_menu, "rotCcw", "Rotate 90 Left", NULL, "L", on_cmd_rot_ccw, v);
    add_menu_btn(edit_menu, "crop", "Crop to Selection", NULL, "C", on_cmd_crop, v);
    add_menu_btn(edit_menu, "reset", "Revert Edits", NULL, NULL, on_cmd_reset, v);

    /* View menu */
    Widget view_menu = XmCreatePulldownMenu(mbar, "viewMenu", NULL, 0);
    XmString s_view = XmStringCreateLocalized("View");
    XtVaCreateManagedWidget("viewCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_view, XmNsubMenuId, view_menu, NULL);
    XmStringFree(s_view);
    add_menu_btn(view_menu, "zoomIn", "Zoom In", NULL, "+", on_cmd_zoom_in, v);
    add_menu_btn(view_menu, "zoomOut", "Zoom Out", NULL, "-", on_cmd_zoom_out, v);
    add_menu_btn(view_menu, "zoomFit", "Fit to Window", NULL, "F", on_cmd_zoom_fit, v);
    add_menu_btn(view_menu, "zoom100", "Actual Size (1:1)", NULL, "1", on_cmd_zoom_100, v);
    XtVaCreateManagedWidget("vsep1", xmSeparatorGadgetClass, view_menu, NULL);
    XmString s_chk = XmStringCreateLocalized("Checkerboard Alpha");
    Widget chk = XtVaCreateManagedWidget("checkerToggle", xmToggleButtonGadgetClass, view_menu,
                                         XmNlabelString, s_chk, XmNset, True, NULL);
    XmStringFree(s_chk);
    XtAddCallback(chk, XmNvalueChangedCallback, on_toggle_checker, v);

    /* Help menu */
    Widget help_menu = XmCreatePulldownMenu(mbar, "helpMenu", NULL, 0);
    XmString s_help = XmStringCreateLocalized("Help");
    Widget hcas = XtVaCreateManagedWidget("helpCascade", xmCascadeButtonGadgetClass, mbar,
                                          XmNlabelString, s_help, XmNsubMenuId, help_menu, NULL);
    XmStringFree(s_help);
    XtVaSetValues(mbar, XmNmenuHelpWidget, hcas, NULL);
    add_menu_btn(help_menu, "about", "About", NULL, NULL, on_cmd_about, v);

    /* Wrapping toolbar via XmFlexLayout flow mode */
    v->toolbar_frame = XmCreateFrame(v->main_form, "toolbarFrame", NULL, 0);
    XtVaSetValues(v->toolbar_frame,
                  XmNshadowType, XmSHADOW_ETCHED_OUT,
                  XmNdockArea, XmDOCK_AREA_TOP,
                  NULL);
    XtManageChild(v->toolbar_frame);

    Arg targs[6];
    Cardinal tn = 0;
    XtSetArg(targs[tn], XmNflexMainGap, 4); tn++;
    XtSetArg(targs[tn], XmNflexCrossGap, 4); tn++;
    XtSetArg(targs[tn], XmNmarginWidth, 6); tn++;
    XtSetArg(targs[tn], XmNmarginHeight, 3); tn++;
    v->toolbar = XmCreateFlowLayout(v->toolbar_frame, (char *)"toolbar", targs, tn);
    add_tool_btn(v->toolbar, "tbOpen", "Open", "document-open", "Open Image (Ctrl+O)", on_cmd_open, v);
    add_tool_btn(v->toolbar, "tbSave", "Save", "document-save", "Save Image (Ctrl+S)", on_cmd_save, v);
    add_tool_btn(v->toolbar, "tbPrev", "< Prev", "go-previous", "Previous Image in Folder (PgUp)", on_cmd_prev, v);
    add_tool_btn(v->toolbar, "tbNext", "Next >", "go-next", "Next Image in Folder (PgDn)", on_cmd_next, v);
    add_tool_btn(v->toolbar, "tbZoomOut", "Zoom -", "zoom-out", "Zoom Out (-)", on_cmd_zoom_out, v);
    add_tool_btn(v->toolbar, "tbZoomIn", "Zoom +", "zoom-in", "Zoom In (+)", on_cmd_zoom_in, v);
    add_tool_btn(v->toolbar, "tbFit", "Fit", "zoom-fit-best", "Fit Image to Window (F)", on_cmd_zoom_fit, v);
    add_tool_btn(v->toolbar, "tb100", "1:1", "zoom-original", "Actual Pixel Size 1:1 (1)", on_cmd_zoom_100, v);
    add_tool_btn(v->toolbar, "tbRotL", "Rot L", "object-rotate-left", "Rotate 90 Degrees Left (L)", on_cmd_rot_ccw, v);
    add_tool_btn(v->toolbar, "tbRotR", "Rot R", "object-rotate-right", "Rotate 90 Degrees Right (R)", on_cmd_rot_cw, v);
    add_tool_btn(v->toolbar, "tbCrop", "Crop", "transform-crop", "Crop to Selected Rectangle (C)", on_cmd_crop, v);
    add_tool_btn(v->toolbar, "tbBackdrop", "Backdrop", "preferences-desktop-wallpaper", "Set as Workspace Backdrop", on_cmd_backdrop, v);
    XtManageChild(v->toolbar);

    /* Footer bar: status indicator + live XmLabeledScale zoom slider */
    Widget footer = XmVaCreateManagedFlexLayout(
        v->main_form, (char *)"viewFooter",
        XmNdockArea, XmDOCK_AREA_BOTTOM,
        XmNflexDirection, XmFLEX_DIRECTION_ROW,
        XmNflexWrap, XmFLEX_WRAP_NONE,
        XmNflexAlignItems, XmFLEX_ALIGN_CENTER,
        XmNflexMainGap, 10,
        XmNmarginWidth, 6,
        XmNmarginHeight, 4,
        NULL);

    Widget sframe = XmCreateFrame(footer, "statusFrame", NULL, 0);
    XtVaSetValues(sframe,
                  XmNshadowType, XmSHADOW_IN,
                  XmNflexGrow, 1,
                  XmNflexShrink, 1,
                  XmNflexMinWidth, 120,
                  XmNflexAlignSelf, XmFLEX_ALIGN_STRETCH,
                  NULL);
    XtManageChild(sframe);
    v->status_label = XtVaCreateManagedWidget("statusLabel", xmLabelGadgetClass, sframe,
                                              XmNalignment, XmALIGNMENT_BEGINNING,
                                              XmNmarginWidth, 6,
                                              XmNmarginHeight, 4,
                                              XmNrecomputeSize, False,
                                              NULL);

    XmString ztitle = XmStringCreateLocalized((char *)"Zoom");
    v->zoom_scale = XmVaCreateManagedLabeledScale(
        footer, (char *)"zoomScale",
        XmNlabelString, ztitle,
        XmNorientation, XmHORIZONTAL,
        XmNminimum, 10,
        XmNmaximum, 400,
        XmNscaleMultiple, 25,
        XmNvalue, 100,
        XmNlabeledScaleUnit, (char *)"%",
        XmNlabeledScaleShowEndpoints, False,
        XmNlabeledScaleShowValue, True,
        XmNspacing, 4,
        XmNflexGrow, 0,
        XmNflexShrink, 1,
        XmNflexBasis, 210,
        XmNflexMinWidth, 160,
        XmNflexMaxWidth, 230,
        XmNwidth, 210,
        NULL);
    XmStringFree(ztitle);
    XtAddCallback(v->zoom_scale, XmNlabeledScaleValueChangedCallback,
                  on_zoom_scale_changed, v);
    XtAddCallback(v->zoom_scale, XmNlabeledScaleDragCallback,
                  on_zoom_scale_changed, v);

    /* Center viewport area */
    Widget vform = XmCreateForm(v->main_form, "viewArea", NULL, 0);
    XtVaSetValues(vform,
                  XmNdockArea, XmDOCK_AREA_CENTER,
                  XmNmarginWidth, 6,
                  XmNmarginHeight, 4,
                  NULL);
    XtManageChild(vform);

    v->vbar = XtVaCreateManagedWidget("vScroll", xmScrollBarWidgetClass, vform,
                                      XmNorientation, XmVERTICAL,
                                      XmNrightAttachment, XmATTACH_FORM,
                                      XmNtopAttachment, XmATTACH_FORM,
                                      XmNbottomAttachment, XmATTACH_FORM,
                                      XmNbottomOffset, 18,
                                      XmNwidth, 18,
                                      NULL);
    v->hbar = XtVaCreateManagedWidget("hScroll", xmScrollBarWidgetClass, vform,
                                      XmNorientation, XmHORIZONTAL,
                                      XmNleftAttachment, XmATTACH_FORM,
                                      XmNrightAttachment, XmATTACH_FORM,
                                      XmNrightOffset, 18,
                                      XmNbottomAttachment, XmATTACH_FORM,
                                      XmNheight, 18,
                                      NULL);
    XtAddCallback(v->hbar, XmNvalueChangedCallback, on_scroll_changed, v);
    XtAddCallback(v->hbar, XmNdragCallback, on_scroll_changed, v);
    XtAddCallback(v->vbar, XmNvalueChangedCallback, on_scroll_changed, v);
    XtAddCallback(v->vbar, XmNdragCallback, on_scroll_changed, v);

    Widget cframe = XmCreateFrame(vform, "canvasFrame", NULL, 0);
    XtVaSetValues(cframe,
                  XmNshadowType, XmSHADOW_IN,
                  XmNshadowThickness, 2,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_WIDGET,
                  XmNrightWidget, v->vbar,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, v->hbar,
                  NULL);
    XtManageChild(cframe);

    v->overlay = XmVaCreateManagedOverlayLayout(cframe, (char *)"canvasOverlay",
                                                XmNmarginWidth, 0,
                                                XmNmarginHeight, 0,
                                                NULL);

    v->canvas = XtVaCreateManagedWidget("viewCanvas", xmDrawingAreaWidgetClass, v->overlay,
                                        XmNtraversalOn, True,
                                        XmNoverlayZOrder, 0,
                                        XmNoverlayHorizontalAlignment, XmOVERLAY_ALIGN_FILL,
                                        XmNoverlayVerticalAlignment, XmOVERLAY_ALIGN_FILL,
                                        NULL);

    XmString init_badge = XmStringCreateLocalized((char *)"100%");
    v->zoom_badge = XtVaCreateManagedWidget("zoomBadge", xmLabelWidgetClass, v->overlay,
                                            XmNlabelString, init_badge,
                                            XmNtraversalOn, False,
                                            XmNrecomputeSize, True,
                                            XmNborderWidth, 1,
                                            XmNmarginWidth, 8,
                                            XmNmarginHeight, 3,
                                            XmNoverlayZOrder, 10,
                                            XmNoverlayHorizontalAlignment, XmOVERLAY_ALIGN_END,
                                            XmNoverlayVerticalAlignment, XmOVERLAY_ALIGN_END,
                                            XmNoverlayMarginRight, 12,
                                            XmNoverlayMarginBottom, 12,
                                            XmNoverlayPassThrough, True,
                                            XmNoverlayIncludeInSize, False,
                                            XmNoverlayVisible, False,
                                            NULL);
    XmStringFree(init_badge);

    XtAddCallback(v->canvas, XmNexposeCallback, on_canvas_expose, v);
    XtAddCallback(v->canvas, XmNresizeCallback, on_canvas_expose, v);
    XtAddEventHandler(v->canvas,
                      ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask,
                      False, on_canvas_input, v);
    XtAddEventHandler(v->toplevel, PropertyChangeMask, False, on_property_notify, v);
}

int main(int argc, char *argv[])
{
    memset(&g_app, 0, sizeof(g_app));
    g_app.zoom = 1.0;
    g_app.fit_mode = True;
    g_app.checkerboard = True;
    g_app.folder_index = -1;
    init_exec_path(&g_app, argv[0]);

    XtSetLanguageProc(NULL, NULL, NULL);
    char *session_id = session_parse_argument(&argc, argv);
    g_app.session_data = session_data_create(session_id);
    free(session_id);

    g_app.toplevel = XtVaAppInitialize(&g_app.app, "CkView", NULL, 0, &argc, argv, NULL, NULL);
    DtInitialize(XtDisplay(g_app.toplevel), g_app.toplevel, "ck-view", "CkView");
    about_set_window_icon_ck_core(g_app.toplevel);
    g_app.wl_surface = ck_view_wayland_surface_create();

    build_ui(&g_app);

    const char *initial_file = (argc > 1 && argv[1] && argv[1][0] != '-') ? argv[1] : NULL;
    if (g_app.session_data && session_load(g_app.toplevel, g_app.session_data)) {
        session_apply_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
        if (!initial_file) {
            initial_file = session_data_get(g_app.session_data, "file_path");
        }
    }

    Atom wm_del = XmInternAtom(XtDisplay(g_app.toplevel), "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_del, on_cmd_exit, &g_app);
    XmActivateWMProtocol(g_app.toplevel, wm_del);

    Atom wm_save = XmInternAtom(XtDisplay(g_app.toplevel), "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_save, on_wm_save, &g_app);
    XmActivateWMProtocol(g_app.toplevel, wm_save);

    XtRealizeWidget(g_app.toplevel);
    {
        Dimension init_w = 0;
        XtVaGetValues(g_app.main_form, XmNwidth, &init_w, NULL);
        if (init_w > 0) {
            view_sync_toolbar_wrap_height(&g_app, init_w);
        }
    }
    if (initial_file && initial_file[0]) {
        view_load_file(&g_app, initial_file);
        if (g_app.session_data && session_data_has(g_app.session_data, "fit_mode")) {
            Boolean fit = session_data_get_int(g_app.session_data, "fit_mode", 1) != 0;
            int zpct = session_data_get_int(g_app.session_data, "zoom_pct", 100);
            view_set_zoom(&g_app, (double)zpct / 100.0, fit);
        }
    } else {
        view_update_status_bar(&g_app, "Ready.");
    }

    XtAppMainLoop(g_app.app);

    ck_view_wayland_surface_destroy(g_app.wl_surface);
    g_app.wl_surface = NULL;
    if (g_app.cairo_img) cairo_surface_destroy(g_app.cairo_img);
    free(g_app.cairo_argb_buf);
    free(g_app.clipboard_png);
    ck_view_image_free(&g_app.current_img);
    ck_view_image_free(&g_app.original_img);
    ck_view_free_folder_images(g_app.folder_paths, g_app.folder_count);
    session_data_free(g_app.session_data);
    return 0;
}
