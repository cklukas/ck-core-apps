#ifndef CK_SMF_PARSER_H
#define CK_SMF_PARSER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CK_MIDI_EV_NOTE_OFF = 0,
    CK_MIDI_EV_NOTE_ON = 1,
    CK_MIDI_EV_POLY_PRESSURE = 2,
    CK_MIDI_EV_CONTROL_CHANGE = 3,
    CK_MIDI_EV_PROGRAM_CHANGE = 4,
    CK_MIDI_EV_CHANNEL_PRESSURE = 5,
    CK_MIDI_EV_PITCH_BEND = 6,
    CK_MIDI_EV_SYSEX = 7,
    CK_MIDI_EV_TEMPO = 8
} CkMidiEventType;

typedef struct {
    uint64_t tick;
    uint64_t time_us;
    uint16_t track;
    uint8_t type;       /* CkMidiEventType */
    uint8_t channel;    /* 0..15 */
    uint8_t data1;
    uint8_t data2;
    uint32_t aux;       /* Tempo us/qn for TEMPO, or sysex_pool offset for SYSEX */
    uint32_t sysex_len; /* Byte length in sysex_pool for SYSEX */
} CkMidiEvent;

typedef struct {
    uint64_t time_us;
    char text[128];
} CkMidiTextEvent;

typedef struct {
    uint16_t format;          /* 0, 1, or 2 */
    uint16_t track_count;
    uint16_t division;        /* Raw MThd division */
    double initial_bpm;
    uint64_t duration_us;
    uint16_t active_channels_mask;
    uint8_t initial_programs[16];
    char title[256];
    char copyright[256];

    CkMidiEvent *events;
    size_t event_count;
    size_t event_cap;

    uint8_t *sysex_pool;
    size_t sysex_len;
    size_t sysex_cap;

    CkMidiTextEvent *texts;
    size_t text_count;
    size_t text_cap;
} CkSmfSong;

bool ck_smf_parse_memory(const uint8_t *data, size_t len, const char *fallback_title,
                         CkSmfSong *out_song, char *err_buf, size_t err_len);
bool ck_smf_parse_file(const char *path, CkSmfSong *out_song, char *err_buf, size_t err_len);
bool ck_smf_build_test_song(CkSmfSong *out_song);
void ck_smf_free(CkSmfSong *song);

const char *ck_smf_gm_program_name(uint8_t program, bool is_drum_channel);

#endif /* CK_SMF_PARSER_H */
