#define _POSIX_C_SOURCE 200809L

#include "audio_dsp.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

const double CK_AUDIO_EQ_FREQS[CK_AUDIO_EQ_BANDS] = {
    60.0, 170.0, 310.0, 600.0, 1000.0,
    3000.0, 6000.0, 12000.0, 14000.0, 16000.0
};

const char *const CK_AUDIO_EQ_LABELS[CK_AUDIO_EQ_BANDS] = {
    "60", "170", "310", "600", "1K",
    "3K", "6K", "12K", "14K", "16K"
};

static const CkAudioEqPreset g_presets[] = {
    { "Flat",              0.0, {  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0,  0.0 } },
    { "Classical",         0.0, {  0.0,  0.0,  0.0,  0.0,  0.0,  0.0, -3.5, -3.5, -3.5, -5.0 } },
    { "Rock",              0.0, {  4.5,  2.8, -3.0, -4.5, -1.8,  2.2,  5.0,  6.2,  6.5,  6.5 } },
    { "Pop",               0.0, { -1.0,  2.5,  4.2,  4.5,  3.0, -0.5, -1.5, -1.5, -1.0, -1.0 } },
    { "Jazz",              0.0, {  3.0,  2.0,  1.0,  2.0, -1.5, -1.5,  0.0,  1.5,  2.5,  3.5 } },
    { "Full Bass",        -1.0, {  5.5,  5.5,  5.5,  3.2,  1.0, -2.5, -4.5, -5.5, -6.0, -6.0 } },
    { "Full Bass & Treble",-1.0,{  4.2,  3.5,  0.0, -4.0, -2.5,  1.0,  4.8,  6.5,  7.0,  7.0 } },
    { "Headphones",        0.0, {  2.8,  6.0,  3.0, -2.0, -1.5,  1.0,  2.8,  5.5,  7.0,  8.0 } },
    { "Club",              0.0, {  0.0,  0.0,  2.2,  3.5,  3.5,  3.5,  2.0,  0.0,  0.0,  0.0 } },
    { "Live",              0.0, { -2.5,  0.0,  2.5,  3.2,  3.5,  3.5,  2.5,  1.8,  1.5,  1.2 } },
    { "Techno",           -1.0, {  4.8,  3.5,  0.0, -3.2, -2.8,  0.0,  4.5,  5.8,  5.8,  5.5 } },
    { "Soft",              0.0, {  2.5,  1.0, -0.5, -1.5, -0.5,  2.2,  4.5,  5.5,  6.2,  6.8 } },
};

/* 16 logarithmic spectrum analyzer center frequencies (Hz) */
static const double SPEC_FREQS[CK_AUDIO_SPECTRUM_BANDS] = {
    50.0, 80.0, 125.0, 190.0, 280.0, 420.0, 630.0, 950.0,
    1400.0, 2100.0, 3100.0, 4600.0, 6800.0, 9600.0, 12800.0, 16000.0
};

int ck_audio_eq_preset_count(void)
{
    return (int)(sizeof(g_presets) / sizeof(g_presets[0]));
}

const CkAudioEqPreset *ck_audio_eq_preset_get(int idx)
{
    int n = ck_audio_eq_preset_count();
    if (idx < 0 || idx >= n) return &g_presets[0];
    return &g_presets[idx];
}

static double clamp_d(double v, double lo, double hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

int ck_audio_custom_eq_load(const char *path, CkAudioCustomEqPreset out_list[], int max_items)
{
    if (!path || !out_list || max_items <= 0) return 0;
    FILE *fp = fopen(path, "r");
    if (!fp) return 0;

    int count = 0;
    char line[512];
    while (count < max_items && fgets(line, sizeof(line), fp)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '#' || *p == '\n' || *p == '\r') continue;

        /* Format: name|preamp|b0|b1|...|b9 */
        char *bar = strchr(p, '|');
        if (!bar) continue;
        *bar = '\0';
        CkAudioCustomEqPreset item;
        memset(&item, 0, sizeof(item));
        snprintf(item.name, sizeof(item.name), "%.*s", (int)(sizeof(item.name) - 1), p);
        if (!item.name[0]) continue;

        double vals[CK_AUDIO_EQ_BANDS + 1] = {0};
        char *cur = bar + 1;
        int parsed = 0;
        for (int i = 0; i < CK_AUDIO_EQ_BANDS + 1 && cur && *cur; ++i) {
            vals[i] = clamp_d(strtod(cur, &cur), -12.0, 12.0);
            parsed++;
            if (*cur == '|' || *cur == ',' || *cur == ' ') ++cur;
        }
        if (parsed < CK_AUDIO_EQ_BANDS + 1) continue;
        item.preamp_db = vals[0];
        for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) item.band_db[i] = vals[i + 1];
        out_list[count++] = item;
    }
    fclose(fp);
    return count;
}

