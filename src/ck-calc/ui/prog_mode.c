#include "prog_mode.h"

#include <stdio.h>
#include <string.h>

#include <Xm/DrawingA.h>
#include <Xm/Form.h>
#include <Xm/Label.h>
#include <X11/Xlib.h>

#include "history_panel.h"
#include "../app_state_utils.h"
#include "key_face.h"
#include "../logic/display_api.h"
#include "../../shared/dpi_utils.h"
#include <stdlib.h>

static const int READOUT_BASES[3] = { 16, 10, 8 };
static const char *READOUT_NAMES[3] = { "HEX", "DEC", "OCT" };

/* ---- the formula -------------------------------------------------------- */

/* The formula is edited at app->prog_cursor. What may be typed there depends
 * on what stands before it. */

static bool before(const AppState *app, const char *suffix)
{
    return prog_text_ends_with(app->prog_formula, app->prog_cursor, suffix);
}

static bool after_operator(const AppState *app)
{
    return prog_text_ends_in_operator(app->prog_formula, app->prog_cursor);
}

/* A value can begin here: at the start, after an operator, an opening
 * parenthesis, "NOT " or a sign. */
static bool at_value_start(const AppState *app)
{
    return app->prog_cursor == 0 || after_operator(app) || before(app, "(") ||
           before(app, "NOT ") || before(app, "-");
}

static bool insert(AppState *app, const char *text)
{
    return prog_text_insert(app->prog_formula, sizeof(app->prog_formula), &app->prog_cursor, text);
}

static void set_formula(AppState *app, const char *text)
{
    snprintf(app->prog_formula, sizeof(app->prog_formula), "%s", text);
    app->prog_cursor = strlen(app->prog_formula);
}

static void clear_error(AppState *app)
{
    if (app->calc_state.error_state) {
        app->calc_state.error_state = false;
        set_formula(app, "");
        app->prog_showing_result = false;
    }
}

/* Start typing a new value: a result on the display is replaced. */
static void begin_value(AppState *app)
{
    clear_error(app);
    if (app->prog_showing_result) {
        set_formula(app, "");
        app->prog_showing_result = false;
    }
}

/* Continue from what is there: a result becomes "ans", nothing becomes 0. */
static void begin_operator(AppState *app)
{
    clear_error(app);
    if (app->prog_showing_result) {
        set_formula(app, "ans");
        app->prog_showing_result = false;
    } else if (app->prog_formula[0] == '\0') {
        set_formula(app, "0");
    }
}

bool prog_mode_current_value(AppState *app, uint64_t *out)
{
    if (!app || !out || app->calc_state.error_state) return false;
    if (app->prog_showing_result) {
        *out = prog_wrap(app->prog_last_result, app->prog.bits);
        return true;
    }
    if (app->prog_formula[0] == '\0') {
        *out = 0;
        return true;
    }
    return prog_evaluate(app->prog_formula, &app->prog, &app->prog_last_result, out);
}

void prog_mode_set_value(AppState *app, uint64_t value)
{
    if (!app) return;
    app->calc_state.error_state = false;
    set_formula(app, "");
    app->prog_last_result = prog_wrap(value, app->prog.bits);
    app->prog_last_formula[0] = '\0';
    app->prog_showing_result = true;
    prog_mode_refresh(app);
}

void prog_mode_reset(AppState *app)
{
    if (!app) return;
    app->calc_state.error_state = false;
    set_formula(app, "");
    app->prog_showing_result = false;
    app->prog_last_result = 0;
    app->prog_last_formula[0] = '\0';
    prog_mode_refresh(app);
}

/* ---- keys --------------------------------------------------------------- */

