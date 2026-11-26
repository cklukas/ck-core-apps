#define _GNU_SOURCE
#include "ck-grab-record.h"

#include <X11/Xutil.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef CK_HAVE_AVCODEC
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
#endif

#ifdef CK_HAVE_PIPEWIRE
#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#endif

static volatile sig_atomic_t g_rec_stop = 0;

static void rec_sig_handler(int sig)
{
    (void)sig;
    g_rec_stop = 1;
}

int ck_grab_record_is_supported(void)
{
#ifdef CK_HAVE_AVCODEC
    return 1;
#else
    return 0;
#endif
}

int ck_grab_record_has_pipewire(void)
{
#ifdef CK_HAVE_PIPEWIRE
    return 1;
#else
    return 0;
#endif
}

void ck_grab_record_pid_path(char *buf, size_t buf_sz)
{
    if (!buf || buf_sz == 0) return;
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && rt[0]) {
        snprintf(buf, buf_sz, "%s/ck-grab.rec.pid", rt);
        return;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        char cdir[PATH_MAX];
        snprintf(cdir, sizeof(cdir), "%s/.cache", home);
        mkdir(cdir, 0700);
        snprintf(buf, buf_sz, "%s/ck-grab.rec.pid", cdir);
        return;
    }
    snprintf(buf, buf_sz, "ck-grab.rec.pid");
}

int ck_grab_stop_active_recording(void)
{
    char pid_path[PATH_MAX];
    ck_grab_record_pid_path(pid_path, sizeof(pid_path));
    FILE *f = fopen(pid_path, "r");
    if (!f) return 0;
    long pid_val = 0;
    if (fscanf(f, "%ld", &pid_val) != 1 || pid_val <= 1) {
        fclose(f);
        unlink(pid_path);
        return 0;
    }
    fclose(f);

    pid_t pid = (pid_t)pid_val;
    if (kill(pid, SIGINT) != 0) {
        if (errno == ESRCH) unlink(pid_path);
        return 0;
    }

    for (int i = 0; i < 100; ++i) {
        if (kill(pid, 0) != 0 && errno == ESRCH) {
            unlink(pid_path);
            return 1;
        }
        usleep(50000);
    }
    return 1;
}

static int mask_shift(unsigned long mask)
{
    int shift = 0;
    if (!mask) return 0;
    while ((mask & 1UL) == 0UL) {
        mask >>= 1;
        shift++;
    }
    return shift;
}

static uint8_t extract_chan8(unsigned long px, unsigned long mask, int shift)
{
    if (!mask) return 0;
    unsigned long v = (px & mask) >> shift;
    unsigned long m = mask >> shift;
    if (m == 0xffUL) return (uint8_t)v;
    if (m == 0) return 0;
    return (uint8_t)((v * 255UL + m / 2UL) / m);
}

