#include "midi_icon_layout.h"

#include <string.h>

void ck_midi_compute_icon_layout(int icon_w, int icon_h, CkMidiIconLayout *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (icon_w < 24) icon_w = 24;
    if (icon_h < 24) icon_h = 24;

    out->width = icon_w;
    out->height = icon_h;
    out->margin = (icon_w >= 64) ? 5 : ((icon_w >= 48) ? 4 : 2);

    if (icon_w >= 80) {
        out->digit_scale = 3;
        out->bar_count = 8;
        out->segment_h = 3;
        out->segment_gap = 2;
    } else if (icon_w >= 60) {
        out->digit_scale = 2;
        out->bar_count = 8;
        out->segment_h = 2;
        out->segment_gap = 1;
    } else if (icon_w >= 44) {
        out->digit_scale = 2;
        out->bar_count = 6;
        out->segment_h = 2;
        out->segment_gap = 1;
    } else {
        out->digit_scale = 1;
        out->bar_count = 4;
        out->segment_h = 2;
        out->segment_gap = 1;
    }

    int digit_h = 5 * out->digit_scale;
    out->header_y = out->margin;
    out->header_h = digit_h + 2 * out->digit_scale + 2;

    int gap_after_header = (icon_h >= 64) ? 4 : 2;
    out->bars_top = out->header_y + out->header_h + gap_after_header;
    out->bars_height = icon_h - out->bars_top - out->margin;
    if (out->bars_height < 6) {
        out->bars_height = 6;
    }

    int avail_w = icon_w - 2 * out->margin;
    out->bar_gap = (icon_w >= 64) ? 2 : 1;
    out->bar_width = (avail_w - (out->bar_count - 1) * out->bar_gap) / out->bar_count;
    if (out->bar_width < 2) {
        out->bar_width = 2;
        out->bar_gap = 1;
    }
}

void ck_midi_fold_channel_bars(const unsigned char ch_levels[16], int bar_count, int out_pct[8])
{
    if (!out_pct || bar_count <= 0) return;
    if (bar_count > 8) bar_count = 8;
    for (int b = 0; b < bar_count; ++b) {
        out_pct[b] = 0;
    }
    if (!ch_levels) return;

    for (int ch = 0; ch < 16; ++ch) {
        int b = (ch * bar_count) / 16;
        if (b >= bar_count) b = bar_count - 1;
        int pct = ((int)ch_levels[ch] * 100 + 63) / 127;
        if (pct > 100) pct = 100;
        if (pct > out_pct[b]) {
            out_pct[b] = pct;
        }
    }
}
