#ifndef CK_CALC_HISTORY_H
#define CK_CALC_HISTORY_H

/* The history tape: the calculations completed in this session, oldest
 * first. It keeps the last HISTORY_MAX of them. */

#include <stdbool.h>
#include <stddef.h>

#include "ddnum.h"

#define HISTORY_MAX 200
#define HISTORY_TEXT_MAX 160

typedef struct {
    char expression[HISTORY_TEXT_MAX];   /* as it stood on the display: "2+3*4" */
    char result[HISTORY_TEXT_MAX];       /* as it was shown: "14" */
    DD   value;                          /* the result at full precision, for reuse */
} HistoryEntry;

typedef struct {
    HistoryEntry items[HISTORY_MAX];
    size_t start;                        /* index of the oldest entry */
    size_t count;
} History;

void history_init(History *history);
void history_clear(History *history);

/* Append a calculation; the oldest one is dropped when the tape is full. */
void history_add(History *history, const char *expression, const char *result, DD value);

size_t history_count(const History *history);

/* Entry `index` counted from the oldest (0); NULL when out of range. */
const HistoryEntry *history_get(const History *history, size_t index);

/* One entry as a line of the tape: "2+3*4 = 14". */
void history_format_line(const HistoryEntry *entry, char *out, size_t out_size);

/* The whole tape as text, one line per calculation, each ended by a
 * newline. Returns a string to free(), or NULL if memory runs out. */
char *history_to_text(const History *history);

#endif /* CK_CALC_HISTORY_H */
