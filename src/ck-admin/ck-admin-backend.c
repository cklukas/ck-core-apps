/*
 * ck-admin-backend.c - XDG mimeapps.list + .desktop handler discovery,
 *                      org.freedesktop.timedate1 D-Bus client, and
 *                      org.freedesktop.fwupd D-Bus client for ck-admin.
 */

#define _GNU_SOURCE
#include "ck-admin.h"

#include <ctype.h>
#include <dbus/dbus.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void safe_copy(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_sz) len = dst_sz - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void trim_inplace(char *s) {
    if (!s) return;
    char *p = s;
    while (*p && isspace((unsigned char)*p)) p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
}

static void json_esc(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    size_t j = 0;
    if (!src) src = "";
    for (size_t i = 0; src[i] && j + 2 < dst_sz; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            if (j + 3 >= dst_sz) break;
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c < 0x20) {
            dst[j++] = ' ';
        } else {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

static DBusBusType admin_dbus_type(void) {
    const char *e1 = getenv("CK_ADMIN_SESSION_BUS");
    if (e1 && strcmp(e1, "1") == 0) return DBUS_BUS_SESSION;
    const char *e2 = getenv("CK_STATUS_SYSTEM_BUS");
    if (e2 && strcmp(e2, "session") == 0) return DBUS_BUS_SESSION;
    return DBUS_BUS_SYSTEM;
}

/* -------------------------------------------------------------------------
 * 1. Default Applications (mimeapps.list & XDG .desktop Discovery)
 * ------------------------------------------------------------------------- */
static const char *const k_mimes_web[]    = {"x-scheme-handler/http", "x-scheme-handler/https", "text/html"};
static const char *const k_mimes_mail[]   = {"x-scheme-handler/mailto", "message/rfc822"};
static const char *const k_mimes_files[]  = {"inode/directory"};
static const char *const k_mimes_editor[] = {"text/plain"};
static const char *const k_mimes_pdf[]    = {"application/pdf"};
static const char *const k_mimes_image[]  = {"image/png", "image/jpeg", "image/webp"};

const char *ck_admin_category_slug(CkDefaultAppCategory cat) {
    switch (cat) {
        case CK_DEFAULT_WEB:    return "web";
        case CK_DEFAULT_MAIL:   return "mail";
        case CK_DEFAULT_FILES:  return "files";
        case CK_DEFAULT_EDITOR: return "editor";
        case CK_DEFAULT_PDF:    return "pdf";
        case CK_DEFAULT_IMAGE:  return "image";
        default:                return "web";
    }
}

const char *ck_admin_category_label(CkDefaultAppCategory cat) {
    switch (cat) {
        case CK_DEFAULT_WEB:    return "Web Browser";
        case CK_DEFAULT_MAIL:   return "Mail Client";
        case CK_DEFAULT_FILES:  return "File Manager";
        case CK_DEFAULT_EDITOR: return "Text Editor";
        case CK_DEFAULT_PDF:    return "PDF Viewer";
        case CK_DEFAULT_IMAGE:  return "Image Viewer";
        default:                return "Application";
    }
}

int ck_admin_category_from_slug(const char *slug) {
    if (!slug) return -1;
    if (strcasecmp(slug, "web") == 0 || strcasecmp(slug, "browser") == 0) return CK_DEFAULT_WEB;
    if (strcasecmp(slug, "mail") == 0 || strcasecmp(slug, "email") == 0) return CK_DEFAULT_MAIL;
    if (strcasecmp(slug, "files") == 0 || strcasecmp(slug, "file-manager") == 0) return CK_DEFAULT_FILES;
    if (strcasecmp(slug, "editor") == 0 || strcasecmp(slug, "text") == 0) return CK_DEFAULT_EDITOR;
    if (strcasecmp(slug, "pdf") == 0) return CK_DEFAULT_PDF;
    if (strcasecmp(slug, "image") == 0 || strcasecmp(slug, "viewer") == 0) return CK_DEFAULT_IMAGE;
    return -1;
}

const char *const *ck_admin_category_mimes(CkDefaultAppCategory cat, int *out_count) {
    switch (cat) {
        case CK_DEFAULT_WEB:
            if (out_count) *out_count = (int)(sizeof(k_mimes_web) / sizeof(k_mimes_web[0]));
            return k_mimes_web;
        case CK_DEFAULT_MAIL:
            if (out_count) *out_count = (int)(sizeof(k_mimes_mail) / sizeof(k_mimes_mail[0]));
            return k_mimes_mail;
        case CK_DEFAULT_FILES:
            if (out_count) *out_count = (int)(sizeof(k_mimes_files) / sizeof(k_mimes_files[0]));
            return k_mimes_files;
        case CK_DEFAULT_EDITOR:
            if (out_count) *out_count = (int)(sizeof(k_mimes_editor) / sizeof(k_mimes_editor[0]));
            return k_mimes_editor;
        case CK_DEFAULT_PDF:
            if (out_count) *out_count = (int)(sizeof(k_mimes_pdf) / sizeof(k_mimes_pdf[0]));
            return k_mimes_pdf;
        case CK_DEFAULT_IMAGE:
            if (out_count) *out_count = (int)(sizeof(k_mimes_image) / sizeof(k_mimes_image[0]));
            return k_mimes_image;
        default:
            if (out_count) *out_count = 0;
            return NULL;
    }
}

static void resolve_mimeapps_path(char *out, size_t out_sz) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        mkdir(xdg, 0755);
        snprintf(out, out_sz, "%.480s/mimeapps.list", xdg);
        return;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) home = "/var/tmp";
    char cfg[480];
    snprintf(cfg, sizeof(cfg), "%.460s/.config", home);
    mkdir(cfg, 0755);
    snprintf(out, out_sz, "%.480s/mimeapps.list", cfg);
}

