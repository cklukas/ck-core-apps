#include "smf_parser.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SMF_FILE_BYTES (64u * 1024u * 1024u)
#define MAX_SMF_EVENTS     2000000u

static const char *GM_PATCH_NAMES[128] = {
    "Acoustic Grand Piano", "Bright Acoustic Piano", "Electric Grand Piano", "Honky-tonk Piano",
    "Electric Piano 1", "Electric Piano 2", "Harpsichord", "Clavinet",
    "Celesta", "Glockenspiel", "Music Box", "Vibraphone",
    "Marimba", "Xylophone", "Tubular Bells", "Dulcimer",
    "Drawbar Organ", "Percussive Organ", "Rock Organ", "Church Organ",
    "Reed Organ", "Accordion", "Harmonica", "Tango Accordion",
    "Acoustic Guitar (nylon)", "Acoustic Guitar (steel)", "Electric Guitar (jazz)", "Electric Guitar (clean)",
    "Electric Guitar (muted)", "Overdriven Guitar", "Distortion Guitar", "Guitar Harmonics",
    "Acoustic Bass", "Electric Bass (finger)", "Electric Bass (pick)", "Fretless Bass",
    "Slap Bass 1", "Slap Bass 2", "Synth Bass 1", "Synth Bass 2",
    "Violin", "Viola", "Cello", "Contrabass",
    "Tremolo Strings", "Pizzicato Strings", "Orchestral Harp", "Timpani",
    "String Ensemble 1", "String Ensemble 2", "SynthStrings 1", "SynthStrings 2",
    "Choir Aahs", "Voice Oohs", "Synth Voice", "Orchestra Hit",
    "Trumpet", "Trombone", "Tuba", "Muted Trumpet",
    "French Horn", "Brass Section", "SynthBrass 1", "SynthBrass 2",
    "Soprano Sax", "Alto Sax", "Tenor Sax", "Baritone Sax",
    "Oboe", "English Horn", "Bassoon", "Clarinet",
    "Piccolo", "Flute", "Recorder", "Pan Flute",
    "Blown Bottle", "Shakuhachi", "Whistle", "Ocarina",
    "Lead 1 (square)", "Lead 2 (sawtooth)", "Lead 3 (calliope)", "Lead 4 (chiff)",
    "Lead 5 (charang)", "Lead 6 (voice)", "Lead 7 (fifths)", "Lead 8 (bass + lead)",
    "Pad 1 (new age)", "Pad 2 (warm)", "Pad 3 (polysynth)", "Pad 4 (choir)",
    "Pad 5 (bowed)", "Pad 6 (metallic)", "Pad 7 (halo)", "Pad 8 (sweep)",
    "FX 1 (rain)", "FX 2 (soundtrack)", "FX 3 (crystal)", "FX 4 (atmosphere)",
    "FX 5 (brightness)", "FX 6 (goblins)", "FX 7 (echoes)", "FX 8 (sci-fi)",
    "Sitar", "Banjo", "Shamisen", "Koto",
    "Kalimba", "Bag pipe", "Fiddle", "Shanai",
    "Tinkle Bell", "Agogo", "Steel Drums", "Woodblock",
    "Taiko Drum", "Melodic Tom", "Synth Drum", "Reverse Cymbal",
    "Guitar Fret Noise", "Breath Noise", "Seashore", "Bird Tweet",
    "Telephone Ring", "Helicopter", "Applause", "Gunshot"
};

const char *ck_smf_gm_program_name(uint8_t program, bool is_drum_channel)
{
    if (is_drum_channel) {
        switch (program) {
            case 0:  return "Standard Drum Kit";
            case 8:  return "Room Drum Kit";
            case 16: return "Power Drum Kit";
            case 24: return "Electronic Drum Kit";
            case 25: return "TR-808 Drum Kit";
            case 32: return "Jazz Drum Kit";
            case 40: return "Brush Drum Kit";
            case 48: return "Orchestra Percussion";
            default: return "Percussion / Drums";
        }
    }
    return GM_PATCH_NAMES[program & 0x7Fu];
}

