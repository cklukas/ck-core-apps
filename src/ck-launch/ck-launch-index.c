/*
 * ck-launch-index.c - XDG .desktop Application Indexer, Fuzzy Search Ranker,
 *                     CDE Settings/Action Catalog & Inline Expression Evaluator.
 */

#define _GNU_SOURCE
#include "ck-launch-index.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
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
    char *start = s;
    while (*start && isspace((unsigned char)*start)) start++;
    if (start != s) memmove(s, start, strlen(start) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
}

static void append_shell_quoted(char *dst, size_t dst_sz, const char *arg) {
    if (!dst || dst_sz == 0 || !arg) return;
    size_t cur = strlen(dst);
    if (cur + 3 >= dst_sz) return;
    dst[cur++] = '\'';
    for (const char *p = arg; *p; ++p) {
        if (*p == '\'') {
            if (cur + 5 >= dst_sz) break;
            memcpy(dst + cur, "'\\''", 4);
            cur += 4;
        } else {
            if (cur + 2 >= dst_sz) break;
            dst[cur++] = *p;
        }
    }
    if (cur + 1 < dst_sz) dst[cur++] = '\'';
    dst[cur] = '\0';
}

void ck_launch_expand_exec(
    const char *raw_exec,
    const char *app_name,
    const char *icon_name,
    const char *desktop_path,
    const char *single_arg,
    char *out_cmd,
    size_t out_sz
) {
    if (!out_cmd || out_sz == 0) return;
    out_cmd[0] = '\0';
    if (!raw_exec || !raw_exec[0]) return;

    size_t out = 0;
    bool inserted_arg = false;

    for (const char *p = raw_exec; *p && out + 1 < out_sz; ++p) {
        if (*p == '%' && p[1] != '\0') {
            char code = p[1];
            p++;
            if (code == '%') {
                out_cmd[out++] = '%';
                out_cmd[out] = '\0';
            } else if (code == 'f' || code == 'F' || code == 'u' || code == 'U') {
                if (single_arg && single_arg[0]) {
                    out_cmd[out] = '\0';
                    append_shell_quoted(out_cmd, out_sz, single_arg);
                    out = strlen(out_cmd);
                    inserted_arg = true;
                }
            } else if (code == 'c') {
                if (app_name && app_name[0]) {
                    out_cmd[out] = '\0';
                    append_shell_quoted(out_cmd, out_sz, app_name);
                    out = strlen(out_cmd);
                }
            } else if (code == 'i') {
                if (icon_name && icon_name[0]) {
                    out_cmd[out] = '\0';
                    size_t cur = strlen(out_cmd);
                    if (cur + 8 < out_sz) {
                        memcpy(out_cmd + cur, "--icon ", 7);
                        out_cmd[cur + 7] = '\0';
                        append_shell_quoted(out_cmd, out_sz, icon_name);
                        out = strlen(out_cmd);
                    }
                }
            } else if (code == 'k') {
                if (desktop_path && desktop_path[0]) {
                    out_cmd[out] = '\0';
                    append_shell_quoted(out_cmd, out_sz, desktop_path);
                    out = strlen(out_cmd);
                }
            }
            /* Deprecated codes (%d, %D, %n, %N, %v, %m) are stripped cleanly */
        } else {
            out_cmd[out++] = *p;
            out_cmd[out] = '\0';
        }
    }

    if (single_arg && single_arg[0] && !inserted_arg) {
        size_t cur = strlen(out_cmd);
        if (cur + 2 < out_sz) {
            out_cmd[cur++] = ' ';
            out_cmd[cur] = '\0';
            append_shell_quoted(out_cmd, out_sz, single_arg);
        }
    }
    trim_inplace(out_cmd);
}

static void map_xdg_category(const char *cats, char *out_cat, size_t out_sz) {
    if (!cats || !cats[0]) {
        safe_copy(out_cat, out_sz, "Utilities");
        return;
    }
    if (strstr(cats, "Network") || strstr(cats, "WebBrowser") || strstr(cats, "Email")) {
        safe_copy(out_cat, out_sz, "Internet & Web");
    } else if (strstr(cats, "Office") || strstr(cats, "Viewer") || strstr(cats, "Publishing")) {
        safe_copy(out_cat, out_sz, "Office & Documents");
    } else if (strstr(cats, "Graphics") || strstr(cats, "Photography")) {
        safe_copy(out_cat, out_sz, "Graphics & Imaging");
    } else if (strstr(cats, "AudioVideo") || strstr(cats, "Audio") || strstr(cats, "Video")) {
        safe_copy(out_cat, out_sz, "Sound & Video");
    } else if (strstr(cats, "Development") || strstr(cats, "IDE")) {
        safe_copy(out_cat, out_sz, "Development");
    } else if (strstr(cats, "Game")) {
        safe_copy(out_cat, out_sz, "Games");
    } else if (strstr(cats, "Settings") || strstr(cats, "System") || strstr(cats, "PackageManager")) {
        safe_copy(out_cat, out_sz, "System & Settings");
    } else {
        safe_copy(out_cat, out_sz, "Utilities");
    }
}

