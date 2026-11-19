/*
 * ck_calc_test.c - Unit tests for the ck-calc formula evaluator and the
 *                  Basic-mode state helpers. Neither needs a display.
 */

#include "../src/ck-calc/logic/calc_state.h"
#include "../src/ck-calc/logic/formula_eval.h"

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

static bool eval(const char *text, TrigMode mode, double *out)
{
    FormulaCtx ctx;
    formula_init(&ctx);
    if (!formula_append_str(&ctx, text)) return false;
    return formula_evaluate(&ctx, out, mode);
}

static void expect_value(const char *text, TrigMode mode, double want, int line)
{
    double got = 0.0;
    double tolerance = 1e-12 * (fabs(want) > 1.0 ? fabs(want) : 1.0);
    if (!eval(text, mode, &got) || fabs(got - want) > tolerance) {
        fprintf(stderr, "%s:%d: \"%s\" gave %.17g, expected %.17g\n", __FILE__, line, text, got, want);
        failures++;
    }
}

static void expect_error(const char *text, int line)
{
    double got = 0.0;
    if (eval(text, TRIG_MODE_RAD, &got)) {
        fprintf(stderr, "%s:%d: \"%s\" gave %.17g, expected an error\n", __FILE__, line, text, got);
        failures++;
    }
}

#define VALUE(text, want)            expect_value(text, TRIG_MODE_RAD, want, __LINE__)
#define VALUE_IN(text, mode, want)   expect_value(text, mode, want, __LINE__)
#define ERROR(text)                  expect_error(text, __LINE__)

static void test_arithmetic(void)
{
    VALUE("2+3*4", 14.0);
    VALUE("(2+3)*4", 20.0);
    VALUE("10/4", 2.5);
    VALUE("1.05+0.95", 2.0);
    VALUE(".5+.5", 1.0);
    VALUE("2-3-4", -5.0);
    ERROR("1/0");
    ERROR("2+");
    ERROR("(2+3");
    ERROR("2+3)");
    ERROR("");
}

static void test_powers_and_signs(void)
{
    VALUE("2^10", 1024.0);
    VALUE("2^3^2", 512.0);          /* right associative */
    VALUE("-2^2", -4.0);            /* the power binds tighter than the sign */
    VALUE("(-2)^2", 4.0);
    VALUE("2^-1", 0.5);
    VALUE("2*-3", -6.0);
    VALUE("--2", 2.0);
    VALUE("4^(1/2)", 2.0);
    ERROR("0^-1");
}

static void test_postfix(void)
{
    VALUE("5!", 120.0);
    VALUE("0!", 1.0);
    VALUE("2+3!", 8.0);
    VALUE("3!^2", 36.0);
    VALUE("20!", 2432902008176640000.0);
    VALUE("170!", 7.257415615307994e306);
    ERROR("171!");
    ERROR("2.5!");
    ERROR("(-1)!");
    VALUE("10%", 0.1);
    VALUE("200*10%", 20.0);
    VALUE("50%+1", 1.5);
}

static void test_numbers_and_constants(void)
{
    VALUE("1.5E3", 1500.0);
    VALUE("2E-2", 0.02);
    VALUE("1E+2", 100.0);
    VALUE("pi", 3.14159265358979323846);
    VALUE("e", 2.71828182845904523536);
    /* A lower-case e is always the constant, never an exponent marker. */
    VALUE("2e+3", 2.0 * 2.71828182845904523536 + 3.0);
    VALUE("e^2", 7.38905609893065);
    ERROR("5E");                    /* exponent digits still missing */
    ERROR("1.2.3");
    ERROR("x");
}

static void test_implied_product(void)
{
    VALUE("2pi", 2.0 * 3.14159265358979323846);
    VALUE("3(4+1)", 15.0);
    VALUE("(1+1)(2+2)", 8.0);
    VALUE("2sqrt(16)", 8.0);
    VALUE("2pi^2", 2.0 * 9.869604401089358);
    VALUE("6/2(1+2)", 9.0);         /* left to right, like 6/2*(1+2) */
}

