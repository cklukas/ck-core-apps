#include "soundfont_catalog.h"
#include "../config_utils.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define CUSTOM_LIST_FILENAME "soundfonts.list"

static const CkSoundFontRemoteSpec REMOTE_SPECS[] = {
    {
        .id = "timgm6mb",
        .display_name = "TimGM6mb (Default Classic GM)",
        .filename = "TimGM6mb.sf2",
        .license = "GPL-2.0",
        .approx_bytes = 5969788ULL,
        .url = "https://deb.debian.org/debian/pool/main/t/timgm6mb-soundfont/timgm6mb-soundfont_1.3.orig.tar.gz",
        .fallback_url = "https://snapshot.debian.org/archive/debian/20230101T000000Z/pool/main/t/timgm6mb-soundfont/timgm6mb-soundfont_1.3.orig.tar.gz",
        .archive_sha256 = "af8f3a00e416dfb262bcaa904a1c84df04a51b72bbc1313aed012bc754bdf99b",
        .archive_type = CK_SF_ARCHIVE_TAR_GZ,
        .archive_member = "timgm6mb-soundfont_1.3/TimGM6mb.sf2"
    },
    {
        .id = "fluidr3mono",
        .display_name = "FluidR3 Mono GM (Compact SF3)",
        .filename = "FluidR3Mono_GM.sf3",
        .license = "MIT",
        .approx_bytes = 18726092ULL,
        .url = "https://deb.debian.org/debian/pool/main/f/fluidr3mono-gm-soundfont/fluidr3mono-gm-soundfont_2.315-7_all.deb",
        .fallback_url = NULL,
        .archive_sha256 = "4098301bf29f4253c2f5799a844f42dd4aa733d91a210071ad16d7757dea51d6",
        .archive_type = CK_SF_ARCHIVE_DEB,
        .archive_member = "./usr/share/sounds/sf3/FluidR3Mono_GM.sf3"
    },
    {
        .id = "musescore_general",
        .display_name = "MuseScore General HQ (SF3)",
        .filename = "MuseScore_General.sf3",
        .license = "MIT",
        .approx_bytes = 39605060ULL,
        .url = "https://ftp.osuosl.org/pub/musescore/soundfont/MuseScore_General/MuseScore_General.sf3",
        .fallback_url = "https://ftp2.osuosl.org/pub/musescore/soundfont/MuseScore_General/MuseScore_General.sf3",
        .archive_sha256 = "5b85b6c2c61d10b2b91cddd41efcce7b25cd31c8271d511c73afafbef20b6fa3",
        .archive_type = CK_SF_ARCHIVE_RAW,
        .archive_member = NULL
    },
    {
        .id = "fluidr3_gm",
        .display_name = "FluidR3 GM Stereo (Full SF2)",
        .filename = "FluidR3_GM.sf2",
        .license = "MIT",
        .approx_bytes = 148398306ULL,
        .url = "https://deb.debian.org/debian/pool/main/f/fluid-soundfont/fluid-soundfont_3.1.orig.tar.gz",
        .fallback_url = NULL,
        .archive_sha256 = "2621acaa1c78e4abdb24bdd163230cc577e61276936d6aa6e3180582142f0343",
        .archive_type = CK_SF_ARCHIVE_TAR_GZ,
        .archive_member = "fluid-soundfont-3.1/FluidR3_GM.sf2"
    },
    {
        .id = "opl3_fm",
        .display_name = "OPL-3 FM 128M (Retro SB16 Synth)",
        .filename = "OPL-3_FM_128M.sf2",
        .license = "CC-BY-SA-4.0",
        .approx_bytes = 138304798ULL,
        .url = "https://deb.debian.org/debian/pool/main/o/opl3-soundfont/opl3-soundfont_1.0.orig.tar.bz2",
        .fallback_url = NULL,
        .archive_sha256 = "9b3c530854b4ad03ce98060caf19bda95b68ef8a834e2943a3c80294d08bacc5",
        .archive_type = CK_SF_ARCHIVE_TAR_BZ2,
        .archive_member = "opl3-soundfont-1.0/OPL-3_FM_128M.sf2"
    }
};

const CkSoundFontRemoteSpec *ck_soundfont_remote_specs(int *out_count)
{
    if (out_count) {
        *out_count = (int)(sizeof(REMOTE_SPECS) / sizeof(REMOTE_SPECS[0]));
    }
    return REMOTE_SPECS;
}

bool ck_soundfont_validate_file(const char *path)
{
    if (!path || !path[0]) return false;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    unsigned char hdr[12];
    size_t n = fread(hdr, 1, sizeof(hdr), fp);
    fclose(fp);
    if (n != sizeof(hdr)) return false;
    return (memcmp(hdr, "RIFF", 4) == 0 && memcmp(hdr + 8, "sfbk", 4) == 0);
}

