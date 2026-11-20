#define _POSIX_C_SOURCE 200809L

#include "audio_engine.h"
#include "playlist.h"
#include "../shared/midi/smf_parser.h"
#include "../shared/midi/soundfont_catalog.h"

#ifdef HAVE_FFMPEG
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#endif

#include <alsa/asoundlib.h>
#include <fluidsynth.h>
#include <pulse/error.h>
#include <pulse/simple.h>

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define AUDIO_OUT_SR     48000
#define BLOCK_FRAMES     512

typedef enum {
    SRC_NONE = 0,
    SRC_MIDI,
    SRC_FFMPEG,
    SRC_WAV
} AudioSourceKind;

struct CkAudioEngine {
    pthread_mutex_t lock;
    pthread_cond_t cv;
    pthread_t worker;
    bool worker_running;
    bool quit_requested;
    bool headless_mode;

    CkMidiConfig midi_cfg;
    CkAudioDsp dsp;

    /* Active track metadata & state */
    AudioSourceKind src_kind;
    bool has_track;
    bool playing;
    bool paused;
    bool eof_reached;
    uint64_t eof_serial;
    bool xfade_trigger;
    uint64_t xfade_serial;
    CkCrossfadeMode crossfade_mode;
    int16_t *xfade_pcm;
    size_t xfade_total_frames;
    size_t xfade_pos_frames;
    size_t xfade_in_ramp_frames;
    bool xfade_adaptive_midi;
    uint64_t midi_adaptive_trigger_us;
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
    bool is_stream;
    bool replaygain_enabled;
    double replaygain_db;
    unsigned int icy_poll_tick;

    /* Embedded cover art (128x128 RGB24 max) */
    uint8_t *art_rgb;
    int art_w;
    int art_h;

    /* MIDI source (FluidSynth in-process PCM synth) */
    CkSmfSong smf_song;
    bool has_smf;
    size_t smf_cursor;
    fluid_settings_t *fl_settings;
    fluid_synth_t *fl_synth;
    int fl_sfont_id;
    char loaded_sf_path[1024];

    /* FFmpeg source */
#ifdef HAVE_FFMPEG
    AVFormatContext *av_fmt;
    AVCodecContext *av_dec;
    SwrContext *av_swr;
    AVPacket *av_pkt;
    AVFrame *av_frame;
    int av_stream_idx;
    int16_t *av_fifo;
    size_t av_fifo_cap;
    size_t av_fifo_len;
    size_t av_fifo_pos;
    bool av_eof;
#endif

    /* Fallback uncompressed WAV source */
    FILE *wav_fp;
    long wav_data_offset;
    uint32_t wav_data_bytes;
    uint32_t wav_pos_bytes;
    int wav_sr;
    int wav_ch;
    int wav_bits;

    /* Output sink */
    pa_simple *pa;
    snd_pcm_t *alsa;
    bool tried_sink_open;
    char sink_name[64];
};

static void quiet_fluid_log(int level, const char *message, void *data)
{
    (void)level; (void)message; (void)data;
}

static void silence_fluidsynth_once(void)
{
    static bool done = false;
    if (!done) {
        fluid_set_log_function(FLUID_WARN, quiet_fluid_log, NULL);
        fluid_set_log_function(FLUID_INFO, quiet_fluid_log, NULL);
        fluid_set_log_function(FLUID_DBG, quiet_fluid_log, NULL);
        done = true;
    }
}

static void update_backend_label_locked(CkAudioEngine *eng)
{
    const char *sink = eng->sink_name[0] ? eng->sink_name : "Headless";
    if (eng->src_kind == SRC_MIDI) {
        const char *sf = strrchr(eng->loaded_sf_path, '/');
        sf = sf ? sf + 1 : (eng->loaded_sf_path[0] ? eng->loaded_sf_path : "No SoundFont");
        snprintf(eng->backend_label, sizeof(eng->backend_label), "FluidSynth (%.80s) -> %.48s", sf, sink);
    } else if (eng->src_kind == SRC_FFMPEG) {
        snprintf(eng->backend_label, sizeof(eng->backend_label), "FFmpeg -> %s", sink);
    } else if (eng->src_kind == SRC_WAV) {
        snprintf(eng->backend_label, sizeof(eng->backend_label), "PCM WAV -> %s", sink);
    } else {
        snprintf(eng->backend_label, sizeof(eng->backend_label), "%s", sink);
    }
}

static bool init_fluidsynth_locked(CkAudioEngine *eng)
{
    silence_fluidsynth_once();

    if (!eng->fl_settings) {
        eng->fl_settings = new_fluid_settings();
        if (!eng->fl_settings) return false;
        fluid_settings_setnum(eng->fl_settings, "synth.sample-rate", (double)AUDIO_OUT_SR);
        fluid_settings_setint(eng->fl_settings, "synth.polyphony", 256);
    }
    if (!eng->fl_synth) {
        eng->fl_synth = new_fluid_synth(eng->fl_settings);
        if (!eng->fl_synth) return false;
        eng->fl_sfont_id = -1;
    }

    double gain = (double)eng->midi_cfg.gain_percent / 100.0;
    if (gain < 0.05) gain = 0.05;
    if (gain > 2.5) gain = 2.5;
    fluid_synth_set_gain(eng->fl_synth, (float)gain);
    fluid_synth_reverb_on(eng->fl_synth, -1, eng->midi_cfg.reverb ? 1 : 0);
    fluid_synth_chorus_on(eng->fl_synth, -1, eng->midi_cfg.chorus ? 1 : 0);

    char sf_path[1024] = {0};
    ck_soundfont_resolve_active_path(&eng->midi_cfg, sf_path, sizeof(sf_path));
    if (sf_path[0] && strcmp(sf_path, eng->loaded_sf_path) != 0) {
        int new_id = fluid_synth_sfload(eng->fl_synth, sf_path, 1);
        if (new_id != FLUID_FAILED) {
            if (eng->fl_sfont_id >= 0) {
                fluid_synth_sfunload(eng->fl_synth, eng->fl_sfont_id, 1);
            }
            eng->fl_sfont_id = new_id;
            snprintf(eng->loaded_sf_path, sizeof(eng->loaded_sf_path), "%s", sf_path);
        } else {
            snprintf(eng->last_error, sizeof(eng->last_error), "Failed to load SoundFont");
        }
    }
    return eng->fl_synth != NULL;
}

static void close_source_locked(CkAudioEngine *eng)
{
    if (eng->has_smf) {
        ck_smf_free(&eng->smf_song);
        eng->has_smf = false;
        eng->smf_cursor = 0;
        if (eng->fl_synth) {
            fluid_synth_system_reset(eng->fl_synth);
        }
    }
#ifdef HAVE_FFMPEG
    if (eng->av_swr) { swr_free(&eng->av_swr); eng->av_swr = NULL; }
    if (eng->av_dec) { avcodec_free_context(&eng->av_dec); eng->av_dec = NULL; }
    if (eng->av_fmt) { avformat_close_input(&eng->av_fmt); eng->av_fmt = NULL; }
    eng->av_stream_idx = -1;
    eng->av_fifo_len = 0;
    eng->av_fifo_pos = 0;
    eng->av_eof = false;
#endif
    if (eng->wav_fp) {
        fclose(eng->wav_fp);
        eng->wav_fp = NULL;
    }
    eng->src_kind = SRC_NONE;
    eng->has_track = false;
    eng->playing = false;
    eng->paused = false;
    eng->is_stream = false;
    eng->stream_title[0] = '\0';
    eng->replaygain_db = 0.0;
    free(eng->art_rgb);
    eng->art_rgb = NULL;
    eng->art_w = 0;
    eng->art_h = 0;
    eng->eof_reached = false;
    eng->xfade_trigger = false;
    eng->position_us = 0;
    eng->duration_us = 0;
}

int ck_audio_crossfade_ms(CkCrossfadeMode mode)
{
    switch (mode) {
    case CK_CROSSFADE_SHORT:    return 1500;
    case CK_CROSSFADE_STANDARD: return 4000;
    case CK_CROSSFADE_ADAPTIVE: return 1500; /* Short crossfade for normal audio; MIDI->MIDI adapts */
    case CK_CROSSFADE_OFF:
    default:                    return 0;
    }
}

