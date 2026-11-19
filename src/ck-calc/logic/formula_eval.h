#ifndef CK_CALC_FORMULA_EVAL_H
#define CK_CALC_FORMULA_EVAL_H

#include <stdbool.h>
#include <stddef.h>

#include "constants.h"
#include "ddnum.h"
#include "trig_mode.h"

typedef struct {
    char buffer[512];
    size_t len;
    size_t cursor;      /* where typing goes: 0..len, always between two units */
} FormulaCtx;

void formula_init(FormulaCtx *ctx);
void formula_clear(FormulaCtx *ctx);
const char *formula_text(const FormulaCtx *ctx);
bool formula_is_empty(const FormulaCtx *ctx);
/* Editing happens at the cursor. It moves, and keys delete, by units: one
 * character, except that a function name with its parenthesis ("sin(") and
 * the names "ans" and "pi" are each one unit. */
size_t formula_cursor(const FormulaCtx *ctx);
bool formula_insert_char(FormulaCtx *ctx, char c);
bool formula_insert_str(FormulaCtx *ctx, const char *str);
bool formula_backspace(FormulaCtx *ctx);          /* the unit before the cursor */
bool formula_delete(FormulaCtx *ctx);             /* the unit after it */
bool formula_cursor_left(FormulaCtx *ctx);
bool formula_cursor_right(FormulaCtx *ctx);
void formula_cursor_home(FormulaCtx *ctx);
void formula_cursor_end(FormulaCtx *ctx);
void formula_set_cursor(FormulaCtx *ctx, size_t pos);   /* the unit boundary nearest to pos */

/* Insert at the end, moving the cursor there. */
bool formula_append_char(FormulaCtx *ctx, char c);
bool formula_append_str(FormulaCtx *ctx, const char *str);

/* Put text around the whole formula, e.g. "1/(" and ")". False if it would not fit. */
bool formula_wrap(FormulaCtx *ctx, const char *prefix, const char *suffix);

/* Negate the whole formula as "-(...)"; a formula already of that form is unwrapped. */
bool formula_toggle_sign(FormulaCtx *ctx);

/* Evaluate the formula. `ans`, if given, is the value of the constant "ans":
 * the result of the previous formula, at its full precision. `constants`,
 * if given, are the values stored under names. False if the formula is
 * incomplete or has no value (division by zero, a root of a negative
 * number, overflow, an unknown name). */
bool formula_evaluate(const FormulaCtx *ctx, DD *out_value, TrigMode mode,
                      const DD *ans, const ConstantTable *constants);

#endif /* CK_CALC_FORMULA_EVAL_H */
