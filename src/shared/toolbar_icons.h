#ifndef CK_TOOLBAR_ICONS_H
#define CK_TOOLBAR_ICONS_H

#include <X11/Intrinsic.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Attempt to load and apply a DPI-appropriate toolbar icon (<icon_name>.png)
 * to a Motif PushButton / ToggleButton widget or gadget.
 *
 * Lookup order for <size>/<icon_name>.png:
 *   1. $CK_TOOLBAR_ICON_DIR
 *   2. <exe_dir>/../../data/icons/toolbar  (development tree)
 *   3. <exe_dir>/../share/ck-core/icons/toolbar
 *   4. /usr/local/share/ck-core/icons/toolbar
 *   5. /usr/share/ck-core/icons/toolbar
 *   6. /usr/dt/appconfig/icons/C/toolbar
 *
 * Size folders checked: 16x16, 24x24, 32x32, 48x48 (selected by nominal_px
 * and screen DPI scale, with automatic high-quality bilinear scaling if only
 * another variant is present).
 *
 * Alpha channel is composited directly onto the button's XmNbackground and
 * XmNarmColor surfaces so icons blend cleanly on both light and dark CDE
 * palettes. If no icon file exists yet, returns False and keeps the button's
 * existing text label unchanged.
 */
Boolean ck_toolbar_apply_icon(Widget button,
                              const char *icon_name,
                              const char *tooltip_text,
                              int nominal_px);

#ifdef __cplusplus
}
#endif

#endif /* CK_TOOLBAR_ICONS_H */
