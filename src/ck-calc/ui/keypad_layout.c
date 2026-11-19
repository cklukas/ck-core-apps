#include "keypad_layout.h"

#include <Xm/Appearance.h>
#include <Xm/Form.h>
#include <Xm/PushB.h>
#include <Xm/Xm.h>
#include <X11/Intrinsic.h>
#include <X11/Xlib.h>

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../shared/cde_palette.h"
#include "sci_visuals.h"
#include "key_face.h"
#include "prog_mode.h"
#include "../logic/display_api.h"

/* The keypad is a grid: a block of function keys, six columns wide, in the
 * Scientific and Programmer modes, and the number pad of four columns in
 * every mode. All keys are attached to grid positions on all four sides, so
 * the pad scales with the window. */

#define PAD_ROWS 5
#define FUNCTION_COLS 6
#define NUMBER_COLS 4
#define GRID_BASE 1000

static const char *SCI_LABELS[PAD_ROWS][FUNCTION_COLS] = {
    { "(", ")", "mc",  "m+",   "m-",  "mr" },
    { "2nd", "x^2", "x^3", "x^y",  "e^x","10^x" },
    { "1/x", "sqrt", "cbrt", "x^1/y", "ln", "log10" },
    { "x!",  "sin", "cos", "tan",  "e",   "EE" },
    { "Rand", "sinh", "cosh", "tanh", "pi",  "Rad" }
};

static const char *PROG_LABELS[PAD_ROWS][FUNCTION_COLS] = {
    { "(",    ")",   "mc",   "m+",  "m-",   "mr"   },
    { "AND",  "OR",  "XOR",  "NOT", "<<",   ">>"   },
    { "ROL",  "ROR", "00",   "D",   "E",    "F"    },
    { "NAND", "NOR", "XNOR", "A",   "B",    "C"    },
    { "HEX",  "DEC", "OCT",  "BIN", "Word", "Sign" }
};

static int g_pad_rows = PAD_ROWS;    /* the rows of the keypad being built */

static Widget create_key_button(Widget parent, const char *name, const char *label,
                                int row, int col, int total_cols,
                                XtCallbackProc cb, XtPointer data)
{
    Arg args[24];
    int n = 0;
    XmAppearanceProfile prof = XmAPPEARANCE_CLASSIC;
    if (parent && XtDisplayOfObject(parent))
        (void)XmGetAppearanceProfile(XtDisplayOfObject(parent), &prof);
    Dimension key_shadow =
        (prof == XmAPPEARANCE_MODERN_LIGHT || prof == XmAPPEARANCE_MODERN_DARK)
            ? 1
            : 2;
    XtSetArg(args[n], XmNleftAttachment,   XmATTACH_POSITION); n++;
    XtSetArg(args[n], XmNleftPosition,     col * GRID_BASE / total_cols); n++;
    XtSetArg(args[n], XmNrightAttachment,  XmATTACH_POSITION); n++;
    XtSetArg(args[n], XmNrightPosition,    (col + 1) * GRID_BASE / total_cols); n++;
    XtSetArg(args[n], XmNtopAttachment,    XmATTACH_POSITION); n++;
    XtSetArg(args[n], XmNtopPosition,      row * GRID_BASE / g_pad_rows); n++;
    XtSetArg(args[n], XmNbottomAttachment, XmATTACH_POSITION); n++;
    XtSetArg(args[n], XmNbottomPosition,   (row + 1) * GRID_BASE / g_pad_rows); n++;
    XtSetArg(args[n], XmNleftOffset,       4); n++;
    XtSetArg(args[n], XmNrightOffset,      4); n++;
    XtSetArg(args[n], XmNtopOffset,        3); n++;
    XtSetArg(args[n], XmNbottomOffset,     3); n++;
    XtSetArg(args[n], XmNshadowThickness,  key_shadow); n++;
    if (prof == XmAPPEARANCE_CLASSIC) {
        XtSetArg(args[n], XmNtopShadowPixmap,    XmUNSPECIFIED_PIXMAP); n++;
        XtSetArg(args[n], XmNbottomShadowPixmap, XmUNSPECIFIED_PIXMAP); n++;
    }
    /* The label is given at creation, so that the key works out its natural
     * size from it once; after that the grid decides its size. */
    XmString xms = XmStringCreateLocalized((char *)label);
    XtSetArg(args[n], XmNlabelString,      xms); n++;
    Widget btn = XmCreatePushButton(parent, (char *)name, args, n);
    XmStringFree(xms);
    XtVaSetValues(btn, XmNrecomputeSize, False, NULL);
    XtManageChild(btn);
    if (cb) XtAddCallback(btn, XmNactivateCallback, cb, data);
    return btn;
}