static bool token_list_contains(const char *semi_list, const char *needle) {
    if (!semi_list || !needle) return false;
    size_t nlen = strlen(needle);
    const char *p = semi_list;
    while (*p) {
        while (*p == ';' || isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *end = p;
        while (*end && *end != ';') end++;
        size_t tlen = (size_t)(end - p);
        while (tlen > 0 && isspace((unsigned char)p[tlen - 1])) tlen--;
        if (tlen == nlen && strncasecmp(p, needle, nlen) == 0) return true;
        p = (*end == ';') ? end + 1 : end;
    }
    return false;
}

static bool prog_exists_in_path(const char *prog) {
    if (!prog || !prog[0]) return false;
    if (strchr(prog, '/')) {
        return access(prog, X_OK) == 0;
    }
    const char *path_env = getenv("PATH");
    if (!path_env || !path_env[0]) path_env = "/usr/dt/bin:/usr/local/bin:/usr/bin:/bin";
    const char *p = path_env;
    while (*p) {
        const char *colon = strchr(p, ':');
        size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
        if (dlen > 0 && dlen < 512) {
            char cand[640];
            memcpy(cand, p, dlen);
            cand[dlen] = '/';
            safe_copy(cand + dlen + 1, sizeof(cand) - dlen - 1, prog);
            if (access(cand, X_OK) == 0) return true;
        }
        if (!colon) break;
        p = colon + 1;
    }
    return false;
}

bool ck_launch_parse_desktop_file(
    const char *path,
    const char *desktop_id,
    CkLaunchItem *out_item
) {
    if (!path || !out_item) return false;
    FILE *fp = fopen(path, "r");
    if (!fp) return false;

    memset(out_item, 0, sizeof(*out_item));
    out_item->kind = CK_ITEM_APP;
    safe_copy(out_item->id, sizeof(out_item->id), desktop_id ? desktop_id : path);

    bool in_entry = false;
    bool seen_entry = false;
    bool hidden = false;
    bool no_display = false;
    char type_val[64] = "";
    char name_c[128] = "";
    char name_loc[128] = "";
    char generic_c[128] = "";
    char comment_c[192] = "";
    char raw_exec[512] = "";
    char try_exec[256] = "";
    char keywords[192] = "";
    char categories[192] = "";
    char only_show[128] = "";
    char not_show[128] = "";

    const char *lang_env = getenv("LC_MESSAGES");
    if (!lang_env || !lang_env[0]) lang_env = getenv("LANG");
    char lang_short[8] = "";
    if (lang_env && lang_env[0] && strcmp(lang_env, "C") != 0 && strcmp(lang_env, "POSIX") != 0) {
        size_t i = 0;
        while (lang_env[i] && lang_env[i] != '_' && lang_env[i] != '.' && lang_env[i] != '@' && i + 1 < sizeof(lang_short)) {
            lang_short[i] = lang_env[i];
            i++;
        }
        lang_short[i] = '\0';
    }

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        trim_inplace(line);
        if (line[0] == '\0' || line[0] == '#') continue;
        if (line[0] == '[') {
            if (strcmp(line, "[Desktop Entry]") == 0) {
                in_entry = true;
                seen_entry = true;
            } else {
                in_entry = false;
            }
            continue;
        }
        if (!in_entry) continue;

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        trim_inplace(key);
        trim_inplace(val);

        if (strcmp(key, "Type") == 0) {
            safe_copy(type_val, sizeof(type_val), val);
        } else if (strcmp(key, "Hidden") == 0) {
            hidden = (strcasecmp(val, "true") == 0);
        } else if (strcmp(key, "NoDisplay") == 0) {
            no_display = (strcasecmp(val, "true") == 0);
        } else if (strcmp(key, "Terminal") == 0) {
            out_item->terminal = (strcasecmp(val, "true") == 0);
        } else if (strcmp(key, "Name") == 0) {
            safe_copy(name_c, sizeof(name_c), val);
        } else if (lang_short[0] && strncmp(key, "Name[", 5) == 0) {
            char tag[16];
            snprintf(tag, sizeof(tag), "Name[%s]", lang_short);
            if (strcmp(key, tag) == 0) safe_copy(name_loc, sizeof(name_loc), val);
        } else if (strcmp(key, "GenericName") == 0) {
            safe_copy(generic_c, sizeof(generic_c), val);
        } else if (strcmp(key, "Comment") == 0) {
            safe_copy(comment_c, sizeof(comment_c), val);
        } else if (strcmp(key, "Exec") == 0) {
            safe_copy(raw_exec, sizeof(raw_exec), val);
        } else if (strcmp(key, "TryExec") == 0) {
            safe_copy(try_exec, sizeof(try_exec), val);
        } else if (strcmp(key, "Path") == 0) {
            safe_copy(out_item->work_dir, sizeof(out_item->work_dir), val);
        } else if (strcmp(key, "Icon") == 0) {
            safe_copy(out_item->icon_name, sizeof(out_item->icon_name), val);
        } else if (strcmp(key, "Keywords") == 0) {
            safe_copy(keywords, sizeof(keywords), val);
        } else if (strcmp(key, "Categories") == 0) {
            safe_copy(categories, sizeof(categories), val);
        } else if (strcmp(key, "OnlyShowIn") == 0) {
            safe_copy(only_show, sizeof(only_show), val);
        } else if (strcmp(key, "NotShowIn") == 0) {
            safe_copy(not_show, sizeof(not_show), val);
        }
    }
    fclose(fp);

    if (!seen_entry || hidden || no_display) return false;
    if (type_val[0] && strcmp(type_val, "Application") != 0) return false;

    /* Respect NotShowIn=CDE; allow OnlyShowIn when CDE is included (note: GNOME Settings
     * panels often set OnlyShowIn=GNOME;Ubuntu; so skip desktop-specific internals). */
    if (not_show[0] && token_list_contains(not_show, "CDE")) return false;
    if (only_show[0] && !token_list_contains(only_show, "CDE")) return false;

    if (try_exec[0] && !prog_exists_in_path(try_exec)) return false;

    const char *chosen_name = name_loc[0] ? name_loc : name_c;
    if (!chosen_name[0] || !raw_exec[0]) return false;

    safe_copy(out_item->title, sizeof(out_item->title), chosen_name);
    if (generic_c[0] && strcasecmp(generic_c, chosen_name) != 0) {
        safe_copy(out_item->subtitle, sizeof(out_item->subtitle), generic_c);
    } else if (comment_c[0]) {
        safe_copy(out_item->subtitle, sizeof(out_item->subtitle), comment_c);
    } else {
        map_xdg_category(categories, out_item->subtitle, sizeof(out_item->subtitle));
    }

    map_xdg_category(categories, out_item->category, sizeof(out_item->category));
    snprintf(out_item->keywords, sizeof(out_item->keywords), "%s %s %s",
             keywords, categories, comment_c);

    ck_launch_expand_exec(
        raw_exec, chosen_name, out_item->icon_name, path, NULL,
        out_item->exec_cmd, sizeof(out_item->exec_cmd)
    );
    return out_item->exec_cmd[0] != '\0';
}