static bool token_list_contains(const char *semi_list, const char *needle) {
    if (!semi_list || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    const char *p = semi_list;
    while (*p) {
        while (*p == ';' || isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *end = p;
        while (*end && *end != ';') end++;
        size_t len = (size_t)(end - p);
        while (len > 0 && isspace((unsigned char)p[len - 1])) len--;
        if (len == nlen && strncasecmp(p, needle, len) == 0) return true;
        p = (*end == ';') ? end + 1 : end;
    }
    return false;
}

static void add_candidate_unique(CkCategoryChoices *ch, const char *desktop_id,
                                 const char *name, const char *exec_cmd) {
    if (!ch || !desktop_id || !desktop_id[0]) return;
    for (int i = 0; i < ch->candidate_count; ++i) {
        if (strcmp(ch->candidates[i].desktop_id, desktop_id) == 0) {
            if (!ch->candidates[i].name[0] && name && name[0]) {
                safe_copy(ch->candidates[i].name, sizeof(ch->candidates[i].name), name);
            }
            return;
        }
    }
    if (ch->candidate_count >= CK_ADMIN_MAX_CANDIDATES) return;
    CkDesktopHandler *h = &ch->candidates[ch->candidate_count++];
    memset(h, 0, sizeof(*h));
    safe_copy(h->desktop_id, sizeof(h->desktop_id), desktop_id);
    safe_copy(h->name, sizeof(h->name), (name && name[0]) ? name : desktop_id);
    safe_copy(h->exec_cmd, sizeof(h->exec_cmd), exec_cmd ? exec_cmd : "");
}

static void scan_desktop_dir(CkDefaultAppsState *st, const char *dir_path) {
    if (!st || !dir_path || !dir_path[0]) return;
    DIR *dp = opendir(dir_path);
    if (!dp) return;

    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        size_t dlen = strlen(ent->d_name);
        if (dlen <= 8 || strcmp(ent->d_name + dlen - 8, ".desktop") != 0) continue;

        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        FILE *fp = fopen(full, "r");
        if (!fp) continue;

        bool in_entry = false;
        bool is_app = false;
        bool hidden = false;
        char name[128] = {0};
        char exec_cmd[128] = {0};
        char mimes[1024] = {0};
        char cats[512] = {0};

        char line[1024];
        while (fgets(line, sizeof(line), fp)) {
            trim_inplace(line);
            if (!line[0] || line[0] == '#') continue;
            if (line[0] == '[') {
                in_entry = (strcmp(line, "[Desktop Entry]") == 0);
                continue;
            }
            if (!in_entry) continue;
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            const char *k = line;
            const char *v = eq + 1;
            if (strcmp(k, "Type") == 0) {
                is_app = (strcmp(v, "Application") == 0);
            } else if (strcmp(k, "NoDisplay") == 0 || strcmp(k, "Hidden") == 0) {
                if (strcasecmp(v, "true") == 0) hidden = true;
            } else if (strcmp(k, "Name") == 0 && !name[0]) {
                safe_copy(name, sizeof(name), v);
            } else if (strcmp(k, "Exec") == 0 && !exec_cmd[0]) {
                safe_copy(exec_cmd, sizeof(exec_cmd), v);
            } else if (strcmp(k, "MimeType") == 0) {
                safe_copy(mimes, sizeof(mimes), v);
            } else if (strcmp(k, "Categories") == 0) {
                safe_copy(cats, sizeof(cats), v);
            }
        }
        fclose(fp);

        if (!is_app || hidden) continue;

        for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
            int nm = 0;
            const char *const *ml = ck_admin_category_mimes((CkDefaultAppCategory)c, &nm);
            bool matched = false;
            for (int m = 0; m < nm && !matched; ++m) {
                if (token_list_contains(mimes, ml[m])) matched = true;
            }
            if (!matched) {
                if (c == CK_DEFAULT_WEB && token_list_contains(cats, "WebBrowser")) matched = true;
                else if (c == CK_DEFAULT_MAIL && token_list_contains(cats, "Email")) matched = true;
                else if (c == CK_DEFAULT_FILES && token_list_contains(cats, "FileManager")) matched = true;
                else if (c == CK_DEFAULT_EDITOR && token_list_contains(cats, "TextEditor")) matched = true;
            }
            if (matched) {
                add_candidate_unique(&st->categories[c], ent->d_name, name, exec_cmd);
            }
        }
    }
    closedir(dp);
}

