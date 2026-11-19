#include "ddnum.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* The building blocks are the classic error-free transformations (Dekker,
 * Knuth) and the double-double algorithms built on them (Hida, Li, Bailey).
 * They rely on IEEE double arithmetic being performed as written: this file
 * must not be compiled with -ffast-math or with fused contraction of the
 * expressions below. */
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#endif

static const DD DD_PI      = { 0x1.921fb54442d18p+1,  0x1.1a62633145c07p-53 };
static const DD DD_TWO_PI  = { 0x1.921fb54442d18p+2,  0x1.1a62633145c07p-52 };
static const DD DD_HALF_PI = { 0x1.921fb54442d18p+0,  0x1.1a62633145c07p-54 };
static const DD DD_E       = { 0x1.5bf0a8b145769p+1,  0x1.4d57ee2b1013ap-53 };
static const DD DD_LN2     = { 0x1.62e42fefa39efp-1,  0x1.abc9e3b39803fp-56 };
static const DD DD_LN10    = { 0x1.26bb1bbb55516p+1, -0x1.f48ad494ea3e9p-53 };

static const DD DD_ZERO = { 0.0, 0.0 };
static const DD DD_ONE  = { 1.0, 0.0 };

static DD dd_nan(void)
{
    DD r = { NAN, NAN };
    return r;
}

/* ---- error-free transformations ---------------------------------------- */

static inline DD two_sum(double a, double b)
{
    double s = a + b;
    double bb = s - a;
    DD r = { s, (a - (s - bb)) + (b - bb) };
    return r;
}

/* requires |a| >= |b| */
static inline DD quick_two_sum(double a, double b)
{
    double s = a + b;
    DD r = { s, b - (s - a) };
    return r;
}

static inline DD two_prod(double a, double b)
{
    double p = a * b;
    DD r = { p, fma(a, b, -p) };
    return r;
}

/* ---- conversions and predicates ---------------------------------------- */

DD dd_from_double(double value)
{
    DD r = { value, 0.0 };
    return r;
}

DD dd_from_uint(uint64_t value)
{
    /* A 64-bit integer has more bits than one double: split it. */
    double hi = (double)(value >> 32) * 4294967296.0;
    double lo = (double)(value & 0xffffffffu);
    return two_sum(hi, lo);
}

DD dd_from_int(int64_t value)
{
    if (value < 0) {
        return dd_neg(dd_from_uint((uint64_t)0 - (uint64_t)value));
    }
    return dd_from_uint((uint64_t)value);
}

double dd_to_double(DD a)
{
    return a.hi + a.lo;
}

bool dd_is_finite(DD a)
{
    return isfinite(a.hi) && isfinite(a.lo);
}

bool dd_is_zero(DD a)
{
    return a.hi == 0.0;
}

bool dd_is_negative(DD a)
{
    return a.hi < 0.0;
}

int dd_compare(DD a, DD b)
{
    if (a.hi < b.hi) return -1;
    if (a.hi > b.hi) return 1;
    if (a.lo < b.lo) return -1;
    if (a.lo > b.lo) return 1;
    return 0;
}

DD dd_neg(DD a)
{
    DD r = { -a.hi, -a.lo };
    return r;
}

DD dd_abs(DD a)
{
    return a.hi < 0.0 ? dd_neg(a) : a;
}

/* ---- arithmetic -------------------------------------------------------- */

DD dd_add(DD a, DD b)
{
    DD s = two_sum(a.hi, b.hi);
    DD t = two_sum(a.lo, b.lo);
    s.lo += t.hi;
    s = quick_two_sum(s.hi, s.lo);
    s.lo += t.lo;
    return quick_two_sum(s.hi, s.lo);
}

DD dd_sub(DD a, DD b)
{
    return dd_add(a, dd_neg(b));
}

DD dd_sum(DD a, DD b)
{
    DD s = dd_add(a, b);
    double larger = fabs(a.hi) > fabs(b.hi) ? fabs(a.hi) : fabs(b.hi);
    /* 2^-98: what is left after the operands cancelled to the last few
     * bits they hold is rounding, not a difference */
    if (fabs(s.hi) <= larger * 0x1p-98) return DD_ZERO;
    return s;
}

