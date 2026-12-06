#include "display_canvas.h"

#include <string.h>

#include <Xm/DrawingA.h>
#include <X11/Xlib.h>

#include "key_face.h"
#include "../logic/display_markup.h"
#include "../../shared/dpi_utils.h"

#define CANVAS_MARGIN_X_BASE 6
#define CANVAS_MARGIN_Y_BASE 4

static Widget g_font_reference;

static double canvas_scale(const AppState *app)
{
    Widget ref = (app && app->display_label) ? app->display_label : g_font_reference;
    return ck_dpi_get_widget_scale(ref);
}

static int canvas_margin_x(const AppState *app)
{
    return ck_dpi_scale_px(CANVAS_MARGIN_X_BASE, canvas_scale(app));
}

static int canvas_margin_y(const AppState *app)
{
    return ck_dpi_scale_px(CANVAS_MARGIN_Y_BASE, canvas_scale(app));
}

/* Codes of the signs in the fonts they come from. */
#define LATIN1_TIMES  0xD7
#define LATIN1_DIVIDE 0xF7
#define SYMBOL_MINUS  0x2D
#define SYMBOL_PI     0x70
#define SYMBOL_RADICAL 0xD6

typedef struct {
    KeyFaceFontSet fonts;
    Boolean        notation;     /* the four fonts are there: draw mathematical notation */
    Boolean        use_rt;       /* Xft/renderTable mode (Modern Motif profiles) */
    XmRenderTable  rt;
    int            rt_height;
    int            rt_ascent;
    XFontStruct   *plain;        /* otherwise everything is set in this font */
} CanvasFonts;

static XmRenderTable g_fallback_xft_rt;
static double g_fallback_xft_scale;

static CanvasFonts canvas_fonts(AppState *app)
{
    CanvasFonts f;
    memset(&f, 0, sizeof(f));
    double scale = canvas_scale(app);
    Boolean hi_dpi = (scale > 1.05);

    /* At >1x DPI, skip legacy bitmap XLFD fonts so the display always scales with Xft. */
    if (!hi_dpi) {
        f.notation = key_face_fonts_for(g_font_reference, &f.fonts);
        if (f.notation) {
            f.plain = f.fonts.base;
            return f;
        }
    }

    /* Prefer the reference widget's Motif Xft RenderTable */
    if (g_font_reference) {
        XmRenderTable rt = NULL;
        XtVaGetValues(g_font_reference, XmNrenderTable, &rt, NULL);
        if (rt != NULL) {
            int h = 0, asc = 0, desc = 0;
            XmRenderTableGetDefaultFontExtents(rt, &h, &asc, &desc);
            if (h > 8) {
                f.use_rt = True;
                f.rt = rt;
                f.rt_height = h;
                f.rt_ascent = (asc > 0) ? asc : (h * 4 / 5);
                return f;
            }
        }
    }

    /* Otherwise create a DPI-scaled Xft render table instead of legacy "fixed" bitmap font */
    Widget ref_w = (app && app->display_label) ? app->display_label : g_font_reference;
    if (ref_w) {
        if (!g_fallback_xft_rt || fabs(scale - g_fallback_xft_scale) > 0.01) {
            if (g_fallback_xft_rt) {
                XmRenderTableFree(g_fallback_xft_rt);
                g_fallback_xft_rt = NULL;
            }
            g_fallback_xft_rt = ck_dpi_create_xft_render_table(ref_w, "sans-serif", NULL, 12);
            g_fallback_xft_scale = scale;
        }
        if (g_fallback_xft_rt) {
            int h = 0, asc = 0, desc = 0;
            XmRenderTableGetDefaultFontExtents(g_fallback_xft_rt, &h, &asc, &desc);
            if (h > 8) {
                f.use_rt = True;
                f.rt = g_fallback_xft_rt;
                f.rt_height = h;
                f.rt_ascent = (asc > 0) ? asc : (h * 4 / 5);
                return f;
            }
        }
    }

    /* Last-resort font list fallback */
    XmFontList list = NULL;
    if (g_font_reference) XtVaGetValues(g_font_reference, XmNfontList, &list, NULL);
    XmFontContext ctx = NULL;
    if (list && XmFontListInitFontContext(&ctx, list)) {
        XmStringCharSet charset = NULL;
        XFontStruct *font = NULL;
        Boolean got = XmFontListGetNextFont(ctx, &charset, &font);
        if (charset) XtFree(charset);
        XmFontListFreeFontContext(ctx);
        if (got && font) f.plain = font;
    }
    return f;
}

