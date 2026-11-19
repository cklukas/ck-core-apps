#include "prog_eval.h"

#include <ctype.h>
#include <string.h>

typedef struct {
    const char         *p;
    const ProgSettings *set;
    const uint64_t     *ans;
    bool                ok;
} Parser;

uint64_t prog_wrap(uint64_t value, int bits)
{
    if (bits >= 64) return value;
    return value & (((uint64_t)1 << bits) - 1);
}

int64_t prog_as_signed(uint64_t value, int bits)
{
    value = prog_wrap(value, bits);
    if (bits < 64 && (value & ((uint64_t)1 << (bits - 1)))) {
        value |= ~(((uint64_t)1 << bits) - 1);      /* extend the sign */
    }
    return (int64_t)value;
}

static int digit_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void skip_spaces(Parser *ps)
{
    while (*ps->p == ' ') ps->p++;
}

static uint64_t fail(Parser *ps)
{
    ps->ok = false;
    return 0;
}

/* The operator word at the cursor, if it is `word`; consumed when it matches. */
static bool take_word(Parser *ps, const char *word)
{
    skip_spaces(ps);
    size_t len = strlen(word);
    if (strncmp(ps->p, word, len) != 0) return false;
    /* "AND" must not match the start of a longer word */
    if (isalpha((unsigned char)word[0]) && isalnum((unsigned char)ps->p[len])) return false;
    ps->p += len;
    return true;
}

static uint64_t parse_or(Parser *ps);

static uint64_t parse_primary(Parser *ps)
{
    skip_spaces(ps);
    if (*ps->p == '(') {
        ps->p++;
        uint64_t value = parse_or(ps);
        skip_spaces(ps);
        if (*ps->p != ')') return fail(ps);
        ps->p++;
        return value;
    }
    if (strncmp(ps->p, "ans", 3) == 0 && !isalnum((unsigned char)ps->p[3])) {
        if (!ps->ans) return fail(ps);
        ps->p += 3;
        return prog_wrap(*ps->ans, ps->set->bits);
    }
    int base = ps->set->base;
    int d = digit_value(*ps->p);
    if (d < 0 || d >= base) return fail(ps);
    uint64_t value = 0;
    while ((d = digit_value(*ps->p)) >= 0) {
        if (d >= base) return fail(ps);
        if (value > (UINT64_MAX - (uint64_t)d) / (uint64_t)base) return fail(ps);   /* over 64 bits */
        value = value * (uint64_t)base + (uint64_t)d;
        ps->p++;
    }
    return prog_wrap(value, ps->set->bits);
}

static uint64_t parse_unary(Parser *ps)
{
    skip_spaces(ps);
    if (*ps->p == '-') {
        ps->p++;
        return prog_wrap((uint64_t)0 - parse_unary(ps), ps->set->bits);
    }
    if (*ps->p == '+') {
        ps->p++;
        return parse_unary(ps);
    }
    if (take_word(ps, "NOT")) {
        return prog_wrap(~parse_unary(ps), ps->set->bits);
    }
    return parse_primary(ps);
}

static uint64_t parse_product(Parser *ps)
{
    uint64_t value = parse_unary(ps);
    int bits = ps->set->bits;
    while (ps->ok) {
        skip_spaces(ps);
        char op = 0;
        if (*ps->p == '*' || *ps->p == '/') {
            op = *ps->p++;
        } else if (take_word(ps, "MOD")) {
            op = '%';
        } else {
            break;
        }
        uint64_t rhs = parse_unary(ps);
        if (!ps->ok) break;
        if (op == '*') {
            value = prog_wrap(value * rhs, bits);
            continue;
        }
        if (rhs == 0) return fail(ps);
        if (ps->set->is_signed) {
            int64_t a = prog_as_signed(value, bits);
            int64_t b = prog_as_signed(rhs, bits);
            if (b == -1) {
                /* the one signed division that overflows wraps, like the machine word would */
                value = prog_wrap(op == '/' ? (uint64_t)0 - (uint64_t)a : 0, bits);
            } else {
                value = prog_wrap((uint64_t)(op == '/' ? a / b : a % b), bits);
            }
        } else {
            value = (op == '/') ? value / rhs : value % rhs;
        }
    }
    return value;
}

static uint64_t parse_sum(Parser *ps)
{
    uint64_t value = parse_product(ps);
    while (ps->ok) {
        skip_spaces(ps);
        char op = *ps->p;
        if (op != '+' && op != '-') break;
        ps->p++;
        uint64_t rhs = parse_product(ps);
        if (!ps->ok) break;
        value = prog_wrap(op == '+' ? value + rhs : value - rhs, ps->set->bits);
    }
    return value;
}

static uint64_t rotate_left(uint64_t value, unsigned count, int bits)
{
    count %= (unsigned)bits;
    if (count == 0) return value;
    return prog_wrap((value << count) | (value >> ((unsigned)bits - count)), bits);
}

