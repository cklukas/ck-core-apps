/*
 * ck_calc_test.c - Unit tests for the ck-calc logic: the formula evaluator,
 *                  the Basic-mode state helpers, the Programmer-mode integer
 *                  arithmetic and the history tape. None needs a display.
 */

#include "../src/ck-calc/logic/calc_state.h"
#include "../src/ck-calc/logic/constants.h"
#include "../src/ck-calc/logic/display_markup.h"
#include "../src/ck-calc/logic/formula_eval.h"
#include "../src/ck-calc/logic/history.h"
#include "../src/ck-calc/logic/prog_eval.h"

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
    if (dd_parse(text, &v) != strlen(text)) {
        fprintf(stderr, "cannot parse \"%s\"\n", text);
        failures++;
    }
    return negative ? dd_neg(v) : v;
}

static bool eval(const char *text, TrigMode mode, DD *out)
{
    FormulaCtx ctx;
    formula_init(&ctx);
    if (!formula_append_str(&ctx, text)) return false;
    return formula_evaluate(&ctx, out, mode, NULL, NULL);
}

/* A formula's value, written with 20 significant digits, is the text expected. */
static void expect_value(const char *text, TrigMode mode, const char *want, int line)
{
    DD got = { 0.0, 0.0 };
    char shown[96] = "(no value)";
    if (eval(text, mode, &got)) {
        dd_format(got, DD_NOTATION_GENERAL, 20, shown, sizeof(shown));
    }
    if (strcmp(shown, want) != 0) {
        fprintf(stderr, "%s:%d: \"%s\" gave %s, expected %s\n", __FILE__, line, text, shown, want);
        failures++;
    }
}

static void expect_error(const char *text, int line)
{
    DD got = { 0.0, 0.0 };
    if (eval(text, TRIG_MODE_RAD, &got)) {
        char shown[96];
        dd_format(got, DD_NOTATION_GENERAL, 20, shown, sizeof(shown));
        fprintf(stderr, "%s:%d: \"%s\" gave %s, expected an error\n", __FILE__, line, text, shown);
        failures++;
    }
}

#define VALUE(text, want)            expect_value(text, TRIG_MODE_RAD, want, __LINE__)
#define VALUE_IN(text, mode, want)   expect_value(text, mode, want, __LINE__)
#define ERROR(text)                  expect_error(text, __LINE__)

static void test_arithmetic(void)
{
    VALUE("2+3*4", "14");
    VALUE("(2+3)*4", "20");
    VALUE("10/4", "2.5");
    VALUE("1.05+0.95", "2");
    VALUE(".5+.5", "1");
    VALUE("2-3-4", "-5");
    ERROR("1/0");
    ERROR("2+");
    ERROR("(2+3");
    ERROR("2+3)");
    ERROR("");
}

static void test_decimal_results(void)
{
    /* Sums and products of decimal numbers come out as written. */
    VALUE("0.1+0.2", "0.3");
    VALUE("0.1+0.2-0.3", "0");
    VALUE("0.1+0.7-0.8", "0");
    VALUE("1.1*1.1", "1.21");
    VALUE("1/3*3", "1");
    VALUE("1/3*3-1", "0");
    VALUE("0.1*3", "0.3");
    VALUE("4.35*100", "435");
    VALUE("1.15+2.3+3.45", "6.9");
    VALUE("100-99.99", "0.01");
    VALUE("1E20+1-1E20", "1");
    VALUE("1/3", "0.33333333333333333333");
    VALUE("2/3", "0.66666666666666666667");
    VALUE("sqrt(2)^2", "2");
    VALUE("sqrt(2)", "1.4142135623730950488");
    VALUE("pi", "3.1415926535897932385");
    VALUE("e", "2.7182818284590452354");
    VALUE("exp(1)", "2.7182818284590452354");
    VALUE("ln(10)", "2.302585092994045684");
    VALUE("2^0.5", "1.4142135623730950488");
}

static void test_powers_and_signs(void)
{
    VALUE("2^10", "1024");
    VALUE("2^3^2", "512");          /* right associative */
    VALUE("-2^2", "-4");            /* the power binds tighter than the sign */
    VALUE("(-2)^2", "4");
    VALUE("2^-1", "0.5");
    VALUE("2*-3", "-6");
    VALUE("--2", "2");
    VALUE("4^(1/2)", "2");
    VALUE("8^(1/3)", "2");
    VALUE("2^100", "1.2676506002282294015E+30");
    ERROR("0^-1");
    ERROR("(-8)^(1/3)");
    ERROR("10^400");
}

static void test_postfix(void)
{
    VALUE("5!", "120");
    VALUE("0!", "1");
    VALUE("2+3!", "8");
    VALUE("3!^2", "36");
    VALUE("20!", "2432902008176640000");
    VALUE("25!", "1.5511210043330985984E+25");
    VALUE("170!", "7.2574156153079989674E+306");
    ERROR("171!");
    ERROR("2.5!");
    ERROR("(-1)!");
    VALUE("10%", "0.1");
    VALUE("200*10%", "20");
    VALUE("50%+1", "1.5");
}