DD dd_mul(DD a, DD b)
{
    DD p = two_prod(a.hi, b.hi);
    p.lo += a.hi * b.lo + a.lo * b.hi;
    return quick_two_sum(p.hi, p.lo);
}

static DD dd_mul_d(DD a, double b)
{
    DD p = two_prod(a.hi, b);
    p.lo += a.lo * b;
    return quick_two_sum(p.hi, p.lo);
}

/* Division by a double. Dividing hi and lo each by d would lose the
 * rounding error of hi / d; only a power of two may be divided out that way. */
static DD dd_div_d(DD a, double d);

static DD dd_sqr(DD a)
{
    DD p = two_prod(a.hi, a.hi);
    p.lo += 2.0 * a.hi * a.lo;
    return quick_two_sum(p.hi, p.lo);
}

DD dd_div(DD a, DD b)
{
    if (b.hi == 0.0) return dd_nan();
    double q1 = a.hi / b.hi;
    DD r = dd_sub(a, dd_mul_d(b, q1));
    double q2 = r.hi / b.hi;
    r = dd_sub(r, dd_mul_d(b, q2));
    double q3 = r.hi / b.hi;
    DD q = quick_two_sum(q1, q2);
    return dd_add(q, dd_from_double(q3));
}

static DD dd_div_d(DD a, double d)
{
    return dd_div(a, dd_from_double(d));
}

DD dd_floor(DD a)
{
    double hi = floor(a.hi);
    if (hi != a.hi) return dd_from_double(hi);
    /* hi is already whole: the fraction, if any, is in lo */
    return quick_two_sum(hi, floor(a.lo));
}

DD dd_round(DD a)
{
    DD half = { 0.5, 0.0 };
    if (a.hi < 0.0) return dd_neg(dd_floor(dd_add(dd_neg(a), half)));
    return dd_floor(dd_add(a, half));
}

bool dd_is_integer(DD a)
{
    return dd_is_finite(a) && dd_compare(dd_floor(a), a) == 0;
}

bool dd_to_uint64(DD a, uint64_t *out)
{
    if (!out || !dd_is_integer(a) || a.hi < 0.0) return false;
    if (a.hi > 18446744073709551616.0) return false;
    if (a.hi == 18446744073709551616.0 && a.lo >= 0.0) return false;
    /* take the upper part first so that neither conversion overflows */
    double top = floor(a.hi / 4294967296.0);
    DD rest = dd_sub(a, dd_from_double(top * 4294967296.0));
    double low = rest.hi + rest.lo;
    if (low < 0.0) {
        top -= 1.0;
        low += 4294967296.0;
    }
    if (top < 0.0 || top >= 4294967296.0 || low < 0.0 || low >= 4294967296.0) return false;
    *out = ((uint64_t)top << 32) | (uint64_t)low;
    return true;
}

bool dd_to_int64(DD a, int64_t *out)
{
    if (!out) return false;
    uint64_t magnitude = 0;
    if (!dd_to_uint64(dd_abs(a), &magnitude)) return false;
    if (a.hi < 0.0) {
        if (magnitude > (uint64_t)1 << 63) return false;
        *out = (int64_t)((uint64_t)0 - magnitude);
        return true;
    }
    if (magnitude > (uint64_t)INT64_MAX) return false;
    *out = (int64_t)magnitude;
    return true;
}

/* ---- powers, roots, exponential, logarithm ----------------------------- */

DD dd_sqrt(DD a)
{
    if (a.hi < 0.0) return dd_nan();
    if (a.hi == 0.0) return DD_ZERO;
    if (!dd_is_finite(a)) return dd_nan();
    /* One Newton step on the double result (Karp and Markstein). */
    double x = 1.0 / sqrt(a.hi);
    double ax = a.hi * x;
    DD err = dd_sub(a, dd_sqr(dd_from_double(ax)));
    return dd_add(dd_from_double(ax), dd_from_double(err.hi * (x * 0.5)));
}

