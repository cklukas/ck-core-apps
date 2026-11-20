#ifndef CK_AUDIO_ENGINE_H
#define CK_AUDIO_ENGINE_H

#include "audio_dsp.h"
#include "../shared/midi/midi_config.h"
#include "../shared/midi/smf_parser.h"

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef enum {
    CK_CROSSFADE_OFF      = 0,
    CK_CROSSFADE_SHORT    = 1, /* 1.5 s smooth equal-power crossfade */
    CK_CROSSFADE_STANDARD = 2, /* 4.0 s smooth equal-power crossfade */
    CK_CROSSFADE_ADAPTIVE = 3  /* Adaptive: 1.5 s audio / beat+note synced MIDI->MIDI (default) */
} CkCrossfadeMode;

typedef struct {
    int overlap_ms;          /* Total beat-synced fade-out length for outgoing MIDI */
    int in_ramp_ms;          /* Crisp entry ramp for incoming MIDI so opening notes stay clear */
    uint64_t in_skip_us;     /* Leading silence to trim before incoming first note-on */
    double out_bpm;          /* Effective outgoing tempo */
    double in_bpm;           /* Effective incoming tempo */
    double out_density_nps;  /* Outgoing tail note-on density (notes/sec) */
    double in_density_nps;   /* Incoming opening note-on density (notes/sec) */
    int sync_beats;          /* Quantized musical beats used for handover */
} CkAdaptiveMidiXfadePlan;

typedef struct {
    bool has_track;
    bool playing;
    bool paused;
    bool is_midi;
    bool is_stream;
    bool has_album_art;
    bool replaygain_enabled;
    double replaygain_db;
    bool eof_reached;
    uint64_t eof_serial;
    bool xfade_trigger;
    uint64_t xfade_serial;
    bool xfade_active;
    bool xfade_adaptive_midi;
    CkCrossfadeMode crossfade_mode;

    uint64_t position_us;
    uint64_t duration_us;

    char path[PATH_MAX];
    char title[256];
    char stream_title[256];
    char artist[160];
    char album[160];
    char format_badge[24];
    char backend_label[160];
    char last_error[160];

    int bitrate_kbps;
    double current_bpm;
    int sample_rate;
    int channels;

    CkAudioVisFrame vis;
} CkAudioLiveState;

typedef struct CkAudioEngine CkAudioEngine;

CkAudioEngine *ck_audio_engine_create(const CkMidiConfig *midi_cfg, bool headless_mode);
void ck_audio_engine_destroy(CkAudioEngine *eng);

bool ck_audio_engine_reload_midi_config(CkAudioEngine *eng, const CkMidiConfig *midi_cfg);

bool ck_audio_engine_load(CkAudioEngine *eng, const char *path);
bool ck_audio_engine_crossfade_to(CkAudioEngine *eng, const char *path);
void ck_audio_engine_unload(CkAudioEngine *eng);

void ck_audio_engine_set_crossfade(CkAudioEngine *eng, CkCrossfadeMode mode);
CkCrossfadeMode ck_audio_engine_get_crossfade(CkAudioEngine *eng);
int ck_audio_crossfade_ms(CkCrossfadeMode mode);

/* Compute musical beat- and note-density-synced handover plan between two MIDI songs */
bool ck_audio_plan_adaptive_midi_xfade(const CkSmfSong *out_song, uint64_t out_pos_us,
                                       double out_bpm, const CkSmfSong *in_song,
                                       CkAdaptiveMidiXfadePlan *out_plan);

bool ck_audio_engine_play(CkAudioEngine *eng);
void ck_audio_engine_pause(CkAudioEngine *eng, bool pause_on);
void ck_audio_engine_stop(CkAudioEngine *eng);
void ck_audio_engine_seek_us(CkAudioEngine *eng, uint64_t target_us);

/* Live DSP / Equalizer / Volume / Balance controls */
void ck_audio_engine_set_volume(CkAudioEngine *eng, int volume_percent);
void ck_audio_engine_set_balance(CkAudioEngine *eng, int balance_percent);
void ck_audio_engine_set_eq_enabled(CkAudioEngine *eng, bool enabled);
void ck_audio_engine_set_eq_preamp(CkAudioEngine *eng, double db);
void ck_audio_engine_set_eq_band(CkAudioEngine *eng, int band, double db);
void ck_audio_engine_apply_eq_preset(CkAudioEngine *eng, int preset_idx);
void ck_audio_engine_set_replaygain(CkAudioEngine *eng, bool enabled);

/* Evaluate composite 10-band + preamp EQ curve at freq_hz (dB) */
double ck_audio_engine_eval_eq_db(CkAudioEngine *eng, double freq_hz);

/* Copy decoded embedded cover art (RGB24) if available for the current track */
bool ck_audio_engine_copy_album_art(CkAudioEngine *eng, uint8_t *out_rgb,
                                    size_t max_bytes, int *out_w, int *out_h);

/* Snapshot live playback & visualizer state */
void ck_audio_engine_get_state(CkAudioEngine *eng, CkAudioLiveState *out_state);

#endif /* CK_AUDIO_ENGINE_H */
