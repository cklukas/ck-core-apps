#include "constants.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *RESERVED[] = {
    "pi", "e", "ans",
    "sqrt", "cbrt", "ln", "log", "log10", "log2", "exp",
    "sin", "cos", "tan", "asin", "acos", "atan",
    "sinh", "cosh", "tanh", "asinh", "acosh", "atanh",
};

void constants_init(ConstantTable *table)
{
    if (table) table->count = 0;
}

bool constant_name_valid(const char *name)
{
    if (!name || !(name[0] >= 'a' && name[0] <= 'z')) return false;
    size_t len = 0;
    for (const char *p = name; *p; ++p, ++len) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9'))) return false;
    }
    if (len > CONSTANT_NAME_MAX) return false;
    for (size_t i = 0; i < sizeof(RESERVED) / sizeof(RESERVED[0]); ++i) {
        if (strcmp(name, RESERVED[i]) == 0) return false;
    }
    return true;
}

static Constant *find(ConstantTable *table, const char *name)
{
    if (!table || !name) return NULL;
    for (size_t i = 0; i < table->count; ++i) {
        if (strcmp(table->items[i].name, name) == 0) return &table->items[i];
    }
    return NULL;
}

const Constant *constants_find(const ConstantTable *table, const char *name)
{
    return find((ConstantTable *)table, name);
}

bool constants_set(ConstantTable *table, const char *name, DD value)
{
    if (!table || !constant_name_valid(name) || !dd_is_finite(value)) return false;
    Constant *entry = find(table, name);
    if (!entry) {
        if (table->count >= CONSTANT_MAX) return false;
        entry = &table->items[table->count++];
        strcpy(entry->name, name);
    }
    entry->value = value;
    return true;
}

bool constants_remove(ConstantTable *table, const char *name)
{
    Constant *entry = find(table, name);
    if (!entry) return false;
    size_t index = (size_t)(entry - table->items);
    memmove(entry, entry + 1, (table->count - index - 1) * sizeof(Constant));
    table->count--;
    return true;
}

bool constants_load(ConstantTable *table, const char *path)
{
    if (!table || !path) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    constants_init(table);
    char line[160];
    while (fgets(line, sizeof(line), f)) {
        char name[32], hi_text[64], lo_text[64];
        if (sscanf(line, "%31s %63s %63s", name, hi_text, lo_text) != 3) continue;
        char *end_hi = NULL, *end_lo = NULL;
        DD value = { strtod(hi_text, &end_hi), strtod(lo_text, &end_lo) };
        if (*end_hi || *end_lo) continue;
        constants_set(table, name, value);        /* checks the name and the value */
    }
    fclose(f);
    return true;
}

bool constants_save(const ConstantTable *table, const char *path)
{
    if (!table || !path) return false;
    FILE *f = fopen(path, "w");
    if (!f) return false;
    for (size_t i = 0; i < table->count; ++i) {
        fprintf(f, "%s %a %a\n", table->items[i].name, table->items[i].value.hi, table->items[i].value.lo);
    }
    return fclose(f) == 0;
}
