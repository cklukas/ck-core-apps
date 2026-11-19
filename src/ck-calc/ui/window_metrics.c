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
#define KEYPAD_ROWS 5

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
    Dimension display_h = natural_height(app->display_frame);
    if (display_h == 0) display_h = 58;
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
    /* a digit key's own wish is the natural row height */
    Dimension key_h = natural_height(app->btn_digits[7]);
    if (key_h < 20) key_h = 26;
    Dimension keypad_h = (Dimension)(KEYPAD_ROWS * (key_h + KEY_ROW_GAP));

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
    XtVaSetValues(app->shell,
                  XmNminWidth,  want_w,
                  XmNminHeight, want_h,
                  XmNwidth,     w,
                  XmNheight,    h,
                  NULL);
    if (XtIsRealized(app->shell)) {
        XResizeWindow(XtDisplay(app->shell), XtWindow(app->shell), w, h);
    }
}