static uint64_t parse_shift(Parser *ps)
{
    uint64_t value = parse_sum(ps);
    int bits = ps->set->bits;
    while (ps->ok) {
        int op;
        if (take_word(ps, "<<")) op = 0;
        else if (take_word(ps, ">>")) op = 1;
        else if (take_word(ps, "ROL")) op = 2;
        else if (take_word(ps, "ROR")) op = 3;
        else break;
        uint64_t rhs = parse_sum(ps);
        if (!ps->ok) break;
        switch (op) {
            case 0:
                value = (rhs >= (uint64_t)bits) ? 0 : prog_wrap(value << rhs, bits);
                break;
            case 1:
                if (ps->set->is_signed) {
                    int64_t s = prog_as_signed(value, bits);
                    bool negative = s < 0;
                    if (rhs >= (uint64_t)bits) {
                        value = negative ? prog_wrap(~(uint64_t)0, bits) : 0;
                    } else if (rhs > 0) {
                        uint64_t shifted = (uint64_t)s >> rhs;
                        if (negative) shifted |= ~(uint64_t)0 << (64 - rhs);   /* keep the sign */
                        value = prog_wrap(shifted, bits);
                    }
                } else {
                    value = (rhs >= (uint64_t)bits) ? 0 : value >> rhs;
                }
                break;
            case 2:
                value = rotate_left(value, (unsigned)(rhs % (uint64_t)bits), bits);
                break;
            default:
                value = rotate_left(value, (unsigned)bits - (unsigned)(rhs % (uint64_t)bits), bits);
                break;
        }
    }
    return value;
}

static uint64_t parse_and(Parser *ps)
{
    uint64_t value = parse_shift(ps);
    while (ps->ok) {
        bool invert;
        if (take_word(ps, "AND")) invert = false;
        else if (take_word(ps, "NAND")) invert = true;
        else break;
        uint64_t rhs = parse_shift(ps);
        if (!ps->ok) break;
        value &= rhs;
        if (invert) value = prog_wrap(~value, ps->set->bits);
    }
    return value;
}

static uint64_t parse_xor(Parser *ps)
{
    uint64_t value = parse_and(ps);
    while (ps->ok) {
        bool invert;
        if (take_word(ps, "XOR")) invert = false;
        else if (take_word(ps, "XNOR")) invert = true;
        else break;
        uint64_t rhs = parse_and(ps);
        if (!ps->ok) break;
        value ^= rhs;
        if (invert) value = prog_wrap(~value, ps->set->bits);
    }
    return value;
}

static uint64_t parse_or(Parser *ps)
{
    uint64_t value = parse_xor(ps);
    while (ps->ok) {
        bool invert;
        if (take_word(ps, "OR")) invert = false;
        else if (take_word(ps, "NOR")) invert = true;
        else break;
        uint64_t rhs = parse_xor(ps);
        if (!ps->ok) break;
        value |= rhs;
        if (invert) value = prog_wrap(~value, ps->set->bits);
    }
    return value;
}

static bool valid_settings(const ProgSettings *s)
{
    return s && (s->bits == 8 || s->bits == 16 || s->bits == 32 || s->bits == 64) &&
           (s->base == 2 || s->base == 8 || s->base == 10 || s->base == 16);
}

bool prog_evaluate(const char *formula, const ProgSettings *settings,
                   const uint64_t *ans, uint64_t *out)
{
    if (!formula || !out || !valid_settings(settings)) return false;
    Parser ps = { formula, settings, ans, true };
    skip_spaces(&ps);
    if (!*ps.p) return false;
    uint64_t value = parse_or(&ps);
    skip_spaces(&ps);
    if (!ps.ok || *ps.p != '\0') return false;
    *out = prog_wrap(value, settings->bits);
    return true;
}

void prog_format(uint64_t value, const ProgSettings *settings, int base,
                 char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!valid_settings(settings) || (base != 2 && base != 8 && base != 10 && base != 16)) return;
    value = prog_wrap(value, settings->bits);
    bool negative = false;
    if (base == 10 && settings->is_signed) {
        int64_t s = prog_as_signed(value, settings->bits);
        if (s < 0) {
            negative = true;
            value = (uint64_t)0 - (uint64_t)s;
        }
    }
    char rev[72];
    size_t n = 0;
    do {
        int d = (int)(value % (uint64_t)base);
        rev[n++] = (char)(d < 10 ? '0' + d : 'A' + d - 10);
        value /= (uint64_t)base;
    } while (value && n < sizeof(rev));
    size_t pos = 0;
    if (negative && pos + 1 < out_size) out[pos++] = '-';
    while (n > 0 && pos + 1 < out_size) out[pos++] = rev[--n];
    out[pos] = '\0';
}

void prog_format_grouped(uint64_t value, const ProgSettings *settings, int base,
                         char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    char plain[72];
    prog_format(value, settings, base, plain, sizeof(plain));
    const char *digits = plain;
    size_t pos = 0;
    if (*digits == '-') {
        if (pos + 1 < out_size) out[pos++] = '-';
        digits++;
    }
    size_t n = strlen(digits);
    size_t group = (base == 2 || base == 16) ? 4 : 3;
    size_t pad = (base == 2 && n % group) ? group - n % group : 0;
    size_t total = n + pad;
    for (size_t i = 0; i < total && pos + 1 < out_size; ++i) {
        out[pos++] = (i < pad) ? '0' : digits[i - pad];
        size_t left = total - 1 - i;
        if (left > 0 && left % group == 0 && pos + 1 < out_size) out[pos++] = ' ';
    }
    out[pos] = '\0';
}