static double clamp_bpm(double bpm)
{
    if (bpm < 40.0 || bpm != bpm) return 110.0;
    if (bpm > 220.0) return 220.0;
    return bpm;
}

static uint64_t compute_midi_tail_trigger_us(const CkSmfSong *song)
{
    if (!song || song->duration_us < 2000000ULL) return 0;

    /* Find final tempo and last note-on timestamp */
    double tail_bpm = song->initial_bpm > 1.0 ? song->initial_bpm : 110.0;
    uint64_t last_note_on_us = 0;
    uint64_t tail_window_start = song->duration_us > 5000000ULL ? (song->duration_us - 5000000ULL) : 0;
    int tail_notes = 0;

    for (size_t i = 0; i < song->event_count; ++i) {
        const CkMidiEvent *ev = &song->events[i];
        if (ev->type == CK_MIDI_EV_TEMPO && ev->aux > 0) {
            tail_bpm = 60000000.0 / (double)ev->aux;
        } else if (ev->type == CK_MIDI_EV_NOTE_ON && ev->data2 > 0) {
            if (ev->time_us > last_note_on_us) last_note_on_us = ev->time_us;
            if (ev->time_us >= tail_window_start) tail_notes++;
        }
    }

    tail_bpm = clamp_bpm(tail_bpm);
    double beat_us = 60000000.0 / tail_bpm;
    double win_sec = (double)(song->duration_us - tail_window_start) / 1000000.0;
    double density = (win_sec > 0.25) ? ((double)tail_notes / win_sec) : 2.0;

    /* Dense passages trigger tighter (2 beats); lyrical/sustained endings bloom (3-4 beats) */
    int beats = (density >= 6.0) ? 2 : (density >= 2.5 ? 3 : 4);
    uint64_t desired_lead_us = (uint64_t)((double)beats * beat_us);
    if (desired_lead_us < 800000ULL) desired_lead_us = 800000ULL;
    if (desired_lead_us > 3600000ULL) desired_lead_us = 3600000ULL;

    /* Anchor near the final cadence chord if the file has a long trailing decay */
    uint64_t anchor_us = song->duration_us;
    if (last_note_on_us > 0 && song->duration_us > last_note_on_us + (uint64_t)(beat_us * 1.5)) {
        anchor_us = last_note_on_us + (uint64_t)(beat_us * 1.5);
    }
    if (anchor_us <= desired_lead_us) return 0;

    uint64_t raw_trigger = anchor_us - desired_lead_us;
    /* Quantize onto the song's beat grid so handover lands cleanly on a beat */
    uint64_t q_beats = (uint64_t)llround((double)raw_trigger / beat_us);
    uint64_t trig_us = (uint64_t)((double)q_beats * beat_us);
    if (trig_us < song->duration_us / 2) trig_us = raw_trigger;
    if (trig_us >= song->duration_us) trig_us = song->duration_us - 800000ULL;
    return trig_us;
}

bool ck_audio_plan_adaptive_midi_xfade(const CkSmfSong *out_song, uint64_t out_pos_us,
                                       double out_bpm, const CkSmfSong *in_song,
                                       CkAdaptiveMidiXfadePlan *out_plan)
{
    if (!out_song || !in_song || !out_plan) return false;
    memset(out_plan, 0, sizeof(*out_plan));

    double bpm_out = clamp_bpm(out_bpm > 1.0 ? out_bpm : out_song->initial_bpm);
    double bpm_in  = clamp_bpm(in_song->initial_bpm);

    /* Measure outgoing note density around the handover region */
    uint64_t out_win_lo = out_pos_us > 2500000ULL ? (out_pos_us - 2500000ULL) : 0;
    uint64_t out_win_hi = out_pos_us + 2500000ULL;
    if (out_song->duration_us > 0 && out_win_hi > out_song->duration_us) {
        out_win_hi = out_song->duration_us;
    }
    int out_notes = 0;
    for (size_t i = 0; i < out_song->event_count; ++i) {
        const CkMidiEvent *ev = &out_song->events[i];
        if (ev->type == CK_MIDI_EV_NOTE_ON && ev->data2 > 0 &&
            ev->time_us >= out_win_lo && ev->time_us <= out_win_hi) {
            out_notes++;
        }
    }
    double out_span_s = (out_win_hi > out_win_lo) ? ((double)(out_win_hi - out_win_lo) / 1000000.0) : 1.0;
    double out_density = (out_span_s > 0.2) ? ((double)out_notes / out_span_s) : 2.0;

    /* Find incoming first note-on and opening note density */
    bool found_first = false;
    uint64_t first_note_us = 0;
    int in_notes = 0;
    for (size_t i = 0; i < in_song->event_count; ++i) {
        const CkMidiEvent *ev = &in_song->events[i];
        if (ev->type == CK_MIDI_EV_NOTE_ON && ev->data2 > 0) {
            if (!found_first) {
                found_first = true;
                first_note_us = ev->time_us;
            }
            if (ev->time_us <= first_note_us + 4000000ULL) {
                in_notes++;
            } else {
                break;
            }
        }
    }
    double in_span_s = 4.0;
    if (in_song->duration_us > first_note_us) {
        double rem_s = (double)(in_song->duration_us - first_note_us) / 1000000.0;
        if (rem_s < in_span_s && rem_s > 0.25) in_span_s = rem_s;
    }
    double in_density = (double)in_notes / in_span_s;

    /* Harmonize beat duration between outgoing & incoming tempos when compatible */
    double beat_out_ms = 60000.0 / bpm_out;
    double beat_in_ms  = 60000.0 / bpm_in;
    double ratio = bpm_in / bpm_out;
    double blend_beat_ms = beat_out_ms;
    if (ratio >= 0.78 && ratio <= 1.28) {
        blend_beat_ms = 0.5 * (beat_out_ms + beat_in_ms);
    } else if (ratio >= 1.75 && ratio <= 2.25) {
        blend_beat_ms = 0.5 * (beat_out_ms + beat_in_ms * 2.0);
    } else if (ratio >= 0.44 && ratio <= 0.57) {
        blend_beat_ms = 0.5 * (beat_out_ms + beat_in_ms * 0.5);
    }

    /* Choose beat-synced overlap length based on note density & speed */
    double max_density = out_density > in_density ? out_density : in_density;
    int sync_beats;
    int min_ms, max_ms;
    if (max_density >= 6.0 || bpm_out >= 145.0 || bpm_in >= 145.0) {
        sync_beats = 2;
        min_ms = 700;
        max_ms = 1800;
    } else if (max_density >= 2.5 || bpm_out >= 100.0) {
        sync_beats = 3;
        min_ms = 1100;
        max_ms = 2600;
    } else {
        sync_beats = 4;
        min_ms = 1800;
        max_ms = 3600;
    }

    int overlap_ms = (int)lrint((double)sync_beats * blend_beat_ms);
    if (overlap_ms < min_ms) overlap_ms = min_ms;
    if (overlap_ms > max_ms) overlap_ms = max_ms;

    /* Keep incoming opening melody crisp (0.45 beat ramp, 80..320 ms) while outgoing decays */
    int in_ramp_ms = (int)lrint(beat_in_ms * 0.45);
    if (in_ramp_ms < 80) in_ramp_ms = 80;
    if (in_ramp_ms > 320) in_ramp_ms = 320;
    if (in_ramp_ms > overlap_ms / 2) in_ramp_ms = overlap_ms / 2;

    /* Trim leading dead air before first incoming note so attack lands right on the beat */
    uint64_t in_skip_us = 0;
    if (found_first && first_note_us > 120000ULL && first_note_us < 4000000ULL) {
        in_skip_us = first_note_us - 40000ULL;
    }

    out_plan->overlap_ms = overlap_ms;
    out_plan->in_ramp_ms = in_ramp_ms;
    out_plan->in_skip_us = in_skip_us;
    out_plan->out_bpm = bpm_out;
    out_plan->in_bpm = bpm_in;
    out_plan->out_density_nps = out_density;
    out_plan->in_density_nps = in_density;
    out_plan->sync_beats = sync_beats;
    return true;
}