void ck_smf_free(CkSmfSong *song)
{
    if (!song) return;
    free(song->events);
    free(song->sysex_pool);
    free(song->texts);
    memset(song, 0, sizeof(*song));
}

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool read_vlq(const uint8_t *buf, size_t len, size_t *pos, uint32_t *out)
{
    uint32_t val = 0;
    for (int i = 0; i < 4; ++i) {
        if (*pos >= len) return false;
        uint8_t b = buf[(*pos)++];
        val = (val << 7) | (uint32_t)(b & 0x7Fu);
        if ((b & 0x80u) == 0) {
            *out = val;
            return true;
        }
    }
    return false;
}

static bool push_event(CkSmfSong *song, const CkMidiEvent *ev)
{
    if (song->event_count >= MAX_SMF_EVENTS) return false;
    if (song->event_count == song->event_cap) {
        size_t ncap = song->event_cap ? song->event_cap * 2u : 1024u;
        if (ncap > MAX_SMF_EVENTS) ncap = MAX_SMF_EVENTS;
        CkMidiEvent *nev = realloc(song->events, ncap * sizeof(CkMidiEvent));
        if (!nev) return false;
        song->events = nev;
        song->event_cap = ncap;
    }
    song->events[song->event_count++] = *ev;
    return true;
}

static bool append_sysex(CkSmfSong *song, uint8_t lead_byte, const uint8_t *payload,
                         size_t payload_len, uint32_t *out_off, uint32_t *out_len)
{
    size_t total = (lead_byte == 0xF0u ? 1u : 0u) + payload_len;
    if (total == 0 || song->sysex_len + total > 4u * 1024u * 1024u) return false;
    if (song->sysex_len + total > song->sysex_cap) {
        size_t ncap = song->sysex_cap ? song->sysex_cap * 2u : 512u;
        while (ncap < song->sysex_len + total) ncap *= 2u;
        uint8_t *np = realloc(song->sysex_pool, ncap);
        if (!np) return false;
        song->sysex_pool = np;
        song->sysex_cap = ncap;
    }
    *out_off = (uint32_t)song->sysex_len;
    if (lead_byte == 0xF0u) {
        song->sysex_pool[song->sysex_len++] = 0xF0u;
    }
    memcpy(song->sysex_pool + song->sysex_len, payload, payload_len);
    song->sysex_len += payload_len;
    *out_len = (uint32_t)total;
    return true;
}

static void sanitize_meta_string(const uint8_t *src, size_t len, char *dst, size_t dst_size)
{
    if (!dst || dst_size == 0) return;
    size_t out = 0;
    for (size_t i = 0; i < len && out + 1 < dst_size; ++i) {
        unsigned char c = src[i];
        if (c == '\r' || c == '\n' || c == '\t') {
            if (out > 0 && dst[out - 1] != ' ') dst[out++] = ' ';
        } else if (c >= 0x20u && c != 0x7Fu) {
            dst[out++] = (char)c;
        }
    }
    while (out > 0 && dst[out - 1] == ' ') out--;
    dst[out] = '\0';
}

static void push_text_event(CkSmfSong *song, uint64_t tick_stored_temporarily, const uint8_t *src, size_t len)
{
    if (song->text_count >= 4096u || len == 0) return;
    char clean[128];
    sanitize_meta_string(src, len, clean, sizeof(clean));
    if (!clean[0]) return;

    if (song->text_count == song->text_cap) {
        size_t ncap = song->text_cap ? song->text_cap * 2u : 64u;
        CkMidiTextEvent *nt = realloc(song->texts, ncap * sizeof(CkMidiTextEvent));
        if (!nt) return;
        song->texts = nt;
        song->text_cap = ncap;
    }
    CkMidiTextEvent *te = &song->texts[song->text_count++];
    te->time_us = tick_stored_temporarily; /* Converted from tick to us after tempo map */
    snprintf(te->text, sizeof(te->text), "%s", clean);
}

