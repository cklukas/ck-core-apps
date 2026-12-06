/*
 * ck-calc.c - Simple CDE/Motif calculator (Mac OS style basic layout)
 *
 * Buttons:
 *   Back, AC, %, /
 *   7, 8, 9, *
 *   4, 5, 6, -
 *   1, 2, 3, +
 *   +/-, 0 (double width), =
 *
 * Features:
 *   - Multiple windows via Window -> New (spawns another instance)
 *   - Session handling (geometry + current display value)
 *   - Shared About dialog
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <unistd.h>
#include <time.h>
#include <limits.h>
#include <stdint.h>
#include <locale.h>
#include <math.h>
#include <X11/keysym.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>

#include <X11/Intrinsic.h>
#include <X11/StringDefs.h>
#include <Xm/Xm.h>
#include <Xm/Display.h>
#include <Xm/MainW.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/PushB.h>
#include <Xm/Appearance.h>
#include <Xm/RowColumn.h>
#include <Xm/Notebook.h>
#include <Xm/CascadeB.h>
#include <Xm/ToggleB.h>
#include <Xm/DialogS.h>
#include "../shared/dpi_utils.h"
#include <Xm/DrawingA.h>
#include <Xm/CutPaste.h>
#include <Xm/Protocols.h>
#include <Xm/MwmUtil.h>
#include <Xm/SeparatoG.h>
#include <Dt/Session.h>
#include <Dt/Dt.h>

#include "../shared/session_utils.h"
#include "../shared/about_dialog.h"
#include "../shared/cde_palette.h"
#include "app_state.h"
#include "app_state_utils.h"
#include "logic/formula_eval.h"
#include "logic/display_api.h"
#include "clipboard.h"
#include "ui/keypad_layout.h"
#include "ui/sci_visuals.h"
#include "ui/key_face.h"
#include "ui/prog_mode.h"
#include "ui/history_panel.h"
#include "ui/display_canvas.h"
#include "ui/constants_menu.h"
#include "ui/menu_handlers.h"
#include "ui/window_metrics.h"
#include "logic/formula_mode.h"
#include "logic/input_handler.h"

static AppState *g_app = NULL;

static void key_press_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont);
static void focus_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont);
static void display_button_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont);
static void cb_display_copy(Widget w, XtPointer client_data, XtPointer call_data);
static void cb_display_paste(Widget w, XtPointer client_data, XtPointer call_data);
static void cb_mode_toggle(Widget w, XtPointer client_data, XtPointer call_data);
static void set_mode(AppState *app, int mode, Boolean from_menu);

static void display_button_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)cont;
    AppState *app = (AppState *)client_data;
    if (!app || !event) return;
    if (event->type == ButtonPress) {
        XButtonEvent *bev = &event->xbutton;
        if (bev->button == Button3 && app->display_menu) {
            XmMenuPosition(app->display_menu, bev);
            XtManageChild(app->display_menu);
        }
    }
}

static void cb_display_copy(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    ck_calc_clipboard_copy(app);
    ck_calc_ensure_keyboard_focus(app);
}

static void cb_display_paste(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    ck_calc_clipboard_paste(app);
    ck_calc_ensure_keyboard_focus(app);
}

static void cb_mode_toggle(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    Boolean set = False;
    XtVaGetValues(w, XmNset, &set, NULL);
    if (!set) return;
    int mode = (int)(intptr_t)client_data;
    set_mode(app, mode, True);
}

static void init_exec_path(AppState *app, const char *argv0)
{
    if (!app) return;

    ssize_t len = readlink("/proc/self/exe", app->exec_path,
                           sizeof(app->exec_path) - 1);
    if (len > 0) {
        app->exec_path[len] = '\0';
        return;
    }

    if (argv0 && argv0[0]) {
        if (argv0[0] == '/') {
            strncpy(app->exec_path, argv0, sizeof(app->exec_path) - 1);
            app->exec_path[sizeof(app->exec_path) - 1] = '\0';
            return;
        }

        if (strchr(argv0, '/')) {
            char cwd[PATH_MAX];
            if (getcwd(cwd, sizeof(cwd))) {
                size_t cwd_len  = strlen(cwd);
                size_t argv_len = strlen(argv0);
                size_t needed   = cwd_len + 1 + argv_len + 1;
                if (needed <= sizeof(app->exec_path)) {
                    memcpy(app->exec_path, cwd, cwd_len);
                    app->exec_path[cwd_len] = '/';
                    memcpy(app->exec_path + cwd_len + 1, argv0, argv_len);
                    app->exec_path[cwd_len + 1 + argv_len] = '\0';
                    return;
                }
            }
        }

        strncpy(app->exec_path, argv0, sizeof(app->exec_path) - 1);
        app->exec_path[sizeof(app->exec_path) - 1] = '\0';
    } else {
        strncpy(app->exec_path, "ck-calc", sizeof(app->exec_path) - 1);
        app->exec_path[sizeof(app->exec_path) - 1] = '\0';
    }
}

static void center_shell_on_screen(Widget shell)
{
    if (!shell) return;

    Dimension w = 0, h = 0;
    XtVaGetValues(shell,
                  XmNwidth,  &w,
                  XmNheight, &h,
                  NULL);

    if (w == 0 || h == 0) return;

    Display *dpy = XtDisplay(shell);
    int screen = DefaultScreen(dpy);
    int sw = DisplayWidth(dpy, screen);
    int sh = DisplayHeight(dpy, screen);

    Position x = (Position)((sw - (int)w) / 2);
    Position y = (Position)((sh - (int)h) / 2);
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    XtVaSetValues(shell,
                  XmNx, x,
                  XmNy, y,
                  NULL);
}

static void set_error(AppState *app)
{
    if (!app) return;
    app->calc_state.error_state = true;
    app->calc_state.pending_op = 0;
    app->calc_state.has_pending_value = false;
    app->calc_state.last_op = 0;
    ck_calc_set_display(app, "Error");
    app->calc_state.entering_new = true;
    app->last_rand_len = 0;
    app->last_rand_token[0] = '\0';
}

static void cycle_trig_mode(AppState *app)
{
    if (!app) return;
    int next = ((int)app->trig_mode + 1) % TRIG_MODE_COUNT;
    app->trig_mode = (TrigMode)next;
    ck_calc_save_view_state(app);
    if (app->session_data) {
        session_data_set_int(app->session_data, "trig_mode", app->trig_mode);
    }
    ck_calc_refresh_indicators(app);
}

/* A value written into a formula at its full precision, as an operand
 * that can take any operator after it: a negative one is parenthesized. */
static void format_operand(DD value, char *out, size_t out_size)
{
    char num[64];
    dd_format(value, DD_NOTATION_GENERAL, DD_MAX_DIGITS, num, sizeof(num));
    snprintf(out, out_size, dd_is_negative(value) ? "(%s)" : "%s", num);
}

static void seed_formula_if_empty(AppState *app)
{
    if (!app) return;
    if (!formula_is_empty(&app->formula_ctx)) return;
    if (app->formula_showing_result) {
        formula_mode_seed_with_last_result(app);
        return;
    }
    char buf[80];
    format_operand(ck_calc_current_input(app), buf, sizeof(buf));
    formula_append_str(&app->formula_ctx, buf);
    app->formula_showing_result = false;
}

