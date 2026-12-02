/*
 * ck-status-dbus.c - FreeDesktop org.freedesktop.Notifications daemon,
 *                    org.kde/freedesktop.StatusNotifierWatcher + Host,
 *                    org.freedesktop.NetworkManager.SecretAgent,
 *                    org.bluez.Agent1 pairing agent, and
 *                    org.ckcore.Status single-instance IPC.
 */

#define _GNU_SOURCE
#include "ck-status.h"

#include <arpa/inet.h>
#include <dbus/dbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static DBusConnection *g_bus = NULL;
static DBusConnection *g_sys_bus = NULL;
static CkStatusModel *g_model = NULL;
static CkStatusToastFn g_on_toast = NULL;
static CkStatusChangedFn g_on_changed = NULL;
static CkStatusSecretPromptFn g_on_secret_prompt = NULL;
static CkStatusSecretCancelFn g_on_secret_cancel = NULL;
static CkStatusBtAgentPromptFn g_on_bt_prompt = NULL;
static CkStatusBtAgentCancelFn g_on_bt_cancel = NULL;
static void *g_userdata = NULL;
static void (*g_raise_cb)(const char *tab, void *userdata) = NULL;

/* Pending async SecretAgent & BlueZ Agent1 method calls */
static DBusConnection *g_pending_secret_conn = NULL;
static DBusMessage    *g_pending_secret_msg = NULL;
static CkSecretRequest g_pending_secret_req = {0};

static DBusConnection  *g_pending_bt_conn = NULL;
static DBusMessage     *g_pending_bt_msg = NULL;
static CkBtAgentRequest g_pending_bt_req = {0};

void ck_status_set_raise_callback(void (*cb)(const char *tab, void *userdata)) {
    g_raise_cb = cb;
}

void ck_status_dbus_set_agent_callbacks(
    CkStatusSecretPromptFn on_secret_prompt,
    CkStatusSecretCancelFn on_secret_cancel,
    CkStatusBtAgentPromptFn on_bt_prompt,
    CkStatusBtAgentCancelFn on_bt_cancel
) {
    g_on_secret_prompt = on_secret_prompt;
    g_on_secret_cancel = on_secret_cancel;
    g_on_bt_prompt = on_bt_prompt;
    g_on_bt_cancel = on_bt_cancel;
}

static void safe_str(char *dst, size_t sz, const char *src) {
    if (!dst || sz == 0) return;
    snprintf(dst, sz, "%s", src ? src : "");
}

static void resolve_bt_device_label(const char *dev_path, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    if (g_model && dev_path) {
        for (int i = 0; i < g_model->bt.device_count; ++i) {
            if (strcmp(g_model->bt.devices[i].dbus_path, dev_path) == 0) {
                snprintf(out, out_sz, "%s (%s)",
                         g_model->bt.devices[i].name,
                         g_model->bt.devices[i].address);
                return;
            }
        }
    }
    if (dev_path) {
        const char *tail = strrchr(dev_path, '/');
        safe_str(out, out_sz, tail ? tail + 1 : dev_path);
    } else {
        safe_str(out, out_sz, "Bluetooth Device");
    }
}

static void register_nm_secret_agent(DBusConnection *conn) {
    if (!conn) return;
    DBusMessage *m = dbus_message_new_method_call(
        "org.freedesktop.NetworkManager",
        "/org/freedesktop/NetworkManager/AgentManager",
        "org.freedesktop.NetworkManager.AgentManager",
        "Register"
    );
    if (!m) return;
    const char *ident = "org.ckcore.ck-status";
    dbus_message_append_args(m, DBUS_TYPE_STRING, &ident, DBUS_TYPE_INVALID);
    dbus_connection_send(conn, m, NULL);
    dbus_message_unref(m);
}

static void register_bluez_agent(DBusConnection *conn) {
    if (!conn) return;
    const char *agent_path = "/org/ckcore/bluez/agent";
    const char *cap = "KeyboardDisplay";

    DBusMessage *m1 = dbus_message_new_method_call(
        "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent"
    );
    if (m1) {
        dbus_message_append_args(
            m1,
            DBUS_TYPE_OBJECT_PATH, &agent_path,
            DBUS_TYPE_STRING, &cap,
            DBUS_TYPE_INVALID
        );
        dbus_connection_send(conn, m1, NULL);
        dbus_message_unref(m1);
    }

    DBusMessage *m2 = dbus_message_new_method_call(
        "org.bluez", "/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent"
    );
    if (m2) {
        dbus_message_append_args(m2, DBUS_TYPE_OBJECT_PATH, &agent_path, DBUS_TYPE_INVALID);
        dbus_connection_send(conn, m2, NULL);
        dbus_message_unref(m2);
    }
}

void ck_status_dbus_secret_reply(bool accepted, const char *secret_value) {
    if (!g_pending_secret_msg || !g_pending_secret_conn) return;
    DBusMessage *req_msg = g_pending_secret_msg;
    DBusConnection *conn = g_pending_secret_conn;
    CkSecretRequest req = g_pending_secret_req;
    g_pending_secret_msg = NULL;
    g_pending_secret_conn = NULL;

    DBusMessage *rep = NULL;
    if (!accepted || !secret_value) {
        rep = dbus_message_new_error(
            req_msg,
            "org.freedesktop.NetworkManager.SecretAgent.Error.UserCanceled",
            "User canceled authentication"
        );
    } else {
        rep = dbus_message_new_method_return(req_msg);
        if (rep) {
            DBusMessageIter root, outer_dict, outer_ent, inner_dict, inner_ent, var;
            dbus_message_iter_init_append(rep, &root);
            dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sa{sv}}", &outer_dict);

            const char *sname = req.setting_name[0] ? req.setting_name : "802-11-wireless-security";
            const char *skey = req.secret_key[0] ? req.secret_key : "psk";

            dbus_message_iter_open_container(&outer_dict, DBUS_TYPE_DICT_ENTRY, NULL, &outer_ent);
            dbus_message_iter_append_basic(&outer_ent, DBUS_TYPE_STRING, &sname);
            dbus_message_iter_open_container(&outer_ent, DBUS_TYPE_ARRAY, "{sv}", &inner_dict);

            if (strcmp(sname, "vpn") == 0) {
                /* NetworkManager VPN setting expects "secrets" -> variant(a{ss}) */
                const char *vpn_secrets_prop = "secrets";
                DBusMessageIter ss_dict, ss_ent;
                dbus_message_iter_open_container(&inner_dict, DBUS_TYPE_DICT_ENTRY, NULL, &inner_ent);
                dbus_message_iter_append_basic(&inner_ent, DBUS_TYPE_STRING, &vpn_secrets_prop);
                dbus_message_iter_open_container(&inner_ent, DBUS_TYPE_VARIANT, "a{ss}", &var);
                dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "{ss}", &ss_dict);
                dbus_message_iter_open_container(&ss_dict, DBUS_TYPE_DICT_ENTRY, NULL, &ss_ent);
                const char *vkey = req.secret_key[0] ? req.secret_key : "password";
                dbus_message_iter_append_basic(&ss_ent, DBUS_TYPE_STRING, &vkey);
                dbus_message_iter_append_basic(&ss_ent, DBUS_TYPE_STRING, &secret_value);
                dbus_message_iter_close_container(&ss_dict, &ss_ent);
                dbus_message_iter_close_container(&var, &ss_dict);
                dbus_message_iter_close_container(&inner_ent, &var);
                dbus_message_iter_close_container(&inner_dict, &inner_ent);
            } else {
                dbus_message_iter_open_container(&inner_dict, DBUS_TYPE_DICT_ENTRY, NULL, &inner_ent);
                dbus_message_iter_append_basic(&inner_ent, DBUS_TYPE_STRING, &skey);
                dbus_message_iter_open_container(&inner_ent, DBUS_TYPE_VARIANT, "s", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &secret_value);
                dbus_message_iter_close_container(&inner_ent, &var);
                dbus_message_iter_close_container(&inner_dict, &inner_ent);
            }

            dbus_message_iter_close_container(&outer_ent, &inner_dict);
            dbus_message_iter_close_container(&outer_dict, &outer_ent);
            dbus_message_iter_close_container(&root, &outer_dict);
        }
    }

    if (rep) {
        dbus_connection_send(conn, rep, NULL);
        dbus_connection_flush(conn);
        dbus_message_unref(rep);
    }
    dbus_message_unref(req_msg);
}

