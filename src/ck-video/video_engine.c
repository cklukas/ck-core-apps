#define _POSIX_C_SOURCE 200809L

#include "video_engine.h"

#include <alsa/asoundlib.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
#include <libavutil/mathematics.h>
#include <libavutil/pixdesc.h>
#include <libavutil/time.h>
#if defined(__has_include)
#if __has_include(<libavutil/hwcontext_drm.h>)
#include <libavutil/hwcontext_drm.h>
#define CK_HAVE_FFMPEG_DRM 1
#endif
#endif
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include <pulse/error.h>
#include <pulse/simple.h>

#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define VRING_CAP        8
#define AUDIO_OUT_SR     48000
#define PCM_RING_FRAMES  (AUDIO_OUT_SR * 4) /* 4 seconds stereo S16 ring */

typedef struct {
    AVFrame *frame;
    int64_t logical_us;
    int64_t media_us;
    uint64_t serial;
    bool valid;
} DecodedVideoSlot;

struct CkVideoEngine {
    pthread_mutex_t lock;
    pthread_cond_t cv;
    pthread_t demux_thread;
    pthread_t audio_thread;
    bool demux_running;
    bool audio_running;
    bool quit_threads;
    bool headless_mode;

    /* Demuxer & Decoders (owned by demux_thread except during open/close) */
    AVFormatContext *fmt;
    AVCodecContext *vdec;
    AVBufferRef *hw_device_ctx;
    AVBufferRef *drm_device_ctx;
    enum AVPixelFormat hw_pix_fmt;
    bool hw_fallback_attempted;
    AVCodecContext *adec;
    AVCodecContext *sdec;
    int v_stream_idx;
    int a_stream_idx;
    int s_stream_idx;

    CkVideoMediaInfo info;
    CkSubtitleTrack embedded_subs;
    CkSubtitleTrack external_subs;

    /* Shared transport & clock state (protected by lock) */
    bool playing;
    bool paused;
    bool loop;
    bool muted;
    int volume_percent;
    double speed;

    uint64_t seek_serial;
    bool seek_requested;
    int64_t seek_target_us;
    bool step_one_frame;
    bool reopen_tracks_requested;

    bool ab_start_set;
    bool ab_active;
    int64_t ab_start_us;
    int64_t ab_end_us;

    int64_t clock_media_us;     /* Media position in microseconds */
    int64_t clock_logical_us;   /* Monotonically increasing across gapless loops */
    int64_t loop_epoch_us;      /* Accumulated loop spans added by demuxer */
    uint64_t last_wall_us;
    bool eof_reached;

    /* Decoded video frame ring */
    DecodedVideoSlot vring[VRING_CAP];
    int vring_r;
    int vring_w;
    int vring_count;

    /* Currently presented frame (protected by render_lock) */
    pthread_mutex_t render_lock;
    AVFrame *presented_frame;
    uint64_t frame_seq;

    struct SwsContext *sws_main;
    int sws_main_sw, sws_main_sh, sws_main_fmt, sws_main_dw, sws_main_dh;
    struct SwsContext *sws_icon;
    int sws_icon_sw, sws_icon_sh, sws_icon_fmt, sws_icon_dw, sws_icon_dh;

    /* Stereo S16 PCM ring buffer */
    int16_t *pcm_ring;
    size_t pcm_r;
    size_t pcm_w;
    size_t pcm_count; /* in stereo frames */
    uint64_t pcm_serial;

    char last_error[192];
};

static uint64_t wall_monotonic_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000L);
}

static int64_t rescale_pts_to_us(int64_t pts, AVRational tb)
{
    if (pts == AV_NOPTS_VALUE || tb.den <= 0) return 0;
    return av_rescale_q(pts, tb, (AVRational){ 1, 1000000 });
}

static void clear_vring_locked(CkVideoEngine *eng)
{
    for (int i = 0; i < VRING_CAP; ++i) {
        if (eng->vring[i].valid && eng->vring[i].frame) {
            av_frame_unref(eng->vring[i].frame);
        }
        eng->vring[i].valid = false;
    }
    eng->vring_r = 0;
    eng->vring_w = 0;
    eng->vring_count = 0;
}

static void clear_pcm_locked(CkVideoEngine *eng)
{
    eng->pcm_r = 0;
    eng->pcm_w = 0;
    eng->pcm_count = 0;
}

/* ---------- Audio Output Worker (PulseAudio -> ALSA -> Headless) ---------- */

static void *audio_worker_fn(void *arg)
{
    CkVideoEngine *eng = (CkVideoEngine *)arg;
    pa_simple *pa = NULL;
    snd_pcm_t *alsa_pcm = NULL;
    bool tried_audio_open = false;

    int16_t chunk[1024 * 2];

    for (;;) {
        pthread_mutex_lock(&eng->lock);
        while (!eng->quit_threads &&
               (!eng->playing || eng->paused || eng->pcm_count == 0)) {
            pthread_cond_wait(&eng->cv, &eng->lock);
        }
        if (eng->quit_threads) {
            pthread_mutex_unlock(&eng->lock);
            break;
        }

        size_t take = eng->pcm_count < 512 ? eng->pcm_count : 512;
        int vol = eng->muted ? 0 : eng->volume_percent;
        for (size_t i = 0; i < take; ++i) {
            size_t idx = (eng->pcm_r + i) % PCM_RING_FRAMES;
            int32_t l = ((int32_t)eng->pcm_ring[idx * 2] * vol) / 100;
            int32_t r = ((int32_t)eng->pcm_ring[idx * 2 + 1] * vol) / 100;
            if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
            if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
            chunk[i * 2]     = (int16_t)l;
            chunk[i * 2 + 1] = (int16_t)r;
        }
        eng->pcm_r = (eng->pcm_r + take) % PCM_RING_FRAMES;
        eng->pcm_count -= take;
        pthread_cond_broadcast(&eng->cv);
        pthread_mutex_unlock(&eng->lock);

        if (!eng->headless_mode && !tried_audio_open) {
            tried_audio_open = true;
            pa_sample_spec ss = {
                .format = PA_SAMPLE_S16LE,
                .rate = AUDIO_OUT_SR,
                .channels = 2
            };
            pa_buffer_attr battr = {
                .maxlength = (uint32_t)-1,
                .tlength = 8192,
                .prebuf = (uint32_t)-1,
                .minreq = (uint32_t)-1,
                .fragsize = (uint32_t)-1
            };
            int pa_err = 0;
            pa = pa_simple_new(NULL, "CK Core Video Player", PA_STREAM_PLAYBACK,
                               NULL, "Video Audio", &ss, NULL, &battr, &pa_err);
            if (!pa) {
                if (snd_pcm_open(&alsa_pcm, "default", SND_PCM_STREAM_PLAYBACK, 0) >= 0 && alsa_pcm) {
                    if (snd_pcm_set_params(alsa_pcm, SND_PCM_FORMAT_S16_LE,
                                           SND_PCM_ACCESS_RW_INTERLEAVED, 2,
                                           AUDIO_OUT_SR, 1, 50000) < 0) {
                        snd_pcm_close(alsa_pcm);
                        alsa_pcm = NULL;
                    }
                }
            }
        }

        if (pa) {
            int pa_err = 0;
            if (pa_simple_write(pa, chunk, take * 4u, &pa_err) < 0) {
                pa_simple_free(pa);
                pa = NULL;
            }
        } else if (alsa_pcm) {
            snd_pcm_sframes_t wr = snd_pcm_writei(alsa_pcm, chunk, (snd_pcm_uframes_t)take);
            if (wr < 0) {
                snd_pcm_recover(alsa_pcm, (int)wr, 1);
            }
        } else {
            /* Headless / no-audio-device fallback: pace at exact 48 kHz real time */
            uint64_t us = ((uint64_t)take * 1000000ULL) / AUDIO_OUT_SR;
            struct timespec req = {
                .tv_sec = (time_t)(us / 1000000ULL),
                .tv_nsec = (long)((us % 1000000ULL) * 1000ULL)
            };
            nanosleep(&req, NULL);
        }
    }

    if (pa) pa_simple_free(pa);
    if (alsa_pcm) snd_pcm_close(alsa_pcm);
    return NULL;
}

/* ---------- Decoder Helpers (Software + DRM_PRIME / VA-API / V4L2-M2M Zero-Copy) ---------- */

/* Standard DRM FourCCs used when coalescing multi-layer VA-API DRM descriptors */
#define CK_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define CK_DRM_FMT_R8       CK_FOURCC('R', '8', ' ', ' ')
#define CK_DRM_FMT_GR88     CK_FOURCC('G', 'R', '8', '8')
#define CK_DRM_FMT_RG88     CK_FOURCC('R', 'G', '8', '8')
#define CK_DRM_FMT_R16      CK_FOURCC('R', '1', '6', ' ')
#define CK_DRM_FMT_GR1616   CK_FOURCC('G', 'R', '3', '2')
#define CK_DRM_FMT_RG1616   CK_FOURCC('R', 'G', '3', '2')
#define CK_DRM_FMT_NV12     CK_FOURCC('N', 'V', '1', '2')
#define CK_DRM_FMT_P010     CK_FOURCC('P', '0', '1', '0')

static enum AVPixelFormat hw_get_format_cb(AVCodecContext *ctx, const enum AVPixelFormat *pix_fmts)
{
    CkVideoEngine *eng = (CkVideoEngine *)ctx->opaque;
    if (eng && eng->hw_pix_fmt != AV_PIX_FMT_NONE) {
        for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
            if (*p == AV_PIX_FMT_DRM_PRIME) {
                return AV_PIX_FMT_DRM_PRIME;
            }
            if (*p == eng->hw_pix_fmt) {
                return *p;
            }
        }
    }
    for (const enum AVPixelFormat *p = pix_fmts; *p != AV_PIX_FMT_NONE; ++p) {
        if (*p != AV_PIX_FMT_DRM_PRIME && *p != AV_PIX_FMT_VAAPI) {
            return *p;
        }
    }
    return pix_fmts[0];
}

static AVCodecContext *open_stream_decoder(AVFormatContext *fmt, int stream_idx, int threads)
{
    if (!fmt || stream_idx < 0 || stream_idx >= (int)fmt->nb_streams) return NULL;
    AVStream *st = fmt->streams[stream_idx];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!codec) return NULL;
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return NULL;
    if (avcodec_parameters_to_context(ctx, st->codecpar) < 0) {
        avcodec_free_context(&ctx);
        return NULL;
    }
    ctx->pkt_timebase = st->time_base;
    if (threads > 1) ctx->thread_count = threads;
    if (avcodec_open2(ctx, codec, NULL) < 0) {
        avcodec_free_context(&ctx);
        return NULL;
    }
    return ctx;
}

