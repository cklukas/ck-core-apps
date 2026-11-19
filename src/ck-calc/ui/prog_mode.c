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

static const int READOUT_BASES[3] = { 16, 10, 8 };
static const char *READOUT_NAMES[3] = { "HEX", "DEC", "OCT" };

/* ---- the formula -------------------------------------------------------- */

static size_t formula_len(const AppState *app)
{
    return strlen(app->prog_formula);
}

static bool formula_append(AppState *app, const char *text)
{
    size_t len = formula_len(app);
    size_t add = strlen(text);
    if (len + add >= sizeof(app->prog_formula)) return false;
    memcpy(app->prog_formula + len, text, add + 1);
    return true;
}

static bool ends_with(const AppState *app, const char *suffix)
{
    size_t len = formula_len(app);
    size_t n = strlen(suffix);
    return len >= n && strcmp(app->prog_formula + len - n, suffix) == 0;
}

/* Operators are written as words between blanks: " AND ", " + ". The
 * formula ends in one when its last character is a blank. */
static bool ends_in_operator(const AppState *app)
{
    size_t len = formula_len(app);
    return len > 0 && app->prog_formula[len - 1] == ' ' && !ends_with(app, "NOT ");
}

static void drop_last_operator(AppState *app)
{
    size_t len = formula_len(app);
    while (len > 0 && app->prog_formula[len - 1] == ' ') len--;
    while (len > 0 && app->prog_formula[len - 1] != ' ') len--;
    while (len > 0 && app->prog_formula[len - 1] == ' ') len--;
    app->prog_formula[len] = '\0';
}

static void clear_error(AppState *app)
{
    if (app->calc_state.error_state) {
        app->calc_state.error_state = false;
        app->prog_formula[0] = '\0';
        app->prog_showing_result = false;
    }
}

/* Start typing a new value: a result on the display is replaced. */
static void begin_value(AppState *app)
{
    clear_error(app);
    if (app->prog_showing_result) {
        app->prog_formula[0] = '\0';
        app->prog_showing_result = false;
    }
}

/* Continue from what is there: a result becomes "ans", nothing becomes 0. */
static void begin_operator(AppState *app)
{
    clear_error(app);
    if (app->prog_showing_result) {
        strcpy(app->prog_formula, "ans");
        app->prog_showing_result = false;
    } else if (app->prog_formula[0] == '\0') {
        strcpy(app->prog_formula, "0");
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
    app->prog_formula[0] = '\0';
    app->prog_last_result = prog_wrap(value, app->prog.bits);
    app->prog_last_formula[0] = '\0';
    app->prog_showing_result = true;
    prog_mode_refresh(app);
}

void prog_mode_reset(AppState *app)
{
    if (!app) return;
    app->calc_state.error_state = false;
    app->prog_formula[0] = '\0';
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
    if (ends_with(app, "ans") || ends_with(app, ")")) return;
    if (prog_digit_fits(app->prog_formula, &app->prog, digit)) {
        char text[2] = { digit, '\0' };
        /* a lone 0 is replaced rather than extended */
        size_t len = formula_len(app);
        if (len > 0 && app->prog_formula[len - 1] == '0' &&
            (len == 1 || app->prog_formula[len - 2] == ' ' || app->prog_formula[len - 2] == '(')) {
            app->prog_formula[len - 1] = '\0';
        }
        formula_append(app, text);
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
            strcpy(app->prog_formula, "NOT ans");
            app->prog_showing_result = false;
        } else if (app->prog_formula[0] == '\0' || ends_in_operator(app) ||
                   ends_with(app, "(") || ends_with(app, "NOT ")) {
            formula_append(app, "NOT ");
        }
        prog_mode_refresh(app);
        return;
    }
    begin_operator(app);
    if (ends_with(app, "NOT ") || ends_with(app, "(")) {
        prog_mode_refresh(app);      /* nothing to operate on yet */
        return;
    }
    if (ends_in_operator(app)) drop_last_operator(app);   /* the newer operator wins */
    char text[16];
    snprintf(text, sizeof(text), " %s ", word);
    formula_append(app, text);
    prog_mode_refresh(app);
}