bool ck_audio_custom_eq_save(const char *path, const CkAudioCustomEqPreset list[], int count)
{
    if (!path) return false;
    FILE *fp = fopen(path, "w");
    if (!fp) return false;
    fprintf(fp, "# CK Core Audio Player custom equalizer presets\n");
    for (int i = 0; i < count; ++i) {
        if (!list[i].name[0]) continue;
        fprintf(fp, "%s|%.1f", list[i].name, clamp_d(list[i].preamp_db, -12.0, 12.0));
        for (int b = 0; b < CK_AUDIO_EQ_BANDS; ++b) {
            fprintf(fp, "|%.1f", clamp_d(list[i].band_db[b], -12.0, 12.0));
        }
        fprintf(fp, "\n");
    }
    fclose(fp);
    return true;
}

static void update_band_coeffs(CkAudioDsp *dsp, int idx)
{
    if (!dsp || idx < 0 || idx >= CK_AUDIO_EQ_BANDS) return;
    double sr = dsp->sample_rate > 8000 ? (double)dsp->sample_rate : 48000.0;
    double f0 = CK_AUDIO_EQ_FREQS[idx];
    if (f0 >= sr * 0.45) f0 = sr * 0.45;
    double db = clamp_d(dsp->band_db[idx], -12.0, 12.0);
    double A = pow(10.0, db / 40.0);
    double w0 = 2.0 * M_PI * f0 / sr;
    double cosw = cos(w0);
    double sinw = sin(w0);
    double Q = 1.41421356237;
    double alpha = sinw / (2.0 * Q);

    double b0 = 1.0 + alpha * A;
    double b1 = -2.0 * cosw;
    double b2 = 1.0 - alpha * A;
    double a0 = 1.0 + alpha / A;
    double a1 = -2.0 * cosw;
    double a2 = 1.0 - alpha / A;

    CkAudioBiquad *bq = &dsp->bands[idx];
    bq->b0 = b0 / a0;
    bq->b1 = b1 / a0;
    bq->b2 = b2 / a0;
    bq->a1 = a1 / a0;
    bq->a2 = a2 / a0;
}

void ck_audio_dsp_init(CkAudioDsp *dsp, int sample_rate)
{
    if (!dsp) return;
    memset(dsp, 0, sizeof(*dsp));
    dsp->sample_rate = sample_rate > 8000 ? sample_rate : 48000;
    dsp->eq_enabled = false;
    dsp->preamp_db = 0.0;
    dsp->preamp_gain = 1.0;
    dsp->volume_percent = 85;
    dsp->balance_percent = 0;
    dsp->replaygain_enabled = true;
    dsp->replaygain_db = 0.0;
    dsp->replaygain_gain = 1.0;
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        dsp->band_db[i] = 0.0;
        update_band_coeffs(dsp, i);
    }
}

void ck_audio_dsp_reset_state(CkAudioDsp *dsp)
{
    if (!dsp) return;
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        dsp->bands[i].z1_l = 0.0;
        dsp->bands[i].z2_l = 0.0;
        dsp->bands[i].z1_r = 0.0;
        dsp->bands[i].z2_r = 0.0;
    }
    memset(dsp->spec_smooth, 0, sizeof(dsp->spec_smooth));
    memset(dsp->spec_peaks, 0, sizeof(dsp->spec_peaks));
    memset(dsp->eq_smooth, 0, sizeof(dsp->eq_smooth));
    dsp->vu_l_smooth = 0.0;
    dsp->vu_r_smooth = 0.0;
    memset(&dsp->vis, 0, sizeof(dsp->vis));
}

void ck_audio_dsp_set_eq_enabled(CkAudioDsp *dsp, bool enabled)
{
    if (!dsp) return;
    dsp->eq_enabled = enabled;
}

