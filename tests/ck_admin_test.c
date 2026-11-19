/*
 * ck_admin_test.c - Unit & session D-Bus tests for ck-admin:
 *   1. XDG .desktop handler discovery & ~/.config/mimeapps.list round-trip
 *      ([Default Applications] + [Added Associations] + preserving extra keys).
 *   2. Mocked org.freedesktop.timedate1 D-Bus service (Timezone, NTP,
 *      SetTimezone, SetNTP).
 *   3. Mocked org.freedesktop.fwupd D-Bus service (DaemonVersion, GetDevices,
 *      GetReleases, RefreshMetadata).
 */

#define _GNU_SOURCE
#include "../src/ck-admin/ck-admin.h"

#include <assert.h>
#include <dbus/dbus.h>
#include <signal.h>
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

static void run_mock_dbus_services(int ready_fd) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    assert(conn != NULL);

    assert(dbus_bus_request_name(conn, "org.freedesktop.timedate1",
                                 DBUS_NAME_FLAG_REPLACE_EXISTING, &err) > 0);
    assert(dbus_bus_request_name(conn, "org.freedesktop.fwupd",
                                 DBUS_NAME_FLAG_REPLACE_EXISTING, &err) > 0);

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
            if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Properties", "Get")) {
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

        assert(ck_admin_firmware_refresh(&model.firmware, err, sizeof(err)));
        assert(strcmp(model.firmware.devices[0].available_version, "GXA7902Q") == 0);

        char json[8192];
        ck_admin_format_summary_json(&model, "firmware", json, sizeof(json));
        assert(strstr(json, "\"America/New_York\"") != NULL);
        assert(strstr(json, "\"GXA7902Q\"") != NULL);

        kill(srv, SIGTERM);
        int wst = 0;
        waitpid(srv, &wst, 0);
    }

    char rm_cmd[768];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", work);
    (void)system(rm_cmd);

    printf("ck_admin_test: all Default Apps, timedate1 & fwupd checks passed.\n");
    return 0;
}