bool ck_calc_current_value(AppState *app, DD *out_value)
{
    if (!app || !out_value) return false;
    if (app->calc_state.error_state) return false;
    if (app->mode == 2) {
        uint64_t word = 0;
        if (!prog_mode_current_value(app, &word)) return false;
        *out_value = app->prog.is_signed ? dd_from_int(prog_as_signed(word, app->prog.bits))
                                         : dd_from_uint(word);
        return true;
    }
    if (app->mode == 1) {
        if (app->formula_showing_result) {
            *out_value = app->formula_last_result;
            return true;
        }
        if (!formula_is_empty(&app->formula_ctx)) {
            DD val;
            if (!formula_evaluate(&app->formula_ctx, &val, app->trig_mode, &app->formula_last_result, &app->constants)) {
                return false;
            }
            *out_value = val;
            return true;
        }
    }

    *out_value = ck_calc_current_input(app);
    return true;
}

/* Append text to the formula. `continues` says whether the text applies to
 * the value before it (an operator such as "^2" or "!"): then a result on
 * the display, or the 0 of an empty formula, becomes that value first.
 * Text that starts a value of its own (a constant, a function, "(")
 * replaces a result on the display instead. */
static bool append_formula_token(AppState *app, const char *text, Boolean continues)
{
    if (!app || !text || app->mode != 1) return false;
    if (app->calc_state.error_state) {
        ck_calc_reset_state(app);
    }
    if (continues) {
        seed_formula_if_empty(app);
    } else {
        formula_mode_prepare_for_edit(app);
    }
    if (!formula_insert_str(&app->formula_ctx, text)) {
        formula_clear(&app->formula_ctx);
        set_error(app);
        return false;
    }
    app->formula_showing_result = false;
    formula_mode_update_display(app);
    ck_calc_ensure_keyboard_focus(app);
    return true;
}

/* A whole number as a Programmer-mode word; false if it is not whole or
 * does not fit the word size. */
static bool value_as_word(const AppState *app, DD value, uint64_t *out)
{
    int64_t s = 0;
    uint64_t u = 0;
    int bits = app->prog.bits;
    if (dd_is_negative(value)) {
        if (!dd_to_int64(value, &s)) return false;
        if (bits < 64 && s < -((int64_t)1 << (bits - 1))) return false;
        *out = prog_wrap((uint64_t)s, bits);
        return true;
    }
    if (!dd_to_uint64(value, &u)) return false;
    if (bits < 64 && u > (((uint64_t)1 << bits) - 1)) return false;
    *out = u;
    return true;
}

void ck_calc_use_value(AppState *app, DD value)
{
    if (!app || !dd_is_finite(value)) return;
    if (app->mode == 2) {
        uint64_t word = 0;
        if (value_as_word(app, value, &word)) prog_mode_set_value(app, word);
        return;
    }
    if (app->calc_state.error_state) {
        ck_calc_reset_state(app);
    }
    if (app->mode == 1) {
        if (!formula_is_empty(&app->formula_ctx) && !app->formula_showing_result) {
            /* into the formula being typed, as an operand */
            char buf[80];
            format_operand(value, buf, sizeof(buf));
            append_formula_token(app, buf, False);
            return;
        }
        formula_clear(&app->formula_ctx);
        app->formula_last_result = value;
        app->formula_showing_result = true;
        app->last_formula[0] = '\0';
        ck_calc_set_display_value(app, value);
        return;
    }
    /* Basic mode: the value stands as an operand; the next digit replaces it. */
    ck_calc_set_display_value(app, value);
    app->calc_state.entering_new = false;
}

void ck_calc_insert_name(AppState *app, const char *name)
{
    if (!app || !name) return;
    (void)append_formula_token(app, name, False);
}

void ck_calc_display_clicked(AppState *app, int index)
{
    /* a click into a formula being typed puts the cursor there */
    if (!app || index < 0) return;
    if (app->mode == 2) {
        prog_mode_place_cursor(app, (size_t)index);
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    if (app->mode != 1) return;
    if (app->calc_state.error_state || app->formula_showing_result) return;
    if (formula_is_empty(&app->formula_ctx)) return;
    formula_set_cursor(&app->formula_ctx, (size_t)index);
    formula_mode_update_display(app);
    ck_calc_ensure_keyboard_focus(app);
}

void ck_calc_cb_append_str(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = g_app;
    const char *text = (const char *)client_data;
    if (!app || !text || app->mode != 1) return;
    (void)append_formula_token(app, text, False);
}

/* EE: the exponent marker of a number, 1.5E3. It belongs to the number before it. */
void ck_calc_cb_exponent(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app || app->mode != 1) return;
    (void)append_formula_token(app, "E", True);
}

void ck_calc_cb_insert_constant(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = g_app;
    const char *name = (const char *)client_data;
    if (!app || !name || app->mode != 1) return;
    if (strcmp(name, "pi") != 0 && strcmp(name, "e") != 0) return;
    /* The name goes into the formula, so the constant keeps its full precision. */
    (void)append_formula_token(app, name, False);
}

void ck_calc_cb_insert_random(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app || app->mode != 1) return;
    if (app->calc_state.error_state) {
        ck_calc_reset_state(app);
    }
    formula_mode_prepare_for_edit(app);

    /* Pressing it again replaces the number it has just given. */
    FormulaCtx *ctx = &app->formula_ctx;
    if (app->last_rand_len > 0 && formula_cursor(ctx) >= app->last_rand_len &&
        strncmp(formula_text(ctx) + formula_cursor(ctx) - app->last_rand_len,
                app->last_rand_token, app->last_rand_len) == 0) {
        for (size_t i = 0; i < app->last_rand_len; ++i) formula_backspace(ctx);
    }

    char buf[32];
    dd_format(dd_from_double((double)rand() / ((double)RAND_MAX + 1.0)),
              DD_NOTATION_GENERAL, 12, buf, sizeof(buf));
    if (!formula_insert_str(ctx, buf)) {
        formula_clear(ctx);
        app->last_rand_len = 0;
        app->last_rand_token[0] = '\0';
        set_error(app);
        return;
    }
    app->last_rand_len = strlen(buf);
    strncpy(app->last_rand_token, buf, sizeof(app->last_rand_token) - 1);
    app->last_rand_token[sizeof(app->last_rand_token) - 1] = '\0';
    formula_mode_update_display(app);
    ck_calc_ensure_keyboard_focus(app);
}

void ck_calc_cb_toggle_trig_mode(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app || app->mode != 1) return;
    cycle_trig_mode(app);
}