static const char *v4l2m2m_decoder_name(enum AVCodecID id)
{
    switch (id) {
        case AV_CODEC_ID_H264: return "h264_v4l2m2m";
        case AV_CODEC_ID_HEVC: return "hevc_v4l2m2m";
        case AV_CODEC_ID_VP9:  return "vp9_v4l2m2m";
        case AV_CODEC_ID_VP8:  return "vp8_v4l2m2m";
        case AV_CODEC_ID_AV1:  return "av1_v4l2m2m";
        default:               return NULL;
    }
}

#ifdef CK_HAVE_FFMPEG_DRM
static bool has_readable_v4l2_device(void)
{
    DIR *dir = opendir("/dev");
    if (!dir) return false;
    bool found = false;
    struct dirent *de = NULL;
    while ((de = readdir(dir)) != NULL) {
        if (strncmp(de->d_name, "video", 5) == 0 &&
            de->d_name[5] >= '0' && de->d_name[5] <= '9') {
            char dev_path[64];
            snprintf(dev_path, sizeof(dev_path), "/dev/%.48s", de->d_name);
            if (access(dev_path, R_OK) == 0) {
                found = true;
                break;
            }
        }
    }
    closedir(dir);
    return found;
}
#endif

static AVCodecContext *open_video_decoder(CkVideoEngine *eng, AVFormatContext *fmt, int stream_idx)
{
    eng->hw_pix_fmt = AV_PIX_FMT_NONE;
    eng->info.hw_decode_active = false;
    snprintf(eng->info.hw_backend, sizeof(eng->info.hw_backend), "software");

    const char *hw_env = getenv("CK_VIDEO_HWDEC");
    const char *dis_env = getenv("CK_VIDEO_DISABLE_HWDEC");
    bool allow_hw = !(dis_env && strcmp(dis_env, "1") == 0) &&
                    !(hw_env && (strcasecmp(hw_env, "0") == 0 ||
                                 strcasecmp(hw_env, "off") == 0 ||
                                 strcasecmp(hw_env, "none") == 0));

#ifdef CK_HAVE_FFMPEG_DRM
    if (allow_hw && !eng->headless_mode && fmt && stream_idx >= 0 && stream_idx < (int)fmt->nb_streams) {
        AVStream *st = fmt->streams[stream_idx];
        const char *drm_node = getenv("CK_VIDEO_DRM_DEVICE");
        if (!drm_node || !drm_node[0]) {
            drm_node = (access("/dev/dri/renderD128", R_OK) == 0) ? "/dev/dri/renderD128" : NULL;
        }

        /* 1. Try V4L2-M2M / DRM direct AV_PIX_FMT_DRM_PRIME hardware decoder when available */
        if (!hw_env || strcasecmp(hw_env, "auto") == 0 || strcasecmp(hw_env, "drm") == 0 ||
            strcasecmp(hw_env, "v4l2m2m") == 0) {
            const char *m2m_name = v4l2m2m_decoder_name(st->codecpar->codec_id);
            const AVCodec *m2m_codec = (m2m_name && has_readable_v4l2_device())
                                       ? avcodec_find_decoder_by_name(m2m_name) : NULL;
            if (m2m_codec) {
                AVBufferRef *drm_dev = NULL;
                if (av_hwdevice_ctx_create(&drm_dev, AV_HWDEVICE_TYPE_DRM, drm_node, NULL, 0) == 0) {
                    AVCodecContext *ctx = avcodec_alloc_context3(m2m_codec);
                    if (ctx && avcodec_parameters_to_context(ctx, st->codecpar) >= 0) {
                        ctx->pkt_timebase = st->time_base;
                        ctx->opaque = eng;
                        ctx->hw_device_ctx = av_buffer_ref(drm_dev);
                        eng->hw_pix_fmt = AV_PIX_FMT_DRM_PRIME;
                        ctx->get_format = hw_get_format_cb;
                        if (avcodec_open2(ctx, m2m_codec, NULL) == 0) {
                            eng->hw_device_ctx = drm_dev;
                            eng->info.hw_decode_active = true;
                            snprintf(eng->info.hw_backend, sizeof(eng->info.hw_backend), "v4l2m2m-drm");
                            return ctx;
                        }
                    }
                    if (ctx) avcodec_free_context(&ctx);
                    av_buffer_unref(&drm_dev);
                    eng->hw_pix_fmt = AV_PIX_FMT_NONE;
                }
            }
        }

        /* 2. Try standard FFmpeg hwaccel (DRM or VA-API -> derived DRM_PRIME) */
        const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
        const enum AVHWDeviceType try_types[2] = { AV_HWDEVICE_TYPE_DRM, AV_HWDEVICE_TYPE_VAAPI };
        for (int t = 0; codec && t < 2; ++t) {
            enum AVHWDeviceType hw_type = try_types[t];
            if (hw_env && strcasecmp(hw_env, "drm") == 0 && hw_type != AV_HWDEVICE_TYPE_DRM) continue;
            if (hw_env && strcasecmp(hw_env, "vaapi") == 0 && hw_type != AV_HWDEVICE_TYPE_VAAPI) continue;
            if (hw_type == AV_HWDEVICE_TYPE_VAAPI && !drm_node) continue;

            enum AVPixelFormat found_pix = AV_PIX_FMT_NONE;
            for (int cfg_i = 0;; ++cfg_i) {
                const AVCodecHWConfig *cfg = avcodec_get_hw_config(codec, cfg_i);
                if (!cfg) break;
                if ((cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) &&
                    cfg->device_type == hw_type) {
                    found_pix = cfg->pix_fmt;
                    break;
                }
            }
            if (found_pix == AV_PIX_FMT_NONE) continue;

            AVBufferRef *hw_dev = NULL;
            if (av_hwdevice_ctx_create(&hw_dev, hw_type, drm_node, NULL, 0) < 0 || !hw_dev) {
                continue;
            }
            AVCodecContext *ctx = avcodec_alloc_context3(codec);
            if (ctx && avcodec_parameters_to_context(ctx, st->codecpar) >= 0) {
                ctx->pkt_timebase = st->time_base;
                ctx->opaque = eng;
                ctx->hw_device_ctx = av_buffer_ref(hw_dev);
                eng->hw_pix_fmt = found_pix;
                ctx->get_format = hw_get_format_cb;
                if (avcodec_open2(ctx, codec, NULL) == 0) {
                    eng->hw_device_ctx = hw_dev;
                    if (hw_type == AV_HWDEVICE_TYPE_VAAPI) {
                        (void)av_hwdevice_ctx_create_derived(
                            &eng->drm_device_ctx, AV_HWDEVICE_TYPE_DRM, hw_dev, 0);
                        snprintf(eng->info.hw_backend, sizeof(eng->info.hw_backend), "vaapi-drm");
                    } else {
                        snprintf(eng->info.hw_backend, sizeof(eng->info.hw_backend), "drm-prime");
                    }
                    eng->info.hw_decode_active = true;
                    return ctx;
                }
            }
            if (ctx) avcodec_free_context(&ctx);
            av_buffer_unref(&hw_dev);
            eng->hw_pix_fmt = AV_PIX_FMT_NONE;
        }
    }
#else
    (void)allow_hw;
#endif
    return open_stream_decoder(fmt, stream_idx, 3);
}

static void normalize_decoded_hw_frame(CkVideoEngine *eng, AVFrame *vframe)
{
#ifdef CK_HAVE_FFMPEG_DRM
    if (vframe && vframe->format == AV_PIX_FMT_VAAPI && eng->drm_device_ctx) {
        AVFrame *drm_fr = av_frame_alloc();
        if (drm_fr) {
            drm_fr->format = AV_PIX_FMT_DRM_PRIME;
            if (av_hwframe_map(drm_fr, vframe, AV_HWFRAME_MAP_READ | AV_HWFRAME_MAP_DIRECT) == 0) {
                av_frame_copy_props(drm_fr, vframe);
                drm_fr->width = vframe->width;
                drm_fr->height = vframe->height;
                av_frame_unref(vframe);
                av_frame_move_ref(vframe, drm_fr);
            }
            av_frame_free(&drm_fr);
        }
    }
#else
    (void)eng;
    (void)vframe;
#endif
}

static void refresh_stream_hdr_summary_locked(CkVideoEngine *eng, const AVFrame *fr)
{
    if (!eng || !fr) return;
    CkVideoHdrMetadata hm;
    ck_video_extract_hdr_metadata_from_avframe(fr, &hm);
    eng->info.is_hdr = hm.is_hdr;
    if (hm.transfer_function == CK_VIDEO_COLOR_TF_ST2084_PQ) {
        snprintf(eng->info.hdr_summary, sizeof(eng->info.hdr_summary),
                 "HDR10 (BT.2020 SMPTE ST 2084 PQ)");
    } else if (hm.transfer_function == CK_VIDEO_COLOR_TF_HLG) {
        snprintf(eng->info.hdr_summary, sizeof(eng->info.hdr_summary),
                 "HDR HLG (BT.2020 ARIB STD-B67)");
    } else if (hm.primaries == CK_VIDEO_COLOR_PRI_DISPLAY_P3) {
        snprintf(eng->info.hdr_summary, sizeof(eng->info.hdr_summary), "Wide Gamut (Display-P3)");
    } else {
        snprintf(eng->info.hdr_summary, sizeof(eng->info.hdr_summary), "SDR (BT.709 / sRGB)");
    }
}

static void push_video_frame_blocking(CkVideoEngine *eng, AVFrame *src_frame,
                                      int64_t media_us, int64_t logical_us, uint64_t serial)
{
    pthread_mutex_lock(&eng->lock);
    while (!eng->quit_threads && !eng->seek_requested &&
           serial == eng->seek_serial && eng->vring_count >= VRING_CAP) {
        pthread_cond_wait(&eng->cv, &eng->lock);
    }
    if (eng->quit_threads || eng->seek_requested || serial != eng->seek_serial) {
        pthread_mutex_unlock(&eng->lock);
        return;
    }

    DecodedVideoSlot *slot = &eng->vring[eng->vring_w];
    if (!slot->frame) slot->frame = av_frame_alloc();
    if (slot->frame) {
        av_frame_unref(slot->frame);
        av_frame_move_ref(slot->frame, src_frame);
        slot->media_us = media_us;
        slot->logical_us = logical_us;
        slot->serial = serial;
        slot->valid = true;
        eng->vring_w = (eng->vring_w + 1) % VRING_CAP;
        eng->vring_count++;
    }
    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);
}

