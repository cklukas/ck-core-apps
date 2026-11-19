#ifndef CK_SOUNDFONT_CATALOG_H
#define CK_SOUNDFONT_CATALOG_H

#include "midi_config.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CK_MAX_SOUNDFONTS 64

typedef enum {
    CK_SF_BUNDLED = 0,
    CK_SF_DOWNLOADED = 1,
    CK_SF_SYSTEM = 2,
    CK_SF_CUSTOM = 3,
    CK_SF_AVAILABLE_ONLINE = 4
} CkSoundFontStatus;

typedef enum {
    CK_SF_ARCHIVE_RAW = 0,
    CK_SF_ARCHIVE_TAR_GZ = 1,
    CK_SF_ARCHIVE_TAR_BZ2 = 2,
    CK_SF_ARCHIVE_DEB = 3
} CkSoundFontArchiveType;

typedef struct {
    const char *id;
    const char *display_name;
    const char *filename;
    const char *license;
    uint64_t approx_bytes;
    const char *url;
    const char *fallback_url;
    const char *archive_sha256;
    CkSoundFontArchiveType archive_type;
    const char *archive_member; /* Member inside archive, or NULL for raw */
} CkSoundFontRemoteSpec;

typedef struct {
    char id[64];
    char display_name[128];
    char filename[128];
    char license[48];
    char path[1024];
    uint64_t size_bytes;
    CkSoundFontStatus status;
    int remote_index; /* >= 0 if in curated remote catalog, -1 otherwise */
} CkSoundFontEntry;

typedef struct {
    CkSoundFontEntry items[CK_MAX_SOUNDFONTS];
    int count;
} CkSoundFontList;

/* Progress callback during download; return false to abort download. */
typedef bool (*CkSoundFontProgressFn)(void *user_data, uint64_t dl_now, uint64_t dl_total);

/* Verify RIFF....sfbk header on a .sf2 / .sf3 file */
bool ck_soundfont_validate_file(const char *path);

/* Return user downloads directory ($XDG_DATA_HOME/ck-core/soundfonts or ~/.local/share/ck-core/soundfonts) */
void ck_soundfont_get_user_dir(char *buf, size_t len);

/* Access built-in DFSG-free catalog specs */
const CkSoundFontRemoteSpec *ck_soundfont_remote_specs(int *out_count);

/* Scan bundled, downloaded, system, custom, and online catalog entries */
void ck_soundfont_catalog_scan(CkSoundFontList *list);

/* Resolve the effective .sf2/.sf3 file path for playback (returns true if found) */
bool ck_soundfont_resolve_active_path(const CkMidiConfig *cfg, char *out_path, size_t out_len);

/* Manage custom user-added SoundFont file paths (~/.config/ck-core/soundfonts.list) */
bool ck_soundfont_add_custom_path(const char *sf_path);
bool ck_soundfont_remove_entry(const CkSoundFontEntry *entry);

const char *ck_soundfont_status_label(CkSoundFontStatus status);
void ck_soundfont_format_size(uint64_t bytes, char *buf, size_t len);

/* Download and install a curated SoundFont into ck_soundfont_get_user_dir() (implemented in soundfont_download.c) */
bool ck_soundfont_download_remote(int remote_index,
                                  CkSoundFontProgressFn progress_cb,
                                  void *user_data,
                                  char *out_installed_path,
                                  size_t out_len,
                                  char *err_buf,
                                  size_t err_len);

#endif /* CK_SOUNDFONT_CATALOG_H */