static void clear_xfade_tail_locked(CkAudioEngine *eng)
{
    eng->xfade_total_frames = 0;
    eng->xfade_pos_frames = 0;
    eng->xfade_in_ramp_frames = 0;
    eng->xfade_adaptive_midi = false;
}

static void dispatch_smf_event(fluid_synth_t *synth, const CkMidiEvent *ev, bool skip_notes)
{
    if (!synth || !ev) return;
    int ch = ev->channel & 0x0F;
    switch (ev->type) {
    case CK_MIDI_EV_NOTE_ON:
        if (!skip_notes) {
            if (ev->data2 == 0) fluid_synth_noteoff(synth, ch, ev->data1);
            else fluid_synth_noteon(synth, ch, ev->data1, ev->data2);
        }
        break;
    case CK_MIDI_EV_NOTE_OFF:
        if (!skip_notes) fluid_synth_noteoff(synth, ch, ev->data1);
        break;
    case CK_MIDI_EV_CONTROL_CHANGE:
        fluid_synth_cc(synth, ch, ev->data1, ev->data2);
        break;
    case CK_MIDI_EV_PROGRAM_CHANGE:
        fluid_synth_program_change(synth, ch, ev->data1);
        break;
    case CK_MIDI_EV_PITCH_BEND:
        fluid_synth_pitch_bend(synth, ch, (int)ev->data1 | ((int)ev->data2 << 7));
        break;
    case CK_MIDI_EV_CHANNEL_PRESSURE:
        fluid_synth_channel_pressure(synth, ch, ev->data1);
        break;
    default:
        break;
    }
}

static size_t render_midi_block_locked(CkAudioEngine *eng, int16_t *out_stereo, size_t frames)
{
    if (!eng->has_smf || !eng->fl_synth) {
        memset(out_stereo, 0, frames * 2 * sizeof(int16_t));
        return 0;
    }

    uint64_t block_us = ((uint64_t)frames * 1000000ULL) / AUDIO_OUT_SR;
    uint64_t end_us = eng->position_us + block_us;

    while (eng->smf_cursor < eng->smf_song.event_count &&
           eng->smf_song.events[eng->smf_cursor].time_us <= end_us) {
        const CkMidiEvent *ev = &eng->smf_song.events[eng->smf_cursor++];
        if (ev->type == CK_MIDI_EV_TEMPO && ev->aux > 0) {
            eng->current_bpm = 60000000.0 / (double)ev->aux;
        } else {
            dispatch_smf_event(eng->fl_synth, ev, false);
        }
    }

    fluid_synth_write_s16(eng->fl_synth, (int)frames,
                          out_stereo, 0, 2,
                          out_stereo, 1, 2);

    eng->position_us = end_us;
    if (eng->position_us >= eng->duration_us + 250000ULL &&
        eng->smf_cursor >= eng->smf_song.event_count) {
        eng->position_us = eng->duration_us;
        eng->eof_reached = true;
        eng->eof_serial++;
        eng->playing = false;
    }
    return frames;
}

#ifdef HAVE_FFMPEG
static void parse_icy_stream_title(const char *icy, char *out, size_t out_len)
{
    if (!icy || !out || out_len == 0) return;
    const char *p = strstr(icy, "StreamTitle='");
    if (!p) return;
    p += 13;
    const char *end = strstr(p, "';");
    if (!end) end = strchr(p, '\'');
    size_t n = end ? (size_t)(end - p) : strlen(p);
    if (n >= out_len) n = out_len - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

static void poll_icy_metadata_locked(CkAudioEngine *eng)
{
    if (!eng->is_stream || !eng->av_fmt) return;
    if ((++eng->icy_poll_tick % 48u) != 1u) return; /* ~0.5s cadence */

    uint8_t *icy_pkt = NULL;
    if (av_opt_get(eng->av_fmt, "icy_metadata_packet", AV_OPT_SEARCH_CHILDREN, &icy_pkt) >= 0 && icy_pkt) {
        char next_title[256] = {0};
        parse_icy_stream_title((const char *)icy_pkt, next_title, sizeof(next_title));
        av_free(icy_pkt);
        if (next_title[0]) {
            snprintf(eng->stream_title, sizeof(eng->stream_title), "%s", next_title);
        }
    }
    AVDictionaryEntry *st_tag = av_dict_get(eng->av_fmt->metadata, "StreamTitle", NULL, 0);
    if (st_tag && st_tag->value && st_tag->value[0]) {
        snprintf(eng->stream_title, sizeof(eng->stream_title), "%s", st_tag->value);
    }
}

static double parse_replaygain_db(AVDictionary *meta)
{
    if (!meta) return 0.0;
    AVDictionaryEntry *e = av_dict_get(meta, "REPLAYGAIN_TRACK_GAIN", NULL, AV_DICT_IGNORE_SUFFIX);
    if (!e) e = av_dict_get(meta, "replaygain_track_gain", NULL, AV_DICT_IGNORE_SUFFIX);
    if (e && e->value) {
        double v = strtod(e->value, NULL);
        if (v >= -18.0 && v <= 18.0) return v;
    }
    e = av_dict_get(meta, "R128_TRACK_GAIN", NULL, AV_DICT_IGNORE_SUFFIX);
    if (e && e->value) {
        double v = strtod(e->value, NULL) / 256.0;
        if (v >= -18.0 && v <= 18.0) return v;
    }
    return 0.0;
}

static void extract_attached_art_locked(CkAudioEngine *eng, AVFormatContext *fmt)
{
    if (!eng || !fmt) return;
    for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
        AVStream *st = fmt->streams[i];
        if (!st || !(st->disposition & AV_DISPOSITION_ATTACHED_PIC)) continue;
        const AVPacket *pkt = &st->attached_pic;
        if (!pkt->data || pkt->size <= 0) continue;

        const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
        if (!codec) continue;
        AVCodecContext *dec = avcodec_alloc_context3(codec);
        if (!dec) continue;
        if (avcodec_parameters_to_context(dec, st->codecpar) < 0 ||
            avcodec_open2(dec, codec, NULL) < 0) {
            avcodec_free_context(&dec);
            continue;
        }
        AVFrame *frm = av_frame_alloc();
        if (frm && avcodec_send_packet(dec, pkt) >= 0 && avcodec_receive_frame(dec, frm) == 0 &&
            frm->width > 0 && frm->height > 0) {
            int dw = 128, dh = 128;
            if (frm->width > frm->height) {
                dh = (frm->height * 128) / frm->width;
                if (dh < 16) dh = 16;
            } else {
                dw = (frm->width * 128) / frm->height;
                if (dw < 16) dw = 16;
            }
            struct SwsContext *sws = sws_getContext(frm->width, frm->height, (enum AVPixelFormat)frm->format,
                                                    dw, dh, AV_PIX_FMT_RGB24, SWS_BILINEAR, NULL, NULL, NULL);
            if (sws) {
                uint8_t *rgb = (uint8_t *)malloc((size_t)dw * (size_t)dh * 3u);
                if (rgb) {
                    uint8_t *dst[1] = { rgb };
                    int linesize[1] = { dw * 3 };
                    sws_scale(sws, (const uint8_t *const *)frm->data, frm->linesize, 0, frm->height, dst, linesize);
                    free(eng->art_rgb);
                    eng->art_rgb = rgb;
                    eng->art_w = dw;
                    eng->art_h = dh;
                }
                sws_freeContext(sws);
            }
        }
        if (frm) av_frame_free(&frm);
        avcodec_free_context(&dec);
        if (eng->art_rgb) break;
    }
}