static void push_pcm_samples_blocking(CkVideoEngine *eng, const int16_t *stereo_pcm,
                                      size_t frames, uint64_t serial)
{
    size_t offset = 0;
    while (offset < frames) {
        pthread_mutex_lock(&eng->lock);
        while (!eng->quit_threads && !eng->seek_requested &&
               serial == eng->seek_serial &&
               eng->pcm_count >= PCM_RING_FRAMES - 64) {
            pthread_cond_wait(&eng->cv, &eng->lock);
        }
        if (eng->quit_threads || eng->seek_requested || serial != eng->seek_serial) {
            pthread_mutex_unlock(&eng->lock);
            return;
        }

        size_t space = (PCM_RING_FRAMES - 1) - eng->pcm_count;
        size_t n = (frames - offset) < space ? (frames - offset) : space;
        for (size_t i = 0; i < n; ++i) {
            size_t dst_i = (eng->pcm_w + i) % PCM_RING_FRAMES;
            eng->pcm_ring[dst_i * 2]     = stereo_pcm[(offset + i) * 2];
            eng->pcm_ring[dst_i * 2 + 1] = stereo_pcm[(offset + i) * 2 + 1];
        }
        eng->pcm_w = (eng->pcm_w + n) % PCM_RING_FRAMES;
        eng->pcm_count += n;
        offset += n;
        pthread_cond_broadcast(&eng->cv);
        pthread_mutex_unlock(&eng->lock);
    }
}

static void reopen_selected_tracks_unlocked(CkVideoEngine *eng)
{
    if (eng->adec) avcodec_free_context(&eng->adec);
    if (eng->sdec) avcodec_free_context(&eng->sdec);
    eng->a_stream_idx = -1;
    eng->s_stream_idx = -1;

    pthread_mutex_lock(&eng->lock);
    int a_sel = eng->info.active_audio_track;
    int s_sel = eng->info.active_subtitle_track;
    if (a_sel >= 0 && a_sel < eng->info.audio_track_count) {
        eng->a_stream_idx = eng->info.audio_tracks[a_sel].stream_index;
    }
    if (s_sel >= 0 && s_sel < eng->info.subtitle_track_count) {
        eng->s_stream_idx = eng->info.subtitle_tracks[s_sel].stream_index;
    }
    pthread_mutex_unlock(&eng->lock);

    if (eng->a_stream_idx >= 0) {
        eng->adec = open_stream_decoder(eng->fmt, eng->a_stream_idx, 1);
    }
    if (eng->s_stream_idx >= 0) {
        eng->sdec = open_stream_decoder(eng->fmt, eng->s_stream_idx, 1);
        pthread_mutex_lock(&eng->lock);
        ck_video_subtitles_free(&eng->embedded_subs);
        pthread_mutex_unlock(&eng->lock);
    }
}

/* ---------- Demux & Decode Thread (with Gapless Loop Pre-Wrap) ---------- */

static void *demux_worker_fn(void *arg)
{
    CkVideoEngine *eng = (CkVideoEngine *)arg;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *vframe = av_frame_alloc();
    AVFrame *aframe = av_frame_alloc();

    SwrContext *swr = NULL;
    int swr_in_sr = 0;
    int swr_in_fmt = -1;
    int swr_in_ch = 0;
    int16_t *pcm_tmp = malloc(16384 * 2 * sizeof(int16_t));

    int64_t next_fallback_v_us = 0;
    int64_t frame_dur_us = (eng->info.fps > 1.0)
                           ? (int64_t)llround(1000000.0 / eng->info.fps)
                           : 33333LL;

    for (;;) {
        pthread_mutex_lock(&eng->lock);
        if (eng->quit_threads) {
            pthread_mutex_unlock(&eng->lock);
            break;
        }

        if (eng->reopen_tracks_requested) {
            eng->reopen_tracks_requested = false;
            clear_pcm_locked(eng);
            pthread_mutex_unlock(&eng->lock);
            if (swr) swr_free(&swr);
            reopen_selected_tracks_unlocked(eng);
            continue;
        }

        if (eng->seek_requested) {
            int64_t target_us = eng->seek_target_us;
            uint64_t cur_serial = eng->seek_serial;
            eng->seek_requested = false;
            eng->eof_reached = false;
            eng->loop_epoch_us = 0;
            clear_vring_locked(eng);
            clear_pcm_locked(eng);
            pthread_mutex_unlock(&eng->lock);

            int64_t seek_ts = av_rescale_q(target_us, (AVRational){ 1, 1000000 }, AV_TIME_BASE_Q);
            av_seek_frame(eng->fmt, -1, seek_ts, AVSEEK_FLAG_BACKWARD);
            if (eng->vdec) avcodec_flush_buffers(eng->vdec);
            if (eng->adec) avcodec_flush_buffers(eng->adec);
            if (eng->sdec) avcodec_flush_buffers(eng->sdec);
            next_fallback_v_us = target_us;

            /* Decode forward quietly to exact target_us so paused scrubbing shows exact frame */
            if (eng->vdec && eng->v_stream_idx >= 0) {
                AVFrame *best = av_frame_alloc();
                bool got_best = false;
                int64_t best_us = target_us;
                int safety_pkts = 0;
                while (safety_pkts < 600) {
                    pthread_mutex_lock(&eng->lock);
                    bool abort_seek = (eng->quit_threads || eng->seek_requested || cur_serial != eng->seek_serial);
                    pthread_mutex_unlock(&eng->lock);
                    if (abort_seek) break;

                    int rr = av_read_frame(eng->fmt, pkt);
                    if (rr < 0) break;
                    safety_pkts++;
                    if (pkt->stream_index == eng->v_stream_idx) {
                        if (avcodec_send_packet(eng->vdec, pkt) >= 0) {
                            while (avcodec_receive_frame(eng->vdec, vframe) >= 0) {
                                normalize_decoded_hw_frame(eng, vframe);
                                int64_t pts = vframe->best_effort_timestamp;
                                int64_t mus = (pts != AV_NOPTS_VALUE)
                                              ? rescale_pts_to_us(pts, eng->fmt->streams[eng->v_stream_idx]->time_base)
                                              : next_fallback_v_us;
                                next_fallback_v_us = mus + frame_dur_us;
                                av_frame_unref(best);
                                av_frame_move_ref(best, vframe);
                                best_us = mus;
                                got_best = true;
                                if (mus >= target_us - (frame_dur_us / 2)) {
                                    safety_pkts = 100000;
                                    break;
                                }
                            }
                        }
                    }
                    av_packet_unref(pkt);
                }
                if (got_best) {
                    pthread_mutex_lock(&eng->render_lock);
                    if (!eng->presented_frame) eng->presented_frame = av_frame_alloc();
                    if (eng->presented_frame) {
                        av_frame_unref(eng->presented_frame);
                        av_frame_ref(eng->presented_frame, best);
                        eng->frame_seq++;
                    }
                    pthread_mutex_unlock(&eng->render_lock);

                    pthread_mutex_lock(&eng->lock);
                    if (cur_serial == eng->seek_serial) {
                        eng->clock_media_us = best_us;
                        eng->clock_logical_us = best_us;
                        eng->last_wall_us = wall_monotonic_us();
                    }
                    pthread_mutex_unlock(&eng->lock);
                }
                av_frame_free(&best);
            }
            continue;
        }

        if (eng->eof_reached) {
            pthread_cond_wait(&eng->cv, &eng->lock);
            pthread_mutex_unlock(&eng->lock);
            continue;
        }

        uint64_t cur_serial = eng->seek_serial;
        bool loop_enabled = eng->loop;
        bool ab_on = eng->ab_active && (eng->ab_end_us > eng->ab_start_us + 100000LL);
        int64_t ab_a = eng->ab_start_us;
        int64_t ab_b = eng->ab_end_us;
        double cur_speed = eng->speed;
        int64_t cur_epoch = eng->loop_epoch_us;
        int64_t media_dur_us = eng->info.duration_us;
        pthread_mutex_unlock(&eng->lock);

        /* Check A-B repeat upper bound */
        if (ab_on) {
            pthread_mutex_lock(&eng->lock);
            int64_t cur_m = eng->clock_media_us;
            pthread_mutex_unlock(&eng->lock);
            if (cur_m >= ab_b) {
                pthread_mutex_lock(&eng->lock);
                eng->seek_target_us = ab_a;
                eng->seek_requested = true;
                eng->seek_serial++;
                pthread_mutex_unlock(&eng->lock);
                continue;
            }
        }

        int ret = av_read_frame(eng->fmt, pkt);
        if (ret < 0) {
            /* Drain final buffered frames at stream end */
            if (eng->vdec && eng->v_stream_idx >= 0) {
                avcodec_send_packet(eng->vdec, NULL);
                while (avcodec_receive_frame(eng->vdec, vframe) >= 0) {
                    normalize_decoded_hw_frame(eng, vframe);
                    int64_t pts = vframe->best_effort_timestamp;
                    int64_t mus = (pts != AV_NOPTS_VALUE)
                                  ? rescale_pts_to_us(pts, eng->fmt->streams[eng->v_stream_idx]->time_base)
                                  : next_fallback_v_us;
                    next_fallback_v_us = mus + frame_dur_us;
                    push_video_frame_blocking(eng, vframe, mus, cur_epoch + mus, cur_serial);
                }
            }
            if (eng->adec && eng->a_stream_idx >= 0 && swr && pcm_tmp) {
                avcodec_send_packet(eng->adec, NULL);
                while (avcodec_receive_frame(eng->adec, aframe) >= 0) {
                    int out_max = swr_get_out_samples(swr, aframe->nb_samples);
                    if (out_max > 0 && out_max <= 16384) {
                        uint8_t *out_ptr[1] = { (uint8_t *)pcm_tmp };
                        int converted = swr_convert(swr, out_ptr, out_max,
                                                    (const uint8_t **)aframe->extended_data,
                                                    aframe->nb_samples);
                        if (converted > 0) {
                            push_pcm_samples_blocking(eng, pcm_tmp, (size_t)converted, cur_serial);
                        }
                    }
                    av_frame_unref(aframe);
                }
            }

            /* Gapless loop pre-wrap: immediately rewind demuxer to frame 0 without stopping
             * audio sink or waiting for the display ring to empty! */
            pthread_mutex_lock(&eng->lock);
            bool do_loop = eng->loop && !eng->quit_threads && !eng->seek_requested &&
                           cur_serial == eng->seek_serial;
            if (do_loop) {
                int64_t span = (media_dur_us > 0) ? media_dur_us : next_fallback_v_us;
                if (span < frame_dur_us) span = frame_dur_us;
                eng->loop_epoch_us += span;
                pthread_mutex_unlock(&eng->lock);

                av_seek_frame(eng->fmt, -1, 0, AVSEEK_FLAG_BACKWARD);
                if (eng->vdec) avcodec_flush_buffers(eng->vdec);
                if (eng->adec) avcodec_flush_buffers(eng->adec);
                if (eng->sdec) avcodec_flush_buffers(eng->sdec);
                next_fallback_v_us = 0;
                continue;
            }
            eng->eof_reached = true;
            pthread_cond_broadcast(&eng->cv);
            pthread_mutex_unlock(&eng->lock);
            continue;
        }

        if (pkt->stream_index == eng->v_stream_idx && eng->vdec) {
            int send_rc = avcodec_send_packet(eng->vdec, pkt);
            if (send_rc < 0 && eng->info.hw_decode_active && !eng->hw_fallback_attempted) {
                eng->hw_fallback_attempted = true;
                avcodec_free_context(&eng->vdec);
                if (eng->drm_device_ctx) av_buffer_unref(&eng->drm_device_ctx);
                if (eng->hw_device_ctx) av_buffer_unref(&eng->hw_device_ctx);
                eng->hw_pix_fmt = AV_PIX_FMT_NONE;
                eng->vdec = open_stream_decoder(eng->fmt, eng->v_stream_idx, 3);
                pthread_mutex_lock(&eng->lock);
                eng->info.hw_decode_active = false;
                snprintf(eng->info.hw_backend, sizeof(eng->info.hw_backend), "software");
                pthread_mutex_unlock(&eng->lock);
                if (eng->vdec) {
                    send_rc = avcodec_send_packet(eng->vdec, pkt);
                }
            }
            if (send_rc >= 0 && eng->vdec) {
                for (;;) {
                    int recv_rc = avcodec_receive_frame(eng->vdec, vframe);
                    if (recv_rc < 0) {
                        if (recv_rc != AVERROR(EAGAIN) && recv_rc != AVERROR_EOF &&
                            eng->info.hw_decode_active && !eng->hw_fallback_attempted) {
                            pthread_mutex_lock(&eng->render_lock);
                            bool no_frame_yet = (eng->presented_frame == NULL);
                            pthread_mutex_unlock(&eng->render_lock);
                            if (no_frame_yet) {
                                eng->hw_fallback_attempted = true;
                                avcodec_free_context(&eng->vdec);
                                if (eng->drm_device_ctx) av_buffer_unref(&eng->drm_device_ctx);
                                if (eng->hw_device_ctx) av_buffer_unref(&eng->hw_device_ctx);
                                eng->hw_pix_fmt = AV_PIX_FMT_NONE;
                                eng->vdec = open_stream_decoder(eng->fmt, eng->v_stream_idx, 3);
                                pthread_mutex_lock(&eng->lock);
                                eng->info.hw_decode_active = false;
                                snprintf(eng->info.hw_backend, sizeof(eng->info.hw_backend), "software");
                                pthread_mutex_unlock(&eng->lock);
                                if (eng->vdec && avcodec_send_packet(eng->vdec, pkt) >= 0) {
                                    continue;
                                }
                            }
                        }
                        break;
                    }
                    normalize_decoded_hw_frame(eng, vframe);
                    int64_t pts = vframe->best_effort_timestamp;
                    int64_t mus = (pts != AV_NOPTS_VALUE)
                                  ? rescale_pts_to_us(pts, eng->fmt->streams[eng->v_stream_idx]->time_base)
                                  : next_fallback_v_us;
                    next_fallback_v_us = mus + frame_dur_us;

                    /* Publish the very first decoded frame immediately on open */
                    pthread_mutex_lock(&eng->render_lock);
                    bool need_initial = (eng->presented_frame == NULL);
                    if (need_initial) {
                        eng->presented_frame = av_frame_alloc();
                        if (eng->presented_frame) {
                            av_frame_ref(eng->presented_frame, vframe);
                            eng->frame_seq++;
                        }
                    }
                    pthread_mutex_unlock(&eng->render_lock);

                    if (need_initial) {
                        pthread_mutex_lock(&eng->lock);
                        refresh_stream_hdr_summary_locked(eng, vframe);
                        pthread_mutex_unlock(&eng->lock);
                    }

                    push_video_frame_blocking(eng, vframe, mus, cur_epoch + mus, cur_serial);
                }
            }
        } else if (pkt->stream_index == eng->a_stream_idx && eng->adec && pcm_tmp) {
            if (avcodec_send_packet(eng->adec, pkt) >= 0) {
                while (avcodec_receive_frame(eng->adec, aframe) >= 0) {
                    /* Strict loop-duration trim so trailing AAC padding never stretches loop period */
                    int64_t apts_us = (aframe->best_effort_timestamp != AV_NOPTS_VALUE)
                                      ? rescale_pts_to_us(aframe->best_effort_timestamp,
                                                          eng->fmt->streams[eng->a_stream_idx]->time_base)
                                      : 0;
                    if (loop_enabled && media_dur_us > 0 && apts_us >= media_dur_us) {
                        av_frame_unref(aframe);
                        continue;
                    }

                    int eff_in_sr = (int)llround((double)aframe->sample_rate * cur_speed);
                    if (eff_in_sr < 4000) eff_in_sr = 4000;
                    if (eff_in_sr > 384000) eff_in_sr = 384000;
                    int ch_cnt = aframe->ch_layout.nb_channels;

                    if (!swr || swr_in_sr != eff_in_sr ||
                        swr_in_fmt != aframe->format || swr_in_ch != ch_cnt) {
                        if (swr) swr_free(&swr);
                        AVChannelLayout out_ch = AV_CHANNEL_LAYOUT_STEREO;
                        if (swr_alloc_set_opts2(&swr,
                                                &out_ch, AV_SAMPLE_FMT_S16, AUDIO_OUT_SR,
                                                &aframe->ch_layout, (enum AVSampleFormat)aframe->format,
                                                eff_in_sr, 0, NULL) == 0 &&
                            swr_init(swr) >= 0) {
                            swr_in_sr = eff_in_sr;
                            swr_in_fmt = aframe->format;
                            swr_in_ch = ch_cnt;
                        } else if (swr) {
                            swr_free(&swr);
                        }
                    }

                    if (swr) {
                        int out_max = swr_get_out_samples(swr, aframe->nb_samples);
                        if (out_max > 0 && out_max <= 16384) {
                            uint8_t *out_ptr[1] = { (uint8_t *)pcm_tmp };
                            int converted = swr_convert(swr, out_ptr, out_max,
                                                        (const uint8_t **)aframe->extended_data,
                                                        aframe->nb_samples);
                            if (converted > 0) {
                                push_pcm_samples_blocking(eng, pcm_tmp, (size_t)converted, cur_serial);
                            }
                        }
                    }
                    av_frame_unref(aframe);
                }
            }
        } else if (pkt->stream_index == eng->s_stream_idx && eng->sdec) {
            AVSubtitle sub;
            memset(&sub, 0, sizeof(sub));
            int got_sub = 0;
            if (avcodec_decode_subtitle2(eng->sdec, &sub, &got_sub, pkt) >= 0 && got_sub) {
                int64_t base_us = (pkt->pts != AV_NOPTS_VALUE)
                                  ? rescale_pts_to_us(pkt->pts, eng->fmt->streams[eng->s_stream_idx]->time_base)
                                  : 0;
                int64_t s_us = base_us + (int64_t)sub.start_display_time * 1000LL;
                int64_t e_us = base_us + (int64_t)sub.end_display_time * 1000LL;
                if (e_us <= s_us && pkt->duration > 0) {
                    e_us = s_us + rescale_pts_to_us(pkt->duration,
                                                    eng->fmt->streams[eng->s_stream_idx]->time_base);
                }
                if (e_us <= s_us) e_us = s_us + 3000000LL;

                for (unsigned int r = 0; r < sub.num_rects; ++r) {
                    const char *txt = sub.rects[r]->text ? sub.rects[r]->text : sub.rects[r]->ass;
                    if (txt && txt[0]) {
                        pthread_mutex_lock(&eng->lock);
                        ck_video_subtitles_add_cue(&eng->embedded_subs, s_us, e_us, txt);
                        pthread_mutex_unlock(&eng->lock);
                    }
                }
                avsubtitle_free(&sub);
            }
        }
        av_packet_unref(pkt);
    }

    free(pcm_tmp);
    if (swr) swr_free(&swr);
    av_frame_free(&vframe);
    av_frame_free(&aframe);
    av_packet_free(&pkt);
    return NULL;
}

