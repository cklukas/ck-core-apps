#ifndef CK_AUDIO_PLAYLIST_H
#define CK_AUDIO_PLAYLIST_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

typedef enum {
    CK_REPEAT_OFF = 0,
    CK_REPEAT_ALL = 1,
    CK_REPEAT_ONE = 2
} CkRepeatMode;

typedef enum {
    CK_SORT_TITLE = 0,
    CK_SORT_FILENAME,
    CK_SORT_PATH,
    CK_SORT_DURATION,
    CK_SORT_REVERSE,
    CK_SORT_RANDOMIZE
} CkPlaylistSortMode;

typedef struct {
    const char *name;
    const char *genre;
    const char *url;
    const char *description;
} CkRadioStation;

typedef struct {
    char path[PATH_MAX];
    char title[256];
    char artist[160];
    char album[160];
    char format_badge[24];
    uint64_t duration_us;
    int bitrate_kbps;
    int sample_rate;
    int channels;
    bool is_midi;
    bool is_stream;
    bool probed;
} CkPlaylistItem;

#define CK_SHUFFLE_HIST_MAX 128

typedef struct {
    CkPlaylistItem *items;
    size_t count;
    size_t capacity;

    int current_index;
    bool shuffle;
    CkRepeatMode repeat_mode;

    int shuffle_hist[CK_SHUFFLE_HIST_MAX];
    int shuffle_hist_len;
    unsigned int rng_state;
} CkAudioPlaylist;

void ck_playlist_init(CkAudioPlaylist *pl);
void ck_playlist_free(CkAudioPlaylist *pl);
void ck_playlist_clear(CkAudioPlaylist *pl);

/* File & stream classification helpers */
bool ck_audio_is_url(const char *path);
bool ck_audio_is_midi_path(const char *path);
bool ck_audio_is_playlist_path(const char *path);
bool ck_audio_is_supported_media_path(const char *path);

/* Curated independent internet radio stations */
int ck_audio_radio_station_count(void);
const CkRadioStation *ck_audio_radio_station_get(int idx);

/* Probe metadata & duration for a single item */
void ck_playlist_probe_item(CkPlaylistItem *item);

/* Add files, folders, or playlists */
int ck_playlist_add_file(CkAudioPlaylist *pl, const char *path, const char *override_title, int64_t override_dur_sec);
int ck_playlist_add_directory(CkAudioPlaylist *pl, const char *dir_path, bool recursive);
bool ck_playlist_load_file(CkAudioPlaylist *pl, const char *playlist_path, bool replace_existing);
bool ck_playlist_save_file(const CkAudioPlaylist *pl, const char *playlist_path);

/* Editing & sorting */
bool ck_playlist_remove(CkAudioPlaylist *pl, int index);
int ck_playlist_remove_many(CkAudioPlaylist *pl, const int *indices, size_t count);
int ck_playlist_move(CkAudioPlaylist *pl, int index, int delta);
void ck_playlist_sort(CkAudioPlaylist *pl, CkPlaylistSortMode mode);

/* Playback navigation */
int ck_playlist_select(CkAudioPlaylist *pl, int index, bool record_history);
int ck_playlist_next(CkAudioPlaylist *pl, bool manual_skip);
int ck_playlist_prev(CkAudioPlaylist *pl);

/* Query helpers */
uint64_t ck_playlist_total_duration_us(const CkAudioPlaylist *pl);
void ck_playlist_format_display(const CkPlaylistItem *item, int one_based_num, char *buf, size_t len);
size_t ck_playlist_filter_indices(const CkAudioPlaylist *pl, const char *query,
                                  int *out_indices, size_t max_out);

#endif /* CK_AUDIO_PLAYLIST_H */
