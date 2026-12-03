/*
 * ck_admin_test.c - Unit & session D-Bus tests for ck-admin:
 *   1. XDG .desktop handler discovery & ~/.config/mimeapps.list round-trip
 *      ([Default Applications] + [Added Associations] + preserving extra keys).
 *   2. Mocked org.freedesktop.timedate1 D-Bus service (Timezone, NTP,
 *      SetTimezone, SetNTP).
 *   3. Mocked org.freedesktop.fwupd D-Bus service (DaemonVersion, GetDevices,
 *      GetReleases, RefreshMetadata).
 *   4. Mocked org.freedesktop.Accounts service (ListCachedUsers, GetAll,
 *      FindUserByName, CreateUser, DeleteUser, SetRealName, SetAccountType,
 *      SetLocked, SetAutomaticLogin, SetPassword): system-account filtering,
 *      self-protection, interactive-authorization flags and local hashing.
 */

#define _GNU_SOURCE
#include "../src/ck-admin/ck-admin.h"

#include <assert.h>
#include <dbus/dbus.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static void write_file_str(const char *path, const char *content) {
    FILE *fp = fopen(path, "w");
    assert(fp != NULL);
    fputs(content, fp);
    fclose(fp);
}

/* ---- Mock accountsservice state ---- */
typedef struct {
    char     path[96];
    uint64_t uid;
    char     name[64];
    char     real[128];
    int      type;
    bool     locked;
    bool     autologin;
    bool     system;
    bool     present;
} MockUser;

static MockUser g_mu[16];
static int g_mu_next_uid = 64100;
static char g_last_hash[256];
static bool g_last_remove_files;
static int g_non_interactive_mutations;
static int g_mutations;

static MockUser *mock_user_add(uint64_t uid, const char *name, const char *real, int type, bool system) {
    for (int i = 0; i < 16; ++i) {
        if (!g_mu[i].present) {
            MockUser *u = &g_mu[i];
            memset(u, 0, sizeof(*u));
            snprintf(u->path, sizeof(u->path), "/org/freedesktop/Accounts/User%llu", (unsigned long long)uid);
            u->uid = uid;
            snprintf(u->name, sizeof(u->name), "%s", name);
            snprintf(u->real, sizeof(u->real), "%s", real);
            u->type = type;
            u->system = system;
            u->present = true;
            return u;
        }
    }
    return NULL;
}

static MockUser *mock_user_by_path(const char *path) {
    for (int i = 0; i < 16; ++i) {
        if (g_mu[i].present && path && strcmp(g_mu[i].path, path) == 0) return &g_mu[i];
    }
    return NULL;
}

static void append_sv_string(DBusMessageIter *dict, const char *k, const char *v) {
    DBusMessageIter ent, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k);
    dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
    dbus_message_iter_close_container(&ent, &var);
    dbus_message_iter_close_container(dict, &ent);
}

static void append_sv_basic(DBusMessageIter *dict, const char *k, int type, const char *sig, const void *v) {
    DBusMessageIter ent, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k);
    dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, sig, &var);
    dbus_message_iter_append_basic(&var, type, v);
    dbus_message_iter_close_container(&ent, &var);
    dbus_message_iter_close_container(dict, &ent);
}

static void reply_error(DBusConnection *conn, DBusMessage *msg, const char *text) {
    DBusMessage *e = dbus_message_new_error(msg, "org.freedesktop.Accounts.Error.Failed", text);
    dbus_connection_send(conn, e, NULL);
    dbus_message_unref(e);
}

static void reply_empty(DBusConnection *conn, DBusMessage *msg) {
    DBusMessage *rep = dbus_message_new_method_return(msg);
    dbus_connection_send(conn, rep, NULL);
    dbus_message_unref(rep);
}

static void note_mutation(DBusMessage *msg) {
    g_mutations++;
    if (!dbus_message_get_allow_interactive_authorization(msg)) g_non_interactive_mutations++;
}

