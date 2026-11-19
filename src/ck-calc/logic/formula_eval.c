#include "formula_eval.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

/* Grammar, loosest binding first:
 *   expression := term (('+' | '-') term)*
 *   term       := unary (('*' | '/') unary | implied-product)*
 *   unary      := ('+' | '-') unary | power
 *   power      := postfix ('^' unary)?
 *   postfix    := primary ('!' | '%')*
 *   primary    := number | constant | function '(' expression ')' | '(' expression ')'
 * So -2^2 is -(2^2), 2^-3 is allowed, and 2^3^2 is 2^(3^2). A value followed
 * directly by a parenthesis, a constant or a function is an implied product:
 * 2pi, 3(4+1), 2sin(1).
 *
 * A number is digits with an optional fraction and an optional exponent
 * written with an upper-case E ("1.5E-3"). A lower-case e is the constant,
 * so "2e+3" means 2*e + 3 and never two thousand. The constants are pi, e,
 * ans (the result of the previous formula) and the values the user has
 * stored under a name. */

typedef struct {
    const char *p;
    TrigMode    mode;
    const DD   *ans;
    const ConstantTable *constants;
    bool        ok;
} Parser;

static DD parse_expression(Parser *ps);
static DD parse_unary(Parser *ps);

static const DD ZERO = { 0.0, 0.0 };

static DD fail(Parser *ps)
{
    ps->ok = false;
    return ZERO;
}

/* A step that has no real result ends the evaluation. */
static DD checked(Parser *ps, DD value)
{
    if (!dd_is_finite(value)) return fail(ps);
    return value;
}

static void skip_spaces(Parser *ps)
{
    while (*ps->p && isspace((unsigned char)*ps->p)) ps->p++;
}

static DD num(double value)
{
    return dd_from_double(value);
}

static DD angle_to_radians(DD value, TrigMode mode)
{
    switch (mode) {
        case TRIG_MODE_DEG:  return dd_div(dd_mul(value, dd_pi()), num(180.0));
        case TRIG_MODE_GRAD: return dd_div(dd_mul(value, dd_pi()), num(200.0));
        case TRIG_MODE_TURN: return dd_mul(value, dd_mul(dd_pi(), num(2.0)));
        case TRIG_MODE_RAD:
        default:             return value;
    }
}

static DD radians_to_mode(DD value, TrigMode mode)
{
    switch (mode) {
        case TRIG_MODE_DEG:  return dd_div(dd_mul(value, num(180.0)), dd_pi());
        case TRIG_MODE_GRAD: return dd_div(dd_mul(value, num(200.0)), dd_pi());
        case TRIG_MODE_TURN: return dd_div(value, dd_mul(dd_pi(), num(2.0)));
        case TRIG_MODE_RAD:
        default:             return value;
    }
}

/* sin, cos and tan of an angle that is a multiple of a quarter turn only up
 * to rounding come out as a few 1E-32 instead of zero. Anything below the
 * rounding error of the angle itself is that noise, not a result. */
static DD trig_clean(DD result, DD radians)
{
    double size = fabs(radians.hi) > 1.0 ? fabs(radians.hi) : 1.0;
    return fabs(result.hi) < 1e-29 * size ? ZERO : result;
}

/* An inverse function in degrees, grads or turns should give 30 for
 * asin(0.5), not 30 less a rounding error: a result within rounding of a
 * short decimal number is that number. */
static DD angle_clean(DD value)
{
    DD scaled = dd_mul(value, num(1e6));
    DD nearest = dd_round(scaled);
    if (fabs(dd_sub(scaled, nearest).hi) < 1e-22 * (fabs(scaled.hi) > 1.0 ? fabs(scaled.hi) : 1.0)) {
        return dd_div(nearest, num(1e6));
    }
    return value;
}