/* ---------- Public Lifecycle & Controls ---------- */

CkVideoEngine *ck_video_engine_create(void)
{
    av_log_set_level(AV_LOG_ERROR);
    CkVideoEngine *eng = calloc(1, sizeof(*eng));
    if (!eng) return NULL;

    pthread_mutex_init(&eng->lock, NULL);
    pthread_mutex_init(&eng->render_lock, NULL);
    pthread_cond_init(&eng->cv, NULL);

    eng->v_stream_idx = -1;
    eng->a_stream_idx = -1;
    eng->s_stream_idx = -1;
    eng->volume_percent = 85;
    eng->speed = 1.0;
    eng->headless_mode = (getenv("CK_VIDEO_FORCE_HEADLESS") != NULL);

    eng->pcm_ring = calloc(PCM_RING_FRAMES * 2u, sizeof(int16_t));
    if (!eng->pcm_ring) {
        free(eng);
        return NULL;
    }

    if (pthread_create(&eng->audio_thread, NULL, audio_worker_fn, eng) == 0) {
        eng->audio_running = true;
    }
    return eng;
}

void ck_video_engine_close(CkVideoEngine *eng)
{
    if (!eng) return;

    if (eng->demux_running) {
        pthread_mutex_lock(&eng->lock);
        eng->quit_threads = true;
        pthread_cond_broadcast(&eng->cv);
        pthread_mutex_unlock(&eng->lock);
        pthread_join(eng->demux_thread, NULL);
        eng->demux_running = false;

        pthread_mutex_lock(&eng->lock);
        eng->quit_threads = false;
        pthread_mutex_unlock(&eng->lock);
    }

    pthread_mutex_lock(&eng->lock);
    eng->playing = false;
    eng->paused = false;
    clear_vring_locked(eng);
    clear_pcm_locked(eng);
    for (int i = 0; i < VRING_CAP; ++i) {
        if (eng->vring[i].frame) av_frame_free(&eng->vring[i].frame);
    }
    ck_video_subtitles_free(&eng->embedded_subs);
    ck_video_subtitles_free(&eng->external_subs);
    memset(&eng->info, 0, sizeof(eng->info));
    eng->info.active_audio_track = -1;
    eng->info.active_subtitle_track = -1;
    pthread_mutex_unlock(&eng->lock);

    pthread_mutex_lock(&eng->render_lock);
    if (eng->presented_frame) av_frame_free(&eng->presented_frame);
    if (eng->sws_main) { sws_freeContext(eng->sws_main); eng->sws_main = NULL; }
    if (eng->sws_icon) { sws_freeContext(eng->sws_icon); eng->sws_icon = NULL; }
    pthread_mutex_unlock(&eng->render_lock);

    if (eng->vdec) avcodec_free_context(&eng->vdec);
    if (eng->drm_device_ctx) av_buffer_unref(&eng->drm_device_ctx);
    if (eng->hw_device_ctx) av_buffer_unref(&eng->hw_device_ctx);
    eng->hw_pix_fmt = AV_PIX_FMT_NONE;
    eng->hw_fallback_attempted = false;
    if (eng->adec) avcodec_free_context(&eng->adec);
    if (eng->sdec) avcodec_free_context(&eng->sdec);
    if (eng->fmt) avformat_close_input(&eng->fmt);
    eng->v_stream_idx = -1;
    eng->a_stream_idx = -1;
    eng->s_stream_idx = -1;
}

