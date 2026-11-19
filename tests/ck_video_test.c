#define _POSIX_C_SOURCE 200809L
#include "ck-video/plasma_video_gen.h"
#include "ck-video/video_engine.h"
#include "ck-video/video_icon_layout.h"
#include "demos/plasma/plasma_renderer.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void sleep_ms(long ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000L;
    ts.tv_nsec = (ms % 1000L) * 1000000L;
    nanosleep(&ts, NULL);
}

static double frame_mse(const unsigned char *a, const unsigned char *b, int w, int h)
{
    size_t px = (size_t)w * (size_t)h;
    double sum = 0.0;
    for (size_t i = 0; i < px; ++i) {
        for (int c = 0; c < 3; ++c) {
            double d = (double)a[i * 4 + c] - (double)b[i * 4 + c];
            sum += d * d;
        }
    }
    return sum / (double)(px * 3u);
}

static void test_plasma_loop_periodicity(void)
{
    const int w = 160;
    const int h = 90;
    size_t sz = (size_t)w * (size_t)h * 4u;
    unsigned char *f0   = malloc(sz);
    unsigned char *f60  = malloc(sz);
    unsigned char *f238 = malloc(sz);
    unsigned char *f239 = malloc(sz);
    unsigned char *f240 = malloc(sz);
    assert(f0 && f60 && f238 && f239 && f240);

    ck_plasma_render_frame(f0,   w, h, 0,   0);
    ck_plasma_render_frame(f60,  w, h, 60,  0);
    ck_plasma_render_frame(f238, w, h, 238, 0);
    ck_plasma_render_frame(f239, w, h, 239, 0);
    ck_plasma_render_frame(f240, w, h, CK_PLASMA_RENDERER_TIME_STEPS, 0);

    /* With fixed sequence_id=0, frame 240 equals frame 0, so encoding 0..239
     * wraps cleanly from frame 239 -> frame 0 without duplicating a frame. */
    double wrap_exact_mse = frame_mse(f0, f240, w, h);
    assert(wrap_exact_mse < 0.05);

    double step_interior = frame_mse(f238, f239, w, h);
    double step_wrap     = frame_mse(f239, f0,   w, h);
    double mid_diff      = frame_mse(f0,   f60,  w, h);

    assert(mid_diff > 50.0);
    assert(step_interior > 0.01);
    /* Boundary transition must be comparable to interior 1-frame motion (no jump cut) */
    assert(step_wrap < step_interior * 2.5 + 1.0);

    free(f0);
    free(f60);
    free(f238);
    free(f239);
    free(f240);
}

static void test_plasma_spherical_soundtrack(void)
{
    const int n = 384000; /* 8.000 s @ 48 kHz */
    float *pcm = malloc((size_t)n * 2u * sizeof(float));
    assert(pcm != NULL);
    ck_plasma_synthesize_soundtrack(pcm, n);

    double mean_l = 0.0, mean_r = 0.0;
    double rms_l = 0.0, rms_r = 0.0, diff_lr = 0.0;
    float max_step_interior = 0.0f;
    float peak = 0.0f;
    for (int i = 0; i < n; ++i) {
        float l = pcm[i * 2];
        float r = pcm[i * 2 + 1];
        if (fabsf(l) > peak) peak = fabsf(l);
        if (fabsf(r) > peak) peak = fabsf(r);
        mean_l += l;
        mean_r += r;
        rms_l += (double)l * (double)l;
        rms_r += (double)r * (double)r;
        diff_lr += (double)(l - r) * (double)(l - r);
        if (i > 0) {
            float sl = fabsf(l - pcm[(i - 1) * 2]);
            if (sl > max_step_interior) max_step_interior = sl;
        }
    }
    mean_l /= (double)n;
    mean_r /= (double)n;
    rms_l = sqrt(rms_l / (double)n);
    rms_r = sqrt(rms_r / (double)n);
    diff_lr = sqrt(diff_lr / (double)n);

    /* Zero DC offset, intentionally quiet level (peak <= 0.18), and wide stereo decorrelation */
    assert(fabs(mean_l) < 0.002 && fabs(mean_r) < 0.002);
    assert(peak > 0.04f && peak <= 0.18f);
    assert(rms_l > 0.006 && rms_l < 0.08);
    assert(rms_r > 0.006 && rms_r < 0.08);
    assert(diff_lr > 0.005);

    /* Seamless circular loop wrap (no click at 8.000s -> 0.000s) */
    float wrap_l = fabsf(pcm[0] - pcm[(n - 1) * 2]);
    float wrap_r = fabsf(pcm[1] - pcm[(n - 1) * 2 + 1]);
    assert(wrap_l <= max_step_interior * 1.5f + 0.005f);
    assert(wrap_r <= max_step_interior * 1.5f + 0.005f);

    /* Verify dynamic envelope breathing across 16 half-second windows (not a flat hum) */
    double win_min = 1e9, win_max = 0.0;
    int win_len = n / 16;
    for (int w = 0; w < 16; ++w) {
        double e = 0.0;
        for (int i = 0; i < win_len; ++i) {
            int idx = w * win_len + i;
            float m = 0.5f * (pcm[idx * 2] + pcm[idx * 2 + 1]);
            e += (double)m * (double)m;
        }
        e = sqrt(e / (double)win_len);
        if (e < win_min) win_min = e;
        if (e > win_max) win_max = e;
    }
    assert(win_max > win_min * 1.15);

    free(pcm);
}

