#ifndef CK_CALC_DISPLAY_CANVAS_H
#define CK_CALC_DISPLAY_CANVAS_H

/* The display: the value, or the formula being typed, drawn in mathematical
 * notation with a caret where typing goes, and above it a line with the
 * indicators and with what led to the value. Text longer than a line
 * scrolls so that the caret, or the end, stays in view. */

#include <Xm/Xm.h>

#include "../app_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create the display in `parent`, in the font of `font_reference` (a label
 * or button). It has two lines: indicators and what led to the value above,
 * the value below. */
Widget display_canvas_create(AppState *app, Widget parent, Widget font_reference);

/* The text, the caret or the notice changed. */
void display_canvas_redraw(AppState *app);

/* Recompute display height when font/theme/DPI changes. */
void display_canvas_sync_metrics(AppState *app);

/* Natural pixel height of the two-line display canvas for the active font. */
Dimension display_canvas_natural_height(AppState *app);

/* Implemented by the application: the user clicked into the text; `index`
 * is the character position nearest to the click. */
void ck_calc_display_clicked(AppState *app, int index);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_DISPLAY_CANVAS_H */
