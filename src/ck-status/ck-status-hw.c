/*
 * ck-status-hw.c - Power/Battery, Wi-Fi/VPN (NetworkManager), Bluetooth (BlueZ),
 *                  MPRIS media player, PipeWire/PulseAudio quick summary &
 *                  unread-lamp collectors and D-Bus controls for ck-status.
 */

#define _GNU_SOURCE
#include "ck-status.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dbus/dbus.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *sysfs_class_root(void) {
    const char *env = getenv("CK_STATUS_SYSFS_ROOT");
    return (env && env[0]) ? env : "/sys/class";
}

static bool read_trimmed_line(const char *path, char *out, size_t out_sz) {
    if (!path || !out || out_sz == 0) return false;
    out[0] = '\0';
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    if (!fgets(out, (int)out_sz, fp)) {
        fclose(fp);
        return false;
    }
    fclose(fp);
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' || out[len - 1] == ' ')) {
        out[--len] = '\0';
    }
    return true;
}

static long long read_ll_file(const char *path, long long fallback) {
    char buf[64];
    if (!read_trimmed_line(path, buf, sizeof(buf))) return fallback;
    char *end = NULL;
    long long v = strtoll(buf, &end, 10);
    return (end && end != buf) ? v : fallback;
}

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

static const char *normalize_power_profile(const char *raw) {
    if (!raw || !raw[0]) return "balanced";
    if (strcasecmp(raw, "power-saver") == 0 || strcasecmp(raw, "low-power") == 0 ||
        strcasecmp(raw, "quiet") == 0) {
        return "power-saver";
    }
    if (strcasecmp(raw, "performance") == 0) {
        return "performance";
    }
    return "balanced";
}

static void power_policy_conf_path(char *out, size_t out_sz) {
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        char d1[1024];
        snprintf(d1, sizeof(d1), "%.960s/ck-core", xdg);
        mkdir(xdg, 0755);
        mkdir(d1, 0755);
        snprintf(out, out_sz, "%.980s/power-policy.conf", d1);
        return;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) home = "/var/tmp";
    char d0[1024], d1[1088];
    snprintf(d0, sizeof(d0), "%.960s/.config", home);
    snprintf(d1, sizeof(d1), "%.1000s/ck-core", d0);
    mkdir(d0, 0755);
    mkdir(d1, 0755);
    snprintf(out, out_sz, "%.1024s/power-policy.conf", d1);
}

void ck_status_power_load_policy(CkPowerPolicy *policy) {
    if (!policy) return;
    memset(policy, 0, sizeof(*policy));
    safe_copy(policy->power_profile, sizeof(policy->power_profile), "balanced");
    policy->ac_suspend_sec = 0;      /* Never */
    policy->bat_suspend_sec = 900;   /* 15 min */
    safe_copy(policy->lid_action, sizeof(policy->lid_action), "docked-clamshell");

    char path[PATH_MAX];
    power_policy_conf_path(path, sizeof(path));
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p || *p == '#') continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = p;
        const char *v = eq + 1;
        if (strcmp(k, "power_profile") == 0) {
            safe_copy(policy->power_profile, sizeof(policy->power_profile),
                      normalize_power_profile(v));
        } else if (strcmp(k, "ac_suspend_sec") == 0) {
            int s = atoi(v);
            if (s < 0) s = 0;
            if (s > 86400) s = 86400;
            policy->ac_suspend_sec = s;
        } else if (strcmp(k, "bat_suspend_sec") == 0) {
            int s = atoi(v);
            if (s < 0) s = 0;
            if (s > 86400) s = 86400;
            policy->bat_suspend_sec = s;
        } else if (strcmp(k, "lid_action") == 0) {
            if (strcmp(v, "docked-clamshell") == 0 || strcmp(v, "suspend") == 0 ||
                strcmp(v, "lock") == 0 || strcmp(v, "nothing") == 0) {
                safe_copy(policy->lid_action, sizeof(policy->lid_action), v);
            }
        }
    }
    fclose(fp);
}

bool ck_status_power_save_policy(const CkPowerPolicy *policy) {
    if (!policy) return false;
    char path[PATH_MAX], tmp[PATH_MAX + 32];
    power_policy_conf_path(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
    FILE *fp = fopen(tmp, "w");
    if (!fp) return false;
    fprintf(fp, "power_profile=%s\n", normalize_power_profile(policy->power_profile));
    fprintf(fp, "ac_suspend_sec=%d\n", policy->ac_suspend_sec);
    fprintf(fp, "bat_suspend_sec=%d\n", policy->bat_suspend_sec);
    fprintf(fp, "lid_action=%s\n",
            policy->lid_action[0] ? policy->lid_action : "docked-clamshell");
    if (fclose(fp) != 0) {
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
 * 1. Battery & Power Supply (/sys/class/power_supply + platform_profile)
 * ------------------------------------------------------------------------- */
static void poll_battery(CkBatteryState *bat, const CkPowerPolicy *policy) {
    memset(bat, 0, sizeof(*bat));
    bat->capacity_pct = -1;
    bat->minutes_remaining = -1;
    safe_copy(bat->status_text, sizeof(bat->status_text), "AC Power");
    safe_copy(bat->power_profile, sizeof(bat->power_profile),
              (policy && policy->power_profile[0]) ? policy->power_profile : "balanced");

    char pprof[64];
    const char *pprof_env = getenv("CK_POWER_PROFILE_SYSFS");
    if (pprof_env && pprof_env[0] && read_trimmed_line(pprof_env, pprof, sizeof(pprof)) && pprof[0]) {
        safe_copy(bat->power_profile, sizeof(bat->power_profile), normalize_power_profile(pprof));
    } else if (read_trimmed_line("/sys/firmware/acpi/platform_profile", pprof, sizeof(pprof)) && pprof[0]) {
        safe_copy(bat->power_profile, sizeof(bat->power_profile), normalize_power_profile(pprof));
    }

    char ps_dir[512];
    snprintf(ps_dir, sizeof(ps_dir), "%s/power_supply", sysfs_class_root());
    DIR *d = opendir(ps_dir);
    if (!d) {
        bat->ac_online = true;
        return;
    }

    long long total_energy_now = 0;
    long long total_energy_full = 0;
    long long total_power_now = 0;
    int cap_sum = 0;
    int bat_count = 0;
    bool saw_mains = false;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char base[768], type_path[832], type_buf[32];
        snprintf(base, sizeof(base), "%s/%s", ps_dir, ent->d_name);
        snprintf(type_path, sizeof(type_path), "%s/type", base);
        if (!read_trimmed_line(type_path, type_buf, sizeof(type_buf))) {
            if (strncmp(ent->d_name, "BAT", 3) == 0) {
                safe_copy(type_buf, sizeof(type_buf), "Battery");
            } else if (strncmp(ent->d_name, "AC", 2) == 0 || strncmp(ent->d_name, "ADP", 3) == 0) {
                safe_copy(type_buf, sizeof(type_buf), "Mains");
            } else {
                continue;
            }
        }

        if (strcasecmp(type_buf, "Mains") == 0 || strcasecmp(type_buf, "USB") == 0) {
            saw_mains = true;
            char online_path[832];
            snprintf(online_path, sizeof(online_path), "%s/online", base);
            if (read_ll_file(online_path, 0) > 0) {
                bat->ac_online = true;
            }
        } else if (strcasecmp(type_buf, "Battery") == 0) {
            char pres_path[832];
            snprintf(pres_path, sizeof(pres_path), "%s/present", base);
            if (read_ll_file(pres_path, 1) == 0) continue;

            bat->present = true;
            if (bat->bat_name[0] == '\0') {
                safe_copy(bat->bat_name, sizeof(bat->bat_name), ent->d_name);
            }
            char model_p[832], status_p[832], cap_p[832];
            snprintf(model_p, sizeof(model_p), "%s/model_name", base);
            snprintf(status_p, sizeof(status_p), "%s/status", base);
            snprintf(cap_p, sizeof(cap_p), "%s/capacity", base);

            char mbuf[64];
            if (bat->model_name[0] == '\0' && read_trimmed_line(model_p, mbuf, sizeof(mbuf))) {
                safe_copy(bat->model_name, sizeof(bat->model_name), mbuf);
            }
            char sbuf[32];
            if (read_trimmed_line(status_p, sbuf, sizeof(sbuf))) {
                safe_copy(bat->status_text, sizeof(bat->status_text), sbuf);
                if (strcasecmp(sbuf, "Charging") == 0) bat->charging = true;
                else if (strcasecmp(sbuf, "Discharging") == 0) bat->discharging = true;
                else if (strcasecmp(sbuf, "Full") == 0 || strcasecmp(sbuf, "Not charging") == 0) bat->full = true;
            }
            long long cap = read_ll_file(cap_p, -1);
            if (cap >= 0 && cap <= 100) {
                cap_sum += (int)cap;
                bat_count++;
            }

            char en_now_p[832], en_full_p[832], pw_now_p[832];
            snprintf(en_now_p, sizeof(en_now_p), "%s/energy_now", base);
            snprintf(en_full_p, sizeof(en_full_p), "%s/energy_full", base);
            snprintf(pw_now_p, sizeof(pw_now_p), "%s/power_now", base);
            long long en_now = read_ll_file(en_now_p, -1);
            long long en_full = read_ll_file(en_full_p, -1);
            long long pw_now = read_ll_file(pw_now_p, -1);
            if (en_now < 0) {
                char ch_now_p[832], ch_full_p[832], cur_now_p[832], volt_p[832];
                snprintf(ch_now_p, sizeof(ch_now_p), "%s/charge_now", base);
                snprintf(ch_full_p, sizeof(ch_full_p), "%s/charge_full", base);
                snprintf(cur_now_p, sizeof(cur_now_p), "%s/current_now", base);
                snprintf(volt_p, sizeof(volt_p), "%s/voltage_now", base);
                long long ch_n = read_ll_file(ch_now_p, -1);
                long long ch_f = read_ll_file(ch_full_p, -1);
                long long cur_n = read_ll_file(cur_now_p, -1);
                long long volt = read_ll_file(volt_p, 12000000LL);
                if (ch_n >= 0) en_now = (ch_n * (volt / 1000LL)) / 1000LL;
                if (ch_f >= 0) en_full = (ch_f * (volt / 1000LL)) / 1000LL;
                if (cur_n >= 0) pw_now = (cur_n * (volt / 1000LL)) / 1000LL;
            }
            if (en_now > 0) total_energy_now += en_now;
            if (en_full > 0) total_energy_full += en_full;
            if (pw_now > 0) total_power_now += pw_now;
        }
    }
    closedir(d);

    if (!bat->present) {
        bat->ac_online = true;
        safe_copy(bat->status_text, sizeof(bat->status_text), "Workstation AC");
        return;
    }

    if (!saw_mains && !bat->discharging) {
        bat->ac_online = true;
    }
    if (bat_count > 0) {
        bat->capacity_pct = cap_sum / bat_count;
    } else if (total_energy_full > 0) {
        bat->capacity_pct = (int)((total_energy_now * 100LL) / total_energy_full);
    }
    if (bat->capacity_pct > 100) bat->capacity_pct = 100;

    if (total_power_now > 0) {
        bat->power_mw = (int)(total_power_now / 1000LL);
        if (bat->discharging && total_energy_now > 0) {
            bat->minutes_remaining = (int)((total_energy_now * 60LL) / total_power_now);
        } else if (bat->charging && total_energy_full > total_energy_now) {
            bat->minutes_remaining = (int)(((total_energy_full - total_energy_now) * 60LL) / total_power_now);
        }
    }
}

/* -------------------------------------------------------------------------
 * 2. Network, Wi-Fi & VPN (NetworkManager D-Bus + /sys/class/net)
 * ------------------------------------------------------------------------- */
static DBusBusType hw_dbus_type(void) {
    const char *env = getenv("CK_STATUS_SYSTEM_BUS");
    if (env && strcmp(env, "session") == 0) return DBUS_BUS_SESSION;
    return DBUS_BUS_SYSTEM;
}

static bool dbus_get_bool_prop(DBusConnection *conn, const char *dest, const char *path,
                               const char *iface, const char *prop, bool *out_val) {
    DBusMessage *msg = dbus_message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Get");
    if (!msg) return false;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 350, &err);
    dbus_message_unref(msg);
    if (!reply) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessageIter it, sub;
    bool ok = false;
    if (dbus_message_iter_init(reply, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &sub);
        if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_BOOLEAN) {
            dbus_bool_t b = FALSE;
            dbus_message_iter_get_basic(&sub, &b);
            *out_val = (b != FALSE);
            ok = true;
        }
    }
    dbus_message_unref(reply);
    return ok;
}

