#ifndef CK_CALC_FORMULA_EVAL_H
#define CK_CALC_FORMULA_EVAL_H

#include <stdbool.h>
#include <stddef.h>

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

/* A value in the formula's own notation: 12 significant digits, '.' as the
 * decimal point and an upper-case E before an exponent. */
void formula_format_value(double value, char *out, size_t out_size);
bool formula_evaluate(const FormulaCtx *ctx, double *out_value, TrigMode mode);

#endif /* CK_CALC_FORMULA_EVAL_H */