void ck_audio_dsp_set_preamp(CkAudioDsp *dsp, double db)
{
    if (!dsp) return;
    dsp->preamp_db = clamp_d(db, -12.0, 12.0);
    dsp->preamp_gain = pow(10.0, dsp->preamp_db / 20.0);
}

void ck_audio_dsp_set_band(CkAudioDsp *dsp, int band, double db)
{
    if (!dsp || band < 0 || band >= CK_AUDIO_EQ_BANDS) return;
    dsp->band_db[band] = clamp_d(db, -12.0, 12.0);
    update_band_coeffs(dsp, band);
}

void ck_audio_dsp_apply_preset(CkAudioDsp *dsp, int preset_idx)
{
    if (!dsp) return;
    const CkAudioEqPreset *p = ck_audio_eq_preset_get(preset_idx);
    ck_audio_dsp_set_preamp(dsp, p->preamp_db);
    for (int i = 0; i < CK_AUDIO_EQ_BANDS; ++i) {
        ck_audio_dsp_set_band(dsp, i, p->band_db[i]);
    }
}

void ck_audio_dsp_set_volume(CkAudioDsp *dsp, int volume_percent)
{
    if (!dsp) return;
    if (volume_percent < 0) volume_percent = 0;
    if (volume_percent > 100) volume_percent = 100;
    dsp->volume_percent = volume_percent;
}

void ck_audio_dsp_set_balance(CkAudioDsp *dsp, int balance_percent)
{
    if (!dsp) return;
    if (balance_percent < -100) balance_percent = -100;
    if (balance_percent > 100) balance_percent = 100;
    dsp->balance_percent = balance_percent;
}

void ck_audio_dsp_set_replaygain(CkAudioDsp *dsp, bool enabled, double gain_db)
{
    if (!dsp) return;
    dsp->replaygain_enabled = enabled;
    dsp->replaygain_db = clamp_d(gain_db, -18.0, 18.0);
    dsp->replaygain_gain = enabled ? pow(10.0, dsp->replaygain_db / 20.0) : 1.0;
}

double ck_audio_dsp_eval_eq_db(const CkAudioDsp *dsp, double freq_hz)
{
    if (!dsp) return 0.0;
    double sr = dsp->sample_rate > 8000 ? (double)dsp->sample_rate : 48000.0;
    if (freq_hz < 10.0) freq_hz = 10.0;
    if (freq_hz > sr * 0.48) freq_hz = sr * 0.48;

    double w = 2.0 * M_PI * freq_hz / sr;
    double cos1 = cos(w), sin1 = sin(w);
    double cos2 = cos(2.0 * w), sin2 = sin(2.0 * w);

    double total_db = dsp->preamp_db;
    for (int b = 0; b < CK_AUDIO_EQ_BANDS; ++b) {
        if (fabs(dsp->band_db[b]) <= 0.05) continue;
        const CkAudioBiquad *bq = &dsp->bands[b];
        double num_re = bq->b0 + bq->b1 * cos1 + bq->b2 * cos2;
        double num_im = -(bq->b1 * sin1 + bq->b2 * sin2);
        double den_re = 1.0 + bq->a1 * cos1 + bq->a2 * cos2;
        double den_im = -(bq->a1 * sin1 + bq->a2 * sin2);
        double mag2 = (num_re * num_re + num_im * num_im) /
                      (den_re * den_re + den_im * den_im + 1e-24);
        total_db += 10.0 * log10(mag2 + 1e-24);
    }
    return clamp_d(total_db, -15.0, 15.0);
}

static inline int16_t soft_clip_s16(double x)
{
    if (x > 1.0) x = 1.0;
    else if (x < -1.0) x = -1.0;
    double v = x * 32767.0;
    if (v > 32767.0) return 32767;
    if (v < -32768.0) return -32768;
    return (int16_t)lrint(v);
}

