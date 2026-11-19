#ifndef CK_VIDEO_ICON_LAYOUT_H
#define CK_VIDEO_ICON_LAYOUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    CK_VIDEO_ASPECT_AUTO    = 0, /* Native Display Aspect Ratio (width * SAR : height) */
    CK_VIDEO_ASPECT_16_9    = 1,
    CK_VIDEO_ASPECT_4_3     = 2,
    CK_VIDEO_ASPECT_STRETCH = 3  /* Fill entire viewport */
} CkVideoAspectMode;

typedef struct {
    int x;
    int y;
    int w;
    int h;
} CkVideoRect;

typedef struct {
    int64_t start_us;
    int64_t end_us;
    char text[384];
} CkSubtitleCue;

typedef struct {
    CkSubtitleCue *cues;
    size_t count;
    size_t cap;
} CkSubtitleTrack;

/* Compute even-aligned source center-crop rectangle so scaling (x,y,w,h) -> (icon_w,icon_h)
 * fills 100% of the desktop icon edge-to-edge without aspect distortion or black bars. */
void ck_video_compute_aspect_fill_crop(int src_w, int src_h,
                                       int sar_num, int sar_den,
                                       int icon_w, int icon_h,
                                       CkVideoRect *out_crop);

/* Compute main viewport destination rectangle (letterbox / pillarbox / stretch) */
void ck_video_compute_viewport_rect(int src_w, int src_h,
                                    int sar_num, int sar_den,
                                    CkVideoAspectMode aspect_mode,
                                    int canvas_w, int canvas_h,
                                    CkVideoRect *out_dst);

/* Compute natural display size (100% zoom) honoring SAR */
void ck_video_compute_display_size(int src_w, int src_h,
                                   int sar_num, int sar_den,
                                   CkVideoAspectMode aspect_mode,
                                   int *out_disp_w, int *out_disp_h);

/* Subtitle cue list helpers (.srt, .vtt, and embedded text cues) */
void ck_video_subtitles_init(CkSubtitleTrack *trk);
void ck_video_subtitles_free(CkSubtitleTrack *trk);
bool ck_video_subtitles_add_cue(CkSubtitleTrack *trk, int64_t start_us, int64_t end_us, const char *raw_text);
bool ck_video_subtitles_parse_memory(CkSubtitleTrack *trk, const char *data, size_t len);
bool ck_video_subtitles_load_file(CkSubtitleTrack *trk, const char *path);
const char *ck_video_subtitles_lookup(const CkSubtitleTrack *trk, int64_t pts_us);

/* Resolve user's Videos directory ($XDG_VIDEOS_DIR -> ~/.config/user-dirs.dirs -> ~/Videos) */
void ck_video_resolve_videos_dir(char *out_dir, size_t out_len);

#endif /* CK_VIDEO_ICON_LAYOUT_H */
