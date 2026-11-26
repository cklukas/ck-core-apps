#define _GNU_SOURCE
#include "../src/ck-grab/ck-grab-record.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef CK_HAVE_AVCODEC
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#endif

#if defined(CK_HAVE_AVCODEC) && defined(CK_HAVE_PIPEWIRE)
#include <pipewire/pipewire.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#endif

static void fill_pattern_bgra(uint8_t *buf, int w, int h, int frame_idx)
{
    for (int y = 0; y < h; ++y) {
        uint8_t *row = buf + (size_t)y * (size_t)w * 4u;
        for (int x = 0; x < w; ++x) {
            int moving = (x >= (frame_idx * 12) % (w - 40) &&
                          x < ((frame_idx * 12) % (w - 40)) + 40 &&
                          y >= 40 && y < 120);
            if (moving) {
                row[x * 4 + 0] = 0x5Eu; /* B */
                row[x * 4 + 1] = 0xC5u; /* G */
                row[x * 4 + 2] = 0x22u; /* R */
                row[x * 4 + 3] = 0xFFu;
            } else if (x < w / 2) {
                row[x * 4 + 0] = 0x44u;
                row[x * 4 + 1] = 0x44u;
                row[x * 4 + 2] = 0xEFu;
                row[x * 4 + 3] = 0xFFu;
            } else {
                row[x * 4 + 0] = 0xF6u;
                row[x * 4 + 1] = 0x82u;
                row[x * 4 + 2] = 0x3Bu;
                row[x * 4 + 3] = 0xFFu;
            }
        }
    }
}

#ifdef CK_HAVE_AVCODEC
static void verify_encoded_video(const char *path, int exp_w, int exp_h, int min_frames, int expect_webm)
{
    struct stat st;
    assert(stat(path, &st) == 0 && st.st_size > 256);

    AVFormatContext *fmt = NULL;
    assert(avformat_open_input(&fmt, path, NULL, NULL) == 0 && fmt != NULL);
    assert(avformat_find_stream_info(fmt, NULL) >= 0);
    assert(fmt->nb_streams == 1);

    AVStream *vs = fmt->streams[0];
    assert(vs->codecpar->codec_type == AVMEDIA_TYPE_VIDEO);
    assert(vs->codecpar->width == exp_w);
    assert(vs->codecpar->height == exp_h);
    if (expect_webm) {
        assert(vs->codecpar->codec_id == AV_CODEC_ID_VP9 ||
               vs->codecpar->codec_id == AV_CODEC_ID_VP8);
    } else {
        assert(vs->codecpar->codec_id == AV_CODEC_ID_H264 ||
               vs->codecpar->codec_id == AV_CODEC_ID_MPEG4);
    }

    const AVCodec *dec = avcodec_find_decoder(vs->codecpar->codec_id);
    assert(dec != NULL);
    AVCodecContext *dctx = avcodec_alloc_context3(dec);
    assert(dctx != NULL);
    assert(avcodec_parameters_to_context(dctx, vs->codecpar) >= 0);
    assert(avcodec_open2(dctx, dec, NULL) == 0);

    AVPacket *pkt = av_packet_alloc();
    AVFrame *frm = av_frame_alloc();
    int decoded = 0;
    int non_black_luma = 0;

    while (av_read_frame(fmt, pkt) >= 0) {
        if (pkt->stream_index == 0) {
            assert(avcodec_send_packet(dctx, pkt) == 0);
            while (avcodec_receive_frame(dctx, frm) == 0) {
                decoded++;
                if (frm->data[0] && frm->data[0][frm->linesize[0] * 10 + 10] > 30) {
                    non_black_luma = 1;
                }
            }
        }
        av_packet_unref(pkt);
    }
    avcodec_send_packet(dctx, NULL);
    while (avcodec_receive_frame(dctx, frm) == 0) {
        decoded++;
        if (frm->data[0] && frm->data[0][frm->linesize[0] * 10 + 10] > 30) {
            non_black_luma = 1;
        }
    }

    assert(decoded >= min_frames);
    assert(non_black_luma == 1);

    av_frame_free(&frm);
    av_packet_free(&pkt);
    avcodec_free_context(&dctx);
    avformat_close_input(&fmt);
}
#endif