static void test_numbers_and_constants(void)
{
    VALUE("1.5E3", "1500");
    VALUE("2E-2", "0.02");
    VALUE("1E+2", "100");
    /* A lower-case e is always the constant, never an exponent marker. */
    VALUE("2e+3", "8.4365636569180904707");
    VALUE("e^2", "7.3890560989306502272");
    ERROR("5E");                    /* exponent digits still missing */
    ERROR("1.2.3");
    ERROR("x");
    ERROR("ans");                   /* no previous result given */

    FormulaCtx ctx;
    DD ans = num("-5"), value;
    formula_init(&ctx);
    formula_append_str(&ctx, "ans^2+1");
    CHECK(formula_evaluate(&ctx, &value, TRIG_MODE_RAD, &ans, NULL));
    CHECK(dd_compare(value, num("26")) == 0);     /* (-5)^2, not -(5^2) */
    formula_clear(&ctx);
    formula_append_str(&ctx, "2ans");
    CHECK(formula_evaluate(&ctx, &value, TRIG_MODE_RAD, &ans, NULL));
    CHECK(dd_compare(value, num("-10")) == 0);
    /* the previous result is used at full precision, not as displayed */
    ans = dd_div(num("1"), num("3"));
    formula_clear(&ctx);
    formula_append_str(&ctx, "ans*3");
    CHECK(formula_evaluate(&ctx, &value, TRIG_MODE_RAD, &ans, NULL));
    CHECK(dd_compare(value, num("1")) == 0);
}

static void test_implied_product(void)
{
    VALUE("2pi", "6.2831853071795864769");
    VALUE("3(4+1)", "15");
    VALUE("(1+1)(2+2)", "8");
    VALUE("2sqrt(16)", "8");
    VALUE("2pi^2", "19.739208802178717238");
    VALUE("6/2(1+2)", "9");         /* left to right, like 6/2*(1+2) */
}

static void test_functions(void)
{
    VALUE("sqrt(16)", "4");
    VALUE("cbrt(27)", "3");
    VALUE("cbrt(-8)", "-2");
    VALUE("ln(e)", "1");
    VALUE("log10(1000)", "3");
    VALUE("log(0.01)", "-2");
    VALUE("log2(8)", "3");
    VALUE("exp(0)", "1");
    ERROR("sqrt(-1)");
    ERROR("ln(0)");
    ERROR("acos(2)");
    ERROR("nosuch(1)");
}

static void test_trigonometry(void)
{
    VALUE("sin(0)", "0");
    VALUE("cos(0)", "1");
    /* Exact values where the angle is exact only up to rounding. */
    VALUE("sin(pi)", "0");
    VALUE("cos(pi/2)", "0");
    VALUE("sin(2pi)", "0");
    VALUE("sin(pi/6)", "0.5");
    VALUE("tan(pi/4)", "1");
    VALUE_IN("sin(180)", TRIG_MODE_DEG, "0");
    VALUE_IN("cos(90)", TRIG_MODE_DEG, "0");
    VALUE_IN("sin(90)", TRIG_MODE_DEG, "1");
    VALUE_IN("sin(30)", TRIG_MODE_DEG, "0.5");
    VALUE_IN("cos(60)", TRIG_MODE_DEG, "0.5");
    VALUE_IN("tan(45)", TRIG_MODE_DEG, "1");
    VALUE_IN("cos(200)", TRIG_MODE_GRAD, "-1");
    VALUE_IN("sin(0.25)", TRIG_MODE_TURN, "1");
    VALUE_IN("asin(1)", TRIG_MODE_DEG, "90");
    VALUE_IN("asin(0.5)", TRIG_MODE_DEG, "30");
    VALUE_IN("acos(0.5)", TRIG_MODE_DEG, "60");
    VALUE_IN("atan(1)", TRIG_MODE_DEG, "45");
    VALUE_IN("acos(0)", TRIG_MODE_GRAD, "100");
    VALUE_IN("atan(1)", TRIG_MODE_TURN, "0.125");
    VALUE_IN("asin(0.3)", TRIG_MODE_DEG, "17.45760312372209229");
    VALUE("sin(1)", "0.84147098480789650665");
    /* A small result that is real is kept. */
    VALUE("sin(1E-20)", "1E-20");
    /* The tangent has no value at a quarter turn. */
    {
        DD got;
        CHECK(!eval("tan(90)", TRIG_MODE_DEG, &got));
        CHECK(!eval("tan(pi/2)", TRIG_MODE_RAD, &got));
    }
}

static void test_hyperbolics_ignore_angle_unit(void)
{
    const TrigMode modes[] = { TRIG_MODE_RAD, TRIG_MODE_DEG, TRIG_MODE_GRAD, TRIG_MODE_TURN };
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
        VALUE_IN("sinh(1)", modes[i], "1.1752011936438014569");
        VALUE_IN("cosh(1)", modes[i], "1.5430806348152437785");
        VALUE_IN("tanh(1)", modes[i], "0.76159415595576488812");
        VALUE_IN("asinh(1)", modes[i], "0.88137358701954302523");
        VALUE_IN("acosh(2)", modes[i], "1.3169578969248167086");
        VALUE_IN("atanh(0.5)", modes[i], "0.5493061443340548457");
    }
}

