#define _POSIX_C_SOURCE 200809L

#include "playlist.h"
#include "../shared/midi/smf_parser.h"

#ifdef HAVE_FFMPEG
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/dict.h>
#endif

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

static void trim_crlf_and_spaces(char *s)
{
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\r' || s[len - 1] == '\n' ||
                       s[len - 1] == ' '  || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    char *p = s;
    while (*p == ' ' || *p == '\t') ++p;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static const char *path_extension(const char *path)
{
    if (!path) return "";
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    const char *dot = strrchr(base, '.');
    return dot ? dot : "";
}

static void title_from_filename(const char *path, char *out, size_t out_len)
{
    if (!path || !out || out_len == 0) return;
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    snprintf(out, out_len, "%s", base);
    char *dot = strrchr(out, '.');
    if (dot && dot != out) *dot = '\0';
    for (char *p = out; *p; ++p) {
        if (*p == '_') *p = ' ';
    }
}

static const CkRadioStation g_radio_stations[] = {
    {
        "SomaFM: Groove Salad",
        "Ambient / Downtempo",
        "https://ice1.somafm.com/groovesalad-128-mp3",
        "Listener-supported ambient & downtempo beats from San Francisco (128k MP3)"
    },
    {
        "SomaFM: Drone Zone",
        "Deep Ambient",
        "https://ice1.somafm.com/dronezone-128-mp3",
        "Atmospheric space & ambient soundscapes with minimal beats (128k MP3)"
    },
    {
        "SomaFM: Space Station Soma",
        "Space Electronic",
        "https://ice1.somafm.com/spacestation-128-mp3",
        "Mid-tempo spacey electronica & ambient grooves (128k MP3)"
    },
    {
        "SomaFM: DEF CON Radio",
        "Hacker / Electronic",
        "https://ice1.somafm.com/defcon-128-mp3",
        "Music for hacking & coding — classic SomaFM DEF CON stream (128k MP3)"
    },
    {
        "SomaFM: Secret Agent",
        "Lounge / Spy Jazz",
        "https://ice1.somafm.com/secretagent-128-mp3",
        "Downtempo spy-fi, lounge & cinematic jazz (128k MP3)"
    },
    {
        "SomaFM: Deep Space One",
        "Space / Sci-Fi Ambient",
        "https://ice1.somafm.com/deepspaceone-128-mp3",
        "Deep ambient electronic, experimental & space exploration (128k MP3)"
    },
    {
        "SomaFM: Underground 80s",
        "80s Synthpop / New Wave",
        "https://ice1.somafm.com/u80s-128-mp3",
        "Early 80s UK synthpop, new wave & underground classics (128k MP3)"
    },
    {
        "SomaFM: Synphaera",
        "Electronic / Berlin School",
        "https://ice1.somafm.com/synphaera-128-mp3",
        "Modern Berlin-school synthesizer & ambient electronica (128k MP3)"
    },
    {
        "Radio Paradise: Main Mix",
        "Eclectic Rock / Indie",
        "https://stream.radioparadise.com/aac-320",
        "Independent listener-supported commercial-free eclectic mix (320k AAC)"
    },
    {
        "Radio Paradise: Mellow Mix",
        "Mellow / Acoustic",
        "https://stream.radioparadise.com/mellow-320",
        "Relaxed acoustic, chill rock & mellow classics (320k AAC)"
    },
    {
        "Radio Paradise: Rock Mix",
        "Classic & Modern Rock",
        "https://stream.radioparadise.com/rock-320",
        "Commercial-free independent rock curation (320k AAC)"
    },
    {
        "Nightride FM",
        "Synthwave / Retrowave",
        "https://stream.nightride.fm/nightride.mp3",
        "Independent 24/7 synthwave, outrun & retro-futuristic electronic"
    },
    {
        "Venice Classic Radio",
        "Classical / Baroque",
        "https://uk2.streamingpulse.com/ssl/vcr1",
        "Independent classical & Baroque music broadcast from Venice, Italy"
    }
};

int ck_audio_radio_station_count(void)
{
    return (int)(sizeof(g_radio_stations) / sizeof(g_radio_stations[0]));
}

const CkRadioStation *ck_audio_radio_station_get(int idx)
{
    int n = ck_audio_radio_station_count();
    if (idx < 0 || idx >= n) return &g_radio_stations[0];
    return &g_radio_stations[idx];
}

bool ck_audio_is_url(const char *path)
{
    if (!path) return false;
    return strncasecmp(path, "http://", 7) == 0 ||
           strncasecmp(path, "https://", 8) == 0 ||
           strncasecmp(path, "icyx://", 7) == 0;
}

bool ck_audio_is_midi_path(const char *path)
{
    const char *ext = path_extension(path);
    return strcasecmp(ext, ".mid") == 0 ||
           strcasecmp(ext, ".midi") == 0 ||
           strcasecmp(ext, ".kar") == 0 ||
           strcasecmp(ext, ".rmi") == 0;
}

bool ck_audio_is_playlist_path(const char *path)
{
    const char *ext = path_extension(path);
    return strcasecmp(ext, ".m3u") == 0 ||
           strcasecmp(ext, ".m3u8") == 0 ||
           strcasecmp(ext, ".pls") == 0;
}

bool ck_audio_is_supported_media_path(const char *path)
{
    if (ck_audio_is_midi_path(path)) return true;
    const char *ext = path_extension(path);
    static const char *const exts[] = {
        ".mp3", ".flac", ".ogg", ".oga", ".opus", ".wav", ".wave",
        ".m4a", ".aac", ".aiff", ".aif", ".au", ".snd", ".wma", ".wv", ".ape",
        NULL
    };
    for (int i = 0; exts[i]; ++i) {
        if (strcasecmp(ext, exts[i]) == 0) return true;
    }
    return false;
}

static void probe_wav_header(CkPlaylistItem *item)
{
    FILE *fp = fopen(item->path, "rb");
    if (!fp) return;
    uint8_t hdr[44];
    if (fread(hdr, 1, sizeof(hdr), fp) == sizeof(hdr) &&
        memcmp(hdr, "RIFF", 4) == 0 && memcmp(hdr + 8, "WAVE", 4) == 0) {
        uint16_t ch = (uint16_t)(hdr[22] | (hdr[23] << 8));
        uint32_t sr = (uint32_t)(hdr[24] | (hdr[25] << 8) | (hdr[26] << 16) | (hdr[27] << 24));
        uint32_t byte_rate = (uint32_t)(hdr[28] | (hdr[29] << 8) | (hdr[30] << 16) | (hdr[31] << 24));
        uint32_t data_sz = (uint32_t)(hdr[40] | (hdr[41] << 8) | (hdr[42] << 16) | (hdr[43] << 24));
        if (ch > 0 && sr > 0) {
            item->channels = (int)ch;
            item->sample_rate = (int)sr;
            if (byte_rate > 0) {
                item->bitrate_kbps = (int)((byte_rate * 8u) / 1000u);
                item->duration_us = ((uint64_t)data_sz * 1000000ULL) / (uint64_t)byte_rate;
            }
            snprintf(item->format_badge, sizeof(item->format_badge), "WAV");
        }
    }
    fclose(fp);
}

void ck_playlist_probe_item(CkPlaylistItem *item)
{
    if (!item || !item->path[0]) return;
    item->is_stream = ck_audio_is_url(item->path);
    item->is_midi = !item->is_stream && ck_audio_is_midi_path(item->path);
    item->probed = true;

    if (item->is_stream) {
        snprintf(item->format_badge, sizeof(item->format_badge), "STREAM");
        item->sample_rate = 48000;
        item->channels = 2;
        if (!item->title[0]) {
            snprintf(item->title, sizeof(item->title), "%.255s", item->path);
        }
        return;
    }

    if (item->is_midi) {
        snprintf(item->format_badge, sizeof(item->format_badge), "MIDI");
        item->sample_rate = 48000;
        item->channels = 2;
        CkSmfSong song;
        char err[128] = {0};
        if (ck_smf_parse_file(item->path, &song, err, sizeof(err))) {
            if (!item->title[0] && song.title[0]) {
                snprintf(item->title, sizeof(item->title), "%s", song.title);
            }
            if (!item->artist[0] && song.copyright[0]) {
                snprintf(item->artist, sizeof(item->artist), "%.*s",
                         (int)(sizeof(item->artist) - 1), song.copyright);
            }
            item->duration_us = song.duration_us;
            item->bitrate_kbps = (int)(song.initial_bpm + 0.5); /* BPM stored for MIDI display */
            ck_smf_free(&song);
        }
        if (!item->title[0]) {
            title_from_filename(item->path, item->title, sizeof(item->title));
        }
        return;
    }

    const char *ext = path_extension(item->path);
    if (ext[0] == '.') {
        size_t i = 0;
        for (; ext[i + 1] && i + 1 < sizeof(item->format_badge); ++i) {
            item->format_badge[i] = (char)toupper((unsigned char)ext[i + 1]);
        }
        item->format_badge[i] = '\0';
    } else {
        snprintf(item->format_badge, sizeof(item->format_badge), "AUDIO");
    }

#ifdef HAVE_FFMPEG
    AVFormatContext *fmt = NULL;
    if (avformat_open_input(&fmt, item->path, NULL, NULL) == 0 && fmt) {
        if (avformat_find_stream_info(fmt, NULL) >= 0) {
            if (fmt->duration != AV_NOPTS_VALUE && fmt->duration > 0) {
                item->duration_us = (uint64_t)fmt->duration;
            }
            if (fmt->bit_rate > 0) {
                item->bitrate_kbps = (int)(fmt->bit_rate / 1000);
            }
            AVDictionaryEntry *tag = NULL;
            if (!item->title[0]) {
                tag = av_dict_get(fmt->metadata, "title", NULL, 0);
                if (tag && tag->value && tag->value[0]) {
                    snprintf(item->title, sizeof(item->title), "%s", tag->value);
                }
            }
            tag = av_dict_get(fmt->metadata, "artist", NULL, 0);
            if (tag && tag->value && tag->value[0]) {
                snprintf(item->artist, sizeof(item->artist), "%s", tag->value);
            }
            tag = av_dict_get(fmt->metadata, "album", NULL, 0);
            if (tag && tag->value && tag->value[0]) {
                snprintf(item->album, sizeof(item->album), "%s", tag->value);
            }
            for (unsigned int i = 0; i < fmt->nb_streams; ++i) {
                AVCodecParameters *par = fmt->streams[i]->codecpar;
                if (par && par->codec_type == AVMEDIA_TYPE_AUDIO) {
                    item->sample_rate = par->sample_rate;
#if LIBAVUTIL_VERSION_MAJOR >= 58
                    item->channels = par->ch_layout.nb_channels;
#else
                    item->channels = par->channels;
#endif
                    if (item->bitrate_kbps <= 0 && par->bit_rate > 0) {
                        item->bitrate_kbps = (int)(par->bit_rate / 1000);
                    }
                    const AVCodecDescriptor *desc = avcodec_descriptor_get(par->codec_id);
                    if (desc && desc->name && desc->name[0]) {
                        size_t j = 0;
                        for (; desc->name[j] && j < 8 && j + 1 < sizeof(item->format_badge); ++j) {
                            item->format_badge[j] = (char)toupper((unsigned char)desc->name[j]);
                        }
                        item->format_badge[j] = '\0';
                    }
                    break;
                }
            }
        }
        avformat_close_input(&fmt);
    } else if (strcasecmp(ext, ".wav") == 0 || strcasecmp(ext, ".wave") == 0) {
        probe_wav_header(item);
    }
#else
    if (strcasecmp(ext, ".wav") == 0 || strcasecmp(ext, ".wave") == 0) {
        probe_wav_header(item);
    }
#endif

    if (!item->title[0]) {
        title_from_filename(item->path, item->title, sizeof(item->title));
    }
}

void ck_playlist_init(CkAudioPlaylist *pl)
{
    if (!pl) return;
    memset(pl, 0, sizeof(*pl));
    pl->current_index = -1;
    pl->repeat_mode = CK_REPEAT_ALL;
    pl->rng_state = (unsigned int)time(NULL) ^ 0x5A3C91E7u;
    if (pl->rng_state == 0) pl->rng_state = 1u;
}

void ck_playlist_free(CkAudioPlaylist *pl)
{
    if (!pl) return;
    free(pl->items);
    pl->items = NULL;
    pl->count = 0;
    pl->capacity = 0;
    pl->current_index = -1;
    pl->shuffle_hist_len = 0;
}

void ck_playlist_clear(CkAudioPlaylist *pl)
{
    if (!pl) return;
    pl->count = 0;
    pl->current_index = -1;
    pl->shuffle_hist_len = 0;
}

static bool ensure_capacity(CkAudioPlaylist *pl, size_t needed)
{
    if (needed <= pl->capacity) return true;
    size_t next_cap = pl->capacity ? pl->capacity * 2 : 32;
    while (next_cap < needed) next_cap *= 2;
    CkPlaylistItem *next = (CkPlaylistItem *)realloc(pl->items, next_cap * sizeof(CkPlaylistItem));
    if (!next) return false;
    pl->items = next;
    pl->capacity = next_cap;
    return true;
}

int ck_playlist_add_file(CkAudioPlaylist *pl, const char *path,
                         const char *override_title, int64_t override_dur_sec)
{
    if (!pl || !path || !path[0]) return -1;
    if (!ensure_capacity(pl, pl->count + 1)) return -1;

    CkPlaylistItem *it = &pl->items[pl->count];
    memset(it, 0, sizeof(*it));
    char resolved[PATH_MAX];
    if (!ck_audio_is_url(path) && realpath(path, resolved)) {
        snprintf(it->path, sizeof(it->path), "%s", resolved);
    } else {
        snprintf(it->path, sizeof(it->path), "%s", path);
    }
    if (override_title && override_title[0]) {
        snprintf(it->title, sizeof(it->title), "%s", override_title);
    }
    if (override_dur_sec > 0) {
        it->duration_us = (uint64_t)override_dur_sec * 1000000ULL;
    }

    ck_playlist_probe_item(it);
    if (override_title && override_title[0]) {
        snprintf(it->title, sizeof(it->title), "%s", override_title);
    }
    if (override_dur_sec > 0 && it->duration_us == 0) {
        it->duration_us = (uint64_t)override_dur_sec * 1000000ULL;
    }

    int idx = (int)pl->count;
    pl->count++;
    if (pl->current_index < 0) pl->current_index = 0;
    return idx;
}

static int cmp_str_ptr(const void *a, const void *b)
{
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcasecmp(sa, sb);
}

int ck_playlist_add_directory(CkAudioPlaylist *pl, const char *dir_path, bool recursive)
{
    if (!pl || !dir_path || !dir_path[0]) return 0;
    DIR *d = opendir(dir_path);
    if (!d) return 0;

    char **names = NULL;
    size_t n_names = 0, cap_names = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (n_names == cap_names) {
            size_t nc = cap_names ? cap_names * 2 : 32;
            char **tmp = (char **)realloc(names, nc * sizeof(char *));
            if (!tmp) break;
            names = tmp;
            cap_names = nc;
        }
        names[n_names++] = strdup(ent->d_name);
    }
    closedir(d);

    if (n_names > 1) {
        qsort(names, n_names, sizeof(char *), cmp_str_ptr);
    }

    int added = 0;
    for (size_t i = 0; i < n_names; ++i) {
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir_path, names[i]);
        struct stat st;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                if (recursive) {
                    added += ck_playlist_add_directory(pl, full, true);
                }
            } else if (S_ISREG(st.st_mode) && ck_audio_is_supported_media_path(full)) {
                if (ck_playlist_add_file(pl, full, NULL, -1) >= 0) {
                    added++;
                }
            }
        }
        free(names[i]);
    }
    free(names);
    return added;
}

