#ifndef CK_MIDI_CONFIG_H
#define CK_MIDI_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#define CK_MIDI_CONF_FILENAME "midi.conf"

typedef enum {
    CK_MIDI_OUT_AUTO = 0,       /* Prefer hardware MIDI if connected, else FluidSynth */
    CK_MIDI_OUT_FLUIDSYNTH = 1, /* Built-in libfluidsynth wavetable */
    CK_MIDI_OUT_ALSA_SEQ = 2    /* Specific ALSA Sequencer client:port */
} CkMidiOutputMode;

typedef struct {
    CkMidiOutputMode output_mode;
    char alsa_port[64];         /* e.g. "24:0" */
    char alsa_port_name[128];   /* e.g. "UM-ONE MIDI 1" (re-match across reboots) */
    char soundfont[1024];       /* Explicit .sf2/.sf3 path, or empty for auto-default */
    int gain_percent;           /* 10..200 (default 60 -> 0.60 FluidSynth gain) */
    bool reverb;                /* Default true */
    bool chorus;                /* Default true */
    bool virtual_port;          /* Expose "CK Core Synth" virtual MIDI daemon (default false) */
} CkMidiConfig;

void ck_midi_config_init_defaults(CkMidiConfig *cfg);
void ck_midi_config_load(CkMidiConfig *cfg);
bool ck_midi_config_save(const CkMidiConfig *cfg);

/* Explicit file load/save (used by unit tests and custom paths) */
bool ck_midi_config_load_from_path(CkMidiConfig *cfg, const char *path);
bool ck_midi_config_save_to_path(const CkMidiConfig *cfg, const char *path);

const char *ck_midi_output_mode_to_string(CkMidiOutputMode mode);
CkMidiOutputMode ck_midi_output_mode_from_string(const char *str);

#endif /* CK_MIDI_CONFIG_H */
