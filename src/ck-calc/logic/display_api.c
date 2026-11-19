#include "display_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include <Xm/Xm.h>
#include <Xm/Label.h>

#include "../app_state.h"
#include "formula_eval.h"
#include "calc_state.h"
#include "../ui/display_canvas.h"

static void update_display(AppState *app)
{
    if (!app || !app->display_label) return;
    display_canvas_redraw(app);
    ck_calc_refresh_indicators(app);
}

static void set_label_text(Widget label, const char *text)
{
    if (!label) return;
    /* An empty string would let the label collapse; a blank keeps its line. */
    XmString xms = XmStringCreateLocalized((char *)((text && text[0]) ? text : " "));
    XtVaSetValues(label, XmNlabelString, xms, NULL);
    XmStringFree(xms);
}

static const char *angle_unit_name(TrigMode mode)
{
    switch (mode) {
        case TRIG_MODE_DEG:  return "Deg";
        case TRIG_MODE_GRAD: return "Grad";
        case TRIG_MODE_TURN: return "Turn";
        case TRIG_MODE_RAD:
        default:             return "Rad";
    }
}

static void format_number(AppState *app, DD value, char *out, size_t out_len)
{
    if (!app || !out || out_len == 0) return;
    calc_format_number_text(value, app->notation, app->digits,
                            app->decimal_char, app->thousands_char, app->show_thousands,
                            out, out_len);
}

static DD current_input(AppState *app)
{
    DD value = dd_from_double(0.0);
    if (!app || app->calc_state.error_state) return value;
    if (app->shown_value_valid) return app->shown_value;
    if (!calc_parse_number_text(app->display, app->decimal_char, app->thousands_char, &value)) {
        return dd_from_double(0.0);
    }
    return value;
}

static void ensure_keyboard_focus(AppState *app)
{
    if (!app || !app->shell) return;
    Widget target = NULL;
    if (app->key_focus_proxy) {
        target = app->key_focus_proxy;
    } else if (app->btn_digits[0]) {
        target = app->btn_digits[0];
    } else if (app->main_form) {
        target = app->main_form;
    }
    if (target) {
        XtSetKeyboardFocus(app->shell, target);
        XmProcessTraversal(target, XmTRAVERSE_CURRENT);
    }
}

static void notice_done(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    app->notice_id = 0;
    app->notice_text[0] = '\0';
    display_canvas_redraw(app);
}

void ck_calc_show_notice(AppState *app, const char *text)
{
    if (!app || !app->display_label || !text) return;
    if (app->notice_id) XtRemoveTimeOut(app->notice_id);
    snprintf(app->notice_text, sizeof(app->notice_text), "%s", text);
    display_canvas_redraw(app);
    app->notice_id = XtAppAddTimeOut(app->app_context, 500, notice_done, app);
}

void ck_calc_format_value(AppState *app, DD value, char *out, size_t out_size)
{
    format_number(app, value, out, out_size);
}

void ck_calc_refresh_indicators(AppState *app)
{
    if (!app) return;
    const CalcState *state = &app->calc_state;
    char info[MAX_DISPLAY_LEN + 16] = "";

    if (state->error_state) {
        /* nothing led to a value */
    } else if (app->mode == 1) {
        if (app->formula_showing_result && app->last_formula[0]) {
            snprintf(info, sizeof(info), "%s =", app->last_formula);
        }
    } else if (app->mode == 2) {
        if (app->prog_showing_result && app->prog_last_formula[0]) {
            snprintf(info, sizeof(info), "%s =", app->prog_last_formula);
        }
    } else if (state->pending_op && state->has_pending_value) {
        char value[MAX_DISPLAY_LEN];
        format_number(app, state->stored_value, value, sizeof(value));
        snprintf(info, sizeof(info), "%s %c", value, state->pending_op);
    }
    snprintf(app->info_text, sizeof(app->info_text), "%s", info);
    snprintf(app->status_text, sizeof(app->status_text), "%s", app->memory_set ? "M" : "");
    display_canvas_redraw(app);
    if (app->btn_trig_unit) {
        set_label_text(app->btn_trig_unit, angle_unit_name(app->trig_mode));
    }
}

void ck_calc_set_display(AppState *app, const char *text)
{
    if (!app || !text) return;
    strncpy(app->display, text, sizeof(app->display) - 1);
    app->display[sizeof(app->display) - 1] = '\0';
    app->display_cursor = -1;
    app->shown_value_valid = false;
    update_display(app);
}

void ck_calc_set_display_formula(AppState *app, const char *text, size_t cursor)
{
    if (!app || !text) return;
    ck_calc_set_display(app, text);
    size_t len = strlen(app->display);
    app->display_cursor = (int)(cursor < len ? cursor : len);
    display_canvas_redraw(app);
}

void ck_calc_set_display_value(AppState *app, DD value)
{
    if (!app) return;
    format_number(app, value, app->display, sizeof(app->display));
    app->display_cursor = -1;
    app->shown_value = value;
    app->shown_value_valid = true;
    update_display(app);
}

DD ck_calc_current_input(AppState *app)
{
    return current_input(app);
}

void ck_calc_redisplay(AppState *app)
{
    if (!app || app->calc_state.error_state) return;
    if (app->shown_value_valid) {
        ck_calc_set_display_value(app, app->shown_value);
    } else {
        ck_calc_reformat_display(app);
        app->shown_value_valid = false;
    }
}

void ck_calc_reset_state(AppState *app)
{
    if (!app) return;
    app->calc_state.stored_value      = dd_from_double(0.0);
    app->calc_state.last_operand      = dd_from_double(0.0);
    app->calc_state.pending_op        = 0;
    app->calc_state.last_op           = 0;
    app->calc_state.has_pending_value = false;
    app->calc_state.entering_new      = true;
    app->calc_state.error_state       = false;
    formula_clear(&app->formula_ctx);
    app->formula_showing_result = false;
    app->formula_last_result = dd_from_double(0.0);
    app->last_formula[0] = '\0';
    app->last_rand_len = 0;
    app->last_rand_token[0] = '\0';
    ck_calc_set_display(app, "0");
}

void ck_calc_ensure_keyboard_focus(AppState *app)
{
    ensure_keyboard_focus(app);
}

void ck_calc_reformat_display(AppState *app)
{
    if (!app || app->calc_state.error_state) return;
    /* Regroup the text itself. Converting it to a number and back would
     * drop what the user has typed but a number does not hold: the zero in
     * "1.0" on the way to "1.05", or digits beyond the display precision. */
    char tmp[MAX_DISPLAY_LEN];
    calc_regroup_number_text(app->display, app->decimal_char, app->thousands_char,
                             app->show_thousands, tmp, sizeof(tmp));
    memcpy(app->display, tmp, sizeof(app->display));
    app->shown_value_valid = false;   /* the display now holds typed digits */
    update_display(app);
}
