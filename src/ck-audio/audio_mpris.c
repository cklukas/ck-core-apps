#define _POSIX_C_SOURCE 200809L

#include "audio_mpris.h"

#include <dbus/dbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MPRIS_BUS_NAME   "org.mpris.MediaPlayer2.ck_audio"
#define MPRIS_OBJ_PATH   "/org/mpris/MediaPlayer2"
#define IFACE_ROOT       "org.mpris.MediaPlayer2"
#define IFACE_PLAYER     "org.mpris.MediaPlayer2.Player"
#define IFACE_PROPS      "org.freedesktop.DBus.Properties"
#define IFACE_INTROSPECT "org.freedesktop.DBus.Introspectable"

struct CkAudioMpris {
    DBusConnection *conn;
    CkMprisCallbacks cbs;
    void *user;

    CkAudioLiveState state;
    int volume_percent;
    bool shuffle;
    CkRepeatMode repeat_mode;

    char prev_status[16];
    char prev_title[256];
};

static const char *playback_status_str(const CkAudioLiveState *st)
{
    if (!st || !st->playing) return "Stopped";
    return st->paused ? "Paused" : "Playing";
}

static const char *loop_status_str(CkRepeatMode m)
{
    switch (m) {
    case CK_REPEAT_ONE: return "Track";
    case CK_REPEAT_ALL: return "Playlist";
    default:            return "None";
    }
}

static void append_dict_string(DBusMessageIter *dict, const char *key, const char *val)
{
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &var);
    const char *s = val ? val : "";
    dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &s);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_str_array1(DBusMessageIter *dict, const char *key, const char *val)
{
    DBusMessageIter entry, var, arr;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "as", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
    if (val && val[0]) {
        dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &val);
    }
    dbus_message_iter_close_container(&var, &arr);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_dict_int64(DBusMessageIter *dict, const char *key, dbus_int64_t val)
{
    DBusMessageIter entry, var;
    dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
    dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "x", &var);
    dbus_message_iter_append_basic(&var, DBUS_TYPE_INT64, &val);
    dbus_message_iter_close_container(&entry, &var);
    dbus_message_iter_close_container(dict, &entry);
}

static void append_metadata_variant(DBusMessageIter *parent, const CkAudioMpris *m)
{
    DBusMessageIter var, dict;
    dbus_message_iter_open_container(parent, DBUS_TYPE_VARIANT, "a{sv}", &var);
    dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "{sv}", &dict);

    /* mpris:trackid */
    {
        DBusMessageIter entry, tv;
        const char *k = "mpris:trackid";
        const char *tid = "/org/ckcore/ck_audio/track/0";
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &k);
        dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "o", &tv);
        dbus_message_iter_append_basic(&tv, DBUS_TYPE_OBJECT_PATH, &tid);
        dbus_message_iter_close_container(&entry, &tv);
        dbus_message_iter_close_container(&dict, &entry);
    }

    const char *title = m->state.stream_title[0] ? m->state.stream_title : m->state.title;
    append_dict_string(&dict, "xesam:title", title);
    if (m->state.artist[0]) append_dict_str_array1(&dict, "xesam:artist", m->state.artist);
    if (m->state.album[0]) append_dict_string(&dict, "xesam:album", m->state.album);
    if (m->state.duration_us > 0) {
        append_dict_int64(&dict, "mpris:length", (dbus_int64_t)m->state.duration_us);
    }

    dbus_message_iter_close_container(&var, &dict);
    dbus_message_iter_close_container(parent, &var);
}