int ck_grab_ximage_to_bgra(const XImage *img,
                           int rx,
                           int ry,
                           int rw,
                           int rh,
                           uint8_t *dst_bgra,
                           int dst_stride)
{
    if (!img || !img->data || !dst_bgra || rw <= 0 || rh <= 0) return 0;
    if (rx < 0) rx = 0;
    if (ry < 0) ry = 0;
    if (rx >= img->width || ry >= img->height) return 0;
    if (rx + rw > img->width) rw = img->width - rx;
    if (ry + rh > img->height) rh = img->height - ry;
    if (rw <= 0 || rh <= 0 || dst_stride < rw * 4) return 0;

    unsigned long rm = img->red_mask ? img->red_mask : 0x00ff0000UL;
    unsigned long gm = img->green_mask ? img->green_mask : 0x0000ff00UL;
    unsigned long bm = img->blue_mask ? img->blue_mask : 0x000000ffUL;
    int rs = mask_shift(rm);
    int gs = mask_shift(gm);
    int bs = mask_shift(bm);

    int fast_32_bgrx = (img->bits_per_pixel == 32 &&
                        img->byte_order == LSBFirst &&
                        rm == 0x00ff0000UL &&
                        gm == 0x0000ff00UL &&
                        bm == 0x000000ffUL);

    for (int y = 0; y < rh; ++y) {
        uint8_t *dst_row = dst_bgra + (size_t)y * (size_t)dst_stride;
        if (fast_32_bgrx) {
            const uint32_t *src_row =
                (const uint32_t *)(img->data + (size_t)(ry + y) * (size_t)img->bytes_per_line) + rx;
            for (int x = 0; x < rw; ++x) {
                uint32_t p = src_row[x];
                dst_row[x * 4 + 0] = (uint8_t)(p & 0xffu);
                dst_row[x * 4 + 1] = (uint8_t)((p >> 8) & 0xffu);
                dst_row[x * 4 + 2] = (uint8_t)((p >> 16) & 0xffu);
                dst_row[x * 4 + 3] = 0xffu;
            }
        } else {
            for (int x = 0; x < rw; ++x) {
                unsigned long p = XGetPixel((XImage *)img, rx + x, ry + y);
                dst_row[x * 4 + 0] = extract_chan8(p, bm, bs);
                dst_row[x * 4 + 1] = extract_chan8(p, gm, gs);
                dst_row[x * 4 + 2] = extract_chan8(p, rm, rs);
                dst_row[x * 4 + 3] = 0xffu;
            }
        }
    }
    return 1;
}

#ifdef CK_HAVE_AVCODEC

struct CkGrabEncoder {
    AVFormatContext *fmt_ctx;
    AVCodecContext *codec_ctx;
    AVStream *stream;
    AVFrame *yuv_frame;
    AVPacket *pkt;
    struct SwsContext *sws;
    int enc_w;
    int enc_h;
    int sws_src_w;
    int sws_src_h;
    int fps;
    int is_webm;
    int64_t next_pts;
    uint64_t frames_written;
};

static int drain_packets(CkGrabEncoder *enc)
{
    while (1) {
        int ret = avcodec_receive_packet(enc->codec_ctx, enc->pkt);
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
            return 1;
        }
        if (ret < 0) {
            return 0;
        }
        av_packet_rescale_ts(enc->pkt, enc->codec_ctx->time_base, enc->stream->time_base);
        enc->pkt->stream_index = enc->stream->index;
        int wret = av_interleaved_write_frame(enc->fmt_ctx, enc->pkt);
        av_packet_unref(enc->pkt);
        if (wret < 0) {
            return 0;
        }
    }
}