void ck_video_engine_destroy(CkVideoEngine *eng)
{
    if (!eng) return;
    ck_video_engine_close(eng);

    if (eng->audio_running) {
        pthread_mutex_lock(&eng->lock);
        eng->quit_threads = true;
        pthread_cond_broadcast(&eng->cv);
        pthread_mutex_unlock(&eng->lock);
        pthread_join(eng->audio_thread, NULL);
        eng->audio_running = false;
    }

    free(eng->pcm_ring);
    pthread_cond_destroy(&eng->cv);
    pthread_mutex_destroy(&eng->render_lock);
    pthread_mutex_destroy(&eng->lock);
    free(eng);
}

static void try_autoload_sidecar_subtitles(CkVideoEngine *eng, const char *video_path)
{
    const char *dot = strrchr(video_path, '.');
    if (!dot) return;
    size_t stem_len = (size_t)(dot - video_path);
    if (stem_len == 0 || stem_len + 8 >= sizeof(eng->info.external_sub_path)) return;

    static const char *const exts[] = { ".srt", ".SRT", ".vtt", ".VTT" };
    char cand[1024];
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); ++i) {
        snprintf(cand, sizeof(cand), "%.*s%s", (int)stem_len, video_path, exts[i]);
        if (access(cand, R_OK) == 0 && ck_video_subtitles_load_file(&eng->external_subs, cand)) {
            eng->info.has_external_subtitles = true;
            snprintf(eng->info.external_sub_path, sizeof(eng->info.external_sub_path), "%s", cand);
            eng->info.active_subtitle_track = 100;
            return;
        }
    }
}

bool ck_video_engine_open(CkVideoEngine *eng, const char *path, bool autoplay,
                          char *err_buf, size_t err_len)
{
    if (!eng || !path || !path[0]) return false;
    ck_video_engine_close(eng);

    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0 || !fmt) {
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Cannot open media file: %s", path);
        return false;
    }
    if (avformat_find_stream_info(fmt, NULL) < 0) {
        avformat_close_input(&fmt);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Cannot read stream headers: %s", path);
        return false;
    }

    eng->fmt = fmt;
    CkVideoMediaInfo *inf = &eng->info;
    memset(inf, 0, sizeof(*inf));
    inf->active_audio_track = -1;
    inf->active_subtitle_track = -1;
    snprintf(inf->filepath, sizeof(inf->filepath), "%s", path);
    snprintf(inf->container_name, sizeof(inf->container_name), "%s",
             fmt->iformat && fmt->iformat->name ? fmt->iformat->name : "unknown");

    const AVDictionaryEntry *title_tag = av_dict_get(fmt->metadata, "title", NULL, 0);
    if (title_tag && title_tag->value && title_tag->value[0]) {
        snprintf(inf->title, sizeof(inf->title), "%s", title_tag->value);
    } else {
        const char *base = strrchr(path, '/');
        snprintf(inf->title, sizeof(inf->title), "%s", base ? (base + 1) : path);
    }

    inf->duration_us = (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0)
                       ? av_rescale_q(fmt->duration, AV_TIME_BASE_Q, (AVRational){ 1, 1000000 })
                       : 0;
    inf->bit_rate = fmt->bit_rate;

    eng->v_stream_idx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (eng->v_stream_idx >= 0) {
        eng->vdec = open_video_decoder(eng, fmt, eng->v_stream_idx);
        if (eng->vdec) {
            AVStream *vst = fmt->streams[eng->v_stream_idx];
            inf->has_video = true;
            inf->width = eng->vdec->width;
            inf->height = eng->vdec->height;
            AVRational sar = av_guess_sample_aspect_ratio(fmt, vst, NULL);
            inf->sar_num = sar.num > 0 ? sar.num : 1;
            inf->sar_den = sar.den > 0 ? sar.den : 1;
            AVRational fr = av_guess_frame_rate(fmt, vst, NULL);
            inf->fps = (fr.num > 0 && fr.den > 0) ? av_q2d(fr) : 30.0;
            snprintf(inf->video_codec, sizeof(inf->video_codec), "%s",
                     avcodec_get_name(eng->vdec->codec_id));
            const char *pf = av_get_pix_fmt_name((enum AVPixelFormat)vst->codecpar->format);
            if (!pf) pf = av_get_pix_fmt_name(eng->vdec->pix_fmt);
            snprintf(inf->pix_fmt_name, sizeof(inf->pix_fmt_name), "%s", pf ? pf : "yuv");
            if (vst->codecpar->color_trc == AVCOL_TRC_SMPTE2084) {
                inf->is_hdr = true;
                snprintf(inf->hdr_summary, sizeof(inf->hdr_summary), "HDR10 (BT.2020 SMPTE ST 2084 PQ)");
            } else if (vst->codecpar->color_trc == AVCOL_TRC_ARIB_STD_B67) {
                inf->is_hdr = true;
                snprintf(inf->hdr_summary, sizeof(inf->hdr_summary), "HDR HLG (BT.2020 ARIB STD-B67)");
            } else if (vst->codecpar->color_primaries == AVCOL_PRI_SMPTE432) {
                snprintf(inf->hdr_summary, sizeof(inf->hdr_summary), "Wide Gamut (Display-P3)");
            } else {
                snprintf(inf->hdr_summary, sizeof(inf->hdr_summary), "SDR (BT.709 / sRGB)");
            }
            if (inf->duration_us <= 0 && vst->duration > 0) {
                inf->duration_us = rescale_pts_to_us(vst->duration, vst->time_base);
            }
        } else {
            eng->v_stream_idx = -1;
        }
    }

    for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
        AVStream *st = fmt->streams[i];
        const AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
        const AVDictionaryEntry *st_title = av_dict_get(st->metadata, "title", NULL, 0);
        const char *lang_s = (lang && lang->value) ? lang->value : "und";
        const char *cname = avcodec_get_name(st->codecpar->codec_id);

        if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO &&
            inf->audio_track_count < CK_VIDEO_MAX_TRACKS) {
            int k = inf->audio_track_count++;
            inf->audio_tracks[k].stream_index = (int)i;
            snprintf(inf->audio_tracks[k].label, sizeof(inf->audio_tracks[k].label),
                     "Track %d [%s] %s%s(%s, %d ch, %d Hz)",
                     k + 1, lang_s,
                     (st_title && st_title->value) ? st_title->value : "",
                     (st_title && st_title->value) ? " " : "",
                     cname, st->codecpar->ch_layout.nb_channels, st->codecpar->sample_rate);
        } else if (st->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE &&
                   inf->subtitle_track_count < CK_VIDEO_MAX_TRACKS) {
            int k = inf->subtitle_track_count++;
            inf->subtitle_tracks[k].stream_index = (int)i;
            snprintf(inf->subtitle_tracks[k].label, sizeof(inf->subtitle_tracks[k].label),
                     "Subtitles %d [%s] %s(%s)",
                     k + 1, lang_s,
                     (st_title && st_title->value) ? st_title->value : "",
                     cname);
        }
    }

    int best_a = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, eng->v_stream_idx, NULL, 0);
    if (best_a >= 0) {
        for (int k = 0; k < inf->audio_track_count; ++k) {
            if (inf->audio_tracks[k].stream_index == best_a) {
                inf->active_audio_track = k;
                break;
            }
        }
        eng->adec = open_stream_decoder(fmt, best_a, 1);
        if (eng->adec) {
            eng->a_stream_idx = best_a;
            inf->has_audio = true;
            inf->audio_sample_rate = eng->adec->sample_rate;
            inf->audio_channels = eng->adec->ch_layout.nb_channels;
            snprintf(inf->audio_codec, sizeof(inf->audio_codec), "%s",
                     avcodec_get_name(eng->adec->codec_id));
        }
    }

    if (inf->subtitle_track_count > 0) {
        inf->active_subtitle_track = 0;
        eng->s_stream_idx = inf->subtitle_tracks[0].stream_index;
        eng->sdec = open_stream_decoder(fmt, eng->s_stream_idx, 1);
    }

    try_autoload_sidecar_subtitles(eng, path);

    if (!inf->has_video && !inf->has_audio) {
        ck_video_engine_close(eng);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "No playable video or audio streams found");
        return false;
    }

    inf->has_media = true;
    eng->clock_media_us = 0;
    eng->clock_logical_us = 0;
    eng->loop_epoch_us = 0;
    eng->ab_start_set = false;
    eng->ab_active = false;
    eng->eof_reached = false;
    eng->seek_serial = 1;
    eng->last_wall_us = wall_monotonic_us();
    eng->playing = autoplay;
    eng->paused = false;
    eng->last_error[0] = '\0';

    if (pthread_create(&eng->demux_thread, NULL, demux_worker_fn, eng) == 0) {
        eng->demux_running = true;
    }
    pthread_cond_broadcast(&eng->cv);
    return true;
}

void ck_video_engine_get_media_info(CkVideoEngine *eng, CkVideoMediaInfo *out_info)
{
    if (!out_info) return;
    memset(out_info, 0, sizeof(*out_info));
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    *out_info = eng->info;
    pthread_mutex_unlock(&eng->lock);
}

static void fill_live_state_locked(CkVideoEngine *eng, CkVideoLiveState *st)
{
    memset(st, 0, sizeof(*st));
    st->has_media = eng->info.has_media;
    st->playing = eng->playing;
    st->paused = eng->paused;
    st->loop = eng->loop;
    st->muted = eng->muted;
    st->volume_percent = eng->volume_percent;
    st->speed = eng->speed;
    st->position_us = eng->clock_media_us;
    st->duration_us = eng->info.duration_us;
    st->ab_start_set = eng->ab_start_set;
    st->ab_active = eng->ab_active;
    st->ab_start_us = eng->ab_start_us;
    st->ab_end_us = eng->ab_end_us;
    snprintf(st->last_error, sizeof(st->last_error), "%s", eng->last_error);

    const char *sub = NULL;
    if (eng->info.active_subtitle_track == 100 && eng->info.has_external_subtitles) {
        sub = ck_video_subtitles_lookup(&eng->external_subs, eng->clock_media_us);
    } else if (eng->info.active_subtitle_track >= 0) {
        sub = ck_video_subtitles_lookup(&eng->embedded_subs, eng->clock_media_us);
    }
    if (sub) {
        snprintf(st->subtitle_text, sizeof(st->subtitle_text), "%s", sub);
    }
}