static void resolve_relative_entry(const char *base_dir, const char *entry,
                                   char *out_path, size_t out_len)
{
    if (!entry || !entry[0]) {
        out_path[0] = '\0';
        return;
    }
    if (entry[0] == '/' || strstr(entry, "://") != NULL) {
        snprintf(out_path, out_len, "%s", entry);
    } else if (base_dir && base_dir[0]) {
        snprintf(out_path, out_len, "%s/%s", base_dir, entry);
    } else {
        snprintf(out_path, out_len, "%s", entry);
    }
}

static bool load_m3u(CkAudioPlaylist *pl, const char *playlist_path, const char *base_dir)
{
    FILE *fp = fopen(playlist_path, "r");
    if (!fp) return false;

    char line[PATH_MAX + 512];
    char pending_title[256] = {0};
    int64_t pending_dur = -1;
    int added = 0;

    while (fgets(line, sizeof(line), fp)) {
        trim_crlf_and_spaces(line);
        if (!line[0]) continue;
        if (line[0] == '#') {
            if (strncasecmp(line, "#EXTINF:", 8) == 0) {
                char *p = line + 8;
                char *comma = strchr(p, ',');
                pending_dur = strtoll(p, NULL, 10);
                if (comma && comma[1]) {
                    snprintf(pending_title, sizeof(pending_title), "%s", comma + 1);
                    trim_crlf_and_spaces(pending_title);
                }
            }
            continue;
        }
        char full[PATH_MAX];
        resolve_relative_entry(base_dir, line, full, sizeof(full));
        if (ck_playlist_add_file(pl, full, pending_title[0] ? pending_title : NULL, pending_dur) >= 0) {
            added++;
        }
        pending_title[0] = '\0';
        pending_dur = -1;
    }

    fclose(fp);
    return added > 0 || pl->count > 0;
}

