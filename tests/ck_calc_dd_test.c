/*
 * ck_calc_dd_test.c - Unit tests for the double-double numbers of ck-calc:
 *                     arithmetic, functions, and decimal text in and out.
 *
 * The reference values in ck_calc_dd_vectors.inc were computed with an
 * independent arbitrary-precision library to 40 digits.
 */

#include "../src/ck-calc/logic/ddnum.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static DD num(const char *text)
{
    DD v = { 0.0, 0.0 };
    bool negative = (*text == '-');
    if (negative) text++;
    size_t used = dd_parse(text, &v);
    if (used != strlen(text)) {
        fprintf(stderr, "cannot parse \"%s\"\n", text);
        failures++;
    }
    return negative ? dd_neg(v) : v;
}

static void expect_text(DD value, DDNotation notation, int digits, const char *want, int line)
{
    char got[96];
    dd_format(value, notation, digits, got, sizeof(got));
    if (strcmp(got, want) != 0) {
        fprintf(stderr, "%s:%d: got \"%s\", expected \"%s\"\n", __FILE__, line, got, want);
        failures++;
    }
}

#define TEXT(value, notation, digits, want) expect_text(value, notation, digits, want, __LINE__)
#define GENERAL(value, digits, want)        expect_text(value, DD_NOTATION_GENERAL, digits, want, __LINE__)

typedef struct {
    const char *fn;
    const char *a;
    const char *b;
    const char *want;
} Vector;

static const Vector vectors[] = {
#include "ck_calc_dd_vectors.inc"
};

static DD apply(const Vector *v)
{
    DD a = num(v->a);
    DD b = v->b[0] ? num(v->b) : dd_from_double(0.0);
    const char *f = v->fn;
    if (!strcmp(f, "add")) return dd_add(a, b);
    if (!strcmp(f, "sub")) return dd_sub(a, b);
    if (!strcmp(f, "mul")) return dd_mul(a, b);
    if (!strcmp(f, "div")) return dd_div(a, b);
    if (!strcmp(f, "pow")) return dd_pow(a, b);
    if (!strcmp(f, "fact")) return dd_factorial(a);
    if (!strcmp(f, "sqrt")) return dd_sqrt(a);
    if (!strcmp(f, "cbrt")) return dd_cbrt(a);
    if (!strcmp(f, "exp")) return dd_exp(a);
    if (!strcmp(f, "log")) return dd_log(a);
    if (!strcmp(f, "log10")) return dd_log10(a);
    if (!strcmp(f, "log2")) return dd_log2(a);
    if (!strcmp(f, "sin")) return dd_sin(a);
    if (!strcmp(f, "cos")) return dd_cos(a);
    if (!strcmp(f, "tan")) return dd_tan(a);
    if (!strcmp(f, "asin")) return dd_asin(a);
    if (!strcmp(f, "acos")) return dd_acos(a);
    if (!strcmp(f, "atan")) return dd_atan(a);
    if (!strcmp(f, "sinh")) return dd_sinh(a);
    if (!strcmp(f, "cosh")) return dd_cosh(a);
    if (!strcmp(f, "tanh")) return dd_tanh(a);
    if (!strcmp(f, "asinh")) return dd_asinh(a);
    if (!strcmp(f, "acosh")) return dd_acosh(a);
    if (!strcmp(f, "atanh")) return dd_atanh(a);
    fprintf(stderr, "unknown function %s\n", f);
    failures++;
    return a;
}

/* Every digit the display can show must be right: the result and the
 * reference, each rounded to DD_MAX_DIGITS significant digits, are the same
 * text. Where the reference lies within rounding noise of a tie at that
 * digit, one unit in the last place is accepted. */
static void test_reference_vectors(void)
{
    int exact = 0, total = 0;
    for (size_t i = 0; i < sizeof(vectors) / sizeof(vectors[0]); ++i) {
        const Vector *v = &vectors[i];
        DD got = apply(v);
        DD want = num(v->want);
        char got_text[96], want_text[96];
        dd_format(got, DD_NOTATION_SCIENTIFIC, DD_MAX_DIGITS - 1, got_text, sizeof(got_text));
        dd_format(want, DD_NOTATION_SCIENTIFIC, DD_MAX_DIGITS - 1, want_text, sizeof(want_text));
        total++;
        if (strcmp(got_text, want_text) == 0) {
            exact++;
            continue;
        }
        DD diff = dd_abs(dd_sub(got, want));
        double relative = diff.hi / fabs(want.hi);
        if (!(relative < 2e-28)) {
            fprintf(stderr, "%s(%s%s%s): got %s, expected %s (relative error %.3g)\n",
                    v->fn, v->a, v->b[0] ? ", " : "", v->b, got_text, want_text, relative);
            failures++;
        }
    }
    printf("ck_calc_dd_test: %d of %d reference values agree in all %d digits\n",
           exact, total, DD_MAX_DIGITS);
    CHECK(exact * 100 >= total * 97);
}