static bool dbus_set_bool_prop(DBusConnection *conn, const char *dest, const char *path,
                               const char *iface, const char *prop, bool val) {
    DBusMessage *msg = dbus_message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Set");
    if (!msg) return false;
    DBusMessageIter it, sub;
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop);
    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &sub);
    dbus_bool_t b = val ? TRUE : FALSE;
    dbus_message_iter_append_basic(&sub, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(&it, &sub);

    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 600, &err);
    dbus_message_unref(msg);
    if (!reply) {
        dbus_error_free(&err);
        return false;
    }
    dbus_message_unref(reply);
    return true;
}

static bool dbus_get_string_prop(DBusConnection *conn, const char *dest, const char *path,
                                 const char *iface, const char *prop, char *out_val, size_t out_sz) {
    if (!conn || !out_val || out_sz == 0) return false;
    out_val[0] = '\0';
    DBusMessage *msg = dbus_message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Get");
    if (!msg) return false;
    dbus_message_append_args(msg, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 350, &err);
    dbus_message_unref(msg);
    if (!reply) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessageIter it, sub;
    bool ok = false;
    if (dbus_message_iter_init(reply, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
        dbus_message_iter_recurse(&it, &sub);
        if (dbus_message_iter_get_arg_type(&sub) == DBUS_TYPE_STRING) {
            const char *s = NULL;
            dbus_message_iter_get_basic(&sub, &s);
            if (s && s[0]) {
                safe_copy(out_val, out_sz, s);
                ok = true;
            }
        }
    }
    dbus_message_unref(reply);
    return ok;
}

static bool dbus_set_string_prop(DBusConnection *conn, const char *dest, const char *path,
                                 const char *iface, const char *prop, const char *val) {
    if (!conn || !val) return false;
    DBusMessage *msg = dbus_message_new_method_call(dest, path, "org.freedesktop.DBus.Properties", "Set");
    if (!msg) return false;
    DBusMessageIter it, sub;
    dbus_message_iter_init_append(msg, &it);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &iface);
    dbus_message_iter_append_basic(&it, DBUS_TYPE_STRING, &prop);
    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "s", &sub);
    dbus_message_iter_append_basic(&sub, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&it, &sub);

    DBusError err;
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 600, &err);
    dbus_message_unref(msg);
    if (!reply) {
        dbus_error_free(&err);
        return false;
    }
    dbus_message_unref(reply);
    return true;
}

static void poll_power_profiles_dbus(CkBatteryState *bat) {
    if (!bat) return;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    dbus_error_free(&err);
    if (!conn) return;

    char active[64] = {0};
    if (dbus_get_string_prop(conn,
                             "org.freedesktop.UPower.PowerProfiles",
                             "/org/freedesktop/UPower/PowerProfiles",
                             "org.freedesktop.UPower.PowerProfiles",
                             "ActiveProfile", active, sizeof(active)) ||
        dbus_get_string_prop(conn,
                             "net.hadess.PowerProfiles",
                             "/net/hadess/PowerProfiles",
                             "net.hadess.PowerProfiles",
                             "ActiveProfile", active, sizeof(active))) {
        safe_copy(bat->power_profile, sizeof(bat->power_profile), normalize_power_profile(active));
    }
    dbus_connection_unref(conn);
}

static bool write_sysfs_string(const char *path, const char *val) {
    if (!path || !path[0] || !val) return false;
    int fd = open(path, O_WRONLY | O_TRUNC | O_CREAT, 0644);
    if (fd < 0) fd = open(path, O_WRONLY);
    if (fd < 0) return false;
    size_t len = strlen(val);
    ssize_t wr = write(fd, val, len);
    if (wr == (ssize_t)len) {
        ssize_t nl_wr = write(fd, "\n", 1);
        (void)nl_wr;
    }
    close(fd);
    return wr == (ssize_t)len;
}

bool ck_status_power_set_profile(CkStatusModel *model, const char *profile) {
    const char *norm = normalize_power_profile(profile);
    bool applied = false;

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    dbus_error_free(&err);
    if (conn) {
        if (dbus_set_string_prop(conn,
                                 "org.freedesktop.UPower.PowerProfiles",
                                 "/org/freedesktop/UPower/PowerProfiles",
                                 "org.freedesktop.UPower.PowerProfiles",
                                 "ActiveProfile", norm)) {
            applied = true;
        } else if (dbus_set_string_prop(conn,
                                        "net.hadess.PowerProfiles",
                                        "/net/hadess/PowerProfiles",
                                        "net.hadess.PowerProfiles",
                                        "ActiveProfile", norm)) {
            applied = true;
        }
        dbus_connection_unref(conn);
    }

    const char *pprof_env = getenv("CK_POWER_PROFILE_SYSFS");
    if (pprof_env && pprof_env[0]) {
        if (write_sysfs_string(pprof_env, norm)) applied = true;
    } else if (!applied) {
        if (write_sysfs_string("/sys/firmware/acpi/platform_profile", norm)) {
            applied = true;
        } else if (strcmp(norm, "power-saver") == 0 &&
                   write_sysfs_string("/sys/firmware/acpi/platform_profile", "low-power")) {
            applied = true;
        }
    }

    if (model) {
        safe_copy(model->battery.power_profile, sizeof(model->battery.power_profile), norm);
        safe_copy(model->power_policy.power_profile, sizeof(model->power_policy.power_profile), norm);
        ck_status_power_save_policy(&model->power_policy);
    }
    return applied;
}

bool ck_status_power_invoke_suspend(void) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    dbus_error_free(&err);
    if (!conn) return false;

    DBusMessage *msg = dbus_message_new_method_call(
        "org.freedesktop.login1",
        "/org/freedesktop/login1",
        "org.freedesktop.login1.Manager",
        "Suspend"
    );
    if (!msg) {
        dbus_connection_unref(conn);
        return false;
    }
    dbus_bool_t interactive = TRUE;
    dbus_message_append_args(msg, DBUS_TYPE_BOOLEAN, &interactive, DBUS_TYPE_INVALID);
    dbus_error_init(&err);
    DBusMessage *reply = dbus_connection_send_with_reply_and_block(conn, msg, 1500, &err);
    dbus_error_free(&err);
    dbus_message_unref(msg);
    bool ok = false;
    if (reply) {
        dbus_message_unref(reply);
        ok = true;
    }
    dbus_connection_unref(conn);
    return ok;
}

bool ck_status_power_poll_upower_lid(bool *out_lid_present, bool *out_lid_closed) {
    if (out_lid_present) *out_lid_present = false;
    if (out_lid_closed) *out_lid_closed = false;

    const char *lid_file = getenv("CK_LID_STATE_FILE");
    if (lid_file && lid_file[0]) {
        char buf[64];
        if (read_trimmed_line(lid_file, buf, sizeof(buf)) && buf[0]) {
            if (out_lid_present) *out_lid_present = true;
            bool closed = (strcasecmp(buf, "closed") == 0 || strcmp(buf, "1") == 0 ||
                           strcasecmp(buf, "on") == 0);
            if (out_lid_closed) *out_lid_closed = closed;
            return true;
        }
    }

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    dbus_error_free(&err);
    if (!conn) return false;

    bool present = false;
    bool closed = false;
    bool got_closed = dbus_get_bool_prop(conn,
                                         "org.freedesktop.UPower",
                                         "/org/freedesktop/UPower",
                                         "org.freedesktop.UPower",
                                         "LidIsClosed", &closed);
    bool got_pres = dbus_get_bool_prop(conn,
                                       "org.freedesktop.UPower",
                                       "/org/freedesktop/UPower",
                                       "org.freedesktop.UPower",
                                       "LidIsPresent", &present);
    dbus_connection_unref(conn);
    if (!got_closed && !got_pres) return false;
    if (!got_pres) present = true;
    if (out_lid_present) *out_lid_present = present;
    if (out_lid_closed) *out_lid_closed = closed;
    return true;
}

typedef struct {
    char ssid[64];
    char conn_path[128];
} SavedWifiEntry;

