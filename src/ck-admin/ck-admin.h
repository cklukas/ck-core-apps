/*
 * ck-admin.h - CK Core CDE Motif System Administration Dialog
 *              Default Applications (mimeapps.list), Date/Time & NTP
 *              (org.freedesktop.timedate1), Firmware Updates
 *              (org.freedesktop.fwupd), and Users (org.freedesktop.Accounts).
 */

#ifndef CK_ADMIN_H
#define CK_ADMIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CK_ADMIN_MAX_CANDIDATES 32
#define CK_ADMIN_MAX_TIMEZONES  768
#define CK_ADMIN_MAX_FW_DEVICES 32
#define CK_ADMIN_MAX_USERS      64

/* Timeout for privileged D-Bus calls that may wait for a Polkit password
 * prompt. The caller blocks until the user answers the agent's dialog. */
#define CK_ADMIN_INTERACTIVE_TIMEOUT_MS 120000

typedef enum {
    CK_ADMIN_TAB_DEFAULT_APPS = 0,
    CK_ADMIN_TAB_DATETIME     = 1,
    CK_ADMIN_TAB_FIRMWARE     = 2,
    CK_ADMIN_TAB_USERS        = 3,
    CK_ADMIN_TAB_COUNT        = 4
} CkAdminTab;

typedef enum {
    CK_DEFAULT_WEB    = 0,
    CK_DEFAULT_MAIL   = 1,
    CK_DEFAULT_FILES  = 2,
    CK_DEFAULT_EDITOR = 3,
    CK_DEFAULT_PDF    = 4,
    CK_DEFAULT_IMAGE  = 5,
    CK_DEFAULT_COUNT  = 6
} CkDefaultAppCategory;

typedef struct {
    char desktop_id[128];   /* e.g. "firefox.desktop" */
    char name[128];         /* e.g. "Firefox Web Browser" */
    char exec_cmd[128];
} CkDesktopHandler;

typedef struct {
    char current_desktop[128];
    int  candidate_count;
    CkDesktopHandler candidates[CK_ADMIN_MAX_CANDIDATES];
} CkCategoryChoices;

typedef struct {
    CkCategoryChoices categories[CK_DEFAULT_COUNT];
    char mimeapps_path[512];
} CkDefaultAppsState;

typedef struct {
    bool available;
    char timezone[128];
    bool ntp_enabled;
    bool ntp_synchronized;
    bool can_ntp;
    char local_time_str[64];
    char utc_time_str[64];
    char status_msg[192];
    int  tz_count;
    char timezones[CK_ADMIN_MAX_TIMEZONES][80];
} CkDateTimeState;

typedef struct {
    char device_id[96];
    char name[128];
    char vendor[96];
    char version[64];
    char available_version[64];
    char summary[192];
    bool updatable;
    bool has_update;
} CkFwDevice;

typedef struct {
    bool available;
    char daemon_version[64];
    char status_msg[192];
    int  device_count;
    int  updates_count;
    CkFwDevice devices[CK_ADMIN_MAX_FW_DEVICES];
} CkFirmwareState;

typedef enum {
    CK_ACCOUNT_STANDARD      = 0,
    CK_ACCOUNT_ADMINISTRATOR = 1
} CkAccountType;

typedef struct {
    char     object_path[160];
    uint64_t uid;
    char     user_name[64];
    char     real_name[128];
    char     home_dir[256];
    char     shell[96];
    int      account_type;     /* CkAccountType */
    bool     locked;
    bool     automatic_login;
    bool     system_account;
    int64_t  login_time;       /* seconds since the epoch, 0 = never */
} CkUserAccount;

typedef struct {
    bool available;
    bool can_set_password;     /* built with libxcrypt password hashing */
    char status_msg[192];
    int  user_count;
    CkUserAccount users[CK_ADMIN_MAX_USERS];
} CkUsersState;

typedef struct {
    CkDefaultAppsState defaults;
    CkDateTimeState    datetime;
    CkFirmwareState    firmware;
    CkUsersState       users;
} CkAdminModel;

/* Category metadata */
const char *ck_admin_category_slug(CkDefaultAppCategory cat);
const char *ck_admin_category_label(CkDefaultAppCategory cat);
int         ck_admin_category_from_slug(const char *slug);
const char *const *ck_admin_category_mimes(CkDefaultAppCategory cat, int *out_count);

/* Default Applications (mimeapps.list + XDG .desktop scanning) */
void ck_admin_defaults_load(CkDefaultAppsState *state);
bool ck_admin_defaults_set(CkDefaultAppsState *state, CkDefaultAppCategory cat, const char *desktop_id);
bool ck_admin_defaults_save(const CkDefaultAppsState *state);

/* Date, Time & NTP (org.freedesktop.timedate1) */
void ck_admin_datetime_load(CkDateTimeState *state);
bool ck_admin_datetime_set_timezone(CkDateTimeState *state, const char *tz, char *err_buf, size_t err_sz);
bool ck_admin_datetime_set_ntp(CkDateTimeState *state, bool enabled, char *err_buf, size_t err_sz);

/* Firmware Updates (org.freedesktop.fwupd) */
void ck_admin_firmware_load(CkFirmwareState *state);
bool ck_admin_firmware_refresh(CkFirmwareState *state, char *err_buf, size_t err_sz);

/* Users (org.freedesktop.Accounts). Every mutating call allows interactive
 * Polkit authorization. The current user cannot be deleted, locked or
 * demoted from Administrator here, so the session cannot lock itself out. */
bool ck_admin_user_name_valid(const char *user_name);
void ck_admin_users_load(CkUsersState *state);
const CkUserAccount *ck_admin_users_find(const CkUsersState *state, const char *user_name);
bool ck_admin_users_create(CkUsersState *state, const char *user_name, const char *real_name,
                           bool administrator, char *err_buf, size_t err_sz);
bool ck_admin_users_delete(CkUsersState *state, const char *user_name, bool remove_files,
                           char *err_buf, size_t err_sz);
bool ck_admin_users_set_real_name(CkUsersState *state, const char *user_name, const char *real_name,
                                  char *err_buf, size_t err_sz);
bool ck_admin_users_set_administrator(CkUsersState *state, const char *user_name, bool administrator,
                                      char *err_buf, size_t err_sz);
bool ck_admin_users_set_locked(CkUsersState *state, const char *user_name, bool locked,
                               char *err_buf, size_t err_sz);
bool ck_admin_users_set_automatic_login(CkUsersState *state, const char *user_name, bool enabled,
                                        char *err_buf, size_t err_sz);
/* Hashes the password locally (libxcrypt default method) and sends only the
 * hash to accountsservice. The plaintext is never placed on the bus. */
bool ck_admin_users_set_password(CkUsersState *state, const char *user_name, const char *password,
                                 char *err_buf, size_t err_sz);
bool ck_admin_hash_password(const char *password, char *out, size_t out_sz);
bool ck_admin_password_matches(const char *password, const char *hash);

/* Full refresh & JSON serialization */
void ck_admin_model_load_all(CkAdminModel *model);
void ck_admin_format_summary_json(const CkAdminModel *model, const char *tab_slug, char *out, size_t out_sz);

#endif /* CK_ADMIN_H */