void prog_mode_digit(AppState *app, char digit)
{
    if (!app) return;
    begin_value(app);
    /* a digit directly after "ans" or ")" would run into it */
    if (before(app, "ans") || before(app, ")")) return;
    if (prog_digit_fits(app->prog_formula, app->prog_cursor, &app->prog, digit)) {
        /* a lone 0 before the cursor is replaced rather than extended */
        size_t at = app->prog_cursor;
        const char *f = app->prog_formula;
        bool lone_zero = at > 0 && f[at - 1] == '0' &&
                         (at == 1 || f[at - 2] == ' ' || f[at - 2] == '(' || f[at - 2] == '-') &&
                         !((f[at] >= '0' && f[at] <= '9') || (f[at] >= 'A' && f[at] <= 'F'));
        if (lone_zero) prog_text_backspace(app->prog_formula, &app->prog_cursor);
        char text[2] = { digit, '\0' };
        insert(app, text);
    }
    prog_mode_refresh(app);
}

void prog_mode_operator(AppState *app, const char *word)
{
    if (!app || !word) return;
    if (strcmp(word, "NOT") == 0) {
        /* a prefix: it applies to the value that follows, or to the result */
        clear_error(app);
        if (app->prog_showing_result) {
            set_formula(app, "NOT ans");
            app->prog_showing_result = false;
        } else if (at_value_start(app)) {
            insert(app, "NOT ");
        }
        prog_mode_refresh(app);
        return;
    }
    begin_operator(app);
    if (app->prog_cursor == 0 || before(app, "NOT ") || before(app, "(") || before(app, "-")) {
        prog_mode_refresh(app);      /* nothing to operate on yet */
        return;
    }
    if (after_operator(app)) {
        prog_text_backspace(app->prog_formula, &app->prog_cursor);   /* the newer operator wins */
    }
    char text[16];
    snprintf(text, sizeof(text), " %s ", word);
    insert(app, text);
    prog_mode_refresh(app);
}

void prog_mode_arith(AppState *app, char op)
{
    if (!app) return;
    if (op == '-' && !app->prog_showing_result && !app->calc_state.error_state &&
        (app->prog_cursor == 0 || after_operator(app) || before(app, "(") || before(app, "NOT "))) {
        insert(app, "-");            /* a sign, not a subtraction */
        prog_mode_refresh(app);
        return;
    }
    char word[2] = { op, '\0' };
    prog_mode_operator(app, word);
}

void prog_mode_paren(AppState *app, char paren)
{
    if (!app) return;
    if (paren == '(') {
        begin_value(app);
        if (at_value_start(app)) insert(app, "(");
    } else {
        clear_error(app);
        if (!app->prog_showing_result && app->prog_cursor > 0 &&
            !after_operator(app) && !before(app, "(") && !before(app, "NOT ") && !before(app, "-")) {
            /* only where a parenthesis is open before the cursor */
            int depth = 0;
            for (size_t i = 0; i < app->prog_cursor; ++i) {
                if (app->prog_formula[i] == '(') depth++;
                if (app->prog_formula[i] == ')') depth--;
            }
            if (depth > 0) insert(app, ")");
        }
    }
    prog_mode_refresh(app);
}

void prog_mode_backspace(AppState *app)
{
    if (!app) return;
    if (app->calc_state.error_state || app->prog_showing_result) {
        prog_mode_reset(app);
        return;
    }
    if (prog_text_backspace(app->prog_formula, &app->prog_cursor)) prog_mode_refresh(app);
}

void prog_mode_delete(AppState *app)
{
    if (!app || app->calc_state.error_state || app->prog_showing_result) return;
    if (prog_text_delete(app->prog_formula, &app->prog_cursor)) prog_mode_refresh(app);
}

void prog_mode_move_cursor(AppState *app, int where)
{
    if (!app || app->calc_state.error_state || app->prog_showing_result) return;
    switch (where) {
        case -2: app->prog_cursor = 0; break;
        case -1: prog_text_left(app->prog_formula, &app->prog_cursor); break;
        case 1:  prog_text_right(app->prog_formula, &app->prog_cursor); break;
        default: app->prog_cursor = strlen(app->prog_formula); break;
    }
    prog_mode_refresh(app);
}