static bool ffmpeg_fill_fifo_locked(CkAudioEngine *eng)
{
    if (!eng->av_fmt || !eng->av_dec || !eng->av_swr || eng->av_eof) return false;
    if (!eng->av_pkt) eng->av_pkt = av_packet_alloc();
    if (!eng->av_frame) eng->av_frame = av_frame_alloc();

    while (eng->av_fifo_len - eng->av_fifo_pos < BLOCK_FRAMES) {
        int r = avcodec_receive_frame(eng->av_dec, eng->av_frame);
        if (r == 0) {
            int max_out = av_rescale_rnd(
                swr_get_delay(eng->av_swr, eng->av_dec->sample_rate) + eng->av_frame->nb_samples,
                AUDIO_OUT_SR, eng->av_dec->sample_rate, AV_ROUND_UP);
            if (max_out < 64) max_out = 64;

            size_t avail = eng->av_fifo_len - eng->av_fifo_pos;
            if (eng->av_fifo_pos > 0 && avail > 0) {
                memmove(eng->av_fifo, eng->av_fifo + eng->av_fifo_pos * 2, avail * 2 * sizeof(int16_t));
            }
            eng->av_fifo_pos = 0;
            eng->av_fifo_len = avail;

            size_t need = eng->av_fifo_len + (size_t)max_out;
            if (need > eng->av_fifo_cap) {
                size_t nc = need < 8192 ? 8192 : need * 2;
                int16_t *tmp = (int16_t *)realloc(eng->av_fifo, nc * 2 * sizeof(int16_t));
                if (!tmp) return false;
                eng->av_fifo = tmp;
                eng->av_fifo_cap = nc;
            }
            uint8_t *dst_planes[1] = { (uint8_t *)(eng->av_fifo + eng->av_fifo_len * 2) };
            int conv = swr_convert(eng->av_swr, dst_planes, max_out,
                                   (const uint8_t **)eng->av_frame->extended_data,
                                   eng->av_frame->nb_samples);
            if (conv > 0) {
                eng->av_fifo_len += (size_t)conv;
            }
            av_frame_unref(eng->av_frame);
            continue;
        }

        if (r == AVERROR_EOF) {
            eng->av_eof = true;
            break;
        }

        int rr = av_read_frame(eng->av_fmt, eng->av_pkt);
        if (rr < 0) {
            avcodec_send_packet(eng->av_dec, NULL);
            continue;
        }
        if (eng->av_pkt->stream_index == eng->av_stream_idx) {
            avcodec_send_packet(eng->av_dec, eng->av_pkt);
        }
        av_packet_unref(eng->av_pkt);
    }

    return eng->av_fifo_len > eng->av_fifo_pos;
}

static size_t render_ffmpeg_block_locked(CkAudioEngine *eng, int16_t *out_stereo, size_t frames)
{
    poll_icy_metadata_locked(eng);
    ffmpeg_fill_fifo_locked(eng);
    size_t avail = eng->av_fifo_len - eng->av_fifo_pos;
    if (avail == 0) {
        if (eng->av_eof) {
            eng->eof_reached = true;
            eng->eof_serial++;
            eng->playing = false;
        }
        return 0;
    }
    size_t take = avail < frames ? avail : frames;
    memcpy(out_stereo, eng->av_fifo + eng->av_fifo_pos * 2, take * 2 * sizeof(int16_t));
    if (take < frames) {
        memset(out_stereo + take * 2, 0, (frames - take) * 2 * sizeof(int16_t));
    }
    eng->av_fifo_pos += take;
    eng->position_us += ((uint64_t)take * 1000000ULL) / AUDIO_OUT_SR;
    if (eng->duration_us > 0 && eng->position_us > eng->duration_us) {
        eng->position_us = eng->duration_us;
    }
    return take;
}
#endif

static size_t render_wav_block_locked(CkAudioEngine *eng, int16_t *out_stereo, size_t frames)
{
    if (!eng->wav_fp || eng->wav_pos_bytes >= eng->wav_data_bytes) {
        eng->eof_reached = true;
        eng->eof_serial++;
        eng->playing = false;
        return 0;
    }
    size_t frame_bytes = (size_t)(eng->wav_ch * (eng->wav_bits / 8));
    if (frame_bytes == 0) return 0;
    size_t rem_frames = (eng->wav_data_bytes - eng->wav_pos_bytes) / frame_bytes;
    size_t take = rem_frames < frames ? rem_frames : frames;
    int16_t raw[BLOCK_FRAMES * 2];
    size_t nread = fread(raw, frame_bytes, take, eng->wav_fp);
    if (nread == 0) {
        eng->eof_reached = true;
        eng->eof_serial++;
        eng->playing = false;
        return 0;
    }
    eng->wav_pos_bytes += (uint32_t)(nread * frame_bytes);
    for (size_t i = 0; i < nread; ++i) {
        if (eng->wav_ch == 1) {
            out_stereo[i * 2] = raw[i];
            out_stereo[i * 2 + 1] = raw[i];
        } else {
            out_stereo[i * 2] = raw[i * 2];
            out_stereo[i * 2 + 1] = raw[i * 2 + 1];
        }
    }
    if (nread < frames) {
        memset(out_stereo + nread * 2, 0, (frames - nread) * 2 * sizeof(int16_t));
    }
    eng->position_us += ((uint64_t)nread * 1000000ULL) / (uint64_t)(eng->wav_sr > 0 ? eng->wav_sr : AUDIO_OUT_SR);
    return nread;
}

static void open_audio_sink_if_needed(CkAudioEngine *eng)
{
    if (eng->headless_mode || eng->tried_sink_open) return;
    eng->tried_sink_open = true;

    pa_sample_spec ss = {
        .format = PA_SAMPLE_S16LE,
        .rate = AUDIO_OUT_SR,
        .channels = 2
    };
    pa_buffer_attr battr = {
        .maxlength = (uint32_t)-1,
        .tlength = 16384,
        .prebuf = (uint32_t)-1,
        .minreq = (uint32_t)-1,
        .fragsize = (uint32_t)-1
    };
    int pa_err = 0;
    eng->pa = pa_simple_new(NULL, "CK Core Audio Player", PA_STREAM_PLAYBACK,
                            NULL, "Audio Playback", &ss, NULL, &battr, &pa_err);
    if (eng->pa) {
        snprintf(eng->sink_name, sizeof(eng->sink_name), "PulseAudio / PipeWire");
        return;
    }
    if (snd_pcm_open(&eng->alsa, "default", SND_PCM_STREAM_PLAYBACK, 0) >= 0 && eng->alsa) {
        if (snd_pcm_set_params(eng->alsa, SND_PCM_FORMAT_S16_LE,
                               SND_PCM_ACCESS_RW_INTERLEAVED, 2,
                               AUDIO_OUT_SR, 1, 60000) >= 0) {
            snprintf(eng->sink_name, sizeof(eng->sink_name), "ALSA PCM");
            return;
        }
        snd_pcm_close(eng->alsa);
        eng->alsa = NULL;
    }
    snprintf(eng->sink_name, sizeof(eng->sink_name), "Headless");
}

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void mix_xfade_block_locked(CkAudioEngine *eng, int16_t *in_block, size_t frames)
{
    if (!eng->xfade_pcm || eng->xfade_pos_frames >= eng->xfade_total_frames || eng->xfade_total_frames == 0) {
        return;
    }
    for (size_t i = 0; i < frames && eng->xfade_pos_frames < eng->xfade_total_frames; ++i) {
        size_t pos = eng->xfade_pos_frames++;
        double p = (double)pos / (double)eng->xfade_total_frames;
        /* Outgoing equal-power cosine decay; adaptive MIDI brings incoming up quickly on-beat */
        double g_out = cos(p * (M_PI * 0.5));
        double g_in;
        if (eng->xfade_in_ramp_frames > 0) {
            if (pos < eng->xfade_in_ramp_frames) {
                double pin = (double)pos / (double)eng->xfade_in_ramp_frames;
                g_in = sin(pin * (M_PI * 0.5));
            } else {
                g_in = 1.0;
            }
        } else {
            g_in = sin(p * (M_PI * 0.5));
        }
        double ol = (double)eng->xfade_pcm[pos * 2];
        double or_ = (double)eng->xfade_pcm[pos * 2 + 1];
        double il = (double)in_block[i * 2];
        double ir = (double)in_block[i * 2 + 1];
        double ml = ol * g_out + il * g_in;
        double mr = or_ * g_out + ir * g_in;
        if (ml > 32767.0) ml = 32767.0; else if (ml < -32768.0) ml = -32768.0;
        if (mr > 32767.0) mr = 32767.0; else if (mr < -32768.0) mr = -32768.0;
        in_block[i * 2]     = (int16_t)lrint(ml);
        in_block[i * 2 + 1] = (int16_t)lrint(mr);
    }
    if (eng->xfade_pos_frames >= eng->xfade_total_frames) {
        clear_xfade_tail_locked(eng);
    }
}