CkGrabEncoder *ck_grab_encoder_open(const char *out_path, int width, int height, int fps)
{
    if (!out_path || !out_path[0] || width <= 0 || height <= 0) return NULL;
    if (fps < 1) fps = 25;
    if (fps > 60) fps = 60;

    int enc_w = (width > 2) ? (width & ~1) : 2;
    int enc_h = (height > 2) ? (height & ~1) : 2;

    const char *ext = strrchr(out_path, '.');
    int is_webm = (ext && strcasecmp(ext, ".webm") == 0) ? 1 : 0;
    const char *fmt_name = is_webm ? "webm" : "mp4";

    CkGrabEncoder *enc = (CkGrabEncoder *)calloc(1, sizeof(*enc));
    if (!enc) return NULL;
    enc->enc_w = enc_w;
    enc->enc_h = enc_h;
    enc->fps = fps;
    enc->is_webm = is_webm;

    if (avformat_alloc_output_context2(&enc->fmt_ctx, NULL, fmt_name, out_path) < 0 || !enc->fmt_ctx) {
        free(enc);
        return NULL;
    }

    const AVCodec *codec = NULL;
    if (is_webm) {
        codec = avcodec_find_encoder_by_name("libvpx-vp9");
        if (!codec) codec = avcodec_find_encoder_by_name("libvpx");
        if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_VP9);
        if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_VP8);
    } else {
        codec = avcodec_find_encoder_by_name("libx264");
        if (!codec) codec = avcodec_find_encoder_by_name("libopenh264");
        if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (!codec) codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    }
    if (!codec) {
        avformat_free_context(enc->fmt_ctx);
        free(enc);
        return NULL;
    }

    enc->stream = avformat_new_stream(enc->fmt_ctx, NULL);
    enc->codec_ctx = avcodec_alloc_context3(codec);
    if (!enc->stream || !enc->codec_ctx) {
        if (enc->codec_ctx) avcodec_free_context(&enc->codec_ctx);
        avformat_free_context(enc->fmt_ctx);
        free(enc);
        return NULL;
    }

    enc->codec_ctx->width = enc_w;
    enc->codec_ctx->height = enc_h;
    enc->codec_ctx->time_base = (AVRational){1, fps};
    enc->codec_ctx->framerate = (AVRational){fps, 1};
    enc->codec_ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    enc->codec_ctx->gop_size = fps * 2;
    enc->codec_ctx->max_b_frames = 0;
    enc->codec_ctx->bit_rate = 2500000;
    if (enc->fmt_ctx->oformat->flags & AVFMT_GLOBALHEADER) {
        enc->codec_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    }

    AVDictionary *codec_opts = NULL;
    if (codec->id == AV_CODEC_ID_H264) {
        av_dict_set(&codec_opts, "preset", "ultrafast", 0);
        av_dict_set(&codec_opts, "tune", "zerolatency", 0);
        av_dict_set(&codec_opts, "crf", "22", 0);
    } else if (codec->id == AV_CODEC_ID_VP9 || codec->id == AV_CODEC_ID_VP8) {
        av_dict_set(&codec_opts, "deadline", "realtime", 0);
        av_dict_set(&codec_opts, "cpu-used", "6", 0);
    }

    if (avcodec_open2(enc->codec_ctx, codec, &codec_opts) < 0) {
        av_dict_free(&codec_opts);
        avcodec_free_context(&enc->codec_ctx);
        avformat_free_context(enc->fmt_ctx);
        free(enc);
        return NULL;
    }
    av_dict_free(&codec_opts);

    if (avcodec_parameters_from_context(enc->stream->codecpar, enc->codec_ctx) < 0) {
        avcodec_free_context(&enc->codec_ctx);
        avformat_free_context(enc->fmt_ctx);
        free(enc);
        return NULL;
    }
    enc->stream->time_base = enc->codec_ctx->time_base;

    if (!(enc->fmt_ctx->oformat->flags & AVFMT_NOFILE)) {
        if (avio_open(&enc->fmt_ctx->pb, out_path, AVIO_FLAG_WRITE) < 0) {
            avcodec_free_context(&enc->codec_ctx);
            avformat_free_context(enc->fmt_ctx);
            free(enc);
            return NULL;
        }
    }

    AVDictionary *mux_opts = NULL;
    if (!is_webm) {
        av_dict_set(&mux_opts, "movflags", "+faststart", 0);
    }
    if (avformat_write_header(enc->fmt_ctx, &mux_opts) < 0) {
        av_dict_free(&mux_opts);
        if (!(enc->fmt_ctx->oformat->flags & AVFMT_NOFILE)) {
            avio_closep(&enc->fmt_ctx->pb);
        }
        avcodec_free_context(&enc->codec_ctx);
        avformat_free_context(enc->fmt_ctx);
        free(enc);
        return NULL;
    }
    av_dict_free(&mux_opts);

    enc->yuv_frame = av_frame_alloc();
    enc->pkt = av_packet_alloc();
    if (!enc->yuv_frame || !enc->pkt) {
        ck_grab_encoder_close(enc, NULL);
        return NULL;
    }
    enc->yuv_frame->format = AV_PIX_FMT_YUV420P;
    enc->yuv_frame->width = enc_w;
    enc->yuv_frame->height = enc_h;
    if (av_frame_get_buffer(enc->yuv_frame, 32) < 0) {
        ck_grab_encoder_close(enc, NULL);
        return NULL;
    }

    return enc;
}