static void test_formula_editing(void)
{
    FormulaCtx ctx;
    DD value;

    formula_init(&ctx);
    formula_append_str(&ctx, "2+3");
    CHECK(formula_wrap(&ctx, "1/(", ")"));
    CHECK(strcmp(formula_text(&ctx), "1/(2+3)") == 0);
    CHECK(formula_evaluate(&ctx, &value, TRIG_MODE_RAD, NULL, NULL) && dd_compare(value, num("0.2")) == 0);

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
}

static void test_formula_cursor(void)
{
    FormulaCtx ctx;
    formula_init(&ctx);

    /* typing goes where the cursor is */
    formula_insert_str(&ctx, "2+4");
    CHECK(formula_cursor(&ctx) == 3);
    CHECK(formula_cursor_left(&ctx));
    formula_insert_char(&ctx, '3');
    CHECK(strcmp(formula_text(&ctx), "2+34") == 0 && formula_cursor(&ctx) == 3);
    CHECK(formula_backspace(&ctx));
    CHECK(strcmp(formula_text(&ctx), "2+4") == 0 && formula_cursor(&ctx) == 2);
    CHECK(formula_delete(&ctx));
    CHECK(strcmp(formula_text(&ctx), "2+") == 0 && formula_cursor(&ctx) == 2);
    CHECK(!formula_delete(&ctx));
    CHECK(!formula_cursor_right(&ctx));
    formula_cursor_home(&ctx);
    CHECK(!formula_backspace(&ctx) && !formula_cursor_left(&ctx));
    formula_insert_str(&ctx, "1");
    CHECK(strcmp(formula_text(&ctx), "12+") == 0 && formula_cursor(&ctx) == 1);
    formula_cursor_end(&ctx);
    CHECK(formula_cursor(&ctx) == 3);

    /* a function with its parenthesis, "ans" and "pi" are one unit each */
    formula_clear(&ctx);
    formula_insert_str(&ctx, "2sin(pi)+ans");
    CHECK(formula_cursor_left(&ctx) && formula_cursor(&ctx) == 9);    /* over "ans" */
    CHECK(formula_cursor_left(&ctx) && formula_cursor(&ctx) == 8);    /* over "+" */
    CHECK(formula_cursor_left(&ctx) && formula_cursor(&ctx) == 7);    /* over ")" */
    CHECK(formula_cursor_left(&ctx) && formula_cursor(&ctx) == 5);    /* over "pi" */
    CHECK(formula_cursor_left(&ctx) && formula_cursor(&ctx) == 1);    /* over "sin(" */
    CHECK(formula_cursor_left(&ctx) && formula_cursor(&ctx) == 0);    /* over "2" */
    CHECK(formula_cursor_right(&ctx) && formula_cursor(&ctx) == 1);
    CHECK(formula_cursor_right(&ctx) && formula_cursor(&ctx) == 5);
    CHECK(formula_cursor_right(&ctx) && formula_cursor(&ctx) == 7);
    CHECK(formula_backspace(&ctx));                                    /* removes "pi" */
    CHECK(strcmp(formula_text(&ctx), "2sin()+ans") == 0);
    CHECK(formula_backspace(&ctx));                                    /* removes "sin(" */
    CHECK(strcmp(formula_text(&ctx), "2)+ans") == 0 && formula_cursor(&ctx) == 1);
    formula_cursor_end(&ctx);
    CHECK(formula_backspace(&ctx));                                    /* removes "ans" */
    CHECK(strcmp(formula_text(&ctx), "2)+") == 0);

    /* forward deletion takes the same units */
    formula_clear(&ctx);
    formula_insert_str(&ctx, "log10(8)");
    formula_cursor_home(&ctx);
    CHECK(formula_delete(&ctx));
    CHECK(strcmp(formula_text(&ctx), "8)") == 0);

    /* a name being typed letter by letter is deleted letter by letter */
    formula_clear(&ctx);
    formula_insert_str(&ctx, "2+si");
    CHECK(formula_backspace(&ctx));
    CHECK(strcmp(formula_text(&ctx), "2+s") == 0);

    /* a position given from outside snaps to the nearest unit boundary */
    formula_clear(&ctx);
    formula_insert_str(&ctx, "2+sin(1)");
    formula_set_cursor(&ctx, 3);  CHECK(formula_cursor(&ctx) == 2);    /* inside "sin(": nearer its start */
    formula_set_cursor(&ctx, 5);  CHECK(formula_cursor(&ctx) == 6);    /* nearer its end */
    formula_set_cursor(&ctx, 99); CHECK(formula_cursor(&ctx) == 8);
    formula_set_cursor(&ctx, 0);  CHECK(formula_cursor(&ctx) == 0);

    /* appending and wrapping leave the cursor at the end */
    formula_cursor_home(&ctx);
    formula_append_str(&ctx, "+1");
    CHECK(formula_cursor(&ctx) == ctx.len);
    formula_cursor_home(&ctx);
    formula_wrap(&ctx, "1/(", ")");
    CHECK(formula_cursor(&ctx) == ctx.len);

    /* inserting never overflows */
    formula_clear(&ctx);
    while (formula_insert_char(&ctx, '1')) {}
    formula_cursor_home(&ctx);
    CHECK(!formula_insert_str(&ctx, "22"));
    CHECK(ctx.len == sizeof(ctx.buffer) - 1 && formula_cursor(&ctx) == 0);
}