static void test_aspect_fill_icon_crop(void)
{
    static const int icon_sizes[4] = { 32, 48, 64, 96 };
    for (int i = 0; i < 4; ++i) {
        int s = icon_sizes[i];
        CkVideoRect r;

        /* 16:9 widescreen (1920x1080) -> square icon: crops left/right to 1080x1080 */
        ck_video_compute_aspect_fill_crop(1920, 1080, 1, 1, s, s, &r);
        assert(r.y == 0 && r.h == 1080);
        assert(r.w == 1080);
        assert(r.x == 420);
        assert((r.x & 1) == 0 && (r.w & 1) == 0);

        /* 21:9 ultrawide (2560x1080) -> square icon: crops left/right to 1080x1080 */
        ck_video_compute_aspect_fill_crop(2560, 1080, 1, 1, s, s, &r);
        assert(r.y == 0 && r.h == 1080);
        assert(r.w == 1080);
        assert(r.x == 740);

        /* 9:16 vertical video (1080x1920) -> square icon: crops top/bottom to 1080x1080 */
        ck_video_compute_aspect_fill_crop(1080, 1920, 1, 1, s, s, &r);
        assert(r.x == 0 && r.w == 1080);
        assert(r.h == 1080);
        assert(r.y == 420);
        assert((r.y & 1) == 0 && (r.h & 1) == 0);

        /* Anamorphic PAL 16:9 (720x576, SAR 64:45 => DAR 1024x576) -> square icon */
        ck_video_compute_aspect_fill_crop(720, 576, 64, 45, s, s, &r);
        assert(r.y == 0 && r.h == 576);
        assert(r.w >= 404 && r.w <= 406);
        assert((r.x & 1) == 0 && (r.w & 1) == 0);
        assert(r.x + r.w <= 720);
    }

    /* Viewport letterbox & stretch checks */
    CkVideoRect vp;
    ck_video_compute_viewport_rect(1920, 1080, 1, 1, CK_VIDEO_ASPECT_AUTO, 800, 600, &vp);
    assert(vp.x == 0 && vp.w == 800);
    assert(vp.h == 450 && vp.y == 75);

    ck_video_compute_viewport_rect(1920, 1080, 1, 1, CK_VIDEO_ASPECT_STRETCH, 800, 600, &vp);
    assert(vp.x == 0 && vp.y == 0 && vp.w == 800 && vp.h == 600);
}

