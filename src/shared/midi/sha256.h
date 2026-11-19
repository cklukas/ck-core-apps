#ifndef CK_MIDI_SHA256_H
#define CK_MIDI_SHA256_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint32_t state[8];
    uint64_t bitcount;
    uint8_t buffer[64];
    size_t buffer_len;
} CkSha256Ctx;

void ck_sha256_init(CkSha256Ctx *ctx);
void ck_sha256_update(CkSha256Ctx *ctx, const void *data, size_t len);
void ck_sha256_final(CkSha256Ctx *ctx, uint8_t digest[32]);
void ck_sha256_to_hex(const uint8_t digest[32], char hex_out[65]);
bool ck_sha256_file_hex(const char *path, char hex_out[65]);

#endif /* CK_MIDI_SHA256_H */
