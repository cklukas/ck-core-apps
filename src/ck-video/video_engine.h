#ifndef CK_VIDEO_ENGINE_H
#define CK_VIDEO_ENGINE_H

#include "video_icon_layout.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CK_VIDEO_MAX_TRACKS 16

typedef struct {
    int stream_index;
    char label[128]; /* e.g. "Track 1: English (aac, Stereo, 48000 Hz)" */
} CkVideoTrackDesc;

typedef struct {
    bool has_media;
    bool has_video;
    bool has_audio;
    char filepath[1024];
    char title[256];
    char container_name[64];
    char video_codec[64];
    char pix_fmt_name[32];
    char audio_codec[64];
    int width;
    int height;
    int sar_num;
    int sar_den;
    double fps;
    int64_t duration_us;
    int64_t bit_rate;
    int audio_sample_rate;
    int audio_channels;

    int audio_track_count;
    int active_audio_track; /* 0..audio_track_count-1, or -1 for mute/none */
    CkVideoTrackDesc audio_tracks[CK_VIDEO_MAX_TRACKS];

    int subtitle_track_count;
    int active_subtitle_track; /* -1 = Off, 0..subtitle_track_count-1 = embedded, 100 = external file */
    CkVideoTrackDesc subtitle_tracks[CK_VIDEO_MAX_TRACKS];
    bool has_external_subtitles;
    char external_sub_path[1024];
} CkVideoMediaInfo;

typedef struct {
    bool has_media;
    bool playing;
    bool paused;
    bool loop;
    bool muted;
    int volume_percent;     /* 0..150 */
    double speed;           /* 0.25 .. 2.0 */
    int64_t position_us;
    int64_t duration_us;
    bool ab_start_set;
    bool ab_active;
    int64_t ab_start_us;
    int64_t ab_end_us;
    uint64_t frame_seq;     /* Increments whenever the presented video frame changes */
    char subtitle_text[384];
    char last_error[192];
} CkVideoLiveState;

typedef struct CkVideoEngine CkVideoEngine;

CkVideoEngine *ck_video_engine_create(void);
void ck_video_engine_destroy(CkVideoEngine *eng);

bool ck_video_engine_open(CkVideoEngine *eng, const char *path, bool autoplay,
                          char *err_buf, size_t err_len);
void ck_video_engine_close(CkVideoEngine *eng);

void ck_video_engine_get_media_info(CkVideoEngine *eng, CkVideoMediaInfo *out_info);

/* Advance presentation clock & pop due video frame; call from UI timer (~15 ms) */
uint64_t ck_video_engine_tick(CkVideoEngine *eng, CkVideoLiveState *out_state);
void ck_video_engine_get_state(CkVideoEngine *eng, CkVideoLiveState *out_state);

/* Transport & playback controls */
bool ck_video_engine_play(CkVideoEngine *eng);
void ck_video_engine_pause(CkVideoEngine *eng, bool pause_on);
void ck_video_engine_toggle_pause(CkVideoEngine *eng);
void ck_video_engine_stop(CkVideoEngine *eng);
void ck_video_engine_seek_us(CkVideoEngine *eng, int64_t target_us);
void ck_video_engine_step_frame(CkVideoEngine *eng);

void ck_video_engine_set_loop(CkVideoEngine *eng, bool loop_on);
void ck_video_engine_set_speed(CkVideoEngine *eng, double speed);
void ck_video_engine_set_volume(CkVideoEngine *eng, int volume_pct);
void ck_video_engine_set_muted(CkVideoEngine *eng, bool muted);

/* A-B repeat controls */
void ck_video_engine_set_ab_point(CkVideoEngine *eng);
void ck_video_engine_clear_ab(CkVideoEngine *eng);

/* Audio & subtitle track selection */
void ck_video_engine_select_audio_track(CkVideoEngine *eng, int track_idx);
void ck_video_engine_select_subtitle_track(CkVideoEngine *eng, int track_idx);
bool ck_video_engine_load_external_subtitles(CkVideoEngine *eng, const char *sub_path);

/* Render currently presented frame as 32-bit BGRA (B,G,R,X in little-endian memory,
 * matching standard 24/32-bit X11 TrueColor Red=0xFF0000 Green=0x00FF00 Blue=0x0000FF).
 * When center_crop_fill is true, crops source aspect-fill so (dst_w x dst_h) is filled 100% edge-to-edge. */
bool ck_video_engine_render_bgra(CkVideoEngine *eng,
                                 uint8_t *dst_bgra, int dst_stride,
                                 int dst_w, int dst_h,
                                 bool center_crop_fill);

/* Capture current frame at native display dimensions as RGBA (caller frees *out_rgba) */
bool ck_video_engine_capture_rgba(CkVideoEngine *eng,
                                  uint8_t **out_rgba, int *out_w, int *out_h);

#endif /* CK_VIDEO_ENGINE_H */
