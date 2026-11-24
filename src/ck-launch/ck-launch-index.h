/*
 * ck-launch-index.h - XDG .desktop Application Indexer, Fuzzy Search Ranker,
 *                     CDE Settings/Action Catalog & Inline Expression Evaluator
 *                     for CK Core CDE (Wayland & X11/XLibre).
 */

#ifndef CK_LAUNCH_INDEX_H
#define CK_LAUNCH_INDEX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CK_LAUNCH_MAX_ITEMS   512
#define CK_LAUNCH_MAX_WINDOWS 128
#define CK_LAUNCH_MAX_RESULTS 128

typedef enum {
    CK_ITEM_CALC     = 0,
    CK_ITEM_WINDOW   = 1,
    CK_ITEM_APP      = 2,
    CK_ITEM_SETTINGS = 3,
    CK_ITEM_ACTION   = 4
} CkLaunchKind;

typedef struct {
    CkLaunchKind kind;
    char id[128];           /* desktop_id, window hex/idx, or action id */
    char title[128];        /* Primary display title */
    char subtitle[192];     /* GenericName / Comment / Window class */
    char keywords[192];     /* Lowercase search keywords + categories */
    char category[48];      /* Mapped CDE category */
    char exec_cmd[512];     /* Expanded shell-safe launch command or calc text */
    char work_dir[256];     /* Optional Path= directory */
    char icon_name[128];    /* Optional Icon= name */
    bool terminal;          /* Run inside dtterm -e */
    bool is_wayland_win;    /* True if backed by zwlr_foreign_toplevel_handle_v1 */
    uint64_t x11_window;    /* X11 Window XID when !is_wayland_win */
    int wl_win_index;       /* Index into Wayland toplevel snapshot */
} CkLaunchItem;

typedef struct {
    int item_index;         /* Index into catalog or -1 for inline calc */
    int score;              /* Higher is better */
    CkLaunchItem item;      /* Resolved copy ready for display/activation */
} CkLaunchMatch;

typedef struct {
    int count;
    CkLaunchItem items[CK_LAUNCH_MAX_ITEMS];
} CkLaunchCatalog;

/* Load built-in CDE actions/settings + all visible XDG .desktop applications */
void ck_launch_catalog_load(CkLaunchCatalog *cat);

/* Parse a single .desktop file into out_item; returns true if visible & valid */
bool ck_launch_parse_desktop_file(
    const char *path,
    const char *desktop_id,
    CkLaunchItem *out_item
);

/* Expand XDG Exec= string into a shell command (stripping %f/%F/%u/%U etc.) */
void ck_launch_expand_exec(
    const char *raw_exec,
    const char *app_name,
    const char *icon_name,
    const char *desktop_path,
    const char *single_arg,
    char *out_cmd,
    size_t out_sz
);

/* Evaluate inline arithmetic expression; returns true if valid math expression */
bool ck_launch_eval_math(const char *expr, double *out_val, char *out_formatted, size_t out_sz);

/* Fuzzy-score needle against candidate; returns >0 if matched, 0 if no match */
int ck_launch_fuzzy_score(const char *query, const CkLaunchItem *item);

/* Rank open windows + catalog items + optional inline calculator for query */
int ck_launch_query(
    const CkLaunchCatalog *cat,
    const CkLaunchItem *windows,
    int window_count,
    const char *query,
    CkLaunchMatch *out_matches,
    int max_matches
);

/* Spawn a catalog/app/settings item detached via double-fork + setsid */
bool ck_launch_spawn_item(const CkLaunchItem *item);
bool ck_launch_spawn_item_with_token(const CkLaunchItem *item, const char *activation_token);

/* Discover open windows across Wayland (foreign-toplevel) or X11 (_NET_CLIENT_LIST) */
int ck_launch_collect_windows(void *x11_dpy, uint64_t self_xid, CkLaunchItem *out_wins, int max_wins);

/* Activate a window collected by ck_launch_collect_windows */
bool ck_launch_activate_window(void *x11_dpy, const CkLaunchItem *win_item);

#endif /* CK_LAUNCH_INDEX_H */