static void test_constants(void)
{
    ConstantTable table;
    constants_init(&table);
    CHECK(constant_name_valid("g") && constant_name_valid("r2") && constant_name_valid("tolerance"));
    CHECK(!constant_name_valid("") && !constant_name_valid("2x") && !constant_name_valid("G"));
    CHECK(!constant_name_valid("a_b") && !constant_name_valid("pi") && !constant_name_valid("e"));
    CHECK(!constant_name_valid("ans") && !constant_name_valid("sin") && !constant_name_valid("log10"));
    CHECK(!constant_name_valid("averyveryverylongname"));

    CHECK(constants_set(&table, "g", num("9.80665")));
    CHECK(constants_set(&table, "third", dd_div(num("1"), num("3"))));
    CHECK(!constants_set(&table, "sin", num("1")));
    CHECK(!constants_set(&table, "bad", dd_sqrt(num("-1"))));
    CHECK(table.count == 2);
    CHECK(constants_set(&table, "g", num("9.81")) && table.count == 2);       /* replaced */
    CHECK(dd_compare(constants_find(&table, "g")->value, num("9.81")) == 0);
    CHECK(constants_find(&table, "nothere") == NULL);
    CHECK(constants_find(NULL, "g") == NULL);

    /* in a formula a stored name is a value like pi */
    FormulaCtx ctx;
    DD value;
    formula_init(&ctx);
    formula_append_str(&ctx, "2g+third*3");
    CHECK(formula_evaluate(&ctx, &value, TRIG_MODE_RAD, NULL, &table));
    CHECK(dd_compare(value, num("20.62")) == 0);
    CHECK(!formula_evaluate(&ctx, &value, TRIG_MODE_RAD, NULL, NULL));        /* unknown without the table */

    /* the file keeps every bit */
    const char *path = "ck_calc_test_constants.tmp";
    CHECK(constants_save(&table, path));
    ConstantTable loaded;
    CHECK(constants_load(&loaded, path) && loaded.count == 2);
    const Constant *third = constants_find(&loaded, "third");
    CHECK(third && third->value.hi == table.items[1].value.hi && third->value.lo == table.items[1].value.lo);
    remove(path);
    CHECK(!constants_load(&loaded, "ck_calc_test_no_such_file.tmp"));

    CHECK(constants_remove(&table, "g") && table.count == 1);
    CHECK(!constants_remove(&table, "g"));
    CHECK(strcmp(table.items[0].name, "third") == 0);

    /* the table has a limit */
    constants_init(&table);
    for (int i = 0; i < CONSTANT_MAX + 3; ++i) {
        char name[8];
        snprintf(name, sizeof(name), "v%d", i);
        constants_set(&table, name, num("1"));
    }
    CHECK(table.count == CONSTANT_MAX);
}

/* The markup of a text as one letter per character:
 * . text  _ hidden  x times  : divide  - minus  p pi  r radical,
 * and for raised cells ^ text  X times  D divide  M minus  P pi  R radical. */
static void markup(const char *text, const char *want, int line)
{
    DisplayCell cells[128];
    char got[128];
    size_t n = strlen(text);
    display_markup(text, '.', cells);
    for (size_t i = 0; i < n; ++i) {
        static const char normal[] = "._x:-pr";
        static const char raised[] = "^_XDMPR";
        got[i] = cells[i].raised ? raised[cells[i].glyph] : normal[cells[i].glyph];
    }
    got[n] = '\0';
    if (strcmp(got, want) != 0) {
        fprintf(stderr, "%s:%d: markup of \"%s\" is \"%s\", expected \"%s\"\n", __FILE__, line, text, got, want);
        failures++;
    }
}

#define MARKUP(text, want) markup(text, want, __LINE__)

