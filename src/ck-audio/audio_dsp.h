#ifndef CK_AUDIO_DSP_H
#define CK_AUDIO_DSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CK_AUDIO_EQ_BANDS       10
#define CK_AUDIO_SPECTRUM_BANDS 16
#define CK_AUDIO_SCOPE_SAMPLES  72
#define CK_AUDIO_MAX_CUSTOM_EQ  32

typedef struct {
    const char *name;
    double preamp_db;
    double band_db[CK_AUDIO_EQ_BANDS];
} CkAudioEqPreset;

typedef struct {
    char name[64];
    double preamp_db;
    double band_db[CK_AUDIO_EQ_BANDS];
} CkAudioCustomEqPreset;

typedef struct {
    uint8_t spectrum[CK_AUDIO_SPECTRUM_BANDS]; /* 0..100 */
    uint8_t peaks[CK_AUDIO_SPECTRUM_BANDS];    /* 0..100 decaying peak hold */
    uint8_t eq_levels[CK_AUDIO_EQ_BANDS];      /* 0..100 live energy at each of the 10 EQ bands */
    int8_t scope[CK_AUDIO_SCOPE_SAMPLES];      /* -100..+100 waveform */
    uint8_t vu_left;                           /* 0..100 */
    uint8_t vu_right;                          /* 0..100 */
} CkAudioVisFrame;

typedef struct {
    double b0, b1, b2, a1, a2;
    double z1_l, z2_l;
    double z1_r, z2_r;
} CkAudioBiquad;

typedef struct {
    int sample_rate;
    bool eq_enabled;
    double preamp_db;
    double band_db[CK_AUDIO_EQ_BANDS];
    int volume_percent;  /* 0..100 */
    int balance_percent; /* -100 (left) .. 0 (center) .. +100 (right) */

    bool replaygain_enabled;
    double replaygain_db;
    double replaygain_gain;

    CkAudioBiquad bands[CK_AUDIO_EQ_BANDS];
    double preamp_gain;

    /* Spectrum analyzer state (Goertzel / band-energy smoothing) */
    double spec_smooth[CK_AUDIO_SPECTRUM_BANDS];
    double spec_peaks[CK_AUDIO_SPECTRUM_BANDS];
    double eq_smooth[CK_AUDIO_EQ_BANDS];
    double vu_l_smooth;
    double vu_r_smooth;
    CkAudioVisFrame vis;
} CkAudioDsp;

/* Standard Winamp 10-band center frequencies (Hz) and short labels */
extern const double CK_AUDIO_EQ_FREQS[CK_AUDIO_EQ_BANDS];
extern const char *const CK_AUDIO_EQ_LABELS[CK_AUDIO_EQ_BANDS];

int ck_audio_eq_preset_count(void);
const CkAudioEqPreset *ck_audio_eq_preset_get(int idx);

/* Custom user EQ presets persistence (~/.config/ck-core/ck-audio.eq) */
int ck_audio_custom_eq_load(const char *path, CkAudioCustomEqPreset out_list[], int max_items);
bool ck_audio_custom_eq_save(const char *path, const CkAudioCustomEqPreset list[], int count);

void ck_audio_dsp_init(CkAudioDsp *dsp, int sample_rate);
void ck_audio_dsp_reset_state(CkAudioDsp *dsp);

void ck_audio_dsp_set_eq_enabled(CkAudioDsp *dsp, bool enabled);
void ck_audio_dsp_set_preamp(CkAudioDsp *dsp, double db);
void ck_audio_dsp_set_band(CkAudioDsp *dsp, int band, double db);
void ck_audio_dsp_apply_preset(CkAudioDsp *dsp, int preset_idx);
void ck_audio_dsp_set_volume(CkAudioDsp *dsp, int volume_percent);
void ck_audio_dsp_set_balance(CkAudioDsp *dsp, int balance_percent);
void ck_audio_dsp_set_replaygain(CkAudioDsp *dsp, bool enabled, double gain_db);

/* Evaluate composite 10-band + preamp EQ magnitude response in dB at freq_hz */
double ck_audio_dsp_eval_eq_db(const CkAudioDsp *dsp, double freq_hz);

/* Process interleaved stereo S16LE PCM in-place and update visualizer snapshot */
void ck_audio_dsp_process_s16(CkAudioDsp *dsp, int16_t *stereo_pcm, size_t frames);

/* Decay visualizer smoothly toward zero when paused/stopped */
void ck_audio_dsp_decay_vis(CkAudioDsp *dsp);

/* Copy latest visualizer frame */
void ck_audio_dsp_get_vis(const CkAudioDsp *dsp, CkAudioVisFrame *out_vis);

#endif /* CK_AUDIO_DSP_H */
