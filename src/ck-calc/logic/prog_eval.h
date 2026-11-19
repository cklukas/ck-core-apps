#ifndef CK_CALC_PROG_EVAL_H
#define CK_CALC_PROG_EVAL_H

/* Integer arithmetic of the Programmer mode: values are words of 8, 16, 32
 * or 64 bits, read as signed (two's complement) or unsigned numbers, and
 * written in base 2, 8, 10 or 16. Every result wraps to the word size, as
 * it would in a machine register. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int  bits;        /* 8, 16, 32 or 64 */
    bool is_signed;
    int  base;        /* 2, 8, 10 or 16: the base numbers are typed and shown in */
} ProgSettings;

/* The low `bits` bits of a value. */
uint64_t prog_wrap(uint64_t value, int bits);

/* A word read as a two's-complement number of `bits` bits. */
int64_t prog_as_signed(uint64_t value, int bits);

/* Evaluate a formula. Numbers are written in settings->base (digits above 9
 * as upper-case A-F). Operators, loosest binding first:
 *   OR NOR | XOR XNOR | AND NAND | << >> ROL ROR | + - | * / MOD | unary - + NOT
 * with parentheses, and "ans" for the previous result. >> keeps the sign of
 * a signed word; / and MOD follow the signedness. False if the formula is
 * incomplete, a number does not fit in 64 bits, or it divides by zero. */
bool prog_evaluate(const char *formula, const ProgSettings *settings,
                   const uint64_t *ans, uint64_t *out);

/* Write a word in the given base, without grouping: a signed word in base
 * 10 with its sign, everything else as the bit pattern. prog_evaluate()
 * reads the text back when `base` is the settings' base. */
void prog_format(uint64_t value, const ProgSettings *settings, int base,
                 char *out, size_t out_size);

/* The same for reading: digits in groups of four (base 2 and 16) or three
 * (base 8 and 10), separated by spaces; base 2 padded to whole groups. */
void prog_format_grouped(uint64_t value, const ProgSettings *settings, int base,
                         char *out, size_t out_size);

/* Whether one more digit may be typed: `digit` is valid in the base and the
 * number at the end of `formula` would still fit the word with it. */
bool prog_digit_fits(const char *formula, const ProgSettings *settings, char digit);

#endif /* CK_CALC_PROG_EVAL_H */
