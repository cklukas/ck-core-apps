#include "window_metrics.h"

#include <math.h>
#include <string.h>

#include <X11/Xlib.h>
#include <Xm/Display.h>
#include <Xm/MwmUtil.h>

#include "display_canvas.h"
#include "history_panel.h"
#include "keypad_layout.h"

/* The window is as large as its keys need at their natural size, and may be
 * made larger: the keypad then grows with it. It cannot be made smaller. */

#define KEY_COLUMN_WIDTH 60
#define KEY_ROW_GAP 6            /* the 3px above and below each key */

static double calc_dpi_scale(const AppState *app)
{
    double s = 1.0;
    if (app && app->shell && XmGetWidgetScale(app->shell, &s) && s > 0.25) {
        return s;
    }
    return 1.0;
}

static Dimension scale_dim(int base_px, double scale)
{
    long v = lround((double)base_px * scale);
    return (Dimension)(v > 1 ? v : 1);
}


static Dimension natural_height(Widget w)
{
    if (!w) return 0;
    Dimension h = 0, bw = 0;
    XtVaGetValues(w, XmNheight, &h, XmNborderWidth, &bw, NULL);
    XtWidgetGeometry preferred;
    memset(&preferred, 0, sizeof(preferred));
    XtGeometryResult res = XtQueryGeometry(w, NULL, &preferred);
    if ((res == XtGeometryYes || res == XtGeometryAlmost) &&
        (preferred.request_mode & CWHeight) && preferred.height > 1) {
        h = preferred.height;        /* what it wants, not what it happens to have */
    }
    return h > 1 ? (Dimension)(h + 2 * bw) : 0;
}

static Dimension menubar_natural_width(Widget menubar)
{
    if (!menubar) return 0;
    Dimension bw = 0;
    XtVaGetValues(menubar, XmNborderWidth, &bw, NULL);
    XtWidgetGeometry preferred;
    memset(&preferred, 0, sizeof(preferred));
    XtGeometryResult res = XtQueryGeometry(menubar, NULL, &preferred);
    if ((res == XtGeometryYes || res == XtGeometryAlmost) &&
        (preferred.request_mode & CWWidth) && preferred.width > 1) {
        /* Leave small breathing room before the right-aligned Help cascade. */
        return (Dimension)(preferred.width + 2 * bw + 12);
    }
    return 0;
}

static Dimension menubar_height_for_width(Widget menubar, Dimension width)
{
    if (!menubar) return 0;
    if (width > 1) {
        Dimension bw = 0;
        XtVaGetValues(menubar, XmNborderWidth, &bw, NULL);
        XtWidgetGeometry intended, preferred;
        memset(&intended, 0, sizeof(intended));
        memset(&preferred, 0, sizeof(preferred));
        intended.request_mode = CWWidth;
        intended.width = (width > 2 * bw) ? (Dimension)(width - 2 * bw) : width;
        XtGeometryResult res = XtQueryGeometry(menubar, &intended, &preferred);
        if ((res == XtGeometryYes || res == XtGeometryAlmost) &&
            (preferred.request_mode & CWHeight) && preferred.height > 1) {
            return (Dimension)(preferred.height + 2 * bw);
        }
    }
    return natural_height(menubar);
}

static Dimension natural_width(const AppState *app)
{
    double s = calc_dpi_scale(app);
    Dimension col_w = scale_dim(KEY_COLUMN_WIDTH, s);
    Dimension pad_w = scale_dim(40, s);
    Dimension want = (Dimension)(ck_calc_keypad_columns(app) * col_w + pad_w +
                                 history_panel_width(app));
    Dimension menu_w = menubar_natural_width(app ? app->menubar : NULL);
    return (menu_w > want) ? menu_w : want;
}