static bool append_player_property(DBusMessageIter *iter, const CkAudioMpris *m, const char *prop)
{
    DBusMessageIter var;
    if (strcmp(prop, "PlaybackStatus") == 0) {
        const char *s = playback_status_str(&m->state);
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &s);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "LoopStatus") == 0) {
        const char *s = loop_status_str(m->repeat_mode);
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &s);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "Shuffle") == 0) {
        dbus_bool_t b = m->shuffle ? TRUE : FALSE;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "Volume") == 0) {
        double v = (double)m->volume_percent / 100.0;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "d", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_DOUBLE, &v);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "Rate") == 0 || strcmp(prop, "MinimumRate") == 0 || strcmp(prop, "MaximumRate") == 0) {
        double r = 1.0;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "d", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_DOUBLE, &r);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "Position") == 0) {
        dbus_int64_t pos = (dbus_int64_t)m->state.position_us;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "x", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_INT64, &pos);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "Metadata") == 0) {
        append_metadata_variant(iter, m);
        return true;
    }
    if (strcmp(prop, "CanGoNext") == 0 || strcmp(prop, "CanGoPrevious") == 0 ||
        strcmp(prop, "CanPlay") == 0 || strcmp(prop, "CanPause") == 0 ||
        strcmp(prop, "CanControl") == 0) {
        dbus_bool_t b = TRUE;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "CanSeek") == 0) {
        dbus_bool_t b = (m->state.has_track && !m->state.is_stream) ? TRUE : FALSE;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    return false;
}

static bool append_root_property(DBusMessageIter *iter, const char *prop)
{
    DBusMessageIter var;
    if (strcmp(prop, "CanQuit") == 0 || strcmp(prop, "CanRaise") == 0) {
        dbus_bool_t b = TRUE;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "HasTrackList") == 0 || strcmp(prop, "CanSetFullscreen") == 0) {
        dbus_bool_t b = FALSE;
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "b", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_BOOLEAN, &b);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "Identity") == 0) {
        const char *s = "CK Core Audio Player";
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &s);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "DesktopEntry") == 0) {
        const char *s = "ck-audio";
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "s", &var);
        dbus_message_iter_append_basic(&var, DBUS_TYPE_STRING, &s);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "SupportedUriSchemes") == 0) {
        DBusMessageIter arr;
        const char *schemes[] = { "file", "http", "https" };
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "as", &var);
        dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
        for (size_t i = 0; i < 3; ++i) dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &schemes[i]);
        dbus_message_iter_close_container(&var, &arr);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    if (strcmp(prop, "SupportedMimeTypes") == 0) {
        DBusMessageIter arr;
        const char *mimes[] = { "audio/mpeg", "audio/flac", "audio/ogg", "audio/wav", "audio/midi" };
        dbus_message_iter_open_container(iter, DBUS_TYPE_VARIANT, "as", &var);
        dbus_message_iter_open_container(&var, DBUS_TYPE_ARRAY, "s", &arr);
        for (size_t i = 0; i < 5; ++i) dbus_message_iter_append_basic(&arr, DBUS_TYPE_STRING, &mimes[i]);
        dbus_message_iter_close_container(&var, &arr);
        dbus_message_iter_close_container(iter, &var);
        return true;
    }
    return false;
}

