#include "audio_icon_layout.h"

#include <string.h>

void ck_audio_compute_icon_layout(int w, int h, CkAudioIconLayout *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (w < 16) w = 16;
    if (h < 16) h = 16;
    out->width = w;
    out->height = h;

    if (w >= 90) {
        out->margin = 4;
        out->digit_scale = 3;
        out->bar_count = 8;
        out->bar_gap = 2;
        out->segment_h = 4;
        out->segment_gap = 2;
    } else if (w >= 60) {
        out->margin = 3;
        out->digit_scale = 2;
        out->bar_count = 8;
        out->bar_gap = 2;
        out->segment_h = 3;
        out->segment_gap = 1;
    } else if (w >= 44) {
        out->margin = 3;
        out->digit_scale = 2;
        out->bar_count = 8;
        out->bar_gap = 1;
        out->segment_h = 2;
        out->segment_gap = 1;
    } else {
        out->margin = 2;
        out->digit_scale = 1;
        out->bar_count = 6;
        out->bar_gap = 1;
        out->segment_h = 2;
        out->segment_gap = 1;
    }

    int digit_h = 5 * out->digit_scale;
    out->header_y = out->margin;
    out->header_h = digit_h + (w >= 60 ? 6 : 4);
    out->bars_top = out->header_y + out->header_h + (w >= 60 ? 3 : 2);
    out->bars_height = h - out->bars_top - out->margin;
    if (out->bars_height < 6) out->bars_height = 6;

    int inner_w = w - 2 * out->margin;
    int bw = (inner_w - (out->bar_count - 1) * out->bar_gap) / out->bar_count;
    if (bw < 2) bw = 2;
    out->bar_width = bw;
}

void ck_audio_fold_spectrum_bars(const uint8_t spec16[16], const uint8_t peaks16[16],
                                 int bar_count, int out_bars[], int out_peaks[])
{
    if (!spec16 || !out_bars || bar_count <= 0) return;
    if (bar_count > 8) bar_count = 8;

    for (int b = 0; b < bar_count; ++b) {
        int start = (b * 16) / bar_count;
        int end = ((b + 1) * 16) / bar_count;
        if (end <= start) end = start + 1;
        int max_v = 0;
        int max_p = 0;
        for (int i = start; i < end && i < 16; ++i) {
            if ((int)spec16[i] > max_v) max_v = (int)spec16[i];
            if (peaks16 && (int)peaks16[i] > max_p) max_p = (int)peaks16[i];
        }
        out_bars[b] = max_v;
        if (out_peaks) out_peaks[b] = max_p;
    }
}
