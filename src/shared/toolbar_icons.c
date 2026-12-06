#include "toolbar_icons.h"
#include "dpi_utils.h"

#include <X11/Xlib.h>
#include <Xm/Gadget.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/Xm.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static double query_screen_scale(Display *dpy, int screen)
{
    const char *env = getenv("CK_TOOLBAR_ICON_SCALE");
    if (env && env[0]) {
        double v = atof(env);
        if (v >= 0.75 && v <= 3.0)
            return v;
    }
    int w_px = DisplayWidth(dpy, screen);
    int w_mm = DisplayWidthMM(dpy, screen);
    if (w_px > 0 && w_mm > 10) {
        double dpi = ((double)w_px * 25.4) / (double)w_mm;
        if (dpi >= 168.0) return 2.0;
        if (dpi >= 120.0) return 1.5;
    }
    return 1.0;
}

static Boolean find_icon_png_path(const char *icon_name,
                                  int target_px,
                                  char *out_path,
                                  size_t out_len)
{
    if (!icon_name || !icon_name[0] || !out_path || out_len == 0)
        return False;

    int sizes[5];
    int nsizes = 0;
    sizes[nsizes++] = target_px;
    const int std_sizes[] = { 24, 32, 48, 16 };
    for (size_t i = 0; i < sizeof(std_sizes) / sizeof(std_sizes[0]); ++i) {
        if (std_sizes[i] != target_px)
            sizes[nsizes++] = std_sizes[i];
    }

    char exe_dir[PATH_MAX] = "";
    char dev_dir1[PATH_MAX] = "";
    char dev_dir2[PATH_MAX] = "";
    char pfx_dir[PATH_MAX] = "";
    ssize_t elen = readlink("/proc/self/exe", exe_dir, sizeof(exe_dir) - 1);
    if (elen > 0) {
        exe_dir[elen] = '\0';
        char *slash = strrchr(exe_dir, '/');
        if (slash) {
            *slash = '\0';
            snprintf(dev_dir1, sizeof(dev_dir1), "%s/../../data/icons/toolbar", exe_dir);
            snprintf(dev_dir2, sizeof(dev_dir2), "%s/../data/icons/toolbar", exe_dir);
            snprintf(pfx_dir, sizeof(pfx_dir), "%s/../share/ck-core/icons/toolbar", exe_dir);
        }
    }

    const char *env_dir = getenv("CK_TOOLBAR_ICON_DIR");
    const char *roots[8];
    int nroots = 0;
    if (env_dir && env_dir[0]) roots[nroots++] = env_dir;
    if (dev_dir1[0]) roots[nroots++] = dev_dir1;
    if (dev_dir2[0]) roots[nroots++] = dev_dir2;
    if (pfx_dir[0]) roots[nroots++] = pfx_dir;
#ifdef CK_TOOLBAR_ICON_BUILD_SRC_DIR
    roots[nroots++] = CK_TOOLBAR_ICON_BUILD_SRC_DIR;
#endif
    roots[nroots++] = "/usr/local/share/ck-core/icons/toolbar";
    roots[nroots++] = "/usr/share/ck-core/icons/toolbar";
    roots[nroots++] = "/usr/dt/appconfig/icons/C/toolbar";

    for (int r = 0; r < nroots; ++r) {
        for (int s = 0; s < nsizes; ++s) {
            char cand[PATH_MAX];
            snprintf(cand, sizeof(cand), "%s/%dx%d/%s.png",
                     roots[r], sizes[s], sizes[s], icon_name);
            if (access(cand, R_OK) == 0) {
                snprintf(out_path, out_len, "%s", cand);
                return True;
            }
        }
    }
    return False;
}