static int mock_destroy_ximage(XImage *img)
{
    if (img) {
        free(img->data);
        free(img);
    }
    return 1;
}

static XImage *make_mock_ximage(int w, int h, int frame_idx)
{
    XImage *img = (XImage *)calloc(1, sizeof(XImage));
    assert(img != NULL);
    img->width = w;
    img->height = h;
    img->format = ZPixmap;
    img->byte_order = LSBFirst;
    img->bitmap_unit = 32;
    img->bitmap_pad = 32;
    img->depth = 24;
    img->bits_per_pixel = 32;
    img->bytes_per_line = w * 4;
    img->red_mask = 0x00ff0000UL;
    img->green_mask = 0x0000ff00UL;
    img->blue_mask = 0x000000ffUL;
    img->f.destroy_image = mock_destroy_ximage;
    img->data = (char *)malloc((size_t)w * (size_t)h * 4u);
    assert(img->data != NULL);
    fill_pattern_bgra((uint8_t *)img->data, w, h, frame_idx);
    return img;
}

static int mock_grab_cb(void *userdata, XImage **out_img, int *ox, int *oy, int *ow, int *oh)
{
    int *seq = (int *)userdata;
    int idx = (*seq)++;
    *out_img = make_mock_ximage(240, 180, idx);
    *ox = 0;
    *oy = 0;
    *ow = 240;
    *oh = 180;
    return 1;
}

#if defined(CK_HAVE_AVCODEC) && defined(CK_HAVE_PIPEWIRE)
static volatile sig_atomic_t g_pw_src_stop = 0;

static void pw_src_sigterm(int sig)
{
    (void)sig;
    g_pw_src_stop = 1;
}

typedef struct {
    struct pw_thread_loop *loop;
    struct pw_stream *stream;
    struct spa_video_info_raw vinfo;
    int seq;
    int failed;
} TestPwSrc;

static void test_pw_src_state(void *data,
                              enum pw_stream_state old_st,
                              enum pw_stream_state st,
                              const char *err)
{
    (void)old_st;
    TestPwSrc *sc = (TestPwSrc *)data;
    if (st == PW_STREAM_STATE_ERROR || (err && err[0])) {
        sc->failed = 1;
    }
    pw_thread_loop_signal(sc->loop, false);
}

static void test_pw_src_param(void *data, uint32_t id, const struct spa_pod *param)
{
    TestPwSrc *sc = (TestPwSrc *)data;
    if (!param || id != SPA_PARAM_Format) return;
    if (spa_format_video_raw_parse(param, &sc->vinfo) < 0) return;

    int w = (int)sc->vinfo.size.width;
    int h = (int)sc->vinfo.size.height;
    if (w <= 0 || h <= 0) return;
    int stride = w * 4;

    uint8_t bbuf[512];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(bbuf, sizeof(bbuf));
    const struct spa_pod *bparams[1];
    bparams[0] = (const struct spa_pod *)spa_pod_builder_add_object(
        &b,
        SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
        SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
        SPA_PARAM_BUFFERS_blocks, SPA_POD_Int(1),
        SPA_PARAM_BUFFERS_size, SPA_POD_Int(stride * h),
        SPA_PARAM_BUFFERS_stride, SPA_POD_Int(stride),
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr)));
    pw_stream_update_params(sc->stream, bparams, 1);
}