/* What one character of the text is drawn as. */
typedef struct {
    XFontStruct *font;
    char         code;       /* the character in that font; 0 draws nothing */
    Boolean      raised;
    int          width;
} Drawn;

static Drawn drawn_cell(const CanvasFonts *f, const DisplayCell *cell)
{
    Drawn d;
    d.raised = cell->raised && f->notation;
    d.font = d.raised ? f->fonts.small : f->plain;
    d.code = cell->ch;
    if (f->notation) {
        XFontStruct *symbol = d.raised ? f->fonts.symbol_small : f->fonts.symbol;
        switch (cell->glyph) {
            case DISPLAY_HIDDEN:  d.code = 0; break;
            case DISPLAY_TIMES:   d.code = (char)LATIN1_TIMES; break;
            case DISPLAY_DIVIDE:  d.code = (char)LATIN1_DIVIDE; break;
            case DISPLAY_MINUS:   d.font = symbol; d.code = (char)SYMBOL_MINUS; break;
            case DISPLAY_PI:      d.font = symbol; d.code = (char)SYMBOL_PI; break;
            case DISPLAY_RADICAL: d.font = symbol; d.code = (char)SYMBOL_RADICAL; break;
            default: break;
        }
    }
    d.width = (d.code && d.font) ? XTextWidth(d.font, &d.code, 1) : 0;
    return d;
}

/* Lay the text out: what each character is drawn as, and the x position of
 * every boundary between characters (xs[0..len], from the start of the text). */
static size_t layout(AppState *app, const CanvasFonts *f, const char *text,
                     Drawn *drawn, int *xs)
{
    size_t len = strlen(text);
    static DisplayCell cells[MAX_DISPLAY_LEN + 16];
    if (f->notation) {
        display_markup(text, app->decimal_char, cells);
    } else {
        for (size_t i = 0; i < len; ++i) {
            cells[i].glyph = DISPLAY_TEXT;
            cells[i].raised = false;
            cells[i].ch = text[i];
        }
    }
    int x = 0;
    for (size_t i = 0; i < len; ++i) {
        drawn[i] = drawn_cell(f, &cells[i]);
        xs[i] = x;
        x += drawn[i].width;
    }
    xs[len] = x;
    return len;
}

static const char *shown_text(const AppState *app)
{
    return app->notice_text[0] ? app->notice_text : app->display;
}

static int line_height(const CanvasFonts *f)
{
    if (f->use_rt) return f->rt_height;
    return f->plain ? (f->plain->ascent + f->plain->descent) : 16;
}

/* The top of the value line: below the line of indicators. */
static int value_top(const AppState *app, const CanvasFonts *f)
{
    return canvas_margin_y(app) + line_height(f) + ck_dpi_scale_px(2, canvas_scale(app));
}

/* Where the text starts so that it ends at the right edge, or is scrolled
 * so that the caret, or without one its end, is in view. */
static int text_origin(const int *xs, size_t len, int cursor, int left, int avail, int *scroll)
{
    int total = xs[len];
    if (total <= avail) {
        if (scroll) *scroll = 0;
        return left + avail - total;
    }
    int at = total - avail;                       /* showing the end */
    if (scroll) {
        int focus = (cursor >= 0) ? xs[cursor] : total;
        at = (cursor < 0) ? total - avail : *scroll;
        if (focus - at > avail) at = focus - avail;
        if (focus - at < 0) at = focus;
        if (at > total - avail) at = total - avail;
        if (at < 0) at = 0;
        *scroll = at;
    }
    return left - at;
}

static void draw_text(Display *dpy, Window win, GC gc, const CanvasFonts *f,
                      const Drawn *drawn, const int *xs, size_t len, int origin, int top)
{
    int baseline = top + f->plain->ascent;
    for (size_t i = 0; i < len; ++i) {
        if (!drawn[i].code || !drawn[i].font) continue;
        int y = drawn[i].raised ? top + drawn[i].font->ascent - 1 : baseline;
        XSetFont(dpy, gc, drawn[i].font->fid);
        XDrawString(dpy, win, gc, origin + xs[i], y, &drawn[i].code, 1);
    }
}