int ck_grab_encoder_write_bgra(CkGrabEncoder *enc,
                               const uint8_t *bgra,
                               int stride,
                               int src_w,
                               int src_h)
{
    if (!enc || !bgra || src_w <= 0 || src_h <= 0 || stride < src_w * 4) return 0;
    if (!enc->sws || enc->sws_src_w != src_w || enc->sws_src_h != src_h) {
        if (enc->sws) sws_freeContext(enc->sws);
        enc->sws = sws_getContext(src_w, src_h, AV_PIX_FMT_BGRA,
                                  enc->enc_w, enc->enc_h, AV_PIX_FMT_YUV420P,
                                  SWS_BILINEAR, NULL, NULL, NULL);
        if (!enc->sws) return 0;
        enc->sws_src_w = src_w;
        enc->sws_src_h = src_h;
    }

    if (av_frame_make_writable(enc->yuv_frame) < 0) return 0;
    const uint8_t *src_slices[4] = { bgra, NULL, NULL, NULL };
    int src_strides[4] = { stride, 0, 0, 0 };
    sws_scale(enc->sws, src_slices, src_strides, 0, src_h,
              enc->yuv_frame->data, enc->yuv_frame->linesize);

    enc->yuv_frame->pts = enc->next_pts++;
    if (avcodec_send_frame(enc->codec_ctx, enc->yuv_frame) < 0) return 0;
    if (!drain_packets(enc)) return 0;
    enc->frames_written++;
    return 1;
}

int ck_grab_encoder_close(CkGrabEncoder *enc, uint64_t *out_frames)
{
    if (!enc) return 0;
    int ok = 1;
    if (enc->codec_ctx && enc->fmt_ctx && enc->pkt) {
        if (avcodec_send_frame(enc->codec_ctx, NULL) >= 0) {
            if (!drain_packets(enc)) ok = 0;
        }
        if (av_write_trailer(enc->fmt_ctx) < 0) ok = 0;
    }
    if (out_frames) *out_frames = enc->frames_written;
    if (enc->sws) sws_freeContext(enc->sws);
    if (enc->pkt) av_packet_free(&enc->pkt);
    if (enc->yuv_frame) av_frame_free(&enc->yuv_frame);
    if (enc->codec_ctx) avcodec_free_context(&enc->codec_ctx);
    if (enc->fmt_ctx) {
        if (!(enc->fmt_ctx->oformat->flags & AVFMT_NOFILE) && enc->fmt_ctx->pb) {
            avio_closep(&enc->fmt_ctx->pb);
        }
        avformat_free_context(enc->fmt_ctx);
    }
    free(enc);
    return ok;
}

#else /* !CK_HAVE_AVCODEC */

CkGrabEncoder *ck_grab_encoder_open(const char *out_path, int width, int height, int fps)
{
    (void)out_path; (void)width; (void)height; (void)fps;
    return NULL;
}

int ck_grab_encoder_write_bgra(CkGrabEncoder *enc,
                               const uint8_t *bgra,
                               int stride,
                               int src_w,
                               int src_h)
{
    (void)enc; (void)bgra; (void)stride; (void)src_w; (void)src_h;
    return 0;
}

int ck_grab_encoder_close(CkGrabEncoder *enc, uint64_t *out_frames)
{
    (void)enc;
    if (out_frames) *out_frames = 0;
    return 0;
}

#endif /* CK_HAVE_AVCODEC */

#if defined(CK_HAVE_AVCODEC) && defined(CK_HAVE_PIPEWIRE)

typedef struct {
    struct pw_thread_loop *loop;
    struct pw_stream *stream;
    struct spa_video_info format;
    pthread_mutex_t lock;
    uint8_t *frame_bgra;
    size_t frame_cap;
    int width;
    int height;
    int has_frame;
    int failed;
} PwCapCtx;

static void on_pw_param_changed(void *userdata, uint32_t id, const struct spa_pod *param)
{
    PwCapCtx *pc = (PwCapCtx *)userdata;
    if (!param || id != SPA_PARAM_Format) return;
    if (spa_format_parse(param, &pc->format.media_type, &pc->format.media_subtype) < 0) return;
    if (pc->format.media_type != SPA_MEDIA_TYPE_video ||
        pc->format.media_subtype != SPA_MEDIA_SUBTYPE_raw) {
        return;
    }
    spa_format_video_raw_parse(param, &pc->format.info.raw);
}