void prog_mode_place_cursor(AppState *app, size_t index)
{
    if (!app || app->calc_state.error_state || app->prog_showing_result) return;
    if (app->prog_formula[0] == '\0') return;
    prog_text_set_cursor(app->prog_formula, &app->prog_cursor, index);
    prog_mode_refresh(app);
}

void prog_mode_equals(AppState *app)
{
    if (!app) return;
    if (app->calc_state.error_state) {
        prog_mode_reset(app);
        return;
    }
    if (app->prog_showing_result || app->prog_formula[0] == '\0') return;
    uint64_t value = 0;
    if (!prog_evaluate(app->prog_formula, &app->prog, &app->prog_last_result, &value)) {
        set_formula(app, "");
        app->prog_showing_result = false;
        app->calc_state.error_state = true;
        prog_mode_refresh(app);
        return;
    }
    snprintf(app->prog_last_formula, sizeof(app->prog_last_formula), "%s", app->prog_formula);
    set_formula(app, "");
    app->prog_last_result = value;
    app->prog_showing_result = true;
    prog_mode_refresh(app);

    DD as_number = app->prog.is_signed ? dd_from_int(prog_as_signed(value, app->prog.bits))
                                       : dd_from_uint(value);
    history_panel_add(app, app->prog_last_formula, app->display, as_number);
}

void prog_mode_negate(AppState *app)
{
    if (!app) return;
    uint64_t value = 0;
    if (!prog_mode_current_value(app, &value)) return;
    prog_mode_set_value(app, (uint64_t)0 - value);
}

void prog_mode_cb_operator(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = NULL;
    XtVaGetValues(XtParent(w), XmNuserData, &app, NULL);
    prog_mode_operator(app, (const char *)client_data);
    ck_calc_ensure_keyboard_focus(app);
}

void prog_mode_cb_paren(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = NULL;
    XtVaGetValues(XtParent(w), XmNuserData, &app, NULL);
    prog_mode_paren(app, ((const char *)client_data)[0]);
    ck_calc_ensure_keyboard_focus(app);
}

void prog_mode_cb_double_zero(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    AppState *app = NULL;
    XtVaGetValues(XtParent(w), XmNuserData, &app, NULL);
    if (!app) return;
    prog_mode_digit(app, '0');
    prog_mode_digit(app, '0');
    ck_calc_ensure_keyboard_focus(app);
}

/* The settings changed: what is on the display is carried over as a value
 * if it has one, since a formula typed in one base means nothing in another. */
static void settings_changed(AppState *app, bool had_value, uint64_t value)
{
    if (had_value) {
        prog_mode_set_value(app, value);
    } else {
        prog_mode_reset(app);
    }
    ck_calc_save_view_state(app);
}

void prog_mode_cb_base(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = NULL;
    XtVaGetValues(XtParent(w), XmNuserData, &app, NULL);
    if (!app) return;
    int base = (int)(intptr_t)client_data;
    uint64_t value = 0;
    bool had = prog_mode_current_value(app, &value);
    app->prog.base = base;
    settings_changed(app, had, value);
    ck_calc_ensure_keyboard_focus(app);
}

void prog_mode_cb_word(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    AppState *app = NULL;
    XtVaGetValues(XtParent(w), XmNuserData, &app, NULL);
    if (!app) return;
    uint64_t value = 0;
    bool had = prog_mode_current_value(app, &value);
    /* a signed value keeps its sign when the word grows */
    int64_t as_signed = prog_as_signed(value, app->prog.bits);
    app->prog.bits = (app->prog.bits == 8) ? 16 : (app->prog.bits == 16) ? 32 :
                     (app->prog.bits == 32) ? 64 : 8;
    settings_changed(app, had, app->prog.is_signed ? (uint64_t)as_signed : value);
    ck_calc_ensure_keyboard_focus(app);
}

