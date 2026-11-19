#ifndef CK_CALC_STATE_H
#define CK_CALC_STATE_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    double stored_value;
    double last_operand;
    char pending_op;
    char last_op;
    bool has_pending_value;
    bool entering_new;
    bool error_state;
} CalcState;

void calc_state_init(CalcState *state);
void calc_state_reset(CalcState *state);
double calc_state_current_input(const CalcState *state,
                                const char *display,
                                char decimal_char,
                                char thousands_char,
                                bool show_thousands);
bool calc_state_apply_operation(CalcState *state, char op, double rhs, double *out);

/* The value the percent key turns `value` into. While an addition or a
 * subtraction is pending it is that percentage of the first operand
 * (200 + 10 % adds 20); otherwise it is the plain hundredth (200 * 10 % is
 * 200 * 0.1). */
double calc_state_percent(const CalcState *state, double value);

/* Rewrite the text of a number being typed or shown so that its integer
 * digits are grouped (or not), without touching anything else: fraction
 * digits including trailing zeros, a trailing decimal character, the sign
 * and an exponent stay exactly as they are. `in` and `out` may not overlap. */
void calc_regroup_number_text(const char *in, char decimal_char, char thousands_char,
                              bool group, char *out, size_t out_size);

#endif /* CK_CALC_STATE_H */