void ck_soundfont_get_user_dir(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    const char *override = getenv("CK_SOUNDFONT_USER_DIR");
    if (override && override[0]) {
        snprintf(buf, len, "%s", override);
        return;
    }
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0]) {
        snprintf(buf, len, "%s/ck-core/soundfonts", xdg);
        return;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) home = ".";
    snprintf(buf, len, "%s/.local/share/ck-core/soundfonts", home);
}

const char *ck_soundfont_status_label(CkSoundFontStatus status)
{
    switch (status) {
        case CK_SF_BUNDLED:          return "Bundled";
        case CK_SF_DOWNLOADED:       return "Downloaded";
        case CK_SF_SYSTEM:           return "System";
        case CK_SF_CUSTOM:           return "Custom";
        case CK_SF_AVAILABLE_ONLINE: return "Available Online";
        default:                     return "Unknown";
    }
}

void ck_soundfont_format_size(uint64_t bytes, char *buf, size_t len)
{
    if (!buf || len == 0) return;
    if (bytes >= 1024ULL * 1024ULL) {
        snprintf(buf, len, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        snprintf(buf, len, "%.0f KB", (double)bytes / 1024.0);
    } else {
        snprintf(buf, len, "%llu B", (unsigned long long)bytes);
    }
}

static bool has_sf_extension(const char *name)
{
    if (!name) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return (strcasecmp(dot, ".sf2") == 0 || strcasecmp(dot, ".sf3") == 0);
}

static int find_remote_spec_by_filename(const char *filename)
{
    int count = 0;
    const CkSoundFontRemoteSpec *specs = ck_soundfont_remote_specs(&count);
    for (int i = 0; i < count; ++i) {
        if (strcasecmp(specs[i].filename, filename) == 0) {
            return i;
        }
    }
    return -1;
}

static bool list_has_file_or_remote(const CkSoundFontList *list, const char *resolved_path, int remote_idx)
{
    for (int i = 0; i < list->count; ++i) {
        if (resolved_path && resolved_path[0] && strcmp(list->items[i].path, resolved_path) == 0) {
            return true;
        }
        if (remote_idx >= 0 && list->items[i].remote_index == remote_idx &&
            list->items[i].status != CK_SF_AVAILABLE_ONLINE) {
            return true;
        }
    }
    return false;
}

static void add_local_file_if_valid(CkSoundFontList *list, const char *path, CkSoundFontStatus status)
{
    if (!list || list->count >= CK_MAX_SOUNDFONTS || !path || !path[0]) return;
    if (!ck_soundfont_validate_file(path)) return;

    char canon[PATH_MAX];
    const char *use_path = path;
    if (realpath(path, canon) != NULL) {
        use_path = canon;
    }

    const char *base = strrchr(path, '/');
    base = base ? (base + 1) : path;
    if (!has_sf_extension(base)) return;

    int r_idx = find_remote_spec_by_filename(base);
    if (list_has_file_or_remote(list, use_path, r_idx)) return;

    struct stat st;
    if (stat(use_path, &st) != 0 || !S_ISREG(st.st_mode)) return;

    CkSoundFontEntry *e = &list->items[list->count++];
    memset(e, 0, sizeof(*e));
    e->status = status;
    e->size_bytes = (uint64_t)st.st_size;
    e->remote_index = r_idx;
    snprintf(e->path, sizeof(e->path), "%.*s", (int)(sizeof(e->path) - 1), use_path);
    snprintf(e->filename, sizeof(e->filename), "%.*s", (int)(sizeof(e->filename) - 1), base);

    if (r_idx >= 0) {
        snprintf(e->id, sizeof(e->id), "%s", REMOTE_SPECS[r_idx].id);
        snprintf(e->display_name, sizeof(e->display_name), "%s", REMOTE_SPECS[r_idx].display_name);
        snprintf(e->license, sizeof(e->license), "%s", REMOTE_SPECS[r_idx].license);
    } else {
        snprintf(e->id, sizeof(e->id), "local:%s", base);
        snprintf(e->display_name, sizeof(e->display_name), "%s", base);
        snprintf(e->license, sizeof(e->license), "%s",
                 status == CK_SF_SYSTEM ? "System" : (status == CK_SF_BUNDLED ? "Bundled" : "Custom"));
    }
}

static void scan_directory(CkSoundFontList *list, const char *dir_path, CkSoundFontStatus status)
{
    if (!dir_path || !dir_path[0]) return;
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!has_sf_extension(de->d_name)) continue;
        char full[1024];
        snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
        add_local_file_if_valid(list, full, status);
    }
    closedir(d);
}