static void test_display_markup(void)
{
    MARKUP("2*3/4-5", ".x.:.-.");
    MARKUP("-1,234.5", "-.......");
    MARKUP("2pi", ".p_");
    MARKUP("pi2", "...");                 /* not the name pi */
    MARKUP("spin", "....");
    MARKUP("sqrt(2)", "r___...");
    MARKUP("sqrt", "....");               /* still being typed */
    MARKUP("cbrt(8)", "^r__...");
    /* an exponent is raised and its caret disappears */
    MARKUP("2^10", "._^^");
    MARKUP("2^10+1", "._^^..");
    MARKUP("x^-3*4", "._M^x.");
    MARKUP("2^1.5E-3+1", "._^^^^M^..");
    MARKUP("2^(1/3)-1", "._^^D^^-.");
    MARKUP("2^pi+1", "._P_..");
    MARKUP("2^sin(1)+1", "._^^^^^^..");
    MARKUP("2^", "..");                   /* no exponent yet: the caret shows */
    MARKUP("2^(1+", "._^^^");             /* an open group is raised to the end */
    MARKUP("2^3^2", "._^^^");             /* an exponent within an exponent keeps its caret */
    MARKUP("FF AND 0F", ".........");
    MARKUP("1E-20", "..-..");
    MARKUP("", "");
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

static void test_number_text_values(void)
{
    DD v;
    CHECK(calc_parse_number_text("1,234,567.25", '.', ',', &v) && dd_compare(v, num("1234567.25")) == 0);
    CHECK(calc_parse_number_text("-0.5", '.', ',', &v) && dd_compare(v, num("-0.5")) == 0);
    CHECK(calc_parse_number_text("1.234.567,25", ',', '.', &v) && dd_compare(v, num("1234567.25")) == 0);
    CHECK(calc_parse_number_text("1.5E+20", '.', ',', &v) && dd_compare(v, num("1.5E20")) == 0);
    CHECK(calc_parse_number_text("1,5E-3", ',', '.', &v) && dd_compare(v, num("0.0015")) == 0);
    CHECK(calc_parse_number_text("12.", '.', ',', &v) && dd_compare(v, num("12")) == 0);
    CHECK(calc_parse_number_text("0", '.', ',', &v) && dd_is_zero(v));
    CHECK(!calc_parse_number_text("Error", '.', ',', &v));
    CHECK(!calc_parse_number_text("", '.', ',', &v));
    CHECK(!calc_parse_number_text("1.2.3", '.', ',', &v));

    char text[96];
    calc_format_number_text(num("1234567.891"), DD_NOTATION_GENERAL, 12, '.', ',', true, text, sizeof(text));
    CHECK(strcmp(text, "1,234,567.891") == 0);
    calc_format_number_text(num("1234567.891"), DD_NOTATION_FIXED, 2, ',', '.', true, text, sizeof(text));
    CHECK(strcmp(text, "1.234.567,89") == 0);
    calc_format_number_text(num("1234567.891"), DD_NOTATION_SCIENTIFIC, 3, ',', '.', true, text, sizeof(text));
    CHECK(strcmp(text, "1,235E+6") == 0);
    calc_format_number_text(num("-1234.5"), DD_NOTATION_GENERAL, 12, '.', ',', false, text, sizeof(text));
    CHECK(strcmp(text, "-1234.5") == 0);
    /* what the display writes, it reads back */
    calc_format_number_text(num("1234567.891"), DD_NOTATION_ENGINEERING, 9, ',', '.', true, text, sizeof(text));
    CHECK(strcmp(text, "1,234567891E+6") == 0);
    CHECK(calc_parse_number_text(text, ',', '.', &v) && dd_compare(v, num("1234567.891")) == 0);
    calc_format_number_text(dd_sqrt(num("-1")), DD_NOTATION_GENERAL, 12, '.', ',', true, text, sizeof(text));
    CHECK(strcmp(text, "Error") == 0);
}

static void test_basic_state(void)
{
    CalcState state;
    DD result;

    calc_state_init(&state);
    CHECK(dd_compare(calc_state_percent(&state, num("50")), num("0.5")) == 0);

    /* 200 + 10 % adds ten percent of 200. */
    state.stored_value = num("200");
    state.has_pending_value = true;
    state.pending_op = '+';
    CHECK(dd_compare(calc_state_percent(&state, num("10")), num("20")) == 0);
    state.pending_op = '-';
    CHECK(dd_compare(calc_state_percent(&state, num("10")), num("20")) == 0);

    /* 200 * 10 % multiplies by a tenth. */
    state.pending_op = '*';
    CHECK(dd_compare(calc_state_percent(&state, num("10")), num("0.1")) == 0);
    state.pending_op = '/';
    CHECK(dd_compare(calc_state_percent(&state, num("10")), num("0.1")) == 0);

    CHECK(calc_state_apply_operation(&state, '*', calc_state_percent(&state, num("10")), &result));
    CHECK(dd_compare(result, num("20")) == 0);
    CHECK(!calc_state_apply_operation(&state, '/', num("0"), &result));
    CHECK(!calc_state_apply_operation(&state, '?', num("1"), &result));

    /* decimal arithmetic comes out as typed */
    state.stored_value = num("0.1");
    CHECK(calc_state_apply_operation(&state, '+', num("0.2"), &result));
    state.stored_value = result;
    CHECK(calc_state_apply_operation(&state, '-', num("0.3"), &result));
    CHECK(dd_is_zero(result));
    /* an overflow has no result */
    state.stored_value = num("1E300");
    CHECK(!calc_state_apply_operation(&state, '*', num("1E300"), &result));
}

/* ---- Programmer mode --------------------------------------------------- */

static void prog_expect(const char *formula, int bits, bool is_signed, int base,
                        const char *want, int line)
{
    ProgSettings set = { bits, is_signed, base };
    uint64_t value = 0;
    char shown[80] = "(no value)";
    if (prog_evaluate(formula, &set, NULL, &value)) {
        prog_format(value, &set, base, shown, sizeof(shown));
    }
    if (strcmp(shown, want) != 0) {
        fprintf(stderr, "%s:%d: \"%s\" (%d bit %s, base %d) gave %s, expected %s\n", __FILE__, line,
                formula, bits, is_signed ? "signed" : "unsigned", base, shown, want);
        failures++;
    }
}

#define PROG(formula, bits, is_signed, base, want) prog_expect(formula, bits, is_signed, base, want, __LINE__)
#define HEX64(formula, want)  prog_expect(formula, 64, false, 16, want, __LINE__)
#define PROG_ERROR(formula, bits, is_signed, base) prog_expect(formula, bits, is_signed, base, "(no value)", __LINE__)

static void test_programmer_arithmetic(void)
{
    HEX64("FF", "FF");
    HEX64("FF + 1", "100");
    HEX64("10 * 10", "100");
    HEX64("100 / 3", "55");
    HEX64("100 MOD 3", "1");
    HEX64("2 + 3 * 4", "E");
    HEX64("(2 + 3) * 4", "14");
    HEX64("0 - 1", "FFFFFFFFFFFFFFFF");
    HEX64("-1", "FFFFFFFFFFFFFFFF");
    HEX64("FFFFFFFFFFFFFFFF + 1", "0");
    PROG("255 + 1", 8, false, 10, "0");
    PROG("127 + 1", 8, true, 10, "-128");
    PROG("-128 - 1", 8, true, 10, "127");
    PROG("200", 8, true, 10, "-56");                  /* the bit pattern, read as signed */
    PROG("-7 / 2", 32, true, 10, "-3");
    PROG("-7 MOD 2", 32, true, 10, "-1");
    PROG("-7 / 2", 32, false, 10, "2147483644");      /* unsigned: 4294967289 / 2 */
    PROG("-128 / -1", 8, true, 10, "-128");           /* the overflowing division wraps */
    PROG("-128 MOD -1", 8, true, 10, "0");
    PROG("32767 + 1", 16, true, 10, "-32768");
    PROG("9223372036854775807 + 1", 64, true, 10, "-9223372036854775808");
    PROG("18446744073709551615", 64, false, 10, "18446744073709551615");
    PROG("777", 16, false, 8, "777");
    PROG("1010 + 1", 8, false, 2, "1011");
    PROG_ERROR("1 / 0", 32, false, 10);
    PROG_ERROR("1 MOD 0", 32, false, 10);
    PROG_ERROR("", 32, false, 10);
    PROG_ERROR("1 +", 32, false, 10);
    PROG_ERROR("(1", 32, false, 10);
    PROG_ERROR("1)", 32, false, 10);
    PROG_ERROR("8", 32, false, 8);                    /* not a digit of the base */
    PROG_ERROR("A", 32, false, 10);
    PROG_ERROR("2", 32, false, 2);
    PROG_ERROR("18446744073709551616", 64, false, 10);  /* more than 64 bits */
    PROG_ERROR("ans", 32, false, 10);
}

static void test_programmer_logic(void)
{
    HEX64("F0 AND 3C", "30");
    HEX64("F0 OR 3C", "FC");
    HEX64("F0 XOR 3C", "CC");
    PROG("NOT F0", 8, false, 16, "F");
    PROG("NOT 0", 16, false, 16, "FFFF");
    PROG("F0 NAND 3C", 8, false, 16, "CF");
    PROG("F0 NOR 3C", 8, false, 16, "3");
    PROG("F0 XNOR 3C", 8, false, 16, "33");
    /* AND binds tighter than XOR, XOR tighter than OR; arithmetic tighter than all */
    HEX64("1 OR 2 AND 4", "1");
    HEX64("1 XOR 3 AND 2", "3");
    HEX64("8 OR 4 XOR 4", "8");
    HEX64("1 + 1 AND 3", "2");
    HEX64("NOT 0 AND FF", "FF");
    /* words are not mistaken for hex digits, and the other way round */
    HEX64("DEAD AND BEEF", "9EAD");
    HEX64("A AND B", "A");
    HEX64("ADD", "ADD");
    HEX64("(A OR 5) AND C", "C");
}

static void test_programmer_shifts(void)
{
    HEX64("1 << 4", "10");
    HEX64("100 >> 4", "10");
    HEX64("1 << 3F", "8000000000000000");
    HEX64("1 << 40", "0");
    PROG("80 >> 1", 8, false, 16, "40");
    PROG("80 >> 1", 8, true, 16, "C0");               /* a signed word keeps its sign */
    PROG("80 >> 7", 8, true, 16, "FF");
    PROG("80 >> 9", 8, true, 16, "FF");
    PROG("40 >> 9", 8, true, 16, "0");
    PROG("-16 >> 2", 32, true, 10, "-4");
    PROG("-1 >> 63", 64, true, 10, "-1");
    PROG("81 ROL 1", 8, false, 16, "3");
    PROG("81 ROR 1", 8, false, 16, "C0");
    PROG("81 ROL 8", 8, false, 16, "81");
    PROG("81 ROL 9", 8, false, 16, "3");
    PROG("1 ROR 1", 16, false, 16, "8000");
    HEX64("1 ROR 1", "8000000000000000");
    HEX64("8000000000000001 ROL 1", "3");
    HEX64("1 << 1 + 1", "4");                         /* the sum first */
    HEX64("1 << 4 OR 1", "11");
}

static void test_programmer_text(void)
{
    ProgSettings s8 = { 8, true, 10 };
    ProgSettings u16 = { 16, false, 16 };
    ProgSettings u64 = { 64, false, 16 };
    char text[96];

    prog_format(0xFF, &s8, 10, text, sizeof(text));
    CHECK(strcmp(text, "-1") == 0);
    prog_format(0xFF, &s8, 16, text, sizeof(text));
    CHECK(strcmp(text, "FF") == 0);
    prog_format(0xFF, &s8, 8, text, sizeof(text));
    CHECK(strcmp(text, "377") == 0);
    prog_format(0xFF, &s8, 2, text, sizeof(text));
    CHECK(strcmp(text, "11111111") == 0);
    prog_format(0x1FF, &s8, 16, text, sizeof(text));   /* wraps to the word */
    CHECK(strcmp(text, "FF") == 0);
    prog_format(0, &u16, 2, text, sizeof(text));
    CHECK(strcmp(text, "0") == 0);

    prog_format_grouped(0xBEEF, &u16, 16, text, sizeof(text));
    CHECK(strcmp(text, "BEEF") == 0);
    prog_format_grouped(0x1BEEF, &u64, 16, text, sizeof(text));
    CHECK(strcmp(text, "1 BEEF") == 0);
    prog_format_grouped(0x2D, &u16, 2, text, sizeof(text));
    CHECK(strcmp(text, "0010 1101") == 0);
    prog_format_grouped(1234567, &u64, 10, text, sizeof(text));
    CHECK(strcmp(text, "1 234 567") == 0);
    prog_format_grouped(0x80, &s8, 10, text, sizeof(text));
    CHECK(strcmp(text, "-128") == 0);
    prog_format_grouped(01234567, &u64, 8, text, sizeof(text));
    CHECK(strcmp(text, "1 234 567") == 0);
    prog_format_grouped(UINT64_MAX, &u64, 2, text, sizeof(text));
    CHECK(strlen(text) == 64 + 15);

    /* the previous result */
    uint64_t ans = 0x10, value = 0;
    CHECK(prog_evaluate("ans + 1", &u16, &ans, &value) && value == 0x11);
    CHECK(prog_evaluate("ans", &u16, &ans, &value) && value == 0x10);

    CHECK(prog_as_signed(0xFF, 8) == -1);
    CHECK(prog_as_signed(0x7F, 8) == 127);
    CHECK(prog_as_signed(0x8000, 16) == -32768);
    CHECK(prog_as_signed(UINT64_MAX, 64) == -1);
    CHECK(prog_wrap(0x1234, 8) == 0x34);
    CHECK(prog_wrap(UINT64_MAX, 64) == UINT64_MAX);

    /* typing: only digits of the base, and only while the number fits the word */
    CHECK(prog_digit_fits("", 0, &u16, 'F'));
    CHECK(prog_digit_fits("FFF", 3, &u16, 'F'));
    CHECK(!prog_digit_fits("FFFF", 4, &u16, '0'));
    CHECK(prog_digit_fits("FFFF + FFF", 10, &u16, 'F'));
    CHECK(!prog_digit_fits("1", 1, &s8, 'A'));
    CHECK(prog_digit_fits("25", 2, &s8, '5'));
    CHECK(!prog_digit_fits("25", 2, &s8, '6'));
    CHECK(!prog_digit_fits("FFFFFFFFFFFFFFFF", 16, &u64, 'F'));
    CHECK(prog_digit_fits("FFFFFFFFFFFFFFF", 15, &u64, 'F'));
    /* in the middle of a number the whole number counts */
    CHECK(prog_digit_fits("FFF + 1", 0, &u16, '1'));
    CHECK(!prog_digit_fits("FFFF + 1", 2, &u16, '1'));
    CHECK(prog_digit_fits("FFFF + 1", 7, &u16, '1'));
    CHECK(!prog_digit_fits("55", 0, &s8, '3'));        /* 355 does not fit 8 bits */
    CHECK(prog_digit_fits("55", 0, &s8, '2'));         /* 255 does */
    ProgSettings bad = { 12, false, 10 };
    CHECK(!prog_evaluate("1", &bad, NULL, &value));
}

static void test_programmer_editing(void)
{
    char text[32] = "";
    size_t cursor = 0;

    CHECK(prog_text_insert(text, sizeof(text), &cursor, "FF"));
    CHECK(prog_text_insert(text, sizeof(text), &cursor, " AND "));
    CHECK(prog_text_insert(text, sizeof(text), &cursor, "0F"));
    CHECK(strcmp(text, "FF AND 0F") == 0 && cursor == 9);
    CHECK(prog_text_ends_with(text, cursor, "0F") && !prog_text_ends_in_operator(text, cursor));
    CHECK(prog_text_ends_in_operator(text, 7));
    CHECK(!prog_text_ends_in_operator("NOT ", 4));

    /* an operator with its blanks is one unit */
    CHECK(prog_text_left(text, &cursor) && cursor == 8);
    CHECK(prog_text_left(text, &cursor) && cursor == 7);
    CHECK(prog_text_left(text, &cursor) && cursor == 2);     /* over " AND " */
    CHECK(prog_text_right(text, &cursor) && cursor == 7);
    CHECK(prog_text_left(text, &cursor) && cursor == 2);
    CHECK(prog_text_insert(text, sizeof(text), &cursor, "0"));
    CHECK(strcmp(text, "FF0 AND 0F") == 0 && cursor == 3);
    CHECK(prog_text_delete(text, &cursor));                  /* removes " AND " */
    CHECK(strcmp(text, "FF00F") == 0 && cursor == 3);
    CHECK(prog_text_backspace(text, &cursor));
    CHECK(strcmp(text, "FF0F") == 0 && cursor == 2);

    /* "NOT " and "ans" are units too */
    strcpy(text, "NOT ans << 2");
    cursor = strlen(text);
    CHECK(prog_text_left(text, &cursor) && cursor == 11);
    CHECK(prog_text_left(text, &cursor) && cursor == 7);     /* over " << " */
    CHECK(prog_text_left(text, &cursor) && cursor == 4);     /* over "ans" */
    CHECK(prog_text_left(text, &cursor) && cursor == 0);     /* over "NOT " */
    CHECK(!prog_text_left(text, &cursor) && !prog_text_backspace(text, &cursor));
    CHECK(prog_text_delete(text, &cursor));
    CHECK(strcmp(text, "ans << 2") == 0);
    CHECK(prog_text_delete(text, &cursor));
    CHECK(strcmp(text, " << 2") == 0);
    cursor = strlen(text);
    CHECK(!prog_text_right(text, &cursor) && !prog_text_delete(text, &cursor));

    /* a position from outside snaps to the nearest unit boundary */
    strcpy(text, "FF AND 0F");
    prog_text_set_cursor(text, &cursor, 3);  CHECK(cursor == 2);
    prog_text_set_cursor(text, &cursor, 6);  CHECK(cursor == 7);
    prog_text_set_cursor(text, &cursor, 99); CHECK(cursor == 9);
    prog_text_set_cursor(text, &cursor, 1);  CHECK(cursor == 1);

    /* inserting never overflows */
    char small[6] = "1234";
    cursor = 2;
    CHECK(prog_text_insert(small, sizeof(small), &cursor, "5"));
    CHECK(!prog_text_insert(small, sizeof(small), &cursor, "6"));
    CHECK(strcmp(small, "12534") == 0 && cursor == 3);
}

/* ---- History ----------------------------------------------------------- */

static void test_history(void)
{
    static History h;
    history_init(&h);
    CHECK(history_count(&h) == 0);
    CHECK(history_get(&h, 0) == NULL);

    history_add(&h, "2+3", "5", num("5"));
    history_add(&h, "1/3", "0.333333333333", dd_div(num("1"), num("3")));
    CHECK(history_count(&h) == 2);
    CHECK(strcmp(history_get(&h, 0)->expression, "2+3") == 0);
    CHECK(strcmp(history_get(&h, 1)->result, "0.333333333333") == 0);
    /* the value kept is the full one, not the one shown */
    CHECK(dd_compare(dd_mul(history_get(&h, 1)->value, num("3")), num("1")) == 0);

    char line[400];
    history_format_line(history_get(&h, 0), line, sizeof(line));
    CHECK(strcmp(line, "2+3 = 5") == 0);
    char *text = history_to_text(&h);
    CHECK(text && strcmp(text, "2+3 = 5\n1/3 = 0.333333333333\n") == 0);
    free(text);

    /* a full tape drops its oldest entry */
    history_clear(&h);
    for (int i = 0; i < HISTORY_MAX + 5; ++i) {
        char expression[32];
        snprintf(expression, sizeof(expression), "%d+0", i);
        history_add(&h, expression, "x", num("0"));
    }
    CHECK(history_count(&h) == HISTORY_MAX);
    CHECK(strcmp(history_get(&h, 0)->expression, "5+0") == 0);
    snprintf(line, sizeof(line), "%d+0", HISTORY_MAX + 4);
    CHECK(strcmp(history_get(&h, HISTORY_MAX - 1)->expression, line) == 0);
    CHECK(history_get(&h, HISTORY_MAX) == NULL);

    /* overlong text is cut, not overrun */
    char longtext[400];
    memset(longtext, '9', sizeof(longtext) - 1);
    longtext[sizeof(longtext) - 1] = '\0';
    history_clear(&h);
    history_add(&h, longtext, longtext, num("0"));
    CHECK(strlen(history_get(&h, 0)->expression) == HISTORY_TEXT_MAX - 1);
    text = history_to_text(&h);
    CHECK(text != NULL);
    free(text);
    history_clear(&h);
    text = history_to_text(&h);
    CHECK(text && text[0] == '\0');
    free(text);
}

int main(void)
{
    test_arithmetic();
    test_decimal_results();
    test_powers_and_signs();
    test_postfix();
    test_numbers_and_constants();
    test_implied_product();
    test_functions();
    test_trigonometry();
    test_hyperbolics_ignore_angle_unit();
    test_formula_editing();
    test_formula_cursor();
    test_constants();
    test_display_markup();
    test_number_entry_text();
    test_number_text_values();
    test_basic_state();
    test_programmer_arithmetic();
    test_programmer_logic();
    test_programmer_shifts();
    test_programmer_text();
    test_programmer_editing();
    test_history();

    if (failures) {
        fprintf(stderr, "ck_calc_test: %d check(s) failed\n", failures);
        return 1;
    }
    printf("ck_calc_test: all checks passed\n");
    return 0;
}