static DD apply_function(Parser *ps, const char *name, DD arg)
{
    TrigMode mode = ps->mode;
    DD result;
    if (strcmp(name, "sqrt") == 0) {
        result = dd_sqrt(arg);
    } else if (strcmp(name, "cbrt") == 0) {
        result = dd_cbrt(arg);
    } else if (strcmp(name, "ln") == 0) {
        result = dd_log(arg);
    } else if (strcmp(name, "log10") == 0 || strcmp(name, "log") == 0) {
        result = dd_log10(arg);
    } else if (strcmp(name, "log2") == 0) {
        result = dd_log2(arg);
    } else if (strcmp(name, "exp") == 0) {
        result = dd_exp(arg);
    } else if (strcmp(name, "sin") == 0) {
        DD r = angle_to_radians(arg, mode);
        result = trig_clean(dd_sin(r), r);
    } else if (strcmp(name, "cos") == 0) {
        DD r = angle_to_radians(arg, mode);
        result = trig_clean(dd_cos(r), r);
    } else if (strcmp(name, "tan") == 0) {
        DD r = angle_to_radians(arg, mode);
        DD c = trig_clean(dd_cos(r), r);
        if (dd_is_zero(c)) return fail(ps);          /* a pole: no value */
        result = dd_div(trig_clean(dd_sin(r), r), c);
    } else if (strcmp(name, "asin") == 0) {
        result = radians_to_mode(dd_asin(arg), mode);
        if (mode != TRIG_MODE_RAD && dd_is_finite(result)) result = angle_clean(result);
    } else if (strcmp(name, "acos") == 0) {
        result = radians_to_mode(dd_acos(arg), mode);
        if (mode != TRIG_MODE_RAD && dd_is_finite(result)) result = angle_clean(result);
    } else if (strcmp(name, "atan") == 0) {
        result = radians_to_mode(dd_atan(arg), mode);
        if (mode != TRIG_MODE_RAD && dd_is_finite(result)) result = angle_clean(result);
    } else if (strcmp(name, "sinh") == 0) {
        result = dd_sinh(arg);                       /* hyperbolic arguments are not angles */
    } else if (strcmp(name, "cosh") == 0) {
        result = dd_cosh(arg);
    } else if (strcmp(name, "tanh") == 0) {
        result = dd_tanh(arg);
    } else if (strcmp(name, "asinh") == 0) {
        result = dd_asinh(arg);
    } else if (strcmp(name, "acosh") == 0) {
        result = dd_acosh(arg);
    } else if (strcmp(name, "atanh") == 0) {
        result = dd_atanh(arg);
    } else {
        return fail(ps);
    }
    return checked(ps, result);
}

static bool read_identifier(Parser *ps, char *out, size_t out_size)
{
    const char *p = ps->p;
    size_t len = 0;
    if (!isalpha((unsigned char)*p)) return false;
    while (*p && (isalpha((unsigned char)*p) || isdigit((unsigned char)*p) || *p == '_')) {
        if (len + 1 < out_size) out[len++] = *p;
        p++;
    }
    out[len] = '\0';
    ps->p = p;
    return true;
}

static DD parse_primary(Parser *ps)
{
    skip_spaces(ps);
    if (!*ps->p) return fail(ps);
    if (*ps->p == '(') {
        ps->p++;
        DD value = parse_expression(ps);
        skip_spaces(ps);
        if (*ps->p != ')') return fail(ps);
        ps->p++;
        return value;
    }
    if (isalpha((unsigned char)*ps->p)) {
        char ident[32];
        if (!read_identifier(ps, ident, sizeof(ident))) return fail(ps);
        skip_spaces(ps);
        if (*ps->p == '(') {
            ps->p++;
            DD arg = parse_expression(ps);
            skip_spaces(ps);
            if (*ps->p != ')') return fail(ps);
            ps->p++;
            if (!ps->ok) return ZERO;
            return apply_function(ps, ident, arg);
        }
        if (strcmp(ident, "pi") == 0) return dd_pi();
        if (strcmp(ident, "e") == 0) return dd_e();
        if (strcmp(ident, "ans") == 0 && ps->ans) return *ps->ans;
        const Constant *stored = constants_find(ps->constants, ident);
        if (stored) return stored->value;
        return fail(ps);
    }
    DD value;
    size_t used = dd_parse(ps->p, &value);
    if (used == 0) return fail(ps);
    ps->p += used;
    return checked(ps, value);
}

static DD parse_postfix(Parser *ps)
{
    DD value = parse_primary(ps);
    while (ps->ok) {
        skip_spaces(ps);
        if (*ps->p == '!') {
            ps->p++;
            value = checked(ps, dd_factorial(value));
        } else if (*ps->p == '%') {
            ps->p++;
            value = dd_div(value, num(100.0));
        } else {
            break;
        }
    }
    return value;
}

static DD parse_power(Parser *ps)
{
    DD base = parse_postfix(ps);
    if (!ps->ok) return ZERO;
    skip_spaces(ps);
    if (*ps->p == '^') {
        ps->p++;
        DD exponent = parse_unary(ps);
        if (!ps->ok) return ZERO;
        base = checked(ps, dd_pow(base, exponent));
    }
    return base;
}