/* Returns true when the message was an accountsservice call it handled. */
static bool handle_accounts_call(DBusConnection *conn, DBusMessage *msg) {
    const char *path = dbus_message_get_path(msg);
    if (dbus_message_is_method_call(msg, "org.freedesktop.Accounts", "ListCachedUsers")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        DBusMessageIter root, arr;
        dbus_message_iter_init_append(rep, &root);
        dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "o", &arr);
        for (int i = 0; i < 16; ++i) {
            if (!g_mu[i].present) continue;
            const char *p = g_mu[i].path;
            dbus_message_iter_append_basic(&arr, DBUS_TYPE_OBJECT_PATH, &p);
        }
        dbus_message_iter_close_container(&root, &arr);
        dbus_connection_send(conn, rep, NULL);
        dbus_message_unref(rep);
        return true;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "GetAll")) {
        MockUser *u = mock_user_by_path(path);
        if (!u) return false;
        DBusMessage *rep = dbus_message_new_method_return(msg);
        DBusMessageIter root, dict;
        dbus_message_iter_init_append(rep, &root);
        dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &dict);
        dbus_uint64_t uid = u->uid;
        dbus_int32_t type = u->type;
        dbus_bool_t locked = u->locked, autologin = u->autologin, sys = u->system;
        dbus_int64_t login = 1764000000;
        char home[128];
        snprintf(home, sizeof(home), "/home/%s", u->name);
        append_sv_basic(&dict, "Uid", DBUS_TYPE_UINT64, "t", &uid);
        append_sv_string(&dict, "UserName", u->name);
        append_sv_string(&dict, "RealName", u->real);
        append_sv_string(&dict, "HomeDirectory", home);
        append_sv_string(&dict, "Shell", "/bin/bash");
        append_sv_basic(&dict, "AccountType", DBUS_TYPE_INT32, "i", &type);
        append_sv_basic(&dict, "Locked", DBUS_TYPE_BOOLEAN, "b", &locked);
        append_sv_basic(&dict, "AutomaticLogin", DBUS_TYPE_BOOLEAN, "b", &autologin);
        append_sv_basic(&dict, "SystemAccount", DBUS_TYPE_BOOLEAN, "b", &sys);
        append_sv_basic(&dict, "LoginTime", DBUS_TYPE_INT64, "x", &login);
        dbus_message_iter_close_container(&root, &dict);
        dbus_connection_send(conn, rep, NULL);
        dbus_message_unref(rep);
        return true;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.Accounts", "FindUserByName")) {
        const char *name = NULL;
        dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
        for (int i = 0; i < 16; ++i) {
            if (g_mu[i].present && name && strcmp(g_mu[i].name, name) == 0) {
                DBusMessage *rep = dbus_message_new_method_return(msg);
                const char *p = g_mu[i].path;
                dbus_message_append_args(rep, DBUS_TYPE_OBJECT_PATH, &p, DBUS_TYPE_INVALID);
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
                return true;
            }
        }
        reply_error(conn, msg, "no such user");
        return true;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.Accounts", "CreateUser")) {
        note_mutation(msg);
        const char *name = NULL, *real = NULL;
        dbus_int32_t type = 0;
        if (!dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &real,
                                   DBUS_TYPE_INT32, &type, DBUS_TYPE_INVALID)) {
            reply_error(conn, msg, "bad args");
            return true;
        }
        MockUser *u = mock_user_add((uint64_t)g_mu_next_uid++, name, real, type, false);
        DBusMessage *rep = dbus_message_new_method_return(msg);
        const char *p = u->path;
        dbus_message_append_args(rep, DBUS_TYPE_OBJECT_PATH, &p, DBUS_TYPE_INVALID);
        dbus_connection_send(conn, rep, NULL);
        dbus_message_unref(rep);
        return true;
    }
    if (dbus_message_is_method_call(msg, "org.freedesktop.Accounts", "DeleteUser")) {
        note_mutation(msg);
        dbus_int64_t uid = -1;
        dbus_bool_t rm = FALSE;
        dbus_message_get_args(msg, NULL, DBUS_TYPE_INT64, &uid, DBUS_TYPE_BOOLEAN, &rm, DBUS_TYPE_INVALID);
        for (int i = 0; i < 16; ++i) {
            if (g_mu[i].present && (dbus_int64_t)g_mu[i].uid == uid) g_mu[i].present = false;
        }
        g_last_remove_files = rm != FALSE;
        reply_empty(conn, msg);
        return true;
    }
    if (dbus_message_has_interface(msg, "org.freedesktop.Accounts.User")) {
        MockUser *u = mock_user_by_path(path);
        if (!u) {
            reply_error(conn, msg, "no such object");
            return true;
        }
        note_mutation(msg);
        const char *member = dbus_message_get_member(msg);
        if (strcmp(member, "SetRealName") == 0) {
            const char *r = NULL;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &r, DBUS_TYPE_INVALID);
            snprintf(u->real, sizeof(u->real), "%s", r ? r : "");
        } else if (strcmp(member, "SetAccountType") == 0) {
            dbus_int32_t t = 0;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_INT32, &t, DBUS_TYPE_INVALID);
            u->type = t;
        } else if (strcmp(member, "SetLocked") == 0) {
            dbus_bool_t b = FALSE;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_BOOLEAN, &b, DBUS_TYPE_INVALID);
            u->locked = b != FALSE;
        } else if (strcmp(member, "SetAutomaticLogin") == 0) {
            dbus_bool_t b = FALSE;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_BOOLEAN, &b, DBUS_TYPE_INVALID);
            u->autologin = b != FALSE;
        } else if (strcmp(member, "SetPassword") == 0) {
            const char *h = NULL, *hint = NULL;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &h, DBUS_TYPE_STRING, &hint, DBUS_TYPE_INVALID);
            snprintf(g_last_hash, sizeof(g_last_hash), "%s", h ? h : "");
        }
        reply_empty(conn, msg);
        return true;
    }
    if (dbus_message_is_method_call(msg, "org.ckcore.Test", "AccountsState")) {
        DBusMessage *rep = dbus_message_new_method_return(msg);
        const char *h = g_last_hash;
        dbus_bool_t rm = g_last_remove_files;
        dbus_int32_t muts = g_mutations, bad = g_non_interactive_mutations;
        dbus_message_append_args(rep, DBUS_TYPE_STRING, &h, DBUS_TYPE_BOOLEAN, &rm,
                                 DBUS_TYPE_INT32, &muts, DBUS_TYPE_INT32, &bad, DBUS_TYPE_INVALID);
        dbus_connection_send(conn, rep, NULL);
        dbus_message_unref(rep);
        return true;
    }
    return false;
}