static void poll_nm_settings_and_active(
    DBusConnection *conn,
    CkNetState *net,
    SavedWifiEntry *saved_wifi,
    int *saved_wifi_count,
    int max_saved_wifi
) {
    *saved_wifi_count = 0;

    /* 1. ListConnections on /org/freedesktop/NetworkManager/Settings */
    DBusMessage *m_list = dbus_message_new_method_call(
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager/Settings",
        "org.freedesktop.NetworkManager.Settings",
        "ListConnections"
    );
    if (m_list) {
        DBusError err;
        dbus_error_init(&err);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m_list, 350, &err);
        dbus_message_unref(m_list);
        if (rep) {
            DBusMessageIter it, carr;
            if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&it, &carr);
                while (dbus_message_iter_get_arg_type(&carr) == DBUS_TYPE_OBJECT_PATH) {
                    const char *cpath = NULL;
                    dbus_message_iter_get_basic(&carr, &cpath);
                    if (cpath && cpath[0]) {
                        DBusMessage *mg = dbus_message_new_method_call(
                            "org.freedesktop.NetworkManager", cpath,
                            "org.freedesktop.NetworkManager.Settings.Connection", "GetSettings"
                        );
                        if (mg) {
                            DBusError e2;
                            dbus_error_init(&e2);
                            DBusMessage *rg = dbus_connection_send_with_reply_and_block(conn, mg, 250, &e2);
                            dbus_message_unref(mg);
                            if (rg) {
                                char cid[96] = {0}, ctype[32] = {0}, wssid[64] = {0};
                                DBusMessageIter rroot, sdict;
                                if (dbus_message_iter_init(rg, &rroot) &&
                                    dbus_message_iter_get_arg_type(&rroot) == DBUS_TYPE_ARRAY) {
                                    dbus_message_iter_recurse(&rroot, &sdict);
                                    while (dbus_message_iter_get_arg_type(&sdict) == DBUS_TYPE_DICT_ENTRY) {
                                        DBusMessageIter skv, pdict;
                                        const char *sname = NULL;
                                        dbus_message_iter_recurse(&sdict, &skv);
                                        dbus_message_iter_get_basic(&skv, &sname);
                                        dbus_message_iter_next(&skv);
                                        if (sname && dbus_message_iter_get_arg_type(&skv) == DBUS_TYPE_ARRAY) {
                                            dbus_message_iter_recurse(&skv, &pdict);
                                            while (dbus_message_iter_get_arg_type(&pdict) == DBUS_TYPE_DICT_ENTRY) {
                                                DBusMessageIter pkv, pvar;
                                                const char *pk = NULL;
                                                dbus_message_iter_recurse(&pdict, &pkv);
                                                dbus_message_iter_get_basic(&pkv, &pk);
                                                dbus_message_iter_next(&pkv);
                                                if (dbus_message_iter_get_arg_type(&pkv) == DBUS_TYPE_VARIANT) {
                                                    dbus_message_iter_recurse(&pkv, &pvar);
                                                    int vt = dbus_message_iter_get_arg_type(&pvar);
                                                    if (strcmp(sname, "connection") == 0) {
                                                        if (pk && strcmp(pk, "id") == 0 && vt == DBUS_TYPE_STRING) {
                                                            const char *s = NULL;
                                                            dbus_message_iter_get_basic(&pvar, &s);
                                                            safe_copy(cid, sizeof(cid), s);
                                                        } else if (pk && strcmp(pk, "type") == 0 && vt == DBUS_TYPE_STRING) {
                                                            const char *s = NULL;
                                                            dbus_message_iter_get_basic(&pvar, &s);
                                                            safe_copy(ctype, sizeof(ctype), s);
                                                        }
                                                    } else if (strcmp(sname, "802-11-wireless") == 0) {
                                                        if (pk && strcmp(pk, "ssid") == 0 && vt == DBUS_TYPE_ARRAY) {
                                                            DBusMessageIter ba;
                                                            dbus_message_iter_recurse(&pvar, &ba);
                                                            if (dbus_message_iter_get_arg_type(&ba) == DBUS_TYPE_BYTE) {
                                                                const unsigned char *bytes = NULL;
                                                                int nbytes = 0;
                                                                dbus_message_iter_get_fixed_array(&ba, &bytes, &nbytes);
                                                                if (bytes && nbytes > 0) {
                                                                    size_t cp = (size_t)nbytes < sizeof(wssid) - 1 ? (size_t)nbytes : sizeof(wssid) - 1;
                                                                    memcpy(wssid, bytes, cp);
                                                                    wssid[cp] = '\0';
                                                                }
                                                            }
                                                        }
                                                    }
                                                }
                                                dbus_message_iter_next(&pdict);
                                            }
                                        }
                                        dbus_message_iter_next(&sdict);
                                    }
                                }
                                dbus_message_unref(rg);

                                if (strcmp(ctype, "802-11-wireless") == 0 && wssid[0] &&
                                    *saved_wifi_count < max_saved_wifi) {
                                    safe_copy(saved_wifi[*saved_wifi_count].ssid,
                                              sizeof(saved_wifi[*saved_wifi_count].ssid), wssid);
                                    safe_copy(saved_wifi[*saved_wifi_count].conn_path,
                                              sizeof(saved_wifi[*saved_wifi_count].conn_path), cpath);
                                    (*saved_wifi_count)++;
                                } else if ((strcmp(ctype, "vpn") == 0 || strcmp(ctype, "wireguard") == 0) &&
                                           net->vpn_count < CK_STATUS_MAX_VPNS) {
                                    CkVpnProfile *vp = &net->vpns[net->vpn_count++];
                                    memset(vp, 0, sizeof(*vp));
                                    safe_copy(vp->id, sizeof(vp->id), cid[0] ? cid : cpath);
                                    safe_copy(vp->type, sizeof(vp->type), ctype);
                                    safe_copy(vp->conn_path, sizeof(vp->conn_path), cpath);
                                }
                            } else {
                                dbus_error_free(&e2);
                            }
                        }
                    }
                    dbus_message_iter_next(&carr);
                }
            }
            dbus_message_unref(rep);
        } else {
            dbus_error_free(&err);
        }
    }

    /* 2. Query ActiveConnections on /org/freedesktop/NetworkManager */
    DBusMessage *m_act = dbus_message_new_method_call(
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager",
        "org.freedesktop.DBus.Properties",
        "Get"
    );
    if (m_act) {
        const char *nm_if = "org.freedesktop.NetworkManager";
        const char *ac_prop = "ActiveConnections";
        dbus_message_append_args(m_act, DBUS_TYPE_STRING, &nm_if, DBUS_TYPE_STRING, &ac_prop, DBUS_TYPE_INVALID);
        DBusError err;
        dbus_error_init(&err);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m_act, 300, &err);
        dbus_message_unref(m_act);
        if (rep) {
            DBusMessageIter it, var, arr;
            if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&it, &var);
                if (dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_ARRAY) {
                    dbus_message_iter_recurse(&var, &arr);
                    while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_OBJECT_PATH) {
                        const char *apath = NULL;
                        dbus_message_iter_get_basic(&arr, &apath);
                        if (apath && apath[0]) {
                            DBusMessage *ma = dbus_message_new_method_call(
                                "org.freedesktop.NetworkManager", apath,
                                "org.freedesktop.DBus.Properties", "GetAll"
                            );
                            const char *ac_if = "org.freedesktop.NetworkManager.Connection.Active";
                            dbus_message_append_args(ma, DBUS_TYPE_STRING, &ac_if, DBUS_TYPE_INVALID);
                            DBusError e2;
                            dbus_error_init(&e2);
                            DBusMessage *ra = dbus_connection_send_with_reply_and_block(conn, ma, 250, &e2);
                            dbus_message_unref(ma);
                            if (ra) {
                                char cpath[128] = {0}, ctype[32] = {0};
                                uint32_t state = 0;
                                DBusMessageIter ri, rdict;
                                if (dbus_message_iter_init(ra, &ri) &&
                                    dbus_message_iter_get_arg_type(&ri) == DBUS_TYPE_ARRAY) {
                                    dbus_message_iter_recurse(&ri, &rdict);
                                    while (dbus_message_iter_get_arg_type(&rdict) == DBUS_TYPE_DICT_ENTRY) {
                                        DBusMessageIter kv, vv;
                                        const char *k = NULL;
                                        dbus_message_iter_recurse(&rdict, &kv);
                                        dbus_message_iter_get_basic(&kv, &k);
                                        dbus_message_iter_next(&kv);
                                        if (dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_VARIANT) {
                                            dbus_message_iter_recurse(&kv, &vv);
                                            int vt = dbus_message_iter_get_arg_type(&vv);
                                            if (k && strcmp(k, "Connection") == 0 && vt == DBUS_TYPE_OBJECT_PATH) {
                                                const char *s = NULL;
                                                dbus_message_iter_get_basic(&vv, &s);
                                                safe_copy(cpath, sizeof(cpath), s);
                                            } else if (k && strcmp(k, "Type") == 0 && vt == DBUS_TYPE_STRING) {
                                                const char *s = NULL;
                                                dbus_message_iter_get_basic(&vv, &s);
                                                safe_copy(ctype, sizeof(ctype), s);
                                            } else if (k && strcmp(k, "State") == 0 && vt == DBUS_TYPE_UINT32) {
                                                dbus_message_iter_get_basic(&vv, &state);
                                            }
                                        }
                                        dbus_message_iter_next(&rdict);
                                    }
                                }
                                dbus_message_unref(ra);

                                if (state == 1 || state == 2) {
                                    if (strcmp(ctype, "802-11-wireless") == 0 && !net->active_wifi_conn_path[0]) {
                                        safe_copy(net->active_wifi_conn_path, sizeof(net->active_wifi_conn_path), apath);
                                    }
                                    for (int v = 0; v < net->vpn_count; ++v) {
                                        if (strcmp(net->vpns[v].conn_path, cpath) == 0) {
                                            net->vpns[v].active = true;
                                            safe_copy(net->vpns[v].active_conn_path,
                                                      sizeof(net->vpns[v].active_conn_path), apath);
                                        }
                                    }
                                }
                            } else {
                                dbus_error_free(&e2);
                            }
                        }
                        dbus_message_iter_next(&arr);
                    }
                }
            }
            dbus_message_unref(rep);
        } else {
            dbus_error_free(&err);
        }
    }
}