static void test_pw_src_process(void *data)
{
    TestPwSrc *sc = (TestPwSrc *)data;
    struct pw_buffer *b = pw_stream_dequeue_buffer(sc->stream);
    if (!b) return;
    struct spa_buffer *buf = b->buffer;
    int w = (int)sc->vinfo.size.width;
    int h = (int)sc->vinfo.size.height;
    size_t need = (w > 0 && h > 0) ? (size_t)w * (size_t)h * 4u : 0u;
    if (need > 0 && buf && buf->n_datas > 0 && buf->datas[0].data &&
        buf->datas[0].chunk && buf->datas[0].maxsize >= need) {
        struct spa_chunk *ch = buf->datas[0].chunk;
        ch->offset = 0;
        ch->stride = w * 4;
        if (sc->seq == 0) {
            /* Exercise zero-byte keepalive chunk safety */
            ch->size = 0;
            ch->flags = 0;
        } else if (sc->seq == 1) {
            /* Exercise SPA_CHUNK_FLAG_CORRUPTED rejection */
            ch->size = (uint32_t)need;
            ch->flags = SPA_CHUNK_FLAG_CORRUPTED;
        } else {
            /* Valid SPA_VIDEO_FORMAT_xRGB frame: [0]=x, [1]=R, [2]=G, [3]=B */
            uint8_t *dst = (uint8_t *)buf->datas[0].data;
            for (size_t i = 0; i < (size_t)w * (size_t)h; ++i) {
                dst[i * 4 + 0] = 0xffu;
                dst[i * 4 + 1] = 0x22u;
                dst[i * 4 + 2] = 0xc5u;
                dst[i * 4 + 3] = 0x5eu;
            }
            ch->size = (uint32_t)need;
            ch->flags = 0;
        }
        sc->seq++;
    }
    pw_stream_queue_buffer(sc->stream, b);
}

static const struct pw_stream_events kTestPwSrcEvents = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = test_pw_src_state,
    .param_changed = test_pw_src_param,
    .process = test_pw_src_process,
};

static void run_test_pw_source_child(int write_fd)
{
    signal(SIGTERM, pw_src_sigterm);
    pw_init(NULL, NULL);

    TestPwSrc sc;
    memset(&sc, 0, sizeof(sc));
    sc.loop = pw_thread_loop_new("ck-grab-test-src", NULL);
    uint32_t nid = 0;
    if (!sc.loop || pw_thread_loop_start(sc.loop) < 0) {
        ssize_t wr = write(write_fd, &nid, sizeof(nid));
        (void)wr;
        close(write_fd);
        _exit(0);
    }

    pw_thread_loop_lock(sc.loop);
    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CLASS, "Video/Source",
        PW_KEY_MEDIA_ROLE, "Screen",
        NULL);
    sc.stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(sc.loop),
        "ck-grab-test-video-src",
        props,
        &kTestPwSrcEvents,
        &sc);
    if (sc.stream) {
        uint8_t pbuf[512];
        struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pbuf, sizeof(pbuf));
        struct spa_rectangle sz = SPA_RECTANGLE(160, 120);
        struct spa_fraction fr = SPA_FRACTION(25, 1);
        const struct spa_pod *params[1];
        params[0] = (const struct spa_pod *)spa_pod_builder_add_object(
            &b,
            SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
            SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
            SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
            SPA_FORMAT_VIDEO_format, SPA_POD_Id(SPA_VIDEO_FORMAT_xRGB),
            SPA_FORMAT_VIDEO_size, SPA_POD_Rectangle(&sz),
            SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&fr));
        if (pw_stream_connect(
                sc.stream,
                PW_DIRECTION_OUTPUT,
                PW_ID_ANY,
                (enum pw_stream_flags)(PW_STREAM_FLAG_DRIVER | PW_STREAM_FLAG_MAP_BUFFERS),
                params, 1) < 0) {
            sc.failed = 1;
        }
    } else {
        sc.failed = 1;
    }
    pw_thread_loop_unlock(sc.loop);

    for (int i = 0; i < 100 && !sc.failed; ++i) {
        pw_thread_loop_lock(sc.loop);
        uint32_t cur = sc.stream ? pw_stream_get_node_id(sc.stream) : PW_ID_ANY;
        pw_thread_loop_unlock(sc.loop);
        if (cur != PW_ID_ANY && cur != 0) {
            nid = cur;
            break;
        }
        usleep(20000);
    }

    ssize_t wr = write(write_fd, &nid, sizeof(nid));
    (void)wr;
    close(write_fd);

    if (nid != 0 && !sc.failed) {
        for (int i = 0; i < 250 && !g_pw_src_stop && !sc.failed; ++i) {
            pw_thread_loop_lock(sc.loop);
            if (pw_stream_get_state(sc.stream, NULL) == PW_STREAM_STATE_STREAMING &&
                pw_stream_is_driving(sc.stream)) {
                pw_stream_trigger_process(sc.stream);
            }
            pw_thread_loop_unlock(sc.loop);
            usleep(20000);
        }
    }

    pw_thread_loop_lock(sc.loop);
    if (sc.stream) pw_stream_destroy(sc.stream);
    pw_thread_loop_unlock(sc.loop);
    pw_thread_loop_stop(sc.loop);
    pw_thread_loop_destroy(sc.loop);
    _exit(0);
}
#endif