uint64_t ck_video_engine_tick(CkVideoEngine *eng, CkVideoLiveState *out_state)
{
    if (!eng) return 0;

    AVFrame *promote = NULL;

    pthread_mutex_lock(&eng->lock);
    uint64_t now_us = wall_monotonic_us();
    uint64_t dt_wall = (now_us >= eng->last_wall_us) ? (now_us - eng->last_wall_us) : 0;
    if (dt_wall > 120000ULL) dt_wall = 120000ULL;
    eng->last_wall_us = now_us;

    if (eng->info.has_media && eng->playing && !eng->paused && !eng->seek_requested) {
        int64_t dt_media = (int64_t)llround((double)dt_wall * eng->speed);
        eng->clock_logical_us += dt_media;
        if (eng->info.duration_us > 0 && eng->loop) {
            eng->clock_media_us = eng->clock_logical_us % eng->info.duration_us;
        } else {
            eng->clock_media_us += dt_media;
            if (eng->info.duration_us > 0 && eng->clock_media_us > eng->info.duration_us) {
                eng->clock_media_us = eng->info.duration_us;
            }
        }

        /* Pop all video frames whose logical PTS has arrived */
        while (eng->vring_count > 0) {
            DecodedVideoSlot *slot = &eng->vring[eng->vring_r];
            if (!slot->valid || slot->serial != eng->seek_serial) {
                if (slot->frame) av_frame_unref(slot->frame);
                slot->valid = false;
                eng->vring_r = (eng->vring_r + 1) % VRING_CAP;
                eng->vring_count--;
                pthread_cond_broadcast(&eng->cv);
                continue;
            }

            if (slot->logical_us <= eng->clock_logical_us + 4000LL) {
                if (!promote) promote = av_frame_alloc();
                if (promote) {
                    av_frame_unref(promote);
                    av_frame_move_ref(promote, slot->frame);
                }
                eng->clock_media_us = slot->media_us;
                slot->valid = false;
                eng->vring_r = (eng->vring_r + 1) % VRING_CAP;
                eng->vring_count--;
                pthread_cond_broadcast(&eng->cv);
            } else {
                break;
            }
        }

        if (eng->eof_reached && eng->vring_count == 0 && eng->pcm_count == 0 && !eng->loop) {
            eng->playing = false;
            eng->paused = false;
        }
    } else if (eng->step_one_frame && eng->vring_count > 0) {
        DecodedVideoSlot *slot = &eng->vring[eng->vring_r];
        if (slot->valid && slot->frame) {
            promote = av_frame_alloc();
            if (promote) av_frame_move_ref(promote, slot->frame);
            eng->clock_media_us = slot->media_us;
            eng->clock_logical_us = slot->logical_us;
        }
        slot->valid = false;
        eng->vring_r = (eng->vring_r + 1) % VRING_CAP;
        eng->vring_count--;
        eng->step_one_frame = false;
        pthread_cond_broadcast(&eng->cv);
    }

    if (out_state) {
        fill_live_state_locked(eng, out_state);
    }
    pthread_mutex_unlock(&eng->lock);

    pthread_mutex_lock(&eng->render_lock);
    if (promote) {
        if (!eng->presented_frame) eng->presented_frame = av_frame_alloc();
        if (eng->presented_frame) {
            av_frame_unref(eng->presented_frame);
            av_frame_move_ref(eng->presented_frame, promote);
            eng->frame_seq++;
        }
        av_frame_free(&promote);
    }
    uint64_t seq = eng->frame_seq;
    pthread_mutex_unlock(&eng->render_lock);

    if (out_state) out_state->frame_seq = seq;
    return seq;
}

void ck_video_engine_get_state(CkVideoEngine *eng, CkVideoLiveState *out_state)
{
    if (!out_state) return;
    memset(out_state, 0, sizeof(*out_state));
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    fill_live_state_locked(eng, out_state);
    pthread_mutex_unlock(&eng->lock);
    pthread_mutex_lock(&eng->render_lock);
    out_state->frame_seq = eng->frame_seq;
    pthread_mutex_unlock(&eng->render_lock);
}

bool ck_video_engine_play(CkVideoEngine *eng)
{
    if (!eng) return false;
    pthread_mutex_lock(&eng->lock);
    if (!eng->info.has_media) {
        pthread_mutex_unlock(&eng->lock);
        return false;
    }
    if (!eng->playing && eng->eof_reached) {
        eng->seek_target_us = 0;
        eng->seek_requested = true;
        eng->seek_serial++;
        eng->eof_reached = false;
    }
    eng->playing = true;
    eng->paused = false;
    eng->last_wall_us = wall_monotonic_us();
    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);
    return true;
}