static void run_mock_dbus_services(int ready_fd) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    assert(conn != NULL);

    assert(dbus_bus_request_name(conn, "org.freedesktop.timedate1",
                                 DBUS_NAME_FLAG_REPLACE_EXISTING, &err) > 0);
    assert(dbus_bus_request_name(conn, "org.freedesktop.fwupd",
                                 DBUS_NAME_FLAG_REPLACE_EXISTING, &err) > 0);
    assert(dbus_bus_request_name(conn, "org.freedesktop.Accounts",
                                 DBUS_NAME_FLAG_REPLACE_EXISTING, &err) > 0);

    /* The logged-in user (self-protection target), one other user and one
     * system account that must not be listed. */
    mock_user_add((uint64_t)getuid(), "alice", "Alice Admin", 1, false);
    mock_user_add(64001, "bob", "Bob Builder", 0, false);
    mock_user_add(117, "lightdm", "Light Display Manager", 0, true);

    char cur_tz[128] = "Europe/Berlin";
    dbus_bool_t cur_ntp = TRUE;
    int refresh_calls = 0;

    char one = '1';
    (void)write(ready_fd, &one, 1);
    close(ready_fd);

    for (;;) {
        if (!dbus_connection_read_write(conn, 50)) break;
        DBusMessage *msg;
        while ((msg = dbus_connection_pop_message(conn)) != NULL) {
            if (handle_accounts_call(conn, msg)) {
                /* handled */
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
                const char *iface = NULL, *prop = NULL;
                if (dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &iface,
                                          DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID)) {
                    DBusMessage *rep = dbus_message_new_method_return(msg);
                    DBusMessageIter it, var;
                    dbus_message_iter_init_append(rep, &it);
                    if (strcmp(iface, "org.freedesktop.timedate1") == 0 && strcmp(prop, "Timezone") == 0) {
                        const char *v = cur_tz;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
                        dbus_message_iter_close_container(&it, &var);
                    } else if (strcmp(iface, "org.freedesktop.timedate1") == 0 &&
                               (strcmp(prop, "NTP") == 0 || strcmp(prop, "NTPSynchronized") == 0 ||
                                strcmp(prop, "CanNTP") == 0)) {
                        dbus_bool_t b = (strcmp(prop, "CanNTP") == 0) ? TRUE : cur_ntp;
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
                        dbus_message_iter_close_container(&it, &var);
                    } else if (strcmp(iface, "org.freedesktop.fwupd") == 0 &&
                               strcmp(prop, "DaemonVersion") == 0) {
                        const char *v = "2.0.4-cktest";
                        dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &v);
                        dbus_message_iter_close_container(&it, &var);
                    }
                    dbus_connection_send(conn, rep, NULL);
                    dbus_message_unref(rep);
                }
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.timedate1", "SetTimezone")) {
                const char *ntz = NULL;
                dbus_bool_t inter = FALSE;
                if (dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &ntz,
                                          DBUS_TYPE_BOOLEAN, &inter, DBUS_TYPE_INVALID) && ntz) {
                    snprintf(cur_tz, sizeof(cur_tz), "%s", ntz);
                }
                DBusMessage *rep = dbus_message_new_method_return(msg);
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.timedate1", "SetNTP")) {
                dbus_bool_t en = FALSE, inter = FALSE;
                if (dbus_message_get_args(msg, NULL, DBUS_TYPE_BOOLEAN, &en,
                                          DBUS_TYPE_BOOLEAN, &inter, DBUS_TYPE_INVALID)) {
                    cur_ntp = en;
                }
                DBusMessage *rep = dbus_message_new_method_return(msg);
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.fwupd", "GetDevices")) {
                DBusMessage *rep = dbus_message_new_method_return(msg);
                DBusMessageIter root, arr, d0, ent, var;
                dbus_message_iter_init_append(rep, &root);
                dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "a{sv}", &arr);

                dbus_message_iter_open_container(&arr, DBUS_TYPE_ARRAY, "{sv}", &d0);
                struct { const char *k; const char *v; } kvs[] = {
                    {"DeviceId", "nvme0-fw-guid"},
                    {"Name", "Samsung PM9A1 NVMe Controller"},
                    {"Vendor", "Samsung"},
                    {"Version", "GXA7401Q"},
                    {"Summary", "PCIe Gen4 NVMe Solid State Drive"},
                };
                for (size_t i = 0; i < sizeof(kvs) / sizeof(kvs[0]); ++i) {
                    dbus_message_iter_open_container(&d0, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &kvs[i].k);
                    dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var);
                    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &kvs[i].v);
                    dbus_message_iter_close_container(&ent, &var);
                    dbus_message_iter_close_container(&d0, &ent);
                }
                const char *kf = "Flags";
                dbus_uint64_t fl = (1ULL << 1); /* UPDATABLE */
                dbus_message_iter_open_container(&d0, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &kf);
                dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "t", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_UINT64, &fl);
                dbus_message_iter_close_container(&ent, &var);
                dbus_message_iter_close_container(&d0, &ent);

                dbus_message_iter_close_container(&arr, &d0);
                dbus_message_iter_close_container(&root, &arr);
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.fwupd", "GetReleases")) {
                DBusMessage *rep = dbus_message_new_method_return(msg);
                DBusMessageIter root, arr, d0, ent, var;
                dbus_message_iter_init_append(rep, &root);
                dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "a{sv}", &arr);
                dbus_message_iter_open_container(&arr, DBUS_TYPE_ARRAY, "{sv}", &d0);

                const char *kv = "Version";
                const char *vv = refresh_calls > 0 ? "GXA7902Q" : "GXA7801Q";
                dbus_message_iter_open_container(&d0, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &kv);
                dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &vv);
                dbus_message_iter_close_container(&ent, &var);
                dbus_message_iter_close_container(&d0, &ent);

                dbus_message_iter_close_container(&arr, &d0);
                dbus_message_iter_close_container(&root, &arr);
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            } else if (dbus_message_is_method_call(msg, "org.freedesktop.fwupd", "RefreshMetadata")) {
                refresh_calls++;
                DBusMessage *rep = dbus_message_new_method_return(msg);
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            } else if (dbus_message_is_method_call(msg, "org.ckcore.Test", "Quit")) {
                dbus_message_unref(msg);
                break;
            }
            dbus_connection_flush(conn);
            dbus_message_unref(msg);
        }
    }
    dbus_connection_close(conn);
    dbus_connection_unref(conn);
    _exit(0);
}