int main(void)
{
    /* 1. Test ck_grab_ximage_to_bgra with sub-rectangle crop & edge clamping */
    XImage *ximg = make_mock_ximage(64, 48, 0);
    uint8_t crop_bgra[20 * 16 * 4];
    memset(crop_bgra, 0, sizeof(crop_bgra));
    assert(ck_grab_ximage_to_bgra(ximg, 4, 4, 20, 16, crop_bgra, 20 * 4) == 1);
    /* Left half of pattern is B=0x44, G=0x44, R=0xEF, A=0xFF */
    assert(crop_bgra[0] == 0x44 && crop_bgra[1] == 0x44 && crop_bgra[2] == 0xEF && crop_bgra[3] == 0xFF);
    /* Invalid bounds must return 0 safely */
    assert(ck_grab_ximage_to_bgra(ximg, 100, 100, 20, 16, crop_bgra, 20 * 4) == 0);
    assert(ck_grab_ximage_to_bgra(NULL, 0, 0, 20, 16, crop_bgra, 20 * 4) == 0);
    XDestroyImage(ximg);

    if (!ck_grab_record_is_supported()) {
        printf("ck_grab_test: PASS (BGRA conversion verified; avcodec disabled)\n");
        return 0;
    }

#ifdef CK_HAVE_AVCODEC
    const char *orig_xdg_rt = getenv("XDG_RUNTIME_DIR");
    char orig_pw_sock[640];
    orig_pw_sock[0] = '\0';
    if (orig_xdg_rt && orig_xdg_rt[0]) {
        snprintf(orig_pw_sock, sizeof(orig_pw_sock), "%s/pipewire-0", orig_xdg_rt);
    }

    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !base_tmp[0]) base_tmp = "/var/tmp";
    char work[512];
    snprintf(work, sizeof(work), "%s/ck-grab-test-XXXXXX", base_tmp);
    assert(mkdtemp(work) != NULL);
    chmod(work, 0700);
    char work_pw_sock[640];
    work_pw_sock[0] = '\0';
    if (orig_pw_sock[0] && access(orig_pw_sock, F_OK) == 0) {
        snprintf(work_pw_sock, sizeof(work_pw_sock), "%s/pipewire-0", work);
        if (symlink(orig_pw_sock, work_pw_sock) != 0) {
            work_pw_sock[0] = '\0';
        }
    }
    setenv("XDG_RUNTIME_DIR", work, 1);

    char mp4_path[640], webm_path[640], sig_mp4_path[640];
    snprintf(mp4_path, sizeof(mp4_path), "%s/odd_clip.mp4", work);
    snprintf(webm_path, sizeof(webm_path), "%s/odd_clip.webm", work);
    snprintf(sig_mp4_path, sizeof(sig_mp4_path), "%s/sigstop_clip.mp4", work);

    /* 2. Odd-sized source (321x241 -> rounded cleanly to 320x240) MP4 & WebM */
    const int src_w = 321, src_h = 241;
    uint8_t *raw = (uint8_t *)malloc((size_t)src_w * (size_t)src_h * 4u);
    assert(raw != NULL);

    CkGrabEncoder *mp4_enc = ck_grab_encoder_open(mp4_path, src_w, src_h, 24);
    assert(mp4_enc != NULL);
    for (int f = 0; f < 12; ++f) {
        fill_pattern_bgra(raw, src_w, src_h, f);
        assert(ck_grab_encoder_write_bgra(mp4_enc, raw, src_w * 4, src_w, src_h) == 1);
    }
    uint64_t mp4_frames = 0;
    assert(ck_grab_encoder_close(mp4_enc, &mp4_frames) == 1);
    assert(mp4_frames == 12);
    verify_encoded_video(mp4_path, 320, 240, 12, 0);

    CkGrabEncoder *webm_enc = ck_grab_encoder_open(webm_path, src_w, src_h, 24);
    assert(webm_enc != NULL);
    for (int f = 0; f < 12; ++f) {
        fill_pattern_bgra(raw, src_w, src_h, f);
        assert(ck_grab_encoder_write_bgra(webm_enc, raw, src_w * 4, src_w, src_h) == 1);
    }
    uint64_t webm_frames = 0;
    assert(ck_grab_encoder_close(webm_enc, &webm_frames) == 1);
    assert(webm_frames == 12);
    verify_encoded_video(webm_path, 240 == 320 ? 320 : 320, 240, 12, 1);
    free(raw);

    /* 3. Indefinite background recording stopped cleanly via ck_grab_stop_active_recording() */
    pid_t rec_pid = fork();
    assert(rec_pid >= 0);
    if (rec_pid == 0) {
        int seq = 0;
        CkGrabRecordOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.out_path = sig_mp4_path;
        opts.fps = 25;
        opts.duration_sec = 0; /* indefinite until SIGINT */
        int ok = ck_grab_run_recording(&opts, mock_grab_cb, &seq);
        _exit(ok ? 0 : 2);
    }

    char pid_file[640];
    ck_grab_record_pid_path(pid_file, sizeof(pid_file));
    for (int i = 0; i < 60; ++i) {
        if (access(pid_file, F_OK) == 0) break;
        usleep(20000);
    }
    assert(access(pid_file, F_OK) == 0);
    usleep(220000); /* allow ~5 frames to record */
    assert(ck_grab_stop_active_recording() == 1);

    int wstatus = 0;
    assert(waitpid(rec_pid, &wstatus, 0) == rec_pid);
    assert(WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0);
    verify_encoded_video(sig_mp4_path, 240, 180, 3, 0);

    /* 4. Live PipeWire video node recording with xRGB conversion, zero/corrupt chunk safety, and crop */
    int pw_live = 0;