/* The function keys carry longer labels than the number pad, so they are
 * set in the next smaller size of the same font, if the server has one. */
static void ensure_scientific_font(AppState *app)
{
    if (!app || app->sci_font_list) return;
    Display *dpy = app->shell ? XtDisplay(app->shell) : NULL;
    if (!dpy) return;
    XmAppearanceProfile prof = XmAPPEARANCE_CLASSIC;
    (void)XmGetAppearanceProfile(dpy, &prof);
    if (prof == XmAPPEARANCE_MODERN_LIGHT || prof == XmAPPEARANCE_MODERN_DARK)
        return;

    Widget ref = app->btn_back ? app->btn_back : app->display_label;
    if (!ref) return;

    XmFontList font_list = NULL;
    XtVaGetValues(ref, XmNfontList, &font_list, NULL);
    if (!font_list) return;

    XmFontContext ctx = NULL;
    if (!XmFontListInitFontContext(&ctx, font_list)) return;
    XmStringCharSet charset = NULL;
    XFontStruct *font = NULL;
    char base_font[512] = {0};
    if (XmFontListGetNextFont(ctx, &charset, &font) && font) {
        unsigned long value = 0;
        if (XGetFontProperty(font, XA_FONT, &value)) {
            char *name = XGetAtomName(dpy, (Atom)value);
            if (name) {
                strncpy(base_font, name, sizeof(base_font) - 1);
                XFree(name);
            }
        }
    }
    if (charset) XtFree(charset);
    XmFontListFreeFontContext(ctx);
    if (base_font[0] != '-') return;

    /* the pixel size is the seventh field of the name */
    const char *p = base_font;
    for (int dashes = 0; *p && dashes < 7; ) {
        if (*p++ == '-') dashes++;
    }
    int pixel = atoi(p);
    if (pixel < 10) return;

    XFontStruct *font_struct = key_face_load_family_size(dpy, base_font, pixel - 2, pixel * 2 / 3);
    if (!font_struct) return;
    XmFontList new_list = XmFontListCreate(font_struct, XmSTRING_DEFAULT_CHARSET);
    if (!new_list) {
        XFreeFont(dpy, font_struct);
        return;
    }
    app->sci_font_list = new_list;
    app->sci_font_struct = font_struct;
}

static void apply_scientific_button_font(AppState *app, Widget button)
{
    if (!app || !button || !app->sci_font_list) return;
    XtVaSetValues(button, XmNfontList, app->sci_font_list, NULL);
}

static void cleanup_scientific_font(AppState *app)
{
    if (!app) return;
    if (app->sci_font_list) {
        XmFontListFree(app->sci_font_list);
        app->sci_font_list = NULL;
    }
    if (app->sci_font_struct) {
        Display *dpy = app->shell ? XtDisplay(app->shell) : NULL;
        if (dpy) {
            XFreeFont(dpy, app->sci_font_struct);
        }
        app->sci_font_struct = NULL;
    }
}

void ck_calc_cleanup_scientific_font(AppState *app)
{
    cleanup_scientific_font(app);
}