/* base^n for a whole n by repeated squaring */
static DD dd_powi(DD base, int64_t n)
{
    bool invert = n < 0;
    uint64_t k = invert ? (uint64_t)0 - (uint64_t)n : (uint64_t)n;
    DD result = DD_ONE;
    DD square = base;
    while (k) {
        if (k & 1) result = dd_mul(result, square);
        k >>= 1;
        if (k) square = dd_sqr(square);
    }
    return invert ? dd_div(DD_ONE, result) : result;
}

DD dd_exp(DD a)
{
    if (!dd_is_finite(a)) return dd_nan();
    if (a.hi > 709.79) return dd_nan();          /* overflows a double */
    if (a.hi < -745.2) return DD_ZERO;
    if (a.hi == 0.0) return DD_ONE;

    /* exp(a) = 2^m * exp(r)^512 with |r| <= ln2/1024, so that the series
     * for exp(r) - 1 converges in a few terms. */
    const double k = 512.0;
    double m = floor(a.hi / DD_LN2.hi + 0.5);
    DD r = dd_sub(a, dd_mul_d(DD_LN2, m));
    r.hi /= k;
    r.lo /= k;

    DD sum = r;                 /* exp(r) - 1 = r + r^2/2! + r^3/3! + ... */
    DD term = r;
    for (int i = 2; i <= 12; ++i) {
        term = dd_mul(term, r);
        term = dd_div_d(term, (double)i);
        sum = dd_add(sum, term);
        if (fabs(term.hi) < 1e-40) break;
    }
    /* (1 + s)^2 - 1 = 2s + s^2, nine times: undo the division by 512 */
    for (int i = 0; i < 9; ++i) {
        sum = dd_add(dd_mul_d(sum, 2.0), dd_sqr(sum));
    }
    sum = dd_add(sum, DD_ONE);
    DD result = { ldexp(sum.hi, (int)m), ldexp(sum.lo, (int)m) };
    return dd_is_finite(result) ? result : dd_nan();
}

DD dd_log(DD a)
{
    if (a.hi <= 0.0 || !dd_is_finite(a)) return dd_nan();
    if (a.hi == 1.0 && a.lo == 0.0) return DD_ZERO;
    /* Newton's iteration on exp(x) = a, started from the double logarithm.
     * Each step doubles the correct digits; the second one settles the last. */
    DD x = dd_from_double(log(a.hi));
    for (int i = 0; i < 2; ++i) {
        x = dd_sub(dd_add(x, dd_mul(a, dd_exp(dd_neg(x)))), DD_ONE);
    }
    return x;
}

/* The logarithm to a base b, exact where a is a whole power of b. */
static DD log_base(DD a, DD ln_base, double base)
{
    DD x = dd_div(dd_log(a), ln_base);
    if (!dd_is_finite(x)) return x;
    DD nearest = dd_round(x);
    if (fabs(x.hi - nearest.hi) < 1e-25 * (fabs(x.hi) > 1.0 ? fabs(x.hi) : 1.0) &&
        fabs(nearest.hi) < 400.0) {
        DD power = dd_powi(dd_from_double(base), (int64_t)nearest.hi);
        if (dd_compare(power, a) == 0) return nearest;
    }
    return x;
}

DD dd_log10(DD a)
{
    return log_base(a, DD_LN10, 10.0);
}

DD dd_log2(DD a)
{
    return log_base(a, DD_LN2, 2.0);
}

DD dd_pow(DD base, DD exponent)
{
    if (!dd_is_finite(base) || !dd_is_finite(exponent)) return dd_nan();
    if (dd_is_integer(exponent) && fabs(exponent.hi) < 2147483648.0) {
        if (base.hi == 0.0 && exponent.hi < 0.0) return dd_nan();
        DD r = dd_powi(base, (int64_t)exponent.hi);
        return dd_is_finite(r) ? r : dd_nan();
    }
    if (base.hi == 0.0) return exponent.hi > 0.0 ? DD_ZERO : dd_nan();
    if (base.hi < 0.0) return dd_nan();
    return dd_exp(dd_mul(exponent, dd_log(base)));
}