static void poll_nm_wifi(CkNetState *net) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return;
    }
    bool w_en = false;
    if (!dbus_get_bool_prop(conn, "org.freedesktop.NetworkManager",
                            "/org/freedesktop/NetworkManager",
                            "org.freedesktop.NetworkManager",
                            "WirelessEnabled", &w_en)) {
        dbus_connection_unref(conn);
        return;
    }
    net->nm_available = true;
    net->wifi_enabled = w_en;

    SavedWifiEntry saved_wifi[64];
    int saved_wifi_count = 0;
    poll_nm_settings_and_active(conn, net, saved_wifi, &saved_wifi_count, 64);

    DBusMessage *m_devs = dbus_message_new_method_call(
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager",
        "org.freedesktop.NetworkManager",
        "GetDevices"
    );
    if (m_devs) {
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m_devs, 350, &err);
        dbus_message_unref(m_devs);
        if (rep) {
            DBusMessageIter it, arr;
            if (dbus_message_iter_init(rep, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&it, &arr);
                while (dbus_message_iter_get_arg_type(&arr) == DBUS_TYPE_OBJECT_PATH) {
                    const char *dev_path = NULL;
                    dbus_message_iter_get_basic(&arr, &dev_path);
                    DBusMessage *m_aps = dbus_message_new_method_call(
                        "org.freedesktop.NetworkManager", dev_path,
                        "org.freedesktop.NetworkManager.Device.Wireless", "GetAllAccessPoints"
                    );
                    if (m_aps) {
                        DBusError e2;
                        dbus_error_init(&e2);
                        DBusMessage *r_aps = dbus_connection_send_with_reply_and_block(conn, m_aps, 300, &e2);
                        dbus_message_unref(m_aps);
                        if (r_aps) {
                            net->wifi_present = true;
                            if (!net->wifi_device_path[0]) {
                                safe_copy(net->wifi_device_path, sizeof(net->wifi_device_path), dev_path);
                            }
                            char active_ap[128] = {0};
                            DBusMessage *m_act = dbus_message_new_method_call(
                                "org.freedesktop.NetworkManager", dev_path,
                                "org.freedesktop.DBus.Properties", "Get"
                            );
                            const char *w_if = "org.freedesktop.NetworkManager.Device.Wireless";
                            const char *ap_prop = "ActiveAccessPoint";
                            dbus_message_append_args(m_act, DBUS_TYPE_STRING, &w_if, DBUS_TYPE_STRING, &ap_prop, DBUS_TYPE_INVALID);
                            DBusError e3;
                            dbus_error_init(&e3);
                            DBusMessage *r_act = dbus_connection_send_with_reply_and_block(conn, m_act, 250, &e3);
                            dbus_message_unref(m_act);
                            if (r_act) {
                                DBusMessageIter ia, iv;
                                if (dbus_message_iter_init(r_act, &ia) && dbus_message_iter_get_arg_type(&ia) == DBUS_TYPE_VARIANT) {
                                    dbus_message_iter_recurse(&ia, &iv);
                                    if (dbus_message_iter_get_arg_type(&iv) == DBUS_TYPE_OBJECT_PATH) {
                                        const char *ap_p = NULL;
                                        dbus_message_iter_get_basic(&iv, &ap_p);
                                        if (ap_p && strcmp(ap_p, "/") != 0) {
                                            safe_copy(active_ap, sizeof(active_ap), ap_p);
                                        }
                                    }
                                }
                                dbus_message_unref(r_act);
                            } else {
                                dbus_error_free(&e3);
                            }

                            DBusMessageIter iap, ap_arr;
                            if (dbus_message_iter_init(r_aps, &iap) && dbus_message_iter_get_arg_type(&iap) == DBUS_TYPE_ARRAY) {
                                dbus_message_iter_recurse(&iap, &ap_arr);
                                while (dbus_message_iter_get_arg_type(&ap_arr) == DBUS_TYPE_OBJECT_PATH &&
                                       net->ap_count < CK_STATUS_MAX_WIFI_APS) {
                                    const char *ap_path = NULL;
                                    dbus_message_iter_get_basic(&ap_arr, &ap_path);
                                    DBusMessage *m_all = dbus_message_new_method_call(
                                        "org.freedesktop.NetworkManager", ap_path,
                                        "org.freedesktop.DBus.Properties", "GetAll"
                                    );
                                    const char *ap_if = "org.freedesktop.NetworkManager.AccessPoint";
                                    dbus_message_append_args(m_all, DBUS_TYPE_STRING, &ap_if, DBUS_TYPE_INVALID);
                                    DBusError e4;
                                    dbus_error_init(&e4);
                                    DBusMessage *r_all = dbus_connection_send_with_reply_and_block(conn, m_all, 250, &e4);
                                    dbus_message_unref(m_all);
                                    if (r_all) {
                                        CkWifiAp ap = {0};
                                        safe_copy(ap.ap_dbus_path, sizeof(ap.ap_dbus_path), ap_path);
                                        safe_copy(ap.device_dbus_path, sizeof(ap.device_dbus_path), dev_path);
                                        ap.in_use = (active_ap[0] && strcmp(active_ap, ap_path) == 0);

                                        uint32_t flags = 0, wpa_flags = 0, rsn_flags = 0;
                                        DBusMessageIter idict, ient;
                                        if (dbus_message_iter_init(r_all, &idict) &&
                                            dbus_message_iter_get_arg_type(&idict) == DBUS_TYPE_ARRAY) {
                                            dbus_message_iter_recurse(&idict, &ient);
                                            while (dbus_message_iter_get_arg_type(&ient) == DBUS_TYPE_DICT_ENTRY) {
                                                DBusMessageIter kv, vv;
                                                const char *k = NULL;
                                                dbus_message_iter_recurse(&ient, &kv);
                                                dbus_message_iter_get_basic(&kv, &k);
                                                dbus_message_iter_next(&kv);
                                                dbus_message_iter_recurse(&kv, &vv);
                                                int vt = dbus_message_iter_get_arg_type(&vv);
                                                if (k && strcmp(k, "Strength") == 0 && vt == DBUS_TYPE_BYTE) {
                                                    unsigned char st = 0;
                                                    dbus_message_iter_get_basic(&vv, &st);
                                                    ap.signal_pct = (int)st;
                                                } else if (k && strcmp(k, "Ssid") == 0 && vt == DBUS_TYPE_ARRAY) {
                                                    DBusMessageIter ba;
                                                    dbus_message_iter_recurse(&vv, &ba);
                                                    int n_bytes = 0;
                                                    const unsigned char *bytes = NULL;
                                                    dbus_message_iter_get_fixed_array(&ba, &bytes, &n_bytes);
                                                    if (bytes && n_bytes > 0) {
                                                        size_t cp = (size_t)n_bytes < sizeof(ap.ssid) - 1 ? (size_t)n_bytes : sizeof(ap.ssid) - 1;
                                                        memcpy(ap.ssid, bytes, cp);
                                                        ap.ssid[cp] = '\0';
                                                    }
                                                } else if (k && strcmp(k, "Flags") == 0 && vt == DBUS_TYPE_UINT32) {
                                                    dbus_message_iter_get_basic(&vv, &flags);
                                                } else if (k && strcmp(k, "WpaFlags") == 0 && vt == DBUS_TYPE_UINT32) {
                                                    dbus_message_iter_get_basic(&vv, &wpa_flags);
                                                } else if (k && strcmp(k, "RsnFlags") == 0 && vt == DBUS_TYPE_UINT32) {
                                                    dbus_message_iter_get_basic(&vv, &rsn_flags);
                                                }
                                                dbus_message_iter_next(&ient);
                                            }
                                        }
                                        dbus_message_unref(r_all);

                                        uint32_t sec_union = wpa_flags | rsn_flags;
                                        if ((sec_union & 0x200U) != 0) {
                                            ap.secured = true;
                                            ap.security = CK_WIFI_SEC_WPA_EAP;
                                        } else if (sec_union != 0 || (flags & 0x1U) != 0) {
                                            ap.secured = true;
                                            ap.security = CK_WIFI_SEC_WPA_PSK;
                                            ap.rsn_sae = ((rsn_flags & 0x400U) != 0 && (sec_union & 0x100U) == 0);
                                        } else {
                                            ap.secured = false;
                                            ap.security = CK_WIFI_SEC_OPEN;
                                        }

                                        for (int s = 0; s < saved_wifi_count; ++s) {
                                            if (strcmp(saved_wifi[s].ssid, ap.ssid) == 0) {
                                                ap.saved = true;
                                                safe_copy(ap.saved_conn_path, sizeof(ap.saved_conn_path),
                                                          saved_wifi[s].conn_path);
                                                break;
                                            }
                                        }

                                        if (ap.ssid[0]) {
                                            /* Deduplicate BSSIDs sharing SSID + security */
                                            int existing = -1;
                                            for (int e = 0; e < net->ap_count; ++e) {
                                                if (strcmp(net->aps[e].ssid, ap.ssid) == 0 &&
                                                    net->aps[e].security == ap.security) {
                                                    existing = e;
                                                    break;
                                                }
                                            }
                                            if (existing >= 0) {
                                                if (ap.in_use || (!net->aps[existing].in_use &&
                                                                  ap.signal_pct > net->aps[existing].signal_pct)) {
                                                    net->aps[existing] = ap;
                                                }
                                            } else {
                                                net->aps[net->ap_count++] = ap;
                                            }

                                            if (ap.in_use) {
                                                safe_copy(net->ssid, sizeof(net->ssid), ap.ssid);
                                                net->signal_pct = ap.signal_pct;
                                                net->connected = true;
                                            }
                                        }
                                    } else {
                                        dbus_error_free(&e4);
                                    }
                                    dbus_message_iter_next(&ap_arr);
                                }
                            }
                            dbus_message_unref(r_aps);
                        } else {
                            dbus_error_free(&e2);
                        }
                    }
                    dbus_message_iter_next(&arr);
                }
            }
            dbus_message_unref(rep);
        } else {
            dbus_error_free(&err);
        }
    }
    dbus_connection_unref(conn);
}

