#define _POSIX_C_SOURCE 200809L

#include "plasma_video_gen.h"
#include "video_icon_layout.h"
#include "../demos/plasma/plasma_renderer.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/imgutils.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PLASMA_MAX_WORKERS 6
#define PLASMA_DEMO_FPS    30
#define PLASMA_DEMO_FRAMES CK_PLASMA_RENDERER_TIME_STEPS /* 240 = exact 8.000 s 1-cycle loop */
#define PLASMA_AUDIO_SR    48000

static const CkPlasmaPresetInfo PRESETS[] = {
    { CK_PLASMA_PRESET_720P,  "720p",  "720p HD (1280x720)",        1280,  720, PLASMA_DEMO_FPS, PLASMA_DEMO_FRAMES },
    { CK_PLASMA_PRESET_1080P, "1080p", "1080p Full HD (1920x1080)", 1920, 1080, PLASMA_DEMO_FPS, PLASMA_DEMO_FRAMES },
    { CK_PLASMA_PRESET_1440P, "1440p", "1440p QHD (2560x1440)",     2560, 1440, PLASMA_DEMO_FPS, PLASMA_DEMO_FRAMES },
    { CK_PLASMA_PRESET_4K,    "4k",    "4K UHD (3840x2160)",        3840, 2160, PLASMA_DEMO_FPS, PLASMA_DEMO_FRAMES }
};

const CkPlasmaPresetInfo *ck_plasma_get_preset_info(CkPlasmaVideoPreset preset)
{
    int idx = (int)preset;
    if (idx < 0 || idx >= (int)(sizeof(PRESETS) / sizeof(PRESETS[0]))) {
        idx = 1;
    }
    return &PRESETS[idx];
}