static void get_exe_relative_soundfont_dir(char *buf, size_t len)
{
    buf[0] = '\0';
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) return;
    exe[n] = '\0';
    char *slash = strrchr(exe, '/');
    if (!slash) return;
    *slash = '\0';
    if (strlen(exe) + 32 >= len) return;
    snprintf(buf, len, "%.*s/../share/ck-core/soundfonts", (int)(len - 32), exe);
}

static int cmp_noncatalog_entries(const void *pa, const void *pb)
{
    const CkSoundFontEntry *a = (const CkSoundFontEntry *)pa;
    const CkSoundFontEntry *b = (const CkSoundFontEntry *)pb;
    int c = strcasecmp(a->display_name, b->display_name);
    if (c != 0) return c;
    return strcmp(a->path, b->path);
}

void ck_soundfont_catalog_scan(CkSoundFontList *list)
{
    if (!list) return;
    memset(list, 0, sizeof(*list));

    CkSoundFontList raw;
    memset(&raw, 0, sizeof(raw));

    /* 1. Bundled SoundFonts (exe-relative build/install share + standard prefixes + staged tree) */
    const char *bundled_override = getenv("CK_SOUNDFONT_BUNDLED_DIR");
    if (bundled_override && bundled_override[0]) {
        scan_directory(&raw, bundled_override, CK_SF_BUNDLED);
    } else {
        char exe_sf_dir[1024];
        get_exe_relative_soundfont_dir(exe_sf_dir, sizeof(exe_sf_dir));
        if (exe_sf_dir[0]) {
            scan_directory(&raw, exe_sf_dir, CK_SF_BUNDLED);
        }
        scan_directory(&raw, "/usr/local/share/ck-core/soundfonts", CK_SF_BUNDLED);
        scan_directory(&raw, "/usr/dt/share/ck-core/soundfonts", CK_SF_BUNDLED);
        scan_directory(&raw, "third_party/soundfonts", CK_SF_BUNDLED);
    }

    /* 2. User-downloaded SoundFonts */
    char user_dir[1024];
    ck_soundfont_get_user_dir(user_dir, sizeof(user_dir));
    scan_directory(&raw, user_dir, CK_SF_DOWNLOADED);

    /* 3. System-installed SoundFonts */
    const char *sys_override = getenv("CK_SOUNDFONT_SYSTEM_DIR");
    if (sys_override != NULL) {
        if (sys_override[0]) scan_directory(&raw, sys_override, CK_SF_SYSTEM);
    } else {
        scan_directory(&raw, "/usr/share/sounds/sf2", CK_SF_SYSTEM);
        scan_directory(&raw, "/usr/share/sounds/sf3", CK_SF_SYSTEM);
        scan_directory(&raw, "/usr/share/soundfonts", CK_SF_SYSTEM);
    }

    /* 4. Custom user-added paths */
    char custom_list_path[1024];
    config_build_path(custom_list_path, sizeof(custom_list_path), CUSTOM_LIST_FILENAME);
    FILE *fp = fopen(custom_list_path, "r");
    if (fp) {
        char line[1024];
        while (fgets(line, sizeof(line), fp)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (line[0] && line[0] != '#') {
                add_local_file_if_valid(&raw, line, CK_SF_CUSTOM);
            }
        }
        fclose(fp);
    }

    /* 5. Append remaining curated online SoundFonts that are not yet installed */
    int remote_count = 0;
    const CkSoundFontRemoteSpec *specs = ck_soundfont_remote_specs(&remote_count);
    for (int i = 0; i < remote_count && raw.count < CK_MAX_SOUNDFONTS; ++i) {
        if (list_has_file_or_remote(&raw, NULL, i)) continue;
        CkSoundFontEntry *e = &raw.items[raw.count++];
        memset(e, 0, sizeof(*e));
        snprintf(e->id, sizeof(e->id), "%s", specs[i].id);
        snprintf(e->display_name, sizeof(e->display_name), "%s", specs[i].display_name);
        snprintf(e->filename, sizeof(e->filename), "%s", specs[i].filename);
        snprintf(e->license, sizeof(e->license), "%s", specs[i].license);
        e->size_bytes = specs[i].approx_bytes;
        e->status = CK_SF_AVAILABLE_ONLINE;
        e->remote_index = i;
    }

    /* Emit in a fixed, invariant order so downloading, removing, or activating a SoundFont
     * never reshuffles rows:
     *   A. Curated catalog entries in exact REMOTE_SPECS[0 .. remote_count-1] order
     *   B. Extra bundled/system/local non-catalog banks sorted alphabetically
     *   C. User-added custom paths in their saved soundfonts.list order */
    for (int r = 0; r < remote_count && list->count < CK_MAX_SOUNDFONTS; ++r) {
        for (int i = 0; i < raw.count; ++i) {
            if (raw.items[i].remote_index == r) {
                list->items[list->count++] = raw.items[i];
                break;
            }
        }
    }

    int extra_start = list->count;
    for (int i = 0; i < raw.count && list->count < CK_MAX_SOUNDFONTS; ++i) {
        if (raw.items[i].remote_index < 0 && raw.items[i].status != CK_SF_CUSTOM) {
            list->items[list->count++] = raw.items[i];
        }
    }
    if (list->count - extra_start > 1) {
        qsort(&list->items[extra_start], (size_t)(list->count - extra_start),
              sizeof(CkSoundFontEntry), cmp_noncatalog_entries);
    }

    for (int i = 0; i < raw.count && list->count < CK_MAX_SOUNDFONTS; ++i) {
        if (raw.items[i].remote_index < 0 && raw.items[i].status == CK_SF_CUSTOM) {
            list->items[list->count++] = raw.items[i];
        }
    }
}