static size_t capture_outgoing_tail_locked(CkAudioEngine *eng, size_t max_frames)
{
    if (!eng->has_track || max_frames == 0) return 0;
    int16_t *buf = (int16_t *)realloc(eng->xfade_pcm, max_frames * 2 * sizeof(int16_t));
    if (!buf) return 0;
    eng->xfade_pcm = buf;

    size_t captured = 0;
    while (captured < max_frames) {
        size_t want = max_frames - captured;
        if (want > BLOCK_FRAMES) want = BLOCK_FRAMES;
        size_t got = 0;
        if (eng->src_kind == SRC_MIDI) {
            got = render_midi_block_locked(eng, eng->xfade_pcm + captured * 2, want);
        }
#ifdef HAVE_FFMPEG
        else if (eng->src_kind == SRC_FFMPEG) {
            got = render_ffmpeg_block_locked(eng, eng->xfade_pcm + captured * 2, want);
        }
#endif
        else if (eng->src_kind == SRC_WAV) {
            got = render_wav_block_locked(eng, eng->xfade_pcm + captured * 2, want);
        }
        if (got == 0) break;
        /* If an earlier crossfade tail was still active, blend it into the newly captured tail */
        if (eng->xfade_pos_frames < eng->xfade_total_frames) {
            /* Keep it simple: stop nested tail once new tail starts */
            eng->xfade_pos_frames = eng->xfade_total_frames;
        }
        captured += got;
        if (eng->eof_reached) break;
    }

    /* Reset EOF flags set while pre-rendering the outgoing tail */
    eng->eof_reached = false;
    eng->xfade_total_frames = captured;
    eng->xfade_pos_frames = 0;
    return captured;
}

static void *worker_thread_fn(void *arg)
{
    CkAudioEngine *eng = (CkAudioEngine *)arg;
    int16_t block[BLOCK_FRAMES * 2];

    for (;;) {
        pthread_mutex_lock(&eng->lock);
        while (!eng->quit_requested && (!eng->playing || eng->paused || !eng->has_track)) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            ts.tv_nsec += 50000000L; /* 50 ms decay cadence while paused/stopped */
            if (ts.tv_nsec >= 1000000000L) {
                ts.tv_sec += 1;
                ts.tv_nsec -= 1000000000L;
            }
            ck_audio_dsp_decay_vis(&eng->dsp);
            pthread_cond_timedwait(&eng->cv, &eng->lock, &ts);
        }
        if (eng->quit_requested) {
            pthread_mutex_unlock(&eng->lock);
            break;
        }

        open_audio_sink_if_needed(eng);
        update_backend_label_locked(eng);

        size_t got = 0;
        if (eng->src_kind == SRC_MIDI) {
            got = render_midi_block_locked(eng, block, BLOCK_FRAMES);
        }
#ifdef HAVE_FFMPEG
        else if (eng->src_kind == SRC_FFMPEG) {
            got = render_ffmpeg_block_locked(eng, block, BLOCK_FRAMES);
        }
#endif
        else if (eng->src_kind == SRC_WAV) {
            got = render_wav_block_locked(eng, block, BLOCK_FRAMES);
        }

        if (got > 0) {
            mix_xfade_block_locked(eng, block, got);
            ck_audio_dsp_process_s16(&eng->dsp, block, got);
        }

        /* Trigger seamless end-of-track crossfade (beat-synced cadence for adaptive MIDI) */
        int xf_ms = ck_audio_crossfade_ms(eng->crossfade_mode);
        if (xf_ms > 0 && eng->playing && !eng->xfade_trigger && !eng->eof_reached &&
            eng->position_us < eng->duration_us) {
            bool fire_xf = false;
            if (eng->crossfade_mode == CK_CROSSFADE_ADAPTIVE &&
                eng->src_kind == SRC_MIDI && eng->midi_adaptive_trigger_us > 0) {
                fire_xf = (eng->position_us >= eng->midi_adaptive_trigger_us);
            } else if (eng->duration_us > (uint64_t)xf_ms * 2000ULL &&
                       (eng->duration_us - eng->position_us) <= (uint64_t)xf_ms * 1000ULL) {
                fire_xf = true;
            }
            if (fire_xf) {
                eng->xfade_trigger = true;
                eng->xfade_serial++;
            }
        }

        pa_simple *pa = eng->pa;
        snd_pcm_t *alsa = eng->alsa;
        pthread_mutex_unlock(&eng->lock);

        if (got == 0) continue;

        if (pa) {
            int pa_err = 0;
            if (pa_simple_write(pa, block, got * 4u, &pa_err) < 0) {
                pthread_mutex_lock(&eng->lock);
                pa_simple_free(eng->pa);
                eng->pa = NULL;
                snprintf(eng->sink_name, sizeof(eng->sink_name), "Headless");
                pthread_mutex_unlock(&eng->lock);
            }
        } else if (alsa) {
            snd_pcm_sframes_t wr = snd_pcm_writei(alsa, block, (snd_pcm_uframes_t)got);
            if (wr < 0) {
                snd_pcm_recover(alsa, (int)wr, 1);
            }
        } else {
            uint64_t us = ((uint64_t)got * 1000000ULL) / AUDIO_OUT_SR;
            struct timespec req = {
                .tv_sec = (time_t)(us / 1000000ULL),
                .tv_nsec = (long)((us % 1000000ULL) * 1000ULL)
            };
            nanosleep(&req, NULL);
        }
    }
    return NULL;
}

CkAudioEngine *ck_audio_engine_create(const CkMidiConfig *midi_cfg, bool headless_mode)
{
    CkAudioEngine *eng = (CkAudioEngine *)calloc(1, sizeof(CkAudioEngine));
    if (!eng) return NULL;
    pthread_mutex_init(&eng->lock, NULL);
    pthread_cond_init(&eng->cv, NULL);
    eng->headless_mode = headless_mode;
    eng->fl_sfont_id = -1;
    eng->crossfade_mode = CK_CROSSFADE_ADAPTIVE;
    eng->replaygain_enabled = true;
    if (midi_cfg) {
        eng->midi_cfg = *midi_cfg;
    } else {
        ck_midi_config_init_defaults(&eng->midi_cfg);
    }
    ck_audio_dsp_init(&eng->dsp, AUDIO_OUT_SR);
    snprintf(eng->sink_name, sizeof(eng->sink_name), "%s",
             headless_mode ? "Headless" : "Ready");
    update_backend_label_locked(eng);

    if (pthread_create(&eng->worker, NULL, worker_thread_fn, eng) == 0) {
        eng->worker_running = true;
    }
    return eng;
}

void ck_audio_engine_destroy(CkAudioEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->quit_requested = true;
    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);

    if (eng->worker_running) {
        pthread_join(eng->worker, NULL);
        eng->worker_running = false;
    }

    close_source_locked(eng);
    free(eng->xfade_pcm);
    eng->xfade_pcm = NULL;
#ifdef HAVE_FFMPEG
    if (eng->av_pkt) av_packet_free(&eng->av_pkt);
    if (eng->av_frame) av_frame_free(&eng->av_frame);
    free(eng->av_fifo);
#endif
    if (eng->fl_synth) delete_fluid_synth(eng->fl_synth);
    if (eng->fl_settings) delete_fluid_settings(eng->fl_settings);
    if (eng->pa) pa_simple_free(eng->pa);
    if (eng->alsa) snd_pcm_close(eng->alsa);

    pthread_cond_destroy(&eng->cv);
    pthread_mutex_destroy(&eng->lock);
    free(eng);
}

bool ck_audio_engine_reload_midi_config(CkAudioEngine *eng, const CkMidiConfig *midi_cfg)
{
    if (!eng || !midi_cfg) return false;
    pthread_mutex_lock(&eng->lock);
    eng->midi_cfg = *midi_cfg;
    bool ok = true;
    if (eng->fl_synth) {
        ok = init_fluidsynth_locked(eng);
        update_backend_label_locked(eng);
    }
    pthread_mutex_unlock(&eng->lock);
    return ok;
}