static void first_desktop_from_value(const char *val, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!val) return;
    while (*val == ';' || isspace((unsigned char)*val)) val++;
    const char *end = val;
    while (*end && *end != ';') end++;
    size_t len = (size_t)(end - val);
    while (len > 0 && isspace((unsigned char)val[len - 1])) len--;
    if (len >= out_sz) len = out_sz - 1;
    memcpy(out, val, len);
    out[len] = '\0';
}

void ck_admin_defaults_load(CkDefaultAppsState *state) {
    if (!state) return;
    memset(state, 0, sizeof(*state));
    resolve_mimeapps_path(state->mimeapps_path, sizeof(state->mimeapps_path));

    const char *override_dirs = getenv("CK_ADMIN_APPLICATIONS_DIRS");
    if (override_dirs && override_dirs[0]) {
        char copy[2048];
        safe_copy(copy, sizeof(copy), override_dirs);
        char *sv = NULL;
        for (char *d = strtok_r(copy, ":", &sv); d; d = strtok_r(NULL, ":", &sv)) {
            scan_desktop_dir(state, d);
        }
    } else {
        const char *xdg_data = getenv("XDG_DATA_HOME");
        const char *home = getenv("HOME");
        char d1[PATH_MAX];
        if (xdg_data && xdg_data[0]) {
            snprintf(d1, sizeof(d1), "%s/applications", xdg_data);
            scan_desktop_dir(state, d1);
        } else if (home && home[0]) {
            snprintf(d1, sizeof(d1), "%s/.local/share/applications", home);
            scan_desktop_dir(state, d1);
        }
        scan_desktop_dir(state, "/usr/local/share/applications");
        scan_desktop_dir(state, "/usr/share/applications");
        scan_desktop_dir(state, "data/applications");
    }

    /* Built-in CK Core / CDE fallbacks so every category always has sensible choices */
    add_candidate_unique(&state->categories[CK_DEFAULT_WEB], "ck-browser.desktop", "CK-Core Web Browser", "ck-browser");
    add_candidate_unique(&state->categories[CK_DEFAULT_MAIL], "dtmail.desktop", "CDE Mailer (dtmail)", "dtmail");
    add_candidate_unique(&state->categories[CK_DEFAULT_FILES], "dtfile.desktop", "CDE File Manager (dtfile)", "dtfile");
    add_candidate_unique(&state->categories[CK_DEFAULT_EDITOR], "dtpad.desktop", "CDE Text Editor (dtpad)", "dtpad");
    add_candidate_unique(&state->categories[CK_DEFAULT_PDF], "ck-pdf.desktop", "CK-Core PDF Viewer", "ck-pdf");
    add_candidate_unique(&state->categories[CK_DEFAULT_IMAGE], "ck-view.desktop", "CK-Core Image Viewer", "ck-view");

    /* Parse ~/.config/mimeapps.list */
    FILE *fp = fopen(state->mimeapps_path, "r");
    if (fp) {
        enum { SEC_OTHER = 0, SEC_DEFAULT = 1, SEC_ADDED = 2 } sec = SEC_OTHER;
        char line[1024];
        while (fgets(line, sizeof(line), fp)) {
            trim_inplace(line);
            if (!line[0] || line[0] == '#') continue;
            if (line[0] == '[') {
                if (strcasecmp(line, "[Default Applications]") == 0) sec = SEC_DEFAULT;
                else if (strcasecmp(line, "[Added Associations]") == 0) sec = SEC_ADDED;
                else sec = SEC_OTHER;
                continue;
            }
            if (sec == SEC_OTHER) continue;
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            char *mime = line;
            char *val = eq + 1;
            trim_inplace(mime);
            trim_inplace(val);
            char desk[128];
            first_desktop_from_value(val, desk, sizeof(desk));
            if (!desk[0]) continue;

            for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
                int nm = 0;
                const char *const *ml = ck_admin_category_mimes((CkDefaultAppCategory)c, &nm);
                if (nm > 0 && strcasecmp(mime, ml[0]) == 0) {
                    if (sec == SEC_DEFAULT || !state->categories[c].current_desktop[0]) {
                        safe_copy(state->categories[c].current_desktop,
                                  sizeof(state->categories[c].current_desktop), desk);
                        add_candidate_unique(&state->categories[c], desk, desk, "");
                    }
                }
            }
        }
        fclose(fp);
    }

    for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
        if (!state->categories[c].current_desktop[0] && state->categories[c].candidate_count > 0) {
            safe_copy(state->categories[c].current_desktop,
                      sizeof(state->categories[c].current_desktop),
                      state->categories[c].candidates[0].desktop_id);
        }
    }
}

bool ck_admin_defaults_set(CkDefaultAppsState *state, CkDefaultAppCategory cat, const char *desktop_id) {
    if (!state || cat < 0 || cat >= CK_DEFAULT_COUNT || !desktop_id || !desktop_id[0]) return false;
    char norm[128];
    if (strstr(desktop_id, ".desktop") != NULL) {
        safe_copy(norm, sizeof(norm), desktop_id);
    } else {
        snprintf(norm, sizeof(norm), "%s.desktop", desktop_id);
    }
    safe_copy(state->categories[cat].current_desktop,
              sizeof(state->categories[cat].current_desktop), norm);
    add_candidate_unique(&state->categories[cat], norm, norm, "");
    return true;
}

