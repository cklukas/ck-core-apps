/*
 * ck-mixer-pulse.h - PipeWire / PulseAudio (libpulse) backend for ck-mixer.
 *
 * Provides thread-safe enumeration, live subscription updates, output/input
 * routing, per-application stream volume & device assignment, Bluetooth/ALSA
 * card profile switching, and real-time microphone peak metering integrated
 * with the Motif Xt event loop via a non-blocking wakeup pipe.
 */

#ifndef CK_MIXER_PULSE_H
#define CK_MIXER_PULSE_H

#include <stdbool.h>
#include <stdint.h>

#define CK_PULSE_MAX_DEVICES   32
#define CK_PULSE_MAX_PORTS     8
#define CK_PULSE_MAX_STREAMS   32
#define CK_PULSE_MAX_CARDS     16
#define CK_PULSE_MAX_PROFILES  16

typedef struct CkPulsePort {
    char name[64];
    char description[128];
    int  available; /* 0 = unknown, 1 = no, 2 = yes */
} CkPulsePort;

typedef struct CkPulseDevice {
    uint32_t    index;
    char        name[128];
    char        description[128];
    int         volume_pct; /* 0..150 */
    uint8_t     channels;
    bool        muted;
    bool        is_default;
    bool        is_monitor;
    bool        is_bluetooth;
    char        active_port[64];
    int         port_count;
    CkPulsePort ports[CK_PULSE_MAX_PORTS];
} CkPulseDevice;

typedef struct CkPulseStream {
    uint32_t index;
    uint32_t device_index; /* sink index for playback, source index for capture */
    char     app_name[128];
    char     media_name[128];
    int      volume_pct; /* 0..150 */
    uint8_t  channels;
    bool     muted;
    bool     corked;
} CkPulseStream;

typedef struct CkPulseProfile {
    char     name[128];
    char     description[128];
    uint32_t n_sinks;
    uint32_t n_sources;
    uint32_t priority;
    bool     available;
} CkPulseProfile;

typedef struct CkPulseCard {
    uint32_t       index;
    char           name[128];
    char           description[128];
    bool           is_bluetooth;
    char           active_profile[128];
    int            profile_count;
    CkPulseProfile profiles[CK_PULSE_MAX_PROFILES];
} CkPulseCard;

typedef struct CkPulseState {
    bool          connected;
    bool          ready;
    char          server_name[128];
    char          server_version[64];
    char          default_sink_name[128];
    char          default_source_name[128];

    int           sink_count;
    CkPulseDevice sinks[CK_PULSE_MAX_DEVICES];

    int           source_count;
    CkPulseDevice sources[CK_PULSE_MAX_DEVICES];

    int           sink_input_count;
    CkPulseStream sink_inputs[CK_PULSE_MAX_STREAMS];

    int           source_output_count;
    CkPulseStream source_outputs[CK_PULSE_MAX_STREAMS];

    int           card_count;
    CkPulseCard   cards[CK_PULSE_MAX_CARDS];

    char          peak_source_name[128];
    int           input_peak_pct; /* 0..100 live mic peak */
    uint64_t      topology_gen;   /* increments when devices/streams/cards/profiles change */
} CkPulseState;

typedef struct CkMixerPulse CkMixerPulse;

CkMixerPulse *ck_mixer_pulse_create(bool include_monitor_sources);
void          ck_mixer_pulse_destroy(CkMixerPulse *p);

/* File descriptor suitable for XtAppAddInput(..., XtInputReadMask, ...) */
int           ck_mixer_pulse_get_wakeup_fd(const CkMixerPulse *p);

/* Drains wakeup pipe and copies consistent snapshot of current audio state */
void          ck_mixer_pulse_snapshot(CkMixerPulse *p, CkPulseState *out_state);

/* Wait up to timeout_ms for initial server + device enumeration (useful for CLI/tests) */
bool          ck_mixer_pulse_wait_ready(CkMixerPulse *p, int timeout_ms);

void          ck_mixer_pulse_set_include_monitors(CkMixerPulse *p, bool include_monitors);
void          ck_mixer_pulse_set_peak_source(CkMixerPulse *p, const char *source_name);
void          ck_mixer_pulse_refresh(CkMixerPulse *p);

/* Output Sinks */
bool          ck_mixer_pulse_set_default_sink(CkMixerPulse *p, const char *sink_name);
bool          ck_mixer_pulse_set_sink_volume(CkMixerPulse *p, uint32_t sink_idx, uint8_t channels, int pct);
bool          ck_mixer_pulse_set_sink_mute(CkMixerPulse *p, uint32_t sink_idx, bool muted);
bool          ck_mixer_pulse_set_sink_port(CkMixerPulse *p, uint32_t sink_idx, const char *port_name);

/* Input Sources (Microphones) */
bool          ck_mixer_pulse_set_default_source(CkMixerPulse *p, const char *source_name);
bool          ck_mixer_pulse_set_source_volume(CkMixerPulse *p, uint32_t source_idx, uint8_t channels, int pct);
bool          ck_mixer_pulse_set_source_mute(CkMixerPulse *p, uint32_t source_idx, bool muted);
bool          ck_mixer_pulse_set_source_port(CkMixerPulse *p, uint32_t source_idx, const char *port_name);

/* Per-Application Playback (sink-input) & Recording (source-output) Streams */
bool          ck_mixer_pulse_set_sink_input_volume(CkMixerPulse *p, uint32_t idx, uint8_t channels, int pct);
bool          ck_mixer_pulse_set_sink_input_mute(CkMixerPulse *p, uint32_t idx, bool muted);
bool          ck_mixer_pulse_move_sink_input(CkMixerPulse *p, uint32_t idx, uint32_t target_sink_idx);

bool          ck_mixer_pulse_set_source_output_volume(CkMixerPulse *p, uint32_t idx, uint8_t channels, int pct);
bool          ck_mixer_pulse_set_source_output_mute(CkMixerPulse *p, uint32_t idx, bool muted);
bool          ck_mixer_pulse_move_source_output(CkMixerPulse *p, uint32_t idx, uint32_t target_source_idx);

/* Card Profiles (e.g. Bluetooth A2DP vs Headset HFP/HSP, Analog vs Pro Audio) */
bool          ck_mixer_pulse_set_card_profile(CkMixerPulse *p, uint32_t card_idx, const char *profile_name);

#endif /* CK_MIXER_PULSE_H */