static void test_subtitles_and_videos_dir(const char *tmp_dir)
{
    const char *srt_sample =
        "1\r\n"
        "00:00:01,000 --> 00:00:03,500\r\n"
        "<i>Hello</i> CK Core Video!\r\n"
        "\r\n"
        "2\r\n"
        "00:00:04,000 --> 00:00:06,250\r\n"
        "{\\an8}Second line of dialogue\r\n";

    CkSubtitleTrack trk;
    ck_video_subtitles_init(&trk);
    assert(ck_video_subtitles_parse_memory(&trk, srt_sample, strlen(srt_sample)));
    assert(trk.count == 2);
    assert(ck_video_subtitles_lookup(&trk, 500000) == NULL);
    const char *c1 = ck_video_subtitles_lookup(&trk, 2000000);
    assert(c1 && strcmp(c1, "Hello CK Core Video!") == 0);
    const char *c2 = ck_video_subtitles_lookup(&trk, 5000000);
    assert(c2 && strcmp(c2, "Second line of dialogue") == 0);
    ck_video_subtitles_free(&trk);

    const char *vtt_sample =
        "WEBVTT\n\n"
        "00:00.500 --> 00:02.000\n"
        "WebVTT caption check\n";
    ck_video_subtitles_init(&trk);
    assert(ck_video_subtitles_parse_memory(&trk, vtt_sample, strlen(vtt_sample)));
    assert(trk.count == 1);
    const char *cv = ck_video_subtitles_lookup(&trk, 1000000);
    assert(cv && strcmp(cv, "WebVTT caption check") == 0);
    ck_video_subtitles_free(&trk);

    char custom_vid_dir[512];
    snprintf(custom_vid_dir, sizeof(custom_vid_dir), "%s/VideosTest", tmp_dir);
    setenv("XDG_VIDEOS_DIR", custom_vid_dir, 1);
    char resolved[512];
    ck_video_resolve_videos_dir(resolved, sizeof(resolved));
    assert(strcmp(resolved, custom_vid_dir) == 0);
    unsetenv("XDG_VIDEOS_DIR");
}

static bool progress_counter_cb(void *ud, int done, int total)
{
    int *last_done = (int *)ud;
    assert(total == CK_PLASMA_RENDERER_TIME_STEPS);
    assert(done >= *last_done);
    *last_done = done;
    return true;
}

static int edge_max_luma_sum(const uint8_t *bgra, int stride, int dim, int edge_id)
{
    int best = 0;
    for (int i = 0; i < dim; ++i) {
        int x = (edge_id == 2) ? 0 : (edge_id == 3) ? (dim - 1) : i;
        int y = (edge_id == 0) ? 0 : (edge_id == 1) ? (dim - 1) : i;
        const uint8_t *p = bgra + y * stride + x * 4;
        /* Verify sws_scale wrote opaque alpha (0xFF) over 0xAA sentinel on every edge pixel */
        assert(p[3] == 0xFF);
        int s = (int)p[0] + (int)p[1] + (int)p[2];
        if (s > best) best = s;
    }
    return best;
}

