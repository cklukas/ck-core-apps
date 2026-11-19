#ifndef CK_CALC_STATE_H
#define CK_CALC_STATE_H

#include <stdbool.h>
#include <stddef.h>

#include "ddnum.h"

/* The state of the Basic mode: an immediate-execution calculator that
 * applies each operator to the running value as soon as the next one, or
 * the equals key, is pressed. */
typedef struct {
    DD stored_value;
    DD last_operand;
    char pending_op;
    char last_op;
    bool has_pending_value;
    bool entering_new;
    bool error_state;
} CalcState;

void calc_state_init(CalcState *state);
void calc_state_reset(CalcState *state);

/* stored_value <op> rhs for + - * /. False if there is no result:
 * a division by zero, an overflow, an unknown operator. */
bool calc_state_apply_operation(const CalcState *state, char op, DD rhs, DD *out);

/* The value the percent key turns `value` into. While an addition or a
 * subtraction is pending it is that percentage of the first operand
 * (200 + 10 % adds 20); otherwise it is the plain hundredth (200 * 10 % is
 * 200 * 0.1). */
DD calc_state_percent(const CalcState *state, DD value);

/* Rewrite the text of a number being typed or shown so that its integer
 * digits are grouped (or not), without touching anything else: fraction
 * digits including trailing zeros, a trailing decimal character, the sign
 * and an exponent stay exactly as they are. `in` and `out` may not overlap. */
void calc_regroup_number_text(const char *in, char decimal_char, char thousands_char,
                              bool group, char *out, size_t out_size);

/* The value of a number as the display writes it: with the given decimal
 * character, with or without grouping, with an optional sign and exponent.
 * Text that is not a number ("Error", an empty string) gives false. */
bool calc_parse_number_text(const char *text, char decimal_char, char thousands_char, DD *out);

/* A value as the display writes it: dd_format() with the decimal character
 * exchanged and the integer digits grouped if asked for. */
void calc_format_number_text(DD value, DDNotation notation, int digits,
                             char decimal_char, char thousands_char, bool group,
                             char *out, size_t out_size);

#endif /* CK_CALC_STATE_H */
