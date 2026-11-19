#include "sci_visuals.h"
#include "key_face.h"

#include <string.h>

#include <Xm/Xm.h>
#include <Xm/PushB.h>
#include <Xm/XmStrDefs.h>
#include <Xm/Label.h>
#include <Xm/DrawingA.h>
#include <X11/Xlib.h>
#include <X11/keysym.h>

static Boolean is_second_active_internal(const AppState *app)
{
    if (!app) return False;
    return app->second_latched ? True : False;
}

Boolean sci_visuals_is_second_active(const AppState *app)
{
    return is_second_active_internal(app);
}

static void set_button_label(Widget btn, const char *label)
{
    if (!btn || !label) return;
    key_face_set(btn, label);
}

void sci_visuals_register_button(AppState *app, const char *label, Widget button)
{
    if (!app || !label || !button) return;
    /* the keys whose face changes while 2nd is down, by their plain label */
    if (strcmp(label, "10^x") == 0)       app->btn_sci_10x = button;
    else if (strcmp(label, "log10") == 0) app->btn_sci_log10 = button;
    else if (strcmp(label, "sin") == 0)   app->btn_sci_sin = button;
    else if (strcmp(label, "cos") == 0)   app->btn_sci_cos = button;
    else if (strcmp(label, "tan") == 0)   app->btn_sci_tan = button;
    else if (strcmp(label, "sinh") == 0)  app->btn_sci_sinh = button;
    else if (strcmp(label, "cosh") == 0)  app->btn_sci_cosh = button;
    else if (strcmp(label, "tanh") == 0)  app->btn_sci_tanh = button;
}

void sci_visuals_forget_buttons(AppState *app)
{
    if (!app) return;
    app->btn_sci_10x = app->btn_sci_log10 = NULL;
    app->btn_sci_sin = app->btn_sci_cos = app->btn_sci_tan = NULL;
    app->btn_sci_sinh = app->btn_sci_cosh = app->btn_sci_tanh = NULL;
    app->second_latched = false;
    /* the cached colors belonged to the 2nd key that is gone */
    app->second_shadow_cached = False;
    app->second_color_cached = False;
}

static void refresh_second_button_labels(AppState *app, Boolean active)
{
    if (!app) return;
    struct {
        Widget      btn;
        const char  *normal;
        const char  *alt;
    } swaps[] = {
        { app->btn_sci_10x,  "10^x",    "2^x"   },
        { app->btn_sci_log10,"log10",   "log2"  },
        { app->btn_sci_sin,  "sin",     "asin"  },
        { app->btn_sci_cos,  "cos",     "acos"  },
        { app->btn_sci_tan,  "tan",     "atan"  },
        { app->btn_sci_sinh, "sinh",    "asinh" },
        { app->btn_sci_cosh, "cosh",    "acosh" },
        { app->btn_sci_tanh, "tanh",    "atanh" },
    };
    for (size_t i = 0; i < sizeof(swaps)/sizeof(swaps[0]); ++i) {
        Widget btn = swaps[i].btn;
        if (btn) {
            set_button_label(btn, active ? swaps[i].alt : swaps[i].normal);
        }
    }
}

void sci_visuals_update(AppState *app)
{
    if (!app || !app->btn_second) return;
    Boolean active = is_second_active_internal(app);
    if (!app->second_shadow_cached) {
        Pixel top = 0;
        Pixel bottom = 0;
        short thickness = 0;
        XtVaGetValues(app->btn_second,
                      XmNtopShadowColor, &top,
                      XmNbottomShadowColor, &bottom,
                      XmNshadowThickness, &thickness,
                      NULL);
        app->second_shadow_top = top;
        app->second_shadow_bottom = bottom;
        app->second_shadow_thickness = thickness;
        app->second_shadow_cached = True;
        app->second_thickness_cached = True;
    }
    Pixel top = app->second_shadow_top;
    Pixel bottom = app->second_shadow_bottom;
    if (active) {
        Pixel tmp = top;
        top = bottom;
        bottom = tmp;
    }
    if (!app->second_color_cached) {
        Pixel base_bg = 0;
        XtVaGetValues(app->btn_second,
                      XmNbackground, &base_bg,
                      NULL);
        app->second_bg_normal = base_bg;
        /* Latched, it takes the select color of its own background: the
         * look of a pressed toggle, distinct from the operator keys. */
        Pixel highlight = base_bg;
        Pixel fg = 0, top_shadow = 0, bottom_shadow = 0, select = 0;
        Colormap cmap = 0;
        XtVaGetValues(app->btn_second, XmNcolormap, &cmap, NULL);
        XmGetColors(XtScreen(app->btn_second), cmap, base_bg, &fg, &top_shadow, &bottom_shadow, &select);
        highlight = select;
        app->second_bg_active = highlight;
        app->second_color_cached = True;
    }
    Pixel bg = active ? app->second_bg_active : app->second_bg_normal;
    XtVaSetValues(app->btn_second,
                  XmNshadowType, active ? XmSHADOW_IN : XmSHADOW_OUT,
                  XmNtopShadowColor, top,
                  XmNbottomShadowColor, bottom,
                  XmNshadowThickness, app->second_shadow_thickness,
                  XmNbackground, bg,
                  NULL);
    refresh_second_button_labels(app, active);
}

void sci_visuals_release_second(AppState *app)
{
    if (!app || !app->second_latched) return;
    app->second_latched = false;
    sci_visuals_update(app);
}

void sci_visuals_toggle_button(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    app->second_latched = !app->second_latched;
    sci_visuals_update(app);
}

void sci_visuals_arm_button(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    if (sci_visuals_is_second_active(app)) {
        sci_visuals_update(app);
    }
}

void sci_visuals_second_button_event(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)cont;
    if (!event) return;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    switch (event->type) {
        case ButtonPress:
            if (sci_visuals_is_second_active(app)) {
                sci_visuals_update(app);
            }
            break;
        case ButtonRelease:
            break;
        default:
            break;
    }
}
