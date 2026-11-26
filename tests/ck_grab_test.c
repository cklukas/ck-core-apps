#define _GNU_SOURCE
#include "../src/ck-grab/ck-grab-record.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <assert.h>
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
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !base_tmp[0]) base_tmp = "/var/tmp";
    char work[512];
    snprintf(work, sizeof(work), "%s/ck-grab-test-XXXXXX", base_tmp);
    assert(mkdtemp(work) != NULL);
    chmod(work, 0700);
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

    unlink(mp4_path);
    unlink(webm_path);
    unlink(sig_mp4_path);
    unlink(pid_file);
    rmdir(work);

    printf("ck_grab_test: PASS (MP4=%llu frames, WebM=%llu frames, SIGINT trailer flush, pipewire=%d)\n",
           (unsigned long long)mp4_frames,
           (unsigned long long)webm_frames,
           ck_grab_record_has_pipewire());
#endif
    return 0;
}