static void test_decimal_arithmetic(void)
{
    /* What a decimal calculator must show, at every digit count. */
    for (int digits = 1; digits <= DD_MAX_DIGITS; ++digits) {
        GENERAL(dd_add(num("0.1"), num("0.2")), digits, "0.3");
        GENERAL(dd_sub(num("0.3"), num("0.1")), digits, "0.2");
        GENERAL(dd_mul(num("1.1"), num("1.1")), digits >= 3 ? digits : 3, "1.21");
        GENERAL(dd_div(num("1"), num("8")), digits >= 3 ? digits : 3, "0.125");
        GENERAL(dd_sum(dd_sum(num("0.1"), num("0.7")), dd_neg(num("0.8"))), digits, "0");
        GENERAL(dd_sum(dd_mul(num("3"), dd_div(num("1"), num("3"))), dd_neg(num("1"))), digits, "0");
    }
    GENERAL(dd_mul(num("3"), dd_div(num("1"), num("3"))), 25, "1");
    GENERAL(dd_mul(dd_sqrt(num("2")), dd_sqrt(num("2"))), 25, "2");
    GENERAL(dd_add(num("1E25"), num("0.5")), 25, "1E+25");
    GENERAL(dd_add(num("12345678901234567890"), num("0.12345")), 25, "12345678901234567890.12345");
    GENERAL(dd_div(num("1"), num("3")), 25, "0.3333333333333333333333333");
    GENERAL(dd_div(num("2"), num("3")), 25, "0.6666666666666666666666667");
    GENERAL(dd_div(num("2"), num("3")), 5, "0.66667");
    GENERAL(dd_pi(), 25, "3.141592653589793238462643");
    GENERAL(dd_e(), 25, "2.718281828459045235360287");
}

static void test_exact_functions(void)
{
    GENERAL(dd_sqrt(num("16")), 25, "4");
    GENERAL(dd_sqrt(num("2.25")), 25, "1.5");
    GENERAL(dd_cbrt(num("27")), 25, "3");
    GENERAL(dd_cbrt(num("-0.008")), 25, "-0.2");
    GENERAL(dd_log10(num("1000")), 25, "3");
    GENERAL(dd_log10(num("0.001")), 25, "-3");
    GENERAL(dd_log2(num("1024")), 25, "10");
    GENERAL(dd_log(dd_e()), 25, "1");
    GENERAL(dd_exp(num("0")), 25, "1");
    GENERAL(dd_pow(num("2"), num("100")), 31 > DD_MAX_DIGITS ? DD_MAX_DIGITS : 31, "1.267650600228229401496703E+30");
    GENERAL(dd_pow(num("2"), num("64")), 25, "18446744073709551616");
    GENERAL(dd_pow(num("10"), num("-3")), 25, "0.001");
    GENERAL(dd_pow(num("1.5"), num("2")), 25, "2.25");
    GENERAL(dd_pow(num("4"), num("0.5")), 25, "2");
    GENERAL(dd_factorial(num("20")), 25, "2432902008176640000");
    GENERAL(dd_factorial(num("24")), 25, "620448401733239439360000");
    GENERAL(dd_factorial(num("25")), 25, "1.5511210043330985984E+25");
    GENERAL(dd_sin(dd_pi()), 20, "0");
    GENERAL(dd_cos(dd_div(dd_pi(), num("2"))), 20, "0");
    GENERAL(dd_sin(dd_div(dd_pi(), num("6"))), 25, "0.5");
    GENERAL(dd_tan(dd_div(dd_pi(), num("4"))), 25, "1");
    GENERAL(dd_mul(num("4"), dd_atan(num("1"))), 25, "3.141592653589793238462643");
    GENERAL(dd_asin(num("1")), 25, "1.570796326794896619231322");
    GENERAL(dd_acos(num("-1")), 25, "3.141592653589793238462643");
    GENERAL(dd_tanh(num("100")), 25, "1");
}