int main(void) {
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = "/var/tmp";
    char tmpl[512];
    snprintf(tmpl, sizeof(tmpl), "%s/ck-admin-test-XXXXXX", tmp_base);
    char *work = mkdtemp(tmpl);
    assert(work != NULL);

    char cfg_dir[600], apps_dir[600], mimeapps[660];
    snprintf(cfg_dir, sizeof(cfg_dir), "%s/config", work);
    snprintf(apps_dir, sizeof(apps_dir), "%s/apps", work);
    mkdir(cfg_dir, 0755);
    mkdir(apps_dir, 0755);
    snprintf(mimeapps, sizeof(mimeapps), "%s/mimeapps.list", cfg_dir);

    /* Seed an unrelated custom MIME association to verify preservation */
    write_file_str(mimeapps,
                   "[Default Applications]\n"
                   "application/x-custom-cad=freecad.desktop\n");

    char p_ff[660], p_tb[660], p_pdf[660];
    snprintf(p_ff, sizeof(p_ff), "%s/firefox.desktop", apps_dir);
    snprintf(p_tb, sizeof(p_tb), "%s/thunderbird.desktop", apps_dir);
    snprintf(p_pdf, sizeof(p_pdf), "%s/okular.desktop", apps_dir);

    write_file_str(p_ff,
                   "[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Firefox ESR\n"
                   "Exec=firefox %u\n"
                   "MimeType=text/html;x-scheme-handler/http;x-scheme-handler/https;\n");
    write_file_str(p_tb,
                   "[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Thunderbird Mail\n"
                   "Exec=thunderbird %u\n"
                   "MimeType=x-scheme-handler/mailto;message/rfc822;\n");
    write_file_str(p_pdf,
                   "[Desktop Entry]\n"
                   "Type=Application\n"
                   "Name=Okular PDF\n"
                   "Exec=okular %U\n"
                   "MimeType=application/pdf;\n");

    setenv("XDG_CONFIG_HOME", cfg_dir, 1);
    setenv("CK_ADMIN_APPLICATIONS_DIRS", apps_dir, 1);
    setenv("CK_ADMIN_SESSION_BUS", "1", 1);

    /* 1. Test Default Applications discovery & mimeapps.list persistence */
    CkDefaultAppsState defs = {0};
    ck_admin_defaults_load(&defs);
    assert(defs.categories[CK_DEFAULT_WEB].candidate_count >= 2);
    assert(ck_admin_defaults_set(&defs, CK_DEFAULT_WEB, "firefox.desktop"));
    assert(ck_admin_defaults_set(&defs, CK_DEFAULT_MAIL, "thunderbird.desktop"));
    assert(ck_admin_defaults_set(&defs, CK_DEFAULT_PDF, "okular.desktop"));
    assert(ck_admin_defaults_save(&defs));

    CkDefaultAppsState defs2 = {0};
    ck_admin_defaults_load(&defs2);
    assert(strcmp(defs2.categories[CK_DEFAULT_WEB].current_desktop, "firefox.desktop") == 0);
    assert(strcmp(defs2.categories[CK_DEFAULT_MAIL].current_desktop, "thunderbird.desktop") == 0);
    assert(strcmp(defs2.categories[CK_DEFAULT_PDF].current_desktop, "okular.desktop") == 0);

    FILE *mf = fopen(mimeapps, "r");
    assert(mf != NULL);
    char mbuf[4096] = {0};
    size_t mr = fread(mbuf, 1, sizeof(mbuf) - 1, mf);
    (void)mr;
    fclose(mf);
    assert(strstr(mbuf, "x-scheme-handler/https=firefox.desktop") != NULL);
    assert(strstr(mbuf, "[Added Associations]") != NULL);
    assert(strstr(mbuf, "application/x-custom-cad=freecad.desktop") != NULL);

    /* User-name validation is pure and runs without a bus */
    assert(ck_admin_user_name_valid("alice"));
    assert(ck_admin_user_name_valid("_svc-01"));
    assert(!ck_admin_user_name_valid(""));
    assert(!ck_admin_user_name_valid("Alice"));
    assert(!ck_admin_user_name_valid("1abc"));
    assert(!ck_admin_user_name_valid("a b"));
    assert(!ck_admin_user_name_valid("a;rm"));
    assert(!ck_admin_user_name_valid("abcdefghijklmnopqrstuvwxyz0123456"));

    /* 2. Test timedate1 & fwupd D-Bus round-trips if session bus is running */
    if (getenv("DBUS_SESSION_BUS_ADDRESS")) {
        int pfd[2];
        assert(pipe(pfd) == 0);
        pid_t srv = fork();
        assert(srv >= 0);
        if (srv == 0) {
            close(pfd[0]);
            run_mock_dbus_services(pfd[1]);
        }
        close(pfd[1]);
        char ch = 0;
        assert(read(pfd[0], &ch, 1) == 1);
        close(pfd[0]);

        CkAdminModel model = {0};
        ck_admin_model_load_all(&model);
        assert(model.datetime.available == true);
        assert(strcmp(model.datetime.timezone, "Europe/Berlin") == 0);
        assert(model.datetime.ntp_enabled == true);

        char err[192];
        assert(ck_admin_datetime_set_timezone(&model.datetime, "America/New_York", err, sizeof(err)));
        assert(strcmp(model.datetime.timezone, "America/New_York") == 0);
        assert(ck_admin_datetime_set_ntp(&model.datetime, false, err, sizeof(err)));
        assert(model.datetime.ntp_enabled == false);

        assert(model.firmware.available == true);
        assert(strcmp(model.firmware.daemon_version, "2.0.4-cktest") == 0);
        assert(model.firmware.device_count == 1);
        assert(model.firmware.updates_count == 1);
        assert(strcmp(model.firmware.devices[0].available_version, "GXA7801Q") == 0);
        /* Plain ASCII separators: the em dash used before rendered as
         * "—0" with some Xft fonts. */
        assert(strcmp(model.firmware.status_msg,
                      "fwupd 2.0.4-cktest: 1 hardware device(s) enumerated, "
                      "1 firmware update(s) available.") == 0);

        assert(ck_admin_firmware_refresh(&model.firmware, err, sizeof(err)));
        assert(strcmp(model.firmware.devices[0].available_version, "GXA7902Q") == 0);
        assert(strcmp(model.firmware.status_msg,
                      "Metadata refreshed: fwupd 2.0.4-cktest (1 device(s), 1 update(s)).") == 0);

        char json[8192];
        ck_admin_format_summary_json(&model, "firmware", json, sizeof(json));
        assert(strstr(json, "\"America/New_York\"") != NULL);
        assert(strstr(json, "\"GXA7902Q\"") != NULL);

        /* 4. Users via org.freedesktop.Accounts */
        assert(model.users.available == true);
        assert(model.users.user_count == 2); /* system account filtered */
        assert(strcmp(model.users.users[0].user_name, "alice") == 0);
        assert(strcmp(model.users.users[1].user_name, "bob") == 0);
        assert(model.users.users[0].account_type == CK_ACCOUNT_ADMINISTRATOR);
        assert(model.users.users[0].login_time == 1764000000);
        assert(strcmp(model.users.users[1].home_dir, "/home/bob") == 0);

        /* Invalid names never reach the bus */
        assert(!ck_admin_users_create(&model.users, "Bad Name", "x", false, err, sizeof(err)));
        assert(!ck_admin_users_create(&model.users, "bob", "dup", false, err, sizeof(err)));
        assert(!ck_admin_users_create(&model.users, "carol", "Evil:Name", false, err, sizeof(err)));

        assert(ck_admin_users_create(&model.users, "carol", "Carol Coder", false, err, sizeof(err)));
        assert(model.users.user_count == 3);
        const CkUserAccount *carol = ck_admin_users_find(&model.users, "carol");
        assert(carol && carol->account_type == CK_ACCOUNT_STANDARD);
        assert(strcmp(carol->real_name, "Carol Coder") == 0);

        assert(ck_admin_users_set_real_name(&model.users, "carol", "Carol C. Coder", err, sizeof(err)));
        assert(strcmp(ck_admin_users_find(&model.users, "carol")->real_name, "Carol C. Coder") == 0);
        assert(ck_admin_users_set_administrator(&model.users, "carol", true, err, sizeof(err)));
        assert(ck_admin_users_find(&model.users, "carol")->account_type == CK_ACCOUNT_ADMINISTRATOR);
        assert(ck_admin_users_set_locked(&model.users, "carol", true, err, sizeof(err)));
        assert(ck_admin_users_find(&model.users, "carol")->locked);
        assert(ck_admin_users_set_automatic_login(&model.users, "carol", true, err, sizeof(err)));
        assert(ck_admin_users_find(&model.users, "carol")->automatic_login);

        /* Self-protection: the logged-in user is never deleted, locked or demoted */
        assert(!ck_admin_users_delete(&model.users, "alice", true, err, sizeof(err)));
        assert(strstr(err, "logged in") != NULL);
        assert(!ck_admin_users_set_locked(&model.users, "alice", true, err, sizeof(err)));
        assert(!ck_admin_users_set_administrator(&model.users, "alice", false, err, sizeof(err)));
        assert(ck_admin_users_find(&model.users, "alice")->account_type == CK_ACCOUNT_ADMINISTRATOR);

#ifdef CK_HAVE_LIBXCRYPT
        assert(model.users.can_set_password);
        assert(ck_admin_users_set_password(&model.users, "carol", "correct horse battery", err, sizeof(err)));
#else
        assert(!model.users.can_set_password);
        assert(!ck_admin_users_set_password(&model.users, "carol", "correct horse battery", err, sizeof(err)));
#endif
        assert(!ck_admin_users_set_password(&model.users, "carol", "", err, sizeof(err)));

        assert(ck_admin_users_delete(&model.users, "bob", true, err, sizeof(err)));
        assert(model.users.user_count == 2);
        assert(ck_admin_users_find(&model.users, "bob") == NULL);

        ck_admin_format_summary_json(&model, "users", json, sizeof(json));
        assert(strstr(json, "\"tab\":\"users\"") != NULL);
        assert(strstr(json, "\"user\":\"carol\"") != NULL);
        assert(strstr(json, "\"automatic_login\":true") != NULL);
        assert(strstr(json, "lightdm") == NULL);

        {
            DBusError qerr;
            dbus_error_init(&qerr);
            DBusConnection *qc = dbus_bus_get(DBUS_BUS_SESSION, &qerr);
            assert(qc != NULL);
            DBusMessage *q = dbus_message_new_method_call("org.freedesktop.Accounts", "/org/ckcore/Test",
                                                          "org.ckcore.Test", "AccountsState");
            DBusMessage *r = dbus_connection_send_with_reply_and_block(qc, q, 2000, &qerr);
            dbus_message_unref(q);
            assert(r != NULL);
            const char *h = NULL;
            dbus_bool_t rm = FALSE;
            dbus_int32_t muts = 0, bad = 0;
            assert(dbus_message_get_args(r, NULL, DBUS_TYPE_STRING, &h, DBUS_TYPE_BOOLEAN, &rm,
                                         DBUS_TYPE_INT32, &muts, DBUS_TYPE_INT32, &bad, DBUS_TYPE_INVALID));
            assert(rm == TRUE);
            /* create, rename, type, lock, auto-login, delete (+ SetPassword).
             * The rejected self-protection and validation cases never reached the bus. */
#ifdef CK_HAVE_LIBXCRYPT
            assert(muts == 7);
#else
            assert(muts == 6);
#endif
            assert(bad == 0); /* every mutating call allowed interactive Polkit auth */
#ifdef CK_HAVE_LIBXCRYPT
            /* Only a hash crossed the bus, and it verifies against the password */
            assert(h && h[0] == '$');
            assert(strstr(h, "correct horse") == NULL);
            assert(ck_admin_password_matches("correct horse battery", h));
            assert(!ck_admin_password_matches("wrong password", h));
#endif
            dbus_message_unref(r);
            dbus_connection_unref(qc);
        }

        kill(srv, SIGTERM);
        int wst = 0;
        waitpid(srv, &wst, 0);
    }

    char rm_cmd[768];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", work);
    (void)system(rm_cmd);

    printf("ck_admin_test: all Default Apps, timedate1, fwupd & Accounts checks passed.\n");
    return 0;
}
