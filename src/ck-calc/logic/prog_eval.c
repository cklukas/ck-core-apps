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

bool prog_digit_fits(const char *formula, const ProgSettings *settings, char digit)
{
    if (!formula || !valid_settings(settings)) return false;
    int d = digit_value(digit);
    if (d < 0 || d >= settings->base) return false;
    /* the number being typed is the run of digits at the end */
    size_t len = strlen(formula);
    size_t start = len;
    while (start > 0 && digit_value(formula[start - 1]) >= 0) start--;
    uint64_t value = 0;
    for (size_t i = start; i < len; ++i) {
        value = value * (uint64_t)settings->base + (uint64_t)digit_value(formula[i]);
    }
    uint64_t max = prog_wrap(~(uint64_t)0, settings->bits);
    if (value > (max - (uint64_t)d) / (uint64_t)settings->base) return false;
    return true;
}