static bool is_managed_mime(const char *mime) {
    for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
        int nm = 0;
        const char *const *ml = ck_admin_category_mimes((CkDefaultAppCategory)c, &nm);
        for (int m = 0; m < nm; ++m) {
            if (strcasecmp(mime, ml[m]) == 0) return true;
        }
    }
    return false;
}

typedef struct {
    char key[128];
    char val[256];
} KvPair;

bool ck_admin_defaults_save(const CkDefaultAppsState *state) {
    if (!state) return false;
    char path[PATH_MAX];
    if (state->mimeapps_path[0]) {
        safe_copy(path, sizeof(path), state->mimeapps_path);
    } else {
        resolve_mimeapps_path(path, sizeof(path));
    }

    KvPair extra_def[128];
    int n_extra_def = 0;
    KvPair extra_add[128];
    int n_extra_add = 0;
    char other_lines[64][256];
    int n_other_lines = 0;

    FILE *in = fopen(path, "r");
    if (in) {
        enum { SEC_NONE = 0, SEC_DEF = 1, SEC_ADD = 2, SEC_OTHER = 3 } sec = SEC_NONE;
        char raw[512];
        while (fgets(raw, sizeof(raw), in)) {
            char line[512];
            safe_copy(line, sizeof(line), raw);
            trim_inplace(line);
            if (!line[0] || line[0] == '#') continue;
            if (line[0] == '[') {
                if (strcasecmp(line, "[Default Applications]") == 0) sec = SEC_DEF;
                else if (strcasecmp(line, "[Added Associations]") == 0) sec = SEC_ADD;
                else {
                    sec = SEC_OTHER;
                    if (n_other_lines < 64) {
                        safe_copy(other_lines[n_other_lines++], sizeof(other_lines[0]), line);
                    }
                }
                continue;
            }
            if (sec == SEC_OTHER) {
                if (n_other_lines < 64) {
                    safe_copy(other_lines[n_other_lines++], sizeof(other_lines[0]), line);
                }
                continue;
            }
            char *eq = strchr(line, '=');
            if (!eq) continue;
            *eq = '\0';
            char *k = line, *v = eq + 1;
            trim_inplace(k);
            trim_inplace(v);
            if (is_managed_mime(k)) continue;
            if (sec == SEC_DEF && n_extra_def < 128) {
                safe_copy(extra_def[n_extra_def].key, sizeof(extra_def[0].key), k);
                safe_copy(extra_def[n_extra_def].val, sizeof(extra_def[0].val), v);
                n_extra_def++;
            } else if (sec == SEC_ADD && n_extra_add < 128) {
                safe_copy(extra_add[n_extra_add].key, sizeof(extra_add[0].key), k);
                safe_copy(extra_add[n_extra_add].val, sizeof(extra_add[0].val), v);
                n_extra_add++;
            }
        }
        fclose(in);
    }

    char tmp[PATH_MAX + 32];
    snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
    FILE *out = fopen(tmp, "w");
    if (!out) return false;

    fprintf(out, "[Default Applications]\n");
    for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
        const char *desk = state->categories[c].current_desktop;
        if (!desk[0]) continue;
        int nm = 0;
        const char *const *ml = ck_admin_category_mimes((CkDefaultAppCategory)c, &nm);
        for (int m = 0; m < nm; ++m) {
            fprintf(out, "%s=%s\n", ml[m], desk);
        }
    }
    for (int i = 0; i < n_extra_def; ++i) {
        fprintf(out, "%s=%s\n", extra_def[i].key, extra_def[i].val);
    }

    fprintf(out, "\n[Added Associations]\n");
    for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
        const char *desk = state->categories[c].current_desktop;
        if (!desk[0]) continue;
        int nm = 0;
        const char *const *ml = ck_admin_category_mimes((CkDefaultAppCategory)c, &nm);
        for (int m = 0; m < nm; ++m) {
            fprintf(out, "%s=%s;\n", ml[m], desk);
        }
    }
    for (int i = 0; i < n_extra_add; ++i) {
        fprintf(out, "%s=%s\n", extra_add[i].key, extra_add[i].val);
    }

    if (n_other_lines > 0) {
        fprintf(out, "\n");
        for (int i = 0; i < n_other_lines; ++i) {
            fprintf(out, "%s\n", other_lines[i]);
        }
    }

    if (fclose(out) != 0) {
        unlink(tmp);
        return false;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

/* -------------------------------------------------------------------------
 * 2. Date, Time & NTP (org.freedesktop.timedate1)
 * ------------------------------------------------------------------------- */
static bool dbus_prop_get_string(DBusConnection *conn, const char *dest, const char *path,
                                 const char *iface, const char *prop, char *out, size_t out_sz) {
    out[0] = '\0';
    DBusMessage *msg = dbus_message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Get");
    if (!msg) return false;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 800, &err);
    dbus_error_free(&err);
    dbus_message_unref(msg);
    if (!rep) return false;
    DBusMessageIter it, sub;
    bool ok = false;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &sub);
        if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_STRING) {
            const char *s = NULL;
            dbus_message_iter_get_basic(&sub, &s);
            if (s) {
                safe_copy(out, out_sz, s);
                ok = true;
            }
        }
    }
    dbus_message_unref(rep);
    return ok;
}