static bool mkdir_parents(const char *dir_path)
{
    if (!dir_path || !dir_path[0]) return false;
    char partial[1024];
    size_t len = strlen(dir_path);
    if (len >= sizeof(partial)) return false;

    for (size_t i = 1; i <= len; ++i) {
        if (dir_path[i] == '/' || dir_path[i] == '\0') {
            memcpy(partial, dir_path, i);
            partial[i] = '\0';
            if (partial[0] != '\0') {
                if (mkdir(partial, 0755) != 0 && errno != EEXIST) {
                    struct stat st;
                    if (stat(partial, &st) != 0 || !S_ISDIR(st.st_mode)) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

#define PLASMA_DEMO_COMMENT_TAG "CK Core Plasma Esoteric Wind v4"

void ck_plasma_get_demo_video_path(CkPlasmaVideoPreset preset, char *out_path, size_t out_len)
{
    if (!out_path || out_len == 0) return;
    const CkPlasmaPresetInfo *info = ck_plasma_get_preset_info(preset);
    char vid_dir[1024];
    ck_video_resolve_videos_dir(vid_dir, sizeof(vid_dir));
    snprintf(out_path, out_len, "%s/ck-plasma-demo-%s.mp4", vid_dir, info->slug);
}

bool ck_plasma_demo_is_current(const char *mp4_path)
{
    if (!mp4_path || !mp4_path[0]) return false;
    struct stat st;
    if (stat(mp4_path, &st) != 0 || st.st_size < 8192) return false;

    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, mp4_path, NULL, NULL) < 0 || !fmt) {
        return false;
    }
    const AVDictionaryEntry *a = av_dict_get(fmt->metadata, "artist", NULL, 0);
    const AVDictionaryEntry *c = av_dict_get(fmt->metadata, "comment", NULL, 0);
    bool match = (a && a->value && strcmp(a->value, PLASMA_DEMO_COMMENT_TAG) == 0) ||
                 (c && c->value && strcmp(c->value, PLASMA_DEMO_COMMENT_TAG) == 0);
    avformat_close_input(&fmt);
    return match;
}

/* ---------- Multi-Threaded Ordered Frame Pool (<= 6 Workers) ---------- */

typedef struct {
    int frame_idx; /* -1 = empty, >=0 = ready */
    unsigned char *rgba;
} PlasmaSlot;

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t cv_prod;
    pthread_cond_t cv_cons;
    int width;
    int height;
    int total_frames;
    int next_claim;
    int next_consume;
    bool abort_flag;
    int slot_count;
    PlasmaSlot slots[PLASMA_MAX_WORKERS];
} PlasmaPool;

static void *plasma_worker_main(void *arg)
{
    PlasmaPool *pool = (PlasmaPool *)arg;
    size_t frame_bytes = (size_t)pool->width * (size_t)pool->height * 4u;
    unsigned char *local_buf = malloc(frame_bytes);
    if (!local_buf) return NULL;

    for (;;) {
        pthread_mutex_lock(&pool->lock);
        if (pool->abort_flag || pool->next_claim >= pool->total_frames) {
            pthread_mutex_unlock(&pool->lock);
            break;
        }
        int f = pool->next_claim++;
        pthread_mutex_unlock(&pool->lock);

        /* Exact sequence_id = 0 across frames 0..239 gives 100% C1-continuous 2pi loop */
        ck_plasma_render_frame(local_buf, pool->width, pool->height, f, 0);

        int slot_idx = f % pool->slot_count;
        pthread_mutex_lock(&pool->lock);
        while (!pool->abort_flag &&
               (pool->slots[slot_idx].frame_idx != -1 ||
                f >= pool->next_consume + pool->slot_count)) {
            pthread_cond_wait(&pool->cv_prod, &pool->lock);
        }
        if (pool->abort_flag) {
            pthread_mutex_unlock(&pool->lock);
            break;
        }
        memcpy(pool->slots[slot_idx].rgba, local_buf, frame_bytes);
        pool->slots[slot_idx].frame_idx = f;
        pthread_cond_broadcast(&pool->cv_cons);
        pthread_mutex_unlock(&pool->lock);
    }

    free(local_buf);
    return NULL;
}

/* ---------- Plasma-Formula-Driven Atmospheric Spherical Synthesizer ---------- */

#define PLASMA_PROBES     8
#define PLASMA_CTRL_STEPS 480

typedef struct {
    float phase_a, phase_b, freq_warp, couple;
    float bias, diff_gain, diff_gamma;
    float mix_rg, mix_rb, mix_gr, mix_gb, mix_br, mix_bg;
} PlasmaAudioSeqParams;

static inline uint32_t audio_xs32(uint32_t *st)
{
    uint32_t x = *st;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *st = x;
    return x;
}

static inline float audio_u01(uint32_t *st)
{
    return (float)((audio_xs32(st) >> 8) & 0x00FFFFFFu) * (1.0f / 16777215.0f);
}

static inline float audio_rrange(uint32_t *st, float lo, float hi)
{
    return lo + (hi - lo) * audio_u01(st);
}

static PlasmaAudioSeqParams make_plasma_seq0_params(void)
{
    uint32_t s = 0u;
    s ^= 0x9E3779B9u;
    s *= 0x85EBCA6Bu;
    s ^= s >> 13;
    s *= 0xC2B2AE35u;
    s ^= s >> 16;
    if (s == 0) s = 1u;

    const float pi_f = 3.14159265358979323846f;
    PlasmaAudioSeqParams p;
    p.phase_a    = audio_rrange(&s, -2.0f * pi_f, 2.0f * pi_f);
    p.phase_b    = audio_rrange(&s, -2.0f * pi_f, 2.0f * pi_f);
    p.freq_warp  = audio_rrange(&s, -0.03f, 0.03f);
    p.couple     = audio_rrange(&s, -0.02f, 0.02f);
    p.bias       = 0.7f + audio_rrange(&s, -0.12f, 0.12f);
    p.diff_gain  = 1.0f + audio_rrange(&s, -0.20f, 0.20f);
    p.diff_gamma = 1.0f + audio_rrange(&s, -0.25f, 0.25f);
    p.mix_rg     = audio_rrange(&s, -0.18f, 0.18f);
    p.mix_rb     = audio_rrange(&s, -0.18f, 0.18f);
    p.mix_gr     = audio_rrange(&s, -0.18f, 0.18f);
    p.mix_gb     = audio_rrange(&s, -0.18f, 0.18f);
    p.mix_br     = audio_rrange(&s, -0.18f, 0.18f);
    p.mix_bg     = audio_rrange(&s, -0.18f, 0.18f);
    return p;
}

static inline float clamp01f(float v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

/* Evaluate the exact 8-iteration plasma field equation from plasma_renderer.c
 * at normalized ring point (p_x, p_y) and loop angle `time` in [0, 2*pi). */
static void eval_plasma_field_point(const PlasmaAudioSeqParams *sp,
                                    float p_x, float p_y, float time,
                                    float *out_r, float *out_g, float *out_b,
                                    float *out_vx, float *out_vy)
{
    const float env = 0.5f * (1.0f - cosf(time));
    const float phase_a    = time + env * sp->phase_a;
    const float phase_b    = time + env * sp->phase_b;
    const float k          = 1.0f + env * sp->freq_warp;
    const float cpl        = env * sp->couple;
    const float bias       = 0.7f + env * (sp->bias - 0.7f);
    const float diff_gain  = 1.0f + env * (sp->diff_gain - 1.0f);
    const float diff_gamma = 1.0f + env * (sp->diff_gamma - 1.0f);

    const float dot = p_x * p_x + p_y * p_y;
    const float l_val = 4.0f - 4.0f * fabsf(0.7f - dot);
    float v_x = p_x * l_val;
    float v_y = p_y * l_val;
    float o0 = 0.0f, o1 = 0.0f, o2 = 0.0f;

    for (int iy = 1; iy <= CK_PLASMA_RENDERER_ITERATIONS; ++iy) {
        const float fiy = (float)iy;
        float tx = cosf((v_y * fiy) * k + phase_a) / fiy + bias;
        float ty = cosf((v_x * fiy) * k + fiy + phase_b) / fiy + bias;
        v_x += tx;
        v_y += ty;
        if (fabsf(cpl) > 0.0f) {
            const float vx = v_x, vy = v_y;
            v_x = vx + cpl * vy;
            v_y = vy - cpl * vx;
        }
        float diff = fabsf(v_x - v_y) * diff_gain;
        if (diff < 1e-6f) diff = 1e-6f;
        diff = powf(diff, diff_gamma);
        o0 += (sinf(v_x) + 1.0f) * diff;
        o1 += (sinf(v_y) + 1.0f) * diff;
        o2 += (sinf(v_y) + 1.0f) * diff;
    }

    const float l_adj = l_val - 4.0f;
    float t0 = expf(p_y + l_adj) * 5.0f;
    float t1 = expf(-p_y + l_adj) * 5.0f;
    float t2 = expf(-2.0f * p_y + l_adj) * 5.0f;

    float r = (fabsf(o0) > 1e-6f) ? tanhf(t0 / o0) : 0.0f;
    float g = (fabsf(o1) > 1e-6f) ? tanhf(t1 / o1) : 0.0f;
    float b = (fabsf(o2) > 1e-6f) ? tanhf(t2 / o2) : 0.0f;

    *out_r  = clamp01f(r + env * sp->mix_rg * g + env * sp->mix_rb * b);
    *out_g  = clamp01f(g + env * sp->mix_gr * r + env * sp->mix_gb * b);
    *out_b  = clamp01f(b + env * sp->mix_br * r + env * sp->mix_bg * g);
    *out_vx = v_x;
    *out_vy = v_y;
}

typedef struct {
    float *buf;
    int len;
    int idx;
    float lp_state;
} CombLine;

typedef struct {
    float *buf;
    int len;
    int idx;
} AllpassLine;

static inline float comb_process(CombLine *c, float x, float fb, float damp)
{
    float y = c->buf[c->idx];
    c->lp_state = y * (1.0f - damp) + c->lp_state * damp;
    c->buf[c->idx] = x + c->lp_state * fb;
    if (++c->idx >= c->len) c->idx = 0;
    return y;
}

static inline float allpass_process(AllpassLine *a, float x, float g)
{
    float b_out = a->buf[a->idx];
    float y = -g * x + b_out;
    a->buf[a->idx] = x + g * y;
    if (++a->idx >= a->len) a->idx = 0;
    return y;
}

void ck_plasma_synthesize_soundtrack(float *out_stereo_pcm, int total_samples)
{
    if (!out_stereo_pcm || total_samples <= 0) return;

    /* Quiet Esoteric Wind & Canyon-Breeze Soundscape (v4):
     *  - ZERO sine/pitched oscillators anywhere: 100% organic filtered wind currents!
     *  - Three independent stereo wind streams modulated by the 8-iteration plasma vortex:
     *      1. Deep velvet silk-breeze swells (220..620 Hz gentle 2-pole low/bandpass gusts)
     *      2. Esoteric "singing canyon / hollow reed" wind formants gliding smoothly
     *         across 380..1550 Hz as the cyan & crimson plasma swirls rotate
     *      3. Whisper-soft high starlight mist (1200..2600 Hz)
     *  - Immersed in a 2-pass circular velvet space reverb for seamless 8.000s looping,
     *    and mastered at a calm, quiet peak amplitude (~0.12 = -18.4 dBFS). */
    const double two_pi = 6.28318530717958647692;
    const PlasmaAudioSeqParams sp = make_plasma_seq0_params();
    const float ring_r = sqrtf(0.70f);

    float *ctrl_cyan = calloc(PLASMA_CTRL_STEPS, sizeof(float));
    float *ctrl_warm = calloc(PLASMA_CTRL_STEPS, sizeof(float));
    float *ctrl_vxl  = calloc(PLASMA_CTRL_STEPS, sizeof(float));
    float *ctrl_vyr  = calloc(PLASMA_CTRL_STEPS, sizeof(float));
    float *dry_buf   = calloc((size_t)total_samples * 2u, sizeof(float));

    static const int comb_lens_l[4] = { 1693, 1997, 2311, 2689 };
    static const int comb_lens_r[4] = { 1759, 2063, 2381, 2753 };
    static const int ap_lens_l[2]   = { 383, 127 };
    static const int ap_lens_r[2]   = { 419, 149 };

    CombLine combs_l[4] = {{0}}, combs_r[4] = {{0}};
    AllpassLine aps_l[2] = {{0}}, aps_r[2] = {{0}};

    bool ok = (ctrl_cyan && ctrl_warm && ctrl_vxl && ctrl_vyr && dry_buf);
    for (int i = 0; i < 4; ++i) {
        combs_l[i].len = comb_lens_l[i];
        combs_r[i].len = comb_lens_r[i];
        combs_l[i].buf = calloc((size_t)comb_lens_l[i], sizeof(float));
        combs_r[i].buf = calloc((size_t)comb_lens_r[i], sizeof(float));
        if (!combs_l[i].buf || !combs_r[i].buf) ok = false;
    }
    for (int i = 0; i < 2; ++i) {
        aps_l[i].len = ap_lens_l[i];
        aps_r[i].len = ap_lens_r[i];
        aps_l[i].buf = calloc((size_t)ap_lens_l[i], sizeof(float));
        aps_r[i].buf = calloc((size_t)ap_lens_r[i], sizeof(float));
        if (!aps_l[i].buf || !aps_r[i].buf) ok = false;
    }

    if (!ok) {
        memset(out_stereo_pcm, 0, (size_t)total_samples * 2u * sizeof(float));
        goto cleanup;
    }

    /* 1. Sample plasma swirl trajectories around the luminous ring */
    for (int s = 0; s < PLASMA_CTRL_STEPS; ++s) {
        float t_ang = (float)((double)s / (double)PLASMA_CTRL_STEPS * two_pi);
        float c_sum = 0.0f, w_sum = 0.0f, vl_sum = 0.0f, vr_sum = 0.0f;
        for (int m = 0; m < PLASMA_PROBES; ++m) {
            float ang = 0.30f + (float)m * (float)(two_pi / PLASMA_PROBES);
            float px = ring_r * cosf(ang);
            float py = ring_r * sinf(ang);
            float r = 0.0f, g = 0.0f, b = 0.0f, vx = 0.0f, vy = 0.0f;
            eval_plasma_field_point(&sp, px, py, t_ang, &r, &g, &b, &vx, &vy);
            c_sum += 0.45f * g + 0.75f * b;
            w_sum += 0.80f * r + 0.25f * g;
            if (px < 0.0f) vl_sum += 0.5f + 0.5f * sinf(vx * 0.55f);
            else           vr_sum += 0.5f + 0.5f * cosf(vy * 0.55f);
        }
        ctrl_cyan[s] = clamp01f(c_sum / (float)PLASMA_PROBES);
        ctrl_warm[s] = clamp01f(w_sum / (float)PLASMA_PROBES);
        ctrl_vxl[s]  = clamp01f(vl_sum / (float)(PLASMA_PROBES / 2));
        ctrl_vyr[s]  = clamp01f(vr_sum / (float)(PLASMA_PROBES / 2));
    }

    /* 2. Two-pass circular synthesis of sweeping stereo wind currents (100% periodic!) */
    {
        float br_l = 0.0f, br_r = 0.0f;
        /* Current A: Warm velvet breeze SVF */
        float w1_lp_l = 0.0f, w1_bp_l = 0.0f, w1_lp_r = 0.0f, w1_bp_r = 0.0f;
        /* Current B: Esoteric hollow-canyon / singing-wind formant 1 */
        float f1_lp_l = 0.0f, f1_bp_l = 0.0f, f1_lp_r = 0.0f, f1_bp_r = 0.0f;
        /* Current C: Counter-drifting ethereal singing-wind formant 2 */
        float f2_lp_l = 0.0f, f2_bp_l = 0.0f, f2_lp_r = 0.0f, f2_bp_r = 0.0f;
        /* Current D: Soft high-altitude mist */
        float m_lp_l = 0.0f, m_bp_l = 0.0f, m_lp_r = 0.0f, m_bp_r = 0.0f;

        for (int pass = 0; pass < 2; ++pass) {
            uint32_t rng_l = 0x51A510DEu;
            uint32_t rng_r = 0xC051CAFEu;
            for (int s = 0; s < total_samples; ++s) {
                double u = (double)s / (double)total_samples;
                double ctrl_pos = u * (double)PLASMA_CTRL_STEPS;
                int c0 = (int)ctrl_pos;
                if (c0 >= PLASMA_CTRL_STEPS) c0 = 0;
                int c1 = (c0 + 1) % PLASMA_CTRL_STEPS;
                float frac = (float)(ctrl_pos - (double)c0);

                float cyan = ctrl_cyan[c0] + frac * (ctrl_cyan[c1] - ctrl_cyan[c0]);
                float warm = ctrl_warm[c0] + frac * (ctrl_warm[c1] - ctrl_warm[c0]);
                float vxl  = ctrl_vxl[c0]  + frac * (ctrl_vxl[c1]  - ctrl_vxl[c0]);
                float vyr  = ctrl_vyr[c0]  + frac * (ctrl_vyr[c1]  - ctrl_vyr[c0]);

                /* Smooth pink/brown air turbulence source */
                float wl = audio_u01(&rng_l) * 2.0f - 1.0f;
                float wr = audio_u01(&rng_r) * 2.0f - 1.0f;
                br_l = 0.92f * br_l + 0.08f * wl;
                br_r = 0.92f * br_r + 0.08f * wr;

                /* Slow organic wind-gust envelopes (swell & recede across left/right) */
                float gust_l = (float)(0.22 + 0.78 * pow(0.5 - 0.5 * cos(two_pi * u + 0.4), 1.5))
                             * (0.55f + 0.45f * warm);
                float gust_r = (float)(0.22 + 0.78 * pow(0.5 - 0.5 * cos(two_pi * u + 2.9), 1.5))
                             * (0.55f + 0.45f * cyan);
                float swirl_gust = (float)(0.28 + 0.72 * (0.5 + 0.5 * sin(two_pi * 2.0 * u - 0.8)));

                /* Current A: Deep warm silk breeze (240..580 Hz wide bandpass, Q ~ 1.3) */
                float fc_w1_l = 240.0f + 320.0f * (0.5f * warm + 0.5f * vxl);
                float fc_w1_r = 260.0f + 320.0f * (0.5f * cyan + 0.5f * vyr);
                float fw1_l = 2.0f * sinf(3.14159265f * fc_w1_l / (float)PLASMA_AUDIO_SR);
                float fw1_r = 2.0f * sinf(3.14159265f * fc_w1_r / (float)PLASMA_AUDIO_SR);
                w1_bp_l += fw1_l * (br_l - w1_lp_l - 0.75f * w1_bp_l);
                w1_lp_l += fw1_l * w1_bp_l;
                w1_bp_r += fw1_r * (br_r - w1_lp_r - 0.75f * w1_bp_r);
                w1_lp_r += fw1_r * w1_bp_r;

                /* Current B: Esoteric hollow-canyon singing wind 1 (gliding 360..1180 Hz, Q ~ 5.5) */
                float sweep1 = 0.5f + 0.5f * sinf((float)(two_pi * u) + 1.4f * vxl);
                float sweep2 = 0.5f + 0.5f * cosf((float)(two_pi * u) + 1.4f * vyr);
                float fc_f1_l = 360.0f * powf(3.2f, sweep1);
                float fc_f1_r = 390.0f * powf(3.1f, sweep2);
                float ff1_l = 2.0f * sinf(3.14159265f * fc_f1_l / (float)PLASMA_AUDIO_SR);
                float ff1_r = 2.0f * sinf(3.14159265f * fc_f1_r / (float)PLASMA_AUDIO_SR);
                f1_bp_l += ff1_l * (wl * 0.35f + br_l * 0.65f - f1_lp_l - 0.18f * f1_bp_l);
                f1_lp_l += ff1_l * f1_bp_l;
                f1_bp_r += ff1_r * (wr * 0.35f + br_r * 0.65f - f1_lp_r - 0.18f * f1_bp_r);
                f1_lp_r += ff1_r * f1_bp_r;

                /* Current C: Upper singing crystal-wind formant 2 (gliding 680..1950 Hz, Q ~ 4.5) */
                float sweep3 = 0.5f + 0.5f * sinf((float)(two_pi * 2.0 * u + 1.1) + cyan);
                float sweep4 = 0.5f + 0.5f * cosf((float)(two_pi * 2.0 * u + 2.4) + warm);
                float fc_f2_l = 680.0f * powf(2.8f, sweep3);
                float fc_f2_r = 720.0f * powf(2.7f, sweep4);
                float ff2_l = 2.0f * sinf(3.14159265f * fc_f2_l / (float)PLASMA_AUDIO_SR);
                float ff2_r = 2.0f * sinf(3.14159265f * fc_f2_r / (float)PLASMA_AUDIO_SR);
                f2_bp_l += ff2_l * (wl * 0.5f - f2_lp_l - 0.22f * f2_bp_l);
                f2_lp_l += ff2_l * f2_bp_l;
                f2_bp_r += ff2_r * (wr * 0.5f - f2_lp_r - 0.22f * f2_bp_r);
                f2_lp_r += ff2_r * f2_bp_r;

                /* Current D: Gentle high starlight mist (1300..2800 Hz wide air, Q ~ 1.8) */
                float fc_m = 1350.0f + 1350.0f * cyan;
                float fm = 2.0f * sinf(3.14159265f * fc_m / (float)PLASMA_AUDIO_SR);
                m_bp_l += fm * (wl - m_lp_l - 0.55f * m_bp_l);
                m_lp_l += fm * m_bp_l;
                m_bp_r += fm * (wr - m_lp_r - 0.55f * m_bp_r);
                m_lp_r += fm * m_bp_r;

                if (pass == 1) {
                    float out_l = w1_bp_l * (0.55f * gust_l)
                                + f1_bp_l * (0.19f * swirl_gust)
                                + f2_bp_l * (0.11f * gust_r)
                                + m_bp_l  * (0.045f * swirl_gust * cyan);
                    float out_r = w1_bp_r * (0.55f * gust_r)
                                + f1_bp_r * (0.19f * swirl_gust)
                                + f2_bp_r * (0.11f * gust_l)
                                + m_bp_r  * (0.045f * swirl_gust * cyan);
                    /* Smooth cross-breeze stereo movement */
                    dry_buf[s * 2]     = out_l * 0.85f + out_r * 0.15f;
                    dry_buf[s * 2 + 1] = out_r * 0.85f + out_l * 0.15f;
                }
            }
        }
    }

    /* 3. Two-pass circular Dark-Velvet Canyon Reverb (100% seamless across 8.000s -> 0.000s) */
    for (int pass = 0; pass < 2; ++pass) {
        for (int s = 0; s < total_samples; ++s) {
            float dl = dry_buf[s * 2];
            float dr = dry_buf[s * 2 + 1];
            float rin_l = (dl + dr * 0.25f) * 0.28f;
            float rin_r = (dr + dl * 0.25f) * 0.28f;
            float rl = 0.0f, rr = 0.0f;
            for (int c = 0; c < 4; ++c) {
                rl += comb_process(&combs_l[c], rin_l, 0.84f, 0.52f);
                rr += comb_process(&combs_r[c], rin_r, 0.84f, 0.52f);
            }
            for (int a = 0; a < 2; ++a) {
                rl = allpass_process(&aps_l[a], rl, 0.54f);
                rr = allpass_process(&aps_r[a], rr, 0.54f);
            }
            if (pass == 1) {
                out_stereo_pcm[s * 2]     = dl * 0.62f + rl * 0.52f;
                out_stereo_pcm[s * 2 + 1] = dr * 0.62f + rr * 0.52f;
            }
        }
    }

    /* 4. Circular 130 Hz high-pass (no low rumble) + QUIET master level (peak = 0.12 = -18.4 dBFS!) */
    {
        const float hp_a = expf(-2.0f * 3.14159265f * 130.0f / (float)PLASMA_AUDIO_SR);
        float xprev_l = 0.0f, yprev_l = 0.0f;
        float xprev_r = 0.0f, yprev_r = 0.0f;
        for (int pass = 0; pass < 2; ++pass) {
            for (int s = 0; s < total_samples; ++s) {
                float xl = out_stereo_pcm[s * 2];
                float xr = out_stereo_pcm[s * 2 + 1];
                float yl = hp_a * (yprev_l + xl - xprev_l);
                float yr = hp_a * (yprev_r + xr - xprev_r);
                xprev_l = xl; yprev_l = yl;
                xprev_r = xr; yprev_r = yr;
                if (pass == 1) {
                    out_stereo_pcm[s * 2]     = yl;
                    out_stereo_pcm[s * 2 + 1] = yr;
                }
            }
        }

        float peak = 1e-5f;
        for (int i = 0; i < total_samples * 2; ++i) {
            float a = fabsf(out_stereo_pcm[i]);
            if (a > peak) peak = a;
        }
        /* Gentle, quiet background wind level (~12% full scale = -18.4 dBFS peak) */
        float quiet_gain = 0.12f / peak;
        for (int i = 0; i < total_samples * 2; ++i) {
            out_stereo_pcm[i] *= quiet_gain;
        }
    }

cleanup:
    free(ctrl_cyan);
    free(ctrl_warm);
    free(ctrl_vxl);
    free(ctrl_vyr);
    free(dry_buf);
    for (int i = 0; i < 4; ++i) {
        free(combs_l[i].buf);
        free(combs_r[i].buf);
    }
    for (int i = 0; i < 2; ++i) {
        free(aps_l[i].buf);
        free(aps_r[i].buf);
    }
}

static bool drain_packets_to_muxer(AVCodecContext *enc, AVStream *st,
                                   AVFormatContext *oc, AVPacket *pkt)
{
    for (;;) {
        int ret = avcodec_receive_packet(enc, pkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return true;
        }
        if (ret < 0) {
            return false;
        }
        av_packet_rescale_ts(pkt, enc->time_base, st->time_base);
        pkt->stream_index = st->index;
        ret = av_interleaved_write_frame(oc, pkt);
        av_packet_unref(pkt);
        if (ret < 0) return false;
    }
}

bool ck_plasma_encode_demo_mp4(int width, int height,
                               const char *title_tag,
                               const char *out_mp4_path,
                               CkPlasmaProgressFn progress_cb,
                               void *user_data,
                               char *err_buf, size_t err_len)
{
    char local_err[256];
    if (!err_buf || err_len == 0) {
        err_buf = local_err;
        err_len = sizeof(local_err);
    }
    err_buf[0] = '\0';

    if (width < 64 || height < 64 || !out_mp4_path || !out_mp4_path[0]) {
        snprintf(err_buf, err_len, "Invalid video parameters");
        return false;
    }
    width &= ~1;
    height &= ~1;

    char parent_dir[1024];
    snprintf(parent_dir, sizeof(parent_dir), "%s", out_mp4_path);
    char *slash = strrchr(parent_dir, '/');
    if (slash && slash != parent_dir) {
        *slash = '\0';
        if (!mkdir_parents(parent_dir)) {
            snprintf(err_buf, err_len, "Cannot create directory %s", parent_dir);
            return false;
        }
    }

    char tmp_path[1150];
    if (slash) {
        snprintf(tmp_path, sizeof(tmp_path), "%s/.%s.part-%d",
                 parent_dir, slash + 1, (int)getpid());
    } else {
        snprintf(tmp_path, sizeof(tmp_path), ".%s.part-%d", out_mp4_path, (int)getpid());
    }

    av_log_set_level(AV_LOG_ERROR);

    AVFormatContext *oc = NULL;
    if (avformat_alloc_output_context2(&oc, NULL, "mp4", tmp_path) < 0 || !oc) {
        snprintf(err_buf, err_len, "Failed to allocate MP4 muxer context");
        return false;
    }

    if (title_tag && title_tag[0]) {
        av_dict_set(&oc->metadata, "title", title_tag, 0);
    }
    av_dict_set(&oc->metadata, "artist", PLASMA_DEMO_COMMENT_TAG, 0);
    av_dict_set(&oc->metadata, "comment", PLASMA_DEMO_COMMENT_TAG, 0);

    /* 1. Configure Video Encoder (prefer libx264, fallback to built-in mpeg4) */
    const AVCodec *vcodec = avcodec_find_encoder_by_name("libx264");
    bool is_x264 = (vcodec != NULL);
    if (!vcodec) {
        vcodec = avcodec_find_encoder(AV_CODEC_ID_H264);
    }
    if (!vcodec) {
        vcodec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    }
    if (!vcodec) {
        avformat_free_context(oc);
        snprintf(err_buf, err_len, "No suitable MP4 video encoder (libx264/mpeg4) found");
        return false;
    }

    AVStream *vst = avformat_new_stream(oc, NULL);
    AVCodecContext *venc = avcodec_alloc_context3(vcodec);
    if (!vst || !venc) {
        if (venc) avcodec_free_context(&venc);
        avformat_free_context(oc);
        snprintf(err_buf, err_len, "Failed to allocate video encoder stream");
        return false;
    }

    venc->width = width;
    venc->height = height;
    venc->time_base = (AVRational){ 1, PLASMA_DEMO_FPS };
    venc->framerate = (AVRational){ PLASMA_DEMO_FPS, 1 };
    venc->pix_fmt = AV_PIX_FMT_YUV420P;
    venc->gop_size = 30;
    venc->max_b_frames = 0; /* Zero B-frame reorder latency for instant frame-0 loop seek */
    venc->thread_count = 2;
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) {
        venc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    AVDictionary *vopts = NULL;
    if (is_x264) {
        av_dict_set(&vopts, "preset", "veryfast", 0);
        av_dict_set(&vopts, "crf", "18", 0);
    } else {
        venc->bit_rate = (int64_t)width * (int64_t)height * 6LL;
    }

    if (avcodec_open2(venc, vcodec, &vopts) < 0) {
        av_dict_free(&vopts);
        avcodec_free_context(&venc);
        avformat_free_context(oc);
        snprintf(err_buf, err_len, "Failed to open video encoder");
        return false;
    }
    av_dict_free(&vopts);
    vst->time_base = venc->time_base;
    avcodec_parameters_from_context(vst->codecpar, venc);

    /* 2. Configure Stereo AAC Audio Stream (384,000 samples = exact 8.000 s @ 48 kHz) */
    const AVCodec *acodec = avcodec_find_encoder(AV_CODEC_ID_AAC);
    AVStream *ast = NULL;
    AVCodecContext *aenc = NULL;
    SwrContext *swr = NULL;
    AVFrame *aframe = NULL;

    if (acodec) {
        ast = avformat_new_stream(oc, NULL);
        aenc = avcodec_alloc_context3(acodec);
        if (ast && aenc) {
            aenc->sample_fmt = AV_SAMPLE_FMT_FLTP;
            aenc->bit_rate = 192000;
            aenc->sample_rate = PLASMA_AUDIO_SR;
            aenc->time_base = (AVRational){ 1, PLASMA_AUDIO_SR };
            av_channel_layout_default(&aenc->ch_layout, 2);
            if (oc->oformat->flags & AVFMT_GLOBALHEADER) {
                aenc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            }
            if (avcodec_open2(aenc, acodec, NULL) >= 0) {
                ast->time_base = aenc->time_base;
                avcodec_parameters_from_context(ast->codecpar, aenc);

                AVChannelLayout in_ch = AV_CHANNEL_LAYOUT_STEREO;
                if (swr_alloc_set_opts2(&swr,
                                        &aenc->ch_layout, aenc->sample_fmt, PLASMA_AUDIO_SR,
                                        &in_ch, AV_SAMPLE_FMT_FLT, PLASMA_AUDIO_SR,
                                        0, NULL) == 0 && swr_init(swr) >= 0) {
                    aframe = av_frame_alloc();
                    aframe->nb_samples = aenc->frame_size > 0 ? aenc->frame_size : 1024;
                    aframe->format = aenc->sample_fmt;
                    av_channel_layout_copy(&aframe->ch_layout, &aenc->ch_layout);
                    av_frame_get_buffer(aframe, 0);
                }
            } else {
                avcodec_free_context(&aenc);
                aenc = NULL;
            }
        }
    }

    if (!(oc->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&oc->pb, tmp_path, AVIO_FLAG_WRITE) < 0) {
            if (aframe) av_frame_free(&aframe);
            if (swr) swr_free(&swr);
            if (aenc) avcodec_free_context(&aenc);
            avcodec_free_context(&venc);
            avformat_free_context(oc);
            snprintf(err_buf, err_len, "Cannot open %s for writing", tmp_path);
            return false;
        }
    }

    AVDictionary *mux_opts = NULL;
    av_dict_set(&mux_opts, "movflags", "+faststart", 0);
    if (avformat_write_header(oc, &mux_opts) < 0) {
        av_dict_free(&mux_opts);
        avio_closep(&oc->pb);
        unlink(tmp_path);
        if (aframe) av_frame_free(&aframe);
        if (swr) swr_free(&swr);
        if (aenc) avcodec_free_context(&aenc);
        avcodec_free_context(&venc);
        avformat_free_context(oc);
        snprintf(err_buf, err_len, "Failed to write MP4 header");
        return false;
    }
    av_dict_free(&mux_opts);

    AVFrame *vframe = av_frame_alloc();
    vframe->format = venc->pix_fmt;
    vframe->width = width;
    vframe->height = height;
    av_frame_get_buffer(vframe, 32);

    struct SwsContext *sws = sws_getContext(width, height, AV_PIX_FMT_RGBA,
                                            width, height, AV_PIX_FMT_YUV420P,
                                            SWS_BILINEAR, NULL, NULL, NULL);
    AVPacket *pkt = av_packet_alloc();

    /* Launch up to 6 worker threads to render frames 0..239 in parallel */
    long ncpus = sysconf(_SC_NPROCESSORS_ONLN);
    int nworkers = (ncpus > 1) ? (int)ncpus : 2;
    if (nworkers > PLASMA_MAX_WORKERS) nworkers = PLASMA_MAX_WORKERS;

    PlasmaPool pool;
    memset(&pool, 0, sizeof(pool));
    pthread_mutex_init(&pool.lock, NULL);
    pthread_cond_init(&pool.cv_prod, NULL);
    pthread_cond_init(&pool.cv_cons, NULL);
    pool.width = width;
    pool.height = height;
    pool.total_frames = PLASMA_DEMO_FRAMES;
    pool.slot_count = nworkers;

    size_t rgba_bytes = (size_t)width * (size_t)height * 4u;
    bool alloc_ok = (sws != NULL && pkt != NULL);
    for (int i = 0; i < pool.slot_count; ++i) {
        pool.slots[i].frame_idx = -1;
        pool.slots[i].rgba = malloc(rgba_bytes);
        if (!pool.slots[i].rgba) alloc_ok = false;
    }

    pthread_t threads[PLASMA_MAX_WORKERS];
    int started_threads = 0;
    if (alloc_ok) {
        for (int i = 0; i < nworkers; ++i) {
            if (pthread_create(&threads[i], NULL, plasma_worker_main, &pool) == 0) {
                started_threads++;
            }
        }
    }

    bool ok = alloc_ok && (started_threads > 0);
    int64_t total_audio_samples = ((int64_t)PLASMA_DEMO_FRAMES * (int64_t)PLASMA_AUDIO_SR) / PLASMA_DEMO_FPS;
    int64_t audio_pts = 0;
    float *full_soundtrack = NULL;
    if (ok && aenc && swr && aframe) {
        full_soundtrack = malloc((size_t)total_audio_samples * 2u * sizeof(float));
        if (full_soundtrack) {
            ck_plasma_synthesize_soundtrack(full_soundtrack, (int)total_audio_samples);
        }
    }

    for (int f = 0; ok && f < PLASMA_DEMO_FRAMES; ++f) {
        if (progress_cb && !progress_cb(user_data, f, PLASMA_DEMO_FRAMES)) {
            pthread_mutex_lock(&pool.lock);
            pool.abort_flag = true;
            pthread_cond_broadcast(&pool.cv_prod);
            pthread_cond_broadcast(&pool.cv_cons);
            pthread_mutex_unlock(&pool.lock);
            ok = false;
            snprintf(err_buf, err_len, "Demo video rendering cancelled.");
            break;
        }

        int slot_idx = f % pool.slot_count;
        pthread_mutex_lock(&pool.lock);
        while (!pool.abort_flag && pool.slots[slot_idx].frame_idx != f) {
            pthread_cond_wait(&pool.cv_cons, &pool.lock);
        }
        if (pool.abort_flag) {
            pthread_mutex_unlock(&pool.lock);
            ok = false;
            break;
        }

        av_frame_make_writable(vframe);
        const uint8_t *src_slice[1] = { pool.slots[slot_idx].rgba };
        int src_stride[1] = { width * 4 };
        sws_scale(sws, src_slice, src_stride, 0, height, vframe->data, vframe->linesize);

        pool.slots[slot_idx].frame_idx = -1;
        pool.next_consume = f + 1;
        pthread_cond_broadcast(&pool.cv_prod);
        pthread_mutex_unlock(&pool.lock);

        vframe->pts = f;
        if (avcodec_send_frame(venc, vframe) < 0 ||
            !drain_packets_to_muxer(venc, vst, oc, pkt)) {
            ok = false;
            snprintf(err_buf, err_len, "Video frame encode failed");
            break;
        }

        /* Interleave matching audio packets up to current video timestamp */
        int64_t target_audio = ((int64_t)(f + 1) * (int64_t)PLASMA_AUDIO_SR) / PLASMA_DEMO_FPS;
        while (ok && aenc && swr && aframe && full_soundtrack &&
               audio_pts + aframe->nb_samples <= target_audio &&
               audio_pts + aframe->nb_samples <= total_audio_samples) {
            int n = aframe->nb_samples;
            av_frame_make_writable(aframe);
            const uint8_t *in_ptr[1] = { (const uint8_t *)(full_soundtrack + audio_pts * 2) };
            swr_convert(swr, aframe->data, n, in_ptr, n);
            aframe->pts = audio_pts;
            audio_pts += n;
            if (avcodec_send_frame(aenc, aframe) < 0 ||
                !drain_packets_to_muxer(aenc, ast, oc, pkt)) {
                ok = false;
                break;
            }
        }
    }

    if (!ok) {
        pthread_mutex_lock(&pool.lock);
        pool.abort_flag = true;
        pthread_cond_broadcast(&pool.cv_prod);
        pthread_cond_broadcast(&pool.cv_cons);
        pthread_mutex_unlock(&pool.lock);
    }

    for (int i = 0; i < started_threads; ++i) {
        pthread_join(threads[i], NULL);
    }
    for (int i = 0; i < pool.slot_count; ++i) {
        free(pool.slots[i].rgba);
    }
    pthread_cond_destroy(&pool.cv_cons);
    pthread_cond_destroy(&pool.cv_prod);
    pthread_mutex_destroy(&pool.lock);

    if (ok) {
        if (progress_cb) {
            (void)progress_cb(user_data, PLASMA_DEMO_FRAMES, PLASMA_DEMO_FRAMES);
        }
        avcodec_send_frame(venc, NULL);
        drain_packets_to_muxer(venc, vst, oc, pkt);
        if (aenc) {
            avcodec_send_frame(aenc, NULL);
            drain_packets_to_muxer(aenc, ast, oc, pkt);
        }
        if (av_write_trailer(oc) < 0) {
            ok = false;
            snprintf(err_buf, err_len, "Failed to finalize MP4 trailer");
        }
    }

    free(full_soundtrack);
    if (pkt) av_packet_free(&pkt);
    if (sws) sws_freeContext(sws);
    if (vframe) av_frame_free(&vframe);
    if (aframe) av_frame_free(&aframe);
    if (swr) swr_free(&swr);
    if (aenc) avcodec_free_context(&aenc);
    avcodec_free_context(&venc);
    if (!(oc->oformat->flags & AVFMT_NOFILE)) {
        avio_closep(&oc->pb);
    }
    avformat_free_context(oc);

    if (ok) {
        if (rename(tmp_path, out_mp4_path) != 0) {
            unlink(tmp_path);
            snprintf(err_buf, err_len, "Failed to rename %s", out_mp4_path);
            return false;
        }
        return true;
    }

    unlink(tmp_path);
    return false;
}
