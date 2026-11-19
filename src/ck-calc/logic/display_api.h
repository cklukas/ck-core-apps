#ifndef CK_CALC_DISPLAY_API_H
#define CK_CALC_DISPLAY_API_H

#include <stddef.h>

#include "ddnum.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AppState AppState;

void ck_calc_set_display(AppState *app, const char *text);
/* Show a formula being edited, with the caret at `cursor`. */
void ck_calc_set_display_formula(AppState *app, const char *text, size_t cursor);

/* Show a result. The display gets it in the chosen notation; the value
 * itself is kept, so that the next operation works on it at full precision
 * and not on its rounded digits. */
void ck_calc_set_display_value(AppState *app, DD value);

/* The value on the display: the kept result, or the digits being typed. */
DD ck_calc_current_input(AppState *app);

/* Write the result on the display again, after the notation, the digit
 * count or the grouping changed. Typed digits are only regrouped. */
void ck_calc_redisplay(AppState *app);
void ck_calc_reset_state(AppState *app);
void ck_calc_ensure_keyboard_focus(AppState *app);
void ck_calc_reformat_display(AppState *app);

/* Show a word such as COPIED in place of the display for half a second.
 * The display itself, its text and the value behind it, is untouched. */
void ck_calc_show_notice(AppState *app, const char *text);

/* A value as the display writes it: grouped, with the locale's characters. */
void ck_calc_format_value(AppState *app, DD value, char *out, size_t out_size);

/* Bring the indicator line, the line above the value and the angle-unit key
 * in step with the calculator state. Cheap; call after any state change. */
void ck_calc_refresh_indicators(AppState *app);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_DISPLAY_API_H */