bool prog_digit_fits(const char *formula, size_t at, const ProgSettings *settings, char digit)
{
    if (!formula || !valid_settings(settings)) return false;
    int d = digit_value(digit);
    if (d < 0 || d >= settings->base) return false;
    size_t len = strlen(formula);
    if (at > len) at = len;
    /* the number the digit would be part of: the digits on both sides of `at` */
    size_t start = at, end = at;
    while (start > 0 && digit_value(formula[start - 1]) >= 0) start--;
    while (end < len && digit_value(formula[end]) >= 0) end++;
    uint64_t max = prog_wrap(~(uint64_t)0, settings->bits);
    uint64_t base = (uint64_t)settings->base;
    uint64_t value = 0;
    for (size_t i = start; i <= end; ++i) {
        uint64_t next;
        if (i == at) {
            next = (uint64_t)d;                 /* the new digit, then the rest */
            if (value > (max - next) / base) return false;
            value = value * base + next;
        }
        if (i == end) break;
        next = (uint64_t)digit_value(formula[i]);
        if (value > (max - next) / base) return false;
        value = value * base + next;
    }
    return true;
}

/* ---- editing the text of a formula ------------------------------------- */

bool prog_text_ends_with(const char *text, size_t at, const char *suffix)
{
    if (!text || !suffix) return false;
    size_t n = strlen(suffix);
    return at >= n && strncmp(text + at - n, suffix, n) == 0;
}

bool prog_text_ends_in_operator(const char *text, size_t at)
{
    return text && at > 0 && text[at - 1] == ' ' && !prog_text_ends_with(text, at, "NOT ");
}

/* The length of the unit that ends at `at`. */
static size_t unit_before(const char *text, size_t at)
{
    if (at == 0) return 0;
    if (prog_text_ends_with(text, at, "NOT ")) return 4;
    if (text[at - 1] == ' ') {
        /* blank, word, blank */
        size_t start = at;
        while (start > 0 && text[start - 1] == ' ') start--;
        while (start > 0 && text[start - 1] != ' ') start--;
        while (start > 0 && text[start - 1] == ' ') start--;
        return at - start;
    }
    if (prog_text_ends_with(text, at, "ans")) return 3;
    return 1;
}

/* The length of the unit that starts at `at`. */
static size_t unit_after(const char *text, size_t at)
{
    size_t len = strlen(text);
    if (at >= len) return 0;
    if (strncmp(text + at, "NOT ", 4) == 0) return 4;
    if (text[at] == ' ') {
        size_t end = at;
        while (end < len && text[end] == ' ') end++;
        while (end < len && text[end] != ' ') end++;
        while (end < len && text[end] == ' ') end++;
        return end - at;
    }
    if (strncmp(text + at, "ans", 3) == 0) return 3;
    return 1;
}

bool prog_text_insert(char *text, size_t size, size_t *cursor, const char *piece)
{
    if (!text || !cursor || !piece) return false;
    size_t len = strlen(text);
    size_t add = strlen(piece);
    if (*cursor > len) *cursor = len;
    if (len + add >= size) return false;
    memmove(text + *cursor + add, text + *cursor, len - *cursor + 1);
    memcpy(text + *cursor, piece, add);
    *cursor += add;
    return true;
}

bool prog_text_backspace(char *text, size_t *cursor)
{
    if (!text || !cursor) return false;
    size_t n = unit_before(text, *cursor);
    if (n == 0) return false;
    memmove(text + *cursor - n, text + *cursor, strlen(text + *cursor) + 1);
    *cursor -= n;
    return true;
}

bool prog_text_delete(char *text, const size_t *cursor)
{
    if (!text || !cursor) return false;
    size_t n = unit_after(text, *cursor);
    if (n == 0) return false;
    memmove(text + *cursor, text + *cursor + n, strlen(text + *cursor + n) + 1);
    return true;
}

bool prog_text_left(const char *text, size_t *cursor)
{
    if (!text || !cursor) return false;
    size_t n = unit_before(text, *cursor);
    *cursor -= n;
    return n > 0;
}

bool prog_text_right(const char *text, size_t *cursor)
{
    if (!text || !cursor) return false;
    size_t n = unit_after(text, *cursor);
    *cursor += n;
    return n > 0;
}

void prog_text_set_cursor(const char *text, size_t *cursor, size_t pos)
{
    if (!text || !cursor) return;
    size_t len = strlen(text);
    if (pos > len) pos = len;
    size_t at = 0;
    while (at < pos) {
        size_t n = unit_after(text, at);
        if (n == 0) break;
        if (at + n > pos) {
            if (pos - at >= at + n - pos) at += n;
            break;
        }
        at += n;
    }
    *cursor = at;
}