static bool catalog_has_id(const CkLaunchCatalog *cat, const char *id) {
    for (int i = 0; i < cat->count; ++i) {
        if (strcmp(cat->items[i].id, id) == 0) return true;
    }
    return false;
}

static void add_builtin_item(
    CkLaunchCatalog *cat,
    CkLaunchKind kind,
    const char *id,
    const char *title,
    const char *subtitle,
    const char *keywords,
    const char *category,
    const char *exec_cmd
) {
    if (!cat || cat->count >= CK_LAUNCH_MAX_ITEMS) return;
    if (catalog_has_id(cat, id)) return;
    CkLaunchItem *it = &cat->items[cat->count++];
    memset(it, 0, sizeof(*it));
    it->kind = kind;
    safe_copy(it->id, sizeof(it->id), id);
    safe_copy(it->title, sizeof(it->title), title);
    safe_copy(it->subtitle, sizeof(it->subtitle), subtitle);
    safe_copy(it->keywords, sizeof(it->keywords), keywords);
    safe_copy(it->category, sizeof(it->category), category);
    safe_copy(it->exec_cmd, sizeof(it->exec_cmd), exec_cmd);
}

static void scan_xdg_app_dir_recursive(
    CkLaunchCatalog *cat,
    const char *base_dir,
    const char *rel_prefix,
    int depth
) {
    if (!cat || !base_dir || depth > 3 || cat->count >= CK_LAUNCH_MAX_ITEMS) return;

    char full_dir[1024];
    if (rel_prefix && rel_prefix[0]) {
        snprintf(full_dir, sizeof(full_dir), "%s/%s", base_dir, rel_prefix);
    } else {
        safe_copy(full_dir, sizeof(full_dir), base_dir);
    }

    DIR *d = opendir(full_dir);
    if (!d) return;

    struct dirent *de;
    while ((de = readdir(d)) != NULL && cat->count < CK_LAUNCH_MAX_ITEMS) {
        if (de->d_name[0] == '.') continue;

        char child_path[1280];
        snprintf(child_path, sizeof(child_path), "%s/%s", full_dir, de->d_name);

        struct stat st;
        if (stat(child_path, &st) != 0) continue;

        if (S_ISDIR(st.st_mode)) {
            char next_rel[512];
            if (rel_prefix && rel_prefix[0]) {
                snprintf(next_rel, sizeof(next_rel), "%s/%s", rel_prefix, de->d_name);
            } else {
                safe_copy(next_rel, sizeof(next_rel), de->d_name);
            }
            scan_xdg_app_dir_recursive(cat, base_dir, next_rel, depth + 1);
            continue;
        }

        size_t nlen = strlen(de->d_name);
        if (nlen <= 8 || strcmp(de->d_name + nlen - 8, ".desktop") != 0) continue;

        /* Per XDG Desktop Entry spec, subdirectory slashes become '-' in Desktop File ID */
        char desktop_id[128];
        if (rel_prefix && rel_prefix[0]) {
            char flat_prefix[96];
            safe_copy(flat_prefix, sizeof(flat_prefix), rel_prefix);
            for (char *c = flat_prefix; *c; ++c) {
                if (*c == '/') *c = '-';
            }
            snprintf(desktop_id, sizeof(desktop_id), "%s-%s", flat_prefix, de->d_name);
        } else {
            safe_copy(desktop_id, sizeof(desktop_id), de->d_name);
        }

        if (catalog_has_id(cat, desktop_id)) continue;

        CkLaunchItem parsed;
        if (ck_launch_parse_desktop_file(child_path, desktop_id, &parsed)) {
            cat->items[cat->count++] = parsed;
        }
    }
    closedir(d);
}