static void poll_network(CkNetState *net) {
    memset(net, 0, sizeof(*net));

    char net_dir[512];
    snprintf(net_dir, sizeof(net_dir), "%s/net", sysfs_class_root());
    DIR *d = opendir(net_dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.' || strcmp(ent->d_name, "lo") == 0) continue;
            char base[768], wdir[832], oper_p[832], oper[32];
            snprintf(base, sizeof(base), "%s/%s", net_dir, ent->d_name);
            snprintf(wdir, sizeof(wdir), "%s/wireless", base);
            snprintf(oper_p, sizeof(oper_p), "%s/operstate", base);
            struct stat st;
            bool is_wifi = (stat(wdir, &st) == 0) || (strncmp(ent->d_name, "wl", 2) == 0);
            if (is_wifi) {
                net->wifi_present = true;
                net->wifi_enabled = true;
            }
            bool up = false;
            if (read_trimmed_line(oper_p, oper, sizeof(oper))) {
                up = (strcmp(oper, "up") == 0 || strcmp(oper, "unknown") == 0);
            }
            if (up) {
                net->connected = true;
                if (!is_wifi) net->ethernet_up = true;
                if (net->primary_iface[0] == '\0' || is_wifi) {
                    safe_copy(net->primary_iface, sizeof(net->primary_iface), ent->d_name);
                    char rx_p[832], tx_p[832];
                    snprintf(rx_p, sizeof(rx_p), "%s/statistics/rx_bytes", base);
                    snprintf(tx_p, sizeof(tx_p), "%s/statistics/tx_bytes", base);
                    net->rx_bytes = (uint64_t)read_ll_file(rx_p, 0);
                    net->tx_bytes = (uint64_t)read_ll_file(tx_p, 0);
                }
            }
        }
        closedir(d);
    }

    const char *proc_w = getenv("CK_STATUS_PROC_NET_WIRELESS");
    if (!proc_w || !proc_w[0]) proc_w = "/proc/net/wireless";
    FILE *wf = fopen(proc_w, "r");
    if (wf) {
        char line[256];
        int ln_no = 0;
        while (fgets(line, sizeof(line), wf)) {
            ln_no++;
            if (ln_no <= 2) continue;
            char ifn[32];
            int status = 0;
            double link_q = 0.0;
            if (sscanf(line, " %31[^:]: %d %lf", ifn, &status, &link_q) == 3) {
                net->wifi_present = true;
                int pct = (int)((link_q / 70.0) * 100.0 + 0.5);
                if (pct > 100) pct = 100;
                if (pct < 0) pct = 0;
                net->signal_pct = pct;
                if (net->ssid[0] == '\0') {
                    safe_copy(net->ssid, sizeof(net->ssid), ifn);
                }
            }
        }
        fclose(wf);
    }

    poll_nm_wifi(net);

    struct ifaddrs *ifa = NULL;
    if (getifaddrs(&ifa) == 0 && ifa) {
        for (struct ifaddrs *p = ifa; p != NULL; p = p->ifa_next) {
            if (!p->ifa_addr || (p->ifa_flags & IFF_LOOPBACK)) continue;
            if (!(p->ifa_flags & IFF_UP)) continue;
            if (net->primary_iface[0] && strcmp(p->ifa_name, net->primary_iface) != 0 &&
                net->ipv4[0] != '\0') {
                continue;
            }
            if (p->ifa_addr->sa_family == AF_INET && net->ipv4[0] == '\0') {
                struct sockaddr_in *s4 = (struct sockaddr_in *)p->ifa_addr;
                inet_ntop(AF_INET, &s4->sin_addr, net->ipv4, sizeof(net->ipv4));
                if (net->primary_iface[0] == '\0') {
                    safe_copy(net->primary_iface, sizeof(net->primary_iface), p->ifa_name);
                }
                net->connected = true;
            } else if (p->ifa_addr->sa_family == AF_INET6 && net->ipv6[0] == '\0') {
                struct sockaddr_in6 *s6 = (struct sockaddr_in6 *)p->ifa_addr;
                inet_ntop(AF_INET6, &s6->sin6_addr, net->ipv6, sizeof(net->ipv6));
            }
        }
        freeifaddrs(ifa);
    }
}

bool ck_status_net_set_wifi_enabled(CkStatusModel *model, bool enabled) {
    if (!model) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    bool ok = dbus_set_bool_prop(
        conn,
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager",
        "org.freedesktop.NetworkManager",
        "WirelessEnabled",
        enabled
    );
    dbus_connection_unref(conn);
    if (ok) model->net.wifi_enabled = enabled;
    return ok;
}

static void dict_add_str(DBusMessageIter *dict, const char *key, const char *val) {
    DBusMessageIter ent, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "s", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &val);
    dbus_message_iter_close_container(&ent, &var);
    dbus_message_iter_close_container(dict, &ent);
}

static void dict_add_bool(DBusMessageIter *dict, const char *key, bool val) {
    DBusMessageIter ent, var;
    dbus_bool_t b = val ? TRUE : FALSE;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "b", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
    dbus_message_iter_close_container(&ent, &var);
    dbus_message_iter_close_container(dict, &ent);
}

static void dict_add_bytes(DBusMessageIter *dict, const char *key, const unsigned char *bytes, int len) {
    DBusMessageIter ent, var, arr;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "ay", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "y", &arr);
    dbus_message_iter_append_fixed_array(&arr, DBUS_TYPE_BYTE, &bytes, len);
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(&ent, &var);
    dbus_message_iter_close_container(dict, &ent);
}

static void dict_add_str_list1(DBusMessageIter *dict, const char *key, const char *item0) {
    DBusMessageIter ent, var, arr;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
    dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "as", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
    dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &item0);
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(&ent, &var);
    dbus_message_iter_close_container(dict, &ent);
}

/* Sent asynchronously so SecretAgent.GetSecrets callbacks never deadlock */
bool ck_status_net_activate_saved(const char *conn_path, const char *device_path, const char *specific_obj) {
    if (!conn_path || !conn_path[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    const char *dev = (device_path && device_path[0]) ? device_path : "/";
    const char *spec = (specific_obj && specific_obj[0]) ? specific_obj : "/";
    DBusMessage *m = dbus_message_new_method_call(
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager",
        "org.freedesktop.NetworkManager",
        "ActivateConnection"
    );
    if (!m) {
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_append_args(
        m,
        DBUS_TYPE_OBJECT_PATH, &conn_path,
        DBUS_TYPE_OBJECT_PATH, &dev,
        DBUS_TYPE_OBJECT_PATH, &spec,
        DBUS_TYPE_INVALID
    );
    dbus_bool_t ok = dbus_connection_send(conn, m, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(m);
    dbus_connection_unref(conn);
    return ok != FALSE;
}

bool ck_status_net_deactivate_active(const char *active_conn_path) {
    if (!active_conn_path || !active_conn_path[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessage *m = dbus_message_new_method_call(
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager",
        "org.freedesktop.NetworkManager",
        "DeactivateConnection"
    );
    if (!m) {
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &active_conn_path, DBUS_TYPE_INVALID);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m, 800, &err);
    dbus_message_unref(m);
    if (!rep) {
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_unref(rep);
    dbus_connection_unref(conn);
    return true;
}

bool ck_status_net_add_and_activate_wifi(const CkWifiOnboardingReq *req) {
    if (!req || !req->ssid[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }

    DBusMessage *m = dbus_message_new_method_call(
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager",
        "org.freedesktop.NetworkManager",
        "AddAndActivateConnection"
    );
    if (!m) {
        dbus_connection_unref(conn);
        return false;
    }

    DBusMessageIter root, outer, sec_ent, sec_dict;
    dbus_message_iter_init_append(m, &root);
    dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sa{sv}}", &outer);

    /* Section 1: connection */
    const char *s_conn = "connection";
    dbus_message_iter_open_container(&outer, DBUS_TYPE_DICT_ENTRY, NULL, &sec_ent);
    dbus_message_iter_append_basic(&sec_ent, DBUS_TYPE_STRING, &s_conn);
    dbus_message_iter_open_container(&sec_ent, DBUS_TYPE_ARRAY, "{sv}", &sec_dict);
    dict_add_str(&sec_dict, "id", req->ssid);
    dict_add_str(&sec_dict, "type", "802-11-wireless");
    dbus_message_iter_close_container(&sec_ent, &sec_dict);
    dbus_message_iter_close_container(&outer, &sec_ent);

    /* Section 2: 802-11-wireless */
    const char *s_wifi = "802-11-wireless";
    dbus_message_iter_open_container(&outer, DBUS_TYPE_DICT_ENTRY, NULL, &sec_ent);
    dbus_message_iter_append_basic(&sec_ent, DBUS_TYPE_STRING, &s_wifi);
    dbus_message_iter_open_container(&sec_ent, DBUS_TYPE_ARRAY, "{sv}", &sec_dict);
    dict_add_bytes(&sec_dict, "ssid", (const unsigned char *)req->ssid, (int)strlen(req->ssid));
    dict_add_str(&sec_dict, "mode", "infrastructure");
    if (req->hidden) {
        dict_add_bool(&sec_dict, "hidden", true);
    }
    dbus_message_iter_close_container(&sec_ent, &sec_dict);
    dbus_message_iter_close_container(&outer, &sec_ent);

    /* Section 3: 802-11-wireless-security & 802-1x */
    if (req->security == CK_WIFI_SEC_WPA_PSK) {
        const char *s_wsec = "802-11-wireless-security";
        dbus_message_iter_open_container(&outer, DBUS_TYPE_DICT_ENTRY, NULL, &sec_ent);
        dbus_message_iter_append_basic(&sec_ent, DBUS_TYPE_STRING, &s_wsec);
        dbus_message_iter_open_container(&sec_ent, DBUS_TYPE_ARRAY, "{sv}", &sec_dict);
        dict_add_str(&sec_dict, "key-mgmt", req->rsn_sae ? "sae" : "wpa-psk");
        dict_add_str(&sec_dict, "psk", req->psk);
        dbus_message_iter_close_container(&sec_ent, &sec_dict);
        dbus_message_iter_close_container(&outer, &sec_ent);
    } else if (req->security == CK_WIFI_SEC_WPA_EAP) {
        const char *s_wsec = "802-11-wireless-security";
        dbus_message_iter_open_container(&outer, DBUS_TYPE_DICT_ENTRY, NULL, &sec_ent);
        dbus_message_iter_append_basic(&sec_ent, DBUS_TYPE_STRING, &s_wsec);
        dbus_message_iter_open_container(&sec_ent, DBUS_TYPE_ARRAY, "{sv}", &sec_dict);
        dict_add_str(&sec_dict, "key-mgmt", "wpa-eap");
        dbus_message_iter_close_container(&sec_ent, &sec_dict);
        dbus_message_iter_close_container(&outer, &sec_ent);

        const char *s_1x = "802-1x";
        const char *eap = req->eap_method[0] ? req->eap_method : "peap";
        const char *p2 = req->phase2_auth[0] ? req->phase2_auth : "mschapv2";
        dbus_message_iter_open_container(&outer, DBUS_TYPE_DICT_ENTRY, NULL, &sec_ent);
        dbus_message_iter_append_basic(&sec_ent, DBUS_TYPE_STRING, &s_1x);
        dbus_message_iter_open_container(&sec_ent, DBUS_TYPE_ARRAY, "{sv}", &sec_dict);
        dict_add_str_list1(&sec_dict, "eap", eap);
        dict_add_str(&sec_dict, "phase2-auth", p2);
        dict_add_str(&sec_dict, "identity", req->identity);
        if (req->anon_identity[0]) {
            dict_add_str(&sec_dict, "anonymous-identity", req->anon_identity);
        }
        dict_add_str(&sec_dict, "password", req->password);
        if (req->system_ca_certs) {
            dict_add_bool(&sec_dict, "system-ca-certs", true);
        } else if (req->ca_cert_path[0]) {
            char uri[320];
            if (strncmp(req->ca_cert_path, "file://", 7) == 0) {
                snprintf(uri, sizeof(uri), "%s", req->ca_cert_path);
            } else {
                snprintf(uri, sizeof(uri), "file://%s", req->ca_cert_path);
            }
            dict_add_bytes(&sec_dict, "ca-cert", (const unsigned char *)uri, (int)strlen(uri) + 1);
        }
        dbus_message_iter_close_container(&sec_ent, &sec_dict);
        dbus_message_iter_close_container(&outer, &sec_ent);
    }

    dbus_message_iter_close_container(&root, &outer);

    const char *dev = req->device_path[0] ? req->device_path : "/";
    const char *spec = (!req->hidden && req->ap_path[0]) ? req->ap_path : "/";
    dbus_message_iter_append_basic(&root, DBUS_TYPE_OBJECT_PATH, &dev);
    dbus_message_iter_append_basic(&root, DBUS_TYPE_OBJECT_PATH, &spec);

    dbus_bool_t ok = dbus_connection_send(conn, m, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(m);
    dbus_connection_unref(conn);
    return ok != FALSE;
}

/* -------------------------------------------------------------------------
 * 3. Bluetooth (BlueZ org.bluez ObjectManager + /sys/class/bluetooth fallback)
 * ------------------------------------------------------------------------- */
static void poll_bluetooth(CkBtState *bt) {
    memset(bt, 0, sizeof(*bt));

    char bt_dir[512];
    snprintf(bt_dir, sizeof(bt_dir), "%s/bluetooth", sysfs_class_root());
    DIR *d = opendir(bt_dir);
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') continue;
            bt->adapter_present = true;
            safe_copy(bt->adapter_name, sizeof(bt->adapter_name), ent->d_name);
            break;
        }
        closedir(d);
    }

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return;
    }
    DBusMessage *msg = dbus_message_new_method_call(
        "org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects"
    );
    if (!msg) {
        dbus_connection_unref(conn);
        return;
    }
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, msg, 350, &err);
    dbus_message_unref(msg);
    if (!rep) {
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return;
    }

    bt->bluez_available = true;
    DBusMessageIter root, obj_arr;
    if (dbus_message_iter_init(rep, &root) && dbus_message_iter_get_arg_type(&root) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&root, &obj_arr);
        while (dbus_message_iter_get_arg_type(&obj_arr) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter o_kv, if_arr;
            const char *obj_path = NULL;
            dbus_message_iter_recurse(&obj_arr, &o_kv);
            dbus_message_iter_get_basic(&o_kv, &obj_path);
            dbus_message_iter_next(&o_kv);
            dbus_message_iter_recurse(&o_kv, &if_arr);

            while (dbus_message_iter_get_arg_type(&if_arr) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter i_kv, prop_arr;
                const char *if_name = NULL;
                dbus_message_iter_recurse(&if_arr, &i_kv);
                dbus_message_iter_get_basic(&i_kv, &if_name);
                dbus_message_iter_next(&i_kv);
                dbus_message_iter_recurse(&i_kv, &prop_arr);

                if (if_name && strcmp(if_name, "org.bluez.Adapter1") == 0) {
                    bt->adapter_present = true;
                    safe_copy(bt->adapter_path, sizeof(bt->adapter_path), obj_path);
                    while (dbus_message_iter_get_arg_type(&prop_arr) == DBUS_TYPE_DICT_ENTRY) {
                        DBusMessageIter p_kv, pv;
                        const char *pk = NULL;
                        dbus_message_iter_recurse(&prop_arr, &p_kv);
                        dbus_message_iter_get_basic(&p_kv, &pk);
                        dbus_message_iter_next(&p_kv);
                        dbus_message_iter_recurse(&p_kv, &pv);
                        int vt = dbus_message_iter_get_arg_type(&pv);
                        if (pk && strcmp(pk, "Powered") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&pv, &b);
                            bt->powered = (b != FALSE);
                        } else if (pk && strcmp(pk, "Discovering") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&pv, &b);
                            bt->discovering = (b != FALSE);
                        } else if (pk && strcmp(pk, "Alias") == 0 && vt == DBUS_TYPE_STRING) {
                            const char *s = NULL;
                            dbus_message_iter_get_basic(&pv, &s);
                            safe_copy(bt->adapter_name, sizeof(bt->adapter_name), s);
                        }
                        dbus_message_iter_next(&prop_arr);
                    }
                } else if (if_name && strcmp(if_name, "org.bluez.Device1") == 0 &&
                           bt->device_count < CK_STATUS_MAX_BT_DEVICES) {
                    CkBtDevice dev = {0};
                    safe_copy(dev.dbus_path, sizeof(dev.dbus_path), obj_path);
                    while (dbus_message_iter_get_arg_type(&prop_arr) == DBUS_TYPE_DICT_ENTRY) {
                        DBusMessageIter p_kv, pv;
                        const char *pk = NULL;
                        dbus_message_iter_recurse(&prop_arr, &p_kv);
                        dbus_message_iter_get_basic(&p_kv, &pk);
                        dbus_message_iter_next(&p_kv);
                        dbus_message_iter_recurse(&p_kv, &pv);
                        int vt = dbus_message_iter_get_arg_type(&pv);
                        if (pk && (strcmp(pk, "Alias") == 0 || (strcmp(pk, "Name") == 0 && dev.name[0] == '\0')) &&
                            vt == DBUS_TYPE_STRING) {
                            const char *s = NULL;
                            dbus_message_iter_get_basic(&pv, &s);
                            safe_copy(dev.name, sizeof(dev.name), s);
                        } else if (pk && strcmp(pk, "Address") == 0 && vt == DBUS_TYPE_STRING) {
                            const char *s = NULL;
                            dbus_message_iter_get_basic(&pv, &s);
                            safe_copy(dev.address, sizeof(dev.address), s);
                        } else if (pk && strcmp(pk, "Icon") == 0 && vt == DBUS_TYPE_STRING) {
                            const char *s = NULL;
                            dbus_message_iter_get_basic(&pv, &s);
                            safe_copy(dev.icon, sizeof(dev.icon), s);
                        } else if (pk && strcmp(pk, "Connected") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&pv, &b);
                            dev.connected = (b != FALSE);
                        } else if (pk && strcmp(pk, "Paired") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&pv, &b);
                            dev.paired = (b != FALSE);
                        } else if (pk && strcmp(pk, "Trusted") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&pv, &b);
                            dev.trusted = (b != FALSE);
                        } else if (pk && strcmp(pk, "RSSI") == 0 && vt == DBUS_TYPE_INT16) {
                            dbus_int16_t rssi = 0;
                            dbus_message_iter_get_basic(&pv, &rssi);
                            dev.rssi = rssi;
                        }
                        dbus_message_iter_next(&prop_arr);
                    }
                    if (dev.name[0] == '\0') safe_copy(dev.name, sizeof(dev.name), dev.address);
                    if (dev.name[0] != '\0') bt->devices[bt->device_count++] = dev;
                }
                dbus_message_iter_next(&if_arr);
            }
            dbus_message_iter_next(&obj_arr);
        }
    }
    dbus_message_unref(rep);
    dbus_connection_unref(conn);
}

