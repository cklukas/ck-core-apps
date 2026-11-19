#ifndef CK_CALC_CONSTANTS_MENU_H
#define CK_CALC_CONSTANTS_MENU_H

/* The Constants menu: values stored under a name. Choosing one writes its
 * name into the formula, or puts its value on the display in the modes
 * without formulas. "Store Value As..." stores what the display shows. The
 * table is kept in the user's configuration directory. */

#include <Xm/Xm.h>

#include "../app_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Read the stored constants. */
void constants_menu_load(AppState *app);

/* Create the menu in the menu bar. */
void constants_menu_create(AppState *app, Widget menubar);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_CONSTANTS_MENU_H */