void prog_mode_cb_sign(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    AppState *app = NULL;
    XtVaGetValues(XtParent(w), XmNuserData, &app, NULL);
    if (!app) return;
    uint64_t value = 0;
    bool had = prog_mode_current_value(app, &value);
    app->prog.is_signed = !app->prog.is_signed;
    settings_changed(app, had, value);
    ck_calc_ensure_keyboard_focus(app);
}

/* ---- the readout -------------------------------------------------------- */

static void set_label(Widget label, const char *text)
{
    if (!label) return;
    XmString xms = XmStringCreateLocalized((char *)text);
    XtVaSetValues(label, XmNlabelString, xms, NULL);
    XmStringFree(xms);
}

static Pixel blend_pixel(Widget w, Colormap cmap, Pixel a, Pixel b, double a_weight, Pixel fallback)
{
    if (!w || !cmap) return fallback;
    Display *dpy = XtDisplay(w);
    XColor ca, cb, out;
    memset(&ca, 0, sizeof(ca));
    memset(&cb, 0, sizeof(cb));
    memset(&out, 0, sizeof(out));
    ca.pixel = a;
    cb.pixel = b;
    if (!XQueryColor(dpy, cmap, &ca) || !XQueryColor(dpy, cmap, &cb))
        return fallback;
    double bw = 1.0 - a_weight;
    out.red   = (unsigned short)(ca.red   * a_weight + cb.red   * bw);
    out.green = (unsigned short)(ca.green * a_weight + cb.green * bw);
    out.blue  = (unsigned short)(ca.blue  * a_weight + cb.blue  * bw);
    out.flags = DoRed | DoGreen | DoBlue;
    return XAllocColor(dpy, cmap, &out) ? out.pixel : fallback;
}

/* The current base key looks held down: shadows exchanged, select color. */
static void show_base_keys(AppState *app)
{
    Widget reference = app->btn_prog_word;
    if (!reference) return;
    Pixel bg = 0, top = 0, bottom = 0, fg = 0, select = 0;
    Colormap cmap = 0;
    XtVaGetValues(reference, XmNbackground, &bg, XmNforeground, &fg, XmNcolormap, &cmap, NULL);
    XmGetColors(XtScreen(reference), cmap, bg, &fg, &top, &bottom, &select);
    Pixel active_bg = select;
    /* In dark themes Motif's select color can be nearly identical to button bg;
     * ensure the active base key stands out clearly in both light and dark themes. */
    if (cmap) {
        Display *dpy = XtDisplay(reference);
        XColor cbg, csel;
        memset(&cbg, 0, sizeof(cbg));
        memset(&csel, 0, sizeof(csel));
        cbg.pixel = bg;
        csel.pixel = select;
        if (XQueryColor(dpy, cmap, &cbg) && XQueryColor(dpy, cmap, &csel)) {
            long dr = labs((long)cbg.red - (long)csel.red);
            long dg = labs((long)cbg.green - (long)csel.green);
            long db = labs((long)cbg.blue - (long)csel.blue);
            if (dr + dg + db < 12000L) {
                active_bg = blend_pixel(reference, cmap, fg, bg, 0.24, select);
            }
        }
    }
    static const int bases[4] = { 16, 10, 8, 2 };
    static const char *names[4] = { "HEX", "DEC", "OCT", "BIN" };
    for (int i = 0; i < 4; ++i) {
        Widget key = app->btn_prog_base[i];
        if (!key) continue;
        bool current = (bases[i] == app->prog.base);
        XtVaSetValues(key,
                      XmNbackground,        current ? active_bg : bg,
                      XmNtopShadowColor,    current ? bottom : top,
                      XmNbottomShadowColor, current ? top : bottom,
                      NULL);
        key_face_set(key, names[i]);
    }
}

