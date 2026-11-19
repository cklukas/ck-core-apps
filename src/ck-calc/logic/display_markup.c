#include "display_markup.h"

#include <ctype.h>
#include <string.h>

static bool is_name_char(char c)
{
    return isalpha((unsigned char)c) || isdigit((unsigned char)c);
}

/* The end of the operand that starts at `i`: a signed number, a name, or a
 * parenthesized group, the latter two also as a function call. */
static size_t operand_end(const char *text, size_t i, size_t len, char decimal_char);

/* The end of an exponent that starts at `i`. Powers group from the right,
 * so an exponent that is itself raised to a power takes that power along:
 * in 2^3^2 everything after the first caret is the exponent. */
static size_t exponent_end(const char *text, size_t i, size_t len, char decimal_char)
{
    size_t end = operand_end(text, i, len, decimal_char);
    while (end > i && end < len && text[end] == '^') {
        size_t next = operand_end(text, end + 1, len, decimal_char);
        if (next == end + 1) break;
        end = next;
    }
    return end;
}

static size_t operand_end(const char *text, size_t i, size_t len, char decimal_char)
{
    while (i < len && (text[i] == '+' || text[i] == '-')) i++;
    if (i < len && (isdigit((unsigned char)text[i]) || text[i] == decimal_char)) {
        while (i < len && (isdigit((unsigned char)text[i]) || text[i] == decimal_char)) i++;
        if (i + 1 < len && text[i] == 'E' &&
            (isdigit((unsigned char)text[i + 1]) ||
             ((text[i + 1] == '+' || text[i + 1] == '-') && i + 2 < len && isdigit((unsigned char)text[i + 2])))) {
            i += 2;
            while (i < len && isdigit((unsigned char)text[i])) i++;
        }
        return i;
    }
    if (i < len && isalpha((unsigned char)text[i])) {
        while (i < len && is_name_char(text[i])) i++;
    }
    if (i < len && text[i] == '(') {
        int depth = 0;
        while (i < len) {
            if (text[i] == '(') depth++;
            if (text[i] == ')' && --depth == 0) return i + 1;
            i++;
        }
    }
    return i;
}

void display_markup(const char *text, char decimal_char, DisplayCell *cells)
{
    if (!text || !cells) return;
    size_t len = strlen(text);
    for (size_t i = 0; i < len; ++i) {
        cells[i].glyph = DISPLAY_TEXT;
        cells[i].raised = false;
        cells[i].ch = text[i];
    }
    for (size_t i = 0; i < len; ++i) {
        char c = text[i];
        if (c == '*') {
            cells[i].glyph = DISPLAY_TIMES;
        } else if (c == '/') {
            cells[i].glyph = DISPLAY_DIVIDE;
        } else if (c == '-') {
            cells[i].glyph = DISPLAY_MINUS;
        } else if (c == '^' && !cells[i].raised) {
            /* the caret gives way to a raised exponent, once there is one;
             * an exponent within an exponent keeps its caret */
            size_t end = exponent_end(text, i + 1, len, decimal_char);
            if (end > i + 1) {
                cells[i].glyph = DISPLAY_HIDDEN;
                for (size_t k = i + 1; k < end; ++k) cells[k].raised = true;
            }
        } else if (isalpha((unsigned char)c) && (i == 0 || !isalpha((unsigned char)text[i - 1]))) {
            size_t end = i;
            while (end < len && is_name_char(text[end])) end++;
            size_t n = end - i;
            if (n == 2 && strncmp(text + i, "pi", 2) == 0) {
                cells[i].glyph = DISPLAY_PI;
                cells[i + 1].glyph = DISPLAY_HIDDEN;
            } else if (n == 4 && strncmp(text + i, "sqrt", 4) == 0 && text[end] == '(') {
                cells[i].glyph = DISPLAY_RADICAL;
                cells[i + 1].glyph = cells[i + 2].glyph = cells[i + 3].glyph = DISPLAY_HIDDEN;
            } else if (n == 4 && strncmp(text + i, "cbrt", 4) == 0 && text[end] == '(') {
                /* a small 3 in the crook of the radical */
                cells[i].ch = '3';
                cells[i].raised = true;
                cells[i + 1].glyph = DISPLAY_RADICAL;
                cells[i + 2].glyph = cells[i + 3].glyph = DISPLAY_HIDDEN;
            }
            i = end - 1;
        }
    }
}