DD dd_cbrt(DD a)
{
    if (!dd_is_finite(a)) return dd_nan();
    if (a.hi == 0.0) return DD_ZERO;
    /* Newton on x^3 = |a| from the double cube root: x - (x^3 - a) / (3 x^2) */
    DD m = dd_abs(a);
    DD x = dd_from_double(cbrt(m.hi));
    for (int i = 0; i < 2; ++i) {
        DD x2 = dd_sqr(x);
        DD delta = dd_div(dd_sub(dd_mul(x2, x), m), dd_mul_d(x2, 3.0));
        x = dd_sub(x, delta);
    }
    return a.hi < 0.0 ? dd_neg(x) : x;
}

DD dd_factorial(DD a)
{
    if (!dd_is_integer(a) || a.hi < 0.0 || a.hi > 170.0) return dd_nan();
    DD result = DD_ONE;
    for (int i = 2; i <= (int)a.hi; ++i) {
        result = dd_mul_d(result, (double)i);
    }
    return result;
}

/* ---- trigonometry ------------------------------------------------------ */

/* sin and cos of |t| <= pi/4 by their Taylor series */
static void sincos_taylor(DD t, DD *sin_out, DD *cos_out)
{
    DD t2 = dd_sqr(t);
    DD s = t, c = DD_ONE;
    DD term = t;                         /* t^(2i+1) / (2i+1)! */
    for (int i = 1; i <= 20; ++i) {
        term = dd_mul(term, t2);
        double d = (double)((2 * i) * (2 * i + 1));
        term = dd_div_d(term, -d);
        s = dd_add(s, term);
        if (fabs(term.hi) < 1e-40 * fabs(s.hi)) break;
    }
    term = DD_ONE;                       /* t^(2i) / (2i)! */
    for (int i = 1; i <= 20; ++i) {
        term = dd_mul(term, t2);
        double d = (double)((2 * i - 1) * (2 * i));
        term = dd_div_d(term, -d);
        c = dd_add(c, term);
        if (fabs(term.hi) < 1e-40) break;
    }
    *sin_out = s;
    *cos_out = c;
}

static bool sincos(DD a, DD *sin_out, DD *cos_out)
{
    if (!dd_is_finite(a) || fabs(a.hi) > 1e15) return false;
    /* remove whole turns, then quarter turns */
    DD turns = dd_round(dd_div(a, DD_TWO_PI));
    DD r = dd_sub(a, dd_mul(DD_TWO_PI, turns));
    double q = floor(r.hi / DD_HALF_PI.hi + 0.5);
    DD t = dd_sub(r, dd_mul_d(DD_HALF_PI, q));
    DD s, c;
    sincos_taylor(t, &s, &c);
    int quadrant = ((int)q % 4 + 4) % 4;
    switch (quadrant) {
        case 0:  *sin_out = s;          *cos_out = c;          break;
        case 1:  *sin_out = c;          *cos_out = dd_neg(s);  break;
        case 2:  *sin_out = dd_neg(s);  *cos_out = dd_neg(c);  break;
        default: *sin_out = dd_neg(c);  *cos_out = s;          break;
    }
    return true;
}

DD dd_sin(DD a)
{
    DD s, c;
    return sincos(a, &s, &c) ? s : dd_nan();
}

DD dd_cos(DD a)
{
    DD s, c;
    return sincos(a, &s, &c) ? c : dd_nan();
}

DD dd_tan(DD a)
{
    DD s, c;
    if (!sincos(a, &s, &c)) return dd_nan();
    return dd_div(s, c);
}

/* The angle of the point (x, y), by one Newton step on the double result. */
static DD dd_atan2(DD y, DD x)
{
    if (x.hi == 0.0 && y.hi == 0.0) return DD_ZERO;
    DD r = dd_sqrt(dd_add(dd_sqr(x), dd_sqr(y)));
    DD xx = dd_div(x, r);
    DD yy = dd_div(y, r);
    DD z = dd_from_double(atan2(y.hi, x.hi));
    DD s, c;
    for (int i = 0; i < 2; ++i) {
        if (!sincos(z, &s, &c)) return dd_nan();
        if (fabs(xx.hi) > fabs(yy.hi)) {
            z = dd_add(z, dd_div(dd_sub(yy, s), c));
        } else {
            z = dd_sub(z, dd_div(dd_sub(xx, c), s));
        }
    }
    return z;
}