static void on_pw_state_changed(void *userdata,
                                enum pw_stream_state old_st,
                                enum pw_stream_state st,
                                const char *error)
{
    (void)old_st;
    PwCapCtx *pc = (PwCapCtx *)userdata;
    if (st == PW_STREAM_STATE_ERROR || (error && error[0])) {
        pthread_mutex_lock(&pc->lock);
        pc->failed = 1;
        pthread_mutex_unlock(&pc->lock);
    }
    pw_thread_loop_signal(pc->loop, false);
}

static void on_pw_process(void *userdata)
{
    PwCapCtx *pc = (PwCapCtx *)userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(pc->stream);
    if (!b) return;
    struct spa_buffer *buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data && buf->datas[0].chunk &&
        buf->datas[0].chunk->size > 0 &&
        !(buf->datas[0].chunk->flags & SPA_CHUNK_FLAG_CORRUPTED)) {
        int w = (int)pc->format.info.raw.size.width;
        int h = (int)pc->format.info.raw.size.height;
        int stride = (int)buf->datas[0].chunk->stride;
        if (stride <= 0) stride = w * 4;
        size_t offset = (size_t)buf->datas[0].chunk->offset;
        size_t maxsize = (size_t)buf->datas[0].maxsize;
        enum spa_video_format vfmt = pc->format.info.raw.format;
        if (w > 0 && h > 0 && stride >= w * 4) {
            size_t span_bytes = (size_t)(h - 1) * (size_t)stride + (size_t)w * 4u;
            if (maxsize == 0 || (offset <= maxsize && span_bytes <= maxsize - offset)) {
                size_t need = (size_t)w * (size_t)h * 4u;
                pthread_mutex_lock(&pc->lock);
                if (need > pc->frame_cap) {
                    uint8_t *nb = (uint8_t *)realloc(pc->frame_bgra, need);
                    if (nb) {
                        pc->frame_bgra = nb;
                        pc->frame_cap = need;
                    }
                }
                if (pc->frame_bgra && pc->frame_cap >= need) {
                    const uint8_t *src = (const uint8_t *)buf->datas[0].data + offset;
                    for (int y = 0; y < h; ++y) {
                        const uint8_t *sr = src + (size_t)y * (size_t)stride;
                        uint8_t *dr = pc->frame_bgra + (size_t)y * (size_t)w * 4u;
                        if (vfmt == SPA_VIDEO_FORMAT_BGRA || vfmt == SPA_VIDEO_FORMAT_BGRx) {
                            memcpy(dr, sr, (size_t)w * 4u);
                        } else if (vfmt == SPA_VIDEO_FORMAT_RGBA || vfmt == SPA_VIDEO_FORMAT_RGBx) {
                            for (int x = 0; x < w; ++x) {
                                dr[x * 4 + 0] = sr[x * 4 + 2];
                                dr[x * 4 + 1] = sr[x * 4 + 1];
                                dr[x * 4 + 2] = sr[x * 4 + 0];
                                dr[x * 4 + 3] = 0xffu;
                            }
                        } else if (vfmt == SPA_VIDEO_FORMAT_ARGB || vfmt == SPA_VIDEO_FORMAT_xRGB) {
                            for (int x = 0; x < w; ++x) {
                                dr[x * 4 + 0] = sr[x * 4 + 3];
                                dr[x * 4 + 1] = sr[x * 4 + 2];
                                dr[x * 4 + 2] = sr[x * 4 + 1];
                                dr[x * 4 + 3] = 0xffu;
                            }
                        } else {
                            memcpy(dr, sr, (size_t)w * 4u);
                        }
                    }
                    pc->width = w;
                    pc->height = h;
                    pc->has_frame = 1;
                }
                pthread_mutex_unlock(&pc->lock);
            }
        }
    }
    pw_stream_queue_buffer(pc->stream, b);
}

