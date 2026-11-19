#include "calc_state.h"

#include <string.h>

void calc_state_init(CalcState *state)
{
    if (!state) return;
    state->stored_value = dd_from_double(0.0);
    state->last_operand = dd_from_double(0.0);
    state->pending_op = 0;
    state->last_op = 0;
    state->has_pending_value = false;
    state->entering_new = true;
    state->error_state = false;
}

void calc_state_reset(CalcState *state)
{
    calc_state_init(state);
}

bool calc_state_apply_operation(const CalcState *state, char op, DD rhs, DD *out)
{
    if (!state || !out) return false;
    DD lhs = state->stored_value;
    DD result;
    switch (op) {
        case '+': result = dd_sum(lhs, rhs); break;
        case '-': result = dd_sum(lhs, dd_neg(rhs)); break;
        case '*': result = dd_mul(lhs, rhs); break;
        case '/':
            if (dd_is_zero(rhs)) return false;
            result = dd_div(lhs, rhs);
            break;
        default:
            return false;
    }
    if (!dd_is_finite(result)) return false;
    *out = result;
    return true;
}

DD calc_state_percent(const CalcState *state, DD value)
{
    DD hundred = dd_from_double(100.0);
    if (state && state->has_pending_value &&
        (state->pending_op == '+' || state->pending_op == '-')) {
        return dd_div(dd_mul(state->stored_value, value), hundred);
    }
    return dd_div(value, hundred);
}

void calc_regroup_number_text(const char *in, char decimal_char, char thousands_char,
                              bool group, char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!in) return;

    char digits[128];
    size_t ndigits = 0;
    const char *p = in;
    size_t pos = 0;
    if (*p == '-' || *p == '+') {
        if (pos + 1 < out_size) out[pos++] = *p;
        p++;
    }
    /* integer digits, dropping any grouping already present */
    while (*p && *p != decimal_char && *p != 'E' && *p != 'e') {
        if (*p != thousands_char && ndigits + 1 < sizeof(digits)) {
            digits[ndigits++] = *p;
        }
        p++;
    }
    for (size_t i = 0; i < ndigits && pos + 1 < out_size; ++i) {
        out[pos++] = digits[i];
        size_t left = ndigits - 1 - i;
        if (group && left > 0 && left % 3 == 0 && pos + 1 < out_size) {
            out[pos++] = thousands_char;
        }
    }
    /* fraction and exponent, verbatim */
    while (*p && pos + 1 < out_size) {
        out[pos++] = *p++;
    }
    out[pos] = '\0';
}

bool calc_parse_number_text(const char *text, char decimal_char, char thousands_char, DD *out)
{
    if (!text || !out) return false;
    char plain[160];
    size_t pos = 0;
    const char *p = text;
    bool negative = false;
    if (*p == '-' || *p == '+') {
        negative = (*p == '-');
        p++;
    }
    bool in_exponent = false;
    for (; *p && pos + 1 < sizeof(plain); ++p) {
        if (*p == 'E') in_exponent = true;
        if (!in_exponent && *p == thousands_char) continue;
        plain[pos++] = (!in_exponent && *p == decimal_char) ? '.' : *p;
    }
    plain[pos] = '\0';
    DD value;
    size_t used = dd_parse(plain, &value);
    if (used == 0 || plain[used] != '\0') return false;
    *out = negative ? dd_neg(value) : value;
    return true;
}

void calc_format_number_text(DD value, DDNotation notation, int digits,
                             char decimal_char, char thousands_char, bool group,
                             char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    char plain[128];
    dd_format(value, notation, digits, plain, sizeof(plain));
    if (!dd_is_finite(value)) {
        strncpy(out, plain, out_size - 1);
        out[out_size - 1] = '\0';
        return;
    }
    if (decimal_char != '.') {
        for (char *p = plain; *p && *p != 'E'; ++p) {
            if (*p == '.') *p = decimal_char;
        }
    }
    calc_regroup_number_text(plain, decimal_char, thousands_char, group, out, out_size);
}