#ifdef CK_HAVE_PIPEWIRE
    if (work_pw_sock[0]) {
        int pfd[2];
        assert(pipe(pfd) == 0);
        pid_t pw_pid = fork();
        assert(pw_pid >= 0);
        if (pw_pid == 0) {
            close(pfd[0]);
            run_test_pw_source_child(pfd[1]);
        }
        close(pfd[1]);
        uint32_t pw_nid = 0;
        ssize_t nr = read(pfd[0], &pw_nid, sizeof(pw_nid));
        close(pfd[0]);
        if (nr == (ssize_t)sizeof(pw_nid) && pw_nid != 0) {
            char pw_mp4_path[640];
            snprintf(pw_mp4_path, sizeof(pw_mp4_path), "%s/pipewire_crop.mp4", work);
            CkGrabRecordOptions pw_opts;
            memset(&pw_opts, 0, sizeof(pw_opts));
            pw_opts.out_path = pw_mp4_path;
            pw_opts.fps = 24;
            pw_opts.duration_sec = 1;
            pw_opts.pipewire_node = pw_nid;
            pw_opts.crop_enabled = 1;
            pw_opts.crop_x = 16;
            pw_opts.crop_y = 12;
            pw_opts.crop_w = 96;
            pw_opts.crop_h = 72;
            assert(ck_grab_run_recording(&pw_opts, NULL, NULL) == 1);
            verify_encoded_video(pw_mp4_path, 96, 72, 3, 0);
            unlink(pw_mp4_path);
            pw_live = 1;
        }
        kill(pw_pid, SIGTERM);
        (void)waitpid(pw_pid, NULL, 0);
    }
#endif

    unlink(mp4_path);
    unlink(webm_path);
    unlink(sig_mp4_path);
    unlink(pid_file);
    if (work_pw_sock[0]) unlink(work_pw_sock);
    rmdir(work);

    printf("ck_grab_test: PASS (MP4=%llu frames, WebM=%llu frames, SIGINT trailer flush, pipewire=%d, pw_live=%d)\n",
           (unsigned long long)mp4_frames,
           (unsigned long long)webm_frames,
           ck_grab_record_has_pipewire(),
           pw_live);
#endif
    return 0;
}