void ck_status_dbus_bt_agent_reply(bool accepted, const char *entered_value) {
    if (!g_pending_bt_msg || !g_pending_bt_conn) return;
    DBusMessage *req_msg = g_pending_bt_msg;
    DBusConnection *conn = g_pending_bt_conn;
    CkBtAgentRequest req = g_pending_bt_req;
    g_pending_bt_msg = NULL;
    g_pending_bt_conn = NULL;

    DBusMessage *rep = NULL;
    if (!accepted) {
        const char *err_name = (req.type == CK_BT_AGENT_REQ_PINCODE || req.type == CK_BT_AGENT_REQ_PASSKEY)
                                   ? "org.bluez.Error.Canceled"
                                   : "org.bluez.Error.Rejected";
        rep = dbus_message_new_error(req_msg, err_name, "Pairing or authorization rejected by user");
    } else {
        rep = dbus_message_new_method_return(req_msg);
        if (rep) {
            if (req.type == CK_BT_AGENT_REQ_PINCODE) {
                const char *pin = (entered_value && entered_value[0]) ? entered_value : "0000";
                dbus_message_append_args(rep, DBUS_TYPE_STRING, &pin, DBUS_TYPE_INVALID);
            } else if (req.type == CK_BT_AGENT_REQ_PASSKEY) {
                dbus_uint32_t pk = entered_value ? (dbus_uint32_t)strtoul(entered_value, NULL, 10) : 0;
                dbus_message_append_args(rep, DBUS_TYPE_UINT32, &pk, DBUS_TYPE_INVALID);
            }
        }
    }

    if (rep) {
        dbus_connection_send(conn, rep, NULL);
        dbus_connection_flush(conn);
        dbus_message_unref(rep);
    }
    dbus_message_unref(req_msg);
}

static void parse_nm_connection_dict(DBusMessageIter *conn_dict_iter, CkSecretRequest *out) {
    if (!conn_dict_iter || !out) return;
    if (dbus_message_iter_get_arg_type(conn_dict_iter) != DBUS_TYPE_ARRAY) return;

    DBusMessageIter outer;
    dbus_message_iter_recurse(conn_dict_iter, &outer);
    while (dbus_message_iter_get_arg_type(&outer) == DBUS_TYPE_DICT_ENTRY) {
        DBusMessageIter okv, inner;
        const char *sec_name = NULL;
        dbus_message_iter_recurse(&outer, &okv);
        dbus_message_iter_get_basic(&okv, &sec_name);
        dbus_message_iter_next(&okv);
        if (sec_name && strcmp(sec_name, "connection") == 0 &&
            dbus_message_iter_get_arg_type(&okv) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&okv, &inner);
            while (dbus_message_iter_get_arg_type(&inner) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter ikv, ivar;
                const char *prop = NULL;
                dbus_message_iter_recurse(&inner, &ikv);
                dbus_message_iter_get_basic(&ikv, &prop);
                dbus_message_iter_next(&ikv);
                if (dbus_message_iter_get_arg_type(&ikv) == DBUS_TYPE_VARIANT) {
                    dbus_message_iter_recurse(&ikv, &ivar);
                    if (prop && strcmp(prop, "id") == 0 &&
                        dbus_message_iter_get_arg_type(&ivar) == DBUS_TYPE_STRING) {
                        const char *s = NULL;
                        dbus_message_iter_get_basic(&ivar, &s);
                        safe_str(out->conn_id, sizeof(out->conn_id), s);
                    } else if (prop && strcmp(prop, "type") == 0 &&
                               dbus_message_iter_get_arg_type(&ivar) == DBUS_TYPE_STRING) {
                        const char *s = NULL;
                        dbus_message_iter_get_basic(&ivar, &s);
                        safe_str(out->conn_type, sizeof(out->conn_type), s);
                    }
                }
                dbus_message_iter_next(&inner);
            }
        }
        dbus_message_iter_next(&outer);
    }
}

static void free_sni_item(CkSniItem *it) {
    if (!it) return;
    free(it->argb_pixels);
    it->argb_pixels = NULL;
    memset(it, 0, sizeof(*it));
}