static void show_key_states(AppState *app)
{
    for (int d = 0; d <= 9; ++d) {
        if (app->btn_digits[d]) XtSetSensitive(app->btn_digits[d], d < app->prog.base);
    }
    for (int d = 0; d < 6; ++d) {
        if (app->btn_hex_digits[d]) XtSetSensitive(app->btn_hex_digits[d], app->prog.base == 16);
    }
    if (app->btn_prog_word) {
        char text[16];
        snprintf(text, sizeof(text), "%d bit", app->prog.bits);
        key_face_set(app->btn_prog_word, text);
    }
    if (app->btn_prog_sign) {
        /* the key is six characters wide */
        key_face_set(app->btn_prog_sign, app->prog.is_signed ? "Signed" : "Unsgnd");
    }
    show_base_keys(app);
}

void prog_mode_refresh(AppState *app)
{
    if (!app || app->mode != 2) return;

    bool error = app->calc_state.error_state;
    if (error) {
        ck_calc_set_display(app, "Error");
    } else if (app->prog_showing_result) {
        char text[96];
        prog_format_grouped(app->prog_last_result, &app->prog, app->prog.base, text, sizeof(text));
        ck_calc_set_display(app, text);
    } else if (app->prog_formula[0]) {
        ck_calc_set_display_formula(app, app->prog_formula, app->prog_cursor);
    } else {
        ck_calc_set_display(app, "0");
    }
    app->calc_state.error_state = error;

    uint64_t value = 0;
    bool has_value = prog_mode_current_value(app, &value);
    for (int i = 0; i < 3; ++i) {
        char line[96], digits[80];
        if (has_value) {
            prog_format_grouped(value, &app->prog, READOUT_BASES[i], digits, sizeof(digits));
        } else {
            snprintf(digits, sizeof(digits), "-");
        }
        snprintf(line, sizeof(line), "%s  %s", READOUT_NAMES[i], digits);
        set_label(app->prog_value_labels[i], line);
    }
    show_key_states(app);
    if (app->prog_bits && XtIsRealized(app->prog_bits)) {
        XClearArea(XtDisplay(app->prog_bits), XtWindow(app->prog_bits), 0, 0, 0, 0, True);
    }
    ck_calc_refresh_indicators(app);
}

/* ---- the bit field ------------------------------------------------------ */

#define BIT_ROWS 2
#define BITS_PER_ROW 32
#define BIT_MARGIN_BASE 6
#define NIBBLE_GAP_BASE 6
#define BYTE_GAP_BASE 6     /* in addition to the nibble gap */

typedef struct {
    XmRenderTable rt;
    int           font_h;
    int           ascent;
    XFontStruct  *xfont;
} BitFont;

typedef struct {
    int cell_w;
    int cell_h;             /* a row of bits */
    int label_h;            /* the row of bit numbers below it */
    int left;
    int nibble_gap;
    int byte_gap;
    int pad_y;
} BitGeometry;

static XmRenderTable g_prog_fallback_rt;
static double g_prog_fallback_scale;