static int event_type_order(uint8_t type)
{
    /* At identical ticks: Tempo first, SysEx/Program/Control next, Note Off before Note On */
    switch ((CkMidiEventType)type) {
        case CK_MIDI_EV_TEMPO:            return 0;
        case CK_MIDI_EV_SYSEX:            return 1;
        case CK_MIDI_EV_CONTROL_CHANGE:   return 2;
        case CK_MIDI_EV_PROGRAM_CHANGE:   return 3;
        case CK_MIDI_EV_NOTE_OFF:         return 4;
        case CK_MIDI_EV_PITCH_BEND:       return 5;
        case CK_MIDI_EV_CHANNEL_PRESSURE: return 6;
        case CK_MIDI_EV_POLY_PRESSURE:    return 7;
        case CK_MIDI_EV_NOTE_ON:
        default:                          return 8;
    }
}

static int compare_events(const void *a, const void *b)
{
    const CkMidiEvent *ea = (const CkMidiEvent *)a;
    const CkMidiEvent *eb = (const CkMidiEvent *)b;
    if (ea->tick < eb->tick) return -1;
    if (ea->tick > eb->tick) return 1;
    int oa = event_type_order(ea->type);
    int ob = event_type_order(eb->type);
    if (oa != ob) return oa - ob;
    if (ea->track != eb->track) return (int)ea->track - (int)eb->track;
    return 0;
}

static bool unwrap_riff_rmid(const uint8_t **data_io, size_t *len_io)
{
    const uint8_t *d = *data_io;
    size_t len = *len_io;
    if (len < 20 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "RMID", 4) != 0) {
        return true; /* Not RIFF, proceed as raw SMF */
    }
    size_t pos = 12;
    while (pos + 8 <= len) {
        uint32_t csize = read_le32(d + pos + 4);
        if (pos + 8u + (size_t)csize > len) return false;
        if (memcmp(d + pos, "data", 4) == 0) {
            *data_io = d + pos + 8;
            *len_io = csize;
            return true;
        }
        size_t adv = 8u + (size_t)csize + (csize & 1u);
        if (adv > len - pos) break;
        pos += adv;
    }
    return false;
}