static void fetch_sni_properties(CkSniItem *item) {
    if (!g_bus || !item || !item->bus_name[0]) return;

    const char *ifaces[2] = {
        "org.kde.StatusNotifierItem",
        "org.freedesktop.StatusNotifierItem"
    };

    for (int a = 0; a < 2; ++a) {
        DBusMessage *m = dbus_message_new_method_call(
            item->bus_name, item->object_path, "org.freedesktop.DBus.Properties", "GetAll"
        );
        if (!m) continue;
        dbus_message_append_args(m, DBUS_TYPE_STRING, &ifaces[a], DBUS_TYPE_INVALID);
        DBusError err;
        dbus_error_init(&err);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_bus, m, 300, &err);
        dbus_message_unref(m);
        if (!rep) {
            dbus_error_free(&err);
            continue;
        }

        DBusMessageIter root, dict;
        if (dbus_message_iter_init(rep, &root) && dbus_message_iter_get_arg_type(&root) == DBUS_TYPE_ARRAY) {
            dbus_message_iter_recurse(&root, &dict);
            while (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
                DBusMessageIter kv, var;
                const char *key = NULL;
                dbus_message_iter_recurse(&dict, &kv);
                dbus_message_iter_get_basic(&kv, &key);
                dbus_message_iter_next(&kv);
                dbus_message_iter_recurse(&kv, &var);
                int vtype = dbus_message_iter_get_arg_type(&var);

                if (key && strcmp(key, "Id") == 0 && vtype == DBUS_TYPE_STRING) {
                    const char *s = NULL;
                    dbus_message_iter_get_basic(&var, &s);
                    safe_str(item->id, sizeof(item->id), s);
                } else if (key && strcmp(key, "Title") == 0 && vtype == DBUS_TYPE_STRING) {
                    const char *s = NULL;
                    dbus_message_iter_get_basic(&var, &s);
                    safe_str(item->title, sizeof(item->title), s);
                } else if (key && strcmp(key, "Status") == 0 && vtype == DBUS_TYPE_STRING) {
                    const char *s = NULL;
                    dbus_message_iter_get_basic(&var, &s);
                    safe_str(item->status, sizeof(item->status), s);
                } else if (key && strcmp(key, "IconName") == 0 && vtype == DBUS_TYPE_STRING) {
                    const char *s = NULL;
                    dbus_message_iter_get_basic(&var, &s);
                    safe_str(item->icon_name, sizeof(item->icon_name), s);
                } else if (key && strcmp(key, "IconPixmap") == 0 && vtype == DBUS_TYPE_ARRAY) {
                    DBusMessageIter parr;
                    dbus_message_iter_recurse(&var, &parr);
                    int best_w = 0, best_h = 0, best_dist = 999999;
                    const unsigned char *best_bytes = NULL;
                    int best_nbytes = 0;

                    while (dbus_message_iter_get_arg_type(&parr) == DBUS_TYPE_STRUCT) {
                        DBusMessageIter st, barr;
                        dbus_int32_t pw = 0, ph = 0;
                        dbus_message_iter_recurse(&parr, &st);
                        if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_INT32) {
                            dbus_message_iter_get_basic(&st, &pw);
                            dbus_message_iter_next(&st);
                        }
                        if (dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_INT32) {
                            dbus_message_iter_get_basic(&st, &ph);
                            dbus_message_iter_next(&st);
                        }
                        if (pw > 0 && ph > 0 && pw <= 256 && ph <= 256 &&
                            dbus_message_iter_get_arg_type(&st) == DBUS_TYPE_ARRAY) {
                            dbus_message_iter_recurse(&st, &barr);
                            const unsigned char *raw = NULL;
                            int nraw = 0;
                            dbus_message_iter_get_fixed_array(&barr, &raw, &nraw);
                            if (raw && nraw >= pw * ph * 4) {
                                int dist = abs((int)pw - 24) + abs((int)ph - 24);
                                if (dist < best_dist) {
                                    best_dist = dist;
                                    best_w = (int)pw;
                                    best_h = (int)ph;
                                    best_bytes = raw;
                                    best_nbytes = nraw;
                                }
                            }
                        }
                        dbus_message_iter_next(&parr);
                    }

                    if (best_bytes && best_w > 0 && best_h > 0 && best_nbytes >= best_w * best_h * 4) {
                        uint32_t *px = (uint32_t *)malloc((size_t)best_w * (size_t)best_h * sizeof(uint32_t));
                        if (px) {
                            for (int i = 0; i < best_w * best_h; ++i) {
                                const unsigned char *p = best_bytes + i * 4;
                                px[i] = ((uint32_t)p[0] << 24) |
                                        ((uint32_t)p[1] << 16) |
                                        ((uint32_t)p[2] << 8)  |
                                        ((uint32_t)p[3]);
                            }
                            free(item->argb_pixels);
                            item->argb_pixels = px;
                            item->icon_w = best_w;
                            item->icon_h = best_h;
                        }
                    }
                }
                dbus_message_iter_next(&dict);
            }
        }
        dbus_message_unref(rep);
        if (item->id[0] || item->title[0] || item->argb_pixels) break;
    }

    if (!item->title[0]) safe_str(item->title, sizeof(item->title), item->id[0] ? item->id : item->bus_name);
    if (!item->status[0]) safe_str(item->status, sizeof(item->status), "Active");
}

static void emit_sni_signal(const char *sig_name, const char *full_item) {
    if (!g_bus || !full_item) return;
    const char *ifaces[2] = {
        "org.kde.StatusNotifierWatcher",
        "org.freedesktop.StatusNotifierWatcher"
    };
    for (int i = 0; i < 2; ++i) {
        DBusMessage *sig = dbus_message_new_signal("/StatusNotifierWatcher", ifaces[i], sig_name);
        if (sig) {
            dbus_message_append_args(sig, DBUS_TYPE_STRING, &full_item, DBUS_TYPE_INVALID);
            dbus_connection_send(g_bus, sig, NULL);
            dbus_message_unref(sig);
        }
    }
}

static void register_sni_item(const char *arg, const char *sender) {
    if (!g_model || !arg || !arg[0]) return;

    char bus_name[128] = {0};
    char obj_path[128] = {0};
    if (arg[0] == '/') {
        if (!sender || !sender[0]) return;
        safe_str(bus_name, sizeof(bus_name), sender);
        safe_str(obj_path, sizeof(obj_path), arg);
    } else {
        const char *slash = strchr(arg, '/');
        if (slash) {
            size_t blen = (size_t)(slash - arg);
            if (blen >= sizeof(bus_name)) blen = sizeof(bus_name) - 1;
            memcpy(bus_name, arg, blen);
            bus_name[blen] = '\0';
            safe_str(obj_path, sizeof(obj_path), slash);
        } else {
            safe_str(bus_name, sizeof(bus_name), arg);
            safe_str(obj_path, sizeof(obj_path), "/StatusNotifierItem");
        }
    }

    int slot = -1;
    for (int i = 0; i < g_model->sni_count; ++i) {
        if (strcmp(g_model->sni_items[i].bus_name, bus_name) == 0 &&
            strcmp(g_model->sni_items[i].object_path, obj_path) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (g_model->sni_count >= CK_STATUS_MAX_SNI_ITEMS) return;
        slot = g_model->sni_count++;
        memset(&g_model->sni_items[slot], 0, sizeof(CkSniItem));
    }

    CkSniItem *it = &g_model->sni_items[slot];
    safe_str(it->bus_name, sizeof(it->bus_name), bus_name);
    safe_str(it->object_path, sizeof(it->object_path), obj_path);
    safe_str(it->owner, sizeof(it->owner), sender ? sender : bus_name);
    fetch_sni_properties(it);

    char combined[260];
    snprintf(combined, sizeof(combined), "%s%s", it->bus_name, it->object_path);
    emit_sni_signal("StatusNotifierItemRegistered", combined);

    if (g_on_changed) g_on_changed(g_userdata);
}

static void remove_sni_by_owner(const char *gone_name) {
    if (!g_model || !gone_name || !gone_name[0]) return;
    bool changed = false;
    for (int i = g_model->sni_count - 1; i >= 0; --i) {
        CkSniItem *it = &g_model->sni_items[i];
        if (strcmp(it->bus_name, gone_name) == 0 || strcmp(it->owner, gone_name) == 0) {
            char combined[260];
            snprintf(combined, sizeof(combined), "%s%s", it->bus_name, it->object_path);
            free_sni_item(it);
            for (int j = i; j < g_model->sni_count - 1; ++j) {
                g_model->sni_items[j] = g_model->sni_items[j + 1];
            }
            memset(&g_model->sni_items[g_model->sni_count - 1], 0, sizeof(CkSniItem));
            g_model->sni_count--;
            emit_sni_signal("StatusNotifierItemUnregistered", combined);
            changed = true;
        }
    }
    if (changed && g_on_changed) g_on_changed(g_userdata);
}

static void append_registered_items_variant(DBusMessageIter *parent) {
    DBusMessageIter var, arr;
    dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "as", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
    if (g_model) {
        for (int i = 0; i < g_model->sni_count; ++i) {
            char combined[260];
            snprintf(combined, sizeof(combined), "%s%s",
                     g_model->sni_items[i].bus_name, g_model->sni_items[i].object_path);
            const char *p = combined;
            dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &p);
        }
    }
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(parent, &var);
}