bool ck_soundfont_resolve_active_path(const CkMidiConfig *cfg, char *out_path, size_t out_len)
{
    if (!out_path || out_len == 0) return false;
    out_path[0] = '\0';

    if (cfg && cfg->soundfont[0] && ck_soundfont_validate_file(cfg->soundfont)) {
        snprintf(out_path, out_len, "%s", cfg->soundfont);
        return true;
    }

    CkSoundFontList list;
    ck_soundfont_catalog_scan(&list);

    /* Prefer TimGM6mb.sf2 if installed anywhere */
    for (int i = 0; i < list.count; ++i) {
        if (list.items[i].status != CK_SF_AVAILABLE_ONLINE &&
            strcasecmp(list.items[i].filename, "TimGM6mb.sf2") == 0) {
            snprintf(out_path, out_len, "%s", list.items[i].path);
            return true;
        }
    }

    /* Otherwise pick the first installed valid SoundFont */
    for (int i = 0; i < list.count; ++i) {
        if (list.items[i].status != CK_SF_AVAILABLE_ONLINE && list.items[i].path[0]) {
            snprintf(out_path, out_len, "%s", list.items[i].path);
            return true;
        }
    }
    return false;
}

bool ck_soundfont_add_custom_path(const char *sf_path)
{
    if (!ck_soundfont_validate_file(sf_path)) return false;

    char canon[PATH_MAX];
    const char *use_path = sf_path;
    if (realpath(sf_path, canon) != NULL) {
        use_path = canon;
    }

    char list_path[1024];
    config_build_path(list_path, sizeof(list_path), CUSTOM_LIST_FILENAME);

    /* Ensure config dir exists by touching dummy or creating parent */
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", list_path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = '\0';
        mkdir(dir, 0700);
    }

    FILE *rfp = fopen(list_path, "r");
    if (rfp) {
        char line[1024];
        while (fgets(line, sizeof(line), rfp)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (strcmp(line, use_path) == 0) {
                fclose(rfp);
                return true;
            }
        }
        fclose(rfp);
    }

    FILE *afp = fopen(list_path, "a");
    if (!afp) return false;
    fprintf(afp, "%s\n", use_path);
    fclose(afp);
    return true;
}

bool ck_soundfont_remove_entry(const CkSoundFontEntry *entry)
{
    if (!entry || !entry->path[0]) return false;

    if (entry->status == CK_SF_DOWNLOADED) {
        return unlink(entry->path) == 0;
    }

    if (entry->status == CK_SF_CUSTOM) {
        char list_path[1024];
        config_build_path(list_path, sizeof(list_path), CUSTOM_LIST_FILENAME);
        FILE *rfp = fopen(list_path, "r");
        if (!rfp) return false;

        char tmp_path[1100];
        snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", list_path);
        FILE *wfp = fopen(tmp_path, "w");
        if (!wfp) {
            fclose(rfp);
            return false;
        }
        char line[1024];
        while (fgets(line, sizeof(line), rfp)) {
            char clean[1024];
            snprintf(clean, sizeof(clean), "%s", line);
            size_t l = strlen(clean);
            while (l > 0 && (clean[l - 1] == '\n' || clean[l - 1] == '\r')) clean[--l] = '\0';
            if (strcmp(clean, entry->path) != 0 && clean[0] != '\0') {
                fprintf(wfp, "%s\n", clean);
            }
        }
        fclose(rfp);
        fclose(wfp);
        return rename(tmp_path, list_path) == 0;
    }

    return false;
}
