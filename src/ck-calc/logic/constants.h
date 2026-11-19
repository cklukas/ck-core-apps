#ifndef CK_CALC_CONSTANTS_H
#define CK_CALC_CONSTANTS_H

/* Values the user has stored under a name. A name can be used in a formula
 * like pi and e. The table is kept across sessions. */

#include <stdbool.h>
#include <stddef.h>

#include "ddnum.h"

#define CONSTANT_MAX 24
#define CONSTANT_NAME_MAX 12

typedef struct {
    char name[CONSTANT_NAME_MAX + 1];
    DD   value;
} Constant;

typedef struct {
    Constant items[CONSTANT_MAX];
    size_t   count;
} ConstantTable;

void constants_init(ConstantTable *table);

/* A name is lower-case letters and digits, beginning with a letter, at most
 * CONSTANT_NAME_MAX long, and none of the names the calculator knows itself
 * (pi, e, ans, the functions). Lower case keeps it apart from the E of an
 * exponent. */
bool constant_name_valid(const char *name);

/* Store a value under a name, replacing one already there. False if the
 * name is not valid, the value is not a number, or the table is full. */
bool constants_set(ConstantTable *table, const char *name, DD value);

bool constants_remove(ConstantTable *table, const char *name);

/* The entry of that name, or NULL. `table` may be NULL. */
const Constant *constants_find(const ConstantTable *table, const char *name);

/* Read and write the table as a text file, one "name hi lo" line each with
 * the two halves of the value as hexadecimal floating-point numbers, which
 * keeps it exact. Loading replaces the table; lines that do not parse are
 * skipped. Both return false if the file cannot be opened. */
bool constants_load(ConstantTable *table, const char *path);
bool constants_save(const ConstantTable *table, const char *path);

#endif /* CK_CALC_CONSTANTS_H */