#define CK_STATUS_NOTIFICATIONS_INTROSPECT_XML \
    DBUS_INTROSPECT_1_0_XML_DOCTYPE_DECL_NODE \
    "<node>\n" \
    " <interface name=\"org.freedesktop.DBus.Introspectable\">\n" \
    "  <method name=\"Introspect\"><arg name=\"xml\" type=\"s\" direction=\"out\"/></method>\n" \
    " </interface>\n" \
    " <interface name=\"org.freedesktop.Notifications\">\n" \
    "  <method name=\"GetCapabilities\"><arg type=\"as\" direction=\"out\"/></method>\n" \
    "  <method name=\"Notify\">\n" \
    "   <arg name=\"app_name\" type=\"s\" direction=\"in\"/>\n" \
    "   <arg name=\"replaces_id\" type=\"u\" direction=\"in\"/>\n" \
    "   <arg name=\"app_icon\" type=\"s\" direction=\"in\"/>\n" \
    "   <arg name=\"summary\" type=\"s\" direction=\"in\"/>\n" \
    "   <arg name=\"body\" type=\"s\" direction=\"in\"/>\n" \
    "   <arg name=\"actions\" type=\"as\" direction=\"in\"/>\n" \
    "   <arg name=\"hints\" type=\"a{sv}\" direction=\"in\"/>\n" \
    "   <arg name=\"expire_timeout\" type=\"i\" direction=\"in\"/>\n" \
    "   <arg name=\"id\" type=\"u\" direction=\"out\"/>\n" \
    "  </method>\n" \
    "  <method name=\"CloseNotification\"><arg name=\"id\" type=\"u\" direction=\"in\"/></method>\n" \
    "  <method name=\"GetServerInformation\">\n" \
    "   <arg name=\"name\" type=\"s\" direction=\"out\"/>\n" \
    "   <arg name=\"vendor\" type=\"s\" direction=\"out\"/>\n" \
    "   <arg name=\"version\" type=\"s\" direction=\"out\"/>\n" \
    "   <arg name=\"spec_version\" type=\"s\" direction=\"out\"/>\n" \
    "  </method>\n" \
    "  <signal name=\"NotificationClosed\"><arg name=\"id\" type=\"u\"/><arg name=\"reason\" type=\"u\"/></signal>\n" \
    "  <signal name=\"ActionInvoked\"><arg name=\"id\" type=\"u\"/><arg name=\"action_key\" type=\"s\"/></signal>\n" \
    " </interface>\n" \
    "</node>\n"

