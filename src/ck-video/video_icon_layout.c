#define _POSIX_C_SOURCE 200809L

#include "video_icon_layout.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double effective_dar(int src_w, int src_h, int sar_num, int sar_den, CkVideoAspectMode mode)
{
    if (src_w <= 0 || src_h <= 0) return 16.0 / 9.0;
    if (mode == CK_VIDEO_ASPECT_16_9) return 16.0 / 9.0;
    if (mode == CK_VIDEO_ASPECT_4_3)  return 4.0 / 3.0;
    double sar = (sar_num > 0 && sar_den > 0) ? ((double)sar_num / (double)sar_den) : 1.0;
    if (sar < 0.05 || sar > 20.0) sar = 1.0;
    return ((double)src_w * sar) / (double)src_h;
}

void ck_video_compute_aspect_fill_crop(int src_w, int src_h,
                                       int sar_num, int sar_den,
                                       int icon_w, int icon_h,
                                       CkVideoRect *out_crop)
{
    if (!out_crop) return;
    if (src_w <= 0 || src_h <= 0 || icon_w <= 0 || icon_h <= 0) {
        out_crop->x = 0;
        out_crop->y = 0;
        out_crop->w = src_w > 0 ? src_w : 1;
        out_crop->h = src_h > 0 ? src_h : 1;
        return;
    }

    double sar = (sar_num > 0 && sar_den > 0) ? ((double)sar_num / (double)sar_den) : 1.0;
    if (sar < 0.05 || sar > 20.0) sar = 1.0;

    double src_dar = ((double)src_w * sar) / (double)src_h;
    double dst_dar = (double)icon_w / (double)icon_h;

    int cx = 0, cy = 0, cw = src_w, ch = src_h;

    if (src_dar > dst_dar * 1.002) {
        /* Source is wider than icon: crop left and right symmetrically */
        cw = (int)llround(((double)src_h * dst_dar) / sar);
        if (cw > src_w) cw = src_w;
        if (src_w >= 4) {
            cw &= ~1;
            if (cw < 2) cw = 2;
            cx = ((src_w - cw) / 2) & ~1;
        } else {
            if (cw < 1) cw = 1;
            cx = (src_w - cw) / 2;
        }
        if (src_h >= 4) ch = src_h & ~1;
    } else if (src_dar < dst_dar * 0.998) {
        /* Source is taller than icon: crop top and bottom symmetrically */
        ch = (int)llround(((double)src_w * sar) / dst_dar);
        if (ch > src_h) ch = src_h;
        if (src_h >= 4) {
            ch &= ~1;
            if (ch < 2) ch = 2;
            cy = ((src_h - ch) / 2) & ~1;
        } else {
            if (ch < 1) ch = 1;
            cy = (src_h - ch) / 2;
        }
        if (src_w >= 4) cw = src_w & ~1;
    } else {
        if (src_w >= 4) cw = src_w & ~1;
        if (src_h >= 4) ch = src_h & ~1;
    }

    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx + cw > src_w) cw = src_w - cx;
    if (cy + ch > src_h) ch = src_h - cy;
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;

    out_crop->x = cx;
    out_crop->y = cy;
    out_crop->w = cw;
    out_crop->h = ch;
}