static void test_no_result(void)
{
    CHECK(!dd_is_finite(dd_div(num("1"), num("0"))));
    CHECK(!dd_is_finite(dd_sqrt(num("-1"))));
    CHECK(!dd_is_finite(dd_log(num("0"))));
    CHECK(!dd_is_finite(dd_log(num("-2"))));
    CHECK(!dd_is_finite(dd_asin(num("1.5"))));
    CHECK(!dd_is_finite(dd_acosh(num("0.5"))));
    CHECK(!dd_is_finite(dd_atanh(num("1"))));
    CHECK(!dd_is_finite(dd_exp(num("1000"))));
    CHECK(!dd_is_finite(dd_pow(num("0"), num("-1"))));
    CHECK(!dd_is_finite(dd_pow(num("-8"), num("0.5"))));
    CHECK(!dd_is_finite(dd_factorial(num("171"))));
    CHECK(!dd_is_finite(dd_factorial(num("2.5"))));
    CHECK(!dd_is_finite(dd_factorial(num("-1"))));
    CHECK(!dd_is_finite(num("1E999")));
    CHECK(dd_is_zero(dd_exp(num("-1000"))));
    char text[32];
    dd_format(dd_sqrt(num("-1")), DD_NOTATION_GENERAL, 12, text, sizeof(text));
    CHECK(strcmp(text, "Error") == 0);
}

static void test_parse(void)
{
    DD v;
    CHECK(dd_parse("", &v) == 0);
    CHECK(dd_parse("x", &v) == 0);
    CHECK(dd_parse(".", &v) == 0);
    CHECK(dd_parse("12abc", &v) == 2);
    CHECK(dd_parse("1.5E3x", &v) == 5 && dd_compare(v, dd_from_double(1500.0)) == 0);
    CHECK(dd_parse("2E", &v) == 1);          /* no exponent digits: the E is not part of it */
    CHECK(dd_parse("2e3", &v) == 1);         /* a lower-case e is not an exponent marker */
    CHECK(dd_parse(".5", &v) == 2 && dd_compare(v, dd_from_double(0.5)) == 0);
    CHECK(dd_parse("5.", &v) == 2 && dd_compare(v, dd_from_double(5.0)) == 0);
    CHECK(dd_parse("007", &v) == 3 && dd_compare(v, dd_from_double(7.0)) == 0);
    GENERAL(num("0.000001234"), 25, "0.000001234");
    GENERAL(num("123456789012345678901234567890"), 25, "1.234567890123456789012346E+29");
    GENERAL(num("0.1"), 25, "0.1");
    GENERAL(num("1E-250"), 25, "1E-250");
    GENERAL(num("9.999E+299"), 25, "9.999E+299");
    /* more digits than a number holds are read for their magnitude */
    GENERAL(num("1000000000000000000000000000000000000000000000000001"), 5, "1E+51");
}

static void test_notations(void)
{
    DD v = num("1234.5678");
    GENERAL(v, 12, "1234.5678");
    GENERAL(v, 6, "1234.57");
    GENERAL(v, 4, "1235");
    GENERAL(v, 3, "1.23E+3");
    GENERAL(v, 1, "1E+3");
    TEXT(v, DD_NOTATION_FIXED, 0, "1235");
    TEXT(v, DD_NOTATION_FIXED, 2, "1234.57");
    TEXT(v, DD_NOTATION_FIXED, 6, "1234.567800");
    TEXT(v, DD_NOTATION_SCIENTIFIC, 0, "1E+3");
    TEXT(v, DD_NOTATION_SCIENTIFIC, 3, "1.235E+3");
    TEXT(v, DD_NOTATION_SCIENTIFIC, 8, "1.23456780E+3");
    TEXT(v, DD_NOTATION_ENGINEERING, 3, "1.235E+3");
    TEXT(num("12345.678"), DD_NOTATION_ENGINEERING, 3, "12.346E+3");
    TEXT(num("123456.78"), DD_NOTATION_ENGINEERING, 2, "123.46E+3");
    TEXT(num("0.00012345"), DD_NOTATION_ENGINEERING, 2, "123.45E-6");
    TEXT(num("0.012345"), DD_NOTATION_ENGINEERING, 2, "12.35E-3");
    TEXT(num("999.9999"), DD_NOTATION_ENGINEERING, 2, "1.00E+3");
    TEXT(num("0.00012345"), DD_NOTATION_SCIENTIFIC, 2, "1.23E-4");
    TEXT(num("0.00012345"), DD_NOTATION_FIXED, 2, "0.00");
    TEXT(num("0.00012345"), DD_NOTATION_FIXED, 5, "0.00012");
    TEXT(num("0.005"), DD_NOTATION_FIXED, 2, "0.01");
    TEXT(num("0.004"), DD_NOTATION_FIXED, 2, "0.00");
    TEXT(num("0.5"), DD_NOTATION_FIXED, 0, "1");
    TEXT(num("0.4"), DD_NOTATION_FIXED, 0, "0");
    TEXT(dd_neg(num("0.004")), DD_NOTATION_FIXED, 2, "0.00");     /* no negative zero */
    TEXT(dd_neg(num("0.005")), DD_NOTATION_FIXED, 2, "-0.01");
    TEXT(dd_neg(v), DD_NOTATION_FIXED, 1, "-1234.6");
    TEXT(num("0"), DD_NOTATION_FIXED, 3, "0.000");
    TEXT(num("0"), DD_NOTATION_SCIENTIFIC, 2, "0.00E+0");
    GENERAL(num("0"), 12, "0");
    /* halves round away from zero, as on a desk calculator */
    TEXT(num("2.5"), DD_NOTATION_FIXED, 0, "3");
    TEXT(num("1.005"), DD_NOTATION_FIXED, 2, "1.01");
    TEXT(num("0.125"), DD_NOTATION_FIXED, 2, "0.13");
    TEXT(num("9.995"), DD_NOTATION_FIXED, 2, "10.00");
    TEXT(num("9.9995"), DD_NOTATION_SCIENTIFIC, 3, "1.000E+1");
    GENERAL(num("999999.5"), 6, "1E+6");
    GENERAL(num("0.000000012345"), 12, "1.2345E-8");
    GENERAL(num("0.00000012345"), 12, "0.00000012345");
    GENERAL(num("0.0000012345"), 12, "0.0000012345");
    GENERAL(num("100000000000"), 12, "100000000000");
    GENERAL(num("1000000000000"), 12, "1E+12");
    /* a number too long to write out in fixed notation switches to scientific */
    TEXT(num("1E40"), DD_NOTATION_FIXED, 2, "1.00E+40");
    TEXT(num("123456789012345678901234567"), DD_NOTATION_FIXED, 0, "123456789012345678901234567");

    /* what is written can be read back */
    char text[96];
    dd_format(dd_div(num("1"), num("7")), DD_NOTATION_SCIENTIFIC, 24, text, sizeof(text));
    DD back = num(text);
    DD diff = dd_abs(dd_sub(back, dd_div(num("1"), num("7"))));
    CHECK(diff.hi < 1e-25);

    /* a short buffer truncates and stays terminated */
    char small[5];
    dd_format(v, DD_NOTATION_FIXED, 6, small, sizeof(small));
    CHECK(strlen(small) == 4);
}

