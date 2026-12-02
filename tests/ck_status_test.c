/*
 * ck_status_test.c - Unit & session D-Bus tests for ck-status hardware collectors,
 *                    unread Switch lamp sync, org.freedesktop.Notifications,
 *                    StatusNotifierWatcher, NetworkManager SecretAgent, and
 *                    org.bluez.Agent1 pairing confirmation/PIN round-trips.
 */

#define _GNU_SOURCE
#include "../src/ck-status/ck-status.h"

#include <assert.h>
#include <dbus/dbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static void write_str_file(const char *path, const char *val) {
    FILE *f = fopen(path, "w");
    assert(f != NULL);
    fputs(val, f);
    fclose(f);
}

static int g_toasts = 0;
static void test_toast_cb(const CkNotification *n, void *ud) {
    (void)n; (void)ud;
    g_toasts++;
}

static int g_secret_prompts = 0;
static CkSecretRequest g_last_secret_req;
static void test_secret_prompt_cb(const CkSecretRequest *req, void *ud) {
    (void)ud;
    g_secret_prompts++;
    g_last_secret_req = *req;
    if (req->is_vpn) {
        ck_status_dbus_secret_reply(true, "vpn-otp-9988");
    } else {
        ck_status_dbus_secret_reply(true, "wpa2-super-secret");
    }
}

static int g_bt_prompts = 0;
static CkBtAgentRequest g_last_bt_req;
static void test_bt_prompt_cb(const CkBtAgentRequest *req, void *ud) {
    (void)ud;
    g_bt_prompts++;
    g_last_bt_req = *req;
    if (req->type == CK_BT_AGENT_CONFIRM_PASSKEY) {
        ck_status_dbus_bt_agent_reply(req->passkey == 482915U, NULL);
    } else if (req->type == CK_BT_AGENT_REQ_PINCODE) {
        ck_status_dbus_bt_agent_reply(true, "7391");
    } else {
        ck_status_dbus_bt_agent_reply(true, NULL);
    }
}