static DBusHandlerResult handle_dbus_message(DBusConnection *conn, DBusMessage *msg, void *user_data) {
    (void)user_data;
    const char *path = dbus_message_get_path(msg);
    const char *iface = dbus_message_get_interface(msg);
    const char *member = dbus_message_get_member(msg);

    if (dbus_message_get_type(msg) == DBUS_MESSAGE_TYPE_SIGNAL) {
        if (iface && strcmp(iface, "org.freedesktop.DBus") == 0 &&
            member && strcmp(member, "NameOwnerChanged") == 0) {
            const char *name = NULL, *old_o = NULL, *new_o = NULL;
            if (dbus_message_get_args(msg, NULL,
                                      DBUS_TYPE_STRING, &name,
                                      DBUS_TYPE_STRING, &old_o,
                                      DBUS_TYPE_STRING, &new_o,
                                      DBUS_TYPE_INVALID)) {
                if (conn == g_bus && new_o && new_o[0] == '\0') {
                    remove_sni_by_owner(name);
                    if (old_o && old_o[0]) remove_sni_by_owner(old_o);
                }
                if (conn == g_sys_bus && name && new_o && new_o[0] != '\0') {
                    if (strcmp(name, "org.freedesktop.NetworkManager") == 0) {
                        register_nm_secret_agent(g_sys_bus);
                    } else if (strcmp(name, "org.bluez") == 0) {
                        register_bluez_agent(g_sys_bus);
                    }
                }
            }
        } else if (conn == g_bus && member &&
                   (strcmp(member, "NewIcon") == 0 ||
                    strcmp(member, "NewTitle") == 0 ||
                    strcmp(member, "NewStatus") == 0)) {
            const char *sender = dbus_message_get_sender(msg);
            if (sender && g_model) {
                for (int i = 0; i < g_model->sni_count; ++i) {
                    if (strcmp(g_model->sni_items[i].owner, sender) == 0 ||
                        strcmp(g_model->sni_items[i].bus_name, sender) == 0) {
                        fetch_sni_properties(&g_model->sni_items[i]);
                        if (g_on_changed) g_on_changed(g_userdata);
                    }
                }
            }
        }
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    if (dbus_message_get_type(msg) != DBUS_MESSAGE_TYPE_METHOD_CALL || !member) {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    /* 4. NetworkManager SecretAgent (/org/freedesktop/NetworkManager/SecretAgent) */
    if (path && strcmp(path, "/org/freedesktop/NetworkManager/SecretAgent") == 0) {
        if (strcmp(member, "GetSecrets") == 0) {
            CkSecretRequest req;
            memset(&req, 0, sizeof(req));
            DBusMessageIter it;
            if (dbus_message_iter_init(msg, &it)) {
                parse_nm_connection_dict(&it, &req);
                if (dbus_message_iter_next(&it) &&
                    dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_OBJECT_PATH) {
                    const char *cp = NULL;
                    dbus_message_iter_get_basic(&it, &cp);
                    safe_str(req.conn_path, sizeof(req.conn_path), cp);
                }
                if (dbus_message_iter_next(&it) &&
                    dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
                    const char *sn = NULL;
                    dbus_message_iter_get_basic(&it, &sn);
                    safe_str(req.setting_name, sizeof(req.setting_name), sn);
                }
                if (dbus_message_iter_next(&it) &&
                    dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
                    DBusMessageIter harr;
                    dbus_message_iter_recurse(&it, &harr);
                    if (dbus_message_iter_get_arg_type(&harr) == DBUS_TYPE_STRING) {
                        const char *h0 = NULL;
                        dbus_message_iter_get_basic(&harr, &h0);
                        safe_str(req.secret_key, sizeof(req.secret_key), h0);
                    }
                }
            }
            if (!req.secret_key[0]) {
                if (strcmp(req.setting_name, "802-1x") == 0 || strcmp(req.setting_name, "vpn") == 0) {
                    safe_str(req.secret_key, sizeof(req.secret_key), "password");
                } else {
                    safe_str(req.secret_key, sizeof(req.secret_key), "psk");
                }
            }
            req.is_vpn = (strcmp(req.setting_name, "vpn") == 0 || strcmp(req.conn_type, "vpn") == 0);
            if (!req.conn_id[0]) safe_str(req.conn_id, sizeof(req.conn_id), "Network Connection");

            if (!g_on_secret_prompt) {
                DBusMessage *er = dbus_message_new_error(
                    msg, "org.freedesktop.NetworkManager.SecretAgent.Error.NoSecrets",
                    "No UI secret handler registered"
                );
                if (er) {
                    dbus_connection_send(conn, er, NULL);
                    dbus_message_unref(er);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }

            if (g_pending_secret_msg) {
                ck_status_dbus_secret_reply(false, NULL);
            }
            g_pending_secret_conn = conn;
            g_pending_secret_msg = dbus_message_ref(msg);
            g_pending_secret_req = req;
            g_on_secret_prompt(&g_pending_secret_req, g_userdata);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "CancelGetSecrets") == 0) {
            const char *cp = NULL, *sn = NULL;
            dbus_message_get_args(msg, NULL,
                                  DBUS_TYPE_OBJECT_PATH, &cp,
                                  DBUS_TYPE_STRING, &sn,
                                  DBUS_TYPE_INVALID);
            if (g_pending_secret_msg) {
                ck_status_dbus_secret_reply(false, NULL);
            }
            if (g_on_secret_cancel) g_on_secret_cancel(cp ? cp : "", g_userdata);
            DBusMessage *rep = dbus_message_new_method_return(msg);
            if (rep) {
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "SaveSecrets") == 0 || strcmp(member, "DeleteSecrets") == 0) {
            DBusMessage *rep = dbus_message_new_method_return(msg);
            if (rep) {
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
    }

    /* 5. BlueZ Pairing Agent (/org/ckcore/bluez/agent, org.bluez.Agent1) */
    if (path && strcmp(path, "/org/ckcore/bluez/agent") == 0) {
        if (strcmp(member, "Release") == 0) {
            DBusMessage *rep = dbus_message_new_method_return(msg);
            if (rep) {
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "Cancel") == 0) {
            if (g_pending_bt_msg) {
                ck_status_dbus_bt_agent_reply(false, NULL);
            }
            if (g_on_bt_cancel) g_on_bt_cancel(g_userdata);
            DBusMessage *rep = dbus_message_new_method_return(msg);
            if (rep) {
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "DisplayPinCode") == 0 || strcmp(member, "DisplayPasskey") == 0) {
            CkBtAgentRequest req;
            memset(&req, 0, sizeof(req));
            req.type = CK_BT_AGENT_DISPLAY_PIN;
            const char *dev = NULL;
            if (strcmp(member, "DisplayPinCode") == 0) {
                const char *pin = NULL;
                dbus_message_get_args(msg, NULL,
                                      DBUS_TYPE_OBJECT_PATH, &dev,
                                      DBUS_TYPE_STRING, &pin,
                                      DBUS_TYPE_INVALID);
                safe_str(req.pincode, sizeof(req.pincode), pin);
            } else {
                dbus_uint32_t pk = 0;
                uint16_t entered = 0;
                dbus_message_get_args(msg, NULL,
                                      DBUS_TYPE_OBJECT_PATH, &dev,
                                      DBUS_TYPE_UINT32, &pk,
                                      DBUS_TYPE_UINT16, &entered,
                                      DBUS_TYPE_INVALID);
                (void)entered;
                req.passkey = pk;
                snprintf(req.pincode, sizeof(req.pincode), "%06u", (unsigned int)pk);
            }
            safe_str(req.device_path, sizeof(req.device_path), dev);
            resolve_bt_device_label(dev, req.device_label, sizeof(req.device_label));

            DBusMessage *rep = dbus_message_new_method_return(msg);
            if (rep) {
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            }
            if (g_on_bt_prompt) g_on_bt_prompt(&req, g_userdata);
            return DBUS_HANDLER_RESULT_HANDLED;
        }

        if (strcmp(member, "RequestConfirmation") == 0 ||
            strcmp(member, "RequestPinCode") == 0 ||
            strcmp(member, "RequestPasskey") == 0 ||
            strcmp(member, "RequestAuthorization") == 0 ||
            strcmp(member, "AuthorizeService") == 0) {
            CkBtAgentRequest req;
            memset(&req, 0, sizeof(req));
            const char *dev = NULL;

            if (strcmp(member, "RequestConfirmation") == 0) {
                dbus_uint32_t pk = 0;
                dbus_message_get_args(msg, NULL,
                                      DBUS_TYPE_OBJECT_PATH, &dev,
                                      DBUS_TYPE_UINT32, &pk,
                                      DBUS_TYPE_INVALID);
                req.type = CK_BT_AGENT_CONFIRM_PASSKEY;
                req.passkey = pk;
                snprintf(req.pincode, sizeof(req.pincode), "%06u", (unsigned int)pk);
            } else if (strcmp(member, "RequestPinCode") == 0) {
                dbus_message_get_args(msg, NULL, DBUS_TYPE_OBJECT_PATH, &dev, DBUS_TYPE_INVALID);
                req.type = CK_BT_AGENT_REQ_PINCODE;
            } else if (strcmp(member, "RequestPasskey") == 0) {
                dbus_message_get_args(msg, NULL, DBUS_TYPE_OBJECT_PATH, &dev, DBUS_TYPE_INVALID);
                req.type = CK_BT_AGENT_REQ_PASSKEY;
            } else if (strcmp(member, "RequestAuthorization") == 0) {
                dbus_message_get_args(msg, NULL, DBUS_TYPE_OBJECT_PATH, &dev, DBUS_TYPE_INVALID);
                req.type = CK_BT_AGENT_AUTHORIZE;
            } else {
                const char *uuid = NULL;
                dbus_message_get_args(msg, NULL,
                                      DBUS_TYPE_OBJECT_PATH, &dev,
                                      DBUS_TYPE_STRING, &uuid,
                                      DBUS_TYPE_INVALID);
                req.type = CK_BT_AGENT_AUTHORIZE;
                safe_str(req.service_uuid, sizeof(req.service_uuid), uuid);
            }
            safe_str(req.device_path, sizeof(req.device_path), dev);
            resolve_bt_device_label(dev, req.device_label, sizeof(req.device_label));

            if (!g_on_bt_prompt) {
                DBusMessage *er = dbus_message_new_error(msg, "org.bluez.Error.Rejected", "No UI agent");
                if (er) {
                    dbus_connection_send(conn, er, NULL);
                    dbus_message_unref(er);
                }
                return DBUS_HANDLER_RESULT_HANDLED;
            }

            if (g_pending_bt_msg) {
                ck_status_dbus_bt_agent_reply(false, NULL);
            }
            g_pending_bt_conn = conn;
            g_pending_bt_msg = dbus_message_ref(msg);
            g_pending_bt_req = req;
            g_on_bt_prompt(&g_pending_bt_req, g_userdata);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
    }

    /* 1. Single-instance raise / tab switch: org.ckcore.Status */
    if (path && strcmp(path, "/org/ckcore/Status") == 0 &&
        member && strcmp(member, "RaiseTab") == 0) {
        const char *tab = "overview";
        dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &tab, DBUS_TYPE_INVALID);
        if (g_raise_cb) g_raise_cb(tab, g_userdata);
        DBusMessage *rep = dbus_message_new_method_return(msg);
        if (rep) {
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    /* 2. org.freedesktop.Notifications */
    if (path && strcmp(path, "/org/freedesktop/Notifications") == 0) {
        /* Clients that marshal from introspection data (gdbus, dbus-python
         * proxies) otherwise guess int32 for replaces_id. */
        if (dbus_message_is_method_call(msg, "org.freedesktop.DBus.Introspectable", "Introspect")) {
            DBusMessage *rep = dbus_message_new_method_return(msg);
            const char *xml = CK_STATUS_NOTIFICATIONS_INTROSPECT_XML;
            if (rep) {
                dbus_message_append_args(rep, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "GetCapabilities") == 0) {
            DBusMessage *rep = dbus_message_new_method_return(msg);
            DBusMessageIter it, arr;
            dbus_message_iter_init_append(rep, &it);
            dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "s", &arr);
            const char *caps[] = {"body", "actions", "persistence"};
            for (size_t i = 0; i < 3; ++i) {
                dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &caps[i]);
            }
            dbus_message_iter_close_container(&it, &arr);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "GetServerInformation") == 0) {
            DBusMessage *rep = dbus_message_new_method_return(msg);
            const char *nm = "CK Core CDE Notification Service";
            const char *vn = "CK Core";
            const char *vr = "1.0";
            const char *sp = "1.2";
            dbus_message_append_args(
                rep,
                DBUS_TYPE_STRING, &nm,
                DBUS_TYPE_STRING, &vn,
                DBUS_TYPE_STRING, &vr,
                DBUS_TYPE_STRING, &sp,
                DBUS_TYPE_INVALID
            );
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "Notify") == 0) {
            DBusMessageIter it;
            const char *app_name = "";
            dbus_uint32_t replaces_id = 0;
            const char *app_icon = "";
            const char *summary = "";
            const char *body = "";
            dbus_int32_t expire_ms = 5000;
            uint8_t urgency = 1;
            bool resident = false;
            int action_count = 0;
            char action_keys[CK_STATUS_MAX_NOTIF_ACTIONS][64] = {{0}};
            char action_labels[CK_STATUS_MAX_NOTIF_ACTIONS][64] = {{0}};

            if (dbus_message_iter_init(msg, &it)) {
                if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
                    dbus_message_iter_get_basic(&it, &app_name);
                    dbus_message_iter_next(&it);
                }
                if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_UINT32) {
                    dbus_message_iter_get_basic(&it, &replaces_id);
                    dbus_message_iter_next(&it);
                } else if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_INT32) {
                    /* Untyped clients send int32; keep reading the rest. */
                    dbus_int32_t rid = 0;
                    dbus_message_iter_get_basic(&it, &rid);
                    replaces_id = rid > 0 ? (dbus_uint32_t)rid : 0;
                    dbus_message_iter_next(&it);
                }
                if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
                    dbus_message_iter_get_basic(&it, &app_icon);
                    (void)app_icon;
                    dbus_message_iter_next(&it);
                }
                if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
                    dbus_message_iter_get_basic(&it, &summary);
                    dbus_message_iter_next(&it);
                }
                if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING) {
                    dbus_message_iter_get_basic(&it, &body);
                    dbus_message_iter_next(&it);
                }
                if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
                    DBusMessageIter aarr;
                    dbus_message_iter_recurse(&it, &aarr);
                    while (dbus_message_iter_get_arg_type(&aarr) == DBUS_TYPE_STRING &&
                           action_count < CK_STATUS_MAX_NOTIF_ACTIONS) {
                        const char *akey = NULL;
                        const char *albl = NULL;
                        dbus_message_iter_get_basic(&aarr, &akey);
                        if (!dbus_message_iter_next(&aarr) ||
                            dbus_message_iter_get_arg_type(&aarr) != DBUS_TYPE_STRING) {
                            break;
                        }
                        dbus_message_iter_get_basic(&aarr, &albl);
                        if (akey && akey[0]) {
                            safe_str(action_keys[action_count], sizeof(action_keys[0]), akey);
                            safe_str(action_labels[action_count], sizeof(action_labels[0]),
                                     (albl && albl[0]) ? albl : akey);
                            action_count++;
                        }
                        dbus_message_iter_next(&aarr);
                    }
                    dbus_message_iter_next(&it);
                }
                if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_ARRAY) {
                    DBusMessageIter hdict;
                    dbus_message_iter_recurse(&it, &hdict);
                    while (dbus_message_iter_get_arg_type(&hdict) == DBUS_TYPE_DICT_ENTRY) {
                        DBusMessageIter hkv, hvar;
                        const char *hk = NULL;
                        dbus_message_iter_recurse(&hdict, &hkv);
                        dbus_message_iter_get_basic(&hkv, &hk);
                        dbus_message_iter_next(&hkv);
                        dbus_message_iter_recurse(&hkv, &hvar);
                        if (hk && strcmp(hk, "urgency") == 0 &&
                            dbus_message_iter_get_arg_type(&hvar) == DBUS_TYPE_BYTE) {
                            unsigned char u = 1;
                            dbus_message_iter_get_basic(&hvar, &u);
                            urgency = u;
                        } else if (hk && strcmp(hk, "resident") == 0 &&
                                   dbus_message_iter_get_arg_type(&hvar) == DBUS_TYPE_BOOLEAN) {
                            dbus_bool_t r = FALSE;
                            dbus_message_iter_get_basic(&hvar, &r);
                            resident = (r != FALSE);
                        }
                        dbus_message_iter_next(&hdict);
                    }
                    dbus_message_iter_next(&it);
                }
                if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_INT32) {
                    dbus_message_iter_get_basic(&it, &expire_ms);
                }
            }

            uint32_t assigned = ck_status_model_add_notification(
                g_model, replaces_id, app_name, summary, body, urgency, expire_ms
            );
            CkNotification *nobj = ck_status_model_find_notification(g_model, assigned);
            if (nobj) {
                nobj->resident = resident;
                nobj->action_count = action_count;
                for (int ai = 0; ai < action_count; ++ai) {
                    safe_str(nobj->action_keys[ai], sizeof(nobj->action_keys[ai]), action_keys[ai]);
                    safe_str(nobj->action_labels[ai], sizeof(nobj->action_labels[ai]), action_labels[ai]);
                }
            }
            if (g_on_toast && g_model && (!g_model->dnd_enabled || urgency >= 2) && nobj) {
                g_on_toast(nobj, g_userdata);
            }
            if (g_on_changed) g_on_changed(g_userdata);

            DBusMessage *rep = dbus_message_new_method_return(msg);
            dbus_uint32_t ret_id = assigned;
            dbus_message_append_args(rep, DBUS_TYPE_UINT32, &ret_id, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "CloseNotification") == 0) {
            dbus_uint32_t nid = 0;
            dbus_message_get_args(msg, NULL, DBUS_TYPE_UINT32, &nid, DBUS_TYPE_INVALID);
            if (g_model && nid > 0) {
                ck_status_model_remove_notification(g_model, nid);
                if (g_on_changed) g_on_changed(g_userdata);
            }
            DBusMessage *rep = dbus_message_new_method_return(msg);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);

            DBusMessage *sig = dbus_message_new_signal(
                "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "NotificationClosed"
            );
            if (sig) {
                dbus_uint32_t reason = 3;
                dbus_message_append_args(sig, DBUS_TYPE_UINT32, &nid, DBUS_TYPE_UINT32, &reason, DBUS_TYPE_INVALID);
                dbus_connection_send(conn, sig, NULL);
                dbus_message_unref(sig);
            }
            return DBUS_HANDLER_RESULT_HANDLED;
        }
    }

    /* 3. StatusNotifierWatcher (/StatusNotifierWatcher) */
    if (path && strcmp(path, "/StatusNotifierWatcher") == 0) {
        if (strcmp(member, "RegisterStatusNotifierItem") == 0) {
            const char *svc = NULL;
            if (dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &svc, DBUS_TYPE_INVALID) && svc) {
                register_sni_item(svc, dbus_message_get_sender(msg));
            }
            DBusMessage *rep = dbus_message_new_method_return(msg);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (strcmp(member, "RegisterStatusNotifierHost") == 0) {
            DBusMessage *rep = dbus_message_new_method_return(msg);
            dbus_connection_send(conn, rep, NULL);
            dbus_message_unref(rep);
            return DBUS_HANDLER_RESULT_HANDLED;
        }
        if (iface && strcmp(iface, "org.freedesktop.DBus.Properties") == 0) {
            if (strcmp(member, "Get") == 0) {
                const char *p_if = NULL, *prop = NULL;
                dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &p_if, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID);
                DBusMessage *rep = dbus_message_new_method_return(msg);
                DBusMessageIter it, var;
                dbus_message_iter_init_append(rep, &it);
                if (prop && strcmp(prop, "RegisteredStatusNotifierItems") == 0) {
                    append_registered_items_variant(&it);
                } else if (prop && strcmp(prop, "IsStatusNotifierHostRegistered") == 0) {
                    dbus_bool_t b = TRUE;
                    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "b", &var);
                    dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
                    dbus_message_iter_close_container(&it, &var);
                } else {
                    dbus_int32_t ver = 0;
                    dbus_message_iter_open_container(&it, DBUS_TYPE_VARIANT, "i", &var);
                    dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &ver);
                    dbus_message_iter_close_container(&it, &var);
                }
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
                return DBUS_HANDLER_RESULT_HANDLED;
            }
            if (strcmp(member, "GetAll") == 0) {
                DBusMessage *rep = dbus_message_new_method_return(msg);
                DBusMessageIter it, dict, ent, var;
                dbus_message_iter_init_append(rep, &it);
                dbus_message_iter_open_container(&it, DBUS_TYPE_ARRAY, "{sv}", &dict);

                const char *k1 = "RegisteredStatusNotifierItems";
                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k1);
                append_registered_items_variant(&ent);
                dbus_message_iter_close_container(&dict, &ent);

                const char *k2 = "IsStatusNotifierHostRegistered";
                dbus_bool_t b = TRUE;
                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k2);
                dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "b", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
                dbus_message_iter_close_container(&ent, &var);
                dbus_message_iter_close_container(&dict, &ent);

                const char *k3 = "ProtocolVersion";
                dbus_int32_t ver = 0;
                dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &ent);
                dbus_message_iter_append_basic(&ent, DBUS_TYPE_STRING, &k3);
                dbus_message_iter_open_container(&ent, DBUS_TYPE_VARIANT, "i", &var);
                dbus_message_iter_append_basic(&var, DBUS_TYPE_INT32, &ver);
                dbus_message_iter_close_container(&ent, &var);
                dbus_message_iter_close_container(&dict, &ent);

                dbus_message_iter_close_container(&it, &dict);
                dbus_connection_send(conn, rep, NULL);
                dbus_message_unref(rep);
                return DBUS_HANDLER_RESULT_HANDLED;
            }
        }
    }

    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