DD dd_atan(DD a)
{
    if (!dd_is_finite(a)) return dd_nan();
    return dd_atan2(a, DD_ONE);
}

DD dd_asin(DD a)
{
    DD m = dd_abs(a);
    if (!dd_is_finite(a) || dd_compare(m, DD_ONE) > 0) return dd_nan();
    if (dd_compare(m, DD_ONE) == 0) return a.hi < 0.0 ? dd_neg(DD_HALF_PI) : DD_HALF_PI;
    return dd_atan2(a, dd_sqrt(dd_sub(DD_ONE, dd_sqr(a))));
}

DD dd_acos(DD a)
{
    DD m = dd_abs(a);
    if (!dd_is_finite(a) || dd_compare(m, DD_ONE) > 0) return dd_nan();
    if (dd_compare(m, DD_ONE) == 0) return a.hi < 0.0 ? DD_PI : DD_ZERO;
    return dd_atan2(dd_sqrt(dd_sub(DD_ONE, dd_sqr(a))), a);
}

/* ---- hyperbolic functions ---------------------------------------------- */

/* sum of a^(2i+1) * c(i) for small |a|, with c(0) = 1 and
 * c(i) = c(i-1) * numerator(i) / denominator(i), both whole numbers */
static DD odd_series(DD a, void (*ratio)(int, double *, double *))
{
    DD a2 = dd_sqr(a);
    DD sum = a, power = a;
    DD coeff = DD_ONE;
    for (int i = 1; i <= 60; ++i) {
        double numerator = 1.0, denominator = 1.0;
        ratio(i, &numerator, &denominator);
        power = dd_mul(power, a2);
        coeff = dd_div_d(dd_mul_d(coeff, numerator), denominator);
        DD term = dd_mul(power, coeff);
        sum = dd_add(sum, term);
        if (fabs(term.hi) < 1e-40 * fabs(sum.hi)) break;
    }
    return sum;
}

DD dd_sinh(DD a)
{
    if (!dd_is_finite(a)) return dd_nan();
    if (fabs(a.hi) < 0.05) {
        /* a + a^3/3! + a^5/5! + ...: the difference of exponentials would cancel */
        DD a2 = dd_sqr(a);
        DD sum = a, term = a;
        for (int i = 1; i <= 20; ++i) {
            term = dd_mul(term, a2);
            double d = (double)((2 * i) * (2 * i + 1));
            term = dd_div_d(term, d);
            sum = dd_add(sum, term);
            if (fabs(term.hi) < 1e-40 * fabs(sum.hi)) break;
        }
        return sum;
    }
    DD e = dd_exp(a);
    return dd_mul_d(dd_sub(e, dd_div(DD_ONE, e)), 0.5);
}

DD dd_cosh(DD a)
{
    if (!dd_is_finite(a)) return dd_nan();
    DD e = dd_exp(dd_abs(a));
    return dd_mul_d(dd_add(e, dd_div(DD_ONE, e)), 0.5);
}

DD dd_tanh(DD a)
{
    if (!dd_is_finite(a)) return dd_nan();
    if (fabs(a.hi) > 40.0) return a.hi < 0.0 ? dd_neg(DD_ONE) : DD_ONE;
    return dd_div(dd_sinh(a), dd_cosh(a));
}

static void asinh_ratio(int i, double *numerator, double *denominator)
{
    /* asinh x = x - x^3/6 + 3x^5/40 - ...: c(i) = -c(i-1) (2i-1)^2 / ((2i)(2i+1)) */
    double odd = (double)(2 * i - 1);
    *numerator = -(odd * odd);
    *denominator = (double)(2 * i) * (double)(2 * i + 1);
}