typedef struct {
    int idx;
    char file[PATH_MAX];
    char title[256];
    int64_t length;
} PlsSlot;

static PlsSlot *find_or_add_pls_slot(PlsSlot **slots, size_t *count, size_t *cap, int idx)
{
    for (size_t i = 0; i < *count; ++i) {
        if ((*slots)[i].idx == idx) return &(*slots)[i];
    }
    if (*count == *cap) {
        size_t nc = *cap ? (*cap) * 2 : 16;
        PlsSlot *tmp = (PlsSlot *)realloc(*slots, nc * sizeof(PlsSlot));
        if (!tmp) return NULL;
        *slots = tmp;
        *cap = nc;
    }
    PlsSlot *s = &(*slots)[(*count)++];
    memset(s, 0, sizeof(*s));
    s->idx = idx;
    s->length = -1;
    return s;
}

static int cmp_pls_slot(const void *a, const void *b)
{
    const PlsSlot *sa = (const PlsSlot *)a;
    const PlsSlot *sb = (const PlsSlot *)b;
    return (sa->idx > sb->idx) - (sa->idx < sb->idx);
}

static bool load_pls(CkAudioPlaylist *pl, const char *playlist_path, const char *base_dir)
{
    FILE *fp = fopen(playlist_path, "r");
    if (!fp) return false;

    PlsSlot *slots = NULL;
    size_t count = 0, cap = 0;
    char line[PATH_MAX + 512];

    while (fgets(line, sizeof(line), fp)) {
        trim_crlf_and_spaces(line);
        if (!line[0] || line[0] == '[' || line[0] == ';' || line[0] == '#') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        trim_crlf_and_spaces(key);
        trim_crlf_and_spaces(val);

        if (strncasecmp(key, "File", 4) == 0 && isdigit((unsigned char)key[4])) {
            int n = atoi(key + 4);
            PlsSlot *s = find_or_add_pls_slot(&slots, &count, &cap, n);
            if (s) snprintf(s->file, sizeof(s->file), "%s", val);
        } else if (strncasecmp(key, "Title", 5) == 0 && isdigit((unsigned char)key[5])) {
            int n = atoi(key + 5);
            PlsSlot *s = find_or_add_pls_slot(&slots, &count, &cap, n);
            if (s) snprintf(s->title, sizeof(s->title), "%s", val);
        } else if (strncasecmp(key, "Length", 6) == 0 && isdigit((unsigned char)key[6])) {
            int n = atoi(key + 6);
            PlsSlot *s = find_or_add_pls_slot(&slots, &count, &cap, n);
            if (s) s->length = strtoll(val, NULL, 10);
        }
    }
    fclose(fp);

    if (count > 1) qsort(slots, count, sizeof(PlsSlot), cmp_pls_slot);
    int added = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!slots[i].file[0]) continue;
        char full[PATH_MAX];
        resolve_relative_entry(base_dir, slots[i].file, full, sizeof(full));
        if (ck_playlist_add_file(pl, full, slots[i].title[0] ? slots[i].title : NULL, slots[i].length) >= 0) {
            added++;
        }
    }
    free(slots);
    return added > 0;
}