static DD parse_unary(Parser *ps)
{
    skip_spaces(ps);
    if (*ps->p == '+' || *ps->p == '-') {
        char sign = *ps->p++;
        DD value = parse_unary(ps);
        return (sign == '-') ? dd_neg(value) : value;
    }
    return parse_power(ps);
}

static DD parse_term(Parser *ps)
{
    DD value = parse_unary(ps);
    while (ps->ok) {
        skip_spaces(ps);
        char op = *ps->p;
        if (op == '(' || isalpha((unsigned char)op)) {
            DD rhs = parse_power(ps);                /* implied product */
            if (!ps->ok) break;
            value = checked(ps, dd_mul(value, rhs));
            continue;
        }
        if (op != '*' && op != '/') break;
        ps->p++;
        DD rhs = parse_unary(ps);
        if (!ps->ok) break;
        if (op == '*') {
            value = checked(ps, dd_mul(value, rhs));
        } else {
            if (dd_is_zero(rhs)) return fail(ps);
            value = checked(ps, dd_div(value, rhs));
        }
    }
    return value;
}

static DD parse_expression(Parser *ps)
{
    DD value = parse_term(ps);
    while (ps->ok) {
        skip_spaces(ps);
        char op = *ps->p;
        if (op != '+' && op != '-') break;
        ps->p++;
        DD rhs = parse_term(ps);
        if (!ps->ok) break;
        value = checked(ps, dd_sum(value, op == '+' ? rhs : dd_neg(rhs)));
    }
    return value;
}

void formula_init(FormulaCtx *ctx)
{
    if (!ctx) return;
    ctx->len = 0;
    ctx->cursor = 0;
    ctx->buffer[0] = '\0';
}

void formula_clear(FormulaCtx *ctx)
{
    formula_init(ctx);
}

const char *formula_text(const FormulaCtx *ctx)
{
    if (!ctx) return "";
    return ctx->buffer;
}

bool formula_is_empty(const FormulaCtx *ctx)
{
    if (!ctx) return true;
    return ctx->len == 0;
}

size_t formula_cursor(const FormulaCtx *ctx)
{
    return ctx ? ctx->cursor : 0;
}

bool formula_insert_str(FormulaCtx *ctx, const char *str)
{
    if (!ctx || !str) return false;
    size_t add = strlen(str);
    if (ctx->len + add >= sizeof(ctx->buffer)) return false;
    memmove(ctx->buffer + ctx->cursor + add, ctx->buffer + ctx->cursor, ctx->len - ctx->cursor + 1);
    memcpy(ctx->buffer + ctx->cursor, str, add);
    ctx->len += add;
    ctx->cursor += add;
    return true;
}

bool formula_insert_char(FormulaCtx *ctx, char c)
{
    char text[2] = { c, '\0' };
    return formula_insert_str(ctx, text);
}

bool formula_append_char(FormulaCtx *ctx, char c)
{
    if (!ctx) return false;
    ctx->cursor = ctx->len;
    return formula_insert_char(ctx, c);
}

bool formula_append_str(FormulaCtx *ctx, const char *str)
{
    if (!ctx) return false;
    ctx->cursor = ctx->len;
    return formula_insert_str(ctx, str);
}

/* The cursor moves, and keys delete, by units: one character, except that
 * a function name with its parenthesis ("sin(") and the names "ans" and
 * "pi" are each one unit, as the keys enter them. */

static bool is_name_char(char c)
{
    return isalpha((unsigned char)c) || isdigit((unsigned char)c);
}

static bool is_whole_name(const char *start, size_t len)
{
    return (len == 3 && strncmp(start, "ans", 3) == 0) || (len == 2 && strncmp(start, "pi", 2) == 0);
}

/* The length of the unit that ends at `pos`. */
static size_t unit_before(const FormulaCtx *ctx, size_t pos)
{
    if (pos == 0) return 0;
    const char *b = ctx->buffer;
    size_t end = (b[pos - 1] == '(') ? pos - 1 : pos;      /* where a name would end */
    size_t start = end;
    while (start > 0 && is_name_char(b[start - 1])) start--;
    while (start < end && isdigit((unsigned char)b[start])) start++;   /* "2sin(": the 2 is a number */
    if (start < end) {
        if (end < pos) return pos - start;                 /* name and parenthesis */
        if (!is_name_char(b[pos]) && is_whole_name(b + start, end - start)) return end - start;
    }
    return 1;
}