static double goertzel_pct(const double *mono_buf, size_t ana_n, double sr, double freq, double tilt)
{
    if (freq >= sr * 0.48) freq = sr * 0.48;
    double coeff = 2.0 * cos(2.0 * M_PI * freq / sr);
    double q1 = 0.0, q2 = 0.0;
    for (size_t i = 0; i < ana_n; ++i) {
        double win = 0.5 * (1.0 - cos(2.0 * M_PI * (double)i / (double)(ana_n > 1 ? ana_n - 1 : 1)));
        double q0 = coeff * q1 - q2 + mono_buf[i] * win;
        q2 = q1;
        q1 = q0;
    }
    double power = q1 * q1 + q2 * q2 - q1 * q2 * coeff;
    if (power < 0.0) power = 0.0;
    double mag = sqrt(power) / (double)(ana_n > 0 ? ana_n : 1) * 4.0;
    double db = mag * tilt > 1e-5 ? (20.0 * log10(mag * tilt) + 52.0) / 52.0 : 0.0;
    return clamp_d(db, 0.0, 1.0) * 100.0;
}

void ck_audio_dsp_process_s16(CkAudioDsp *dsp, int16_t *stereo_pcm, size_t frames)
{
    if (!dsp || !stereo_pcm || frames == 0) return;

    double vol = (double)dsp->volume_percent / 100.0;
    double rg = dsp->replaygain_enabled ? dsp->replaygain_gain : 1.0;
    double gain_l = vol * rg * (dsp->balance_percent > 0 ? (100.0 - dsp->balance_percent) / 100.0 : 1.0);
    double gain_r = vol * rg * (dsp->balance_percent < 0 ? (100.0 + dsp->balance_percent) / 100.0 : 1.0);
    double pre = dsp->eq_enabled ? dsp->preamp_gain : 1.0;

    bool any_band = false;
    if (dsp->eq_enabled) {
        for (int b = 0; b < CK_AUDIO_EQ_BANDS; ++b) {
            if (fabs(dsp->band_db[b]) > 0.05) {
                any_band = true;
                break;
            }
        }
    }

    double sum_sq_l = 0.0;
    double sum_sq_r = 0.0;
    double mono_buf[512];
    size_t ana_n = frames < 512 ? frames : 512;

    for (size_t i = 0; i < frames; ++i) {
        double l = (double)stereo_pcm[i * 2] / 32768.0;
        double r = (double)stereo_pcm[i * 2 + 1] / 32768.0;

        if (dsp->eq_enabled) {
            l *= pre;
            r *= pre;
            if (any_band) {
                for (int b = 0; b < CK_AUDIO_EQ_BANDS; ++b) {
                    if (fabs(dsp->band_db[b]) <= 0.05) continue;
                    CkAudioBiquad *bq = &dsp->bands[b];
                    double yl = bq->b0 * l + bq->z1_l;
                    bq->z1_l = bq->b1 * l - bq->a1 * yl + bq->z2_l;
                    bq->z2_l = bq->b2 * l - bq->a2 * yl;
                    l = yl;

                    double yr = bq->b0 * r + bq->z1_r;
                    bq->z1_r = bq->b1 * r - bq->a1 * yr + bq->z2_r;
                    bq->z2_r = bq->b2 * r - bq->a2 * yr;
                    r = yr;
                }
            }
        }

        l *= gain_l;
        r *= gain_r;

        stereo_pcm[i * 2]     = soft_clip_s16(l);
        stereo_pcm[i * 2 + 1] = soft_clip_s16(r);

        sum_sq_l += l * l;
        sum_sq_r += r * r;
        if (i < ana_n) {
            mono_buf[i] = 0.5 * (l + r);
        }
    }

    double rms_l = sqrt(sum_sq_l / (double)frames);
    double rms_r = sqrt(sum_sq_r / (double)frames);
    double db_l = rms_l > 1e-5 ? (20.0 * log10(rms_l) + 48.0) / 48.0 : 0.0;
    double db_r = rms_r > 1e-5 ? (20.0 * log10(rms_r) + 48.0) / 48.0 : 0.0;
    db_l = clamp_d(db_l, 0.0, 1.0) * 100.0;
    db_r = clamp_d(db_r, 0.0, 1.0) * 100.0;
    dsp->vu_l_smooth = db_l > dsp->vu_l_smooth ? db_l : dsp->vu_l_smooth * 0.82 + db_l * 0.18;
    dsp->vu_r_smooth = db_r > dsp->vu_r_smooth ? db_r : dsp->vu_r_smooth * 0.82 + db_r * 0.18;
    dsp->vis.vu_left  = (uint8_t)clamp_d(dsp->vu_l_smooth, 0.0, 100.0);
    dsp->vis.vu_right = (uint8_t)clamp_d(dsp->vu_r_smooth, 0.0, 100.0);

    for (int s = 0; s < CK_AUDIO_SCOPE_SAMPLES; ++s) {
        size_t idx = (size_t)s * ana_n / CK_AUDIO_SCOPE_SAMPLES;
        if (idx >= ana_n) idx = ana_n - 1;
        double v = clamp_d(mono_buf[idx] * 140.0, -100.0, 100.0);
        dsp->vis.scope[s] = (int8_t)lrint(v);
    }

    double sr = dsp->sample_rate > 8000 ? (double)dsp->sample_rate : 48000.0;
    for (int b = 0; b < CK_AUDIO_SPECTRUM_BANDS; ++b) {
        double pct = goertzel_pct(mono_buf, ana_n, sr, SPEC_FREQS[b], 1.0 + 0.16 * (double)b);
        if (pct >= dsp->spec_smooth[b]) dsp->spec_smooth[b] = pct;
        else dsp->spec_smooth[b] = dsp->spec_smooth[b] * 0.72 + pct * 0.28;

        if (dsp->spec_smooth[b] >= dsp->spec_peaks[b]) {
            dsp->spec_peaks[b] = dsp->spec_smooth[b];
        } else {
            dsp->spec_peaks[b] -= 2.2;
            if (dsp->spec_peaks[b] < dsp->spec_smooth[b]) dsp->spec_peaks[b] = dsp->spec_smooth[b];
        }
        dsp->vis.spectrum[b] = (uint8_t)clamp_d(dsp->spec_smooth[b], 0.0, 100.0);
        dsp->vis.peaks[b]    = (uint8_t)clamp_d(dsp->spec_peaks[b], 0.0, 100.0);
    }

    /* Live 10-band energy levels aligned exactly to the 10 EQ frequencies */
    for (int b = 0; b < CK_AUDIO_EQ_BANDS; ++b) {
        double pct = goertzel_pct(mono_buf, ana_n, sr, CK_AUDIO_EQ_FREQS[b], 1.0 + 0.22 * (double)b);
        if (pct >= dsp->eq_smooth[b]) dsp->eq_smooth[b] = pct;
        else dsp->eq_smooth[b] = dsp->eq_smooth[b] * 0.74 + pct * 0.26;
        dsp->vis.eq_levels[b] = (uint8_t)clamp_d(dsp->eq_smooth[b], 0.0, 100.0);
    }
}