bool ck_status_bt_set_powered(CkStatusModel *model, bool powered) {
    if (!model || !model->bt.adapter_path[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    bool ok = dbus_set_bool_prop(conn, "org.bluez", model->bt.adapter_path, "org.bluez.Adapter1", "Powered", powered);
    dbus_connection_unref(conn);
    if (ok) model->bt.powered = powered;
    return ok;
}

bool ck_status_bt_set_discovery(CkStatusModel *model, bool discovering) {
    if (!model || !model->bt.adapter_path[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessage *m = dbus_message_new_method_call(
        "org.bluez",
        model->bt.adapter_path,
        "org.bluez.Adapter1",
        discovering ? "StartDiscovery" : "StopDiscovery"
    );
    if (!m) {
        dbus_connection_unref(conn);
        return false;
    }
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m, 800, &err);
    dbus_message_unref(m);
    if (!rep) {
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_unref(rep);
    dbus_connection_unref(conn);
    model->bt.discovering = discovering;
    return true;
}

bool ck_status_bt_set_device_connected(const char *device_dbus_path, bool connect) {
    if (!device_dbus_path || !device_dbus_path[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessage *m = dbus_message_new_method_call(
        "org.bluez", device_dbus_path, "org.bluez.Device1", connect ? "Connect" : "Disconnect"
    );
    if (!m) {
        dbus_connection_unref(conn);
        return false;
    }
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m, 2000, &err);
    dbus_message_unref(m);
    if (!rep) {
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_unref(rep);
    dbus_connection_unref(conn);
    return true;
}

bool ck_status_bt_set_device_trusted(const char *device_dbus_path, bool trusted) {
    if (!device_dbus_path || !device_dbus_path[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    bool ok = dbus_set_bool_prop(conn, "org.bluez", device_dbus_path, "org.bluez.Device1", "Trusted", trusted);
    dbus_connection_unref(conn);
    return ok;
}

/* Sent asynchronously so BlueZ Agent1 RequestConfirmation/RequestPinCode never deadlocks */
bool ck_status_bt_pair_device(const char *device_dbus_path) {
    if (!device_dbus_path || !device_dbus_path[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessage *m = dbus_message_new_method_call(
        "org.bluez", device_dbus_path, "org.bluez.Device1", "Pair"
    );
    if (!m) {
        dbus_connection_unref(conn);
        return false;
    }
    dbus_bool_t ok = dbus_connection_send(conn, m, NULL);
    dbus_connection_flush(conn);
    dbus_message_unref(m);
    dbus_connection_unref(conn);
    return ok != FALSE;
}

bool ck_status_bt_remove_device(const char *adapter_path, const char *device_dbus_path) {
    if (!adapter_path || !adapter_path[0] || !device_dbus_path || !device_dbus_path[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(hw_dbus_type(), &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessage *m = dbus_message_new_method_call(
        "org.bluez", adapter_path, "org.bluez.Adapter1", "RemoveDevice"
    );
    if (!m) {
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_append_args(m, DBUS_TYPE_OBJECT_PATH, &device_dbus_path, DBUS_TYPE_INVALID);
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m, 1000, &err);
    dbus_message_unref(m);
    if (!rep) {
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_unref(rep);
    dbus_connection_unref(conn);
    return true;
}

/* -------------------------------------------------------------------------
 * 4. MPRIS Media Transport & Quick PipeWire/PulseAudio Summary
 * ------------------------------------------------------------------------- */
static void poll_mpris(CkMprisState *mp) {
    memset(mp, 0, sizeof(*mp));
    if (!getenv("DBUS_SESSION_BUS_ADDRESS")) return;

    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!conn) {
        dbus_error_free(&err);
        return;
    }

    DBusMessage *ml = dbus_message_new_method_call(
        "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames"
    );
    if (!ml) {
        dbus_connection_unref(conn);
        return;
    }
    DBusMessage *rl = dbus_connection_send_with_reply_and_block(conn, ml, 250, &err);
    dbus_message_unref(ml);
    if (!rl) {
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return;
    }

    char found_bus[128] = {0};
    DBusMessageIter it, narr;
    if (dbus_message_iter_init(rl, &it) && dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
        dbus_message_iter_recurse(&it, &narr);
        while (dbus_message_iter_get_arg_type(&narr) == DBUS_TYPE_STRING) {
            const char *nm = NULL;
            dbus_message_iter_get_basic(&narr, &nm);
            if (nm && strncmp(nm, "org.mpris.MediaPlayer2.", 23) == 0) {
                safe_copy(found_bus, sizeof(found_bus), nm);
                break;
            }
            dbus_message_iter_next(&narr);
        }
    }
    dbus_message_unref(rl);

    if (!found_bus[0]) {
        dbus_connection_unref(conn);
        return;
    }

    mp->available = true;
    safe_copy(mp->bus_name, sizeof(mp->bus_name), found_bus);
    safe_copy(mp->identity, sizeof(mp->identity), found_bus + 23);
    safe_copy(mp->playback_status, sizeof(mp->playback_status), "Stopped");

    /* Read Identity */
    DBusMessage *mi = dbus_message_new_method_call(
        found_bus, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get"
    );
    if (mi) {
        const char *m_if = "org.mpris.MediaPlayer2";
        const char *id_p = "Identity";
        dbus_message_append_args(mi, DBUS_TYPE_STRING, &m_if, DBUS_TYPE_STRING, &id_p, DBUS_TYPE_INVALID);
        DBusError e2;
        dbus_error_init(&e2);
        DBusMessage *ri = dbus_connection_send_with_reply_and_block(conn, mi, 200, &e2);
        dbus_message_unref(mi);
        if (ri) {
            DBusMessageIter ii, iv;
            if (dbus_message_iter_init(ri, &ii) && dbus_message_iter_get_arg_type(&ii) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&ii, &iv);
                if (dbus_message_iter_get_arg_type(&iv) == DBUS_TYPE_STRING) {
                    const char *s = NULL;
                    dbus_message_iter_get_basic(&iv, &s);
                    if (s && s[0]) safe_copy(mp->identity, sizeof(mp->identity), s);
                }
            }
            dbus_message_unref(ri);
        } else {
            dbus_error_free(&e2);
        }
    }

    /* Read Player properties */
    DBusMessage *mp_all = dbus_message_new_method_call(
        found_bus, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "GetAll"
    );
    if (mp_all) {
        const char *pl_if = "org.mpris.MediaPlayer2.Player";
        dbus_message_append_args(mp_all, DBUS_TYPE_STRING, &pl_if, DBUS_TYPE_INVALID);
        DBusError e3;
        dbus_error_init(&e3);
        DBusMessage *rp = dbus_connection_send_with_reply_and_block(conn, mp_all, 250, &e3);
        dbus_message_unref(mp_all);
        if (rp) {
            DBusMessageIter pi, pdict;
            if (dbus_message_iter_init(rp, &pi) && dbus_message_iter_get_arg_type(&pi) == DBUS_TYPE_ARRAY) {
                dbus_message_iter_recurse(&pi, &pdict);
                while (dbus_message_iter_get_arg_type(&pdict) == DBUS_TYPE_DICT_ENTRY) {
                    DBusMessageIter kv, vv;
                    const char *k = NULL;
                    dbus_message_iter_recurse(&pdict, &kv);
                    dbus_message_iter_get_basic(&kv, &k);
                    dbus_message_iter_next(&kv);
                    if (dbus_message_iter_get_arg_type(&kv) == DBUS_TYPE_VARIANT) {
                        dbus_message_iter_recurse(&kv, &vv);
                        int vt = dbus_message_iter_get_arg_type(&vv);
                        if (k && strcmp(k, "PlaybackStatus") == 0 && vt == DBUS_TYPE_STRING) {
                            const char *s = NULL;
                            dbus_message_iter_get_basic(&vv, &s);
                            safe_copy(mp->playback_status, sizeof(mp->playback_status), s);
                        } else if (k && strcmp(k, "CanPlay") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&vv, &b);
                            mp->can_play = (b != FALSE);
                        } else if (k && strcmp(k, "CanPause") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&vv, &b);
                            mp->can_pause = (b != FALSE);
                        } else if (k && strcmp(k, "CanGoNext") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&vv, &b);
                            mp->can_next = (b != FALSE);
                        } else if (k && strcmp(k, "CanGoPrevious") == 0 && vt == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t b = FALSE;
                            dbus_message_iter_get_basic(&vv, &b);
                            mp->can_prev = (b != FALSE);
                        } else if (k && strcmp(k, "Metadata") == 0 && vt == DBUS_TYPE_ARRAY) {
                            DBusMessageIter mdict;
                            dbus_message_iter_recurse(&vv, &mdict);
                            while (dbus_message_iter_get_arg_type(&mdict) == DBUS_TYPE_DICT_ENTRY) {
                                DBusMessageIter mkv, mvv;
                                const char *mk = NULL;
                                dbus_message_iter_recurse(&mdict, &mkv);
                                dbus_message_iter_get_basic(&mkv, &mk);
                                dbus_message_iter_next(&mkv);
                                if (dbus_message_iter_get_arg_type(&mkv) == DBUS_TYPE_VARIANT) {
                                    dbus_message_iter_recurse(&mkv, &mvv);
                                    int mvt = dbus_message_iter_get_arg_type(&mvv);
                                    if (mk && strcmp(mk, "xesam:title") == 0 && mvt == DBUS_TYPE_STRING) {
                                        const char *s = NULL;
                                        dbus_message_iter_get_basic(&mvv, &s);
                                        safe_copy(mp->title, sizeof(mp->title), s);
                                    } else if (mk && strcmp(mk, "xesam:artist") == 0) {
                                        if (mvt == DBUS_TYPE_STRING) {
                                            const char *s = NULL;
                                            dbus_message_iter_get_basic(&mvv, &s);
                                            safe_copy(mp->artist, sizeof(mp->artist), s);
                                        } else if (mvt == DBUS_TYPE_ARRAY) {
                                            DBusMessageIter aarr;
                                            dbus_message_iter_recurse(&mvv, &aarr);
                                            if (dbus_message_iter_get_arg_type(&aarr) == DBUS_TYPE_STRING) {
                                                const char *s = NULL;
                                                dbus_message_iter_get_basic(&aarr, &s);
                                                safe_copy(mp->artist, sizeof(mp->artist), s);
                                            }
                                        }
                                    }
                                }
                                dbus_message_iter_next(&mdict);
                            }
                        }
                    }
                    dbus_message_iter_next(&pdict);
                }
            }
            dbus_message_unref(rp);
        } else {
            dbus_error_free(&e3);
        }
    }

    dbus_connection_unref(conn);
}

bool ck_status_mpris_action(const CkMprisState *mpris, const char *method) {
    if (!mpris || !mpris->available || !mpris->bus_name[0] || !method || !method[0]) return false;
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!conn) {
        dbus_error_free(&err);
        return false;
    }
    DBusMessage *m = dbus_message_new_method_call(
        mpris->bus_name, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", method
    );
    if (!m) {
        dbus_connection_unref(conn);
        return false;
    }
    DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m, 400, &err);
    dbus_message_unref(m);
    if (!rep) {
        dbus_error_free(&err);
        dbus_connection_unref(conn);
        return false;
    }
    dbus_message_unref(rep);
    dbus_connection_unref(conn);
    return true;
}

/* Single-threaded fork-safe PulseAudio/PipeWire quick query */
typedef struct {
    CkAudioQuickState *out;
    char def_sink[128];
    char def_source[128];
    int  pending;
} QuickPaCtx;

static void qpa_sink_cb(pa_context *c, const pa_sink_info *i, int eol, void *ud) {
    (void)c;
    QuickPaCtx *q = (QuickPaCtx *)ud;
    if (eol != 0) {
        if (q->pending > 0) q->pending--;
        return;
    }
    if (i && q->out) {
        q->out->available = true;
        safe_copy(q->out->sink_desc, sizeof(q->out->sink_desc),
                  (i->description && i->description[0]) ? i->description : i->name);
        pa_volume_t avg = pa_cvolume_avg(&i->volume);
        q->out->sink_vol_pct = (int)(((long)avg * 100L + (long)(PA_VOLUME_NORM / 2)) / (long)PA_VOLUME_NORM);
        q->out->sink_muted = (i->mute != 0);
    }
}

static void qpa_source_cb(pa_context *c, const pa_source_info *i, int eol, void *ud) {
    (void)c;
    QuickPaCtx *q = (QuickPaCtx *)ud;
    if (eol != 0) {
        if (q->pending > 0) q->pending--;
        return;
    }
    if (i && q->out && i->monitor_of_sink == PA_INVALID_INDEX) {
        safe_copy(q->out->source_desc, sizeof(q->out->source_desc),
                  (i->description && i->description[0]) ? i->description : i->name);
        pa_volume_t avg = pa_cvolume_avg(&i->volume);
        q->out->source_vol_pct = (int)(((long)avg * 100L + (long)(PA_VOLUME_NORM / 2)) / (long)PA_VOLUME_NORM);
        q->out->source_muted = (i->mute != 0);
    }
}

static void qpa_server_cb(pa_context *c, const pa_server_info *i, void *ud) {
    QuickPaCtx *q = (QuickPaCtx *)ud;
    if (!i || !c) {
        q->pending = 0;
        return;
    }
    safe_copy(q->def_sink, sizeof(q->def_sink), i->default_sink_name);
    safe_copy(q->def_source, sizeof(q->def_source), i->default_source_name);
    q->pending = 0;
    if (q->def_sink[0]) {
        pa_operation *op = pa_context_get_sink_info_by_name(c, q->def_sink, qpa_sink_cb, q);
        if (op) { q->pending++; pa_operation_unref(op); }
    }
    if (q->def_source[0]) {
        pa_operation *op = pa_context_get_source_info_by_name(c, q->def_source, qpa_source_cb, q);
        if (op) { q->pending++; pa_operation_unref(op); }
    }
}

static void poll_quick_audio(CkAudioQuickState *au) {
    memset(au, 0, sizeof(*au));
    const char *no_au = getenv("CK_STATUS_NO_AUDIO");
    if (no_au && strcmp(no_au, "1") == 0) return;

    const char *psrv = getenv("PULSE_SERVER");
    if (!psrv || !psrv[0]) {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        if (!rt || !rt[0]) return;
        char sock[512];
        snprintf(sock, sizeof(sock), "%s/pulse/native", rt);
        struct stat st;
        if (stat(sock, &st) != 0) return;
    }

    pa_mainloop *ml = pa_mainloop_new();
    if (!ml) return;
    pa_context *ctx = pa_context_new(pa_mainloop_get_api(ml), "ck-status-audio");
    if (!ctx) {
        pa_mainloop_free(ml);
        return;
    }
    if (pa_context_connect(ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0) {
        pa_context_unref(ctx);
        pa_mainloop_free(ml);
        return;
    }

    QuickPaCtx q = {.out = au, .pending = -1};
    bool requested = false;
    for (int step = 0; step < 30; ++step) {
        int retval = 0;
        if (pa_mainloop_iterate(ml, 0, &retval) < 0) break;
        pa_context_state_t st = pa_context_get_state(ctx);
        if (st == PA_CONTEXT_FAILED || st == PA_CONTEXT_TERMINATED) break;
        if (st == PA_CONTEXT_READY && !requested) {
            requested = true;
            q.pending = 1;
            pa_operation *op = pa_context_get_server_info(ctx, qpa_server_cb, &q);
            if (op) pa_operation_unref(op);
            else q.pending = 0;
        }
        if (requested && q.pending == 0) break;
        usleep(4000);
    }

    pa_context_disconnect(ctx);
    pa_context_unref(ctx);
    pa_mainloop_free(ml);
}

/* -------------------------------------------------------------------------
 * 5. System Load & Software Updates
 * ------------------------------------------------------------------------- */
static void poll_system_load(CkSystemLoadState *load) {
    if (!load) return;
    static unsigned long long prev_total = 0;
    static unsigned long long prev_idle = 0;

    long nprocs = sysconf(_SC_NPROCESSORS_ONLN);
    load->cpu_cores = (nprocs > 0) ? (int)nprocs : 1;

    double avg[3] = {0.0, 0.0, 0.0};
    if (getloadavg(avg, 3) > 0) {
        load->load_1m = avg[0];
        load->load_5m = avg[1];
        load->load_15m = avg[2];
    }

    FILE *fp = fopen("/proc/stat", "r");
    if (fp) {
        char line[256];
        if (fgets(line, sizeof(line), fp) && strncmp(line, "cpu ", 4) == 0) {
            unsigned long long user = 0, nice = 0, sys = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
            if (sscanf(line + 4, "%llu %llu %llu %llu %llu %llu %llu %llu",
                       &user, &nice, &sys, &idle, &iowait, &irq, &softirq, &steal) >= 4) {
                unsigned long long cur_idle = idle + iowait;
                unsigned long long cur_total = user + nice + sys + cur_idle + irq + softirq + steal;
                if (prev_total > 0 && cur_total > prev_total) {
                    unsigned long long d_tot = cur_total - prev_total;
                    unsigned long long d_idle = (cur_idle >= prev_idle) ? (cur_idle - prev_idle) : 0;
                    int pct = (int)(((d_tot - d_idle) * 100ULL + d_tot / 2ULL) / d_tot);
                    if (pct < 0) pct = 0;
                    if (pct > 100) pct = 100;
                    load->cpu_usage_pct = pct;
                } else if (load->cpu_cores > 0) {
                    int est = (int)((load->load_1m * 100.0) / (double)load->cpu_cores + 0.5);
                    if (est < 0) est = 0;
                    if (est > 100) est = 100;
                    load->cpu_usage_pct = est;
                }
                prev_total = cur_total;
                prev_idle = cur_idle;
            }
        }
        fclose(fp);
    }
}

static bool hw_prog_in_path(const char *prog) {
    if (!prog || !prog[0]) return false;
    const char *p = getenv("PATH");
    if (!p || !p[0]) p = "/usr/dt/bin:/usr/local/bin:/usr/bin:/bin";
    while (*p) {
        const char *col = strchr(p, ':');
        size_t len = col ? (size_t)(col - p) : strlen(p);
        if (len > 0 && len < 512) {
            char cand[640];
            memcpy(cand, p, len);
            cand[len] = '/';
            safe_copy(cand + len + 1, sizeof(cand) - len - 1, prog);
            if (access(cand, X_OK) == 0) return true;
        }
        if (!col) break;
        p = col + 1;
    }
    return false;
}

static void poll_updates(CkUpdateState *upd) {
    memset(upd, 0, sizeof(*upd));

    const char *stores[][2] = {
        {"update-manager", "Software Updater"},
        {"snap-store",     "Ubuntu App Center"},
        {"gnome-software", "Software Center"},
        {"synaptic",       "Synaptic Package Manager"},
    };
    for (size_t i = 0; i < sizeof(stores) / sizeof(stores[0]); ++i) {
        if (hw_prog_in_path(stores[i][0])) {
            safe_copy(upd->store_cmd, sizeof(upd->store_cmd), stores[i][0]);
            safe_copy(upd->store_label, sizeof(upd->store_label), stores[i][1]);
            break;
        }
    }

    const char *stamp = getenv("CK_STATUS_UPDATES_FILE");
    if (!stamp || !stamp[0]) {
        stamp = "/var/lib/update-notifier/updates-available";
    }
    FILE *fp = fopen(stamp, "r");
    if (fp) {
        upd->available = true;
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            int n = 0;
            if (sscanf(line, "%d update", &n) == 1 || sscanf(line, "%d package", &n) == 1) {
                if (strstr(line, "security")) {
                    upd->security_updates = n;
                } else if (upd->total_updates == 0) {
                    upd->total_updates = n;
                }
            } else if (strstr(line, "security update") && sscanf(line, "%d", &n) == 1) {
                upd->security_updates = n;
            }
        }
        fclose(fp);
    }

    if (upd->security_updates > 0) {
        snprintf(upd->summary, sizeof(upd->summary),
                 "%d pending (%d security update%s)",
                 upd->total_updates >= upd->security_updates ? upd->total_updates : upd->security_updates,
                 upd->security_updates,
                 upd->security_updates == 1 ? "" : "s");
    } else if (upd->total_updates > 0) {
        snprintf(upd->summary, sizeof(upd->summary),
                 "%d package update%s available",
                 upd->total_updates, upd->total_updates == 1 ? "" : "s");
    } else {
        safe_copy(upd->summary, sizeof(upd->summary), "Up to date (0 pending security updates)");
    }
}

void ck_status_hw_poll(CkStatusModel *model) {
    if (!model) return;
    ck_status_power_load_policy(&model->power_policy);
    poll_battery(&model->battery, &model->power_policy);
    poll_power_profiles_dbus(&model->battery);
    ck_status_power_poll_upower_lid(&model->upower_lid_present, &model->upower_lid_closed);
    poll_system_load(&model->load);
    poll_updates(&model->updates);
    poll_network(&model->net);
    poll_bluetooth(&model->bt);
    poll_mpris(&model->mpris);
    poll_quick_audio(&model->audio);
}

/* -------------------------------------------------------------------------
 * 6. Notification Model & CDE Central Switch MONITOR_TYPE=file Sync
 * ------------------------------------------------------------------------- */
void ck_status_sync_unread_file(const CkStatusModel *model) {
    const char *home = getenv("HOME");
    if (!home || !home[0] || !model) return;
    char dt_dir[1024], unread_path[1088];
    snprintf(dt_dir, sizeof(dt_dir), "%s/.dt", home);
    mkdir(dt_dir, 0755);
    snprintf(unread_path, sizeof(unread_path), "%s/notifications.unread", dt_dir);

    if (model->unread_count > 0) {
        FILE *fp = fopen(unread_path, "w");
        if (fp) {
            fprintf(fp, "%d\n", model->unread_count);
            fclose(fp);
        }
    } else {
        unlink(unread_path);
    }
}

uint32_t ck_status_model_add_notification(
    CkStatusModel *model,
    uint32_t replaces_id,
    const char *app_name,
    const char *summary,
    const char *body,
    uint8_t urgency,
    int32_t expire_ms
) {
    if (!model) return 0;
    if (model->next_notif_id == 0) model->next_notif_id = 1;

    uint32_t id = (replaces_id > 0) ? replaces_id : model->next_notif_id++;
    int slot = -1;
    if (replaces_id > 0) {
        for (int i = 0; i < model->notif_count; ++i) {
            if (model->notifs[i].id == replaces_id) {
                slot = i;
                break;
            }
        }
    }
    if (slot < 0) {
        if (model->notif_count < CK_STATUS_MAX_NOTIFICATIONS) {
            memmove(&model->notifs[1], &model->notifs[0], (size_t)model->notif_count * sizeof(CkNotification));
            model->notif_count++;
            slot = 0;
        } else {
            if (model->notifs[CK_STATUS_MAX_NOTIFICATIONS - 1].unread && model->unread_count > 0) {
                model->unread_count--;
            }
            memmove(&model->notifs[1], &model->notifs[0], (CK_STATUS_MAX_NOTIFICATIONS - 1) * sizeof(CkNotification));
            slot = 0;
        }
    } else if (model->notifs[slot].unread && model->unread_count > 0) {
        model->unread_count--;
    }

    CkNotification *n = &model->notifs[slot];
    memset(n, 0, sizeof(*n));
    n->id = id;
    safe_copy(n->app_name, sizeof(n->app_name), (app_name && app_name[0]) ? app_name : "Desktop");
    safe_copy(n->summary, sizeof(n->summary), (summary && summary[0]) ? summary : "(Notification)");
    safe_copy(n->body, sizeof(n->body), body ? body : "");
    n->urgency = urgency > 2 ? 1 : urgency;
    n->expire_ms = expire_ms;
    n->unread = true;

    time_t now = time(NULL);
    struct tm lt;
    if (localtime_r(&now, &lt)) {
        strftime(n->time_str, sizeof(n->time_str), "%H:%M:%S", &lt);
    } else {
        safe_copy(n->time_str, sizeof(n->time_str), "--:--:--");
    }

    model->unread_count++;
    ck_status_sync_unread_file(model);
    return id;
}

CkNotification *ck_status_model_find_notification(CkStatusModel *model, uint32_t id) {
    if (!model || id == 0) return NULL;
    for (int i = 0; i < model->notif_count; ++i) {
        if (model->notifs[i].id == id) {
            return &model->notifs[i];
        }
    }
    return NULL;
}

bool ck_status_model_remove_notification(CkStatusModel *model, uint32_t id) {
    if (!model || id == 0) return false;
    for (int i = 0; i < model->notif_count; ++i) {
        if (model->notifs[i].id == id) {
            if (model->notifs[i].unread && model->unread_count > 0) {
                model->unread_count--;
            }
            if (i + 1 < model->notif_count) {
                memmove(&model->notifs[i], &model->notifs[i + 1],
                        (size_t)(model->notif_count - i - 1) * sizeof(CkNotification));
            }
            model->notif_count--;
            ck_status_sync_unread_file(model);
            return true;
        }
    }
    return false;
}

void ck_status_model_mark_all_read(CkStatusModel *model) {
    if (!model) return;
    for (int i = 0; i < model->notif_count; ++i) {
        model->notifs[i].unread = false;
    }
    model->unread_count = 0;
    ck_status_sync_unread_file(model);
}

void ck_status_model_clear_notifications(CkStatusModel *model) {
    if (!model) return;
    model->notif_count = 0;
    model->unread_count = 0;
    ck_status_sync_unread_file(model);
}