bool ck_playlist_load_file(CkAudioPlaylist *pl, const char *playlist_path, bool replace_existing)
{
    if (!pl || !playlist_path || !playlist_path[0]) return false;
    if (replace_existing) {
        ck_playlist_clear(pl);
    }
    char base_dir[PATH_MAX];
    snprintf(base_dir, sizeof(base_dir), "%s", playlist_path);
    char *slash = strrchr(base_dir, '/');
    if (slash) *slash = '\0';
    else base_dir[0] = '\0';

    const char *ext = path_extension(playlist_path);
    if (strcasecmp(ext, ".pls") == 0) {
        return load_pls(pl, playlist_path, base_dir);
    }
    return load_m3u(pl, playlist_path, base_dir);
}

bool ck_playlist_save_file(const CkAudioPlaylist *pl, const char *playlist_path)
{
    if (!pl || !playlist_path || !playlist_path[0]) return false;
    FILE *fp = fopen(playlist_path, "w");
    if (!fp) return false;

    const char *ext = path_extension(playlist_path);
    if (strcasecmp(ext, ".pls") == 0) {
        fprintf(fp, "[playlist]\n");
        for (size_t i = 0; i < pl->count; ++i) {
            const CkPlaylistItem *it = &pl->items[i];
            int64_t secs = it->duration_us > 0 ? (int64_t)(it->duration_us / 1000000ULL) : -1;
            fprintf(fp, "File%zu=%s\n", i + 1, it->path);
            fprintf(fp, "Title%zu=%s\n", i + 1, it->title[0] ? it->title : it->path);
            fprintf(fp, "Length%zu=%lld\n", i + 1, (long long)secs);
        }
        fprintf(fp, "NumberOfEntries=%zu\nVersion=2\n", pl->count);
    } else {
        fprintf(fp, "#EXTM3U\n");
        for (size_t i = 0; i < pl->count; ++i) {
            const CkPlaylistItem *it = &pl->items[i];
            int64_t secs = it->duration_us > 0 ? (int64_t)(it->duration_us / 1000000ULL) : -1;
            fprintf(fp, "#EXTINF:%lld,%s\n%s\n",
                    (long long)secs,
                    it->title[0] ? it->title : it->path,
                    it->path);
        }
    }

    fclose(fp);
    return true;
}