static void atanh_ratio(int i, double *numerator, double *denominator)
{
    /* atanh x = x + x^3/3 + x^5/5 + ...: c(i) = c(i-1) (2i-1) / (2i+1) */
    *numerator = (double)(2 * i - 1);
    *denominator = (double)(2 * i + 1);
}

DD dd_asinh(DD a)
{
    if (!dd_is_finite(a)) return dd_nan();
    if (fabs(a.hi) < 0.01) return odd_series(a, asinh_ratio);
    DD m = dd_abs(a);
    DD r = dd_log(dd_add(m, dd_sqrt(dd_add(dd_sqr(m), DD_ONE))));
    return a.hi < 0.0 ? dd_neg(r) : r;
}

DD dd_acosh(DD a)
{
    if (!dd_is_finite(a) || dd_compare(a, DD_ONE) < 0) return dd_nan();
    return dd_log(dd_add(a, dd_sqrt(dd_sub(dd_sqr(a), DD_ONE))));
}

DD dd_atanh(DD a)
{
    if (!dd_is_finite(a) || dd_compare(dd_abs(a), DD_ONE) >= 0) return dd_nan();
    if (fabs(a.hi) < 0.01) return odd_series(a, atanh_ratio);
    return dd_mul_d(dd_log(dd_div(dd_add(DD_ONE, a), dd_sub(DD_ONE, a))), 0.5);
}

DD dd_pi(void)
{
    return DD_PI;
}

DD dd_e(void)
{
    return DD_E;
}

/* ---- decimal text ------------------------------------------------------ */

static DD pow10_dd(int n)
{
    DD ten = { 10.0, 0.0 };
    return dd_powi(ten, n);
}

size_t dd_parse(const char *text, DD *out)
{
    if (!text || !out) return 0;
    const char *p = text;
    DD value = DD_ZERO;
    int digits = 0;             /* significant digits taken into `value` */
    int scale = 0;              /* power of ten still to apply */
    bool any = false;
    bool seen_nonzero = false;

    while (*p >= '0' && *p <= '9') {
        any = true;
        if (*p != '0') seen_nonzero = true;
        if (seen_nonzero) {
            if (digits < 40) {
                value = dd_add(dd_mul_d(value, 10.0), dd_from_double((double)(*p - '0')));
                digits++;
            } else {
                scale++;        /* beyond the precision held: only the magnitude counts */
            }
        }
        p++;
    }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') {
            any = true;
            if (*p != '0') seen_nonzero = true;
            if (seen_nonzero && digits < 40) {
                value = dd_add(dd_mul_d(value, 10.0), dd_from_double((double)(*p - '0')));
                digits++;
                scale--;
            } else if (!seen_nonzero) {
                scale--;
            }
            p++;
        }
    }
    if (!any) return 0;
    if (*p == 'E') {
        const char *q = p + 1;
        bool negative = false;
        if (*q == '+' || *q == '-') {
            negative = (*q == '-');
            q++;
        }
        if (*q >= '0' && *q <= '9') {
            int exponent = 0;
            while (*q >= '0' && *q <= '9') {
                if (exponent < 100000) exponent = exponent * 10 + (*q - '0');
                q++;
            }
            scale += negative ? -exponent : exponent;
            p = q;
        }
    }
    if (!dd_is_zero(value)) {
        if (scale > 400) {
            value = dd_nan();
        } else if (scale < -400) {
            value = DD_ZERO;
        } else {
            /* in steps, so that the power of ten itself stays in range */
            while (scale > 0) {
                int step = scale > 250 ? 250 : scale;
                value = dd_mul(value, pow10_dd(step));
                scale -= step;
            }
            while (scale < 0) {
                int step = -scale > 250 ? 250 : -scale;
                value = dd_div(value, pow10_dd(step));
                scale += step;
            }
            if (!dd_is_finite(value)) value = dd_nan();
        }
    }
    *out = value;
    return (size_t)(p - text);
}

/* The decimal digits of a positive value: `count` digits into `digits`
 * (not terminated) and the exponent of the first one, so that the value is
 * d.ddd... * 10^exponent. The digits are those of the value rounded half
 * away from zero. */