bool ck_status_dbus_init(
    CkStatusModel *model,
    CkStatusToastFn on_toast,
    CkStatusChangedFn on_changed,
    void *userdata
) {
    g_model = model;
    g_on_toast = on_toast;
    g_on_changed = on_changed;
    g_userdata = userdata;

    DBusError err;
    dbus_error_init(&err);
    g_bus = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!g_bus) {
        dbus_error_free(&err);
        return false;
    }
    dbus_connection_set_exit_on_disconnect(g_bus, FALSE);

    dbus_connection_add_filter(g_bus, handle_dbus_message, NULL, NULL);
    dbus_bus_add_match(g_bus, "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged'", NULL);
    dbus_bus_add_match(g_bus, "type='signal',interface='org.kde.StatusNotifierItem'", NULL);
    dbus_bus_add_match(g_bus, "type='signal',interface='org.freedesktop.StatusNotifierItem'", NULL);

    const char *names[] = {
        "org.ckcore.Status",
        "org.freedesktop.Notifications",
        "org.kde.StatusNotifierWatcher",
        "org.freedesktop.StatusNotifierWatcher",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        DBusError e2;
        dbus_error_init(&e2);
        dbus_bus_request_name(g_bus, names[i], DBUS_NAME_FLAG_REPLACE_EXISTING | DBUS_NAME_FLAG_DO_NOT_QUEUE, &e2);
        dbus_error_free(&e2);
    }

    char host_name[96];
    snprintf(host_name, sizeof(host_name), "org.kde.StatusNotifierHost-%d", (int)getpid());
    dbus_bus_request_name(g_bus, host_name, DBUS_NAME_FLAG_DO_NOT_QUEUE, NULL);

    const char *ifaces[2] = {"org.kde.StatusNotifierWatcher", "org.freedesktop.StatusNotifierWatcher"};
    for (int i = 0; i < 2; ++i) {
        DBusMessage *sig = dbus_message_new_signal("/StatusNotifierWatcher", ifaces[i], "StatusNotifierHostRegistered");
        if (sig) {
            dbus_connection_send(g_bus, sig, NULL);
            dbus_message_unref(sig);
        }
    }

    /* Connect system bus (or reuse session bus when CK_STATUS_SYSTEM_BUS=session) for NM SecretAgent & BlueZ Agent1 */
    const char *sys_override = getenv("CK_STATUS_SYSTEM_BUS");
    if (sys_override && strcmp(sys_override, "session") == 0) {
        g_sys_bus = g_bus;
        dbus_connection_ref(g_sys_bus);
    } else {
        DBusError es;
        dbus_error_init(&es);
        g_sys_bus = dbus_bus_get(DBUS_BUS_SYSTEM, &es);
        if (!g_sys_bus) {
            dbus_error_free(&es);
        } else {
            dbus_connection_set_exit_on_disconnect(g_sys_bus, FALSE);
            dbus_connection_add_filter(g_sys_bus, handle_dbus_message, NULL, NULL);
            dbus_bus_add_match(g_sys_bus, "type='signal',interface='org.freedesktop.DBus',member='NameOwnerChanged'", NULL);
        }
    }

    if (g_sys_bus) {
        register_nm_secret_agent(g_sys_bus);
        register_bluez_agent(g_sys_bus);
        dbus_connection_flush(g_sys_bus);
    }

    dbus_connection_flush(g_bus);
    return true;
}