static bool dbus_prop_get_bool(DBusConnection *conn, const char *dest, const char *path,
                               const char *iface, const char *prop, bool *out) {
    DBusMessage *msg = dbus_message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Get");
    if (!msg) return false;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 800, &err);
    dbus_error_free(&err);
    dbus_message_unref(msg);
    if (!rep) return false;
    DBusMessageIter it, sub;
    bool ok = false;
    if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &sub);
        if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_BOOLEAN) {
            dbus_bool_t b = FALSE;
            dbus_message_iter_get_basic(&sub, &b);
            *out = (b != FALSE);
            ok = true;
        }
    }
    dbus_message_unref(rep);
    return ok;
}

static int cmp_tz_str(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

static void add_tz_unique(CkDateTimeState *st, const char *tz) {
    if (!st || !tz || !tz[0] || st->tz_count >= CK_ADMIN_MAX_TIMEZONES) return;
    for (int i = 0; i < st->tz_count; ++i) {
        if (strcmp(st->timezones[i], tz) == 0) return;
    }
    safe_copy(st->timezones[st->tz_count++], sizeof(st->timezones[0]), tz);
}

static void load_zone_list(CkDateTimeState *st) {
    st->tz_count = 0;
    add_tz_unique(st, "UTC");
    if (st->timezone[0]) add_tz_unique(st, st->timezone);

    const char *env_tab = getenv("CK_ADMIN_ZONE_TAB");
    const char *tabs[3] = {
        (env_tab && env_tab[0]) ? env_tab : "/usr/share/zoneinfo/zone1970.tab",
        "/usr/share/zoneinfo/zone.tab",
        NULL
    };
    for (int t = 0; tabs[t]; ++t) {
        FILE *fp = fopen(tabs[t], "r");
        if (!fp) continue;
        char line[512];
        while (fgets(line, sizeof(line), fp) && st->tz_count < CK_ADMIN_MAX_TIMEZONES) {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            char *sv = NULL;
            char *c1 = strtok_r(line, "\t\r\n", &sv);
            char *c2 = strtok_r(NULL, "\t\r\n", &sv);
            char *tz = strtok_r(NULL, "\t\r\n", &sv);
            (void)c1; (void)c2;
            if (tz && tz[0]) add_tz_unique(st, tz);
        }
        fclose(fp);
        if (st->tz_count > 4) break;
    }

    static const char *const k_fallback_tzs[] = {
        "America/Chicago", "America/Denver", "America/Los_Angeles", "America/New_York",
        "Asia/Seoul", "Asia/Singapore", "Asia/Tokyo", "Australia/Sydney",
        "Europe/Berlin", "Europe/London", "Europe/Paris", "Europe/Zurich"
    };
    for (size_t i = 0; i < sizeof(k_fallback_tzs) / sizeof(k_fallback_tzs[0]); ++i) {
        add_tz_unique(st, k_fallback_tzs[i]);
    }
    if (st->tz_count > 1) {
        qsort(st->timezones, (size_t)st->tz_count, sizeof(st->timezones[0]), cmp_tz_str);
    }
}

void ck_admin_datetime_load(CkDateTimeState *state) {
    if (!state) return;
    memset(state, 0, sizeof(*state));
    safe_copy(state->timezone, sizeof(state->timezone), "UTC");
    state->can_ntp = true;

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(admin_dbus_type(), &err);
    dbus_error_free(&err);
    if (conn) {
        char tz[128] = {0};
        if (dbus_prop_get_string(conn, "org.freedesktop.timedate1", "/org/freedesktop/timedate1",
                                 "org.freedesktop.timedate1", "Timezone", tz, sizeof(tz)) && tz[0]) {
            safe_copy(state->timezone, sizeof(state->timezone), tz);
            state->available = true;
        }
        bool b = false;
        if (dbus_prop_get_bool(conn, "org.freedesktop.timedate1", "/org/freedesktop/timedate1",
                               "org.freedesktop.timedate1", "NTP", &b)) {
            state->ntp_enabled = b;
            state->available = true;
        }
        if (dbus_prop_get_bool(conn, "org.freedesktop.timedate1", "/org/freedesktop/timedate1",
                               "org.freedesktop.timedate1", "NTPSynchronized", &b)) {
            state->ntp_synchronized = b;
        }
        if (dbus_prop_get_bool(conn, "org.freedesktop.timedate1", "/org/freedesktop/timedate1",
                               "org.freedesktop.timedate1", "CanNTP", &b)) {
            state->can_ntp = b;
        }
        dbus_connection_unref(conn);
    }

    if (!state->available) {
        FILE *fp = fopen("/etc/timezone", "r");
        if (fp) {
            if (fgets(state->timezone, sizeof(state->timezone), fp)) {
                trim_inplace(state->timezone);
            }
            fclose(fp);
        } else {
            char link_buf[PATH_MAX];
            ssize_t r = readlink("/etc/localtime", link_buf, sizeof(link_buf) - 1);
            if (r > 0) {
                link_buf[r] = '\0';
                const char *zi = strstr(link_buf, "zoneinfo/");
                if (zi) safe_copy(state->timezone, sizeof(state->timezone), zi + 9);
            }
        }
    }

    time_t now = time(NULL);
    struct tm ltm, utm;
    if (localtime_r(&now, &ltm)) {
        strftime(state->local_time_str, sizeof(state->local_time_str), "%Y-%m-%d %H:%M:%S %Z", &ltm);
    }
    if (gmtime_r(&now, &utm)) {
        strftime(state->utc_time_str, sizeof(state->utc_time_str), "%Y-%m-%d %H:%M:%S UTC", &utm);
    }

    snprintf(state->status_msg, sizeof(state->status_msg),
             state->available
                 ? "Connected to org.freedesktop.timedate1 (%s)"
                 : "org.freedesktop.timedate1 unavailable (read-only local clock fallback)",
             state->ntp_synchronized ? "NTP Synchronized"
                                     : (state->ntp_enabled ? "NTP Active" : "Manual Clock"));
    load_zone_list(state);
}

bool ck_admin_datetime_set_timezone(CkDateTimeState *state, const char *tz,
                                    char *err_buf, size_t err_sz) {
    if (err_buf && err_sz > 0) err_buf[0] = '\0';
    if (!tz || !tz[0]) return false;

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(admin_dbus_type(), &err);
    if (!conn) {
        if (err_buf && err_sz > 0) safe_copy(err_buf, err_sz, err.message ? err.message : "D-Bus unavailable");
        dbus_error_free(&err);
        return false;
    }

    DBusMessage *msg = dbus_message_new_method_call(
        "org.freedesktop.timedate1",
        "/org/freedesktop/timedate1",
        "org.freedesktop.timedate1",
        "SetTimezone"
    );
    dbus_bool_t interactive = TRUE;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &tz, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID);

    dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 2500, &err);
    dbus_message_unref(msg);
    if (!rep) {
        if (err_buf && err_sz > 0) safe_copy(err_buf, err_sz, err.message ? err.message : "SetTimezone failed");
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_unref(rep);
    dbus_connection_unref(conn);
    if (state) ck_admin_datetime_load(state);
    return true;
}