static DBusHandlerResult mpris_message_handler(DBusConnection *conn, DBusMessage *msg, void *data)
{
    CkAudioMpris *m = (CkAudioMpris *)data;
    if (!m || !msg) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;

    if (dbus_message_is_method_call(msg, IFACE_INTROSPECT, "Introspect")) {
        static const char *xml =
            "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\" "
            "\"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
            "<node>\n"
            "  <interface name=\"org.freedesktop.DBus.Properties\">\n"
            "    <method name=\"Get\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"prop\" type=\"s\" direction=\"in\"/><arg name=\"val\" type=\"v\" direction=\"out\"/></method>\n"
            "    <method name=\"Set\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"prop\" type=\"s\" direction=\"in\"/><arg name=\"val\" type=\"v\" direction=\"in\"/></method>\n"
            "    <method name=\"GetAll\"><arg name=\"iface\" type=\"s\" direction=\"in\"/><arg name=\"props\" type=\"a{sv}\" direction=\"out\"/></method>\n"
            "  </interface>\n"
            "  <interface name=\"org.mpris.MediaPlayer2\">\n"
            "    <method name=\"Raise\"/><method name=\"Quit\"/>\n"
            "  </interface>\n"
            "  <interface name=\"org.mpris.MediaPlayer2.Player\">\n"
            "    <method name=\"Next\"/><method name=\"Previous\"/><method name=\"Pause\"/>\n"
            "    <method name=\"PlayPause\"/><method name=\"Stop\"/><method name=\"Play\"/>\n"
            "    <method name=\"Seek\"><arg name=\"Offset\" type=\"x\" direction=\"in\"/></method>\n"
            "  </interface>\n"
            "</node>\n";
        DBusMessage *reply = dbus_message_new_method_return(msg);
        if (reply) {
            dbus_message_append_args(reply, DBUS_TYPE_STRING, &xml, DBUS_TYPE_INVALID);
            dbus_connection_send(conn, reply, NULL);
            dbus_message_unref(reply);
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    if (dbus_message_is_method_call(msg, IFACE_ROOT, "Raise")) {
        if (m->cbs.on_raise) m->cbs.on_raise(m->user);
        DBusMessage *r = dbus_message_new_method_return(msg);
        if (r) { dbus_connection_send(conn, r, NULL); dbus_message_unref(r); }
        return DBUS_HANDLER_RESULT_HANDLED;
    }
    if (dbus_message_is_method_call(msg, IFACE_ROOT, "Quit")) {
        DBusMessage *r = dbus_message_new_method_return(msg);
        if (r) { dbus_connection_send(conn, r, NULL); dbus_message_unref(r); dbus_connection_flush(conn); }
        if (m->cbs.on_quit) m->cbs.on_quit(m->user);
        return DBUS_HANDLER_RESULT_HANDLED;
    }

    if (dbus_message_is_method_call(msg, IFACE_PLAYER, "Play")) {
        if (m->cbs.on_play) m->cbs.on_play(m->user);
    } else if (dbus_message_is_method_call(msg, IFACE_PLAYER, "Pause")) {
        if (m->cbs.on_pause) m->cbs.on_pause(m->user);
    } else if (dbus_message_is_method_call(msg, IFACE_PLAYER, "PlayPause")) {
        if (m->cbs.on_play_pause) m->cbs.on_play_pause(m->user);
    } else if (dbus_message_is_method_call(msg, IFACE_PLAYER, "Stop")) {
        if (m->cbs.on_stop) m->cbs.on_stop(m->user);
    } else if (dbus_message_is_method_call(msg, IFACE_PLAYER, "Next")) {
        if (m->cbs.on_next) m->cbs.on_next(m->user);
    } else if (dbus_message_is_method_call(msg, IFACE_PLAYER, "Previous")) {
        if (m->cbs.on_prev) m->cbs.on_prev(m->user);
    } else if (dbus_message_is_method_call(msg, IFACE_PLAYER, "Seek")) {
        dbus_int64_t offset = 0;
        if (dbus_message_get_args(msg, NULL, DBUS_TYPE_INT64, &offset, DBUS_TYPE_INVALID)) {
            if (m->cbs.on_seek_delta_us) m->cbs.on_seek_delta_us((int64_t)offset, m->user);
        }
    } else if (dbus_message_is_method_call(msg, IFACE_PROPS, "Get")) {
        const char *iface = NULL, *prop = NULL;
        if (dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &iface, DBUS_TYPE_STRING, &prop, DBUS_TYPE_INVALID)) {
            DBusMessage *reply = dbus_message_new_method_return(msg);
            if (reply) {
                DBusMessageIter iter;
                dbus_message_iter_init_append(reply, &iter);
                bool ok = false;
                if (strcmp(iface, IFACE_PLAYER) == 0) ok = append_player_property(&iter, m, prop);
                else if (strcmp(iface, IFACE_ROOT) == 0) ok = append_root_property(&iter, prop);
                if (!ok) {
                    dbus_message_unref(reply);
                    reply = dbus_message_new_error(msg, DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown property");
                }
                if (reply) {
                    dbus_connection_send(conn, reply, NULL);
                    dbus_message_unref(reply);
                }
            }
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    } else if (dbus_message_is_method_call(msg, IFACE_PROPS, "Set")) {
        DBusMessageIter iter, var;
        const char *iface = NULL, *prop = NULL;
        if (dbus_message_iter_init(msg, &iter) &&
            dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_STRING) {
            dbus_message_iter_get_basic(&iter, &iface);
            if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_STRING) {
                dbus_message_iter_get_basic(&iter, &prop);
                if (dbus_message_iter_next(&iter) && dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_VARIANT &&
                    strcmp(iface, IFACE_PLAYER) == 0) {
                    dbus_message_iter_recurse(&iter, &var);
                    if (strcmp(prop, "Volume") == 0 && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_DOUBLE) {
                        double v = 0.0;
                        dbus_message_iter_get_basic(&var, &v);
                        int pct = (int)(v * 100.0 + 0.5);
                        if (pct < 0) pct = 0;
                        if (pct > 100) pct = 100;
                        if (m->cbs.on_set_volume) m->cbs.on_set_volume(pct, m->user);
                    } else if (strcmp(prop, "Shuffle") == 0 && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_BOOLEAN) {
                        dbus_bool_t b = FALSE;
                        dbus_message_iter_get_basic(&var, &b);
                        if (m->cbs.on_set_shuffle) m->cbs.on_set_shuffle(b ? true : false, m->user);
                    } else if (strcmp(prop, "LoopStatus") == 0 && dbus_message_iter_get_arg_type(&var) == DBUS_TYPE_STRING) {
                        const char *ls = NULL;
                        dbus_message_iter_get_basic(&var, &ls);
                        CkRepeatMode rm = CK_REPEAT_OFF;
                        if (ls && strcmp(ls, "Track") == 0) rm = CK_REPEAT_ONE;
                        else if (ls && strcmp(ls, "Playlist") == 0) rm = CK_REPEAT_ALL;
                        if (m->cbs.on_set_repeat) m->cbs.on_set_repeat(rm, m->user);
                    }
                }
            }
        }
        DBusMessage *r = dbus_message_new_method_return(msg);
        if (r) { dbus_connection_send(conn, r, NULL); dbus_message_unref(r); }
        return DBUS_HANDLER_RESULT_HANDLED;
    } else if (dbus_message_is_method_call(msg, IFACE_PROPS, "GetAll")) {
        const char *iface = NULL;
        if (dbus_message_get_args(msg, NULL, DBUS_TYPE_STRING, &iface, DBUS_TYPE_INVALID)) {
            DBusMessage *reply = dbus_message_new_method_return(msg);
            if (reply) {
                DBusMessageIter iter, dict;
                dbus_message_iter_init_append(reply, &iter);
                dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);
                if (strcmp(iface, IFACE_PLAYER) == 0) {
                    const char *props[] = {
                        "PlaybackStatus", "LoopStatus", "Shuffle", "Volume",
                        "Position", "Metadata", "CanGoNext", "CanGoPrevious",
                        "CanPlay", "CanPause", "CanSeek", "CanControl", "Rate", NULL
                    };
                    for (int i = 0; props[i]; ++i) {
                        DBusMessageIter entry;
                        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
                        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &props[i]);
                        append_player_property(&entry, m, props[i]);
                        dbus_message_iter_close_container(&dict, &entry);
                    }
                } else if (strcmp(iface, IFACE_ROOT) == 0) {
                    const char *props[] = {
                        "CanQuit", "CanRaise", "HasTrackList", "Identity",
                        "DesktopEntry", "SupportedUriSchemes", "SupportedMimeTypes", NULL
                    };
                    for (int i = 0; props[i]; ++i) {
                        DBusMessageIter entry;
                        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
                        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &props[i]);
                        append_root_property(&entry, props[i]);
                        dbus_message_iter_close_container(&dict, &entry);
                    }
                }
                dbus_message_iter_close_container(&iter, &dict);
                dbus_connection_send(conn, reply, NULL);
                dbus_message_unref(reply);
            }
        }
        return DBUS_HANDLER_RESULT_HANDLED;
    } else {
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }

    DBusMessage *r = dbus_message_new_method_return(msg);
    if (r) {
        dbus_connection_send(conn, r, NULL);
        dbus_message_unref(r);
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}