void ck_status_dbus_step(void) {
    if (g_bus) {
        dbus_connection_read_write(g_bus, 0);
        while (dbus_connection_dispatch(g_bus) == DBUS_DISPATCH_DATA_REMAINS) {
            /* drain session bus */
        }
    }
    if (g_sys_bus && g_sys_bus != g_bus) {
        dbus_connection_read_write(g_sys_bus, 0);
        while (dbus_connection_dispatch(g_sys_bus) == DBUS_DISPATCH_DATA_REMAINS) {
            /* drain system bus */
        }
    }
}

int ck_status_dbus_get_fd(void) {
    if (!g_bus) return -1;
    int fd = -1;
    if (dbus_connection_get_unix_fd(g_bus, &fd)) return fd;
    return -1;
}

int ck_status_dbus_get_sys_fd(void) {
    if (!g_sys_bus || g_sys_bus == g_bus) return -1;
    int fd = -1;
    if (dbus_connection_get_unix_fd(g_sys_bus, &fd)) return fd;
    return -1;
}

void ck_status_dbus_sni_activate(const CkSniItem *item, int x, int y, int button) {
    if (!g_bus || !item || !item->bus_name[0]) return;
    const char *method = "Activate";
    if (button == 2) method = "SecondaryActivate";
    else if (button == 3) method = "ContextMenu";

    const char *ifaces[2] = {"org.kde.StatusNotifierItem", "org.freedesktop.StatusNotifierItem"};
    for (int i = 0; i < 2; ++i) {
        DBusMessage *m = dbus_message_new_method_call(item->bus_name, item->object_path, ifaces[i], method);
        if (!m) continue;
        dbus_int32_t dx = x, dy = y;
        dbus_message_append_args(m, DBUS_TYPE_INT32, &dx, DBUS_TYPE_INT32, &dy, DBUS_TYPE_INVALID);
        DBusError err;
        dbus_error_init(&err);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(g_bus, m, 300, &err);
        dbus_message_unref(m);
        if (rep) {
            dbus_message_unref(rep);
            break;
        }
        dbus_error_free(&err);
    }
}