static bool open_wav_fallback_locked(CkAudioEngine *eng, const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    uint8_t hdr[44];
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr) ||
        memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(fp);
        return false;
    }
    uint16_t audio_fmt = (uint16_t)(hdr[20] | (hdr[21] << 8));
    uint16_t ch = (uint16_t)(hdr[22] | (hdr[23] << 8));
    uint32_t sr = (uint32_t)(hdr[24] | (hdr[25] << 8) | (hdr[26] << 16) | (hdr[27] << 24));
    uint32_t br = (uint32_t)(hdr[28] | (hdr[29] << 8) | (hdr[30] << 16) | (hdr[31] << 24));
    uint16_t bits = (uint16_t)(hdr[34] | (hdr[35] << 8));
    uint32_t data_sz = (uint32_t)(hdr[40] | (hdr[41] << 8) | (hdr[42] << 16) | (hdr[43] << 24));
    if (audio_fmt != 1 || bits != 16 || (ch != 1 && ch != 2) || sr == 0) {
        fclose(fp);
        return false;
    }

    eng->wav_fp = fp;
    eng->wav_data_offset = 44;
    eng->wav_data_bytes = data_sz;
    eng->wav_pos_bytes = 0;
    eng->wav_sr = (int)sr;
    eng->wav_ch = (int)ch;
    eng->wav_bits = (int)bits;
    eng->src_kind = SRC_WAV;
    eng->has_track = true;
    eng->sample_rate = (int)sr;
    eng->channels = (int)ch;
    eng->bitrate_kbps = (int)((br * 8u) / 1000u);
    eng->duration_us = br > 0 ? ((uint64_t)data_sz * 1000000ULL) / br : 0;
    snprintf(eng->format_badge, sizeof(eng->format_badge), "WAV");
    return true;
}

static bool load_track_locked(CkAudioEngine *eng, const char *path, bool reset_dsp_and_xfade)
{
    close_source_locked(eng);
    if (reset_dsp_and_xfade) {
        clear_xfade_tail_locked(eng);
        ck_audio_dsp_reset_state(&eng->dsp);
    }
    eng->last_error[0] = '\0';
    eng->title[0] = '\0';
    eng->artist[0] = '\0';
    eng->album[0] = '\0';
    eng->bitrate_kbps = 0;
    eng->current_bpm = 0.0;
    eng->sample_rate = AUDIO_OUT_SR;
    eng->channels = 2;
    snprintf(eng->path, sizeof(eng->path), "%s", path);

    bool ok = false;

    if (ck_audio_is_midi_path(path)) {
        char err[160] = {0};
        if (ck_smf_parse_file(path, &eng->smf_song, err, sizeof(err))) {
            if (init_fluidsynth_locked(eng)) {
                fluid_synth_system_reset(eng->fl_synth);
                eng->has_smf = true;
                eng->smf_cursor = 0;
                eng->src_kind = SRC_MIDI;
                eng->has_track = true;
                eng->duration_us = eng->smf_song.duration_us;
                eng->midi_adaptive_trigger_us = compute_midi_tail_trigger_us(&eng->smf_song);
                eng->current_bpm = eng->smf_song.initial_bpm;
                eng->bitrate_kbps = (int)(eng->smf_song.initial_bpm + 0.5);
                eng->sample_rate = AUDIO_OUT_SR;
                eng->channels = 2;
                snprintf(eng->format_badge, sizeof(eng->format_badge), "MIDI");
                if (eng->smf_song.title[0]) {
                    snprintf(eng->title, sizeof(eng->title), "%s", eng->smf_song.title);
                }
                if (eng->smf_song.copyright[0]) {
                    snprintf(eng->artist, sizeof(eng->artist), "%.*s",
                             (int)(sizeof(eng->artist) - 1), eng->smf_song.copyright);
                }
                ok = true;
            } else {
                ck_smf_free(&eng->smf_song);
                snprintf(eng->last_error, sizeof(eng->last_error), "FluidSynth init failed");
            }
        } else {
            snprintf(eng->last_error, sizeof(eng->last_error), "%s", err[0] ? err : "MIDI parse error");
        }
    } else {
#ifdef HAVE_FFMPEG
        AVFormatContext *fmt = NULL;
        AVDictionary *opts = NULL;
        bool is_url = ck_audio_is_url(path);
        if (is_url) {
            av_dict_set(&opts, "icy", "1", 0);
            av_dict_set(&opts, "reconnect", "1", 0);
            av_dict_set(&opts, "reconnect_streamed", "1", 0);
            av_dict_set(&opts, "reconnect_delay_max", "5", 0);
            av_dict_set(&opts, "timeout", "8000000", 0);
            av_dict_set(&opts, "user_agent", "CK-Core-Audio/1.0", 0);
        }
        int open_rc = avformat_open_input(&fmt, path, NULL, &opts);
        av_dict_free(&opts);
        if (open_rc == 0 && fmt) {
            if (avformat_find_stream_info(fmt, NULL) >= 0) {
                int aidx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
                if (aidx >= 0) {
                    AVStream *st = fmt->streams[aidx];
                    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
                    AVCodecContext *dec = codec ? avcodec_alloc_context3(codec) : NULL;
                    if (dec && avcodec_parameters_to_context(dec, st->codecpar) >= 0 &&
                        avcodec_open2(dec, codec, NULL) == 0) {
                        SwrContext *swr = NULL;
#if LIBAVUTIL_VERSION_MAJOR >= 58
                        AVChannelLayout out_ch = AV_CHANNEL_LAYOUT_STEREO;
                        AVChannelLayout in_ch = dec->ch_layout;
                        if (in_ch.nb_channels <= 0) av_channel_layout_default(&in_ch, 2);
                        swr_alloc_set_opts2(&swr, &out_ch, AV_SAMPLE_FMT_S16, AUDIO_OUT_SR,
                                            &in_ch, dec->sample_fmt, dec->sample_rate, 0, NULL);
#else
                        uint64_t in_mask = dec->channel_layout ? dec->channel_layout
                                           : (uint64_t)av_get_default_channel_layout(dec->channels > 0 ? dec->channels : 2);
                        swr = swr_alloc_set_opts(NULL, AV_CH_LAYOUT_STEREO, AV_SAMPLE_FMT_S16, AUDIO_OUT_SR,
                                                 (int64_t)in_mask, dec->sample_fmt, dec->sample_rate, 0, NULL);
#endif
                        if (swr && swr_init(swr) >= 0) {
                            eng->av_fmt = fmt;
                            eng->av_dec = dec;
                            eng->av_swr = swr;
                            eng->av_stream_idx = aidx;
                            eng->av_eof = false;
                            eng->src_kind = SRC_FFMPEG;
                            eng->has_track = true;
                            eng->is_stream = is_url;
                            eng->icy_poll_tick = 0;
                            if (!is_url && fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
                                eng->duration_us = (uint64_t)fmt->duration;
                            }
                            eng->replaygain_db = parse_replaygain_db(fmt->metadata);
                            if (eng->replaygain_db == 0.0) {
                                eng->replaygain_db = parse_replaygain_db(st->metadata);
                            }
                            ck_audio_dsp_set_replaygain(&eng->dsp, eng->replaygain_enabled, eng->replaygain_db);
                            if (!is_url) {
                                extract_attached_art_locked(eng, fmt);
                            }
                            eng->sample_rate = dec->sample_rate;
#if LIBAVUTIL_VERSION_MAJOR >= 58
                            eng->channels = dec->ch_layout.nb_channels;
#else
                            eng->channels = dec->channels;
#endif
                            if (fmt->bit_rate > 0) eng->bitrate_kbps = (int)(fmt->bit_rate / 1000);
                            else if (dec->bit_rate > 0) eng->bitrate_kbps = (int)(dec->bit_rate / 1000);

                            const AVCodecDescriptor *desc = avcodec_descriptor_get(st->codecpar->codec_id);
                            if (desc && desc->name) {
                                size_t j = 0;
                                for (; desc->name[j] && j < 8 && j + 1 < sizeof(eng->format_badge); ++j) {
                                    eng->format_badge[j] = (char)toupper((unsigned char)desc->name[j]);
                                }
                                eng->format_badge[j] = '\0';
                            } else {
                                snprintf(eng->format_badge, sizeof(eng->format_badge), "AUDIO");
                            }
                            AVDictionaryEntry *tag = av_dict_get(fmt->metadata, "title", NULL, 0);
                            if (!tag) tag = av_dict_get(fmt->metadata, "icy-name", NULL, 0);
                            if (tag && tag->value) snprintf(eng->title, sizeof(eng->title), "%s", tag->value);
                            tag = av_dict_get(fmt->metadata, "artist", NULL, 0);
                            if (!tag) tag = av_dict_get(fmt->metadata, "icy-genre", NULL, 0);
                            if (tag && tag->value) snprintf(eng->artist, sizeof(eng->artist), "%s", tag->value);
                            tag = av_dict_get(fmt->metadata, "StreamTitle", NULL, 0);
                            if (tag && tag->value) snprintf(eng->stream_title, sizeof(eng->stream_title), "%s", tag->value);
                            tag = av_dict_get(fmt->metadata, "album", NULL, 0);
                            if (tag && tag->value) snprintf(eng->album, sizeof(eng->album), "%s", tag->value);
                            ok = true;
                        } else {
                            if (swr) swr_free(&swr);
                            avcodec_free_context(&dec);
                            avformat_close_input(&fmt);
                        }
                    } else {
                        if (dec) avcodec_free_context(&dec);
                        avformat_close_input(&fmt);
                    }
                } else {
                    avformat_close_input(&fmt);
                }
            } else {
                avformat_close_input(&fmt);
            }
        }
#endif
        if (!ok) {
            ok = open_wav_fallback_locked(eng, path);
            if (!ok) {
                snprintf(eng->last_error, sizeof(eng->last_error), "Unsupported or unreadable audio file");
            }
        }
    }

    if (ok && !eng->title[0]) {
        const char *base = strrchr(path, '/');
        snprintf(eng->title, sizeof(eng->title), "%s", base ? base + 1 : path);
    }

    update_backend_label_locked(eng);
    pthread_cond_broadcast(&eng->cv);
    return ok;
}