bool ck_smf_parse_memory(const uint8_t *data, size_t len, const char *fallback_title,
                         CkSmfSong *out_song, char *err_buf, size_t err_len)
{
    char dummy[128];
    if (!err_buf || err_len == 0) {
        err_buf = dummy;
        err_len = sizeof(dummy);
    }
    err_buf[0] = '\0';

    if (!out_song) return false;
    memset(out_song, 0, sizeof(*out_song));

    if (!data || len < 14) {
        snprintf(err_buf, err_len, "File is too small to be a Standard MIDI File");
        return false;
    }
    if (!unwrap_riff_rmid(&data, &len) || len < 14) {
        snprintf(err_buf, err_len, "Invalid RIFF RMID MIDI container");
        return false;
    }
    if (memcmp(data, "MThd", 4) != 0) {
        snprintf(err_buf, err_len, "Missing MThd MIDI header signature");
        return false;
    }

    uint32_t hdr_len = read_be32(data + 4);
    if (hdr_len < 6 || 8u + (size_t)hdr_len > len) {
        snprintf(err_buf, err_len, "Truncated or invalid MThd header length");
        return false;
    }

    uint16_t format = read_be16(data + 8);
    uint16_t ntrks = read_be16(data + 10);
    uint16_t division = read_be16(data + 12);
    if (format > 2 || ntrks == 0 || division == 0) {
        snprintf(err_buf, err_len, "Unsupported MIDI format (%u) or zero division", format);
        return false;
    }

    out_song->format = format;
    out_song->track_count = ntrks;
    out_song->division = division;
    out_song->initial_bpm = 120.0;

    bool seen_prog[16] = { false };
    size_t pos = 8u + (size_t)hdr_len;
    uint16_t parsed_tracks = 0;

    while (pos + 8 <= len && parsed_tracks < ntrks) {
        const uint8_t *chunk_id = data + pos;
        uint32_t chunk_len = read_be32(data + pos + 4);
        pos += 8;
        if ((size_t)chunk_len > len - pos) {
            ck_smf_free(out_song);
            snprintf(err_buf, err_len, "Truncated MIDI chunk at track %u", parsed_tracks);
            return false;
        }
        if (memcmp(chunk_id, "MTrk", 4) != 0) {
            /* Skip unknown proprietary chunk per SMF 1.0 spec */
            pos += chunk_len;
            continue;
        }

        const uint8_t *trk = data + pos;
        size_t trk_len = chunk_len;
        size_t tpos = 0;
        uint64_t abs_tick = 0;
        uint8_t running_status = 0;

        while (tpos < trk_len) {
            uint32_t delta = 0;
            if (!read_vlq(trk, trk_len, &tpos, &delta)) {
                ck_smf_free(out_song);
                snprintf(err_buf, err_len, "Invalid variable-length delta in track %u", parsed_tracks);
                return false;
            }
            abs_tick += delta;
            if (tpos >= trk_len) break;

            uint8_t b = trk[tpos];
            uint8_t status = 0;
            if (b >= 0x80u) {
                status = b;
                tpos++;
                if (status < 0xF0u) {
                    running_status = status;
                } else if (status == 0xF0u || status == 0xF7u) {
                    running_status = 0;
                }
            } else {
                if (running_status == 0) {
                    ck_smf_free(out_song);
                    snprintf(err_buf, err_len, "Data byte without running status in track %u", parsed_tracks);
                    return false;
                }
                status = running_status;
            }

            if (status == 0xFFu) {
                if (tpos >= trk_len) {
                    ck_smf_free(out_song);
                    snprintf(err_buf, err_len, "Truncated meta event in track %u", parsed_tracks);
                    return false;
                }
                uint8_t meta_type = trk[tpos++];
                uint32_t mlen = 0;
                if (!read_vlq(trk, trk_len, &tpos, &mlen) || (size_t)mlen > trk_len - tpos) {
                    ck_smf_free(out_song);
                    snprintf(err_buf, err_len, "Truncated meta payload in track %u", parsed_tracks);
                    return false;
                }
                const uint8_t *mp = trk + tpos;
                tpos += mlen;

                if (meta_type == 0x2Fu) {
                    break; /* End of Track */
                } else if (meta_type == 0x51u && mlen == 3u) {
                    uint32_t us_per_qn = ((uint32_t)mp[0] << 16) | ((uint32_t)mp[1] << 8) | (uint32_t)mp[2];
                    if (us_per_qn > 0) {
                        CkMidiEvent ev = {
                            .tick = abs_tick,
                            .track = parsed_tracks,
                            .type = CK_MIDI_EV_TEMPO,
                            .aux = us_per_qn
                        };
                        if (!push_event(out_song, &ev)) {
                            ck_smf_free(out_song);
                            snprintf(err_buf, err_len, "Out of memory or too many MIDI events");
                            return false;
                        }
                    }
                } else if (meta_type == 0x03u && mlen > 0 && !out_song->title[0]) {
                    sanitize_meta_string(mp, mlen, out_song->title, sizeof(out_song->title));
                } else if (meta_type == 0x02u && mlen > 0 && !out_song->copyright[0]) {
                    sanitize_meta_string(mp, mlen, out_song->copyright, sizeof(out_song->copyright));
                } else if ((meta_type == 0x05u || meta_type == 0x01u) && mlen > 0) {
                    push_text_event(out_song, abs_tick, mp, mlen);
                }
            } else if (status == 0xF0u || status == 0xF7u) {
                uint32_t slen = 0;
                if (!read_vlq(trk, trk_len, &tpos, &slen) || (size_t)slen > trk_len - tpos) {
                    ck_smf_free(out_song);
                    snprintf(err_buf, err_len, "Truncated SysEx event in track %u", parsed_tracks);
                    return false;
                }
                uint32_t off = 0, out_slen = 0;
                if (slen > 0 && append_sysex(out_song, status, trk + tpos, slen, &off, &out_slen)) {
                    CkMidiEvent ev = {
                        .tick = abs_tick,
                        .track = parsed_tracks,
                        .type = CK_MIDI_EV_SYSEX,
                        .aux = off,
                        .sysex_len = out_slen
                    };
                    if (!push_event(out_song, &ev)) {
                        ck_smf_free(out_song);
                        snprintf(err_buf, err_len, "Out of memory storing SysEx event");
                        return false;
                    }
                }
                tpos += slen;
            } else if (status >= 0x80u && status <= 0xEFu) {
                uint8_t hi = status & 0xF0u;
                uint8_t ch = status & 0x0Fu;
                int nbytes = (hi == 0xC0u || hi == 0xD0u) ? 1 : 2;
                if ((size_t)nbytes > trk_len - tpos) {
                    ck_smf_free(out_song);
                    snprintf(err_buf, err_len, "Truncated channel message in track %u", parsed_tracks);
                    return false;
                }
                uint8_t d1 = trk[tpos++] & 0x7Fu;
                uint8_t d2 = (nbytes == 2) ? (trk[tpos++] & 0x7Fu) : 0;

                CkMidiEvent ev = {
                    .tick = abs_tick,
                    .track = parsed_tracks,
                    .channel = ch,
                    .data1 = d1,
                    .data2 = d2
                };
                switch (hi) {
                    case 0x80u: ev.type = CK_MIDI_EV_NOTE_OFF; break;
                    case 0x90u:
                        ev.type = (d2 == 0) ? CK_MIDI_EV_NOTE_OFF : CK_MIDI_EV_NOTE_ON;
                        if (d2 > 0) out_song->active_channels_mask |= (uint16_t)(1u << ch);
                        break;
                    case 0xA0u: ev.type = CK_MIDI_EV_POLY_PRESSURE; break;
                    case 0xB0u: ev.type = CK_MIDI_EV_CONTROL_CHANGE; break;
                    case 0xC0u:
                        ev.type = CK_MIDI_EV_PROGRAM_CHANGE;
                        if (!seen_prog[ch]) {
                            out_song->initial_programs[ch] = d1;
                            seen_prog[ch] = true;
                        }
                        break;
                    case 0xD0u: ev.type = CK_MIDI_EV_CHANNEL_PRESSURE; break;
                    case 0xE0u: ev.type = CK_MIDI_EV_PITCH_BEND; break;
                    default: break;
                }
                if (!push_event(out_song, &ev)) {
                    ck_smf_free(out_song);
                    snprintf(err_buf, err_len, "Out of memory or event limit exceeded");
                    return false;
                }
            } else {
                /* System common/realtime byte inside SMF: skip safely */
            }
        }

        pos += chunk_len;
        parsed_tracks++;
    }

    if (parsed_tracks == 0) {
        ck_smf_free(out_song);
        snprintf(err_buf, err_len, "No valid MTrk chunks found");
        return false;
    }

    if (out_song->event_count > 1) {
        qsort(out_song->events, out_song->event_count, sizeof(CkMidiEvent), compare_events);
    }

    /* Convert ticks -> microseconds across tempo changes */
    bool is_smpte = (division & 0x8000u) != 0;
    double smpte_us_per_tick = 0.0;
    if (is_smpte) {
        int8_t neg_fps = (int8_t)(division >> 8);
        int fps = -neg_fps;
        uint8_t ticks_per_frame = (uint8_t)(division & 0xFFu);
        if (fps <= 0 || ticks_per_frame == 0) {
            ck_smf_free(out_song);
            snprintf(err_buf, err_len, "Invalid SMPTE division");
            return false;
        }
        double real_fps = (fps == 29) ? 29.97 : (double)fps;
        smpte_us_per_tick = 1000000.0 / (real_fps * (double)ticks_per_frame);
    }

    uint64_t cur_tick = 0;
    double cur_us = 0.0;
    uint32_t us_per_qn = 500000u; /* 120 BPM default */
    bool got_initial_tempo = false;

    size_t text_idx = 0;
    for (size_t i = 0; i < out_song->event_count; ++i) {
        CkMidiEvent *ev = &out_song->events[i];
        uint64_t dticks = ev->tick - cur_tick;
        if (dticks > 0) {
            if (is_smpte) {
                cur_us += (double)dticks * smpte_us_per_tick;
            } else {
                cur_us += ((double)dticks * (double)us_per_qn) / (double)division;
            }
            cur_tick = ev->tick;
        }
        ev->time_us = (uint64_t)(cur_us + 0.5);

        while (text_idx < out_song->text_count &&
               out_song->texts[text_idx].time_us <= ev->tick) {
            out_song->texts[text_idx].time_us = ev->time_us;
            text_idx++;
        }

        if (ev->type == CK_MIDI_EV_TEMPO && ev->aux > 0) {
            us_per_qn = ev->aux;
            if (!got_initial_tempo && ev->tick == 0) {
                out_song->initial_bpm = 60000000.0 / (double)us_per_qn;
                got_initial_tempo = true;
            } else if (!got_initial_tempo) {
                out_song->initial_bpm = 60000000.0 / (double)us_per_qn;
                got_initial_tempo = true;
            }
        }
    }
    while (text_idx < out_song->text_count) {
        out_song->texts[text_idx].time_us = (uint64_t)(cur_us + 0.5);
        text_idx++;
    }

    out_song->duration_us = (uint64_t)(cur_us + 0.5);

    if (!out_song->title[0] && fallback_title && fallback_title[0]) {
        const char *slash = strrchr(fallback_title, '/');
        const char *base = slash ? (slash + 1) : fallback_title;
        snprintf(out_song->title, sizeof(out_song->title), "%s", base);
    }

    return true;
}