void ck_launch_catalog_load(CkLaunchCatalog *cat) {
    if (!cat) return;
    cat->count = 0;

    /* 1. Scan XDG .desktop directories first (user XDG_DATA_HOME overrides system XDG_DATA_DIRS) */
    const char *xdg_home = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    char user_apps[1024] = "";
    if (xdg_home && xdg_home[0]) {
        snprintf(user_apps, sizeof(user_apps), "%s/applications", xdg_home);
    } else if (home && home[0]) {
        snprintf(user_apps, sizeof(user_apps), "%s/.local/share/applications", home);
    }
    if (user_apps[0]) {
        scan_xdg_app_dir_recursive(cat, user_apps, "", 0);
    }

    const char *xdg_dirs = getenv("XDG_DATA_DIRS");
    char dirs_buf[2048];
    if (xdg_dirs && xdg_dirs[0]) {
        safe_copy(dirs_buf, sizeof(dirs_buf), xdg_dirs);
    } else {
        safe_copy(
            dirs_buf, sizeof(dirs_buf),
            "/usr/local/share:/usr/share:/var/lib/flatpak/exports/share:/var/lib/snapd/desktop"
        );
    }

    char *saveptr = NULL;
    for (char *tok = strtok_r(dirs_buf, ":", &saveptr); tok; tok = strtok_r(NULL, ":", &saveptr)) {
        if (!tok[0]) continue;
        char app_dir[1024];
        snprintf(app_dir, sizeof(app_dir), "%s/applications", tok);
        scan_xdg_app_dir_recursive(cat, app_dir, "", 0);
    }

    /* 2. Built-in CDE Settings Panels & Desktop Actions */
    add_builtin_item(
        cat, CK_ITEM_ACTION, "cde.appmanager",
        "Application Manager", "Browse categorized CDE & XDG Desktop Applications",
        "apps launcher programs desktop_apps dtappmgr", "CDE Desktop",
        "/usr/dt/bin/dtaction Dtappmgr 2>/dev/null || /usr/dt/bin/dtfile"
    );
    add_builtin_item(
        cat, CK_ITEM_ACTION, "cde.dtfile",
        "File Manager (dtfile)", "Browse folders, Shelf bookmarks & Trash",
        "files folders explorer directory browser", "CDE Desktop",
        "/usr/dt/bin/dtfile"
    );
    add_builtin_item(
        cat, CK_ITEM_ACTION, "cde.dtterm",
        "Terminal (dtterm)", "CDE Terminal Emulator",
        "shell console bash zsh command prompt", "CDE Desktop",
        "/usr/dt/bin/dtterm"
    );
    add_builtin_item(
        cat, CK_ITEM_SETTINGS, "cde.dtstyle",
        "Style Manager", "Colors, Fonts, Backdrop, Keyboard, Mouse, Windows & Screen",
        "settings preferences theme palette appearance dark light", "System & Settings",
        "/usr/dt/bin/dtstyle"
    );
    add_builtin_item(
        cat, CK_ITEM_SETTINGS, "cde.dtstyle.monitors",
        "Monitors & Display Scaling", "Configure resolution, multi-monitor layout & HiDPI scale",
        "screen resolution dpi scalerandr monitors display", "System & Settings",
        "/usr/dt/bin/dtaction DtstyleDisplay 2>/dev/null || /usr/dt/bin/dtstyle"
    );
    add_builtin_item(
        cat, CK_ITEM_SETTINGS, "cde.ck-status",
        "System Status, Wi-Fi, Bluetooth & Notifications", "Power, Network, Bluetooth & Tray Console",
        "battery ac power wifi network bluetooth notifications tray status", "System & Settings",
        "ck-status"
    );
    add_builtin_item(
        cat, CK_ITEM_ACTION, "cde.ck-mixer",
        "Audio Mixer (ck-mixer)", "Adjust output volume & audio channels",
        "sound speaker volume mute alsa pipewire audio", "Sound & Video",
        "ck-mixer"
    );
    add_builtin_item(
        cat, CK_ITEM_ACTION, "cde.ck-tasks",
        "Task Manager (ck-tasks)", "Monitor processes, CPU/memory performance & services",
        "processes top htop system monitor cpu ram services", "System & Settings",
        "ck-tasks"
    );
    add_builtin_item(
        cat, CK_ITEM_ACTION, "cde.ck-grab",
        "Screen Grabber (ck-grab)", "Capture full screen or active window screenshots",
        "screenshot capture printscreen png xpm", "Graphics & Imaging",
        "ck-grab"
    );
    add_builtin_item(
        cat, CK_ITEM_ACTION, "cde.ck-calc",
        "Calculator (ck-calc)", "Basic & Scientific Motif Calculator",
        "math scientific arithmetic hex", "Utilities",
        "ck-calc"
    );
    add_builtin_item(
        cat, CK_ITEM_ACTION, "cde.lock",
        "Lock Display", "Lock the current Wayland or X11 CDE session",
        "lock screen security password away", "CDE Desktop",
        "/usr/dt/bin/dtaction LockDisplay"
    );

    /* 3. Software Center discovery (Ubuntu App Center / GNOME Software / Synaptic) */
    const char *stores[][3] = {
        {"snap-store",     "Ubuntu App Center",       "Browse & install Ubuntu Snap and DEB packages"},
        {"gnome-software", "Software Center",         "Browse, install & update Linux applications"},
        {"synaptic",       "Synaptic Package Manager","Install & manage APT/Debian packages"},
        {"plasma-discover","Discover Software Center","Browse & install Linux applications"},
    };
    bool found_store = false;
    for (size_t i = 0; i < sizeof(stores) / sizeof(stores[0]); ++i) {
        if (prog_exists_in_path(stores[i][0])) {
            add_builtin_item(
                cat, CK_ITEM_SETTINGS, "cde.software-center",
                stores[i][1], stores[i][2],
                "app center store install packages apt snap software updates",
                "System & Settings", stores[i][0]
            );
            found_store = true;
            break;
        }
    }
    if (!found_store && prog_exists_in_path("apt")) {
        add_builtin_item(
            cat, CK_ITEM_SETTINGS, "cde.apt-updates",
            "Check & Install System Updates (APT)", "Open terminal to review upgradable Ubuntu packages",
            "software center store install packages apt upgrade security updates",
            "System & Settings",
            "/usr/dt/bin/dtterm -title 'System Package Updates' -e sh -c "
            "'echo \"=== Upgradable APT Packages ===\"; apt list --upgradable 2>/dev/null; "
            "echo \"\"; echo \"Run: sudo apt update && sudo apt upgrade\"; exec ${SHELL:-/bin/sh}'"
        );
    }
}

