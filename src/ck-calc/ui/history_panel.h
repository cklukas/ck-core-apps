#ifndef CK_CALC_HISTORY_PANEL_H
#define CK_CALC_HISTORY_PANEL_H

/* The history tape beside the keypad: every calculation completed in this
 * session, newest at the bottom. Clicking a line puts its result back on
 * the display. */

#include <Xm/Xm.h>

#include "../app_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create the panel as a child of the main form, below the menu bar. It is
 * shown or hidden with history_panel_set_visible(). */
void history_panel_create(AppState *app, Widget main_form, Widget menubar);

/* Show or hide the tape; the content area gives it room or takes it back. */
void history_panel_set_visible(AppState *app, bool visible);

/* The width the tape adds to the window while it is shown. */
Dimension history_panel_width(const AppState *app);

/* Record a completed calculation. */
void history_panel_add(AppState *app, const char *expression, const char *result, DD value);

/* Forget every calculation. */
void history_panel_clear(AppState *app);

/* The whole tape to the clipboard, one calculation per line. */
void history_panel_copy(AppState *app);

/* Implemented by the application: put a value on the display, in whatever
 * mode it is in, as if it had been a result there. */
void ck_calc_use_value(AppState *app, DD value);

/* Implemented by the application: the value on the display, or of the
 * formula typed so far; false if there is none. */
bool ck_calc_current_value(AppState *app, DD *out_value);

/* Implemented by the application: write a name into the formula. */
void ck_calc_insert_name(AppState *app, const char *name);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_HISTORY_PANEL_H */
