#include "window_metrics.h"

#include <string.h>

#include <X11/Xlib.h>
#include <Xm/MwmUtil.h>

#include "history_panel.h"
#include "keypad_layout.h"

/* The window is as large as its keys need at their natural size, and may be
 * made larger: the keypad then grows with it. It cannot be made smaller. */

#define KEY_COLUMN_WIDTH 60
#define KEY_ROW_GAP 6            /* the 3px above and below each key */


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

static Dimension natural_width(const AppState *app)
{
    return (Dimension)(ck_calc_keypad_columns(app) * KEY_COLUMN_WIDTH + 40 +
                       history_panel_width(app));
}

static Dimension natural_window_height(const AppState *app)
{
    Dimension menu_h = natural_height(app->menubar);
    if (menu_h == 0) menu_h = 28;
    /* The display has the height it was created with; the frame around it,
     * asked for its wish, would answer for an empty frame. */
    Dimension display_h = 58;
    if (app->display_label && app->display_frame) {
        Dimension lines = 0, shadow = 0, margin = 0;
        XtVaGetValues(app->display_label, XmNheight, &lines, NULL);
        XtVaGetValues(app->display_frame, XmNshadowThickness, &shadow, XmNmarginHeight, &margin, NULL);
        if (lines > 1) display_h = (Dimension)(lines + 2 * (shadow + margin));
    }
    Dimension margin_h = 8;
    if (app->content_form) {
        XtVaGetValues(app->content_form, XmNmarginHeight, &margin_h, NULL);
    }
    Dimension panel_h = 0;
    if (app->mode == 2 && app->prog_panel) {
        panel_h = natural_height(app->prog_panel);
        if (panel_h == 0) panel_h = 120;
        panel_h += 6;                /* its offset below the display */
    }
    /* what a key wanted when it was made, before it was given a size or a face */
    Dimension key_h = app->key_height > 12 ? app->key_height : 26;
    Dimension keypad_h = (Dimension)(ck_calc_keypad_rows(app) * (key_h + KEY_ROW_GAP));

    /* menu bar, 6px, then the content: margin, display, panel, 8px, keypad, margin */
    return (Dimension)(menu_h + 6 + 2 * margin_h + display_h + panel_h + 8 + keypad_h);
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
    if (!app || !app->shell || !app->main_form) return;
    Dimension want_w = natural_width(app);
    Dimension want_h = natural_window_height(app);
    Dimension w = want_w, h = want_h;
    if (keep_larger) {
        Dimension cur_w = 0, cur_h = 0;
        XtVaGetValues(app->shell, XmNwidth, &cur_w, XmNheight, &cur_h, NULL);
        if (cur_w > w) w = cur_w;
        if (cur_h > h) h = cur_h;
    }
    Dimension cur_w = 0, cur_h = 0;
    XtVaGetValues(app->shell, XmNwidth, &cur_w, XmNheight, &cur_h, NULL);
    if (cur_w != w || cur_h != h) {
        /* The content asks for its size first, with the old limits out of
         * the way; a window manager grants a shell only what its size hints
         * allow at the moment of asking. */
        XtVaSetValues(app->shell,
                      XmNallowShellResize, True,
                      XmNminWidth,  1,
                      XmNminHeight, 1,
                      NULL);
        XtVaSetValues(app->main_form, XmNwidth, w, XmNheight, h, NULL);
        XtVaSetValues(app->shell, XmNwidth, w, XmNheight, h, NULL);
    }
    XtVaSetValues(app->shell,
                  XmNminWidth,         want_w,
                  XmNminHeight,        want_h,
                  XmNallowShellResize, False,
                  NULL);
}