bool ck_playlist_remove(CkAudioPlaylist *pl, int index)
{
    if (!pl || index < 0 || (size_t)index >= pl->count) return false;
    if ((size_t)(index + 1) < pl->count) {
        memmove(&pl->items[index], &pl->items[index + 1],
                (pl->count - (size_t)index - 1) * sizeof(CkPlaylistItem));
    }
    pl->count--;
    if (pl->count == 0) {
        pl->current_index = -1;
    } else if (pl->current_index > index) {
        pl->current_index--;
    } else if (pl->current_index >= (int)pl->count) {
        pl->current_index = (int)pl->count - 1;
    }
    pl->shuffle_hist_len = 0;
    return true;
}

static int cmp_int_desc(const void *a, const void *b)
{
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    return (ib > ia) - (ib < ia);
}

int ck_playlist_remove_many(CkAudioPlaylist *pl, const int *indices, size_t count)
{
    if (!pl || !indices || count == 0) return 0;
    int *sorted = (int *)malloc(count * sizeof(int));
    if (!sorted) return 0;
    memcpy(sorted, indices, count * sizeof(int));
    qsort(sorted, count, sizeof(int), cmp_int_desc);

    int removed = 0;
    int prev = -1;
    for (size_t i = 0; i < count; ++i) {
        if (sorted[i] == prev) continue;
        prev = sorted[i];
        if (ck_playlist_remove(pl, sorted[i])) {
            removed++;
        }
    }
    free(sorted);
    return removed;
}

