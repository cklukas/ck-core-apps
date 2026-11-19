#ifndef CK_CALC_CLIPBOARD_H
#define CK_CALC_CLIPBOARD_H

#ifdef __cplusplus
extern "C" {
#endif

#include "app_state.h"

/* Copy the value on the display. */
void ck_calc_clipboard_copy(AppState *app);

/* Put any text on the clipboard. */
void ck_calc_clipboard_copy_text(AppState *app, const char *text);
void ck_calc_clipboard_paste(AppState *app);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_CLIPBOARD_H */
