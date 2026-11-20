#ifndef CK_AUDIO_ICON_LAYOUT_H
#define CK_AUDIO_ICON_LAYOUT_H

#include <stdint.h>

typedef struct {
    int width;
    int height;
    int margin;
    int header_y;
    int header_h;
    int digit_scale;
    int bars_top;
    int bars_height;
    int bar_count;
    int bar_width;
    int bar_gap;
    int segment_h;
    int segment_gap;
} CkAudioIconLayout;

void ck_audio_compute_icon_layout(int w, int h, CkAudioIconLayout *out);

/* Fold 16 spectrum bands (0..100) into N icon bars (1..8) */
void ck_audio_fold_spectrum_bars(const uint8_t spec16[16], const uint8_t peaks16[16],
                                 int bar_count, int out_bars[], int out_peaks[]);

#endif /* CK_AUDIO_ICON_LAYOUT_H */
