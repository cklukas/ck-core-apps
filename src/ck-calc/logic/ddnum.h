#ifndef CK_CALC_DDNUM_H
#define CK_CALC_DDNUM_H

/* Double-double numbers: a value held as the unevaluated sum of two doubles,
 * hi + lo with |lo| <= ulp(hi)/2. That gives about 31 significant decimal
 * digits, so that the calculator can show 25 of them and have every one
 * right, and so that decimal arithmetic comes out as typed: 0.1 + 0.2 shows
 * 0.3 at any digit count the display offers.
 *
 * The full precision holds for magnitudes between about 1E-290 and 1E+290;
 * nearer the limits of a double the low part runs out of range and the
 * precision falls back towards that of one double.
 *
 * Every function is pure and independent of the locale. Operations that
 * have no real result (division by zero, the root of a negative number,
 * overflow) return a NaN, which dd_is_finite() rejects. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    double hi;
    double lo;
} DD;

/* The most significant digits a number can be asked to show. */
#define DD_MAX_DIGITS 25

DD dd_from_double(double value);
DD dd_from_int(int64_t value);
DD dd_from_uint(uint64_t value);
double dd_to_double(DD a);

bool dd_is_finite(DD a);
bool dd_is_zero(DD a);
bool dd_is_negative(DD a);
bool dd_is_integer(DD a);
int dd_compare(DD a, DD b);            /* -1, 0 or 1 */

/* The value as a 64-bit integer, if it is a whole number in range. */
bool dd_to_int64(DD a, int64_t *out);
bool dd_to_uint64(DD a, uint64_t *out);

DD dd_neg(DD a);
DD dd_abs(DD a);
DD dd_add(DD a, DD b);
DD dd_sub(DD a, DD b);
DD dd_sum(DD a, DD b);                 /* a + b as the user means it: operands that cancel
                                          down to their rounding give exactly zero, so that
                                          0.1 + 0.7 - 0.8 is 0 and not 1E-32 */
DD dd_mul(DD a, DD b);
DD dd_div(DD a, DD b);
DD dd_floor(DD a);
DD dd_round(DD a);                     /* to the nearest whole number, halves away from zero */

DD dd_sqrt(DD a);
DD dd_cbrt(DD a);
DD dd_exp(DD a);
DD dd_log(DD a);                       /* natural logarithm */
DD dd_log10(DD a);
DD dd_log2(DD a);
DD dd_pow(DD base, DD exponent);
DD dd_factorial(DD a);                 /* whole numbers 0..170 */

DD dd_sin(DD a);                       /* arguments in radians */
DD dd_cos(DD a);
DD dd_tan(DD a);
DD dd_asin(DD a);
DD dd_acos(DD a);
DD dd_atan(DD a);
DD dd_sinh(DD a);
DD dd_cosh(DD a);
DD dd_tanh(DD a);
DD dd_asinh(DD a);
DD dd_acosh(DD a);
DD dd_atanh(DD a);

DD dd_pi(void);
DD dd_e(void);

/* Read a number written as digits with an optional fraction and an optional
 * exponent after an upper-case E ("1.5E-3"), always with '.' as the decimal
 * point. Returns the number of characters read, 0 if there is no number. */
size_t dd_parse(const char *text, DD *out);

typedef enum {
    DD_NOTATION_GENERAL = 0,   /* `digits` significant digits, trailing zeros dropped,
                                  an exponent only when the number needs one */
    DD_NOTATION_FIXED,         /* `digits` digits after the decimal point */
    DD_NOTATION_SCIENTIFIC,    /* d.ddd E+n with `digits` digits after the point */
    DD_NOTATION_ENGINEERING,   /* as scientific, exponent a multiple of three */
    DD_NOTATION_COUNT
} DDNotation;

/* Write the value in the given notation, rounding the decimal digits half
 * away from zero. `digits` is clamped to 0..DD_MAX_DIGITS (1.. for the
 * general notation). The text uses '.' and an upper-case E, without digit
 * grouping; dd_parse() reads it back. A value too large to write out in
 * fixed notation falls back to scientific. */
void dd_format(DD value, DDNotation notation, int digits, char *out, size_t out_size);

#endif /* CK_CALC_DDNUM_H */