static const struct pw_stream_events kPwStreamEvents = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_pw_state_changed,
    .param_changed = on_pw_param_changed,
    .process = on_pw_process,
};

static int run_pipewire_recording(const CkGrabRecordOptions *opts)
{
    pw_init(NULL, NULL);
    PwCapCtx pc;
    memset(&pc, 0, sizeof(pc));
    pthread_mutex_init(&pc.lock, NULL);

    pc.loop = pw_thread_loop_new("ck-grab-pipewire", NULL);
    if (!pc.loop) {
        pthread_mutex_destroy(&pc.lock);
        return 0;
    }

    pw_thread_loop_lock(pc.loop);
    if (pw_thread_loop_start(pc.loop) < 0) {
        pw_thread_loop_unlock(pc.loop);
        pw_thread_loop_destroy(pc.loop);
        pthread_mutex_destroy(&pc.lock);
        return 0;
    }

    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Screen",
        NULL);
    pc.stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(pc.loop),
        "ck-grab",
        props,
        &kPwStreamEvents,
        &pc);
    if (!pc.stream) {
        pw_thread_loop_unlock(pc.loop);
        pw_thread_loop_stop(pc.loop);
        pw_thread_loop_destroy(pc.loop);
        pthread_mutex_destroy(&pc.lock);
        return 0;
    }

    uint8_t pod_buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    struct spa_rectangle def_sz = SPA_RECTANGLE(1280, 720);
    struct spa_rectangle min_sz = SPA_RECTANGLE(16, 16);
    struct spa_rectangle max_sz = SPA_RECTANGLE(8192, 8192);
    struct spa_fraction def_fr = SPA_FRACTION((uint32_t)(opts->fps > 0 ? opts->fps : 25), 1);
    struct spa_fraction min_fr = SPA_FRACTION(0, 1);
    struct spa_fraction max_fr = SPA_FRACTION(120, 1);

    const struct spa_pod *params[1];
    params[0] = (const struct spa_pod *)spa_pod_builder_add_object(
        &b,
        SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(
            7,
            SPA_VIDEO_FORMAT_BGRx,
            SPA_VIDEO_FORMAT_BGRx,
            SPA_VIDEO_FORMAT_BGRA,
            SPA_VIDEO_FORMAT_RGBx,
            SPA_VIDEO_FORMAT_RGBA,
            SPA_VIDEO_FORMAT_xRGB,
            SPA_VIDEO_FORMAT_ARGB),
        SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&def_sz, &min_sz, &max_sz),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&def_fr, &min_fr, &max_fr));

    if (pw_stream_connect(pc.stream,
                          PW_DIRECTION_INPUT,
                          opts->pipewire_node,
                          (enum pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS),
                          params, 1) < 0) {
        pw_stream_destroy(pc.stream);
        pw_thread_loop_unlock(pc.loop);
        pw_thread_loop_stop(pc.loop);
        pw_thread_loop_destroy(pc.loop);
        pthread_mutex_destroy(&pc.lock);
        return 0;
    }
    pw_thread_loop_unlock(pc.loop);

    int ready = 0, failed = 0;
    for (int i = 0; i < 60 && !g_rec_stop; ++i) {
        pthread_mutex_lock(&pc.lock);
        ready = pc.has_frame;
        failed = pc.failed;
        pthread_mutex_unlock(&pc.lock);
        if (ready || failed) break;
        usleep(50000);
    }

    int ok = 0;
    if (ready && !failed) {
        int fps = opts->fps > 0 ? opts->fps : 25;
        pthread_mutex_lock(&pc.lock);
        int w0 = pc.width, h0 = pc.height;
        pthread_mutex_unlock(&pc.lock);

        int init_w = w0, init_h = h0;
        if (opts->crop_enabled) {
            int cx = opts->crop_x < 0 ? 0 : opts->crop_x;
            int cy = opts->crop_y < 0 ? 0 : opts->crop_y;
            int cw = opts->crop_w;
            int ch = opts->crop_h;
            if (cx < w0 && cy < h0) {
                if (cw <= 0 || cx + cw > w0) cw = w0 - cx;
                if (ch <= 0 || cy + ch > h0) ch = h0 - cy;
                if (cw >= 2 && ch >= 2) {
                    init_w = cw;
                    init_h = ch;
                }
            }
        }

        CkGrabEncoder *enc = ck_grab_encoder_open(opts->out_path, init_w, init_h, fps);
        if (enc) {
            struct timespec t0, now;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            uint8_t *local_buf = NULL;
            size_t local_cap = 0;
            long interval_us = 1000000L / fps;

            while (!g_rec_stop) {
                pthread_mutex_lock(&pc.lock);
                failed = pc.failed;
                int fw = pc.width, fh = pc.height;
                size_t need = (size_t)fw * (size_t)fh * 4u;
                if (!failed && need > local_cap) {
                    uint8_t *nb = (uint8_t *)realloc(local_buf, need);
                    if (nb) { local_buf = nb; local_cap = need; }
                }
                if (!failed && local_buf && local_cap >= need && pc.frame_bgra) {
                    memcpy(local_buf, pc.frame_bgra, need);
                }
                pthread_mutex_unlock(&pc.lock);
                if (failed) break;

                if (local_buf && fw > 0 && fh > 0) {
                    int rx = 0, ry = 0, rw = fw, rh = fh;
                    if (opts->crop_enabled) {
                        rx = opts->crop_x < 0 ? 0 : opts->crop_x;
                        ry = opts->crop_y < 0 ? 0 : opts->crop_y;
                        if (rx >= fw) rx = 0;
                        if (ry >= fh) ry = 0;
                        rw = opts->crop_w;
                        rh = opts->crop_h;
                        if (rw <= 0 || rx + rw > fw) rw = fw - rx;
                        if (rh <= 0 || ry + rh > fh) rh = fh - ry;
                    }
                    const uint8_t *slice = local_buf + ((size_t)ry * (size_t)fw + (size_t)rx) * 4u;
                    if (rw >= 2 && rh >= 2 &&
                        !ck_grab_encoder_write_bgra(enc, slice, fw * 4, rw, rh)) {
                        break;
                    }
                }

                clock_gettime(CLOCK_MONOTONIC, &now);
                double elapsed = (double)(now.tv_sec - t0.tv_sec) +
                                 (double)(now.tv_nsec - t0.tv_nsec) / 1e9;
                if (opts->duration_sec > 0 && elapsed >= (double)opts->duration_sec) {
                    break;
                }
                usleep((useconds_t)interval_us);
            }
            free(local_buf);
            uint64_t nframes = 0;
            ok = ck_grab_encoder_close(enc, &nframes) && nframes > 0;
        }
    }

    pw_thread_loop_lock(pc.loop);
    pw_stream_destroy(pc.stream);
    pw_thread_loop_unlock(pc.loop);
    pw_thread_loop_stop(pc.loop);
    pw_thread_loop_destroy(pc.loop);
    free(pc.frame_bgra);
    pthread_mutex_destroy(&pc.lock);
    return ok;
}