void prog_mode_arith(AppState *app, char op)
{
    if (!app) return;
    if (op == '-' && !app->prog_showing_result && !app->calc_state.error_state &&
        (app->prog_formula[0] == '\0' || ends_in_operator(app) || ends_with(app, "("))) {
        formula_append(app, "-");    /* a sign, not a subtraction */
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
        size_t len = formula_len(app);
        /* an opening parenthesis starts a value: after an operator or another one */
        if (len == 0 || ends_in_operator(app) || ends_with(app, "(") ||
            ends_with(app, "NOT ") || ends_with(app, "-")) {
            formula_append(app, "(");
        }
    } else {
        clear_error(app);
        if (!app->prog_showing_result && app->prog_formula[0] != '\0' &&
            !ends_in_operator(app) && !ends_with(app, "(")) {
            int depth = 0;
            for (const char *p = app->prog_formula; *p; ++p) {
                if (*p == '(') depth++;
                if (*p == ')') depth--;
            }
            if (depth > 0) formula_append(app, ")");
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
    size_t len = formula_len(app);
    if (len == 0) return;
    if (ends_with(app, "NOT ")) {
        app->prog_formula[len - 4] = '\0';
    } else if (app->prog_formula[len - 1] == ' ') {
        drop_last_operator(app);
    } else if (ends_with(app, "ans")) {
        app->prog_formula[len - 3] = '\0';
    } else {
        app->prog_formula[len - 1] = '\0';
    }
    prog_mode_refresh(app);
}

static void shown_formula(const AppState *app, char *out, size_t out_size)
{
    /* the end of a formula longer than the display, where the typing is */
    size_t len = strlen(app->prog_formula);
    size_t room = out_size - 1;
    if (len > room) {
        snprintf(out, out_size, "...%s", app->prog_formula + (len - (room - 3)));
    } else {
        snprintf(out, out_size, "%s", app->prog_formula);
    }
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
        app->prog_formula[0] = '\0';
        app->prog_showing_result = false;
        app->calc_state.error_state = true;
        ck_calc_set_display(app, "Error");
        prog_mode_refresh(app);
        return;
    }
    shown_formula(app, app->prog_last_formula, sizeof(app->prog_last_formula));
    app->prog_formula[0] = '\0';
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

/* The current base key looks held down: shadows exchanged, select color. */
static void show_base_keys(AppState *app)
{
    Widget reference = app->btn_prog_word;
    if (!reference) return;
    Pixel bg = 0, top = 0, bottom = 0, fg = 0, select = 0;
    Colormap cmap = 0;
    XtVaGetValues(reference, XmNbackground, &bg, XmNcolormap, &cmap, NULL);
    XmGetColors(XtScreen(reference), cmap, bg, &fg, &top, &bottom, &select);
    static const int bases[4] = { 16, 10, 8, 2 };
    static const char *names[4] = { "HEX", "DEC", "OCT", "BIN" };
    for (int i = 0; i < 4; ++i) {
        Widget key = app->btn_prog_base[i];
        if (!key) continue;
        bool current = (bases[i] == app->prog.base);
        XtVaSetValues(key,
                      XmNbackground,        current ? select : bg,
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

    char text[MAX_DISPLAY_LEN];
    if (app->calc_state.error_state) {
        snprintf(text, sizeof(text), "Error");
    } else if (app->prog_showing_result) {
        prog_format_grouped(app->prog_last_result, &app->prog, app->prog.base, text, sizeof(text));
        if (strlen(text) + 1 >= sizeof(text)) {     /* 64 grouped bits are too long: ungrouped */
            prog_format(app->prog_last_result, &app->prog, app->prog.base, text, sizeof(text));
        }
    } else if (app->prog_formula[0]) {
        shown_formula(app, text, sizeof(text));
    } else {
        snprintf(text, sizeof(text), "0");
    }
    bool error = app->calc_state.error_state;
    ck_calc_set_display(app, text);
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
#define BIT_MARGIN 6
#define NIBBLE_GAP 6
#define BYTE_GAP 6          /* in addition to the nibble gap */

typedef struct {
    int cell_w;
    int cell_h;             /* a row of bits */
    int label_h;            /* the row of bit numbers below it */
    int left;
} BitGeometry;

static XFontStruct *bit_font(AppState *app)
{
    /* the font of the readout labels, which is the user's interface font */
    static XFontStruct *fallback = NULL;
    XmFontList list = NULL;
    if (app->prog_value_labels[0]) {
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
            if (got && font) return font;
        }
    }
    if (!fallback) fallback = XLoadQueryFont(XtDisplay(app->prog_bits), "fixed");
    return fallback;
}

static BitGeometry bit_geometry(AppState *app, XFontStruct *font)
{
    BitGeometry g;
    Dimension width = 0;
    XtVaGetValues(app->prog_bits, XmNwidth, &width, NULL);
    int gaps = 7 * NIBBLE_GAP + 3 * BYTE_GAP;
    int font_h = font ? font->ascent + font->descent : 13;
    g.cell_w = ((int)width - 2 * BIT_MARGIN - gaps) / BITS_PER_ROW;
    if (g.cell_w < 4) g.cell_w = 4;
    g.cell_h = font_h + 2;
    g.label_h = font_h;
    g.left = ((int)width - (g.cell_w * BITS_PER_ROW + gaps)) / 2;
    return g;
}

/* The left edge of the bit in column `col` (0 = leftmost) of a row. */
static int bit_x(const BitGeometry *g, int col)
{
    return g->left + col * g->cell_w + (col / 4) * NIBBLE_GAP + (col / 8) * BYTE_GAP;
}

static int bit_row_y(const BitGeometry *g, int row)
{
    return 2 + row * (g->cell_h + g->label_h + 2);
}

static void bits_expose(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app || !XtIsRealized(w)) return;
    Display *dpy = XtDisplay(w);
    Window win = XtWindow(w);
    XFontStruct *font = bit_font(app);
    if (!font) return;
    BitGeometry g = bit_geometry(app, font);

    Pixel fg = 0, bg = 0, top = 0, dim = 0, select = 0, unused = 0;
    Colormap cmap = 0;
    XtVaGetValues(w, XmNforeground, &fg, XmNbackground, &bg, XmNcolormap, &cmap, NULL);
    XmGetColors(XtScreen(w), cmap, bg, &unused, &top, &dim, &select);
    GC gc = XCreateGC(dpy, win, 0, NULL);
    XSetFont(dpy, gc, font->fid);

    uint64_t value = 0;
    bool has_value = prog_mode_current_value(app, &value);
    for (int row = 0; row < BIT_ROWS; ++row) {
        int y = bit_row_y(&g, row);
        for (int col = 0; col < BITS_PER_ROW; ++col) {
            int bit = 63 - (row * BITS_PER_ROW + col);
            int x = bit_x(&g, col);
            bool in_word = bit < app->prog.bits;
            bool set = has_value && in_word && ((value >> bit) & 1);
            char ch = set ? '1' : '0';
            int cw = XTextWidth(font, &ch, 1);
            /* a set bit stands out; a bit outside the word is only hinted */
            XSetForeground(dpy, gc, in_word ? (set ? fg : dim) : select);
            XDrawString(dpy, win, gc, x + (g.cell_w - cw) / 2, y + font->ascent, &ch, 1);
            if (col % 8 == 0 || col == BITS_PER_ROW - 1) {
                char number[8];
                int n = snprintf(number, sizeof(number), "%d", bit);
                int nw = XTextWidth(font, number, n);
                int nx = (col == BITS_PER_ROW - 1) ? x + g.cell_w - nw : x;
                XSetForeground(dpy, gc, dim);
                XDrawString(dpy, win, gc, nx, y + g.cell_h + font->ascent, number, n);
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
    XFontStruct *font = bit_font(app);
    BitGeometry g = bit_geometry(app, font);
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
}