static const DBusObjectPathVTable g_vtable = {
    .unregister_function = NULL,
    .message_function = mpris_message_handler
};

CkAudioMpris *ck_audio_mpris_create(const CkMprisCallbacks *cbs, void *user)
{
    CkAudioMpris *m = (CkAudioMpris *)calloc(1, sizeof(CkAudioMpris));
    if (!m) return NULL;
    if (cbs) m->cbs = *cbs;
    m->user = user;
    m->volume_percent = 85;

    DBusError err;
    dbus_error_init(&err);
    m->conn = dbus_bus_get_private(DBUS_BUS_SESSION, &err);
    if (dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        m->conn = NULL;
        return m;
    }
    if (m->conn) {
        dbus_connection_set_exit_on_disconnect(m->conn, FALSE);
        dbus_bus_request_name(m->conn, MPRIS_BUS_NAME, DBUS_NAME_FLAG_DO_NOT_QUEUE, &err);
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
        dbus_connection_register_object_path(m->conn, MPRIS_OBJ_PATH, &g_vtable, m);
    }
    return m;
}

void ck_audio_mpris_destroy(CkAudioMpris *mpris)
{
    if (!mpris) return;
    if (mpris->conn) {
        dbus_connection_unregister_object_path(mpris->conn, MPRIS_OBJ_PATH);
        dbus_connection_close(mpris->conn);
        dbus_connection_unref(mpris->conn);
        mpris->conn = NULL;
    }
    free(mpris);
}