/* -------------------------------------------------------------------------
 * Recursive-Descent Inline Calculator Evaluator
 * ------------------------------------------------------------------------- */
typedef struct {
    const char *p;
    bool ok;
    int ops_or_funcs;
} MathParser;

static void skip_ws(MathParser *mp) {
    while (*mp->p && isspace((unsigned char)*mp->p)) mp->p++;
}

static double parse_expr(MathParser *mp);

static double parse_primary(MathParser *mp) {
    skip_ws(mp);
    if (!mp->ok) return 0.0;

    if (*mp->p == '(') {
        mp->p++;
        double v = parse_expr(mp);
        skip_ws(mp);
        if (*mp->p != ')') {
            mp->ok = false;
            return 0.0;
        }
        mp->p++;
        return v;
    }

    if (isalpha((unsigned char)*mp->p)) {
        char ident[32];
        size_t n = 0;
        while (isalpha((unsigned char)*mp->p) && n + 1 < sizeof(ident)) {
            ident[n++] = (char)tolower((unsigned char)*mp->p++);
        }
        ident[n] = '\0';
        skip_ws(mp);

        if (strcmp(ident, "pi") == 0) {
            mp->ops_or_funcs++;
            return 3.14159265358979323846;
        }
        if (strcmp(ident, "e") == 0 && *mp->p != '(') {
            mp->ops_or_funcs++;
            return 2.71828182845904523536;
        }

        if (*mp->p != '(') {
            mp->ok = false;
            return 0.0;
        }
        mp->p++;
        double arg = parse_expr(mp);
        skip_ws(mp);
        if (*mp->p != ')') {
            mp->ok = false;
            return 0.0;
        }
        mp->p++;
        mp->ops_or_funcs++;

        if (strcmp(ident, "sqrt") == 0) {
            if (arg < 0.0) { mp->ok = false; return 0.0; }
            return sqrt(arg);
        } else if (strcmp(ident, "sin") == 0) {
            return sin(arg);
        } else if (strcmp(ident, "cos") == 0) {
            return cos(arg);
        } else if (strcmp(ident, "tan") == 0) {
            return tan(arg);
        } else if (strcmp(ident, "abs") == 0) {
            return fabs(arg);
        } else if (strcmp(ident, "ln") == 0) {
            if (arg <= 0.0) { mp->ok = false; return 0.0; }
            return log(arg);
        } else if (strcmp(ident, "log") == 0) {
            if (arg <= 0.0) { mp->ok = false; return 0.0; }
            return log10(arg);
        }
        mp->ok = false;
        return 0.0;
    }

    char *endptr = NULL;
    if (mp->p[0] == '0' && (mp->p[1] == 'x' || mp->p[1] == 'X')) {
        unsigned long long hv = strtoull(mp->p, &endptr, 16);
        if (endptr == mp->p) {
            mp->ok = false;
            return 0.0;
        }
        mp->p = endptr;
        mp->ops_or_funcs++;
        return (double)hv;
    }

    double val = strtod(mp->p, &endptr);
    if (endptr == mp->p) {
        mp->ok = false;
        return 0.0;
    }
    mp->p = endptr;
    return val;
}

