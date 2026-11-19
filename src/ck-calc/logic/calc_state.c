#include "calc_state.h"

#include <stdlib.h>
#include <string.h>

void calc_state_init(CalcState *state)
{
    if (!state) return;
    state->stored_value = 0.0;
    state->last_operand = 0.0;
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

double calc_state_current_input(const CalcState *state,
                                const char *display,
                                char decimal_char,
                                char thousands_char,
                                bool show_thousands)
{
    if (!state || !display) return 0.0;
    if (state->error_state) return 0.0;

    char buf[128];
    size_t bpos = 0;
    for (const char *p = display; *p && bpos + 1 < sizeof(buf); ++p) {
        if (show_thousands && *p == thousands_char) continue;
        if (*p == decimal_char && decimal_char != '.') {
            buf[bpos++] = '.';
            continue;
        }
        buf[bpos++] = *p;
    }
    buf[bpos] = '\0';
    return strtod(buf, NULL);
}

bool calc_state_apply_operation(CalcState *state, char op, double rhs, double *out)
{
    if (!state || !out) return false;
    double lhs = state->stored_value;
    double result = lhs;

    switch (op) {
        case '+': result = lhs + rhs; break;
        case '-': result = lhs - rhs; break;
        case '*': result = lhs * rhs; break;
        case '/':
            if (rhs == 0.0) {
                return false;
            }
            result = lhs / rhs;
            break;
        default:
            return false;
    }

    *out = result;
    return true;
}

double calc_state_percent(const CalcState *state, double value)
{
    if (state && state->has_pending_value &&
        (state->pending_op == '+' || state->pending_op == '-')) {
        return state->stored_value * value / 100.0;
    }
    return value / 100.0;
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