/* The length of the unit that starts at `pos`. */
static size_t unit_after(const FormulaCtx *ctx, size_t pos)
{
    if (pos >= ctx->len) return 0;
    const char *b = ctx->buffer;
    if (isalpha((unsigned char)b[pos]) && (pos == 0 || !isalpha((unsigned char)b[pos - 1]))) {
        size_t end = pos;
        while (end < ctx->len && is_name_char(b[end])) end++;
        if (b[end] == '(') return end - pos + 1;
        if (is_whole_name(b + pos, end - pos)) return end - pos;
    }
    return 1;
}

bool formula_backspace(FormulaCtx *ctx)
{
    if (!ctx) return false;
    size_t n = unit_before(ctx, ctx->cursor);
    if (n == 0) return false;
    memmove(ctx->buffer + ctx->cursor - n, ctx->buffer + ctx->cursor, ctx->len - ctx->cursor + 1);
    ctx->len -= n;
    ctx->cursor -= n;
    return true;
}

bool formula_delete(FormulaCtx *ctx)
{
    if (!ctx) return false;
    size_t n = unit_after(ctx, ctx->cursor);
    if (n == 0) return false;
    memmove(ctx->buffer + ctx->cursor, ctx->buffer + ctx->cursor + n, ctx->len - ctx->cursor - n + 1);
    ctx->len -= n;
    return true;
}

bool formula_cursor_left(FormulaCtx *ctx)
{
    if (!ctx) return false;
    size_t n = unit_before(ctx, ctx->cursor);
    ctx->cursor -= n;
    return n > 0;
}

bool formula_cursor_right(FormulaCtx *ctx)
{
    if (!ctx) return false;
    size_t n = unit_after(ctx, ctx->cursor);
    ctx->cursor += n;
    return n > 0;
}

void formula_cursor_home(FormulaCtx *ctx)
{
    if (ctx) ctx->cursor = 0;
}

void formula_cursor_end(FormulaCtx *ctx)
{
    if (ctx) ctx->cursor = ctx->len;
}

void formula_set_cursor(FormulaCtx *ctx, size_t pos)
{
    if (!ctx) return;
    if (pos > ctx->len) pos = ctx->len;
    /* walk the units from the start and stop at the boundary nearest to pos */
    size_t at = 0;
    while (at < pos) {
        size_t n = unit_after(ctx, at);
        if (n == 0) break;
        if (at + n > pos) {
            if (pos - at >= at + n - pos) at += n;
            break;
        }
        at += n;
    }
    ctx->cursor = at;
}

bool formula_wrap(FormulaCtx *ctx, const char *prefix, const char *suffix)
{
    if (!ctx || !prefix || !suffix) return false;
    size_t pre = strlen(prefix);
    size_t suf = strlen(suffix);
    if (ctx->len + pre + suf >= sizeof(ctx->buffer)) return false;
    memmove(ctx->buffer + pre, ctx->buffer, ctx->len);
    memcpy(ctx->buffer, prefix, pre);
    memcpy(ctx->buffer + pre + ctx->len, suffix, suf);
    ctx->len += pre + suf;
    ctx->buffer[ctx->len] = '\0';
    ctx->cursor = ctx->len;
    return true;
}
/* True when the text is "-(" ... ")" with that parenthesis closing at the very end. */
static bool is_negated_group(const FormulaCtx *ctx)
{
    if (ctx->len < 3 || ctx->buffer[0] != '-' || ctx->buffer[1] != '(' ||
        ctx->buffer[ctx->len - 1] != ')') {
        return false;
    }
    int depth = 0;
    for (size_t i = 1; i < ctx->len; ++i) {
        if (ctx->buffer[i] == '(') depth++;
        if (ctx->buffer[i] == ')' && --depth == 0) return i == ctx->len - 1;
    }
    return false;
}
bool formula_toggle_sign(FormulaCtx *ctx)
{
    if (!ctx || ctx->len == 0) return false;
    if (is_negated_group(ctx)) {
        memmove(ctx->buffer, ctx->buffer + 2, ctx->len - 3);
        ctx->len -= 3;
        ctx->buffer[ctx->len] = '\0';
        ctx->cursor = ctx->len;
        return true;
    }
    return formula_wrap(ctx, "-(", ")");
}
bool formula_evaluate(const FormulaCtx *ctx, DD *out_value, TrigMode mode,
                      const DD *ans, const ConstantTable *constants)
{
    if (!ctx || !out_value) return false;
    if (ctx->len == 0) return false;
    Parser ps = { ctx->buffer, mode, ans, constants, true };
    DD value = parse_expression(&ps);
    skip_spaces(&ps);
    if (!ps.ok || *ps.p != '\0' || !dd_is_finite(value)) return false;
    *out_value = value;
    return true;
}