static double parse_unary(MathParser *mp) {
    skip_ws(mp);
    if (*mp->p == '+') {
        mp->p++;
        mp->ops_or_funcs++;
        return parse_unary(mp);
    }
    if (*mp->p == '-') {
        mp->p++;
        mp->ops_or_funcs++;
        return -parse_unary(mp);
    }
    return parse_primary(mp);
}

static double parse_power(MathParser *mp) {
    double base = parse_unary(mp);
    skip_ws(mp);
    if (mp->ok && *mp->p == '^') {
        mp->p++;
        mp->ops_or_funcs++;
        double exp_val = parse_power(mp);
        return pow(base, exp_val);
    }
    return base;
}

static double parse_term(MathParser *mp) {
    double left = parse_power(mp);
    while (mp->ok) {
        skip_ws(mp);
        char op = *mp->p;
        if (op != '*' && op != '/' && op != '%') break;
        mp->p++;
        mp->ops_or_funcs++;
        double right = parse_power(mp);
        if (!mp->ok) return 0.0;
        if (op == '*') {
            left *= right;
        } else if (op == '/') {
            if (fabs(right) < 1e-15) {
                mp->ok = false;
                return 0.0;
            }
            left /= right;
        } else {
            if (fabs(right) < 1e-15) {
                mp->ok = false;
                return 0.0;
            }
            left = fmod(left, right);
        }
    }
    return left;
}