void ck_video_engine_pause(CkVideoEngine *eng, bool pause_on)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (eng->playing) {
        eng->paused = pause_on;
        eng->last_wall_us = wall_monotonic_us();
        pthread_cond_broadcast(&eng->cv);
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_toggle_pause(CkVideoEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (!eng->info.has_media) {
        pthread_mutex_unlock(&eng->lock);
        return;
    }
    if (!eng->playing) {
        if (eng->eof_reached) {
            eng->seek_target_us = 0;
            eng->seek_requested = true;
            eng->seek_serial++;
            eng->eof_reached = false;
        }
        eng->playing = true;
        eng->paused = false;
    } else {
        eng->paused = !eng->paused;
    }
    eng->last_wall_us = wall_monotonic_us();
    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_stop(CkVideoEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (eng->info.has_media) {
        eng->playing = false;
        eng->paused = false;
        eng->seek_target_us = 0;
        eng->seek_requested = true;
        eng->seek_serial++;
        eng->clock_media_us = 0;
        eng->clock_logical_us = 0;
        pthread_cond_broadcast(&eng->cv);
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_seek_us(CkVideoEngine *eng, int64_t target_us)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (eng->info.has_media) {
        if (target_us < 0) target_us = 0;
        if (eng->info.duration_us > 0 && target_us > eng->info.duration_us) {
            target_us = eng->info.duration_us;
        }
        eng->seek_target_us = target_us;
        eng->seek_requested = true;
        eng->seek_serial++;
        eng->clock_media_us = target_us;
        eng->clock_logical_us = target_us;
        eng->last_wall_us = wall_monotonic_us();
        pthread_cond_broadcast(&eng->cv);
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_step_frame(CkVideoEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (eng->info.has_media) {
        if (!eng->playing) {
            eng->playing = true;
        }
        eng->paused = true;
        eng->step_one_frame = true;
        clear_pcm_locked(eng);
        pthread_cond_broadcast(&eng->cv);
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_set_loop(CkVideoEngine *eng, bool loop_on)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->loop = loop_on;
    pthread_cond_broadcast(&eng->cv);
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_set_speed(CkVideoEngine *eng, double speed)
{
    if (!eng) return;
    if (speed < 0.25) speed = 0.25;
    if (speed > 2.0) speed = 2.0;
    pthread_mutex_lock(&eng->lock);
    eng->speed = speed;
    eng->last_wall_us = wall_monotonic_us();
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_set_volume(CkVideoEngine *eng, int volume_pct)
{
    if (!eng) return;
    if (volume_pct < 0) volume_pct = 0;
    if (volume_pct > 150) volume_pct = 150;
    pthread_mutex_lock(&eng->lock);
    eng->volume_percent = volume_pct;
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_set_muted(CkVideoEngine *eng, bool muted)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->muted = muted;
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_set_ab_point(CkVideoEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (!eng->ab_start_set) {
        eng->ab_start_us = eng->clock_media_us;
        eng->ab_start_set = true;
        eng->ab_active = false;
    } else if (!eng->ab_active) {
        if (eng->clock_media_us > eng->ab_start_us + 200000LL) {
            eng->ab_end_us = eng->clock_media_us;
            eng->ab_active = true;
        } else {
            eng->ab_start_set = false;
        }
    } else {
        eng->ab_start_set = false;
        eng->ab_active = false;
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_clear_ab(CkVideoEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->ab_start_set = false;
    eng->ab_active = false;
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_select_audio_track(CkVideoEngine *eng, int track_idx)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (track_idx >= -1 && track_idx < eng->info.audio_track_count) {
        eng->info.active_audio_track = track_idx;
        eng->reopen_tracks_requested = true;
        pthread_cond_broadcast(&eng->cv);
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_video_engine_select_subtitle_track(CkVideoEngine *eng, int track_idx)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->info.active_subtitle_track = track_idx;
    if (track_idx >= 0 && track_idx < eng->info.subtitle_track_count) {
        eng->reopen_tracks_requested = true;
        pthread_cond_broadcast(&eng->cv);
    }
    pthread_mutex_unlock(&eng->lock);
}

bool ck_video_engine_load_external_subtitles(CkVideoEngine *eng, const char *sub_path)
{
    if (!eng || !sub_path || !sub_path[0]) return false;
    CkSubtitleTrack parsed;
    ck_video_subtitles_init(&parsed);
    if (!ck_video_subtitles_load_file(&parsed, sub_path)) {
        return false;
    }
    pthread_mutex_lock(&eng->lock);
    ck_video_subtitles_free(&eng->external_subs);
    eng->external_subs = parsed;
    eng->info.has_external_subtitles = true;
    snprintf(eng->info.external_sub_path, sizeof(eng->info.external_sub_path), "%s", sub_path);
    eng->info.active_subtitle_track = 100;
    pthread_mutex_unlock(&eng->lock);
    return true;
}

/* ---------- Frame Scaling (Main Viewport + 100% Edge-to-Edge Center-Crop Icon) ---------- */

static bool can_direct_planar_crop(enum AVPixelFormat fmt)
{
    return (fmt == AV_PIX_FMT_YUV420P  || fmt == AV_PIX_FMT_YUVJ420P ||
            fmt == AV_PIX_FMT_YUV422P  || fmt == AV_PIX_FMT_YUVJ422P ||
            fmt == AV_PIX_FMT_YUV444P  || fmt == AV_PIX_FMT_YUVJ444P);
}

static const AVFrame *prepare_cpu_readable_frame(const AVFrame *src, AVFrame **out_temp)
{
    *out_temp = NULL;
    if (!src) return NULL;
    if (src->format == AV_PIX_FMT_DRM_PRIME || src->format == AV_PIX_FMT_VAAPI) {
        AVFrame *sw = av_frame_alloc();
        if (!sw) return NULL;
        if (av_hwframe_transfer_data(sw, src, 0) < 0) {
            av_frame_free(&sw);
            return NULL;
        }
        sw->width = src->width;
        sw->height = src->height;
        *out_temp = sw;
        return sw;
    }
    return src;
}

bool ck_video_engine_render_bgra(CkVideoEngine *eng,
                                 uint8_t *dst_bgra, int dst_stride,
                                 int dst_w, int dst_h,
                                 bool center_crop_fill)
{
    if (!eng || !dst_bgra || dst_w <= 0 || dst_h <= 0) return false;

    int sar_n = 1, sar_d = 1;
    pthread_mutex_lock(&eng->lock);
    sar_n = eng->info.sar_num > 0 ? eng->info.sar_num : 1;
    sar_d = eng->info.sar_den > 0 ? eng->info.sar_den : 1;
    pthread_mutex_unlock(&eng->lock);

    pthread_mutex_lock(&eng->render_lock);
    AVFrame *raw_fr = eng->presented_frame;
    if (!raw_fr || raw_fr->width <= 0 || raw_fr->height <= 0) {
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }

    AVFrame *sw_tmp = NULL;
    const AVFrame *fr = prepare_cpu_readable_frame(raw_fr, &sw_tmp);
    if (!fr) {
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }

    enum AVPixelFormat pix_fmt = (enum AVPixelFormat)fr->format;
    /* Normalize deprecated JPEG full-range enums for swscale clean operation */
    if (pix_fmt == AV_PIX_FMT_YUVJ420P) pix_fmt = AV_PIX_FMT_YUV420P;
    else if (pix_fmt == AV_PIX_FMT_YUVJ422P) pix_fmt = AV_PIX_FMT_YUV422P;
    else if (pix_fmt == AV_PIX_FMT_YUVJ444P) pix_fmt = AV_PIX_FMT_YUV444P;

    if (!center_crop_fill) {
        if (!eng->sws_main ||
            eng->sws_main_sw != fr->width || eng->sws_main_sh != fr->height ||
            eng->sws_main_fmt != (int)pix_fmt ||
            eng->sws_main_dw != dst_w || eng->sws_main_dh != dst_h) {
            if (eng->sws_main) sws_freeContext(eng->sws_main);
            eng->sws_main = sws_getContext(fr->width, fr->height, pix_fmt,
                                           dst_w, dst_h, AV_PIX_FMT_BGRA,
                                           SWS_FAST_BILINEAR, NULL, NULL, NULL);
            eng->sws_main_sw = fr->width;
            eng->sws_main_sh = fr->height;
            eng->sws_main_fmt = (int)pix_fmt;
            eng->sws_main_dw = dst_w;
            eng->sws_main_dh = dst_h;
        }
        if (!eng->sws_main) {
            if (sw_tmp) av_frame_free(&sw_tmp);
            pthread_mutex_unlock(&eng->render_lock);
            return false;
        }
        uint8_t *out_planes[4] = { dst_bgra, NULL, NULL, NULL };
        int out_strides[4] = { dst_stride, 0, 0, 0 };
        sws_scale(eng->sws_main, (const uint8_t *const *)fr->data, fr->linesize,
                  0, fr->height, out_planes, out_strides);
        if (sw_tmp) av_frame_free(&sw_tmp);
        pthread_mutex_unlock(&eng->render_lock);
        return true;
    }

    /* 100% Edge-to-Edge Center-Cropped Icon Scaling */
    CkVideoRect crop;
    ck_video_compute_aspect_fill_crop(fr->width, fr->height, sar_n, sar_d, dst_w, dst_h, &crop);

    if (can_direct_planar_crop((enum AVPixelFormat)fr->format)) {
        const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(pix_fmt);
        int sh_w = desc ? desc->log2_chroma_w : 1;
        int sh_h = desc ? desc->log2_chroma_h : 1;

        const uint8_t *cropped_data[4] = {
            fr->data[0] + crop.y * fr->linesize[0] + crop.x,
            fr->data[1] + (crop.y >> sh_h) * fr->linesize[1] + (crop.x >> sh_w),
            fr->data[2] + (crop.y >> sh_h) * fr->linesize[2] + (crop.x >> sh_w),
            NULL
        };

        if (!eng->sws_icon ||
            eng->sws_icon_sw != crop.w || eng->sws_icon_sh != crop.h ||
            eng->sws_icon_fmt != (int)pix_fmt ||
            eng->sws_icon_dw != dst_w || eng->sws_icon_dh != dst_h) {
            if (eng->sws_icon) sws_freeContext(eng->sws_icon);
            eng->sws_icon = sws_getContext(crop.w, crop.h, pix_fmt,
                                           dst_w, dst_h, AV_PIX_FMT_BGRA,
                                           SWS_BILINEAR, NULL, NULL, NULL);
            eng->sws_icon_sw = crop.w;
            eng->sws_icon_sh = crop.h;
            eng->sws_icon_fmt = (int)pix_fmt;
            eng->sws_icon_dw = dst_w;
            eng->sws_icon_dh = dst_h;
        }
        if (!eng->sws_icon) {
            if (sw_tmp) av_frame_free(&sw_tmp);
            pthread_mutex_unlock(&eng->render_lock);
            return false;
        }
        uint8_t *out_planes[4] = { dst_bgra, NULL, NULL, NULL };
        int out_strides[4] = { dst_stride, 0, 0, 0 };
        sws_scale(eng->sws_icon, cropped_data, fr->linesize,
                  0, crop.h, out_planes, out_strides);
        if (sw_tmp) av_frame_free(&sw_tmp);
        pthread_mutex_unlock(&eng->render_lock);
        return true;
    }

    /* Universal fallback for 10-bit / PAL8 / packed formats: scale proportional small image & crop */
    double scale = fmax((double)dst_w / (double)crop.w, (double)dst_h / (double)crop.h);
    int tmp_w = (int)ceil((double)fr->width * scale);
    int tmp_h = (int)ceil((double)fr->height * scale);
    if (tmp_w < dst_w) tmp_w = dst_w;
    if (tmp_h < dst_h) tmp_h = dst_h;

    uint8_t *tmp_bgra = malloc((size_t)tmp_w * (size_t)tmp_h * 4u);
    if (!tmp_bgra) {
        if (sw_tmp) av_frame_free(&sw_tmp);
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }
    struct SwsContext *tmp_sws = sws_getContext(fr->width, fr->height, pix_fmt,
                                                tmp_w, tmp_h, AV_PIX_FMT_BGRA,
                                                SWS_BILINEAR, NULL, NULL, NULL);
    if (tmp_sws) {
        uint8_t *tp[4] = { tmp_bgra, NULL, NULL, NULL };
        int ts[4] = { tmp_w * 4, 0, 0, 0 };
        sws_scale(tmp_sws, (const uint8_t *const *)fr->data, fr->linesize, 0, fr->height, tp, ts);
        sws_freeContext(tmp_sws);
        int ox = (tmp_w - dst_w) / 2;
        int oy = (tmp_h - dst_h) / 2;
        for (int y = 0; y < dst_h; ++y) {
            memcpy(dst_bgra + y * dst_stride,
                   tmp_bgra + ((oy + y) * tmp_w + ox) * 4,
                   (size_t)dst_w * 4u);
        }
    }
    free(tmp_bgra);
    if (sw_tmp) av_frame_free(&sw_tmp);
    pthread_mutex_unlock(&eng->render_lock);
    return true;
}

bool ck_video_engine_capture_rgba(CkVideoEngine *eng,
                                  uint8_t **out_rgba, int *out_w, int *out_h)
{
    if (!eng || !out_rgba || !out_w || !out_h) return false;
    *out_rgba = NULL;

    int disp_w = 0, disp_h = 0;
    pthread_mutex_lock(&eng->lock);
    ck_video_compute_display_size(eng->info.width, eng->info.height,
                                  eng->info.sar_num, eng->info.sar_den,
                                  CK_VIDEO_ASPECT_AUTO, &disp_w, &disp_h);
    pthread_mutex_unlock(&eng->lock);

    pthread_mutex_lock(&eng->render_lock);
    AVFrame *raw_fr = eng->presented_frame;
    if (!raw_fr || raw_fr->width <= 0 || raw_fr->height <= 0) {
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }

    AVFrame *sw_tmp = NULL;
    const AVFrame *fr = prepare_cpu_readable_frame(raw_fr, &sw_tmp);
    if (!fr) {
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }

    enum AVPixelFormat pix_fmt = (enum AVPixelFormat)fr->format;
    if (pix_fmt == AV_PIX_FMT_YUVJ420P) pix_fmt = AV_PIX_FMT_YUV420P;
    else if (pix_fmt == AV_PIX_FMT_YUVJ422P) pix_fmt = AV_PIX_FMT_YUV422P;
    else if (pix_fmt == AV_PIX_FMT_YUVJ444P) pix_fmt = AV_PIX_FMT_YUV444P;

    uint8_t *buf = malloc((size_t)disp_w * (size_t)disp_h * 4u);
    if (!buf) {
        if (sw_tmp) av_frame_free(&sw_tmp);
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }

    struct SwsContext *sws = sws_getContext(fr->width, fr->height, pix_fmt,
                                            disp_w, disp_h, AV_PIX_FMT_RGBA,
                                            SWS_BICUBIC, NULL, NULL, NULL);
    if (!sws) {
        free(buf);
        if (sw_tmp) av_frame_free(&sw_tmp);
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }

    uint8_t *planes[4] = { buf, NULL, NULL, NULL };
    int strides[4] = { disp_w * 4, 0, 0, 0 };
    sws_scale(sws, (const uint8_t *const *)fr->data, fr->linesize, 0, fr->height, planes, strides);
    sws_freeContext(sws);
    if (sw_tmp) av_frame_free(&sw_tmp);
    pthread_mutex_unlock(&eng->render_lock);

    *out_rgba = buf;
    *out_w = disp_w;
    *out_h = disp_h;
    return true;
}

/* ---------- Zero-Copy DRM_PRIME -> DMA-BUF & HDR10 Colorimetry ---------- */

static int32_t chroma_q_to_1e6(AVRational q)
{
    if (q.den <= 0) return 0;
    double v = av_q2d(q) * 1000000.0;
    if (!isfinite(v)) return 0;
    if (v < 0.0) v = 0.0;
    if (v > 1000000.0) v = 1000000.0;
    return (int32_t)llround(v);
}

void ck_video_extract_hdr_metadata_from_avframe(const struct AVFrame *fr_in,
                                                CkVideoHdrMetadata *out_hdr)
{
    if (!out_hdr) return;
    memset(out_hdr, 0, sizeof(*out_hdr));
    if (!fr_in) return;

    const AVFrame *fr = (const AVFrame *)fr_in;
    switch (fr->color_trc) {
        case AVCOL_TRC_SMPTE2084:
            out_hdr->transfer_function = CK_VIDEO_COLOR_TF_ST2084_PQ;
            out_hdr->is_hdr = true;
            break;
        case AVCOL_TRC_ARIB_STD_B67:
            out_hdr->transfer_function = CK_VIDEO_COLOR_TF_HLG;
            out_hdr->is_hdr = true;
            break;
        case AVCOL_TRC_BT709:
        case AVCOL_TRC_BT2020_10:
        case AVCOL_TRC_BT2020_12:
            out_hdr->transfer_function = CK_VIDEO_COLOR_TF_BT1886;
            break;
        case AVCOL_TRC_IEC61966_2_1:
            out_hdr->transfer_function = CK_VIDEO_COLOR_TF_SRGB;
            break;
        default:
            out_hdr->transfer_function = CK_VIDEO_COLOR_TF_DEFAULT;
            break;
    }

    switch (fr->color_primaries) {
        case AVCOL_PRI_BT2020:
            out_hdr->primaries = CK_VIDEO_COLOR_PRI_BT2020;
            break;
        case AVCOL_PRI_SMPTE432:
        case AVCOL_PRI_SMPTE431:
            out_hdr->primaries = CK_VIDEO_COLOR_PRI_DISPLAY_P3;
            break;
        case AVCOL_PRI_BT709:
            out_hdr->primaries = CK_VIDEO_COLOR_PRI_SRGB;
            break;
        default:
            out_hdr->primaries = out_hdr->is_hdr ? CK_VIDEO_COLOR_PRI_BT2020
                                                 : CK_VIDEO_COLOR_PRI_DEFAULT;
            break;
    }

    const AVFrameSideData *sd_mdm = av_frame_get_side_data(
        fr, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
    if (sd_mdm && sd_mdm->data &&
        sd_mdm->size >= sizeof(AVMasteringDisplayMetadata)) {
        const AVMasteringDisplayMetadata *mdm =
            (const AVMasteringDisplayMetadata *)sd_mdm->data;
        if (mdm->has_primaries) {
            out_hdr->has_mastering_display_primaries = true;
            out_hdr->display_primaries_rx = chroma_q_to_1e6(mdm->display_primaries[0][0]);
            out_hdr->display_primaries_ry = chroma_q_to_1e6(mdm->display_primaries[0][1]);
            out_hdr->display_primaries_gx = chroma_q_to_1e6(mdm->display_primaries[1][0]);
            out_hdr->display_primaries_gy = chroma_q_to_1e6(mdm->display_primaries[1][1]);
            out_hdr->display_primaries_bx = chroma_q_to_1e6(mdm->display_primaries[2][0]);
            out_hdr->display_primaries_by = chroma_q_to_1e6(mdm->display_primaries[2][1]);
            out_hdr->white_point_x = chroma_q_to_1e6(mdm->white_point[0]);
            out_hdr->white_point_y = chroma_q_to_1e6(mdm->white_point[1]);
        }
        if (mdm->has_luminance && mdm->max_luminance.den > 0) {
            double min_l = mdm->min_luminance.den > 0 ? av_q2d(mdm->min_luminance) : 0.0;
            double max_l = av_q2d(mdm->max_luminance);
            if (isfinite(max_l) && max_l >= 1.0) {
                out_hdr->has_mastering_luminance = true;
                if (!isfinite(min_l) || min_l < 0.0) min_l = 0.0;
                out_hdr->min_luminance_10000 = (uint32_t)llround(min_l * 10000.0);
                out_hdr->max_luminance = (uint32_t)llround(max_l);
            }
        }
    }

    const AVFrameSideData *sd_cll = av_frame_get_side_data(
        fr, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
    if (sd_cll && sd_cll->data &&
        sd_cll->size >= sizeof(AVContentLightMetadata)) {
        const AVContentLightMetadata *cll =
            (const AVContentLightMetadata *)sd_cll->data;
        out_hdr->max_cll = cll->MaxCLL;
        out_hdr->max_fall = cll->MaxFALL;
    }
}

void ck_video_dmabuf_frame_release(CkVideoDmabufFrame *dmabuf)
{
    if (!dmabuf) return;
    for (int i = 0; i < CK_VIDEO_MAX_DMABUF_PLANES; ++i) {
        if (dmabuf->planes[i].fd >= 0) {
            close(dmabuf->planes[i].fd);
            dmabuf->planes[i].fd = -1;
        }
    }
    dmabuf->plane_count = 0;
}

bool ck_video_map_drm_descriptor(const struct AVDRMFrameDescriptor *desc_in,
                                 int width, int height,
                                 CkVideoDmabufFrame *out_dmabuf)
{
    if (!out_dmabuf) return false;
    memset(out_dmabuf, 0, sizeof(*out_dmabuf));
    for (int i = 0; i < CK_VIDEO_MAX_DMABUF_PLANES; ++i) {
        out_dmabuf->planes[i].fd = -1;
    }

#ifdef CK_HAVE_FFMPEG_DRM
    if (!desc_in || width <= 0 || height <= 0) return false;
    const AVDRMFrameDescriptor *desc = (const AVDRMFrameDescriptor *)desc_in;
    if (desc->nb_objects < 1 || desc->nb_objects > AV_DRM_MAX_PLANES ||
        desc->nb_layers < 1) {
        return false;
    }

    uint32_t drm_format = 0;
    AVDRMPlaneDescriptor flat_planes[CK_VIDEO_MAX_DMABUF_PLANES];
    int nb_planes = 0;

    if (desc->nb_layers == 1) {
        const AVDRMLayerDescriptor *lay = &desc->layers[0];
        if (lay->nb_planes < 1 || lay->nb_planes > CK_VIDEO_MAX_DMABUF_PLANES) {
            return false;
        }
        drm_format = lay->format;
        nb_planes = lay->nb_planes;
        for (int p = 0; p < nb_planes; ++p) {
            flat_planes[p] = lay->planes[p];
        }
    } else if (desc->nb_layers == 2 &&
               desc->layers[0].nb_planes == 1 &&
               desc->layers[1].nb_planes == 1) {
        /* Coalesce 2-layer VA-API DRM_PRIME exports into unified semi-planar Wayland FourCC */
        uint32_t f0 = desc->layers[0].format;
        uint32_t f1 = desc->layers[1].format;
        if (f0 == CK_DRM_FMT_R8 && (f1 == CK_DRM_FMT_GR88 || f1 == CK_DRM_FMT_RG88)) {
            drm_format = CK_DRM_FMT_NV12;
        } else if (f0 == CK_DRM_FMT_R16 && (f1 == CK_DRM_FMT_GR1616 || f1 == CK_DRM_FMT_RG1616)) {
            drm_format = CK_DRM_FMT_P010;
        } else {
            return false;
        }
        nb_planes = 2;
        flat_planes[0] = desc->layers[0].planes[0];
        flat_planes[1] = desc->layers[1].planes[0];
    } else if (desc->nb_layers == 3 &&
               desc->layers[0].nb_planes == 1 &&
               desc->layers[1].nb_planes == 1 &&
               desc->layers[2].nb_planes == 1 &&
               desc->layers[0].format == CK_DRM_FMT_R8 &&
               desc->layers[1].format == CK_DRM_FMT_R8 &&
               desc->layers[2].format == CK_DRM_FMT_R8) {
        drm_format = CK_FOURCC('Y', 'U', '1', '2');
        nb_planes = 3;
        flat_planes[0] = desc->layers[0].planes[0];
        flat_planes[1] = desc->layers[1].planes[0];
        flat_planes[2] = desc->layers[2].planes[0];
    } else {
        return false;
    }

    out_dmabuf->width = width;
    out_dmabuf->height = height;
    out_dmabuf->drm_format = drm_format;
    out_dmabuf->plane_count = nb_planes;

    for (int p = 0; p < nb_planes; ++p) {
        int obj_idx = flat_planes[p].object_index;
        if (obj_idx < 0 || obj_idx >= desc->nb_objects) {
            ck_video_dmabuf_frame_release(out_dmabuf);
            return false;
        }
        int src_fd = desc->objects[obj_idx].fd;
        if (src_fd < 0 || flat_planes[p].pitch <= 0 || flat_planes[p].offset < 0) {
            ck_video_dmabuf_frame_release(out_dmabuf);
            return false;
        }
        int dup_fd = fcntl(src_fd, F_DUPFD_CLOEXEC, 0);
        if (dup_fd < 0) {
            ck_video_dmabuf_frame_release(out_dmabuf);
            return false;
        }
        out_dmabuf->planes[p].fd = dup_fd;
        out_dmabuf->planes[p].offset = (uint32_t)flat_planes[p].offset;
        out_dmabuf->planes[p].stride = (uint32_t)flat_planes[p].pitch;
        out_dmabuf->planes[p].modifier = desc->objects[obj_idx].format_modifier;
    }
    return true;
#else
    (void)desc_in;
    (void)width;
    (void)height;
    return false;
#endif
}

bool ck_video_engine_get_hdr_metadata(CkVideoEngine *eng,
                                      CkVideoHdrMetadata *out_hdr)
{
    if (!out_hdr) return false;
    memset(out_hdr, 0, sizeof(*out_hdr));
    if (!eng) return false;

    pthread_mutex_lock(&eng->render_lock);
    const AVFrame *fr = eng->presented_frame;
    if (!fr) {
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }
    ck_video_extract_hdr_metadata_from_avframe(fr, out_hdr);
    pthread_mutex_unlock(&eng->render_lock);
    return true;
}

bool ck_video_engine_export_dmabuf(CkVideoEngine *eng,
                                   CkVideoDmabufFrame *out_dmabuf)
{
    if (!out_dmabuf) return false;
    memset(out_dmabuf, 0, sizeof(*out_dmabuf));
    for (int i = 0; i < CK_VIDEO_MAX_DMABUF_PLANES; ++i) {
        out_dmabuf->planes[i].fd = -1;
    }
    if (!eng) return false;

#ifdef CK_HAVE_FFMPEG_DRM
    pthread_mutex_lock(&eng->render_lock);
    const AVFrame *fr = eng->presented_frame;
    if (!fr || fr->format != AV_PIX_FMT_DRM_PRIME || !fr->data[0] ||
        fr->width <= 0 || fr->height <= 0) {
        pthread_mutex_unlock(&eng->render_lock);
        return false;
    }
    const AVDRMFrameDescriptor *desc = (const AVDRMFrameDescriptor *)fr->data[0];
    bool ok = ck_video_map_drm_descriptor(desc, fr->width, fr->height, out_dmabuf);
    if (ok) {
        ck_video_extract_hdr_metadata_from_avframe(fr, &out_dmabuf->hdr);
        out_dmabuf->frame_seq = eng->frame_seq;
    }
    pthread_mutex_unlock(&eng->render_lock);
    return ok;
#else
    return false;
#endif
}