bool ck_audio_engine_load(CkAudioEngine *eng, const char *path)
{
    if (!eng || !path || !path[0]) return false;
    pthread_mutex_lock(&eng->lock);
    bool ok = load_track_locked(eng, path, true);
    pthread_mutex_unlock(&eng->lock);
    return ok;
}

bool ck_audio_engine_crossfade_to(CkAudioEngine *eng, const char *path)
{
    if (!eng || !path || !path[0]) return false;
    pthread_mutex_lock(&eng->lock);

    int xf_ms = ck_audio_crossfade_ms(eng->crossfade_mode);
    bool can_fade = (xf_ms > 0 && eng->has_track && eng->playing && !eng->paused && !eng->is_stream);
    CkAdaptiveMidiXfadePlan midi_plan;
    bool use_adaptive_midi = false;

    if (can_fade && eng->crossfade_mode == CK_CROSSFADE_ADAPTIVE &&
        eng->src_kind == SRC_MIDI && eng->has_smf && ck_audio_is_midi_path(path)) {
        CkSmfSong probe_in;
        memset(&probe_in, 0, sizeof(probe_in));
        char perr[64] = {0};
        if (ck_smf_parse_file(path, &probe_in, perr, sizeof(perr))) {
            if (ck_audio_plan_adaptive_midi_xfade(&eng->smf_song, eng->position_us,
                                                  eng->current_bpm, &probe_in, &midi_plan)) {
                xf_ms = midi_plan.overlap_ms;
                use_adaptive_midi = true;
            }
            ck_smf_free(&probe_in);
        }
    }

    if (can_fade) {
        size_t max_frames = ((size_t)xf_ms * (size_t)AUDIO_OUT_SR) / 1000u;
        capture_outgoing_tail_locked(eng, max_frames);
        if (use_adaptive_midi && eng->xfade_total_frames > 0) {
            eng->xfade_in_ramp_frames = ((size_t)midi_plan.in_ramp_ms * (size_t)AUDIO_OUT_SR) / 1000u;
            if (eng->xfade_in_ramp_frames > eng->xfade_total_frames) {
                eng->xfade_in_ramp_frames = eng->xfade_total_frames;
            }
            eng->xfade_adaptive_midi = true;
        } else {
            eng->xfade_in_ramp_frames = 0;
            eng->xfade_adaptive_midi = false;
        }
    } else {
        clear_xfade_tail_locked(eng);
    }

    bool ok = load_track_locked(eng, path, !can_fade);
    if (ok) {
        /* On adaptive MIDI->MIDI handover, trim leading dead air while preserving CC/Program setup */
        if (use_adaptive_midi && eng->src_kind == SRC_MIDI && eng->has_smf &&
            eng->fl_synth && midi_plan.in_skip_us > 0) {
            while (eng->smf_cursor < eng->smf_song.event_count &&
                   eng->smf_song.events[eng->smf_cursor].time_us < midi_plan.in_skip_us) {
                const CkMidiEvent *ev = &eng->smf_song.events[eng->smf_cursor++];
                if (ev->type == CK_MIDI_EV_TEMPO && ev->aux > 0) {
                    eng->current_bpm = 60000000.0 / (double)ev->aux;
                } else {
                    dispatch_smf_event(eng->fl_synth, ev, true);
                }
            }
            eng->position_us = midi_plan.in_skip_us;
        }
        eng->playing = true;
        eng->paused = false;
        pthread_cond_broadcast(&eng->cv);
    } else {
        clear_xfade_tail_locked(eng);
    }
    pthread_mutex_unlock(&eng->lock);
    return ok;
}

void ck_audio_engine_set_crossfade(CkAudioEngine *eng, CkCrossfadeMode mode)
{
    if (!eng) return;
    if (mode < CK_CROSSFADE_OFF || mode > CK_CROSSFADE_ADAPTIVE) {
        mode = CK_CROSSFADE_ADAPTIVE;
    }
    pthread_mutex_lock(&eng->lock);
    eng->crossfade_mode = mode;
    if (mode == CK_CROSSFADE_OFF) {
        clear_xfade_tail_locked(eng);
    }
    pthread_mutex_unlock(&eng->lock);
}

CkCrossfadeMode ck_audio_engine_get_crossfade(CkAudioEngine *eng)
{
    if (!eng) return CK_CROSSFADE_OFF;
    pthread_mutex_lock(&eng->lock);
    CkCrossfadeMode m = eng->crossfade_mode;
    pthread_mutex_unlock(&eng->lock);
    return m;
}

void ck_audio_engine_unload(CkAudioEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    close_source_locked(eng);
    clear_xfade_tail_locked(eng);
    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);
}

bool ck_audio_engine_play(CkAudioEngine *eng)
{
    if (!eng) return false;
    pthread_mutex_lock(&eng->lock);
    if (!eng->has_track) {
        pthread_mutex_unlock(&eng->lock);
        return false;
    }
    if (eng->eof_reached) {
        eng->eof_reached = false;
        eng->position_us = 0;
        if (eng->src_kind == SRC_MIDI) {
            eng->smf_cursor = 0;
            if (eng->fl_synth) fluid_synth_system_reset(eng->fl_synth);
        }
#ifdef HAVE_FFMPEG
        else if (eng->src_kind == SRC_FFMPEG && eng->av_fmt && eng->av_dec) {
            av_seek_frame(eng->av_fmt, eng->av_stream_idx, 0, AVSEEK_FLAG_BACKWARD);
            avcodec_flush_buffers(eng->av_dec);
            eng->av_fifo_len = 0;
            eng->av_fifo_pos = 0;
            eng->av_eof = false;
        }
#endif
        else if (eng->src_kind == SRC_WAV && eng->wav_fp) {
            fseek(eng->wav_fp, eng->wav_data_offset, SEEK_SET);
            eng->wav_pos_bytes = 0;
        }
    }
    eng->playing = true;
    eng->paused = false;
    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);
    return true;
}