static double parse_expr(MathParser *mp) {
    double left = parse_term(mp);
    while (mp->ok) {
        skip_ws(mp);
        char op = *mp->p;
        if (op != '+' && op != '-') break;
        mp->p++;
        mp->ops_or_funcs++;
        double right = parse_term(mp);
        if (op == '+') left += right;
        else left -= right;
    }
    return left;
}

bool ck_launch_eval_math(const char *expr, double *out_val, char *out_formatted, size_t out_sz) {
    if (!expr) return false;
    const char *s = expr;
    while (*s && isspace((unsigned char)*s)) s++;
    bool explicit_eq = false;
    if (*s == '=') {
        explicit_eq = true;
        s++;
        while (*s && isspace((unsigned char)*s)) s++;
    }
    if (!*s) return false;

    MathParser mp = {.p = s, .ok = true, .ops_or_funcs = 0};
    double res = parse_expr(&mp);
    skip_ws(&mp);
    if (!mp.ok || *mp.p != '\0' || !isfinite(res)) return false;
    if (!explicit_eq && mp.ops_or_funcs == 0) return false;

    if (fabs(res) < 1e-15) res = 0.0;
    if (out_val) *out_val = res;

    if (out_formatted && out_sz > 0) {
        double rounded = round(res);
        if (fabs(res - rounded) < 1e-11 && fabs(res) < 9.0e15) {
            snprintf(out_formatted, out_sz, "%.0f", rounded);
        } else {
            snprintf(out_formatted, out_sz, "%.10g", res);
        }
    }
    return true;
}

/* -------------------------------------------------------------------------
 * Fuzzy Search Scoring
 * ------------------------------------------------------------------------- */
static int score_field(const char *q_low, size_t qlen, const char *text, int weight, bool allow_subseq) {
    if (!text || !text[0] || qlen == 0) return 0;

    char t_low[256];
    size_t tlen = 0;
    while (text[tlen] && tlen + 1 < sizeof(t_low)) {
        t_low[tlen] = (char)tolower((unsigned char)text[tlen]);
        tlen++;
    }
    t_low[tlen] = '\0';

    if (strcmp(t_low, q_low) == 0) return 1200 * weight;
    if (strncmp(t_low, q_low, qlen) == 0) return (950 - (int)(tlen > 80 ? 80 : tlen)) * weight;

    /* Word-boundary substring match */
    const char *sub = strstr(t_low, q_low);
    if (sub) {
        bool word_start = (sub == t_low) || !isalnum((unsigned char)sub[-1]);
        if (word_start) return 750 * weight;
        return 520 * weight;
    }

    if (!allow_subseq || qlen < 2 || qlen > 12) return 0;

    /* Ordered subsequence match on titles (preferring word boundaries & consecutive chars) */
    size_t qi = 0;
    int bonus = 0;
    int streak = 0;
    size_t first_pos = 0, last_pos = 0;
    for (size_t ti = 0; ti < tlen && qi < qlen; ++ti) {
        if (t_low[ti] == q_low[qi]) {
            if (qi == 0) first_pos = ti;
            last_pos = ti;
            bool wb = (ti == 0) || !isalnum((unsigned char)t_low[ti - 1]);
            bonus += wb ? 35 : 8;
            bonus += streak * 18;
            streak++;
            qi++;
        } else {
            streak = 0;
        }
    }
    if (qi == qlen && (last_pos - first_pos) <= qlen * 4 + 4) {
        return (150 + bonus) * weight;
    }
    return 0;
}

int ck_launch_fuzzy_score(const char *query, const CkLaunchItem *item) {
    if (!item) return 0;
    if (!query) return 1;

    char q_buf[128];
    safe_copy(q_buf, sizeof(q_buf), query);
    trim_inplace(q_buf);
    if (q_buf[0] == '\0') {
        if (item->kind == CK_ITEM_WINDOW) return 500;
        if (item->kind == CK_ITEM_ACTION || item->kind == CK_ITEM_SETTINGS) return 300;
        return 200;
    }

    for (char *c = q_buf; *c; ++c) *c = (char)tolower((unsigned char)*c);

    /* Multi-token AND query: every whitespace-separated token must match at least one field */
    int total = 0;
    char *saveptr = NULL;
    for (char *tok = strtok_r(q_buf, " \t", &saveptr); tok; tok = strtok_r(NULL, " \t", &saveptr)) {
        size_t tlen = strlen(tok);
        int best = score_field(tok, tlen, item->title, 4, true);
        int s_id = score_field(tok, tlen, item->id, 2, false);
        int s_sub = score_field(tok, tlen, item->subtitle, 2, false);
        int s_kw = score_field(tok, tlen, item->keywords, 1, false);
        if (s_id > best) best = s_id;
        if (s_sub > best) best = s_sub;
        if (s_kw > best) best = s_kw;
        if (best <= 0) return 0;
        total += best;
    }

    if (item->kind == CK_ITEM_WINDOW) total += 120;
    return total;
}