static Dimension natural_window_height(const AppState *app, Dimension for_width)
{
    double s = calc_dpi_scale(app);
    Dimension menu_h = menubar_height_for_width(app->menubar, for_width);
    if (menu_h == 0) menu_h = scale_dim(28, s);
    /* Compute the two-line display height directly from font metrics rather
     * than reading a mutable widget height that transient layout could alter. */
    Dimension display_h = scale_dim(58, s);
    if (app->display_label && app->display_frame) {
        Dimension lines = display_canvas_natural_height((AppState *)app);
        Dimension shadow = 0, margin = 0;
        XtVaGetValues(app->display_frame, XmNshadowThickness, &shadow, XmNmarginHeight, &margin, NULL);
        if (lines > 1) display_h = (Dimension)(lines + 2 * (shadow + margin));
    }
    Dimension margin_h = scale_dim(8, s);
    if (app->content_form) {
        XtVaGetValues(app->content_form, XmNmarginHeight, &margin_h, NULL);
    }
    Dimension panel_h = 0;
    if (app->mode == 2 && app->prog_panel) {
        panel_h = natural_height(app->prog_panel);
        if (panel_h == 0) panel_h = scale_dim(120, s);
        panel_h = (Dimension)(panel_h + scale_dim(6, s)); /* its offset below the display */
    }
    /* what a key wanted when it was made, before it was given a size or a face */
    Dimension min_key_h = scale_dim(12, s);
    Dimension key_h = app->key_height > min_key_h ? app->key_height : scale_dim(26, s);
    Dimension row_gap = scale_dim(KEY_ROW_GAP, s);
    Dimension keypad_h = (Dimension)(ck_calc_keypad_rows(app) * (key_h + row_gap));

    /* menu bar, 6px, then the content: margin, display, panel, 8px, keypad, margin */
    return (Dimension)(menu_h + scale_dim(6, s) + 2 * margin_h + display_h +
                       panel_h + scale_dim(8, s) + keypad_h);
}

void ck_calc_window_setup(AppState *app)
{
    if (!app || !app->shell) return;
    XtVaSetValues(app->shell,
                  XmNmwmDecorations,   (int)MWM_DECOR_ALL,
                  XmNmwmFunctions,     (int)MWM_FUNC_ALL,
                  XmNallowShellResize, False,
                  /* State the base size. Left out, the Motif window managers
                   * take the first minimum size they see as the base and
                   * never let the window go below it again, so a window
                   * that began in a wide mode could not become narrow. */
                  XmNbaseWidth,        0,
                  XmNbaseHeight,       0,
                  XmNwidthInc,         1,
                  XmNheightInc,        1,
                  NULL);
}

void ck_calc_window_fit(AppState *app, bool keep_larger)
{
    if (!app || !app->shell || !app->main_window || !app->main_form) return;
    Dimension want_w = natural_width(app);
    Dimension want_h = natural_window_height(app, want_w);
    Dimension w = want_w, h = want_h;
    if (keep_larger) {
        Dimension cur_w = 0, cur_h = 0;
        XtVaGetValues(app->shell, XmNwidth, &cur_w, XmNheight, &cur_h, NULL);
        if (cur_w > w) w = cur_w;
        if (cur_h > h) h = cur_h;
    }
    Dimension menu_h = menubar_height_for_width(app->menubar, w);
    if (menu_h == 0) menu_h = 28;
    Dimension work_h = (h > menu_h) ? (Dimension)(h - menu_h) : 1;

    Dimension cur_w = 0, cur_h = 0, form_w = 0, form_h = 0;
    XtVaGetValues(app->shell, XmNwidth, &cur_w, XmNheight, &cur_h, NULL);
    XtVaGetValues(app->main_form, XmNwidth, &form_w, XmNheight, &form_h, NULL);
    if (cur_w != w || cur_h != h || form_w != w || form_h != work_h) {
        /* The content asks for its size first, with the old limits out of
         * the way; a window manager grants a shell only what its size hints
         * allow at the moment of asking. */
        XtVaSetValues(app->shell,
                      XmNallowShellResize, True,
                      XmNminWidth,  1,
                      XmNminHeight, 1,
                      NULL);
        XtVaSetValues(app->main_form, XmNwidth, w, XmNheight, work_h, NULL);
        XtVaSetValues(app->main_window, XmNwidth, w, XmNheight, h, NULL);
        XtVaSetValues(app->shell, XmNwidth, w, XmNheight, h, NULL);
    }
    display_canvas_sync_metrics(app);
    XtVaSetValues(app->shell,
                  XmNminWidth,         want_w,
                  XmNminHeight,        want_h,
                  XmNallowShellResize, False,
                  NULL);
}