void ck_video_compute_viewport_rect(int src_w, int src_h,
                                    int sar_num, int sar_den,
                                    CkVideoAspectMode aspect_mode,
                                    int canvas_w, int canvas_h,
                                    CkVideoRect *out_dst)
{
    if (!out_dst) return;
    if (canvas_w <= 0 || canvas_h <= 0) {
        out_dst->x = 0;
        out_dst->y = 0;
        out_dst->w = 1;
        out_dst->h = 1;
        return;
    }
    if (aspect_mode == CK_VIDEO_ASPECT_STRETCH || src_w <= 0 || src_h <= 0) {
        out_dst->x = 0;
        out_dst->y = 0;
        out_dst->w = canvas_w;
        out_dst->h = canvas_h;
        return;
    }

    double dar = effective_dar(src_w, src_h, sar_num, sar_den, aspect_mode);
    double can_ar = (double)canvas_w / (double)canvas_h;

    int dw = canvas_w;
    int dh = canvas_h;
    if (can_ar > dar) {
        /* Pillarbox (bars left/right) */
        dh = canvas_h;
        dw = (int)llround((double)dh * dar);
        if (dw > canvas_w) dw = canvas_w;
    } else {
        /* Letterbox (bars top/bottom) */
        dw = canvas_w;
        dh = (int)llround((double)dw / dar);
        if (dh > canvas_h) dh = canvas_h;
    }
    if (dw < 2) dw = (canvas_w >= 2) ? 2 : 1;
    if (dh < 2) dh = (canvas_h >= 2) ? 2 : 1;

    out_dst->w = dw;
    out_dst->h = dh;
    out_dst->x = (canvas_w - dw) / 2;
    out_dst->y = (canvas_h - dh) / 2;
}

void ck_video_compute_display_size(int src_w, int src_h,
                                   int sar_num, int sar_den,
                                   CkVideoAspectMode aspect_mode,
                                   int *out_disp_w, int *out_disp_h)
{
    int w = (src_w > 0) ? src_w : 640;
    int h = (src_h > 0) ? src_h : 360;
    if (aspect_mode != CK_VIDEO_ASPECT_STRETCH && src_w > 0 && src_h > 0) {
        double dar = effective_dar(src_w, src_h, sar_num, sar_den, aspect_mode);
        w = (int)llround((double)h * dar);
    }
    if (w < 64) w = 64;
    if (h < 48) h = 48;
    if (out_disp_w) *out_disp_w = w;
    if (out_disp_h) *out_disp_h = h;
}

/* ---------- Subtitle Parsing (.srt / .vtt / ASS / text) ---------- */

void ck_video_subtitles_init(CkSubtitleTrack *trk)
{
    if (!trk) return;
    memset(trk, 0, sizeof(*trk));
}

void ck_video_subtitles_free(CkSubtitleTrack *trk)
{
    if (!trk) return;
    free(trk->cues);
    memset(trk, 0, sizeof(*trk));
}

static void clean_subtitle_text(const char *raw, char *out, size_t out_len)
{
    if (!out || out_len == 0) return;
    out[0] = '\0';
    if (!raw) return;

    /* If ASS Dialogue line ("Dialogue: ...,Text" or "ReadOrder,Layer,Style,Name,MarginL,R,V,Effect,Text"),
     * check if this is an ASS packet with 8 commas before text */
    const char *p = raw;
    if (strncmp(p, "Dialogue:", 9) == 0) {
        int commas = 0;
        const char *scan = p + 9;
        while (*scan && commas < 9) {
            if (*scan == ',') commas++;
            scan++;
        }
        if (commas == 9) p = scan;
    }

    size_t j = 0;
    bool in_html = false;
    bool in_ass = false;
    while (*p && j + 1 < out_len) {
        if (*p == '{' && *(p + 1) == '\\') {
            in_ass = true;
            p++;
            continue;
        }
        if (in_ass) {
            if (*p == '}') in_ass = false;
            p++;
            continue;
        }
        if (*p == '<' && (isalpha((unsigned char)*(p + 1)) || *(p + 1) == '/')) {
            in_html = true;
            p++;
            continue;
        }
        if (in_html) {
            if (*p == '>') in_html = false;
            p++;
            continue;
        }
        if (*p == '\\' && (*(p + 1) == 'N' || *(p + 1) == 'n')) {
            out[j++] = '\n';
            p += 2;
            continue;
        }
        if (*p == '\r') {
            p++;
            continue;
        }
        out[j++] = *p++;
    }
    while (j > 0 && (out[j - 1] == '\n' || out[j - 1] == ' ' || out[j - 1] == '\t')) {
        j--;
    }
    out[j] = '\0';
}