static void test_encode_and_playback_engine(const char *tmp_dir)
{
    setenv("CK_VIDEO_FORCE_HEADLESS", "1", 1);

    char mp4_path[512];
    snprintf(mp4_path, sizeof(mp4_path), "%s/plasma_unit_320x180.mp4", tmp_dir);
    unlink(mp4_path);

    int last_done = 0;
    char err[256] = {0};
    bool ok = ck_plasma_encode_demo_mp4(320, 180, "UnitTest", mp4_path,
                                        progress_counter_cb, &last_done,
                                        err, sizeof(err));
    if (!ok) {
        fprintf(stderr, "ck_plasma_encode_demo_mp4 failed: %s\n", err);
    }
    assert(ok);
    assert(last_done == CK_PLASMA_RENDERER_TIME_STEPS);

    struct stat st;
    assert(stat(mp4_path, &st) == 0 && st.st_size > 4096);

    /* Write an external .srt sidecar to verify engine subtitle integration */
    char srt_path[512];
    snprintf(srt_path, sizeof(srt_path), "%s/plasma_unit_320x180.srt", tmp_dir);
    FILE *sf = fopen(srt_path, "wb");
    assert(sf != NULL);
    fputs("1\n00:00:00,000 --> 00:00:07,900\nSeamless Plasma Loop\n", sf);
    fclose(sf);

    CkVideoEngine *eng = ck_video_engine_create();
    assert(eng != NULL);

    assert(ck_video_engine_open(eng, mp4_path, false, err, sizeof(err)));

    CkVideoMediaInfo info;
    ck_video_engine_get_media_info(eng, &info);
    assert(info.has_media);
    assert(info.has_video);
    assert(info.has_audio);
    assert(info.width == 320 && info.height == 180);
    assert(fabs(info.fps - 30.0) < 0.5);
    assert(info.duration_us >= 7800000LL && info.duration_us <= 8200000LL);
    assert(info.has_external_subtitles);

    /* Wait briefly for decode thread to prime the initial video frame */
    CkVideoLiveState live = {0};
    for (int tries = 0; tries < 60; ++tries) {
        ck_video_engine_tick(eng, &live);
        if (live.frame_seq > 0) break;
        sleep_ms(10);
    }
    assert(live.frame_seq > 0);
    assert(strcmp(live.subtitle_text, "Seamless Plasma Loop") == 0);

    /* Render full-bleed center-cropped 48x48 and 96x96 icons and verify all 4 edges are filled */
    const int icon_dims[2] = { 48, 96 };
    for (int d = 0; d < 2; ++d) {
        int dim = icon_dims[d];
        int stride = dim * 4;
        uint8_t *icon_buf = malloc((size_t)dim * (size_t)stride);
        assert(icon_buf != NULL);
        memset(icon_buf, 0xAA, (size_t)dim * (size_t)stride);
        assert(ck_video_engine_render_bgra(eng, icon_buf, stride, dim, dim, true));
        /* Top, bottom, left, and right 1px edges must all be written and contain live video (no black bars) */
        for (int edge = 0; edge < 4; ++edge) {
            assert(edge_max_luma_sum(icon_buf, stride, dim, edge) > 40);
        }
        free(icon_buf);
    }

    /* Capture RGBA snapshot */
    uint8_t *rgba = NULL;
    int cap_w = 0, cap_h = 0;
    assert(ck_video_engine_capture_rgba(eng, &rgba, &cap_w, &cap_h));
    assert(cap_w == 320 && cap_h == 180 && rgba != NULL);
    free(rgba);

    /* Step 1 frame while paused */
    uint64_t seq_before = live.frame_seq;
    ck_video_engine_step_frame(eng);
    for (int tries = 0; tries < 50; ++tries) {
        ck_video_engine_tick(eng, &live);
        if (live.frame_seq > seq_before) break;
        sleep_ms(10);
    }
    assert(live.frame_seq > seq_before);

    /* Seek near end with Loop enabled and verify playback wraps smoothly back near 0 */
    ck_video_engine_set_loop(eng, true);
    ck_video_engine_seek_us(eng, 7850000LL);
    ck_video_engine_play(eng);

    bool wrapped = false;
    for (int tries = 0; tries < 80; ++tries) {
        sleep_ms(15);
        ck_video_engine_tick(eng, &live);
        if (live.playing && live.position_us < 1500000LL && tries > 5) {
            wrapped = true;
            break;
        }
    }
    assert(wrapped);

    ck_video_engine_stop(eng);
    ck_video_engine_destroy(eng);
    unlink(mp4_path);
    unlink(srt_path);
}

int main(void)
{
    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !base_tmp[0]) base_tmp = "/var/tmp";

    char dir_tmpl[512];
    snprintf(dir_tmpl, sizeof(dir_tmpl), "%s/ck-video-test-XXXXXX", base_tmp);
    char *tmp_dir = mkdtemp(dir_tmpl);
    assert(tmp_dir != NULL);

    test_plasma_loop_periodicity();
    test_plasma_spherical_soundtrack();
    test_aspect_fill_icon_crop();
    test_subtitles_and_videos_dir(tmp_dir);
    test_encode_and_playback_engine(tmp_dir);

    rmdir(tmp_dir);
    printf("ck-video-test: all checks passed.\n");
    return 0;
}
