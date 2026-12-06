#ifndef CK_CALC_PROG_MODE_H
#define CK_CALC_PROG_MODE_H

/* The Programmer mode: whole numbers of a chosen word size, typed and
 * shown in base 16, 10, 8 or 2, with logic operations, shifts and rotates.
 * Below the display a readout shows the current value in the other bases
 * and as a field of bits; clicking a bit flips it. */

#include <Xm/Xm.h>

#include "../app_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create the readout panel inside `parent`, below `above`. It stays
 * unmanaged outside the Programmer mode. */
void prog_mode_create_panel(AppState *app, Widget parent, Widget above);

/* Entering the mode, and anything that changes what it shows. */
void prog_mode_reset(AppState *app);
void prog_mode_refresh(AppState *app);
void prog_mode_sync_metrics(AppState *app);

/* Keys. `digit` is 0-9 or A-F; `op` is an arithmetic sign. */
void prog_mode_digit(AppState *app, char digit);
void prog_mode_arith(AppState *app, char op);
void prog_mode_backspace(AppState *app);
void prog_mode_delete(AppState *app);                    /* what follows the caret */
void prog_mode_move_cursor(AppState *app, int where);    /* -2 start, -1 left, 1 right, 2 end */
void prog_mode_place_cursor(AppState *app, size_t index); /* at the character position nearest `index` */
void prog_mode_equals(AppState *app);
void prog_mode_negate(AppState *app);

/* Callbacks of the Programmer function keys. */
void prog_mode_cb_operator(Widget w, XtPointer client_data, XtPointer call_data);  /* "AND", "<<", "MOD", ... */
void prog_mode_cb_paren(Widget w, XtPointer client_data, XtPointer call_data);     /* "(" or ")" */
void prog_mode_cb_base(Widget w, XtPointer client_data, XtPointer call_data);      /* 2, 8, 10 or 16 */
void prog_mode_cb_double_zero(Widget w, XtPointer client_data, XtPointer call_data);
void prog_mode_cb_word(Widget w, XtPointer client_data, XtPointer call_data);      /* next word size */
void prog_mode_cb_sign(Widget w, XtPointer client_data, XtPointer call_data);      /* signed / unsigned */

/* An operator by its word, for the keyboard. */
void prog_mode_operator(AppState *app, const char *word);
void prog_mode_paren(AppState *app, char paren);

/* The value on the display, if there is one: the result, or what the
 * formula typed so far evaluates to. */
bool prog_mode_current_value(AppState *app, uint64_t *out);

/* Put a value on the display as if it were a result. */
void prog_mode_set_value(AppState *app, uint64_t value);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_PROG_MODE_H */
