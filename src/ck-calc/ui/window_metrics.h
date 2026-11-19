#ifndef CK_CALC_WINDOW_METRICS_H
#define CK_CALC_WINDOW_METRICS_H

#include <Xm/Xm.h>

#include <stdbool.h>

#include "../app_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Give the window its normal, resizable decorations. */
void ck_calc_window_setup(AppState *app);

/* Size the window for the current mode and panels: its natural size is also
 * its smallest. With keep_larger a window the user has enlarged stays so;
 * without it the window returns to the natural size, as after a mode change. */
void ck_calc_window_fit(AppState *app, bool keep_larger);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_WINDOW_METRICS_H */