static BitFont bit_font(AppState *app)
{
    BitFont bf;
    memset(&bf, 0, sizeof(bf));
    Widget ref = (app && app->prog_value_labels[0]) ? app->prog_value_labels[0]
                 : (app ? app->prog_bits : NULL);
    double scale = ck_dpi_get_widget_scale(ref);

    if (ref) {
        XmRenderTable rt = NULL;
        XtVaGetValues(ref, XmNrenderTable, &rt, NULL);
        if (rt != NULL) {
            int h = 0, asc = 0, desc = 0;
            XmRenderTableGetDefaultFontExtents(rt, &h, &asc, &desc);
            if (h > 6) {
                bf.rt = rt;
                bf.font_h = h;
                bf.ascent = (asc > 0) ? asc : (h * 4 / 5);
                return bf;
            }
        }
        if (!g_prog_fallback_rt || fabs(scale - g_prog_fallback_scale) > 0.01) {
            if (g_prog_fallback_rt) {
                XmRenderTableFree(g_prog_fallback_rt);
                g_prog_fallback_rt = NULL;
            }
            g_prog_fallback_rt = ck_dpi_create_xft_render_table(ref, "monospace", NULL, 10);
            g_prog_fallback_scale = scale;
        }
        if (g_prog_fallback_rt) {
            int h = 0, asc = 0, desc = 0;
            XmRenderTableGetDefaultFontExtents(g_prog_fallback_rt, &h, &asc, &desc);
            if (h > 6) {
                bf.rt = g_prog_fallback_rt;
                bf.font_h = h;
                bf.ascent = (asc > 0) ? asc : (h * 4 / 5);
                return bf;
            }
        }
    }

    XmFontList list = NULL;
    if (app && app->prog_value_labels[0]) {
        XtVaGetValues(app->prog_value_labels[0], XmNfontList, &list, NULL);
    }
    if (list) {
        XmFontContext ctx = NULL;
        if (XmFontListInitFontContext(&ctx, list)) {
            XmStringCharSet charset = NULL;
            XFontStruct *font = NULL;
            Boolean got = XmFontListGetNextFont(ctx, &charset, &font);
            if (charset) XtFree(charset);
            XmFontListFreeFontContext(ctx);
            if (got && font) {
                bf.xfont = font;
                bf.font_h = font->ascent + font->descent;
                bf.ascent = font->ascent;
                return bf;
            }
        }
    }
    bf.font_h = ck_dpi_scale_px(13, scale);
    bf.ascent = ck_dpi_scale_px(10, scale);
    return bf;
}

static int bit_text_width(const BitFont *bf, const char *s, int len)
{
    if (!bf || !s || len <= 0) return 0;
    if (bf->rt) {
        char buf[32];
        int n = len < (int)sizeof(buf) - 1 ? len : (int)sizeof(buf) - 1;
        memcpy(buf, s, (size_t)n);
        buf[n] = '\0';
        XmString xs = XmStringCreateLocalized(buf);
        Dimension w = XmStringWidth(bf->rt, xs);
        XmStringFree(xs);
        return (int)w;
    }
    if (bf->xfont) return XTextWidth(bf->xfont, s, len);
    return len * 8;
}

static BitGeometry bit_geometry(AppState *app, const BitFont *bf)
{
    BitGeometry g;
    Dimension width = 0;
    XtVaGetValues(app->prog_bits, XmNwidth, &width, NULL);
    double scale = ck_dpi_get_widget_scale(app->prog_bits);
    int margin = ck_dpi_scale_px(BIT_MARGIN_BASE, scale);
    g.nibble_gap = ck_dpi_scale_px(NIBBLE_GAP_BASE, scale);
    g.byte_gap = ck_dpi_scale_px(BYTE_GAP_BASE, scale);
    g.pad_y = ck_dpi_scale_px(2, scale);
    int gaps = 7 * g.nibble_gap + 3 * g.byte_gap;
    int font_h = (bf && bf->font_h > 0) ? bf->font_h : ck_dpi_scale_px(13, scale);
    g.cell_w = ((int)width - 2 * margin - gaps) / BITS_PER_ROW;
    int min_cell = ck_dpi_scale_px(4, scale);
    if (g.cell_w < min_cell) g.cell_w = min_cell;
    g.cell_h = font_h + g.pad_y;
    g.label_h = font_h;
    g.left = ((int)width - (g.cell_w * BITS_PER_ROW + gaps)) / 2;
    return g;
}

/* The left edge of the bit in column `col` (0 = leftmost) of a row. */
static int bit_x(const BitGeometry *g, int col)
{
    return g->left + col * g->cell_w + (col / 4) * g->nibble_gap + (col / 8) * g->byte_gap;
}

static int bit_row_y(const BitGeometry *g, int row)
{
    return g->pad_y + row * (g->cell_h + g->label_h + g->pad_y);
}