void ck_calc_cb_unary_math(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = g_app;
    const char *op = (const char *)client_data;
    if (!app || !op) return;
    if (app->mode != 1) {
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    Boolean second = sci_visuals_is_second_active(app);

    if (strcmp(op, "1/x") == 0) {
        /* The reciprocal of everything entered so far: 2+3 becomes 1/(2+3). */
        if (app->calc_state.error_state) {
            ck_calc_reset_state(app);
        }
        seed_formula_if_empty(app);
        if (!formula_wrap(&app->formula_ctx, "1/(", ")")) {
            formula_clear(&app->formula_ctx);
            set_error(app);
            return;
        }
        app->formula_showing_result = false;
        formula_mode_update_display(app);
        ck_calc_ensure_keyboard_focus(app);
        return;
    }

    /* Operators that follow a value, and functions that start one. */
    static const struct {
        const char *op;
        const char *token;
        const char *second_token;
        Boolean     continues;
    } keys[] = {
        { "x!",    "!",      NULL,     True  },
        { "x^2",   "^2",     NULL,     True  },
        { "x^3",   "^3",     NULL,     True  },
        { "x^y",   "^",      NULL,     True  },
        { "x^1/y", "^(1/",   NULL,     True  },
        { "sqrt",  "sqrt(",  NULL,     False },
        { "cbrt",  "cbrt(",  NULL,     False },
        { "e^x",   "e^",     NULL,     False },
        { "10^x",  "10^",    "2^",     False },
        { "ln",    "ln(",    NULL,     False },
        { "log10", "log10(", "log2(",  False },
        { "sin",   "sin(",   "asin(",  False },
        { "cos",   "cos(",   "acos(",  False },
        { "tan",   "tan(",   "atan(",  False },
        { "sinh",  "sinh(",  "asinh(", False },
        { "cosh",  "cosh(",  "acosh(", False },
        { "tanh",  "tanh(",  "atanh(", False },
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        if (strcmp(op, keys[i].op) == 0) {
            const char *token = (second && keys[i].second_token) ? keys[i].second_token : keys[i].token;
            append_formula_token(app, token, keys[i].continues);
            if (second && keys[i].second_token) {
                sci_visuals_release_second(app);   /* 2nd applies to one key */
            }
            return;
        }
    }
}

/* In the Basic mode a memory key ends the number being typed, as on a desk
 * calculator: it stays on the display as a value, and the next digit starts
 * a new number instead of extending it. */
static void memory_key_ends_entry(AppState *app, DD value)
{
    if (app->mode == 0 && !app->shown_value_valid) {
        ck_calc_set_display_value(app, value);
    }
}

void ck_calc_cb_memory_clear(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    app->memory_value = dd_from_double(0.0);
    app->memory_set = false;
    ck_calc_refresh_indicators(app);
    ck_calc_ensure_keyboard_focus(app);
}

void ck_calc_cb_memory_add(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    DD value;
    if (!ck_calc_current_value(app, &value)) {
        formula_clear(&app->formula_ctx);
        set_error(app);
        return;
    }
    if (!app->memory_set) {
        app->memory_value = dd_from_double(0.0);
        app->memory_set = true;
    }
    app->memory_value = dd_sum(app->memory_value, value);
    memory_key_ends_entry(app, value);
    ck_calc_refresh_indicators(app);
    ck_calc_ensure_keyboard_focus(app);
}

void ck_calc_cb_memory_subtract(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    DD value;
    if (!ck_calc_current_value(app, &value)) {
        formula_clear(&app->formula_ctx);
        set_error(app);
        return;
    }
    if (!app->memory_set) {
        app->memory_value = dd_from_double(0.0);
        app->memory_set = true;
    }
    app->memory_value = dd_sum(app->memory_value, dd_neg(value));
    memory_key_ends_entry(app, value);
    ck_calc_refresh_indicators(app);
    ck_calc_ensure_keyboard_focus(app);
}

void ck_calc_cb_memory_recall(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app || !app->memory_set) return;
    ck_calc_use_value(app, app->memory_value);
    ck_calc_ensure_keyboard_focus(app);
}

/* -------------------------------------------------------------------------
 * Callbacks
 * ------------------------------------------------------------------------- */

static void cb_digit(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    char digit = (char)(uintptr_t)client_data;
    if (app->mode == 2) {
        prog_mode_digit(app, digit);
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    if (digit > '9') return;         /* A-F exist only in the Programmer mode */
    input_handler_handle_digit(app, digit);
}

void ck_calc_cb_digit(Widget w, XtPointer client_data, XtPointer call_data)
{
    cb_digit(w, client_data, call_data);
}

static void cb_decimal(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app || app->mode == 2) return;
    input_handler_handle_decimal(app);
}

void ck_calc_cb_decimal(Widget w, XtPointer client_data, XtPointer call_data)
{
    cb_decimal(w, client_data, call_data);
}