static void expose(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app || !XtIsRealized(w)) return;
    Display *dpy = XtDisplay(w);
    Window win = XtWindow(w);
    CanvasFonts f = canvas_fonts(app);
    if (!f.plain && !f.use_rt) return;

    Dimension width = 0, height = 0;
    Pixel fg = 0, bg = 0;
    XtVaGetValues(w, XmNwidth, &width, XmNheight, &height, XmNforeground, &fg, XmNbackground, &bg, NULL);
    int mx = canvas_margin_x(app);
    int my = canvas_margin_y(app);
    int status_gap = ck_dpi_scale_px(12, canvas_scale(app));
    int avail = (int)width - 2 * mx;
    if (avail < 4) return;

    XClearWindow(dpy, win);
    GC gc = XCreateGC(dpy, win, 0, NULL);
    XSetForeground(dpy, gc, fg);

    if (f.use_rt) {
        int status_w = 0;
        XRectangle full_clip = { (short)mx, 0, (unsigned short)avail, height };
        if (app->status_text[0]) {
            XmString sx = XmStringCreateLocalized(app->status_text);
            Dimension sw = 0, sh = 0;
            XmStringExtent(f.rt, sx, &sw, &sh);
            XmStringDraw(dpy, win, f.rt, sx, gc,
                         mx, my, sw + 4,
                         XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &full_clip);
            XmStringFree(sx);
            status_w = (int)sw + status_gap;
        }
        if (app->info_text[0] && avail - status_w > 4) {
            XmString ix = XmStringCreateLocalized(app->info_text);
            XRectangle iclip = { (short)(mx + status_w), 0,
                                 (unsigned short)(avail - status_w), height };
            XmStringDraw(dpy, win, f.rt, ix, gc,
                         mx + status_w, my,
                         (Dimension)(avail - status_w),
                         XmALIGNMENT_END, XmSTRING_DIRECTION_L_TO_R, &iclip);
            XmStringFree(ix);
        }
        const char *text = shown_text(app);
        int top = value_top(app, &f);
        XmString vx = XmStringCreateLocalized((char *)text);
        XmStringDraw(dpy, win, f.rt, vx, gc,
                     mx, top, (Dimension)avail,
                     XmALIGNMENT_END, XmSTRING_DIRECTION_L_TO_R, &full_clip);
        XmStringFree(vx);
        XFreeGC(dpy, gc);
        return;
    }

    static Drawn drawn[MAX_DISPLAY_LEN + 16];
    static int xs[MAX_DISPLAY_LEN + 17];

    /* The upper line: indicators at the left, what led to the value at the right. */
    int status_w = 0;
    if (app->status_text[0]) {
        size_t n = strlen(app->status_text);
        XSetFont(dpy, gc, f.plain->fid);
        XDrawString(dpy, win, gc, mx, my + f.plain->ascent,
                    app->status_text, (int)n);
        status_w = XTextWidth(f.plain, app->status_text, (int)n) + status_gap;
    }
    if (app->info_text[0] && avail - status_w > 0) {
        size_t len = layout(app, &f, app->info_text, drawn, xs);
        int left = mx + status_w;
        XRectangle clip = { (short)left, 0, (unsigned short)(avail - status_w), height };
        XSetClipRectangles(dpy, gc, 0, 0, &clip, 1, Unsorted);
        draw_text(dpy, win, gc, &f, drawn, xs, len,
                  text_origin(xs, len, -1, left, avail - status_w, NULL), my);
    }

    /* The value line. */
    const char *text = shown_text(app);
    size_t len = layout(app, &f, text, drawn, xs);
    int cursor = app->notice_text[0] ? -1 : app->display_cursor;
    if (cursor > (int)len) cursor = (int)len;
    int origin = text_origin(xs, len, cursor, mx, avail, &app->display_scroll);
    XRectangle clip = { (short)mx, 0, (unsigned short)(avail > 0 ? avail : 1), height };
    XSetClipRectangles(dpy, gc, 0, 0, &clip, 1, Unsorted);
    int top = value_top(app, &f);
    draw_text(dpy, win, gc, &f, drawn, xs, len, origin, top);
    if (cursor >= 0) {
        /* a caret as high as the text it stands in: shorter within an exponent */
        Boolean raised = (cursor > 0 && drawn[cursor - 1].raised && drawn[cursor - 1].code) ||
                         (cursor > 0 && cursor < (int)len && drawn[cursor].raised && !drawn[cursor - 1].code);
        int bottom = raised ? top + (f.plain->ascent * 3) / 5 : top + line_height(&f);
        int x = origin + xs[cursor];
        if (x < mx) x = mx;
        if (x > mx + avail - 1) x = mx + avail - 1;
        XDrawLine(dpy, win, gc, x, top, x, bottom - 1);
    }
    XFreeGC(dpy, gc);
}

