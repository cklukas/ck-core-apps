#include "history.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void history_init(History *history)
{
    if (!history) return;
    history->start = 0;
    history->count = 0;
}

void history_clear(History *history)
{
    history_init(history);
}

static void copy_text(char *dst, const char *src)
{
    strncpy(dst, src ? src : "", HISTORY_TEXT_MAX - 1);
    dst[HISTORY_TEXT_MAX - 1] = '\0';
}

void history_add(History *history, const char *expression, const char *result, DD value)
{
    if (!history) return;
    size_t slot;
    if (history->count < HISTORY_MAX) {
        slot = (history->start + history->count) % HISTORY_MAX;
        history->count++;
    } else {
        slot = history->start;                       /* overwrite the oldest */
        history->start = (history->start + 1) % HISTORY_MAX;
    }
    copy_text(history->items[slot].expression, expression);
    copy_text(history->items[slot].result, result);
    history->items[slot].value = value;
}

size_t history_count(const History *history)
{
    return history ? history->count : 0;
}

const HistoryEntry *history_get(const History *history, size_t index)
{
    if (!history || index >= history->count) return NULL;
    return &history->items[(history->start + index) % HISTORY_MAX];
}

void history_format_line(const HistoryEntry *entry, char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    out[0] = '\0';
    if (!entry) return;
    snprintf(out, out_size, "%s = %s", entry->expression, entry->result);
}

char *history_to_text(const History *history)
{
    size_t count = history_count(history);
    size_t capacity = count * (2 * HISTORY_TEXT_MAX + 8) + 1;
    char *text = malloc(capacity);
    if (!text) return NULL;
    size_t pos = 0;
    for (size_t i = 0; i < count; ++i) {
        char line[2 * HISTORY_TEXT_MAX + 8];
        history_format_line(history_get(history, i), line, sizeof(line));
        size_t len = strlen(line);
        memcpy(text + pos, line, len);
        pos += len;
        text[pos++] = '\n';
    }
    text[pos] = '\0';
    return text;
}