static void cb_backspace(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    if (app->mode == 2) {
        prog_mode_backspace(app);
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    input_handler_handle_backspace(app);
}

void ck_calc_cb_backspace(Widget w, XtPointer client_data, XtPointer call_data)
{
    cb_backspace(w, client_data, call_data);
}

static void cb_clear(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    if (app->mode == 2) {
        prog_mode_reset(app);
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    input_handler_handle_clear(app);
}

void ck_calc_cb_clear(Widget w, XtPointer client_data, XtPointer call_data)
{
    cb_clear(w, client_data, call_data);
}

static void cb_toggle_sign(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    if (app->mode == 2) {
        prog_mode_negate(app);
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    input_handler_handle_toggle_sign(app);
}

void ck_calc_cb_toggle_sign(Widget w, XtPointer client_data, XtPointer call_data)
{
    cb_toggle_sign(w, client_data, call_data);
}

static void cb_percent(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    if (app->mode == 2) {
        prog_mode_operator(app, "MOD");
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    input_handler_handle_percent(app);
}

void ck_calc_cb_percent(Widget w, XtPointer client_data, XtPointer call_data)
{
    cb_percent(w, client_data, call_data);
}

static void cb_operator(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    char op = (char)(uintptr_t)client_data;
    if (app->mode == 2) {
        prog_mode_arith(app, op);
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    input_handler_handle_operator(app, op);
}

void ck_calc_cb_operator(Widget w, XtPointer client_data, XtPointer call_data)
{
    cb_operator(w, client_data, call_data);
}

static void cb_equals(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    AppState *app = g_app;
    if (!app) return;
    if (app->mode == 2) {
        prog_mode_equals(app);
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    if (app->mode == 1) {
        if (app->calc_state.error_state) {
            ck_calc_reset_state(app);
            return;
        }
        if (formula_is_empty(&app->formula_ctx)) {
            ck_calc_ensure_keyboard_focus(app);
            return;
        }
        DD result;
        if (formula_evaluate(&app->formula_ctx, &result, app->trig_mode, &app->formula_last_result, &app->constants)) {
            /* The display still holds the formula as shown; keep it for the line above the result. */
            memcpy(app->last_formula, app->display, sizeof(app->last_formula));
            formula_clear(&app->formula_ctx);
            app->formula_last_result = result;
            app->formula_showing_result = true;
            ck_calc_set_display_value(app, result);
            history_panel_add(app, app->last_formula, app->display, result);
        } else {
            formula_clear(&app->formula_ctx);
            set_error(app);
        }
        ck_calc_ensure_keyboard_focus(app);
        return;
    }
    input_handler_handle_equals(app);
}

void ck_calc_cb_equals(Widget w, XtPointer client_data, XtPointer call_data)
{
    cb_equals(w, client_data, call_data);
}

void formula_mode_update_display(AppState *app)
{
    if (!app) return;
    const char *formula = formula_text(&app->formula_ctx);
    if (!formula || !*formula) {
        ck_calc_set_display(app, "0");
        return;
    }

    char buf[MAX_DISPLAY_LEN];
    size_t pos = 0;
    for (const char *p = formula; *p && pos + 1 < sizeof(buf); ++p) {
        buf[pos++] = (*p == '.' && app->decimal_char != '.') ? app->decimal_char : *p;
    }
    buf[pos] = '\0';
    ck_calc_set_display_formula(app, buf, formula_cursor(&app->formula_ctx));
}

void formula_mode_prepare_for_edit(AppState *app)
{
    if (!app) return;
    if (app->formula_showing_result) {
        formula_clear(&app->formula_ctx);
        app->formula_showing_result = false;
    }
}

void formula_mode_seed_with_last_result(AppState *app)
{
    if (!app) return;
    /* The previous result enters the next formula by name, so that it is
     * used at its full precision and not as the digits that were shown. */
    formula_clear(&app->formula_ctx);
    formula_append_str(&app->formula_ctx, "ans");
    app->formula_showing_result = false;
}

static void set_mode(AppState *app, int mode, Boolean from_menu)
{
    if (!app) return;
    int prev_mode = app->mode;
    if (mode < 0 || mode > 2) mode = 0;
    if (prev_mode == mode && from_menu) return;
    app->mode = mode;
    if (mode != prev_mode) {
        /* each mode has its own kind of entry: start it clean */
        if (mode == 2) {
            prog_mode_reset(app);
        } else {
            ck_calc_reset_state(app);
        }
    }
    if (app->prog_panel && mode != 2) {
        XtUnmanageChild(app->prog_panel);
    }
    ck_calc_window_fit(app, true);
    if (app->prog_panel && mode == 2) {
        XtManageChild(app->prog_panel);
    }

    Boolean basic_set = (mode == 0) ? True : False;
    Boolean sci_set   = (mode == 1) ? True : False;
    if (app->view_mode_prog_btn) {
        XtVaSetValues(app->view_mode_prog_btn, XmNset, (mode == 2) ? True : False, NULL);
    }
    if (app->view_mode_basic_btn) {
        XtVaSetValues(app->view_mode_basic_btn, XmNset, basic_set, NULL);
    }
    if (app->view_mode_sci_btn) {
        XtVaSetValues(app->view_mode_sci_btn, XmNset, sci_set, NULL);
    }

    ck_calc_save_view_state(app);
    if (app->session_data) {
        session_data_set_int(app->session_data, "mode", mode);
    }

    ck_calc_rebuild_keypad(app);
    ck_calc_window_fit(app, false);
}


/* -------------------------------------------------------------------------
 * About dialog
 * ------------------------------------------------------------------------- */

/* -------------------------------------------------------------------------
 * Keyboard handling
 * ------------------------------------------------------------------------- */

static void activate_button(Widget btn, XEvent *event)
{
    if (!btn) return;
    XtCallActionProc(btn, "ArmAndActivate", event, NULL, 0);
}

static void key_press_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)client_data;
    (void)cont;
    if (!g_app || !event || event->type != KeyPress) return;

    AppState *app = g_app;
    char keybuf[8];
    KeySym sym = NoSymbol;
    XLookupString(&event->xkey, keybuf, sizeof(keybuf), &sym, NULL);
    if (sym == NoSymbol) {
        sym = XLookupKeysym(&event->xkey, 0);
    }
    if (sym == NoSymbol) {
        sym = XLookupKeysym(&event->xkey, 1);
    }
    Display *dpy = XtDisplay(app->shell);
    KeyCode kc = event->xkey.keycode;
    KeyCode kc_kp_enter = (dpy && app->shell) ? XKeysymToKeycode(dpy, XK_KP_Enter) : 0;
    KeyCode kc_return   = (dpy && app->shell) ? XKeysymToKeycode(dpy, XK_Return)   : 0;


    /* Explicit keypad enter handling (some layouts map to keycode 108) */
    if (sym == XK_KP_Enter || (kc_kp_enter && kc == kc_kp_enter) || kc == 108) {
        activate_button(app->btn_eq, event);
        return;
    }

    /* Numpad without NumLock (KP_End, KP_Down, ...) to digits */
    int kp_digit = -1;
    switch (sym) {
        case XK_KP_Insert: kp_digit = 0; break;
        case XK_KP_End:    kp_digit = 1; break;
        case XK_KP_Down:   kp_digit = 2; break;
        case XK_KP_Next:   kp_digit = 3; break;
        case XK_KP_Left:   kp_digit = 4; break;
        case XK_KP_Begin:  kp_digit = 5; break;
        case XK_KP_Right:  kp_digit = 6; break;
        case XK_KP_Home:   kp_digit = 7; break;
        case XK_KP_Up:     kp_digit = 8; break;
        case XK_KP_Prior:  kp_digit = 9; break;
        default: break;
    }
    if (kp_digit >= 0 && kp_digit <= 9 && app->btn_digits[kp_digit]) {
        activate_button(app->btn_digits[kp_digit], event);
        return;
    }

    /* ASCII digit via lookup string */
    if (keybuf[0] >= '0' && keybuf[0] <= '9') {
        int idx = keybuf[0] - '0';
        if (idx >= 0 && idx <= 9 && app->btn_digits[idx]) {
            activate_button(app->btn_digits[idx], event);
            return;
        }
    }

    /* Enter/Return via lookup string (helps some keypad mappings) */
    if (keybuf[0] == '\r' || keybuf[0] == '\n') {
        activate_button(app->btn_eq, event);
        return;
    }

    /* Enter/Return via keycode fallback (some layouts may not map keysym) */
    if ((kc_return && kc == kc_return)) {
        activate_button(app->btn_eq, event);
        return;
    }

    /* Digits (main keyboard and keypad) */
    if ((sym >= XK_0 && sym <= XK_9) || (sym >= XK_KP_0 && sym <= XK_KP_9)) {
        int idx = (sym >= XK_KP_0 && sym <= XK_KP_9)
                    ? (int)(sym - XK_KP_0)
                    : (int)(sym - XK_0);
        if (idx >= 0 && idx <= 9 && app->btn_digits[idx]) {
            activate_button(app->btn_digits[idx], event);
        }
        return;
    }

    if (event->xkey.state & ControlMask) {
        return;   /* Ctrl+C, Ctrl+V, Ctrl+N are menu accelerators, not keys of the pad */
    }

    if (app->mode == 1) {
        FormulaCtx *ctx = &app->formula_ctx;
        Boolean editing = !app->calc_state.error_state && !app->formula_showing_result;
        switch (sym) {
            case XK_Left:
                if (editing && formula_cursor_left(ctx)) formula_mode_update_display(app);
                return;
            case XK_Right:
                if (editing && formula_cursor_right(ctx)) formula_mode_update_display(app);
                return;
            case XK_Home:
                if (editing) { formula_cursor_home(ctx); formula_mode_update_display(app); }
                return;
            case XK_End:
                if (editing) { formula_cursor_end(ctx); formula_mode_update_display(app); }
                return;
            case XK_Delete:
                if (editing && formula_delete(ctx)) formula_mode_update_display(app);
                return;
            case XK_Escape:
                activate_button(app->btn_ac, event);
                return;
            default:
                break;
        }
        /* Letters spell the names of functions, constants and stored values;
         * a capital E is the exponent marker of a number. */
        if (sym >= XK_a && sym <= XK_z) {
            char name[2] = { (char)('a' + (sym - XK_a)), '\0' };
            ck_calc_insert_name(app, name);
            return;
        }
        if (sym == XK_E) {
            ck_calc_cb_exponent(NULL, NULL, NULL);
            return;
        }
        if (sym >= XK_A && sym <= XK_Z) return;
    }

    if (app->mode == 2) {
        /* a-f are digits here, and the logic operators have their C signs */
        const char *word = NULL;
        if (sym >= XK_a && sym <= XK_f) {
            prog_mode_digit(app, (char)('A' + (sym - XK_a)));
            return;
        }
        if (sym >= XK_A && sym <= XK_F) {
            prog_mode_digit(app, (char)('A' + (sym - XK_A)));
            return;
        }
        switch (sym) {
            case XK_ampersand:   word = "AND"; break;
            case XK_bar:         word = "OR";  break;
            case XK_asciicircum: word = "XOR"; break;
            case XK_asciitilde:  word = "NOT"; break;
            case XK_less:        word = "<<";  break;
            case XK_greater:     word = ">>";  break;
            case XK_parenleft:   prog_mode_paren(app, '('); return;
            case XK_parenright:  prog_mode_paren(app, ')'); return;
            case XK_exclam:      return;
            case XK_Left:        prog_mode_move_cursor(app, -1); return;
            case XK_Right:       prog_mode_move_cursor(app, 1); return;
            case XK_Home:        prog_mode_move_cursor(app, -2); return;
            case XK_End:         prog_mode_move_cursor(app, 2); return;
            case XK_Delete:      prog_mode_delete(app); return;
            default: break;
        }
        if (word) {
            prog_mode_operator(app, word);
            return;
        }
        if (sym == XK_Escape) {
            activate_button(app->btn_ac, event);
            return;
        }
    }

    switch (sym) {
        case XK_BackSpace:
        case XK_Delete:
        case XK_KP_Delete:
            activate_button(app->btn_back, event);
            return;
        case XK_a:
        case XK_A:
        case XK_c:
        case XK_C:
        case XK_Escape:
            activate_button(app->btn_ac, event);
            return;
        case XK_parenleft:
            ck_calc_cb_append_str(NULL, (XtPointer)"(", NULL);
            return;
        case XK_parenright:
            ck_calc_cb_append_str(NULL, (XtPointer)")", NULL);
            return;
        case XK_asciicircum:
            ck_calc_cb_unary_math(NULL, (XtPointer)"x^y", NULL);
            return;
        case XK_exclam:
            ck_calc_cb_unary_math(NULL, (XtPointer)"x!", NULL);
            return;
        case XK_plus:
        case XK_KP_Add:
            activate_button(app->btn_plus, event);
            return;
        case XK_minus:
        case XK_KP_Subtract:
            activate_button(app->btn_minus, event);
            return;
        case XK_asterisk:
        case XK_KP_Multiply:
            activate_button(app->btn_mul, event);
            return;
        case XK_slash:
        case XK_KP_Divide:
            activate_button(app->btn_div, event);
            return;
        case XK_percent:
            activate_button(app->btn_percent, event);
            return;
        case XK_equal:
        case XK_KP_Enter:
        case XK_Return:
        case XK_Linefeed:
            activate_button(app->btn_eq, event);
            return;
        case XK_period:
        case XK_comma:
        case XK_KP_Decimal:
        case XK_KP_Separator:
            /* Only react if key matches locale decimal or KP decimal */
            if ((sym == XK_period && app->decimal_char == '.') ||
                (sym == XK_comma  && app->decimal_char == ',') ||
                sym == XK_KP_Decimal) {
                activate_button(app->btn_decimal, event);
            }
            return;
        default:
            break;
    }
}

static void focus_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)client_data;
    (void)cont;
    if (!event) return;
    /* Only when the window itself gains the focus. A menu that is posted
     * takes the keyboard with a grab; answering that by pulling the focus
     * back would take the menu down again as soon as the button is let go. */
    if (event->type == FocusIn && event->xfocus.mode == NotifyNormal) {
        ck_calc_ensure_keyboard_focus(g_app);
    }
}

static void shell_map_handler(Widget w, XtPointer client_data, XEvent *event, Boolean *cont)
{
    (void)w;
    (void)cont;
    if (!event || event->type != MapNotify) return;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    ck_calc_window_fit(app, true);
}

static void build_ui(AppState *app)
{
    if (!app) return;

    Widget main_window = XtVaCreateWidget(
        "mainWindow",
        xmMainWindowWidgetClass, app->shell,
        XmNshadowThickness, 0,
        XmNwidth,           280,
        XmNheight,          320,
        NULL);
    app->main_window = main_window;

    /* Menubar (flush to edges) */
    Widget menubar = XmCreateMenuBar(main_window, "menubar", NULL, 0);
    app->menubar = menubar;

    Widget main_form = XmCreateForm(main_window, "mainForm", NULL, 0);
    XtVaSetValues(main_form,
                  XmNshadowThickness, 0,
                  XmNmarginWidth,     0,
                  XmNmarginHeight,    0,
                  XmNwidth,           280,
                  XmNheight,          280,
                  NULL);
    app->main_form = main_form;

    /* Hidden focus proxy to capture keyboard events */
    Arg fargs[10];
    int fn = 0;
    XtSetArg(fargs[fn], XmNwidth, 1); fn++;
    XtSetArg(fargs[fn], XmNheight, 1); fn++;
    XtSetArg(fargs[fn], XmNhighlightThickness, 0); fn++;
    XtSetArg(fargs[fn], XmNshadowThickness, 0); fn++;
    XtSetArg(fargs[fn], XmNtraversalOn, True); fn++;
    XtSetArg(fargs[fn], XmNnavigationType, XmTAB_GROUP); fn++;
    XtSetArg(fargs[fn], XmNtopAttachment, XmATTACH_FORM); fn++;
    XtSetArg(fargs[fn], XmNleftAttachment, XmATTACH_FORM); fn++;
    app->key_focus_proxy = XmCreateDrawingArea(main_form, "focusProxy", fargs, fn);
    XtManageChild(app->key_focus_proxy);
    XmAddTabGroup(app->key_focus_proxy);
    XtAddEventHandler(app->key_focus_proxy, KeyPressMask, False, key_press_handler, NULL);
    XtAddEventHandler(app->key_focus_proxy, FocusChangeMask, False, focus_handler, NULL);
    XtVaSetValues(app->key_focus_proxy, XmNtraversalOn, True, NULL);

    /* Content area with padding for display + keypad */
    Widget content_form = XmCreateForm(main_form, "contentForm", NULL, 0);
    XtVaSetValues(content_form,
                  XmNshadowThickness,  0,
                  XmNmarginWidth,      8,
                  XmNmarginHeight,     8,
                  XmNtopAttachment,    XmATTACH_FORM,
                  XmNtopOffset,        6,
                  XmNleftAttachment,   XmATTACH_FORM,
                  XmNrightAttachment,  XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  NULL);
    app->content_form = content_form;

    /* File menu */
    Widget window_pane = XmCreatePulldownMenu(menubar, "fileMenu", NULL, 0);
    Widget window_cascade = XtVaCreateManagedWidget(
        "fileCascade",
        xmCascadeButtonWidgetClass, menubar,
        XmNlabelString, XmStringCreateLocalized("File"),
        XmNmnemonic, 'F',
        XmNsubMenuId, window_pane,
        NULL
    );
    

    Widget new_item = XtVaCreateManagedWidget(
        "newItem",
        xmPushButtonWidgetClass, window_pane,
        XmNlabelString,    XmStringCreateLocalized("New"),
        XmNaccelerator,    "Ctrl<Key>N",
        XmNacceleratorText,XmStringCreateLocalized("Ctrl+N"),
        NULL
    );
    XtAddCallback(new_item, XmNactivateCallback, menu_handlers_cb_menu_new, (XtPointer)app);

    Widget close_item = XtVaCreateManagedWidget(
        "closeItem",
        xmPushButtonWidgetClass, window_pane,
        XmNlabelString,    XmStringCreateLocalized("Close"),
        XmNaccelerator,    "Alt<Key>F4",
        XmNacceleratorText,XmStringCreateLocalized("Alt+F4"),
        NULL
    );
    XtAddCallback(close_item, XmNactivateCallback, menu_handlers_cb_menu_close, (XtPointer)app);

    /* Edit menu */
    Widget edit_pane = XmCreatePulldownMenu(menubar, "editMenu", NULL, 0);
    XtVaCreateManagedWidget(
        "editCascade",
        xmCascadeButtonWidgetClass, menubar,
        XmNlabelString, XmStringCreateLocalized("Edit"),
        XmNmnemonic, 'E',
        XmNsubMenuId, edit_pane,
        NULL
    );
    Widget edit_copy = XtVaCreateManagedWidget(
        "copyItem",
        xmPushButtonWidgetClass, edit_pane,
        XmNlabelString,    XmStringCreateLocalized("Copy"),
        XmNmnemonic,       'C',
        XmNaccelerator,    "Ctrl<Key>C",
        XmNacceleratorText,XmStringCreateLocalized("Ctrl+C"),
        NULL
    );
    XtAddCallback(edit_copy, XmNactivateCallback, cb_display_copy, (XtPointer)app);
    Widget edit_paste = XtVaCreateManagedWidget(
        "pasteItem",
        xmPushButtonWidgetClass, edit_pane,
        XmNlabelString,    XmStringCreateLocalized("Paste"),
        XmNmnemonic,       'P',
        XmNaccelerator,    "Ctrl<Key>V",
        XmNacceleratorText,XmStringCreateLocalized("Ctrl+V"),
        NULL
    );
    XtAddCallback(edit_paste, XmNactivateCallback, cb_display_paste, (XtPointer)app);
    XtVaCreateManagedWidget("editSeparator", xmSeparatorGadgetClass, edit_pane, NULL);
    Widget copy_history = XtVaCreateManagedWidget(
        "copyHistoryItem",
        xmPushButtonWidgetClass, edit_pane,
        XmNlabelString, XmStringCreateLocalized("Copy History"),
        XmNmnemonic,    'H',
        NULL
    );
    XtAddCallback(copy_history, XmNactivateCallback, menu_handlers_cb_copy_history, (XtPointer)app);
    Widget clear_history = XtVaCreateManagedWidget(
        "clearHistoryItem",
        xmPushButtonWidgetClass, edit_pane,
        XmNlabelString, XmStringCreateLocalized("Clear History"),
        XmNmnemonic,    'l',
        NULL
    );
    XtAddCallback(clear_history, XmNactivateCallback, menu_handlers_cb_clear_history, (XtPointer)app);

    /* View menu */
    Widget view_pane = XmCreatePulldownMenu(menubar, "viewMenu", NULL, 0);
    Widget view_cascade = XtVaCreateManagedWidget(
        "viewCascade",
        xmCascadeButtonWidgetClass, menubar,
        XmNlabelString, XmStringCreateLocalized("View"),
        XmNmnemonic, 'V',
        XmNsubMenuId, view_pane,
        NULL
    );
    (void)view_cascade;

    Widget thousand_toggle = XtVaCreateManagedWidget(
        "thousandToggle",
        xmToggleButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Show thousands separators"),
        XmNset, app->show_thousands ? True : False,
        NULL
    );
    XtAddCallback(thousand_toggle, XmNvalueChangedCallback, menu_handlers_cb_toggle_thousands, (XtPointer)app);

    /* How results are written, and with how many digits. */
    Arg radio_args[2];
    XtSetArg(radio_args[0], XmNradioBehavior, True);
    XtSetArg(radio_args[1], XmNuserData, (XtPointer)app);   /* for the items' callbacks */
    Widget notation_pane = XmCreatePulldownMenu(view_pane, "notationMenu", radio_args, 2);
    XtVaCreateManagedWidget(
        "notationCascade",
        xmCascadeButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Notation"),
        XmNmnemonic,    'N',
        XmNsubMenuId,   notation_pane,
        NULL
    );
    static const char *notation_names[DD_NOTATION_COUNT] = { "General", "Fixed", "Scientific", "Engineering" };
    for (int i = 0; i < DD_NOTATION_COUNT; ++i) {
        Widget item = XtVaCreateManagedWidget(
            "notationItem",
            xmToggleButtonWidgetClass, notation_pane,
            XmNlabelString,   XmStringCreateLocalized((char *)notation_names[i]),
            XmNindicatorType, XmONE_OF_MANY,
            XmNset,           (app->notation == (DDNotation)i) ? True : False,
            NULL
        );
        XtAddCallback(item, XmNvalueChangedCallback, menu_handlers_cb_notation, (XtPointer)(intptr_t)i);
    }
    Widget digits_pane = XmCreatePulldownMenu(view_pane, "digitsMenu", radio_args, 2);
    XtVaCreateManagedWidget(
        "digitsCascade",
        xmCascadeButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Digits"),
        XmNmnemonic,    'D',
        XmNsubMenuId,   digits_pane,
        NULL
    );
    static const int digit_choices[] = { 0, 1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 20, 25 };
    for (size_t i = 0; i < sizeof(digit_choices) / sizeof(digit_choices[0]); ++i) {
        char text[8];
        snprintf(text, sizeof(text), "%d", digit_choices[i]);
        Widget item = XtVaCreateManagedWidget(
            "digitsItem",
            xmToggleButtonWidgetClass, digits_pane,
            XmNlabelString,   XmStringCreateLocalized(text),
            XmNindicatorType, XmONE_OF_MANY,
            XmNset,           (app->digits == digit_choices[i]) ? True : False,
            NULL
        );
        XtAddCallback(item, XmNvalueChangedCallback, menu_handlers_cb_digits, (XtPointer)(intptr_t)digit_choices[i]);
    }

    XtVaCreateManagedWidget(
        "viewSeparator",
        xmSeparatorGadgetClass, view_pane,
        NULL
    );

    Widget mode_basic = XtVaCreateManagedWidget(
        "modeBasic",
        xmToggleButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Basic"),
        XmNindicatorType, XmONE_OF_MANY,
        XmNvisibleWhenOff, True,
        XmNset, (app->mode == 0) ? True : False,
        NULL
    );
    Widget mode_sci = XtVaCreateManagedWidget(
        "modeScientific",
        xmToggleButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Scientific"),
        XmNindicatorType, XmONE_OF_MANY,
        XmNvisibleWhenOff, True,
        XmNset, (app->mode == 1) ? True : False,
        NULL
    );
    Widget mode_prog = XtVaCreateManagedWidget(
        "modeProgrammer",
        xmToggleButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Programmer"),
        XmNindicatorType, XmONE_OF_MANY,
        XmNvisibleWhenOff, True,
        XmNset, (app->mode == 2) ? True : False,
        NULL
    );
    app->view_mode_basic_btn = mode_basic;
    app->view_mode_sci_btn   = mode_sci;
    app->view_mode_prog_btn  = mode_prog;
    XtAddCallback(mode_basic, XmNvalueChangedCallback, cb_mode_toggle, (XtPointer)(intptr_t)0);
    XtAddCallback(mode_sci,   XmNvalueChangedCallback, cb_mode_toggle, (XtPointer)(intptr_t)1);
    XtAddCallback(mode_prog,  XmNvalueChangedCallback, cb_mode_toggle, (XtPointer)(intptr_t)2);

    XtVaCreateManagedWidget("historySeparator", xmSeparatorGadgetClass, view_pane, NULL);
    Widget history_toggle = XtVaCreateManagedWidget(
        "historyToggle",
        xmToggleButtonWidgetClass, view_pane,
        XmNlabelString,     XmStringCreateLocalized("Show History"),
        XmNmnemonic,        'H',
        XmNaccelerator,     "Ctrl<Key>H",
        XmNacceleratorText, XmStringCreateLocalized("Ctrl+H"),
        XmNset,             app->show_history ? True : False,
        NULL
    );
    XtAddCallback(history_toggle, XmNvalueChangedCallback, menu_handlers_cb_toggle_history, (XtPointer)app);

    constants_menu_create(app, menubar);

    /* Help menu */
    Widget help_pane = XmCreatePulldownMenu(menubar, "helpMenu", NULL, 0);
    Widget help_cascade = XtVaCreateManagedWidget(
        "helpCascade",
        xmCascadeButtonWidgetClass, menubar,
        XmNlabelString, XmStringCreateLocalized("Help"),
        XmNmnemonic, 'H',
        XmNsubMenuId, help_pane,
        XmNmenuHelpWidget, NULL,
        NULL
    );
    XtVaSetValues(menubar, XmNmenuHelpWidget, help_cascade, NULL);

    Widget about_item = XtVaCreateManagedWidget(
        "aboutCalc",
        xmPushButtonWidgetClass, help_pane,
        XmNlabelString, XmStringCreateLocalized("About"),
        NULL
    );
    XtAddCallback(about_item, XmNactivateCallback, menu_handlers_cb_about, (XtPointer)app);

    /* Display: a sunken field with a small line for indicators and for what
     * led to the value, and the value itself below it. */
    Widget display_frame = XtVaCreateManagedWidget(
        "displayFrame",
        xmFrameWidgetClass, content_form,
        XmNshadowType,      XmSHADOW_IN,
        XmNshadowThickness, 2,
        XmNmarginWidth,     0,
        XmNmarginHeight,    0,
        XmNresizable,       False,
        XmNtopAttachment,   XmATTACH_FORM,
        XmNleftAttachment,  XmATTACH_FORM,
        XmNleftOffset,      12,   /* content margin plus the keys' own 4px inset */
        XmNrightAttachment, XmATTACH_FORM,
        XmNrightOffset,     12,
        NULL
    );
    app->display_frame = display_frame;
    Widget display_label = display_canvas_create(app, display_frame, window_cascade);
    app->display_cursor = -1;
    XtAddEventHandler(display_label, ButtonPressMask, True, display_button_handler, (XtPointer)app);

    prog_mode_create_panel(app, content_form, display_frame);
    history_panel_create(app, main_form);

    /* Context menu for display (Copy/Paste) */
    Widget menu = XmCreatePopupMenu(display_label, "displayPopup", NULL, 0);
    app->display_menu = menu;
    Widget copy_item = XtVaCreateManagedWidget(
        "copyItem",
        xmPushButtonWidgetClass, menu,
        XmNlabelString, XmStringCreateLocalized("Copy"),
        NULL
    );
    Widget paste_item = XtVaCreateManagedWidget(
        "pasteItem",
        xmPushButtonWidgetClass, menu,
        XmNlabelString, XmStringCreateLocalized("Paste"),
        NULL
    );
    XtAddCallback(copy_item, XmNactivateCallback, cb_display_copy, (XtPointer)app);
    XtAddCallback(paste_item, XmNactivateCallback, cb_display_paste, (XtPointer)app);

    /* Keypad */
    ck_calc_rebuild_keypad(app);

    XtManageChild(menubar);
    XmMainWindowSetAreas(main_window, menubar, NULL, NULL, NULL, main_form);
    ck_calc_window_fit(app, false);
    XtManageChild(content_form);
    XtManageChild(main_form);
    XtManageChild(main_window);
}

/* -------------------------------------------------------------------------
 * main
 * ------------------------------------------------------------------------- */

static XmAppearanceProfile s_calc_last_prof = XmAPPEARANCE_CLASSIC;
static XmAppearanceDensity s_calc_last_dens = XmAPPEARANCE_DENSITY_COMFORTABLE;
static Pixel s_calc_last_bg = 0;
static Pixel s_calc_last_act_bg = 0;
static Pixel s_calc_last_ina_bg = 0;
static Dimension s_calc_last_sp = 0;
static double s_calc_last_scale = 1.0;
static Boolean s_calc_scale_changed_pending = False;
static Boolean s_calc_theme_baseline_set = False;
static Boolean s_calc_sync_pending = False;

static void ck_calc_live_theme_sync_timeout(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    AppState *app = (AppState *)client_data;
    bool fit_exact = (s_calc_scale_changed_pending != False);
    s_calc_scale_changed_pending = False;
    s_calc_sync_pending = False;
    if (!app || !app->shell || !XtIsRealized(app->shell)) return;

    Display *dpy = XtDisplay(app->shell);
    Colormap cmap = DefaultColormapOfScreen(XtScreen(app->shell));
    app->palette_ok = cde_palette_read(dpy, DefaultScreen(dpy), cmap, &app->palette);

    ck_calc_cleanup_scientific_font(app);
    key_face_cleanup();
    app->key_height = 0;
    app->second_shadow_cached = False;
    app->second_color_cached = False;

    if (app->keypad) {
        XtDestroyWidget(app->keypad);
        app->keypad = NULL;
    }
    if (app->show_history) {
        history_panel_set_visible(app, true);
    }
    display_canvas_sync_metrics(app);
    prog_mode_sync_metrics(app);
    ck_calc_window_fit(app, !fit_exact);
    ck_calc_rebuild_keypad(app);
    ck_calc_window_fit(app, !fit_exact);
    display_canvas_redraw(app);
}

static void ck_calc_scale_changed_cb(Widget w, double old_scale, double new_scale, XtPointer client_data)
{
    (void)w;
    (void)old_scale;
    AppState *app = (AppState *)client_data;
    if (!app || !app->app_context) return;
    if (fabs(new_scale - s_calc_last_scale) > 0.01 || !s_calc_theme_baseline_set) {
        s_calc_last_scale = (new_scale > 0.25) ? new_scale : 1.0;
        s_calc_scale_changed_pending = True;
        if (!s_calc_sync_pending) {
            s_calc_sync_pending = True;
            XtAppAddTimeOut(app->app_context, 15,
                            ck_calc_live_theme_sync_timeout, (XtPointer)app);
        }
    }
}

static void ck_calc_live_theme_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app || !app->shell || !app->main_form) return;

    Display *dpy = XtDisplay(app->shell);
    XmAppearanceProfile prof = XmAPPEARANCE_CLASSIC;
    XmAppearanceDensity dens = XmAPPEARANCE_DENSITY_COMFORTABLE;
    Dimension sp = 0;
    double cur_scale = 1.0;
    Pixel cur_bg = 0;
    Pixel act_bg = 0, ina_bg = 0;

    (void)XmGetAppearanceProfile(dpy, &prof);
    (void)XmGetAppearanceDensity(dpy, &dens);
    (void)XmGetAppearanceSpacing(dpy, XmAPPEARANCE_SPACING_MEDIUM, &sp);
    if (!XmGetWidgetScale(app->shell, &cur_scale) || !(cur_scale > 0.25)) {
        cur_scale = 1.0;
    }
    XtVaGetValues(app->main_form, XmNbackground, &cur_bg, NULL);
    {
        XmPixelSet psets[XmCO_MAX_NUM_COLORS];
        short a = 0, in = 0, p = 0, s = 0, t = 0;
        int cu = 0;
        if (XmeGetColorObjData(XtScreen(app->shell), &cu, psets,
                               XmCO_MAX_NUM_COLORS, &a, &in, &p, &s, &t)) {
            if (a >= 0 && a < XmCO_MAX_NUM_COLORS)
                act_bg = psets[a].bg;
            if (in >= 0 && in < XmCO_MAX_NUM_COLORS)
                ina_bg = psets[in].bg;
        }
    }

    if (!s_calc_theme_baseline_set) {
        s_calc_last_prof = prof;
        s_calc_last_dens = dens;
        s_calc_last_bg = cur_bg;
        s_calc_last_act_bg = act_bg;
        s_calc_last_ina_bg = ina_bg;
        s_calc_last_sp = sp;
        s_calc_last_scale = cur_scale;
        s_calc_theme_baseline_set = True;
        return;
    }

    Boolean scale_changed = (fabs(cur_scale - s_calc_last_scale) > 0.01) ? True : False;
    if (prof != s_calc_last_prof || dens != s_calc_last_dens ||
        cur_bg != s_calc_last_bg || act_bg != s_calc_last_act_bg ||
        ina_bg != s_calc_last_ina_bg || sp != s_calc_last_sp || scale_changed) {
        s_calc_last_prof = prof;
        s_calc_last_dens = dens;
        s_calc_last_bg = cur_bg;
        s_calc_last_act_bg = act_bg;
        s_calc_last_ina_bg = ina_bg;
        s_calc_last_sp = sp;
        s_calc_last_scale = cur_scale;
        if (scale_changed) {
            s_calc_scale_changed_pending = True;
        }
        if (!s_calc_sync_pending) {
            s_calc_sync_pending = True;
            XtAppAddTimeOut(app->app_context, 15,
                            ck_calc_live_theme_sync_timeout, (XtPointer)app);
        }
    }
}