#define DD_RAW_DIGITS 33
#define DD_SAFE_DIGITS 29

static void decimal_digits(DD value, int count, char *digits, int *exponent)
{
    int e = (int)floor(log10(fabs(value.hi)));
    DD r = (e >= 0) ? dd_div(value, pow10_dd(e)) : dd_mul(value, pow10_dd(-e));
    /* the estimate of e can be one off at either end */
    DD ten = { 10.0, 0.0 };
    if (dd_compare(r, ten) >= 0) {
        r = dd_div(r, ten);
        e++;
    } else if (dd_compare(r, DD_ONE) < 0) {
        r = dd_mul_d(r, 10.0);
        e--;
    }

    /* More digits than the number holds, so that the noise in the last ones
     * can be rounded away before the digits asked for are rounded. */
    int raw[DD_RAW_DIGITS + 1];
    for (int i = 0; i < DD_RAW_DIGITS; ++i) {
        DD whole = dd_floor(r);
        int d = (int)whole.hi;
        if (d < 0) d = 0;
        if (d > 9) d = 9;
        raw[i] = d;
        r = dd_mul_d(dd_sub(r, dd_from_double((double)d)), 10.0);
    }

    /* round half up at `keep` digits, in place; returns true if it carried out of the top */
    int length = DD_RAW_DIGITS;
    for (int pass = 0; pass < 2; ++pass) {
        int keep = (pass == 0) ? DD_SAFE_DIGITS : count;
        if (keep >= length) continue;
        bool up = raw[keep] >= 5;
        length = keep;
        for (int i = keep - 1; up && i >= 0; --i) {
            if (raw[i] == 9) {
                raw[i] = 0;
            } else {
                raw[i]++;
                up = false;
            }
        }
        if (up) {                         /* 9.99... became 10.0... */
            memmove(raw + 1, raw, sizeof(int) * (size_t)(length - 1));
            raw[0] = 1;
            e++;
        }
    }
    for (int i = 0; i < count; ++i) {
        digits[i] = (char)('0' + (i < length ? raw[i] : 0));
    }
    *exponent = e;
}

static size_t put(char *out, size_t out_size, size_t pos, char c)
{
    if (pos + 1 < out_size) out[pos] = c;
    return pos + 1;
}

static size_t put_exponent(char *out, size_t out_size, size_t pos, int exponent)
{
    char buf[16];
    snprintf(buf, sizeof(buf), "E%+d", exponent);
    for (const char *p = buf; *p; ++p) pos = put(out, out_size, pos, *p);
    return pos;
}

/* mantissa digits[0..count) with the decimal point after `lead` digits */
static size_t put_mantissa(char *out, size_t out_size, size_t pos,
                           const char *digits, int count, int lead, bool trim)
{
    int last = count;
    if (trim) {
        while (last > lead && digits[last - 1] == '0') last--;
    }
    for (int i = 0; i < lead; ++i) pos = put(out, out_size, pos, i < count ? digits[i] : '0');
    if (last > lead) {
        pos = put(out, out_size, pos, '.');
        for (int i = lead; i < last; ++i) pos = put(out, out_size, pos, digits[i]);
    }
    return pos;
}