bool ck_admin_datetime_set_ntp(CkDateTimeState *state, bool enabled,
                               char *err_buf, size_t err_sz) {
    if (err_buf && err_sz > 0) err_buf[0] = '\0';

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(admin_dbus_type(), &err);
    if (!conn) {
        if (err_buf && err_sz > 0) safe_copy(err_buf, err_sz, err.message ? err.message : "D-Bus unavailable");
        dbus_error_free(&err);
        return false;
    }

    DBusMessage *msg = dbus_message_new_method_call(
        "org.freedesktop.timedate1",
        "/org/freedesktop/timedate1",
        "org.freedesktop.timedate1",
        "SetNTP"
    );
    dbus_bool_t use_ntp = enabled ? TRUE : FALSE;
    dbus_bool_t interactive = TRUE;
    dbus_message_append_args(msg, DBUS_TYPE_BOOLEAN, &use_ntp, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID);

    dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 2500, &err);
    dbus_message_unref(msg);
    if (!rep) {
        if (err_buf && err_sz > 0) safe_copy(err_buf, err_sz, err.message ? err.message : "SetNTP failed");
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_unref(rep);
    dbus_connection_unref(conn);
    if (state) ck_admin_datetime_load(state);
    return true;
}

/* -------------------------------------------------------------------------
 * 3. Firmware Updates (org.freedesktop.fwupd)
 * ------------------------------------------------------------------------- */
static void query_fwupd_device_releases(DBusConnection *conn, CkFwDevice *dev) {
    if (!conn || !dev || !dev->device_id[0]) return;
    DBusMessage *msg = dbus_message_new_method_call(
        "org.freedesktop.fwupd",
        "/",
        "org.freedesktop.fwupd",
        "GetReleases"
    );
    if (!msg) return;
    const char *did = dev->device_id;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &did, DBUS_TYPE_INVALID);
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 800, &err);
    dbus_error_free(&err);
    dbus_message_unref(msg);
    if (!rep) return;

    DBusMessageIter root, arr;
    if (dbus_message_iter_init(rep, &root) && dbus_message_iter_get_arg_type(&root) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&root, &arr);
        while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_ARRAY) {
            DBusMessageIter dict;
            dbus_message_iter_recurse(&arr, &dict);
            char rel_ver[64] = {0};
            while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter kv, var;
                const char *k = NULL;
                dbus_message_iter_recurse(&dict, &kv);
                if (dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_STRING) {
                    dbus_message_iter_get_basic(&kv, &k);
                }
                dbus_message_iter_next(&kv);
                if (k && dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_VARIANT) {
                    dbus_message_iter_recurse(&kv, &var);
                    if (strcmp(k, "Version") == 0 && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
                        const char *s = NULL;
                        dbus_message_iter_get_basic(&var, &s);
                        safe_copy(rel_ver, sizeof(rel_ver), s);
                    }
                }
                dbus_message_iter_next(&dict);
            }
            if (rel_ver[0] && strcmp(rel_ver, dev->version) != 0) {
                safe_copy(dev->available_version, sizeof(dev->available_version), rel_ver);
                dev->has_update = true;
                break;
            }
            dbus_message_iter_next(&arr);
        }
    }
    dbus_message_unref(rep);
}