int main(int argc, char *argv[])
{
    AppState app;
    memset(&app, 0, sizeof(app));
    g_app = &app;
    XtSetLanguageProc(NULL, NULL, NULL);
    setlocale(LC_ALL, "");

    ck_calc_init_locale_settings(&app);
    srand((unsigned int)time(NULL) ^ (unsigned int)getpid());
    app.show_thousands = true;
    app.notation = DD_NOTATION_GENERAL;
    app.digits = 12;
    app.prog.bits = 64;
    app.prog.is_signed = true;
    app.prog.base = 10;
    history_init(&app.history);
    constants_menu_load(&app);
    app.mode = 0; /* basic by default */
    app.trig_mode = TRIG_MODE_RAD;
    ck_calc_load_view_state(&app);

    char *session_id = session_parse_argument(&argc, argv);
    app.session_data = session_data_create(session_id);
    free(session_id);
    init_exec_path(&app, argv[0]);
    ck_calc_reset_state(&app);

    app.shell = XtVaAppInitialize(&app.app_context,
                                  "CkCalc",
                                  NULL, 0,
                                  &argc, argv,
                                  NULL,
                                  XmNtitle, "Calculator",
                                  XmNiconName, "Calculator",
                                  XmNkeyboardFocusPolicy, XmEXPLICIT,
                                  NULL);

    DtInitialize(XtDisplay(app.shell), app.shell, "CkCalc", "CkCalc");
    Display *dpy = XtDisplay(app.shell);
    Colormap cmap = DefaultColormapOfScreen(XtScreen(app.shell));
    app.palette_ok = cde_palette_read(dpy, DefaultScreen(dpy), cmap, &app.palette);

    /* Load session data (geometry + display) */
    if (app.session_data) {
        if (session_load(app.shell, app.session_data)) {
            const char *saved_disp = session_data_get(app.session_data, "display");
            if (saved_disp && saved_disp[0]) {
                ck_calc_set_display(&app, saved_disp);
                app.calc_state.entering_new = true;
            }
            if (session_data_has(app.session_data, "show_thousands")) {
                app.show_thousands = session_data_get_int(app.session_data, "show_thousands", app.show_thousands ? 1 : 0) != 0;
            }
            if (session_data_has(app.session_data, "mode")) {
                app.mode = session_data_get_int(app.session_data, "mode", app.mode);
            }
            if (session_data_has(app.session_data, "trig_mode")) {
                int t = session_data_get_int(app.session_data, "trig_mode", app.trig_mode);
                if (t < 0 || t >= TRIG_MODE_COUNT) t = TRIG_MODE_RAD;
                app.trig_mode = (TrigMode)t;
            }
        }
    }

    build_ui(&app);
    ck_calc_window_setup(&app);
    history_panel_set_visible(&app, app.show_history);
    set_mode(&app, app.mode, False);

    if (app.session_data) {
        if (!session_apply_geometry(app.shell, app.session_data, "x", "y", "w", "h")) {
            center_shell_on_screen(app.shell);
        }
    } else {
        center_shell_on_screen(app.shell);
    }

    ck_calc_window_fit(&app, true);

    XtRealizeWidget(app.shell);
    ck_calc_window_fit(&app, true);

    /* Keyboard handler for shortcuts/digits */
    XtAddEventHandler(app.shell, StructureNotifyMask, False, shell_map_handler, (XtPointer)&app);
    XtAddEventHandler(app.shell, KeyPressMask, True, key_press_handler, NULL);
    XtAddEventHandler(app.shell, FocusChangeMask, False, focus_handler, NULL);
    if (app.main_form) {
        XtAddEventHandler(app.main_form, KeyPressMask, True, key_press_handler, NULL);
        XtAddEventHandler(app.main_form, FocusChangeMask, False, focus_handler, NULL);
    }
    if (app.key_focus_proxy) {
        XtSetKeyboardFocus(app.shell, app.key_focus_proxy);
        XmProcessTraversal(app.key_focus_proxy, XmTRAVERSE_CURRENT);
    } else if (app.main_form) {
        XtSetKeyboardFocus(app.shell, app.main_form);
    }
    ck_calc_ensure_keyboard_focus(&app);

    Atom wm_delete = XmInternAtom(XtDisplay(app.shell), "WM_DELETE_WINDOW", False);
    Atom wm_save   = XmInternAtom(XtDisplay(app.shell), "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(app.shell, wm_delete, menu_handlers_cb_wm_delete, (XtPointer)&app);
    XmAddWMProtocolCallback(app.shell, wm_save,   menu_handlers_cb_wm_save, (XtPointer)&app);
    XmActivateWMProtocol(app.shell, wm_delete);
    XmActivateWMProtocol(app.shell, wm_save);

    if (app.display_label) {
        XtAddCallback(app.display_label, XmNexposeCallback,
                      ck_calc_live_theme_expose_cb, (XtPointer)&app);
    }
    ck_dpi_register_scale_change(app.shell, ck_calc_scale_changed_cb, (XtPointer)&app);

    XtAppMainLoop(app.app_context);

    key_face_cleanup();
    ck_calc_cleanup_scientific_font(&app);
    session_data_free(app.session_data);
    return 0;
}