void dd_format(DD value, DDNotation notation, int digits, char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    if (!dd_is_finite(value)) {
        snprintf(out, out_size, "Error");
        return;
    }
    if (digits > DD_MAX_DIGITS) digits = DD_MAX_DIGITS;
    if (digits < 0) digits = 0;
    if (notation == DD_NOTATION_GENERAL && digits < 1) digits = 1;

    size_t pos = 0;
    char d[DD_RAW_DIGITS + 8];
    int e = 0;
    bool negative = value.hi < 0.0;
    DD m = dd_abs(value);

    if (dd_is_zero(m)) {
        pos = put(out, out_size, pos, '0');
        if (notation != DD_NOTATION_GENERAL && digits > 0) {
            pos = put(out, out_size, pos, '.');
            for (int i = 0; i < digits; ++i) pos = put(out, out_size, pos, '0');
        }
        if (notation == DD_NOTATION_SCIENTIFIC || notation == DD_NOTATION_ENGINEERING) {
            pos = put_exponent(out, out_size, pos, 0);
        }
        out[pos < out_size ? pos : out_size - 1] = '\0';
        return;
    }

    if (notation == DD_NOTATION_FIXED) {
        /* The digits needed are those before the point plus `digits` after
         * it. First the true size of the number, then that many digits. */
        int size = 0;
        decimal_digits(m, DD_SAFE_DIGITS - 1, d, &size);
        int count = size + 1 + digits;
        if (count > DD_SAFE_DIGITS - 1) {
            notation = DD_NOTATION_SCIENTIFIC;   /* too long to write out */
        } else if (count <= 0) {
            /* below the last place shown: it rounds to nothing or to one unit there */
            bool one = dd_round(dd_mul(m, pow10_dd(digits))).hi >= 1.0;
            if (negative && one) pos = put(out, out_size, pos, '-');
            if (digits == 0) {
                pos = put(out, out_size, pos, one ? '1' : '0');
            } else {
                pos = put(out, out_size, pos, '0');
                pos = put(out, out_size, pos, '.');
                for (int i = 0; i < digits - 1; ++i) pos = put(out, out_size, pos, '0');
                pos = put(out, out_size, pos, one ? '1' : '0');
            }
            out[pos < out_size ? pos : out_size - 1] = '\0';
            return;
        } else {
            decimal_digits(m, count, d, &e);
            if (e > size) {
                d[count++] = '0';        /* rounding carried: 9.995 became 10.00 */
            }
            if (negative) pos = put(out, out_size, pos, '-');
            if (e < 0) {
                pos = put(out, out_size, pos, '0');
                pos = put(out, out_size, pos, '.');
                for (int i = 0; i < -e - 1; ++i) pos = put(out, out_size, pos, '0');
                for (int i = 0; i < count; ++i) pos = put(out, out_size, pos, d[i]);
            } else {
                pos = put_mantissa(out, out_size, pos, d, count, e + 1, false);
            }
            out[pos < out_size ? pos : out_size - 1] = '\0';
            return;
        }
    }

    if (notation == DD_NOTATION_GENERAL) {
        decimal_digits(m, digits, d, &e);
        if (negative) pos = put(out, out_size, pos, '-');
        if (e >= digits || e < -7) {
            /* too large or too small to write out: mantissa and exponent */
            pos = put_mantissa(out, out_size, pos, d, digits, 1, true);
            pos = put_exponent(out, out_size, pos, e);
        } else if (e < 0) {
            int last = digits;
            while (last > 1 && d[last - 1] == '0') last--;
            pos = put(out, out_size, pos, '0');
            pos = put(out, out_size, pos, '.');
            for (int i = 0; i < -e - 1; ++i) pos = put(out, out_size, pos, '0');
            for (int i = 0; i < last; ++i) pos = put(out, out_size, pos, d[i]);
        } else {
            pos = put_mantissa(out, out_size, pos, d, digits, e + 1, true);
        }
        out[pos < out_size ? pos : out_size - 1] = '\0';
        return;
    }

    /* scientific and engineering */
    int count = digits + 1;
    decimal_digits(m, count, d, &e);
    int lead = 1;
    if (notation == DD_NOTATION_ENGINEERING) {
        int shift = ((e % 3) + 3) % 3;
        lead = 1 + shift;
        count = digits + lead;
        decimal_digits(m, count, d, &e);
        shift = ((e % 3) + 3) % 3;
        if (1 + shift != lead) {            /* rounding carried into the next group */
            lead = 1 + shift;
            count = digits + lead;
            decimal_digits(m, count, d, &e);
        }
        e -= shift;
    }
    if (negative) pos = put(out, out_size, pos, '-');
    pos = put_mantissa(out, out_size, pos, d, count, lead, false);
    pos = put_exponent(out, out_size, pos, e);
    out[pos < out_size ? pos : out_size - 1] = '\0';
}