extern void ck_calc_cb_backspace(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_clear(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_percent(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_operator(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_digit(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_decimal(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_toggle_sign(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_equals(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_append_str(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_exponent(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_insert_constant(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_insert_random(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_toggle_trig_mode(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_unary_math(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_memory_clear(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_memory_add(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_memory_subtract(Widget, XtPointer, XtPointer);
extern void ck_calc_cb_memory_recall(Widget, XtPointer, XtPointer);

static bool is_memory_key(const char *op, XtCallbackProc *cb)
{
    if (strcmp(op, "mc") == 0) { *cb = ck_calc_cb_memory_clear; return true; }
    if (strcmp(op, "m+") == 0) { *cb = ck_calc_cb_memory_add; return true; }
    if (strcmp(op, "m-") == 0) { *cb = ck_calc_cb_memory_subtract; return true; }
    if (strcmp(op, "mr") == 0) { *cb = ck_calc_cb_memory_recall; return true; }
    return false;
}

static void assign_sci_action(AppState *app, Widget button, const char *op)
{
    XtCallbackProc memory = NULL;
    if (strcmp(op, "(") == 0 || strcmp(op, ")") == 0) {
        XtAddCallback(button, XmNactivateCallback, ck_calc_cb_append_str, (XtPointer)op);
    } else if (strcmp(op, "EE") == 0) {
        XtAddCallback(button, XmNactivateCallback, ck_calc_cb_exponent, NULL);
    } else if (strcmp(op, "pi") == 0 || strcmp(op, "e") == 0) {
        XtAddCallback(button, XmNactivateCallback, ck_calc_cb_insert_constant, (XtPointer)op);
    } else if (strcmp(op, "Rand") == 0) {
        XtAddCallback(button, XmNactivateCallback, ck_calc_cb_insert_random, NULL);
    } else if (is_memory_key(op, &memory)) {
        XtAddCallback(button, XmNactivateCallback, memory, NULL);
    } else if (strcmp(op, "Rad") == 0) {
        app->btn_trig_unit = button;
        XtAddCallback(button, XmNactivateCallback, ck_calc_cb_toggle_trig_mode, NULL);
    } else if (strcmp(op, "2nd") == 0) {
        app->btn_second = button;
        XtAddCallback(button, XmNactivateCallback, sci_visuals_toggle_button, app);
        XtAddEventHandler(button, ButtonPressMask, False, sci_visuals_second_button_event, app);
        XtAddEventHandler(button, ButtonReleaseMask, False, sci_visuals_second_button_event, app);
        XtAddCallback(button, XmNarmCallback, sci_visuals_arm_button, app);
    } else {
        /* Every other key is a function or operator named by its table label. */
        XtAddCallback(button, XmNactivateCallback, ck_calc_cb_unary_math, (XtPointer)op);
    }
    sci_visuals_register_button(app, op, button);
}

static void assign_prog_action(AppState *app, Widget button, const char *op)
{
    XtCallbackProc memory = NULL;
    if (strcmp(op, "(") == 0 || strcmp(op, ")") == 0) {
        XtAddCallback(button, XmNactivateCallback, prog_mode_cb_paren, (XtPointer)op);
    } else if (is_memory_key(op, &memory)) {
        XtAddCallback(button, XmNactivateCallback, memory, NULL);
    } else if (strcmp(op, "00") == 0) {
        XtAddCallback(button, XmNactivateCallback, prog_mode_cb_double_zero, NULL);
    } else if (strlen(op) == 1 && op[0] >= 'A' && op[0] <= 'F') {
        app->btn_hex_digits[op[0] - 'A'] = button;
        XtAddCallback(button, XmNactivateCallback, ck_calc_cb_digit, (XtPointer)(uintptr_t)op[0]);
    } else if (strcmp(op, "HEX") == 0 || strcmp(op, "DEC") == 0 ||
               strcmp(op, "OCT") == 0 || strcmp(op, "BIN") == 0) {
        int base = (op[0] == 'H') ? 16 : (op[0] == 'D') ? 10 : (op[0] == 'O') ? 8 : 2;
        int slot = (base == 16) ? 0 : (base == 10) ? 1 : (base == 8) ? 2 : 3;
        app->btn_prog_base[slot] = button;
        XtAddCallback(button, XmNactivateCallback, prog_mode_cb_base, (XtPointer)(intptr_t)base);
    } else if (strcmp(op, "Word") == 0) {
        app->btn_prog_word = button;
        XtAddCallback(button, XmNactivateCallback, prog_mode_cb_word, NULL);
    } else if (strcmp(op, "Sign") == 0) {
        app->btn_prog_sign = button;
        XtAddCallback(button, XmNactivateCallback, prog_mode_cb_sign, NULL);
    } else {
        XtAddCallback(button, XmNactivateCallback, prog_mode_cb_operator, (XtPointer)op);
    }
}

static void apply_palette_accents(AppState *app)
{
    /* Operators take the color of the active window frame, the editing keys
     * above the digits that of an inactive one, as the palette defines them. */
    if (!app || !app->shell) return;
    XmAppearanceProfile prof = XmAPPEARANCE_CLASSIC;
    (void)XmGetAppearanceProfile(XtDisplay(app->shell), &prof);
    if (prof == XmAPPEARANCE_HIGH_CONTRAST) return;

    int set_count = cde_palette_set_count(&app->palette);
    Boolean have_active   = (app->palette.active   >= 0 && app->palette.active   < set_count);
    Boolean have_inactive = (app->palette.inactive >= 0 && app->palette.inactive < set_count);
    if (!app->palette_ok || !have_active || !have_inactive) return;

    const CdeColorSet *act_cs = &app->palette.set[app->palette.active];
    const CdeColorSet *ina_cs = &app->palette.set[app->palette.inactive];

    Widget ops[] = { app->btn_div, app->btn_mul, app->btn_minus, app->btn_plus, app->btn_eq };
    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); ++i) {
        if (ops[i]) {
            XtVaSetValues(ops[i],
                          XmNbackground,        act_cs->bg.pixel,
                          XmNforeground,        act_cs->fg.pixel,
                          XmNtopShadowColor,    act_cs->ts.pixel,
                          XmNbottomShadowColor, act_cs->bs.pixel,
                          XmNselectColor,       act_cs->sc.pixel,
                          XmNarmColor,          act_cs->sc.pixel,
                          NULL);
        }
    }
    Widget accents[] = { app->btn_back, app->btn_ac, app->btn_percent };
    for (size_t i = 0; i < sizeof(accents) / sizeof(accents[0]); ++i) {
        if (accents[i]) {
            XtVaSetValues(accents[i],
                          XmNbackground,        ina_cs->bg.pixel,
                          XmNforeground,        ina_cs->fg.pixel,
                          XmNtopShadowColor,    ina_cs->ts.pixel,
                          XmNbottomShadowColor, ina_cs->bs.pixel,
                          XmNselectColor,       ina_cs->sc.pixel,
                          XmNarmColor,          ina_cs->sc.pixel,
                          NULL);
        }
    }
}

int ck_calc_keypad_rows(const AppState *app)
{
    /* the Basic mode has its memory keys in a row of their own */
    return (app && app->mode == 0) ? PAD_ROWS + 1 : PAD_ROWS;
}

int ck_calc_keypad_columns(const AppState *app)
{
    return NUMBER_COLS + ((app && app->mode != 0) ? FUNCTION_COLS : 0);
}

void ck_calc_rebuild_keypad(AppState *app)
{
    if (!app || !app->content_form || !app->display_label) return;

    if (app->keypad && XtIsWidget(app->keypad)) {
        XtDestroyWidget(app->keypad);
        app->keypad = NULL;
    }
    app->btn_trig_unit = NULL;
    app->btn_second = NULL;
    app->btn_prog_word = NULL;
    app->btn_prog_sign = NULL;
    memset(app->btn_hex_digits, 0, sizeof(app->btn_hex_digits));
    memset(app->btn_prog_base, 0, sizeof(app->btn_prog_base));
    sci_visuals_forget_buttons(app);

    Widget top_anchor = app->display_frame;
    if (app->mode == 2 && app->prog_panel && XtIsManaged(app->prog_panel)) {
        top_anchor = app->prog_panel;
    }
    Widget keypad = XtVaCreateWidget(
        "keypadForm", xmFormWidgetClass, app->content_form,
        XmNfractionBase,     GRID_BASE,
        XmNuserData,         (XtPointer)app,
        XmNtopAttachment,    XmATTACH_WIDGET,
        XmNtopWidget,        top_anchor,
        XmNtopOffset,        8,
        XmNleftAttachment,   XmATTACH_FORM,
        XmNrightAttachment,  XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        NULL);
    app->keypad = keypad;

    int function_cols = (app->mode != 0) ? FUNCTION_COLS : 0;
    int cols = function_cols + NUMBER_COLS;
    g_pad_rows = ck_calc_keypad_rows(app);
    int r0 = g_pad_rows - PAD_ROWS;      /* the number pad's first row */

    /* What the face pass at the end needs: every key with its plain label. */
    struct { Widget button; const char *label; } keys[(PAD_ROWS + 1) * (FUNCTION_COLS + NUMBER_COLS)];
    size_t key_count = 0;
#define ADD_KEY(widget, text) do { keys[key_count].button = (widget); keys[key_count].label = (text); key_count++; } while (0)

    /* The number pad. */
    char decimal_label[2] = { app->decimal_char, '\0' };
    static const char *digit_names[10] = { "zeroBtn", "oneBtn", "twoBtn", "threeBtn", "fourBtn",
                                           "fiveBtn", "sixBtn", "sevenBtn", "eightBtn", "nineBtn" };
    static const char *digit_labels[10] = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9" };
    static const int digit_rows[10] = { 4, 3, 3, 3, 2, 2, 2, 1, 1, 1 };
    static const int digit_cols[10] = { 1, 0, 1, 2, 0, 1, 2, 0, 1, 2 };
    int c0 = function_cols;
    for (int d = 0; d <= 9; ++d) {
        app->btn_digits[d] = create_key_button(keypad, digit_names[d], digit_labels[d],
                                               r0 + digit_rows[d], c0 + digit_cols[d], cols,
                                               ck_calc_cb_digit, (XtPointer)(uintptr_t)('0' + d));
        ADD_KEY(app->btn_digits[d], digit_labels[d]);
    }
    if (app->key_height == 0) {
        /* The natural row height is what a key asks for as a line of text
         * with its margins. It is taken once, from the first keypad: the
         * font does not change while the program runs, and a key asked
         * later, in a window already on the screen, answers with the size
         * the grid has given it instead. */
        XtWidgetGeometry preferred;
        memset(&preferred, 0, sizeof(preferred));
        XtQueryGeometry(app->btn_digits[7], NULL, &preferred);
        if ((preferred.request_mode & CWHeight) && preferred.height > 12) {
            app->key_height = preferred.height;
        }
    }
    app->btn_back = create_key_button(keypad, "backBtn", "Bksp", r0 + 0, c0 + 0, cols, ck_calc_cb_backspace, NULL);
    app->btn_ac = create_key_button(keypad, "acBtn", "AC", r0 + 0, c0 + 1, cols, ck_calc_cb_clear, NULL);
    app->btn_percent = create_key_button(keypad, "percentBtn", app->mode == 2 ? "MOD" : "%", r0 + 0, c0 + 2, cols,
                                         ck_calc_cb_percent, NULL);
    app->btn_div = create_key_button(keypad, "divBtn", "/", r0 + 0, c0 + 3, cols, ck_calc_cb_operator, (XtPointer)(uintptr_t)'/');
    app->btn_mul = create_key_button(keypad, "mulBtn", "*", r0 + 1, c0 + 3, cols, ck_calc_cb_operator, (XtPointer)(uintptr_t)'*');
    app->btn_minus = create_key_button(keypad, "minusBtn", "-", r0 + 2, c0 + 3, cols, ck_calc_cb_operator, (XtPointer)(uintptr_t)'-');
    app->btn_plus = create_key_button(keypad, "plusBtn", "+", r0 + 3, c0 + 3, cols, ck_calc_cb_operator, (XtPointer)(uintptr_t)'+');
    app->btn_sign = create_key_button(keypad, "signBtn", "+/-", r0 + 4, c0 + 0, cols, ck_calc_cb_toggle_sign, NULL);
    app->btn_decimal = create_key_button(keypad, "decimalBtn", decimal_label, r0 + 4, c0 + 2, cols, ck_calc_cb_decimal, NULL);
    app->btn_eq = create_key_button(keypad, "eqBtn", "=", r0 + 4, c0 + 3, cols, ck_calc_cb_equals, NULL);
    ADD_KEY(app->btn_back, "Bksp");
    ADD_KEY(app->btn_ac, "AC");
    ADD_KEY(app->btn_percent, app->mode == 2 ? "MOD" : "%");
    ADD_KEY(app->btn_div, "/");
    ADD_KEY(app->btn_mul, "*");
    ADD_KEY(app->btn_minus, "-");
    ADD_KEY(app->btn_plus, "+");
    ADD_KEY(app->btn_sign, "+/-");
    ADD_KEY(app->btn_eq, "=");
    if (app->mode == 2) {
        XtSetSensitive(app->btn_decimal, False);     /* whole numbers only */
    }

    /* The memory keys of the Basic mode, in the font of the function keys. */
    if (app->mode == 0) {
        static const char *memory_labels[NUMBER_COLS] = { "mc", "m+", "m-", "mr" };
        ensure_scientific_font(app);
        for (int col = 0; col < NUMBER_COLS; ++col) {
            XtCallbackProc memory = NULL;
            char name[32];
            snprintf(name, sizeof(name), "memC%d", col);
            is_memory_key(memory_labels[col], &memory);
            Widget button = create_key_button(keypad, name, memory_labels[col], 0, col, cols, memory, NULL);
            apply_scientific_button_font(app, button);
            ADD_KEY(button, memory_labels[col]);
        }
    }

    /* The function keys, in the next smaller font. */
    if (function_cols > 0) {
        ensure_scientific_font(app);
        for (int row = 0; row < PAD_ROWS; ++row) {
            for (int col = 0; col < FUNCTION_COLS; ++col) {
                const char *label = (app->mode == 2) ? PROG_LABELS[row][col] : SCI_LABELS[row][col];
                char name[32];
                snprintf(name, sizeof(name), "fnR%dC%d", row + 1, col);
                Widget button = create_key_button(keypad, name, label, row, col, cols, NULL, NULL);
                apply_scientific_button_font(app, button);
                if (app->mode == 2) {
                    assign_prog_action(app, button, label);
                } else {
                    assign_sci_action(app, button, label);
                }
                ADD_KEY(button, label);
            }
        }
        /* Set the number pad a little apart from the function keys beside it. */
        Widget first_col[] = { app->btn_back, app->btn_digits[7], app->btn_digits[4],
                               app->btn_digits[1], app->btn_sign };
        for (size_t i = 0; i < sizeof(first_col) / sizeof(first_col[0]); ++i) {
            XtVaSetValues(first_col[i], XmNleftOffset, 12, NULL);
        }
    }

    apply_palette_accents(app);

    /* Now that every key has its final colors, give those that have one
     * their mathematical face. */
    for (size_t i = 0; i < key_count; ++i) {
        key_face_set(keys[i].button, keys[i].label);
    }
#undef ADD_KEY

    XtManageChild(keypad);
    sci_visuals_update(app);
    prog_mode_refresh(app);
    ck_calc_refresh_indicators(app);
}