#endif /* CK_HAVE_AVCODEC && CK_HAVE_PIPEWIRE */

int ck_grab_run_recording(const CkGrabRecordOptions *opts,
                          CkGrabFrameGrabberFn grab_fn,
                          void *grab_userdata)
{
    if (!opts || !opts->out_path || !opts->out_path[0]) return 0;
    if (!ck_grab_record_is_supported()) {
        fprintf(stderr, "ck-grab: MP4/WebM screen recording was not enabled at build time\n");
        return 0;
    }

    g_rec_stop = 0;
    struct sigaction sa, old_int, old_term;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = rec_sig_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, &old_int);
    sigaction(SIGTERM, &sa, &old_term);

    char pid_path[PATH_MAX];
    ck_grab_record_pid_path(pid_path, sizeof(pid_path));
    FILE *pf = fopen(pid_path, "w");
    if (pf) {
        fprintf(pf, "%ld\n", (long)getpid());
        fclose(pf);
    }

    uint32_t pw_node = opts->pipewire_node;
    if (pw_node == 0) {
        const char *env_pw = getenv("CK_GRAB_PIPEWIRE_NODE");
        if (env_pw && env_pw[0]) pw_node = (uint32_t)strtoul(env_pw, NULL, 10);
    }

    int ok = 0;
