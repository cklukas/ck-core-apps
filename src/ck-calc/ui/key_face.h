#ifndef CK_CALC_KEY_FACE_H
#define CK_CALC_KEY_FACE_H

#include <Xm/Xm.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Label a keypad button. `label` is its plain text name ("sqrt", "x^2", "*").
 * Where a mathematical face exists for that name and the fonts for it are
 * installed, the button shows the face (a radical, a raised 2, a
 * multiplication sign); otherwise it shows the text. Call it again after
 * the button's colors change. */
void key_face_set(Widget button, const char *label);

/* Load the font named by the XLFD `xlfd` in another size: the largest from
 * `min_pixel` to `max_pixel` that the server really has, never a rescaled
 * bitmap. NULL if there is none. The caller frees it with XFreeFont(). */
XFontStruct *key_face_load_family_size(Display *dpy, const char *xlfd, int max_pixel, int min_pixel);

/* Release the fonts loaded for key faces. */
void key_face_cleanup(void);

#ifdef __cplusplus
}
#endif

#endif /* CK_CALC_KEY_FACE_H */