void ck_audio_engine_pause(CkAudioEngine *eng, bool pause_on)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (eng->playing) {
        eng->paused = pause_on;
        pthread_cond_broadcast(&eng->cv);
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_stop(CkAudioEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->playing = false;
    eng->paused = false;
    eng->eof_reached = false;
    eng->xfade_trigger = false;
    clear_xfade_tail_locked(eng);
    eng->position_us = 0;
    if (eng->src_kind == SRC_MIDI) {
        eng->smf_cursor = 0;
        if (eng->fl_synth) fluid_synth_system_reset(eng->fl_synth);
    }
#ifdef HAVE_FFMPEG
    else if (eng->src_kind == SRC_FFMPEG && eng->av_fmt && eng->av_dec) {
        av_seek_frame(eng->av_fmt, eng->av_stream_idx, 0, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(eng->av_dec);
        eng->av_fifo_len = 0;
        eng->av_fifo_pos = 0;
        eng->av_eof = false;
    }
#endif
    else if (eng->src_kind == SRC_WAV && eng->wav_fp) {
        fseek(eng->wav_fp, eng->wav_data_offset, SEEK_SET);
        eng->wav_pos_bytes = 0;
    }
    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_seek_us(CkAudioEngine *eng, uint64_t target_us)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (!eng->has_track || eng->is_stream) {
        pthread_mutex_unlock(&eng->lock);
        return;
    }
    if (eng->duration_us > 0 && target_us > eng->duration_us) {
        target_us = eng->duration_us;
    }
    eng->eof_reached = false;
    eng->xfade_trigger = false;
    clear_xfade_tail_locked(eng);
    eng->position_us = target_us;

    if (eng->src_kind == SRC_MIDI && eng->has_smf && eng->fl_synth) {
        fluid_synth_system_reset(eng->fl_synth);
        eng->smf_cursor = 0;
        while (eng->smf_cursor < eng->smf_song.event_count &&
               eng->smf_song.events[eng->smf_cursor].time_us < target_us) {
            const CkMidiEvent *ev = &eng->smf_song.events[eng->smf_cursor++];
            if (ev->type == CK_MIDI_EV_TEMPO && ev->aux > 0) {
                eng->current_bpm = 60000000.0 / (double)ev->aux;
            } else {
                dispatch_smf_event(eng->fl_synth, ev, true);
            }
        }
    }
#ifdef HAVE_FFMPEG
    else if (eng->src_kind == SRC_FFMPEG && eng->av_fmt && eng->av_dec) {
        AVStream *st = eng->av_fmt->streams[eng->av_stream_idx];
        int64_t ts = av_rescale_q((int64_t)target_us, (AVRational){1, 1000000}, st->time_base);
        av_seek_frame(eng->av_fmt, eng->av_stream_idx, ts, AVSEEK_FLAG_BACKWARD);
        avcodec_flush_buffers(eng->av_dec);
        eng->av_fifo_len = 0;
        eng->av_fifo_pos = 0;
        eng->av_eof = false;
    }
#endif
    else if (eng->src_kind == SRC_WAV && eng->wav_fp && eng->wav_sr > 0) {
        uint64_t frame_bytes = (uint64_t)(eng->wav_ch * (eng->wav_bits / 8));
        uint64_t byte_off = ((target_us * (uint64_t)eng->wav_sr) / 1000000ULL) * frame_bytes;
        if (byte_off > eng->wav_data_bytes) byte_off = eng->wav_data_bytes;
        eng->wav_pos_bytes = (uint32_t)byte_off;
        fseek(eng->wav_fp, eng->wav_data_offset + (long)byte_off, SEEK_SET);
    }

    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_set_volume(CkAudioEngine *eng, int volume_percent)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    ck_audio_dsp_set_volume(&eng->dsp, volume_percent);
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_set_balance(CkAudioEngine *eng, int balance_percent)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    ck_audio_dsp_set_balance(&eng->dsp, balance_percent);
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_set_eq_enabled(CkAudioEngine *eng, bool enabled)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    ck_audio_dsp_set_eq_enabled(&eng->dsp, enabled);
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_set_eq_preamp(CkAudioEngine *eng, double db)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    ck_audio_dsp_set_preamp(&eng->dsp, db);
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_set_eq_band(CkAudioEngine *eng, int band, double db)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    ck_audio_dsp_set_band(&eng->dsp, band, db);
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_apply_eq_preset(CkAudioEngine *eng, int preset_idx)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    ck_audio_dsp_apply_preset(&eng->dsp, preset_idx);
    pthread_mutex_unlock(&eng->lock);
}

void ck_audio_engine_set_replaygain(CkAudioEngine *eng, bool enabled)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->replaygain_enabled = enabled;
    ck_audio_dsp_set_replaygain(&eng->dsp, enabled, eng->replaygain_db);
    pthread_mutex_unlock(&eng->lock);
}

double ck_audio_engine_eval_eq_db(CkAudioEngine *eng, double freq_hz)
{
    if (!eng) return 0.0;
    pthread_mutex_lock(&eng->lock);
    double db = ck_audio_dsp_eval_eq_db(&eng->dsp, freq_hz);
    pthread_mutex_unlock(&eng->lock);
    return db;
}

bool ck_audio_engine_copy_album_art(CkAudioEngine *eng, uint8_t *out_rgb,
                                    size_t max_bytes, int *out_w, int *out_h)
{
    if (!eng || !out_rgb || !out_w || !out_h) return false;
    pthread_mutex_lock(&eng->lock);
    bool ok = false;
    if (eng->art_rgb && eng->art_w > 0 && eng->art_h > 0) {
        size_t need = (size_t)eng->art_w * (size_t)eng->art_h * 3u;
        if (need <= max_bytes) {
            memcpy(out_rgb, eng->art_rgb, need);
            *out_w = eng->art_w;
            *out_h = eng->art_h;
            ok = true;
        }
    }
    pthread_mutex_unlock(&eng->lock);
    return ok;
}

void ck_audio_engine_get_state(CkAudioEngine *eng, CkAudioLiveState *out_state)
{
    if (!eng || !out_state) return;
    pthread_mutex_lock(&eng->lock);
    memset(out_state, 0, sizeof(*out_state));
    out_state->has_track = eng->has_track;
    out_state->playing = eng->playing;
    out_state->paused = eng->paused;
    out_state->is_midi = (eng->src_kind == SRC_MIDI);
    out_state->is_stream = eng->is_stream;
    out_state->has_album_art = (eng->art_rgb != NULL && eng->art_w > 0 && eng->art_h > 0);
    out_state->replaygain_enabled = eng->replaygain_enabled;
    out_state->replaygain_db = eng->replaygain_db;
    out_state->eof_reached = eng->eof_reached;
    out_state->eof_serial = eng->eof_serial;
    out_state->xfade_trigger = eng->xfade_trigger;
    out_state->xfade_serial = eng->xfade_serial;
    out_state->xfade_active = (eng->xfade_pcm != NULL && eng->xfade_pos_frames < eng->xfade_total_frames);
    out_state->xfade_adaptive_midi = out_state->xfade_active && eng->xfade_adaptive_midi;
    out_state->crossfade_mode = eng->crossfade_mode;
    out_state->position_us = eng->position_us;
    out_state->duration_us = eng->duration_us;
    snprintf(out_state->path, sizeof(out_state->path), "%s", eng->path);
    snprintf(out_state->title, sizeof(out_state->title), "%s", eng->title);
    snprintf(out_state->stream_title, sizeof(out_state->stream_title), "%s", eng->stream_title);
    snprintf(out_state->artist, sizeof(out_state->artist), "%s", eng->artist);
    snprintf(out_state->album, sizeof(out_state->album), "%s", eng->album);
    snprintf(out_state->format_badge, sizeof(out_state->format_badge), "%s", eng->format_badge);
    snprintf(out_state->backend_label, sizeof(out_state->backend_label), "%s", eng->backend_label);
    snprintf(out_state->last_error, sizeof(out_state->last_error), "%s", eng->last_error);
    out_state->bitrate_kbps = eng->bitrate_kbps;
    out_state->current_bpm = eng->current_bpm;
    out_state->sample_rate = eng->sample_rate;
    out_state->channels = eng->channels;
    ck_audio_dsp_get_vis(&eng->dsp, &out_state->vis);
    pthread_mutex_unlock(&eng->lock);
}