static void test_integers(void)
{
    uint64_t u = 0;
    int64_t s = 0;
    CHECK(dd_to_uint64(dd_from_uint(UINT64_MAX), &u) && u == UINT64_MAX);
    CHECK(dd_to_uint64(dd_from_uint(0), &u) && u == 0);
    CHECK(dd_to_uint64(dd_from_uint(0x123456789abcdef0u), &u) && u == 0x123456789abcdef0u);
    CHECK(!dd_to_uint64(dd_add(dd_from_uint(UINT64_MAX), dd_from_double(1.0)), &u));
    CHECK(!dd_to_uint64(dd_from_double(-1.0), &u));
    CHECK(!dd_to_uint64(dd_from_double(0.5), &u));
    CHECK(dd_to_int64(dd_from_int(INT64_MIN), &s) && s == INT64_MIN);
    CHECK(dd_to_int64(dd_from_int(INT64_MAX), &s) && s == INT64_MAX);
    CHECK(dd_to_int64(dd_from_int(-42), &s) && s == -42);
    CHECK(!dd_to_int64(dd_add(dd_from_int(INT64_MAX), dd_from_double(1.0)), &s));
    GENERAL(dd_from_uint(UINT64_MAX), 25, "18446744073709551615");
    GENERAL(dd_from_int(INT64_MIN), 25, "-9223372036854775808");
    CHECK(dd_is_integer(num("123456789012345678901234567890")));
    CHECK(!dd_is_integer(num("0.1")));
    GENERAL(dd_floor(num("2.7")), 5, "2");
    GENERAL(dd_floor(dd_neg(num("2.7"))), 5, "-3");
    GENERAL(dd_round(num("2.5")), 5, "3");
    GENERAL(dd_round(dd_neg(num("2.5"))), 5, "-3");
    GENERAL(dd_floor(num("12345678901234567890.75")), 25, "12345678901234567890");
    CHECK(dd_compare(num("0.1"), num("0.2")) < 0);
    /* a real difference survives the cleanup of cancelled sums */
    GENERAL(dd_sum(num("1E20"), dd_neg(num("99999999999999999999"))), 5, "1");
    GENERAL(dd_sum(num("1"), dd_neg(num("0.9999999999999999999999999"))), 5, "1E-25");
    CHECK(dd_compare(num("1E20"), dd_add(num("1E20"), num("1"))) < 0);
}

int main(void)
{
    test_reference_vectors();
    test_decimal_arithmetic();
    test_exact_functions();
    test_no_result();
    test_parse();
    test_notations();
    test_integers();

    if (failures) {
        fprintf(stderr, "ck_calc_dd_test: %d check(s) failed\n", failures);
        return 1;
    }
    printf("ck_calc_dd_test: all checks passed\n");
    return 0;
}