int ck_playlist_move(CkAudioPlaylist *pl, int index, int delta)
{
    if (!pl || index < 0 || (size_t)index >= pl->count || delta == 0) return index;
    int target = index + delta;
    if (target < 0) target = 0;
    if (target >= (int)pl->count) target = (int)pl->count - 1;
    if (target == index) return index;

    CkPlaylistItem tmp = pl->items[index];
    if (target > index) {
        memmove(&pl->items[index], &pl->items[index + 1],
                (size_t)(target - index) * sizeof(CkPlaylistItem));
        if (pl->current_index == index) pl->current_index = target;
        else if (pl->current_index > index && pl->current_index <= target) pl->current_index--;
    } else {
        memmove(&pl->items[target + 1], &pl->items[target],
                (size_t)(index - target) * sizeof(CkPlaylistItem));
        if (pl->current_index == index) pl->current_index = target;
        else if (pl->current_index >= target && pl->current_index < index) pl->current_index++;
    }
    pl->items[target] = tmp;
    return target;
}

static int cmp_item_title(const void *a, const void *b)
{
    return strcasecmp(((const CkPlaylistItem *)a)->title,
                      ((const CkPlaylistItem *)b)->title);
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static int cmp_item_filename(const void *a, const void *b)
{
    return strcasecmp(base_name(((const CkPlaylistItem *)a)->path),
                      base_name(((const CkPlaylistItem *)b)->path));
}

static int cmp_item_path(const void *a, const void *b)
{
    return strcasecmp(((const CkPlaylistItem *)a)->path,
                      ((const CkPlaylistItem *)b)->path);
}

static int cmp_item_duration(const void *a, const void *b)
{
    uint64_t da = ((const CkPlaylistItem *)a)->duration_us;
    uint64_t db = ((const CkPlaylistItem *)b)->duration_us;
    return (da > db) - (da < db);
}

static unsigned int next_rng(CkAudioPlaylist *pl)
{
    unsigned int x = pl->rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    pl->rng_state = x ? x : 1u;
    return pl->rng_state;
}

void ck_playlist_sort(CkAudioPlaylist *pl, CkPlaylistSortMode mode)
{
    if (!pl || pl->count <= 1) return;

    char cur_path[PATH_MAX] = {0};
    if (pl->current_index >= 0 && (size_t)pl->current_index < pl->count) {
        snprintf(cur_path, sizeof(cur_path), "%s", pl->items[pl->current_index].path);
    }

    switch (mode) {
    case CK_SORT_TITLE:
        qsort(pl->items, pl->count, sizeof(CkPlaylistItem), cmp_item_title);
        break;
    case CK_SORT_FILENAME:
        qsort(pl->items, pl->count, sizeof(CkPlaylistItem), cmp_item_filename);
        break;
    case CK_SORT_PATH:
        qsort(pl->items, pl->count, sizeof(CkPlaylistItem), cmp_item_path);
        break;
    case CK_SORT_DURATION:
        qsort(pl->items, pl->count, sizeof(CkPlaylistItem), cmp_item_duration);
        break;
    case CK_SORT_REVERSE:
        for (size_t i = 0; i < pl->count / 2; ++i) {
            CkPlaylistItem tmp = pl->items[i];
            pl->items[i] = pl->items[pl->count - 1 - i];
            pl->items[pl->count - 1 - i] = tmp;
        }
        break;
    case CK_SORT_RANDOMIZE:
        for (size_t i = pl->count - 1; i > 0; --i) {
            size_t j = (size_t)(next_rng(pl) % (unsigned int)(i + 1));
            CkPlaylistItem tmp = pl->items[i];
            pl->items[i] = pl->items[j];
            pl->items[j] = tmp;
        }
        break;
    }

    if (cur_path[0]) {
        for (size_t i = 0; i < pl->count; ++i) {
            if (strcmp(pl->items[i].path, cur_path) == 0) {
                pl->current_index = (int)i;
                break;
            }
        }
    }
    pl->shuffle_hist_len = 0;
}

static void push_shuffle_history(CkAudioPlaylist *pl, int idx)
{
    if (!pl || idx < 0) return;
    if (pl->shuffle_hist_len >= CK_SHUFFLE_HIST_MAX) {
        memmove(&pl->shuffle_hist[0], &pl->shuffle_hist[1],
                (CK_SHUFFLE_HIST_MAX - 1) * sizeof(int));
        pl->shuffle_hist_len = CK_SHUFFLE_HIST_MAX - 1;
    }
    pl->shuffle_hist[pl->shuffle_hist_len++] = idx;
}

int ck_playlist_select(CkAudioPlaylist *pl, int index, bool record_history)
{
    if (!pl || pl->count == 0) return -1;
    if (index < 0 || (size_t)index >= pl->count) return -1;
    if (record_history && pl->current_index >= 0 && pl->current_index != index) {
        push_shuffle_history(pl, pl->current_index);
    }
    pl->current_index = index;
    return index;
}

int ck_playlist_next(CkAudioPlaylist *pl, bool manual_skip)
{
    if (!pl || pl->count == 0) return -1;
    if (!manual_skip && pl->repeat_mode == CK_REPEAT_ONE && pl->current_index >= 0) {
        return pl->current_index;
    }
    if (pl->shuffle && pl->count > 1) {
        int cur = pl->current_index;
        if (cur >= 0) push_shuffle_history(pl, cur);
        int cand = (int)(next_rng(pl) % (unsigned int)pl->count);
        if (cand == cur) cand = (cand + 1) % (int)pl->count;
        pl->current_index = cand;
        return cand;
    }
    int next = pl->current_index + 1;
    if (next >= (int)pl->count) {
        if (pl->repeat_mode == CK_REPEAT_ALL || manual_skip) {
            pl->current_index = 0;
            return 0;
        }
        return -1;
    }
    pl->current_index = next;
    return next;
}

int ck_playlist_prev(CkAudioPlaylist *pl)
{
    if (!pl || pl->count == 0) return -1;
    if (pl->shuffle && pl->shuffle_hist_len > 0) {
        int prev = pl->shuffle_hist[--pl->shuffle_hist_len];
        if (prev >= 0 && (size_t)prev < pl->count) {
            pl->current_index = prev;
            return prev;
        }
    }
    int prev = pl->current_index - 1;
    if (prev < 0) {
        prev = (int)pl->count - 1;
    }
    pl->current_index = prev;
    return prev;
}

uint64_t ck_playlist_total_duration_us(const CkAudioPlaylist *pl)
{
    if (!pl) return 0;
    uint64_t total = 0;
    for (size_t i = 0; i < pl->count; ++i) {
        total += pl->items[i].duration_us;
    }
    return total;
}

void ck_playlist_format_display(const CkPlaylistItem *item, int one_based_num,
                                char *buf, size_t len)
{
    if (!item || !buf || len == 0) return;
    char dur_s[16] = "--:--";
    if (item->is_stream) {
        snprintf(dur_s, sizeof(dur_s), "LIVE");
    } else if (item->duration_us > 0) {
        uint64_t secs = item->duration_us / 1000000ULL;
        unsigned int m = (unsigned int)(secs / 60ULL);
        unsigned int s = (unsigned int)(secs % 60ULL);
        snprintf(dur_s, sizeof(dur_s), "%02u:%02u", m, s);
    }
    const char *name = item->title[0] ? item->title : base_name(item->path);
    snprintf(buf, len, "%2d. %s   [%s]", one_based_num, name, dur_s);
}

static bool contains_ci(const char *haystack, const char *needle)
{
    if (!needle || !needle[0]) return true;
    if (!haystack || !haystack[0]) return false;
    size_t nlen = strlen(needle);
    for (const char *h = haystack; *h; ++h) {
        size_t i = 0;
        while (i < nlen && h[i] &&
               tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

size_t ck_playlist_filter_indices(const CkAudioPlaylist *pl, const char *query,
                                  int *out_indices, size_t max_out)
{
    if (!pl || !out_indices || max_out == 0) return 0;
    size_t found = 0;
    for (size_t i = 0; i < pl->count && found < max_out; ++i) {
        const CkPlaylistItem *it = &pl->items[i];
        if (!query || !query[0] ||
            contains_ci(it->title, query) ||
            contains_ci(it->artist, query) ||
            contains_ci(base_name(it->path), query)) {
            out_indices[found++] = (int)i;
        }
    }
    return found;
}