bool ck_smf_parse_file(const char *path, CkSmfSong *out_song, char *err_buf, size_t err_len)
{
    if (!path || !path[0]) {
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Empty MIDI file path");
        return false;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Cannot open file: %s", path);
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Failed to seek MIDI file");
        return false;
    }
    long fsize = ftell(fp);
    if (fsize < 14 || (unsigned long)fsize > MAX_SMF_FILE_BYTES) {
        fclose(fp);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "MIDI file size out of range");
        return false;
    }
    rewind(fp);

    uint8_t *buf = malloc((size_t)fsize);
    if (!buf) {
        fclose(fp);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Out of memory reading MIDI file");
        return false;
    }
    size_t n = fread(buf, 1, (size_t)fsize, fp);
    fclose(fp);
    if (n != (size_t)fsize) {
        free(buf);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Short read on MIDI file");
        return false;
    }

    bool ok = ck_smf_parse_memory(buf, n, path, out_song, err_buf, err_len);
    free(buf);
    return ok;
}

static void add_note_pair(CkSmfSong *song, uint64_t start_us, uint64_t dur_us,
                          uint8_t ch, uint8_t note, uint8_t vel)
{
    CkMidiEvent on = {
        .tick = start_us / 1000u,
        .time_us = start_us,
        .channel = ch,
        .type = CK_MIDI_EV_NOTE_ON,
        .data1 = note,
        .data2 = vel
    };
    CkMidiEvent off = {
        .tick = (start_us + dur_us) / 1000u,
        .time_us = start_us + dur_us,
        .channel = ch,
        .type = CK_MIDI_EV_NOTE_OFF,
        .data1 = note,
        .data2 = 0
    };
    push_event(song, &on);
    push_event(song, &off);
    song->active_channels_mask |= (uint16_t)(1u << ch);
}