bool ck_video_subtitles_add_cue(CkSubtitleTrack *trk, int64_t start_us, int64_t end_us, const char *raw_text)
{
    if (!trk || !raw_text || end_us <= start_us) return false;

    char cleaned[384];
    clean_subtitle_text(raw_text, cleaned, sizeof(cleaned));
    if (!cleaned[0]) return false;

    if (trk->count >= trk->cap) {
        size_t next_cap = trk->cap == 0 ? 64 : trk->cap * 2;
        CkSubtitleCue *next = realloc(trk->cues, next_cap * sizeof(CkSubtitleCue));
        if (!next) return false;
        trk->cues = next;
        trk->cap = next_cap;
    }

    /* Insert keeping start_us sorted */
    size_t pos = trk->count;
    while (pos > 0 && trk->cues[pos - 1].start_us > start_us) {
        trk->cues[pos] = trk->cues[pos - 1];
        pos--;
    }
    trk->cues[pos].start_us = start_us;
    trk->cues[pos].end_us = end_us;
    snprintf(trk->cues[pos].text, sizeof(trk->cues[pos].text), "%s", cleaned);
    trk->count++;
    return true;
}

static bool parse_timestamp_us(const char *s, const char **out_after, int64_t *out_us)
{
    while (*s == ' ' || *s == '\t') s++;
    const char *p = s;
    long a = 0, b = 0, c = 0, ms = 0;
    char *end = NULL;

    a = strtol(p, &end, 10);
    if (end == p || *end != ':') return false;
    p = end + 1;

    b = strtol(p, &end, 10);
    if (end == p) return false;

    long hours = 0, mins = 0, secs = 0;
    if (*end == ':') {
        p = end + 1;
        c = strtol(p, &end, 10);
        if (end == p) return false;
        hours = a;
        mins = b;
        secs = c;
    } else {
        /* WebVTT short MM:SS.mmm form */
        mins = a;
        secs = b;
    }

    if (*end == ',' || *end == '.') {
        p = end + 1;
        int digits = 0;
        while (isdigit((unsigned char)*p) && digits < 3) {
            ms = ms * 10 + (*p - '0');
            p++;
            digits++;
        }
        while (digits < 3) {
            ms *= 10;
            digits++;
        }
        while (isdigit((unsigned char)*p)) p++;
        end = (char *)p;
    }

    *out_us = (((int64_t)hours * 3600LL + (int64_t)mins * 60LL + (int64_t)secs) * 1000LL + (int64_t)ms) * 1000LL;
    if (out_after) *out_after = end;
    return true;
}

bool ck_video_subtitles_parse_memory(CkSubtitleTrack *trk, const char *data, size_t len)
{
    if (!trk || !data) return false;
    ck_video_subtitles_free(trk);

    const char *cur = data;
    const char *end = data + len;

    /* Skip UTF-8 BOM if present */
    if (len >= 3 && (unsigned char)cur[0] == 0xEF &&
        (unsigned char)cur[1] == 0xBB && (unsigned char)cur[2] == 0xBF) {
        cur += 3;
    }

    while (cur < end) {
        /* Read one line */
        const char *nl = memchr(cur, '\n', (size_t)(end - cur));
        const char *line_end = nl ? nl : end;
        size_t l = (size_t)(line_end - cur);
        while (l > 0 && (cur[l - 1] == '\r' || cur[l - 1] == ' ' || cur[l - 1] == '\t')) l--;

        char line[512];
        size_t copy_l = l < sizeof(line) - 1 ? l : sizeof(line) - 1;
        memcpy(line, cur, copy_l);
        line[copy_l] = '\0';
        cur = nl ? (nl + 1) : end;

        const char *arrow = strstr(line, "-->");
        if (!arrow) continue;

        int64_t start_us = 0, stop_us = 0;
        const char *after = NULL;
        if (!parse_timestamp_us(line, &after, &start_us)) continue;
        if (!parse_timestamp_us(arrow + 3, &after, &stop_us)) continue;

        /* Accumulate text lines until blank line or EOF */
        char text_buf[512] = {0};
        size_t tlen = 0;
        while (cur < end) {
            const char *line_start = cur;
            const char *tnl = memchr(cur, '\n', (size_t)(end - cur));
            const char *tle = tnl ? tnl : end;
            size_t tl = (size_t)(tle - line_start);
            while (tl > 0 && line_start[tl - 1] == '\r') tl--;
            cur = tnl ? (tnl + 1) : end;

            /* Blank line ends cue */
            size_t nonws = 0;
            for (size_t i = 0; i < tl; ++i) {
                if (!isspace((unsigned char)line_start[i])) {
                    nonws++;
                }
            }
            if (tl == 0 || nonws == 0) break;

            if (tlen > 0 && tlen + 1 < sizeof(text_buf)) {
                text_buf[tlen++] = '\n';
            }
            size_t avail = sizeof(text_buf) - 1 - tlen;
            size_t add = tl < avail ? tl : avail;
            memcpy(text_buf + tlen, line_start, add);
            tlen += add;
            text_buf[tlen] = '\0';
        }

        if (tlen > 0) {
            ck_video_subtitles_add_cue(trk, start_us, stop_us, text_buf);
        }
    }

    return trk->count > 0;
}