static void test_functions(void)
{
    VALUE("sqrt(16)", 4.0);
    VALUE("cbrt(27)", 3.0);
    VALUE("cbrt(-8)", -2.0);
    VALUE("ln(e)", 1.0);
    VALUE("log10(1000)", 3.0);
    VALUE("log2(8)", 3.0);
    VALUE("exp(0)", 1.0);
    ERROR("sqrt(-1)");
    ERROR("ln(0)");
    ERROR("acos(2)");
    ERROR("nosuch(1)");
}

static void test_trigonometry(void)
{
    VALUE("sin(0)", 0.0);
    VALUE("cos(0)", 1.0);
    /* Exact zeros where the angle is exact only up to rounding. */
    VALUE("sin(pi)", 0.0);
    VALUE("cos(pi/2)", 0.0);
    VALUE("sin(2pi)", 0.0);
    VALUE_IN("sin(180)", TRIG_MODE_DEG, 0.0);
    VALUE_IN("cos(90)", TRIG_MODE_DEG, 0.0);
    VALUE_IN("sin(90)", TRIG_MODE_DEG, 1.0);
    VALUE_IN("sin(30)", TRIG_MODE_DEG, 0.5);
    VALUE_IN("cos(200)", TRIG_MODE_GRAD, -1.0);
    VALUE_IN("sin(0.25)", TRIG_MODE_TURN, 1.0);
    VALUE_IN("asin(1)", TRIG_MODE_DEG, 90.0);
    VALUE_IN("atan(1)", TRIG_MODE_DEG, 45.0);
    VALUE_IN("acos(0)", TRIG_MODE_GRAD, 100.0);
    /* A small result that is real is kept. */
    VALUE("sin(1E-20)", 1e-20);
}

static void test_hyperbolics_ignore_angle_unit(void)
{
    const TrigMode modes[] = { TRIG_MODE_RAD, TRIG_MODE_DEG, TRIG_MODE_GRAD, TRIG_MODE_TURN };
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
        VALUE_IN("sinh(1)", modes[i], 1.1752011936438014);
        VALUE_IN("cosh(1)", modes[i], 1.5430806348152437);
        VALUE_IN("tanh(1)", modes[i], 0.7615941559557649);
        VALUE_IN("asinh(1)", modes[i], 0.881373587019543);
        VALUE_IN("acosh(2)", modes[i], 1.3169578969248166);
        VALUE_IN("atanh(0.5)", modes[i], 0.5493061443340549);
    }
}

static void test_formula_editing(void)
{
    FormulaCtx ctx;
    double value = 0.0;

    formula_init(&ctx);
    formula_append_str(&ctx, "2+3");
    CHECK(formula_wrap(&ctx, "1/(", ")"));
    CHECK(strcmp(formula_text(&ctx), "1/(2+3)") == 0);
    CHECK(formula_evaluate(&ctx, &value, TRIG_MODE_RAD) && fabs(value - 0.2) < 1e-15);

    formula_clear(&ctx);
    formula_append_str(&ctx, "2+3");
    CHECK(formula_toggle_sign(&ctx));
    CHECK(strcmp(formula_text(&ctx), "-(2+3)") == 0);
    CHECK(formula_toggle_sign(&ctx));
    CHECK(strcmp(formula_text(&ctx), "2+3") == 0);

    /* "-(1)+(2)" starts and ends like a negated group but is not one. */
    formula_clear(&ctx);
    formula_append_str(&ctx, "-(1)+(2)");
    CHECK(formula_toggle_sign(&ctx));
    CHECK(strcmp(formula_text(&ctx), "-(-(1)+(2))") == 0);

    formula_clear(&ctx);
    CHECK(!formula_toggle_sign(&ctx));

    /* Wrapping never overflows the buffer. */
    formula_clear(&ctx);
    while (formula_append_char(&ctx, '1')) {}
    size_t full = ctx.len;
    CHECK(!formula_wrap(&ctx, "1/(", ")"));
    CHECK(ctx.len == full);

    char text[40];
    formula_format_value(1500.0, text, sizeof(text));
    CHECK(strcmp(text, "1500") == 0);
    formula_format_value(1e20, text, sizeof(text));
    CHECK(strcmp(text, "1E+20") == 0);
    formula_format_value(-0.25, text, sizeof(text));
    CHECK(strcmp(text, "-0.25") == 0);
    /* What the formatter writes, the evaluator reads back. */
    CHECK(eval(text, TRIG_MODE_RAD, &value) && value == -0.25);
    formula_format_value(1e20, text, sizeof(text));
    CHECK(eval(text, TRIG_MODE_RAD, &value) && value == 1e20);
}