int main(void) {
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = "/var/tmp";
    char tmpl[512];
    snprintf(tmpl, sizeof(tmpl), "%s/ck-status-test-XXXXXX", tmp_base);
    char *work = mkdtemp(tmpl);
    assert(work != NULL);

    char home[600], sysfs[600], ps_bat[660], ps_ac[660], net_wl[660], net_wl_w[700], net_stat[700], proc_w[660];
    snprintf(home, sizeof(home), "%s/home", work);
    snprintf(sysfs, sizeof(sysfs), "%s/sys_class", work);
    snprintf(ps_bat, sizeof(ps_bat), "%s/power_supply/BAT0", sysfs);
    snprintf(ps_ac, sizeof(ps_ac), "%s/power_supply/AC0", sysfs);
    snprintf(net_wl, sizeof(net_wl), "%s/net/wlan0", sysfs);
    snprintf(net_wl_w, sizeof(net_wl_w), "%s/wireless", net_wl);
    snprintf(net_stat, sizeof(net_stat), "%s/statistics", net_wl);
    snprintf(proc_w, sizeof(proc_w), "%s/wireless", work);

    char cmd[4200];
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s' '%s' '%s' '%s' '%s' '%s/bluetooth/hci0'",
             home, ps_bat, ps_ac, net_wl_w, net_stat, sysfs);
    assert(system(cmd) == 0);

    write_str_file((snprintf(cmd, sizeof(cmd), "%s/type", ps_bat), cmd), "Battery\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/present", ps_bat), cmd), "1\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/status", ps_bat), cmd), "Discharging\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/capacity", ps_bat), cmd), "78\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/model_name", ps_bat), cmd), "ThinkPad-SPARC-Cell\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/energy_now", ps_bat), cmd), "39000000\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/energy_full", ps_bat), cmd), "50000000\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/power_now", ps_bat), cmd), "13000000\n");

    write_str_file((snprintf(cmd, sizeof(cmd), "%s/type", ps_ac), cmd), "Mains\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/online", ps_ac), cmd), "0\n");

    write_str_file((snprintf(cmd, sizeof(cmd), "%s/operstate", net_wl), cmd), "up\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/rx_bytes", net_stat), cmd), "1048576\n");
    write_str_file((snprintf(cmd, sizeof(cmd), "%s/tx_bytes", net_stat), cmd), "524288\n");
    write_str_file(proc_w,
                   "Inter-| sta-|   Quality        |   Discarded packets\n"
                   " face | tus | link level noise |  nwid  crypt   frag\n"
                   " wlan0: 0000   56.  -54.  -256        0      0      0\n");

    char upd_file[660];
    snprintf(upd_file, sizeof(upd_file), "%s/updates-available", work);
    write_str_file(
        upd_file,
        "9 updates can be applied immediately.\n"
        "3 of these updates are standard security updates.\n"
    );

    setenv("HOME", home, 1);
    setenv("CK_STATUS_SYSFS_ROOT", sysfs, 1);
    setenv("CK_STATUS_PROC_NET_WIRELESS", proc_w, 1);
    setenv("CK_STATUS_UPDATES_FILE", upd_file, 1);
    setenv("CK_STATUS_NO_AUDIO", "1", 1);
    setenv("CK_STATUS_SYSTEM_BUS", "session", 1);

    CkStatusModel model = {0};
    ck_status_hw_poll(&model);

    assert(model.updates.available == true);
    assert(model.updates.total_updates == 9);
    assert(model.updates.security_updates == 3);
    assert(strstr(model.updates.summary, "3 security updates") != NULL);

    assert(model.battery.present == true);
    assert(model.battery.discharging == true);
    assert(model.battery.ac_online == false);
    assert(model.battery.capacity_pct == 78);
    assert(model.battery.power_mw == 13000);
    assert(model.battery.minutes_remaining == 180);
    assert(strcmp(model.battery.model_name, "ThinkPad-SPARC-Cell") == 0);

    assert(model.net.wifi_present == true);
    assert(model.net.connected == true);
    assert(model.net.signal_pct == 80);
    assert(model.bt.adapter_present == true);

    /* WP-18: Power profile sysfs override & power-policy.conf persistence */
    char pprof_file[700], lid_file[700];
    snprintf(pprof_file, sizeof(pprof_file), "%s/platform_profile", work);
    snprintf(lid_file, sizeof(lid_file), "%s/lid_state", work);
    write_str_file(pprof_file, "low-power\n");
    write_str_file(lid_file, "closed\n");
    setenv("CK_POWER_PROFILE_SYSFS", pprof_file, 1);
    setenv("CK_LID_STATE_FILE", lid_file, 1);

    ck_status_hw_poll(&model);
    assert(strcmp(model.battery.power_profile, "power-saver") == 0);
    assert(model.upower_lid_present == true);
    assert(model.upower_lid_closed == true);

    assert(ck_status_power_set_profile(&model, "performance") == true);
    model.power_policy.ac_suspend_sec = 1800;
    model.power_policy.bat_suspend_sec = 600;
    snprintf(model.power_policy.lid_action, sizeof(model.power_policy.lid_action), "docked-clamshell");
    assert(ck_status_power_save_policy(&model.power_policy) == true);

    CkStatusModel model2 = {0};
    ck_status_hw_poll(&model2);
    assert(strcmp(model2.battery.power_profile, "performance") == 0);
    assert(model2.power_policy.ac_suspend_sec == 1800);
    assert(model2.power_policy.bat_suspend_sec == 600);
    assert(strcmp(model2.power_policy.lid_action, "docked-clamshell") == 0);

    /* Unread notification file contract for CDE Switch MONITOR_TYPE=file */
    char unread_file[700];
    snprintf(unread_file, sizeof(unread_file), "%s/.dt/notifications.unread", home);
    struct stat st;
    assert(stat(unread_file, &st) != 0);

    uint32_t id1 = ck_status_model_add_notification(&model, 0, "Mail", "New Message", "Welcome to CDE Wayland", 1, 3000);
    assert(id1 == 1);
    assert(model.unread_count == 1);
    assert(stat(unread_file, &st) == 0 && st.st_size > 0);

    uint32_t id1b = ck_status_model_add_notification(&model, id1, "Mail", "2 New Messages", "Updated summary", 1, 3000);
    assert(id1b == id1);
    assert(model.notif_count == 1);
    assert(model.unread_count == 1);

    ck_status_model_mark_all_read(&model);
    assert(model.unread_count == 0);
    assert(stat(unread_file, &st) != 0);

    /* Live D-Bus round-trip if DBUS_SESSION_BUS_ADDRESS is active */
    if (getenv("DBUS_SESSION_BUS_ADDRESS")) {
        ck_status_dbus_set_agent_callbacks(test_secret_prompt_cb, NULL, test_bt_prompt_cb, NULL);
        assert(ck_status_dbus_init(&model, test_toast_cb, NULL, NULL));

        pid_t child = fork();
        if (child == 0) {
            DBusError err;
            dbus_error_init(&err);
            DBusConnection *c = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
            assert(c != NULL);
            dbus_bus_request_name(c, "org.ckcore.TestSniApp", DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
            dbus_bus_request_name(c, "org.mpris.MediaPlayer2.cktest", DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
            dbus_bus_add_match(c, "type='signal',interface='org.freedesktop.Notifications'", &err);
            dbus_connection_flush(c);

            /* 1) Send org.freedesktop.Notifications.Notify with clickable actions */
            DBusMessage *m = dbus_message_new_method_call(
                "org.freedesktop.Notifications",
                "/org/freedesktop/Notifications",
                "org.freedesktop.Notifications",
                "Notify"
            );
            DBusMessageIter it, acts, hints;
            dbus_message_iter_init_append(m, &it);
            const char *app = "TestSender", *icon = "", *sum = "Hello Sun/IBM", *body = "Live D-Bus toast";
            const char *act0_k = "reply", *act0_l = "Quick Reply";
            const char *act1_k = "archive", *act1_l = "Archive";
            dbus_uint32_t rep_id = 0;
            dbus_int32_t exp = 2500;
            dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &app);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_UINT32, &rep_id);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &icon);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &sum);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &body);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &acts);
            dbus_message_iter_append_basic(&acts, DBUS_TYPE_STRING, &act0_k);
            dbus_message_iter_append_basic(&acts, DBUS_TYPE_STRING, &act0_l);
            dbus_message_iter_append_basic(&acts, DBUS_TYPE_STRING, &act1_k);
            dbus_message_iter_append_basic(&acts, DBUS_TYPE_STRING, &act1_l);
            dbus_message_iter_close_container(&it, &acts);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &hints);
            dbus_message_iter_close_container(&it, &hints);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &exp);
            DBusMessage *r = dbus_connection_send_with_reply_and_block(c, m, 1000, &err);
            assert(r != NULL);
            dbus_uint32_t assigned_nid = 0;
            assert(dbus_message_get_args(r, &err, DBUS_TYPE_UINT32, &assigned_nid, DBUS_TYPE_INVALID));
            assert(assigned_nid > 0);
            dbus_message_unref(r);
            dbus_message_unref(m);

            /* 1b) Introspection describes Notify, so typed clients send uint32 */
            m = dbus_message_new_method_call("org.freedesktop.Notifications",
                                             "/org/freedesktop/Notifications",
                                             "org.freedesktop.DBus.Introspectable",
                                             "Introspect");
            r = dbus_connection_send_with_reply_and_block(c, m, 1000, &err);
            assert(r != NULL);
            const char *xml = NULL;
            assert(dbus_message_get_args(r, &err, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID));
            assert(strstr(xml, "<method name=\"Notify\">") != NULL);
            assert(strstr(xml, "name=\"replaces_id\" type=\"u\"") != NULL);
            assert(strstr(xml, "<signal name=\"ActionInvoked\">") != NULL);
            dbus_message_unref(r);
            dbus_message_unref(m);

            /* 1c) Untyped clients send replaces_id as int32: summary, body and
             * actions must still arrive (they used to be dropped). */
            m = dbus_message_new_method_call("org.freedesktop.Notifications",
                                             "/org/freedesktop/Notifications",
                                             "org.freedesktop.Notifications", "Notify");
            dbus_message_iter_init_append(m, &it);
            const char *sum2 = "Untyped client", *body2 = "int32 replaces_id";
            const char *act2_k = "open", *act2_l = "Open Folder";
            dbus_int32_t rep_id_i = 0;
            dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &app);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &rep_id_i);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &icon);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &sum2);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &body2);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &acts);
            dbus_message_iter_append_basic(&acts, DBUS_TYPE_STRING, &act2_k);
            dbus_message_iter_append_basic(&acts, DBUS_TYPE_STRING, &act2_l);
            dbus_message_iter_close_container(&it, &acts);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &hints);
            dbus_message_iter_close_container(&it, &hints);
            dbus_message_iter_append_basic(&it, DBUS_TYPE_INT32, &exp);
            r = dbus_connection_send_with_reply_and_block(c, m, 1000, &err);
            assert(r != NULL);
            dbus_message_unref(r);
            dbus_message_unref(m);

            /* 2) Test NetworkManager SecretAgent.GetSecrets for VPN (a{ss}) */
            DBusMessage *ms = dbus_message_new_method_call(
                "org.ckcore.Status",
                "/org/freedesktop/NetworkManager/SecretAgent",
                "org.freedesktop.NetworkManager.SecretAgent",
                "GetSecrets"
            );
            DBusMessageIter sit, cdict, cent, pdict, pent, pvar, harr;
            dbus_message_iter_init_append(ms, &sit);
            dbus_message_iter_open_container(&sit, DBUS_TYPE_ARRAY, "{sa{sv}}", &cdict);
            const char *s_conn = "connection", *k_id = "id", *v_id = "CorpVPN", *k_tp = "type", *v_tp = "vpn";
            dbus_message_iter_open_container(&cdict, DBUS_TYPE_DICT_ENTRY, NULL, &cent);
            dbus_message_iter_append_basic(&cent, DBUS_TYPE_STRING, &s_conn);
            dbus_message_iter_open_container(&cent, DBUS_TYPE_ARRAY, "{sv}", &pdict);
            dbus_message_iter_open_container(&pdict, DBUS_TYPE_DICT_ENTRY, NULL, &pent);
            dbus_message_iter_append_basic(&pent, DBUS_TYPE_STRING, &k_id);
            dbus_message_iter_open_container(&pent, DBUS_TYPE_VARIANT, "s", &pvar);
            dbus_message_iter_append_basic(&pvar, DBUS_TYPE_STRING, &v_id);
            dbus_message_iter_close_container(&pent, &pvar);
            dbus_message_iter_close_container(&pdict, &pent);
            dbus_message_iter_open_container(&pdict, DBUS_TYPE_DICT_ENTRY, NULL, &pent);
            dbus_message_iter_append_basic(&pent, DBUS_TYPE_STRING, &k_tp);
            dbus_message_iter_open_container(&pent, DBUS_TYPE_VARIANT, "s", &pvar);
            dbus_message_iter_append_basic(&pvar, DBUS_TYPE_STRING, &v_tp);
            dbus_message_iter_close_container(&pent, &pvar);
            dbus_message_iter_close_container(&pdict, &pent);
            dbus_message_iter_close_container(&cent, &pdict);
            dbus_message_iter_close_container(&cdict, &cent);
            dbus_message_iter_close_container(&sit, &cdict);
            const char *cpath = "/org/freedesktop/NetworkManager/Settings/7";
            const char *sname = "vpn";
            const char *hint0 = "password";
            dbus_uint32_t sflags = 1;
            dbus_message_iter_append_basic(&sit, DBUS_TYPE_OBJECT_PATH, &cpath);
            dbus_message_iter_append_basic(&sit, DBUS_TYPE_STRING, &sname);
            dbus_message_iter_open_container(&sit, DBUS_TYPE_ARRAY, "s", &harr);
            dbus_message_iter_append_basic(&harr, DBUS_TYPE_STRING, &hint0);
            dbus_message_iter_close_container(&sit, &harr);
            dbus_message_iter_append_basic(&sit, DBUS_TYPE_UINT32, &sflags);
            DBusMessage *rs = dbus_connection_send_with_reply_and_block(c, ms, 1000, &err);
            assert(rs != NULL);
            dbus_message_unref(rs);
            dbus_message_unref(ms);

            /* 3) Test BlueZ Agent1 RequestConfirmation + RequestPinCode */
            DBusMessage *mb1 = dbus_message_new_method_call(
                "org.ckcore.Status", "/org/ckcore/bluez/agent",
                "org.bluez.Agent1", "RequestConfirmation"
            );
            const char *bdev = "/org/bluez/hci0/dev_AA_BB_CC_11_22_33";
            dbus_uint32_t passkey = 482915U;
            dbus_message_append_args(mb1, DBUS_TYPE_OBJECT_PATH, &bdev, DBUS_TYPE_UINT32, &passkey, DBUS_TYPE_INVALID);
            DBusMessage *rb1 = dbus_connection_send_with_reply_and_block(c, mb1, 1000, &err);
            assert(rb1 != NULL);
            dbus_message_unref(rb1);
            dbus_message_unref(mb1);

            DBusMessage *mb2 = dbus_message_new_method_call(
                "org.ckcore.Status", "/org/ckcore/bluez/agent",
                "org.bluez.Agent1", "RequestPinCode"
            );
            dbus_message_append_args(mb2, DBUS_TYPE_OBJECT_PATH, &bdev, DBUS_TYPE_INVALID);
            DBusMessage *rb2 = dbus_connection_send_with_reply_and_block(c, mb2, 1000, &err);
            assert(rb2 != NULL);
            const char *ret_pin = NULL;
            assert(dbus_message_get_args(rb2, &err, DBUS_TYPE_STRING, &ret_pin, DBUS_TYPE_INVALID));
            assert(ret_pin && strcmp(ret_pin, "7391") == 0);
            dbus_message_unref(rb2);
            dbus_message_unref(mb2);

            /* 4) Register StatusNotifierItem and answer GetAll + Activate */
            DBusMessage *reg = dbus_message_new_method_call(
                "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
                "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem"
            );
            const char *svc = "org.ckcore.TestSniApp";
            dbus_message_append_args(reg, DBUS_TYPE_STRING, &svc, DBUS_TYPE_INVALID);
            dbus_connection_send(c, reg, NULL);
            dbus_connection_flush(c);
            dbus_message_unref(reg);

            bool activated = false;
            bool action_invoked_ok = false;
            bool notif_closed_ok = false;
            bool mpris_playpause_ok = false;
            for (int tick = 0; tick < 120 && !(activated && action_invoked_ok && notif_closed_ok && mpris_playpause_ok); ++tick) {
                dbus_connection_read_write(c, 25);
                DBusMessage *in;
                while ((in = dbus_connection_pop_message(c)) != NULL) {
                    const char *in_path = dbus_message_get_path(in);
                    if (dbus_message_is_signal(in, "org.freedesktop.Notifications", "ActionInvoked")) {
                        dbus_uint32_t sid = 0;
                        const char *skey = NULL;
                        if (dbus_message_get_args(in, NULL,
                                                  DBUS_TYPE_UINT32, &sid,
                                                  DBUS_TYPE_STRING, &skey,
                                                  DBUS_TYPE_INVALID) &&
                            sid == assigned_nid && skey && strcmp(skey, "reply") == 0) {
                            action_invoked_ok = true;
                        }
                    } else if (dbus_message_is_signal(in, "org.freedesktop.Notifications", "NotificationClosed")) {
                        dbus_uint32_t sid = 0, sreason = 0;
                        if (dbus_message_get_args(in, NULL,
                                                  DBUS_TYPE_UINT32, &sid,
                                                  DBUS_TYPE_UINT32, &sreason,
                                                  DBUS_TYPE_INVALID) &&
                            sid == assigned_nid && sreason == 2U) {
                            notif_closed_ok = true;
                        }
                    } else if (in_path && strcmp(in_path, "/org/mpris/MediaPlayer2") == 0 &&
                               dbus_message_is_method_call(in, "org.freedesktop.DBus.Properties", "Get")) {
                        const char *p_iface = NULL, *p_name = NULL;
                        dbus_message_get_args(in, NULL, DBUS_TYPE_STRING, &p_iface, DBUS_TYPE_STRING, &p_name, DBUS_TYPE_INVALID);
                        DBusMessage *rp = dbus_message_new_method_return(in);
                        DBusMessageIter rit, var;
                        dbus_message_iter_init_append(rp, &rit);
                        if (p_name && strcmp(p_name, "Metadata") == 0) {
                            DBusMessageIter mdict, ment, mvar;
                            dbus_message_iter_open_container(&rit, DBUS_TYPE_VARIANT, "a{sv}", &var);
                            dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "{sv}", &mdict);
                            const char *mk = "xesam:title", *mv = "Solaris Theme";
                            dbus_message_iter_open_container(&mdict, DBUS_TYPE_DICT_ENTRY, NULL, &ment);
                            dbus_message_iter_append_basic(&ment, DBUS_TYPE_STRING, &mk);
                            dbus_message_iter_open_container(&ment, DBUS_TYPE_VARIANT, "s", &mvar);
                            dbus_message_iter_append_basic(&mvar, DBUS_TYPE_STRING, &mv);
                            dbus_message_iter_close_container(&ment, &mvar);
                            dbus_message_iter_close_container(&mdict, &ment);
                            dbus_message_iter_close_container(&var, &mdict);
                            dbus_message_iter_close_container(&rit, &var);
                        } else {
                            const char *sval = (p_name && strcmp(p_name, "PlaybackStatus") == 0)
                                                   ? "Playing"
                                                   : "CK Test Player";
                            dbus_message_iter_open_container(&rit, DBUS_TYPE_VARIANT, "s", &var);
                            dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &sval);
                            dbus_message_iter_close_container(&rit, &var);
                        }
                        dbus_connection_send(c, rp, NULL);
                        dbus_connection_flush(c);
                        dbus_message_unref(rp);
                    } else if (in_path && strcmp(in_path, "/org/mpris/MediaPlayer2") == 0 &&
                               dbus_message_is_method_call(in, "org.freedesktop.DBus.Properties", "GetAll")) {
                        DBusMessage *rp = dbus_message_new_method_return(in);
                        DBusMessageIter rit, dict, ent, var, mdict, ment, mvar;
                        dbus_message_iter_init_append(rp, &rit);
                        dbus_message_iter_open_container(&rit, DBUS_TYPE_ARRAY, "{sv}", &dict);

                        const char *kp = "PlaybackStatus", *vp = "Playing";
                        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                        dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &kp);
                        dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &vp);
                        dbus_message_iter_close_container(&ent, &var);
                        dbus_message_iter_close_container(&dict, &ent);

                        const char *km = "Metadata", *mk = "xesam:title", *mv = "Solaris Theme";
                        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                        dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &km);
                        dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "a{sv}", &var);
                        dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "{sv}", &mdict);
                        dbus_message_iter_open_container(&mdict, DBUS_TYPE_DICT_ENTRY, NULL, &ment);
                        dbus_message_iter_append_basic(&ment, DBUS_TYPE_STRING, &mk);
                        dbus_message_iter_open_container(&ment, DBUS_TYPE_VARIANT, "s", &mvar);
                        dbus_message_iter_append_basic(&mvar, DBUS_TYPE_STRING, &mv);
                        dbus_message_iter_close_container(&ment, &mvar);
                        dbus_message_iter_close_container(&mdict, &ment);
                        dbus_message_iter_close_container(&var, &mdict);
                        dbus_message_iter_close_container(&ent, &var);
                        dbus_message_iter_close_container(&dict, &ent);

                        dbus_message_iter_close_container(&rit, &dict);
                        dbus_connection_send(c, rp, NULL);
                        dbus_connection_flush(c);
                        dbus_message_unref(rp);
                    } else if (in_path && strcmp(in_path, "/org/mpris/MediaPlayer2") == 0 &&
                               dbus_message_is_method_call(in, "org.mpris.MediaPlayer2.Player", "PlayPause")) {
                        DBusMessage *rp = dbus_message_new_method_return(in);
                        dbus_connection_send(c, rp, NULL);
                        dbus_connection_flush(c);
                        dbus_message_unref(rp);
                        mpris_playpause_ok = true;
                    } else if (dbus_message_is_method_call(in, "org.freedesktop.DBus.Properties", "GetAll")) {
                        DBusMessage *rp = dbus_message_new_method_return(in);
                        DBusMessageIter rit, dict, ent, var, parr, pst, pbytes;
                        dbus_message_iter_init_append(rp, &rit);
                        dbus_message_iter_open_container(&rit, DBUS_TYPE_ARRAY, "{sv}", &dict);

                        const char *ki = "Id", *vi = "test-sni";
                        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                        dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &ki);
                        dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &vi);
                        dbus_message_iter_close_container(&ent, &var);
                        dbus_message_iter_close_container(&dict, &ent);

                        const char *kt = "Title", *vt = "Sync Agent";
                        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                        dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &kt);
                        dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var);
                        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &vt);
                        dbus_message_iter_close_container(&ent, &var);
                        dbus_message_iter_close_container(&dict, &ent);

                        const char *k_px = "IconPixmap";
                        unsigned char raw_icon[4 * 4 * 4];
                        for (size_t q = 0; q < sizeof(raw_icon); q += 4) {
                            raw_icon[q + 0] = 0xff;
                            raw_icon[q + 1] = 0x22;
                            raw_icon[q + 2] = 0xaa;
                            raw_icon[q + 3] = 0x66;
                        }
                        dbus_int32_t iw = 4, ih = 4;
                        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                        dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k_px);
                        dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "a(iiay)", &var);
                        dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "(iiay)", &parr);
                        dbus_message_iter_open_container(&parr, DBUS_TYPE_STRUCT, NULL, &pst);
                        dbus_message_iter_append_basic(&pst, DBUS_TYPE_INT32, &iw);
                        dbus_message_iter_append_basic(&pst, DBUS_TYPE_INT32, &ih);
                        dbus_message_iter_open_container(&pst, DBUS_TYPE_ARRAY, "y", &pbytes);
                        const unsigned char *rbp = raw_icon;
                        dbus_message_iter_append_fixed_array(&pbytes, DBUS_TYPE_BYTE, &rbp, (int)sizeof(raw_icon));
                        dbus_message_iter_close_container(&pst, &pbytes);
                        dbus_message_iter_close_container(&parr, &pst);
                        dbus_message_iter_close_container(&var, &parr);
                        dbus_message_iter_close_container(&ent, &var);
                        dbus_message_iter_close_container(&dict, &ent);

                        dbus_message_iter_close_container(&rit, &dict);
                        dbus_connection_send(c, rp, NULL);
                        dbus_connection_flush(c);
                        dbus_message_unref(rp);
                    } else if (dbus_message_is_method_call(in, "org.kde.StatusNotifierItem", "Activate")) {
                        DBusMessage *rp = dbus_message_new_method_return(in);
                        dbus_connection_send(c, rp, NULL);
                        dbus_connection_flush(c);
                        dbus_message_unref(rp);
                        activated = true;
                    }
                    dbus_message_unref(in);
                }
            }
            dbus_connection_close(c);
            dbus_connection_unref(c);
            _exit((activated && action_invoked_ok && notif_closed_ok && mpris_playpause_ok) ? 0 : 2);
        }

        for (int i = 0; i < 60 && model.sni_count == 0; ++i) {
            ck_status_dbus_step();
            usleep(20000);
        }
        assert(g_toasts >= 2);
        assert(model.notif_count >= 2);
        {
            const CkNotification *untyped = NULL;
            for (int i = 0; i < model.notif_count; ++i) {
                if (strcmp(model.notifs[i].summary, "Untyped client") == 0) untyped = &model.notifs[i];
            }
            assert(untyped != NULL);
            assert(strcmp(untyped->body, "int32 replaces_id") == 0);
            assert(untyped->action_count == 1);
            assert(strcmp(untyped->action_keys[0], "open") == 0);
            assert(ck_status_dbus_invoke_action(&model, untyped->id, "open") == true);
        }
        assert(model.notif_count >= 1);
        assert(strcmp(model.notifs[0].summary, "Hello Sun/IBM") == 0);
        assert(model.notifs[0].action_count == 2);
        assert(strcmp(model.notifs[0].action_keys[0], "reply") == 0);
        assert(strcmp(model.notifs[0].action_labels[0], "Quick Reply") == 0);
        assert(strcmp(model.notifs[0].action_keys[1], "archive") == 0);
        assert(strcmp(model.notifs[0].action_labels[1], "Archive") == 0);

        /* Invoke notification action -> emits ActionInvoked + NotificationClosed(2) and removes non-resident */
        uint32_t target_nid = model.notifs[0].id;
        assert(ck_status_dbus_invoke_action(&model, target_nid, "reply") == true);
        assert(ck_status_model_find_notification(&model, target_nid) == NULL);

        /* Resident notification must stay in history after action invocation */
        uint32_t res_nid = ck_status_model_add_notification(&model, 0, "Player", "Now Playing", "Track 1", 1, 0);
        CkNotification *rn = ck_status_model_find_notification(&model, res_nid);
        assert(rn != NULL);
        rn->resident = true;
        rn->action_count = 1;
        snprintf(rn->action_keys[0], sizeof(rn->action_keys[0]), "pause");
        snprintf(rn->action_labels[0], sizeof(rn->action_labels[0]), "Pause");
        assert(ck_status_dbus_invoke_action(&model, res_nid, "pause") == true);
        assert(ck_status_model_find_notification(&model, res_nid) != NULL);

        /* Poll MPRIS2 player in child and invoke PlayPause */
        ck_status_hw_poll(&model);
        assert(model.mpris.available == true);
        assert(strcmp(model.mpris.identity, "CK Test Player") == 0);
        assert(strcmp(model.mpris.playback_status, "Playing") == 0);
        assert(strcmp(model.mpris.title, "Solaris Theme") == 0);
        assert(ck_status_mpris_action(&model.mpris, "PlayPause") == true);

        assert(g_secret_prompts == 1);
        assert(strcmp(g_last_secret_req.conn_id, "CorpVPN") == 0);
        assert(g_last_secret_req.is_vpn == true);
        assert(g_bt_prompts == 2);
        assert(model.sni_count == 1);
        assert(strcmp(model.sni_items[0].title, "Sync Agent") == 0);
        assert(model.sni_items[0].icon_w == 4 && model.sni_items[0].icon_h == 4);
        assert(model.sni_items[0].argb_pixels != NULL);
        assert(model.sni_items[0].argb_pixels[0] == 0xff22aa66U);

        ck_status_dbus_sni_activate(&model.sni_items[0], 120, 840, 1);
        int wstatus = 0;
        waitpid(child, &wstatus, 0);
        assert(WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0);

        for (int i = 0; i < 20 && model.sni_count > 0; ++i) {
            ck_status_dbus_step();
            usleep(15000);
        }
        assert(model.sni_count == 0);
        ck_status_dbus_shutdown(&model);
    }

    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", work);
    assert(system(cmd) == 0);
    printf("ck-status model, SecretAgent, BlueZ Agent1 & D-Bus tests passed\n");
    return 0;
}