static Pixmap render_png_on_surface(Display *dpy,
                                    int screen,
                                    Colormap cmap,
                                    cairo_surface_t *png_surf,
                                    int target_px,
                                    Pixel surface_pixel)
{
    int src_w = cairo_image_surface_get_width(png_surf);
    int src_h = cairo_image_surface_get_height(png_surf);
    if (src_w <= 0 || src_h <= 0 || target_px <= 0)
        return XmUNSPECIFIED_PIXMAP;

    XColor xc;
    memset(&xc, 0, sizeof(xc));
    xc.pixel = surface_pixel;
    XQueryColor(dpy, cmap, &xc);

    Window root = RootWindow(dpy, screen);
    int depth = DefaultDepth(dpy, screen);
    Visual *vis = DefaultVisual(dpy, screen);
    Pixmap pix = XCreatePixmap(dpy, root, (unsigned int)target_px, (unsigned int)target_px,
                               (unsigned int)depth);
    if (!pix)
        return XmUNSPECIFIED_PIXMAP;

    cairo_surface_t *dst = cairo_xlib_surface_create(dpy, pix, vis, target_px, target_px);
    cairo_t *cr = cairo_create(dst);

    cairo_set_source_rgb(cr,
                         (double)xc.red / 65535.0,
                         (double)xc.green / 65535.0,
                         (double)xc.blue / 65535.0);
    cairo_paint(cr);

    double sx = (double)target_px / (double)src_w;
    double sy = (double)target_px / (double)src_h;
    double sc = sx < sy ? sx : sy;
    double dw = (double)src_w * sc;
    double dh = (double)src_h * sc;
    double ox = ((double)target_px - dw) * 0.5;
    double oy = ((double)target_px - dh) * 0.5;

    cairo_save(cr);
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, sc, sc);
    cairo_set_source_surface(cr, png_surf, 0.0, 0.0);
    Boolean integer_scale = (src_w == target_px && src_h == target_px) ||
                            (target_px > src_w && (target_px % src_w) == 0 &&
                             target_px > src_h && (target_px % src_h) == 0);
    cairo_pattern_set_filter(cairo_get_source(cr),
                             integer_scale
                                 ? CAIRO_FILTER_NEAREST
                                 : CAIRO_FILTER_BILINEAR);
    cairo_paint(cr);
    cairo_restore(cr);

    cairo_destroy(cr);
    cairo_surface_flush(dst);
    cairo_surface_destroy(dst);
    return pix;
}

Boolean ck_toolbar_apply_icon(Widget button,
                              const char *icon_name,
                              const char *tooltip_text,
                              int nominal_px)
{
    if (!button || !icon_name || !icon_name[0])
        return False;

    Widget host = XmIsGadget(button) ? XtParent(button) : button;
    if (!host)
        return False;

    Display *dpy = XtDisplayOfObject(button);
    if (!dpy)
        return False;
    int screen = DefaultScreen(dpy);
    if (nominal_px <= 0)
        nominal_px = 24;

    double scale = query_screen_scale(dpy, screen);
    const char *env = getenv("CK_TOOLBAR_ICON_SCALE");
    if (!env || !env[0]) {
        double ws = ck_dpi_get_widget_scale(host);
        if (ws > scale) scale = ws;
    }
    int target_px = 24;
    if (nominal_px <= 16) {
        target_px = scale >= 1.75 ? 32 : (scale >= 1.25 ? 24 : 16);
    } else {
        target_px = scale >= 1.75 ? 48 : (scale >= 1.25 ? 32 : 24);
    }

    char png_path[PATH_MAX];
    if (!find_icon_png_path(icon_name, target_px, png_path, sizeof(png_path)))
        return False;

    cairo_surface_t *png = cairo_image_surface_create_from_png(png_path);
    if (!png || cairo_surface_status(png) != CAIRO_STATUS_SUCCESS) {
        if (png)
            cairo_surface_destroy(png);
        return False;
    }

    Colormap cmap = DefaultColormap(dpy, screen);
    Pixel bg = 0, arm = 0;
    XtVaGetValues(host, XmNbackground, &bg, NULL);
    arm = bg;
    if (!XmIsGadget(button)) {
        XtVaGetValues(button, XmNbackground, &bg, XmNarmColor, &arm, NULL);
    } else {
        XtVaGetValues(button, XmNarmColor, &arm, NULL);
        if (arm == 0)
            arm = bg;
    }

    Pixmap norm_pix = render_png_on_surface(dpy, screen, cmap, png, target_px, bg);
    Pixmap arm_pix = render_png_on_surface(dpy, screen, cmap, png, target_px, arm);
    cairo_surface_destroy(png);

    if (norm_pix == XmUNSPECIFIED_PIXMAP)
        return False;

    XtVaSetValues(button,
                  XmNlabelType, XmPIXMAP,
                  XmNlabelPixmap, norm_pix,
                  XmNmarginWidth, 3,
                  XmNmarginHeight, 3,
                  NULL);
    if (arm_pix != XmUNSPECIFIED_PIXMAP) {
        XtVaSetValues(button, XmNarmPixmap, arm_pix, NULL);
    }
    if (tooltip_text && tooltip_text[0]) {
        XmString tip = XmStringCreateLocalized((String)tooltip_text);
        XtVaSetValues(button, XmNtoolTipString, tip, NULL);
        XmStringFree(tip);
    }
    return True;
}
