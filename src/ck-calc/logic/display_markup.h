#ifndef CK_CALC_DISPLAY_MARKUP_H
#define CK_CALC_DISPLAY_MARKUP_H

/* How the text of the display is drawn. The display holds plain text, the
 * same that the evaluator reads: "2*pi^2-sqrt(x)". It is shown in
 * mathematical notation, like the faces of the keys: a multiplication sign,
 * a true minus, the letter pi, a radical sign, and exponents raised instead
 * of a caret. This decides, for every character of the text, what stands
 * for it; drawing is the display's business. */

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    DISPLAY_TEXT = 0,      /* the character itself (`ch`) */
    DISPLAY_HIDDEN,        /* nothing: part of something drawn by another cell */
    DISPLAY_TIMES,
    DISPLAY_DIVIDE,
    DISPLAY_MINUS,
    DISPLAY_PI,
    DISPLAY_RADICAL
} DisplayGlyph;

typedef struct {
    unsigned char glyph;   /* a DisplayGlyph */
    bool          raised;  /* drawn small and raised: part of an exponent */
    char          ch;      /* for DISPLAY_TEXT */
} DisplayCell;

/* Fill cells[0..strlen(text)) for the text. `decimal_char` is the character
 * that stands for the decimal point in it. */
void display_markup(const char *text, char decimal_char, DisplayCell *cells);

#endif /* CK_CALC_DISPLAY_MARKUP_H */
