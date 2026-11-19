#ifndef CK_PLASMA_VIDEO_GEN_H
#define CK_PLASMA_VIDEO_GEN_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    CK_PLASMA_PRESET_720P  = 0, /* 1280x720  HD */
    CK_PLASMA_PRESET_1080P = 1, /* 1920x1080 Full HD */
    CK_PLASMA_PRESET_1440P = 2, /* 2560x1440 QHD */
    CK_PLASMA_PRESET_4K    = 3  /* 3840x2160 4K UHD */
} CkPlasmaVideoPreset;

typedef struct {
    CkPlasmaVideoPreset preset;
    const char *slug;       /* "720p", "1080p", "1440p", "4k" */
    const char *menu_label; /* "1080p Full HD (1920x1080)" */
    int width;
    int height;
    int fps;
    int total_frames;       /* 240 frames = 1 exact C1-continuous plasma loop (8.000 s) */
} CkPlasmaPresetInfo;

/* Return false from callback to abort encoding cleanly */
typedef bool (*CkPlasmaProgressFn)(void *user_data, int done_frames, int total_frames);

const CkPlasmaPresetInfo *ck_plasma_get_preset_info(CkPlasmaVideoPreset preset);

/* Build target path "<videos_dir>/ck-plasma-demo-<slug>.mp4" */
void ck_plasma_get_demo_video_path(CkPlasmaVideoPreset preset, char *out_path, size_t out_len);

/* Return true if out_mp4_path exists and carries the current Atmospheric v2 soundtrack tag */
bool ck_plasma_demo_is_current(const char *mp4_path);

/* Synthesize an exact 1-loop (total_samples @ 48 kHz) stereo interleaved float [-1,1]
 * atmospheric spherical soundtrack modulated directly by the 8-iteration plasma wave field. */
void ck_plasma_synthesize_soundtrack(float *out_stereo_pcm, int total_samples);

/* Render and encode an exact width x height, 240-frame seamless Plasma MP4 to out_mp4_path */
bool ck_plasma_encode_demo_mp4(int width, int height,
                               const char *title_tag,
                               const char *out_mp4_path,
                               CkPlasmaProgressFn progress_cb,
                               void *user_data,
                               char *err_buf, size_t err_len);

#endif /* CK_PLASMA_VIDEO_GEN_H */