static void bits_expose(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app || !XtIsRealized(w)) return;
    Display *dpy = XtDisplay(w);
    Window win = XtWindow(w);
    BitFont bf = bit_font(app);
    if (!bf.rt && !bf.xfont) return;
    BitGeometry g = bit_geometry(app, &bf);

    Pixel fg = 0, bg = 0, top = 0, dim = 0, select = 0, unused = 0;
    Colormap cmap = 0;
    XtVaGetValues(w, XmNforeground, &fg, XmNbackground, &bg, XmNcolormap, &cmap, NULL);
    XmGetColors(XtScreen(w), cmap, bg, &unused, &top, &dim, &select);
    /* Blend foreground toward background so unset bits and indices stay
     * legible in both light and dark themes (bottom_shadow is too dark on
     * dark themes). */
    Pixel muted_fg = blend_pixel(w, cmap, fg, bg, 0.62, dim);
    Pixel hint_fg  = blend_pixel(w, cmap, fg, bg, 0.30, select);
    GC gc = XCreateGC(dpy, win, 0, NULL);
    if (!bf.rt && bf.xfont) XSetFont(dpy, gc, bf.xfont->fid);

    uint64_t value = 0;
    bool has_value = prog_mode_current_value(app, &value);
    for (int row = 0; row < BIT_ROWS; ++row) {
        int y = bit_row_y(&g, row);
        for (int col = 0; col < BITS_PER_ROW; ++col) {
            int bit = 63 - (row * BITS_PER_ROW + col);
            int x = bit_x(&g, col);
            bool in_word = bit < app->prog.bits;
            bool set = has_value && in_word && ((value >> bit) & 1);
            char ch_buf[2] = { set ? '1' : '0', '\0' };
            int cw = bit_text_width(&bf, ch_buf, 1);
            /* a set bit stands out; a bit outside the word is only hinted */
            XSetForeground(dpy, gc, in_word ? (set ? fg : muted_fg) : hint_fg);
            if (bf.rt) {
                XmString xs = XmStringCreateLocalized(ch_buf);
                XmStringDraw(dpy, win, bf.rt, xs, gc,
                             x + (g.cell_w - cw) / 2, y, (Dimension)(cw + 2),
                             XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, NULL);
                XmStringFree(xs);
            } else {
                XDrawString(dpy, win, gc, x + (g.cell_w - cw) / 2, y + bf.ascent, ch_buf, 1);
            }
            if (col % 8 == 0 || col == BITS_PER_ROW - 1) {
                char number[8];
                int n = snprintf(number, sizeof(number), "%d", bit);
                int nw = bit_text_width(&bf, number, n);
                int nx = (col == BITS_PER_ROW - 1) ? x + g.cell_w - nw : x;
                XSetForeground(dpy, gc, muted_fg);
                if (bf.rt) {
                    XmString xs = XmStringCreateLocalized(number);
                    XmStringDraw(dpy, win, bf.rt, xs, gc,
                                 nx, y + g.cell_h, (Dimension)(nw + 2),
                                 XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, NULL);
                    XmStringFree(xs);
                } else {
                    XDrawString(dpy, win, gc, nx, y + g.cell_h + bf.ascent, number, n);
                }
            }
        }
    }
    XFreeGC(dpy, gc);
}

static void bits_input(Widget w, XtPointer client_data, XtPointer call_data)
{
    AppState *app = (AppState *)client_data;
    XmDrawingAreaCallbackStruct *cbs = (XmDrawingAreaCallbackStruct *)call_data;
    if (!app || !cbs || !cbs->event || cbs->event->type != ButtonPress) return;
    if (cbs->event->xbutton.button != Button1) return;
    BitFont bf = bit_font(app);
    BitGeometry g = bit_geometry(app, &bf);
    int px = cbs->event->xbutton.x;
    int py = cbs->event->xbutton.y;
    for (int row = 0; row < BIT_ROWS; ++row) {
        int y = bit_row_y(&g, row);
        if (py < y || py >= y + g.cell_h + g.label_h) continue;
        for (int col = 0; col < BITS_PER_ROW; ++col) {
            int x = bit_x(&g, col);
            if (px < x || px >= x + g.cell_w) continue;
            int bit = 63 - (row * BITS_PER_ROW + col);
            if (bit >= app->prog.bits) return;
            uint64_t value = 0;
            if (!prog_mode_current_value(app, &value)) return;
            prog_mode_set_value(app, value ^ ((uint64_t)1 << bit));
            ck_calc_ensure_keyboard_focus(app);
            return;
        }
    }
    (void)w;
}