#if defined(CK_HAVE_AVCODEC) && defined(CK_HAVE_PIPEWIRE)
    if (pw_node != 0) {
        CkGrabRecordOptions pw_opts = *opts;
        pw_opts.pipewire_node = pw_node;
        ok = run_pipewire_recording(&pw_opts);
        unlink(pid_path);
        sigaction(SIGINT, &old_int, NULL);
        sigaction(SIGTERM, &old_term, NULL);
        return ok;
    }
#else
    (void)pw_node;
#endif

    if (!grab_fn) {
        unlink(pid_path);
        sigaction(SIGINT, &old_int, NULL);
        sigaction(SIGTERM, &old_term, NULL);
        return 0;
    }

    int fps = opts->fps > 0 ? opts->fps : 25;
    if (fps > 60) fps = 60;
    long interval_ns = 1000000000L / fps;

    CkGrabEncoder *enc = NULL;
    uint8_t *bgra_buf = NULL;
    size_t bgra_cap = 0;

    struct timespec t_start;
    clock_gettime(CLOCK_MONOTONIC, &t_start);

    while (!g_rec_stop) {
        struct timespec frame_t0;
        clock_gettime(CLOCK_MONOTONIC, &frame_t0);

        XImage *img = NULL;
        int rx = 0, ry = 0, rw = 0, rh = 0;
        if (!grab_fn(grab_userdata, &img, &rx, &ry, &rw, &rh) || !img) {
            if (!enc) break;
            usleep(20000);
            continue;
        }

        if (opts->crop_enabled) {
            rx = opts->crop_x;
            ry = opts->crop_y;
            rw = opts->crop_w;
            rh = opts->crop_h;
        }
        if (rx < 0) rx = 0;
        if (ry < 0) ry = 0;
        if (rw <= 0 || rx + rw > img->width) rw = img->width - rx;
        if (rh <= 0 || ry + rh > img->height) rh = img->height - ry;

        if (rw >= 2 && rh >= 2) {
            if (!enc) {
                enc = ck_grab_encoder_open(opts->out_path, rw, rh, fps);
                if (!enc) {
                    XDestroyImage(img);
                    break;
                }
            }
            size_t need = (size_t)rw * (size_t)rh * 4u;
            if (need > bgra_cap) {
                uint8_t *nb = (uint8_t *)realloc(bgra_buf, need);
                if (nb) {
                    bgra_buf = nb;
                    bgra_cap = need;
                }
            }
            if (bgra_buf && bgra_cap >= need &&
                ck_grab_ximage_to_bgra(img, rx, ry, rw, rh, bgra_buf, rw * 4)) {
                if (!ck_grab_encoder_write_bgra(enc, bgra_buf, rw * 4, rw, rh)) {
                    XDestroyImage(img);
                    break;
                }
            }
        }
        XDestroyImage(img);

        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        double total_elapsed = (double)(now.tv_sec - t_start.tv_sec) +
                               (double)(now.tv_nsec - t_start.tv_nsec) / 1e9;
        if (opts->duration_sec > 0 && total_elapsed >= (double)opts->duration_sec) {
            break;
        }

        long frame_ns = (now.tv_sec - frame_t0.tv_sec) * 1000000000L +
                        (now.tv_nsec - frame_t0.tv_nsec);
        if (frame_ns < interval_ns && !g_rec_stop) {
            long rem_us = (interval_ns - frame_ns) / 1000L;
            if (rem_us > 1000) {
                usleep((useconds_t)rem_us);
            }
        }
    }

    free(bgra_buf);
    uint64_t written = 0;
    if (enc) {
        ok = ck_grab_encoder_close(enc, &written) && written > 0;
    }

    unlink(pid_path);
    sigaction(SIGINT, &old_int, NULL);
    sigaction(SIGTERM, &old_term, NULL);
    return ok;
}