void ck_admin_firmware_load(CkFirmwareState *state) {
    if (!state) return;
    memset(state, 0, sizeof(*state));

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(admin_dbus_type(), &err);
    dbus_error_free(&err);
    if (!conn) {
        safe_copy(state->status_msg, sizeof(state->status_msg),
                  "D-Bus unavailable — cannot contact org.freedesktop.fwupd");
        return;
    }

    char dver[64] = {0};
    if (dbus_prop_get_string(conn, "org.freedesktop.fwupd", "/",
                             "org.freedesktop.fwupd", "DaemonVersion",
                             dver, sizeof(dver)) && dver[0]) {
        safe_copy(state->daemon_version, sizeof(state->daemon_version), dver);
        state->available = true;
    }

    DBusMessage *msg = dbus_message_new_method_call(
        "org.freedesktop.fwupd",
        "/",
        "org.freedesktop.fwupd",
        "GetDevices"
    );
    if (msg) {
        dbus_error_init(&err);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 1500, &err);
        dbus_error_free(&err);
        dbus_message_unref(msg);
        if (rep) {
            state->available = true;
            DBusMessageIter root, arr;
            if (dbus_message_iter_init(rep, &root) &&
                dbus_message_iter_get_arg_type(&root) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&root, &arr);
                while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_ARRAY &&
                       state->device_count < CK_ADMIN_MAX_FW_DEVICES) {
                    CkFwDevice *dv = &state->devices[state->device_count];
                    memset(dv, 0, sizeof(*dv));

                    DBusMessageIter dict;
                    dbus_message_iter_recurse(&arr, &dict);
                    while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
                        DBusMessageIter kv, var;
                        const char *k = NULL;
                        dbus_message_iter_recurse(&dict, &kv);
                        if (dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_STRING) {
                            dbus_message_iter_get_basic(&kv, &k);
                        }
                        dbus_message_iter_next(&kv);
                        if (k && dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_VARIANT) {
                            dbus_message_iter_recurse(&kv, &var);
                            int vt = dbus_message_iter_get_arg_type(&var);
                            if (strcmp(k, "DeviceId") == 0 && vt == DBUS_TYPE_STRING) {
                                const char *s = NULL;
                                dbus_message_iter_get_basic(&var, &s);
                                safe_copy(dv->device_id, sizeof(dv->device_id), s);
                            } else if (strcmp(k, "Name") == 0 && vt == DBUS_TYPE_STRING) {
                                const char *s = NULL;
                                dbus_message_iter_get_basic(&var, &s);
                                safe_copy(dv->name, sizeof(dv->name), s);
                            } else if (strcmp(k, "Vendor") == 0 && vt == DBUS_TYPE_STRING) {
                                const char *s = NULL;
                                dbus_message_iter_get_basic(&var, &s);
                                safe_copy(dv->vendor, sizeof(dv->vendor), s);
                            } else if (strcmp(k, "Version") == 0 && vt == DBUS_TYPE_STRING) {
                                const char *s = NULL;
                                dbus_message_iter_get_basic(&var, &s);
                                safe_copy(dv->version, sizeof(dv->version), s);
                            } else if (strcmp(k, "Summary") == 0 && vt == DBUS_TYPE_STRING) {
                                const char *s = NULL;
                                dbus_message_iter_get_basic(&var, &s);
                                safe_copy(dv->summary, sizeof(dv->summary), s);
                            } else if (strcmp(k, "ReleaseVersion") == 0 && vt == DBUS_TYPE_STRING) {
                                const char *s = NULL;
                                dbus_message_iter_get_basic(&var, &s);
                                if (s && s[0]) {
                                    safe_copy(dv->available_version, sizeof(dv->available_version), s);
                                    dv->has_update = true;
                                }
                            } else if (strcmp(k, "Flags") == 0 &&
                                       (vt == DBUS_TYPE_UINT64 || vt == DBUS_TYPE_UINT32)) {
                                uint64_t fl = 0;
                                if (vt == DBUS_TYPE_UINT64) {
                                    dbus_uint64_t u64 = 0;
                                    dbus_message_iter_get_basic(&var, &u64);
                                    fl = (uint64_t)u64;
                                } else {
                                    dbus_uint32_t u32 = 0;
                                    dbus_message_iter_get_basic(&var, &u32);
                                    fl = (uint64_t)u32;
                                }
                                if ((fl & (1ULL << 1)) != 0) dv->updatable = true;
                            }
                        }
                        dbus_message_iter_next(&dict);
                    }

                    if (dv->name[0] || dv->device_id[0]) {
                        if (!dv->name[0]) safe_copy(dv->name, sizeof(dv->name), dv->device_id);
                        if (!dv->version[0]) safe_copy(dv->version, sizeof(dv->version), "n/a");
                        if (dv->updatable && !dv->has_update) {
                            query_fwupd_device_releases(conn, dv);
                        }
                        if (dv->has_update) state->updates_count++;
                        state->device_count++;
                    }
                    dbus_message_iter_next(&arr);
                }
            }
            dbus_message_unref(rep);
        }
    }

    dbus_connection_unref(conn);

    if (!state->available) {
        safe_copy(state->status_msg, sizeof(state->status_msg),
                  "fwupd service (org.freedesktop.fwupd) is not active on this machine.");
    } else {
        snprintf(state->status_msg, sizeof(state->status_msg),
                 "fwupd %s — %d hardware device(s) enumerated, %d firmware update(s) available.",
                 state->daemon_version[0] ? state->daemon_version : "active",
                 state->device_count, state->updates_count);
    }
}

