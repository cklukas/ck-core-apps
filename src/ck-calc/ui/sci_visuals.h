#ifndef CK_CALC_SCI_VISUALS_H
#define CK_CALC_SCI_VISUALS_H

#include <Xm/Xm.h>
#include <X11/keysym.h>

#include "../app_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Note a function key by its plain label ("sin", "log10"). */
void sci_visuals_register_button(AppState *app, const char *label, Widget button);

/* The keypad is being rebuilt: drop every key noted, and a latched 2nd. */
void sci_visuals_forget_buttons(AppState *app);
void sci_visuals_update(AppState *app);
/* Let go of a latched 2nd key, after the one function it applied to. */
void sci_visuals_release_second(AppState *app);
void sci_visuals_toggle_button(Widget w, XtPointer client_data, XtPointer call_data);
void sci_visuals_arm_button(Widget w, XtPointer client_data, XtPointer call_data);
void sci_visuals_second_button_event(Widget w, XtPointer client_data, XEvent *event, Boolean *cont);
Boolean sci_visuals_is_second_active(const AppState *app);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_SCI_VISUALS_H */