void ck_audio_dsp_decay_vis(CkAudioDsp *dsp)
{
    if (!dsp) return;
    dsp->vu_l_smooth *= 0.75;
    dsp->vu_r_smooth *= 0.75;
    dsp->vis.vu_left  = (uint8_t)clamp_d(dsp->vu_l_smooth, 0.0, 100.0);
    dsp->vis.vu_right = (uint8_t)clamp_d(dsp->vu_r_smooth, 0.0, 100.0);

    for (int b = 0; b < CK_AUDIO_SPECTRUM_BANDS; ++b) {
        dsp->spec_smooth[b] *= 0.72;
        if (dsp->spec_smooth[b] < 0.8) dsp->spec_smooth[b] = 0.0;
        dsp->spec_peaks[b] -= 2.8;
        if (dsp->spec_peaks[b] < dsp->spec_smooth[b]) dsp->spec_peaks[b] = dsp->spec_smooth[b];
        dsp->vis.spectrum[b] = (uint8_t)clamp_d(dsp->spec_smooth[b], 0.0, 100.0);
        dsp->vis.peaks[b]    = (uint8_t)clamp_d(dsp->spec_peaks[b], 0.0, 100.0);
    }
    for (int b = 0; b < CK_AUDIO_EQ_BANDS; ++b) {
        dsp->eq_smooth[b] *= 0.74;
        if (dsp->eq_smooth[b] < 0.8) dsp->eq_smooth[b] = 0.0;
        dsp->vis.eq_levels[b] = (uint8_t)clamp_d(dsp->eq_smooth[b], 0.0, 100.0);
    }
    for (int s = 0; s < CK_AUDIO_SCOPE_SAMPLES; ++s) {
        dsp->vis.scope[s] = (int8_t)(dsp->vis.scope[s] / 2);
    }
}

void ck_audio_dsp_get_vis(const CkAudioDsp *dsp, CkAudioVisFrame *out_vis)
{
    if (!dsp || !out_vis) return;
    *out_vis = dsp->vis;
}
