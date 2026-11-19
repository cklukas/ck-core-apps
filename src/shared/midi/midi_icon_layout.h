#ifndef CK_MIDI_ICON_LAYOUT_H
#define CK_MIDI_ICON_LAYOUT_H

#include <stdbool.h>

typedef struct {
    int width;
    int height;
    int margin;
    int header_y;
    int header_h;      /* 7-segment MM:SS digital band height */
    int digit_scale;   /* Pixel scale of 3x5 / 4x7 pixel digits */
    int bar_count;     /* 4 bars at 32x32, 6 at 48x48, 8 at 64x64/96x96 */
    int bars_top;
    int bars_height;
    int bar_width;
    int bar_gap;
    int segment_h;
    int segment_gap;
} CkMidiIconLayout;

void ck_midi_compute_icon_layout(int icon_w, int icon_h, CkMidiIconLayout *out);

/* Fold 16 MIDI channel levels (0..127) into N display bars (0..100%) */
void ck_midi_fold_channel_bars(const unsigned char ch_levels[16], int bar_count, int out_pct[8]);

#endif /* CK_MIDI_ICON_LAYOUT_H */