bool ck_video_subtitles_load_file(CkSubtitleTrack *trk, const char *path)
{
    if (!trk || !path || !path[0]) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long sz = ftell(fp);
    if (sz <= 0 || sz > 4 * 1024 * 1024L) {
        fclose(fp);
        return false;
    }
    rewind(fp);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return false;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[got] = '\0';
    bool ok = ck_video_subtitles_parse_memory(trk, buf, got);
    free(buf);
    return ok;
}

const char *ck_video_subtitles_lookup(const CkSubtitleTrack *trk, int64_t pts_us)
{
    if (!trk || trk->count == 0) return NULL;
    const char *match = NULL;
    for (size_t i = 0; i < trk->count; ++i) {
        if (trk->cues[i].start_us > pts_us) break;
        if (pts_us >= trk->cues[i].start_us && pts_us < trk->cues[i].end_us) {
            match = trk->cues[i].text;
        }
    }
    return match;
}

/* ---------- XDG Videos Directory Resolution ---------- */

void ck_video_resolve_videos_dir(char *out_dir, size_t out_len)
{
    if (!out_dir || out_len == 0) return;
    out_dir[0] = '\0';

    const char *env_vid = getenv("XDG_VIDEOS_DIR");
    if (env_vid && env_vid[0] == '/') {
        snprintf(out_dir, out_len, "%s", env_vid);
        return;
    }

    const char *home = getenv("HOME");
    if (!home || !home[0]) home = ".";

    const char *xdg_cfg = getenv("XDG_CONFIG_HOME");
    char dirs_file[1024];
    if (xdg_cfg && xdg_cfg[0]) {
        snprintf(dirs_file, sizeof(dirs_file), "%s/user-dirs.dirs", xdg_cfg);
    } else {
        snprintf(dirs_file, sizeof(dirs_file), "%s/.config/user-dirs.dirs", home);
    }

    FILE *fp = fopen(dirs_file, "r");
    if (fp) {
        char line[1024];
        while (fgets(line, sizeof(line), fp)) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "XDG_VIDEOS_DIR=", 15) == 0) {
                p += 15;
                if (*p == '"') p++;
                char *end = strpbrk(p, "\"\r\n");
                if (end) *end = '\0';
                if (strncmp(p, "$HOME/", 6) == 0) {
                    snprintf(out_dir, out_len, "%s/%s", home, p + 6);
                    fclose(fp);
                    return;
                } else if (p[0] == '/') {
                    snprintf(out_dir, out_len, "%s", p);
                    fclose(fp);
                    return;
                }
            }
        }
        fclose(fp);
    }

    snprintf(out_dir, out_len, "%s/Videos", home);
}
