#ifndef CK_MIDI_ENGINE_H
#define CK_MIDI_ENGINE_H

#include "midi_config.h"
#include "smf_parser.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CK_MAX_ALSA_MIDI_PORTS 64

typedef struct {
    int client;
    int port;
    char addr[32];        /* "24:0" */
    char client_name[64];
    char port_name[64];
    char display_name[144]; /* "24:0 Roland UM-ONE - UM-ONE MIDI 1" */
    bool is_hardware;
    bool is_midi_through;
    bool is_ck_daemon;
} CkAlsaMidiPort;

typedef struct {
    bool playing;
    bool paused;
    bool loop;
    uint64_t position_us;
    uint64_t duration_us;
    double current_bpm;
    uint8_t channel_program[16];
    uint8_t channel_level[16]; /* 0..127 decaying meter level */
    bool channel_muted[16];
    bool channel_solo[16];
    bool using_hardware;
    bool headless_audio;
    char backend_label[160];
    char last_error[160];
} CkMidiLiveState;

typedef struct CkMidiEngine CkMidiEngine;

/* Enumerate writable ALSA Sequencer MIDI destination ports */
int ck_midi_list_alsa_ports(CkAlsaMidiPort out_ports[], int max_ports);

/* Lifecycle */
CkMidiEngine *ck_midi_engine_create(const CkMidiConfig *cfg);
void ck_midi_engine_destroy(CkMidiEngine *eng);

/* Configuration & song loading */
bool ck_midi_engine_reload_config(CkMidiEngine *eng, const CkMidiConfig *cfg);
bool ck_midi_engine_load_song(CkMidiEngine *eng, const CkSmfSong *song);

/* Transport controls */
bool ck_midi_engine_play(CkMidiEngine *eng);
void ck_midi_engine_pause(CkMidiEngine *eng, bool pause_on);
void ck_midi_engine_stop(CkMidiEngine *eng);
void ck_midi_engine_seek_us(CkMidiEngine *eng, uint64_t target_us);
void ck_midi_engine_set_loop(CkMidiEngine *eng, bool loop_on);

/* Per-channel mute & solo */
void ck_midi_engine_set_channel_mute(CkMidiEngine *eng, int ch, bool muted);
void ck_midi_engine_set_channel_solo(CkMidiEngine *eng, int ch, bool solo);

/* Snapshot live state for UI / dynamic icon rendering */
void ck_midi_engine_get_state(CkMidiEngine *eng, CkMidiLiveState *out_state);

/* Describe what output_mode currently resolves to without starting playback */
void ck_midi_describe_resolved_output(const CkMidiConfig *cfg, char *buf, size_t len, bool *out_is_hw);

/* Run headless ALSA Sequencer virtual General MIDI synth daemon ("CK Core Synth") */
int ck_midi_run_virtual_daemon(void);

/* Helper to check/start/stop user session ck-midi --daemon */
bool ck_midi_daemon_is_running(int *out_pid);
bool ck_midi_daemon_set_enabled(bool enable, const char *ck_midi_bin_hint);
void ck_midi_daemon_signal_reload(void);

/* System Bell / MIDI Chime synthesis helpers (used by ck-sound --bell & CDE Style Manager) */
int ck_midi_hz_to_note(int pitch_hz);
size_t ck_midi_synthesize_bell_pcm(int volume_pct, int pitch_hz, int duration_ms,
                                   int sample_rate, int16_t *out_stereo_pcm, size_t max_frames);
bool ck_midi_play_alsa_seq_bell(const CkMidiConfig *cfg, int gm_program,
                                int note, int velocity, int duration_ms);
size_t ck_midi_render_fluidsynth_bell_pcm(const CkMidiConfig *cfg, int gm_program,
                                          int note, int velocity, int duration_ms,
                                          int sample_rate, int16_t *out_stereo_pcm, size_t max_frames);

#endif /* CK_MIDI_ENGINE_H */