void prog_mode_sync_metrics(AppState *app)
{
    if (!app || !app->prog_bits) return;
    BitFont bf = bit_font(app);
    double scale = ck_dpi_get_widget_scale(app->prog_bits);
    int pad_y = ck_dpi_scale_px(2, scale);
    int line_h = (bf.font_h > 8) ? bf.font_h : ck_dpi_scale_px(16, scale);
    Dimension total_h = (Dimension)(BIT_ROWS * (2 * line_h + pad_y * 2) + pad_y * 2);
    XtVaSetValues(app->prog_bits, XmNheight, total_h, NULL);
    if (XtIsRealized(app->prog_bits)) {
        XClearArea(XtDisplay(app->prog_bits), XtWindow(app->prog_bits), 0, 0, 0, 0, True);
    }
}

void prog_mode_create_panel(AppState *app, Widget parent, Widget above)
{
    if (!app || !parent) return;
    Widget panel = XtVaCreateWidget(
        "progPanel", xmFormWidgetClass, parent,
        XmNtopAttachment,   XmATTACH_WIDGET,
        XmNtopWidget,       above,
        XmNtopOffset,       6,
        XmNleftAttachment,  XmATTACH_FORM,
        XmNleftOffset,      12,
        XmNrightAttachment, XmATTACH_FORM,
        XmNrightOffset,     12,
        NULL);
    app->prog_panel = panel;

    Widget previous = NULL;
    XmString blank = XmStringCreateLocalized("HEX  0");
    for (int i = 0; i < 3; ++i) {
        Widget label = XtVaCreateManagedWidget(
            "progValue", xmLabelWidgetClass, panel,
            XmNlabelString,     blank,
            XmNalignment,       XmALIGNMENT_BEGINNING,
            XmNrecomputeSize,   False,
            XmNmarginHeight,    1,
            XmNmarginWidth,     2,
            XmNleftAttachment,  XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNtopAttachment,   previous ? XmATTACH_WIDGET : XmATTACH_FORM,
            XmNtopWidget,       previous,
            NULL);
        app->prog_value_labels[i] = label;
        previous = label;
    }
    XmStringFree(blank);

    Dimension line_h = 0;
    XtVaGetValues(previous, XmNheight, &line_h, NULL);
    if (line_h < 12) {
        XtWidgetGeometry preferred;
        memset(&preferred, 0, sizeof(preferred));
        XtQueryGeometry(previous, NULL, &preferred);
        line_h = preferred.height > 12 ? preferred.height : 16;
    }
    app->prog_bits = XtVaCreateManagedWidget(
        "progBits", xmDrawingAreaWidgetClass, panel,
        XmNheight,           (Dimension)(BIT_ROWS * (2 * line_h + 2) + 4),
        XmNtraversalOn,      False,
        XmNtopAttachment,    XmATTACH_WIDGET,
        XmNtopWidget,        previous,
        XmNtopOffset,        4,
        XmNleftAttachment,   XmATTACH_FORM,
        XmNrightAttachment,  XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        NULL);
    XtAddCallback(app->prog_bits, XmNexposeCallback, bits_expose, app);
    XtAddCallback(app->prog_bits, XmNinputCallback, bits_input, app);
    prog_mode_sync_metrics(app);
}