bool ck_smf_build_test_song(CkSmfSong *out_song)
{
    if (!out_song) return false;
    memset(out_song, 0, sizeof(*out_song));
    out_song->format = 1;
    out_song->track_count = 4;
    out_song->division = 480;
    out_song->initial_bpm = 125.0;
    snprintf(out_song->title, sizeof(out_song->title), "CK Core General MIDI Test");

    /* Ch 0: Electric Piano 1 (4), Ch 1: Fingered Bass (33), Ch 2: Warm Pad (89), Ch 9: Drums */
    const uint8_t progs[3] = { 4, 33, 89 };
    for (uint8_t ch = 0; ch < 3; ++ch) {
        out_song->initial_programs[ch] = progs[ch];
        CkMidiEvent pc = { .type = CK_MIDI_EV_PROGRAM_CHANGE, .channel = ch, .data1 = progs[ch] };
        push_event(out_song, &pc);
    }

    const uint64_t beat = 480000ULL; /* 125 BPM */
    /* 4-chord bright synth/jazz progression: Cmaj9 -> Am7 -> Fmaj7 -> G13 -> C6/9 */
    static const uint8_t chords[4][4] = {
        { 60, 64, 67, 71 }, /* Cmaj7 */
        { 57, 60, 64, 67 }, /* Am7   */
        { 53, 57, 60, 64 }, /* Fmaj7 */
        { 55, 59, 62, 65 }  /* G7    */
    };
    static const uint8_t bass[4] = { 36, 45, 41, 43 };
    static const uint8_t melody[8] = { 72, 74, 76, 79, 76, 72, 74, 79 };

    for (int bar = 0; bar < 4; ++bar) {
        uint64_t bar_t = (uint64_t)bar * 2ULL * beat;
        /* Warm pad chord */
        for (int n = 0; n < 4; ++n) {
            add_note_pair(out_song, bar_t, 2ULL * beat - 30000ULL, 2, chords[bar][n], 68);
        }
        /* Walking/pulsing bass */
        add_note_pair(out_song, bar_t, beat - 40000ULL, 1, bass[bar], 96);
        add_note_pair(out_song, bar_t + beat, beat - 40000ULL, 1, (uint8_t)(bass[bar] + 12), 86);
        /* E-Piano melody & arpeggio */
        add_note_pair(out_song, bar_t, beat - 30000ULL, 0, melody[bar * 2], 102);
        add_note_pair(out_song, bar_t + beat / 2ULL, beat / 2ULL - 20000ULL, 0, chords[bar][2], 82);
        add_note_pair(out_song, bar_t + beat, beat - 30000ULL, 0, melody[bar * 2 + 1], 100);
        /* Drums (Ch 9): Kick (36), Snare (38), Closed Hat (42) */
        add_note_pair(out_song, bar_t, 120000ULL, 9, 36, 100);
        add_note_pair(out_song, bar_t, 80000ULL, 9, 42, 78);
        add_note_pair(out_song, bar_t + beat / 2ULL, 80000ULL, 9, 42, 66);
        add_note_pair(out_song, bar_t + beat, 120000ULL, 9, 38, 92);
        add_note_pair(out_song, bar_t + beat, 80000ULL, 9, 42, 78);
        add_note_pair(out_song, bar_t + (3ULL * beat) / 2ULL, 80000ULL, 9, 42, 66);
    }

    /* Final resolving Cmaj9 chord */
    uint64_t end_t = 8ULL * beat;
    const uint8_t final_chord[5] = { 48, 60, 64, 67, 74 };
    for (int i = 0; i < 5; ++i) {
        add_note_pair(out_song, end_t, 2ULL * beat, 0, final_chord[i], 98);
    }
    add_note_pair(out_song, end_t, 250000ULL, 9, 49, 88); /* Crash cymbal */

    qsort(out_song->events, out_song->event_count, sizeof(CkMidiEvent), compare_events);
    for (size_t i = 0; i < out_song->event_count; ++i) {
        out_song->events[i].tick = out_song->events[i].time_us / 1000u;
    }
    out_song->duration_us = end_t + 2ULL * beat;
    return true;
}