static void emit_properties_changed(CkAudioMpris *m)
{
    if (!m || !m->conn) return;
    DBusMessage *sig = dbus_message_new_signal(MPRIS_OBJ_PATH, IFACE_PROPS, "PropertiesChanged");
    if (!sig) return;

    DBusMessageIter iter, dict, inv;
    const char *iface = IFACE_PLAYER;
    dbus_message_iter_init_append(sig, &iter);
    dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &iface);
    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &dict);

    const char *props[2] = { "PlaybackStatus", "Metadata" };
    for (int i = 0; i < 2; ++i) {
        DBusMessageIter entry;
        dbus_message_iter_open_container(&dict, DBUS_TYPE_DICT_ENTRY, NULL, &entry);
        dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &props[i]);
        append_player_property(&entry, m, props[i]);
        dbus_message_iter_close_container(&dict, &entry);
    }
    dbus_message_iter_close_container(&iter, &dict);

    dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "s", &inv);
    dbus_message_iter_close_container(&iter, &inv);

    dbus_connection_send(m->conn, sig, NULL);
    dbus_message_unref(sig);
}

void ck_audio_mpris_update(CkAudioMpris *mpris,
                           const CkAudioLiveState *state,
                           int volume_percent,
                           bool shuffle,
                           CkRepeatMode repeat_mode)
{
    if (!mpris || !state) return;
    mpris->state = *state;
    mpris->volume_percent = volume_percent;
    mpris->shuffle = shuffle;
    mpris->repeat_mode = repeat_mode;

    const char *cur_status = playback_status_str(state);
    const char *cur_title = state->stream_title[0] ? state->stream_title : state->title;
    if (strcmp(cur_status, mpris->prev_status) != 0 ||
        strcmp(cur_title, mpris->prev_title) != 0) {
        snprintf(mpris->prev_status, sizeof(mpris->prev_status), "%s", cur_status);
        snprintf(mpris->prev_title, sizeof(mpris->prev_title), "%s", cur_title);
        emit_properties_changed(mpris);
    }
}

void ck_audio_mpris_poll(CkAudioMpris *mpris)
{
    if (!mpris || !mpris->conn) return;
    dbus_connection_read_write_dispatch(mpris->conn, 0);
}

bool ck_audio_mpris_is_connected(const CkAudioMpris *mpris)
{
    return mpris && mpris->conn != NULL;
}