bool ck_admin_firmware_refresh(CkFirmwareState *state, char *err_buf, size_t err_sz) {
    if (err_buf && err_sz > 0) err_buf[0] = '\0';

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(admin_dbus_type(), &err);
    if (!conn) {
        if (err_buf && err_sz > 0) safe_copy(err_buf, err_sz, err.message ? err.message : "D-Bus unavailable");
        dbus_error_free(&err);
        return false;
    }

    bool ok = false;
    DBusMessage *msg = dbus_message_new_method_call(
        "org.freedesktop.fwupd",
        "/",
        "org.freedesktop.fwupd",
        "RefreshMetadata"
    );
    if (msg) {
        dbus_error_init(&err);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 2500, &err);
        dbus_error_free(&err);
        dbus_message_unref(msg);
        if (rep) {
            dbus_message_unref(rep);
            ok = true;
        }
    }
    dbus_connection_unref(conn);

    if (!ok && getenv("CK_ADMIN_SESSION_BUS") == NULL) {
        /* Real system fallback: invoke fwupdmgr refresh --force non-blocking if installed */
        int rc = system("command -v fwupdmgr >/dev/null 2>&1 && fwupdmgr refresh >/dev/null 2>&1");
        if (rc == 0) ok = true;
    }

    if (state) {
        ck_admin_firmware_load(state);
        if (ok) {
            snprintf(state->status_msg, sizeof(state->status_msg),
                     "Metadata refreshed — fwupd %s (%d device(s), %d update(s)).",
                     state->daemon_version[0] ? state->daemon_version : "active",
                     state->device_count, state->updates_count);
        }
    }
    return ok;
}

void ck_admin_model_load_all(CkAdminModel *model) {
    if (!model) return;
    ck_admin_defaults_load(&model->defaults);
    ck_admin_datetime_load(&model->datetime);
    ck_admin_firmware_load(&model->firmware);
}

void ck_admin_format_summary_json(const CkAdminModel *model, const char *tab_slug,
                                  char *out, size_t out_sz) {
    if (!model || !out || out_sz == 0) return;
    char tz_e[160], fver_e[96], tab_e[48];
    json_esc(model->datetime.timezone, tz_e, sizeof(tz_e));
    json_esc(model->firmware.daemon_version, fver_e, sizeof(fver_e));
    json_esc(tab_slug ? tab_slug : "default-apps", tab_e, sizeof(tab_e));

    size_t off = 0;
    off += (size_t)snprintf(
        out + off, out_sz - off,
        "{\"tab\":\"%s\",\"defaults\":{",
        tab_e
    );
    for (int c = 0; c < CK_DEFAULT_COUNT && off + 160 < out_sz; ++c) {
        char d_e[160];
        json_esc(model->defaults.categories[c].current_desktop, d_e, sizeof(d_e));
        off += (size_t)snprintf(
            out + off, out_sz - off,
            "%s\"%s\":\"%s\"",
            c > 0 ? "," : "",
            ck_admin_category_slug((CkDefaultAppCategory)c),
            d_e
        );
    }
    off += (size_t)snprintf(
        out + off, out_sz - off,
        "},\"datetime\":{\"available\":%s,\"timezone\":\"%s\",\"ntp\":%s,\"ntp_synced\":%s},"
        "\"firmware\":{\"available\":%s,\"daemon_version\":\"%s\",\"updates_count\":%d,\"devices\":[",
        model->datetime.available ? "true" : "false",
        tz_e,
        model->datetime.ntp_enabled ? "true" : "false",
        model->datetime.ntp_synchronized ? "true" : "false",
        model->firmware.available ? "true" : "false",
        fver_e,
        model->firmware.updates_count
    );
    for (int i = 0; i < model->firmware.device_count && off + 280 < out_sz; ++i) {
        const CkFwDevice *dv = &model->firmware.devices[i];
        char id_e[128], nm_e[160], vr_e[96], av_e[96];
        json_esc(dv->device_id, id_e, sizeof(id_e));
        json_esc(dv->name, nm_e, sizeof(nm_e));
        json_esc(dv->version, vr_e, sizeof(vr_e));
        json_esc(dv->available_version, av_e, sizeof(av_e));
        off += (size_t)snprintf(
            out + off, out_sz - off,
            "%s{\"id\":\"%s\",\"name\":\"%s\",\"version\":\"%s\",\"available_version\":\"%s\","
            "\"updatable\":%s,\"has_update\":%s}",
            i > 0 ? "," : "",
            id_e, nm_e, vr_e, av_e,
            dv->updatable ? "true" : "false",
            dv->has_update ? "true" : "false"
        );
    }
    snprintf(out + off, out_sz - off, "]}}");
}
