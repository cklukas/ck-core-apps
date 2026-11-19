#ifndef CK_CALC_FORMULA_EVAL_H
#define CK_CALC_FORMULA_EVAL_H

#include <stdbool.h>
#include <stddef.h>

#include "ddnum.h"
#include "trig_mode.h"

typedef struct {
    char buffer[512];
    size_t len;
} FormulaCtx;

void formula_init(FormulaCtx *ctx);
void formula_clear(FormulaCtx *ctx);
const char *formula_text(const FormulaCtx *ctx);
bool formula_is_empty(const FormulaCtx *ctx);
bool formula_append_char(FormulaCtx *ctx, char c);
bool formula_append_str(FormulaCtx *ctx, const char *str);
bool formula_backspace(FormulaCtx *ctx);

/* Put text around the whole formula, e.g. "1/(" and ")". False if it would not fit. */
bool formula_wrap(FormulaCtx *ctx, const char *prefix, const char *suffix);

/* Negate the whole formula as "-(...)"; a formula already of that form is unwrapped. */
bool formula_toggle_sign(FormulaCtx *ctx);

/* Evaluate the formula. `ans`, if given, is the value of the constant "ans":
 * the result of the previous formula, at its full precision. False if the
 * formula is incomplete or has no value (division by zero, a root of a
 * negative number, overflow). */
bool formula_evaluate(const FormulaCtx *ctx, DD *out_value, TrigMode mode, const DD *ans);

#endif /* CK_CALC_FORMULA_EVAL_H */