static int cmp_matches_desc(const void *a, const void *b) {
    const CkLaunchMatch *ma = (const CkLaunchMatch *)a;
    const CkLaunchMatch *mb = (const CkLaunchMatch *)b;
    if (ma->score != mb->score) return (mb->score > ma->score) ? 1 : -1;
    return strcasecmp(ma->item.title, mb->item.title);
}

int ck_launch_query(
    const CkLaunchCatalog *cat,
    const CkLaunchItem *windows,
    int window_count,
    const char *query,
    CkLaunchMatch *out_matches,
    int max_matches
) {
    if (!out_matches || max_matches <= 0) return 0;
    int out_n = 0;

    char formatted[64];
    double val = 0.0;
    if (query && ck_launch_eval_math(query, &val, formatted, sizeof(formatted))) {
        CkLaunchMatch *m = &out_matches[out_n++];
        memset(m, 0, sizeof(*m));
        m->item_index = -1;
        m->score = 1000000;
        m->item.kind = CK_ITEM_CALC;
        safe_copy(m->item.id, sizeof(m->item.id), "calc.result");
        snprintf(m->item.title, sizeof(m->item.title), "= %s", formatted);
        safe_copy(m->item.subtitle, sizeof(m->item.subtitle), "Calculator result (Enter copies to clipboard)");
        safe_copy(m->item.exec_cmd, sizeof(m->item.exec_cmd), formatted);
    }

    /* Collect all candidate matches into a temporary buffer so we sort globally before truncating */
    int cap = CK_LAUNCH_MAX_ITEMS + CK_LAUNCH_MAX_WINDOWS;
    CkLaunchMatch *pool = calloc((size_t)cap, sizeof(CkLaunchMatch));
    if (!pool) return out_n;
    int pool_n = 0;

    if (windows && window_count > 0) {
        for (int i = 0; i < window_count && pool_n < cap; ++i) {
            int sc = ck_launch_fuzzy_score(query, &windows[i]);
            if (sc > 0) {
                pool[pool_n].item_index = i;
                pool[pool_n].score = sc;
                pool[pool_n].item = windows[i];
                pool_n++;
            }
        }
    }

    if (cat) {
        for (int i = 0; i < cat->count && pool_n < cap; ++i) {
            int sc = ck_launch_fuzzy_score(query, &cat->items[i]);
            if (sc > 0) {
                pool[pool_n].item_index = i;
                pool[pool_n].score = sc;
                pool[pool_n].item = cat->items[i];
                pool_n++;
            }
        }
    }

    if (pool_n > 1) {
        qsort(pool, (size_t)pool_n, sizeof(CkLaunchMatch), cmp_matches_desc);
    }

    for (int i = 0; i < pool_n && out_n < max_matches; ++i) {
        out_matches[out_n++] = pool[i];
    }
    free(pool);
    return out_n;
}

bool ck_launch_spawn_item_with_token(const CkLaunchItem *item, const char *activation_token) {
    if (!item || !item->exec_cmd[0]) return false;

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        setsid();
        pid_t pid2 = fork();
        if (pid2 < 0) _exit(127);
        if (pid2 > 0) _exit(0);

        if (activation_token && activation_token[0]) {
            setenv("XDG_ACTIVATION_TOKEN", activation_token, 1);
            setenv("DESKTOP_STARTUP_ID", activation_token, 1);
        }

        if (item->work_dir[0]) {
            if (chdir(item->work_dir) != 0) {
                /* Keep current directory if target Path= does not exist */
            }
        }
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            if (devnull > 2) close(devnull);
        }

        if (item->terminal) {
            if (access("/usr/dt/bin/dtterm", X_OK) == 0) {
                execl("/usr/dt/bin/dtterm", "dtterm", "-title", item->title,
                      "-e", "/bin/sh", "-c", item->exec_cmd, (char *)NULL);
            }
            execlp("xterm", "xterm", "-T", item->title, "-e", "/bin/sh", "-c", item->exec_cmd, (char *)NULL);
        }
        execl("/bin/sh", "sh", "-c", item->exec_cmd, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    (void)waitpid(pid, &status, 0);
    return true;
}

bool ck_launch_spawn_item(const CkLaunchItem *item) {
    return ck_launch_spawn_item_with_token(item, NULL);
}