static void input(Widget w, XtPointer client_data, XtPointer call_data)
{
    AppState *app = (AppState *)client_data;
    XmDrawingAreaCallbackStruct *cbs = (XmDrawingAreaCallbackStruct *)call_data;
    if (!app || !cbs || !cbs->event || cbs->event->type != ButtonPress) return;
    if (cbs->event->xbutton.button != Button1 || app->notice_text[0]) return;
    CanvasFonts f = canvas_fonts(app);
    if (cbs->event->xbutton.y < value_top(app, &f)) return;
    if (f.use_rt) {
        ck_calc_display_clicked(app, (int)strlen(app->display));
        return;
    }
    if (!f.plain) return;
    static Drawn drawn[MAX_DISPLAY_LEN + 16];
    static int xs[MAX_DISPLAY_LEN + 17];
    size_t len = layout(app, &f, app->display, drawn, xs);
    Dimension width = 0;
    XtVaGetValues(w, XmNwidth, &width, NULL);
    int mx = canvas_margin_x(app);
    int avail = (int)width - 2 * mx;
    int scroll = app->display_scroll;
    int origin = text_origin(xs, len, app->display_cursor, mx, avail, &scroll);
    int px = cbs->event->xbutton.x - origin;
    int best = 0;
    for (size_t i = 0; i <= len; ++i) {
        int d_best = px > xs[best] ? px - xs[best] : xs[best] - px;
        int d_here = px > xs[i] ? px - xs[i] : xs[i] - px;
        if (d_here <= d_best) best = (int)i;
    }
    ck_calc_display_clicked(app, best);
}

Dimension display_canvas_natural_height(AppState *app)
{
    int my = canvas_margin_y(app);
    int gap = ck_dpi_scale_px(2, canvas_scale(app));
    if (!app) return (Dimension)(2 * 16 + gap + 2 * my);
    CanvasFonts f = canvas_fonts(app);
    int line = (f.plain || f.use_rt) ? line_height(&f) : ck_dpi_scale_px(16, canvas_scale(app));
    return (Dimension)(2 * line + gap + 2 * my);
}

void display_canvas_sync_metrics(AppState *app)
{
    if (!app || !app->display_label) return;
    Dimension label_h = display_canvas_natural_height(app);
    XtVaSetValues(app->display_label,
                  XmNheight, label_h,
                  NULL);
    if (app->display_frame) {
        Dimension shadow = 0, margin = 0;
        XtVaGetValues(app->display_frame,
                      XmNshadowThickness, &shadow,
                      XmNmarginHeight,    &margin,
                      NULL);
        XtVaSetValues(app->display_frame,
                      XmNheight, (Dimension)(label_h + 2 * (shadow + margin)),
                      NULL);
    }
}

Widget display_canvas_create(AppState *app, Widget parent, Widget font_reference)
{
    g_font_reference = font_reference;
    Widget canvas = XtVaCreateWidget("displayLines", xmDrawingAreaWidgetClass, parent,
                                     XmNtraversalOn, False, NULL);
    app->display_label = canvas;
    /* two lines of the interface font and the air around them */
    display_canvas_sync_metrics(app);
    XtAddCallback(canvas, XmNexposeCallback, expose, app);
    XtAddCallback(canvas, XmNinputCallback, input, app);
    XtManageChild(canvas);
    return canvas;
}

void display_canvas_redraw(AppState *app)
{
    if (!app || !app->display_label || !XtIsRealized(app->display_label)) return;
    XClearArea(XtDisplay(app->display_label), XtWindow(app->display_label), 0, 0, 0, 0, True);
}