bool ck_status_dbus_invoke_action(CkStatusModel *model, uint32_t id, const char *action_key) {
    if (!model || id == 0 || !action_key || !action_key[0]) return false;
    CkNotification *n = ck_status_model_find_notification(model, id);
    if (!n) return false;

    bool resident = n->resident;
    char key_copy[64];
    safe_str(key_copy, sizeof(key_copy), action_key);

    if (n->unread) {
        n->unread = false;
        if (model->unread_count > 0) model->unread_count--;
        ck_status_sync_unread_file(model);
    }

    bool emitted = false;
    if (g_bus) {
        DBusMessage *sig = dbus_message_new_signal(
            "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications",
            "ActionInvoked"
        );
        if (sig) {
            dbus_uint32_t did = id;
            const char *kptr = key_copy;
            dbus_message_append_args(sig,
                                     DBUS_TYPE_UINT32, &did,
                                     DBUS_TYPE_STRING, &kptr,
                                     DBUS_TYPE_INVALID);
            dbus_connection_send(g_bus, sig, NULL);
            dbus_message_unref(sig);
            emitted = true;
        }
        if (!resident) {
            DBusMessage *csig = dbus_message_new_signal(
                "/org/freedesktop/Notifications",
                "org.freedesktop.Notifications",
                "NotificationClosed"
            );
            if (csig) {
                dbus_uint32_t did = id;
                dbus_uint32_t reason = 2; /* dismissed by user */
                dbus_message_append_args(csig,
                                         DBUS_TYPE_UINT32, &did,
                                         DBUS_TYPE_UINT32, &reason,
                                         DBUS_TYPE_INVALID);
                dbus_connection_send(g_bus, csig, NULL);
                dbus_message_unref(csig);
            }
        }
        dbus_connection_flush(g_bus);
    }

    if (!resident) {
        ck_status_model_remove_notification(model, id);
    }
    if (g_on_changed) g_on_changed(g_userdata);
    return emitted || !g_bus;
}

void ck_status_dbus_raise_existing(const char *tab_name) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!conn) {
        dbus_error_free(&err);
        return;
    }
    DBusMessage *m = dbus_message_new_method_call(
        "org.ckcore.Status", "/org/ckcore/Status", "org.ckcore.Status", "RaiseTab"
    );
    if (m) {
        const char *t = (tab_name && tab_name[0]) ? tab_name : "overview";
        dbus_message_append_args(m, DBUS_TYPE_STRING, &t, DBUS_TYPE_INVALID);
        DBusMessage *rep = dbus_connection_send_with_reply_and_block(conn, m, 300, &err);
        dbus_message_unref(m);
        if (rep) dbus_message_unref(rep);
        else dbus_error_free(&err);
    }
    dbus_connection_unref(conn);
}

void ck_status_dbus_shutdown(CkStatusModel *model) {
    if (g_pending_secret_msg) ck_status_dbus_secret_reply(false, NULL);
    if (g_pending_bt_msg) ck_status_dbus_bt_agent_reply(false, NULL);
    if (model) {
        for (int i = 0; i < model->sni_count; ++i) {
            free_sni_item(&model->sni_items[i]);
        }
        model->sni_count = 0;
    }
    if (g_sys_bus) {
        if (g_sys_bus != g_bus) {
            dbus_connection_remove_filter(g_sys_bus, handle_dbus_message, NULL);
        }
        dbus_connection_unref(g_sys_bus);
        g_sys_bus = NULL;
    }
    if (g_bus) {
        dbus_connection_remove_filter(g_bus, handle_dbus_message, NULL);
        dbus_connection_unref(g_bus);
        g_bus = NULL;
    }
}
