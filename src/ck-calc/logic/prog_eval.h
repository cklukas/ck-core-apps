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

/* Whether one more digit may be typed at position `at` of the formula:
 * `digit` is valid in the base, and the number it would join or extend
 * there still fits the word. */
bool prog_digit_fits(const char *formula, size_t at, const ProgSettings *settings, char digit);

/* Editing the text of a formula at a cursor. The formula is written with
 * operators as words between blanks ("FF AND 0F", "1 << 4"), "NOT " as a
 * prefix and "ans" for the previous result. The cursor moves, and keys
 * delete, by units: a digit or parenthesis, or one of those as a whole.
 * `text` has room for `size` characters including the terminator; `cursor`
 * is a position 0..strlen(text) between two units. */
bool prog_text_insert(char *text, size_t size, size_t *cursor, const char *piece);
bool prog_text_backspace(char *text, size_t *cursor);      /* the unit before the cursor */
bool prog_text_delete(char *text, const size_t *cursor);   /* the unit after it */
bool prog_text_left(const char *text, size_t *cursor);
bool prog_text_right(const char *text, size_t *cursor);
void prog_text_set_cursor(const char *text, size_t *cursor, size_t pos);   /* nearest unit boundary */

/* Whether the text before `at` ends with `suffix`. */
bool prog_text_ends_with(const char *text, size_t at, const char *suffix);

/* Whether the text before `at` ends with a binary operator: a word between
 * blanks, as opposed to the prefix "NOT ". */
bool prog_text_ends_in_operator(const char *text, size_t at);

#endif /* CK_CALC_PROG_EVAL_H */