static void regroup(const char *in, char decimal, char thousands, bool group, const char *want, int line)
{
    char out[64];
    calc_regroup_number_text(in, decimal, thousands, group, out, sizeof(out));
    if (strcmp(out, want) != 0) {
        fprintf(stderr, "%s:%d: regroup(\"%s\") gave \"%s\", expected \"%s\"\n", __FILE__, line, in, out, want);
        failures++;
    }
}

#define REGROUP(in, want)        regroup(in, '.', ',', true, want, __LINE__)
#define UNGROUP(in, want)        regroup(in, '.', ',', false, want, __LINE__)

static void test_number_entry_text(void)
{
    /* The steps of typing 1.05 and 1000.50: nothing typed is lost. */
    REGROUP("1", "1");
    REGROUP("1.", "1.");
    REGROUP("1.0", "1.0");
    REGROUP("1.05", "1.05");
    REGROUP("1000", "1,000");
    REGROUP("1,0000", "10,000");
    REGROUP("10,000.", "10,000.");
    REGROUP("10,000.50", "10,000.50");
    REGROUP("0.000", "0.000");
    REGROUP("-1234567.25", "-1,234,567.25");
    REGROUP("123", "123");
    REGROUP("1234567890123456", "1,234,567,890,123,456");
    /* An exponent is not part of the integer digits. */
    REGROUP("1E+20", "1E+20");
    REGROUP("1.5E+20", "1.5E+20");
    REGROUP("1234E+20", "1,234E+20");
    /* Switching grouping off removes the separators again. */
    UNGROUP("1,234,567.50", "1234567.50");
    UNGROUP("12", "12");
    /* Other locales. */
    regroup("1234567,5", ',', '.', true, "1.234.567,5", __LINE__);
    regroup("1.234.567,50", ',', '.', false, "1234567,50", __LINE__);

    /* A short buffer truncates and stays terminated. */
    char small[4];
    calc_regroup_number_text("123456", '.', ',', true, small, sizeof(small));
    CHECK(strlen(small) < sizeof(small));
}

static void test_percent(void)
{
    CalcState state;

    calc_state_init(&state);
    CHECK(calc_state_percent(&state, 50.0) == 0.5);

    /* 200 + 10 % adds ten percent of 200. */
    state.stored_value = 200.0;
    state.has_pending_value = true;
    state.pending_op = '+';
    CHECK(calc_state_percent(&state, 10.0) == 20.0);
    state.pending_op = '-';
    CHECK(calc_state_percent(&state, 10.0) == 20.0);

    /* 200 * 10 % multiplies by a tenth. */
    state.pending_op = '*';
    CHECK(calc_state_percent(&state, 10.0) == 0.1);
    state.pending_op = '/';
    CHECK(calc_state_percent(&state, 10.0) == 0.1);

    double result = 0.0;
    state.pending_op = '*';
    CHECK(calc_state_apply_operation(&state, '*', calc_state_percent(&state, 10.0), &result));
    CHECK(result == 20.0);
    CHECK(!calc_state_apply_operation(&state, '/', 0.0, &result));
}

int main(void)
{
    test_arithmetic();
    test_powers_and_signs();
    test_postfix();
    test_numbers_and_constants();
    test_implied_product();
    test_functions();
    test_trigonometry();
    test_hyperbolics_ignore_angle_unit();
    test_formula_editing();
    test_number_entry_text();
    test_percent();

    if (failures) {
        fprintf(stderr, "ck_calc_test: %d check(s) failed\n", failures);
        return 1;
    }
    printf("ck_calc_test: all checks passed\n");
    return 0;
}
