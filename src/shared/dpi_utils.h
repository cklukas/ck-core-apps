#ifndef CK_SHARED_DPI_UTILS_H
#define CK_SHARED_DPI_UTILS_H

#include <math.h>
#include <Xm/Display.h>
#include <Xm/Xm.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*CkScaleChangeProc)(Widget widget,
                                  double old_scale,
                                  double new_scale,
                                  XtPointer closure);

extern Boolean _XmRegisterScaleChange(Widget widget,
                                      CkScaleChangeProc proc,
                                      XtPointer closure);
extern void _XmUnregisterScaleChange(Widget widget,
                                     CkScaleChangeProc proc,
                                     XtPointer closure);

static inline double ck_dpi_get_widget_scale(Widget w)
{
    double s = 1.0;
    if (w && XmGetWidgetScale(w, &s) && (s == s) && s > 0.25 && s < 16.0) {
        if (s < 1.0) s = 1.0;
        if (s > 4.0) s = 4.0;
        return s;
    }
    return 1.0;
}

static inline int ck_dpi_scale_px(int base_px, double scale)
{
    if (base_px == 0) return 0;
    if (!(scale == scale) || scale < 1.0 || scale > 16.0) scale = 1.0;
    double d = (double)base_px * scale;
    long v = (long)(d >= 0.0 ? d + 0.5 : d - 0.5);
    if (base_px > 0 && v < 1) v = 1;
    if (base_px < 0 && v > -1) v = -1;
    return (int)v;
}

static inline Dimension ck_dpi_scale_dim(Dimension base_dim, double scale)
{
    if (base_dim == 0) return 0;
    int v = ck_dpi_scale_px((int)base_dim, scale);
    if (v < 1) v = 1;
    if (v > 32767) v = 32767;
    return (Dimension)v;
}

static inline Boolean ck_dpi_register_scale_change(Widget w,
                                                   CkScaleChangeProc proc,
                                                   XtPointer closure)
{
    if (!w || !proc) return False;
    return _XmRegisterScaleChange(w, proc, closure);
}

static inline void ck_dpi_unregister_scale_change(Widget w,
                                                  CkScaleChangeProc proc,
                                                  XtPointer closure)
{
    if (!w || !proc) return;
    _XmUnregisterScaleChange(w, proc, closure);
}

/*
 * Create a Motif Xft XmRenderTable for the given family, optional style
 * (e.g. "Bold" or NULL), and point size (at 96 DPI). Motif automatically
 * scales XmFONT_IS_XFT render tables when the widget's DPI changes live.
 * Caller owns the returned XmRenderTable and should free it with
 * XmRenderTableFree() after passing it to XtVaSetValues(..., XmNrenderTable, rt, NULL).
 */
static inline XmRenderTable ck_dpi_create_xft_render_table(Widget w,
                                                           const char *family,
                                                           const char *style,
                                                           int point_size)
{
    if (!w) return NULL;
    if (!family || !family[0]) family = "sans-serif";
    if (point_size < 6) point_size = 6;
    Arg args[6];
    int n = 0;
    XtSetArg(args[n], XmNfontType, XmFONT_IS_XFT); n++;
    XtSetArg(args[n], XmNfontName, (char *)family); n++;
    if (style && style[0]) {
        XtSetArg(args[n], XmNfontStyle, (char *)style); n++;
    }
    XtSetArg(args[n], XmNfontSize, point_size); n++;
    XmRendition rend = XmRenditionCreate(w, (XmStringTag)XmFONTLIST_DEFAULT_TAG, args, n);
    if (!rend) return NULL;
    XmRenderTable rt = XmRenderTableAddRenditions(NULL, &rend, 1, XmMERGE_NEW);
    XmRenditionFree(rend);
    return rt;
}

#ifdef __cplusplus
}
#endif

#endif /* CK_SHARED_DPI_UTILS_H */
