/*
 * ck-mixer.c - CK Core Volume Control & Audio Router (Motif)
 *
 * Native PipeWire / PulseAudio (libpulse) + ALSA (libasound) Motif mixer:
 *  - Output Devices (default sink routing, volume, mute, ports)
 *  - Input / Microphone (default mic routing, gain, mute, live LED peak meter)
 *  - Applications (per-app playback & capture volume, mute, live sink/source routing)
 *  - Cards & Profiles (Bluetooth A2DP vs HSP/HFP headset, Pro Audio, HDMI, Off)
 *  - ALSA Hardware (classic multi-column vertical ALSA element mixer)
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include <stdint.h>
#include <limits.h>
#include <unistd.h>
#include <poll.h>

#include <X11/Intrinsic.h>
#include <X11/StringDefs.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <Xm/Xm.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/RowColumn.h>
#include <Xm/ScrolledW.h>
#include <Xm/DrawingA.h>
#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/Scale.h>
#include <Xm/ToggleB.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/CascadeB.h>
#include <Xm/Notebook.h>
#include <Xm/DialogS.h>
#include <Xm/ComboBox.h>
#include <Xm/SeparatoG.h>
#include <Xm/Protocols.h>
#include <Dt/Session.h>
#include "../shared/dpi_utils.h"
#include <sys/stat.h>
#include <sys/types.h>

#include <alsa/asoundlib.h>

#include "ck-mixer-pulse.h"
#include "../shared/session_utils.h"
#include "../shared/config_utils.h"
#include "../shared/about_dialog.h"

/* -------------------------------------------------------------------------
 * Types
 * ------------------------------------------------------------------------- */

typedef enum {
    CK_MIXER_TAB_OUTPUTS = 0,
    CK_MIXER_TAB_INPUTS  = 1,
    CK_MIXER_TAB_STREAMS = 2,
    CK_MIXER_TAB_CARDS   = 3,
    CK_MIXER_TAB_ALSA    = 4,
    CK_MIXER_TAB_COUNT   = 5
} CkMixerTab;

typedef struct MixerControl {
    snd_mixer_elem_t *elem;
    char              name[64];
    long              vol_min;
    long              vol_max;
    bool              has_playback_volume;
    bool              has_playback_switch;
    bool              has_capture_volume;
    bool              has_capture_switch;
    bool              is_enum;
    bool              is_stereo;

    Widget            column_form;
    Widget            label_widget;
    Widget            value_label_widget;
    Widget            scale_widget;
    Widget            mute_toggle_widget;
    Widget            capture_toggle_widget;

    long              cur_playback_value;
    int               cur_mute_state;
} MixerControl;

typedef struct MixerDevice {
    char             display_name[128];
    char             alsa_name[64];
    snd_mixer_t     *handle;
    MixerControl    *controls;
    size_t           num_controls;
} MixerDevice;

typedef struct PulseDevRow {
    bool     is_input;
    int      slot_idx;
    uint32_t pa_index;
    uint8_t  channels;
    char     pa_name[128];

    Widget   frame;
    Widget   title_lbl;
    Widget   pct_lbl;
    Widget   scale;
    Widget   mute_toggle;
    Widget   default_btn;
    Widget   port_btn;
} PulseDevRow;

typedef struct PulseStreamRow {
    bool     is_capture;
    int      slot_idx;
    uint32_t pa_index;
    uint32_t device_index;
    uint8_t  channels;

    Widget   frame;
    Widget   title_lbl;
    Widget   route_lbl;
    Widget   pct_lbl;
    Widget   scale;
    Widget   mute_toggle;
    Widget   route_btn;
} PulseStreamRow;

typedef struct AppState {
    XtAppContext     app_context;
    Widget           top_level_shell;
    Widget           main_form;
    Widget           menubar;
    Widget           server_banner_lbl;
    Widget           tab_bar_rc;
    Widget           tab_buttons[CK_MIXER_TAB_COUNT];
    Widget           page_deck;
    Widget           tab_pages[CK_MIXER_TAB_COUNT];
    CkMixerTab       current_tab;
    bool             tab_explicit;

    /* PipeWire / PulseAudio backend */
    CkMixerPulse    *pulse;
    CkPulseState     pulse_state;
    XtInputId        pulse_input_id;
    bool             has_pulse_input;
    bool             updating_from_pulse;
    bool             include_monitors;
    bool             allow_overamp;
    Widget           dragging_scale;
    Widget           mon_toggle_item;
    Widget           overamp_toggle_item;

    /* Tab 0: Output Devices */
    Widget           out_empty_lbl;
    Widget           out_rows_rc;
    PulseDevRow      out_rows[CK_PULSE_MAX_DEVICES];

    /* Tab 1: Input / Microphone + Live Peak Meter */
    Widget           mic_meter_title_lbl;
    Widget           mic_meter_canvas;
    Widget           mic_meter_pct_lbl;
    GC               meter_gc;
    bool             has_meter_gc;
    Widget           in_empty_lbl;
    Widget           in_rows_rc;
    PulseDevRow      in_rows[CK_PULSE_MAX_DEVICES];

    /* Tab 2: Application Streams */
    Widget           stream_empty_lbl;
    Widget           stream_rows_rc;
    PulseStreamRow   stream_rows[CK_PULSE_MAX_STREAMS];
    Widget           route_popup;
    bool             route_popup_capture;
    uint32_t         route_popup_stream_idx;

    /* Tab 3: Cards & Profiles */
    Widget           card_summary_lbl;
    Widget           card_list;
    Widget           profile_list;
    Widget           apply_profile_btn;
    int              selected_card_pos;    /* 0-based */
    int              selected_profile_pos; /* 0-based */
    uint64_t         last_cards_gen;
    char             last_cards_sig[1024];

    /* Tab 4: Classic ALSA Hardware Mixer */
    Widget           top_bar_form;
    Widget           device_combo;
    Widget           top_separator;
    Widget           controls_container;
    Widget           alsa_empty_lbl;
    Widget           view_toggle;
    Widget           view_menu_pane;
    Widget           status_label;

    MixerDevice     *devices;
    size_t           num_devices;
    int              current_device_index;
    XtInputId       *mixer_input_ids;
    int              mixer_input_count;
    bool             updating_from_alsa;

    /* Session & config */
    SessionData     *session_data;
    char             exec_path[PATH_MAX];
    bool             show_device_combo;

    /* ALSA channel filters */
    char           **filter_names;
    int             *filter_visible;
    Widget          *filter_menu_items;
    size_t           filter_count;

    /* X11 state / test IPC atoms */
    Atom             atom_state;
    Atom             atom_ipc;
    Atom             atom_utf8;
} AppState;

static AppState *g_app = NULL;
static Dimension g_mute_control_height = 0;
static Widget    g_about_shell = NULL;

#define MIN_COLUMN_WIDTH     90
#define MIN_WINDOW_WIDTH    720
#define MIN_WINDOW_HEIGHT   460
#define VIEW_STATE_FILENAME "ck-mixer.view"

/* Forward declarations */
static void app_init_state(AppState *app);
static int  alsa_enumerate_devices(AppState *app);
static int  alsa_open_device(MixerDevice *dev);
static void alsa_close_device(MixerDevice *dev);
static int  alsa_build_controls_for_device(MixerDevice *dev);
static void alsa_refresh_device_controls(AppState *app, MixerDevice *dev);

static void ui_create_main_window(AppState *app, int *argc, char **argv);
static void ui_build_device_list(AppState *app);
static void ui_select_initial_device(AppState *app);
static void ui_rebuild_controls_for_current_device(AppState *app);
static void ui_register_wm_protocols(AppState *app);
static void update_device_combo_visibility(AppState *app, Boolean visible);
static void switch_to_tab(AppState *app, CkMixerTab tab);
static void sync_pulse_ui(AppState *app, bool peak_only);
static void draw_mic_peak_meter(AppState *app);
static void publish_window_state(AppState *app);

static void view_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data);
static void menu_close_cb(Widget w, XtPointer client_data, XtPointer call_data);
static int  filter_find_or_add(AppState *app, const char *name);
static void filter_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data);
static Boolean filter_is_visible(AppState *app, const char *name);
static void filter_make_key(const char *name, char *buf, size_t len);
static void show_about_dialog(AppState *app);
static void about_dialog_close_cb(Widget w, XtPointer client_data, XtPointer call_data);
static void about_dialog_destroy_cb(Widget w, XtPointer client_data, XtPointer call_data);
static void about_menu_cb(Widget w, XtPointer client_data, XtPointer call_data);

static void cb_device_selection(Widget w, XtPointer client_data, XtPointer call_data);
static void cb_scale_value_changed(Widget w, XtPointer client_data, XtPointer call_data);
static void cb_mute_toggled(Widget w, XtPointer client_data, XtPointer call_data);
static void cb_wm_delete(Widget w, XtPointer client_data, XtPointer call_data);
static void cb_wm_save(Widget w, XtPointer client_data, XtPointer call_data);
static void alsa_register_poll_descriptors(AppState *app);
static void cb_mixer_fd_input(XtPointer client_data, int *source, XtInputId *id);

static void app_set_status(AppState *app, const char *text);
static MixerDevice *app_get_current_device(AppState *app);
static int  volume_to_percent(const MixerControl *ctrl, long v);
static long percent_to_volume(const MixerControl *ctrl, int percent);
static void init_exec_path(AppState *app, const char *argv0);
static void load_view_state(AppState *app);
static void save_view_state(const AppState *app);

static void set_xm_label(Widget w, const char *text) {
    if (!w) return;
    XmString xs = XmStringCreateLocalized((char *)(text ? text : ""));
    XtVaSetValues(w, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void json_escape(const char *src, char *dst, size_t dst_sz) {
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

static CkMixerTab parse_tab_name(const char *s, bool *ok) {
    if (ok) *ok = true;
    if (!s) {
        if (ok) *ok = false;
        return CK_MIXER_TAB_OUTPUTS;
    }
    if (strcasecmp(s, "outputs") == 0 || strcasecmp(s, "output") == 0 || strcasecmp(s, "sinks") == 0)
        return CK_MIXER_TAB_OUTPUTS;
    if (strcasecmp(s, "inputs") == 0 || strcasecmp(s, "input") == 0 || strcasecmp(s, "mic") == 0 ||
        strcasecmp(s, "microphone") == 0)
        return CK_MIXER_TAB_INPUTS;
    if (strcasecmp(s, "streams") == 0 || strcasecmp(s, "apps") == 0 || strcasecmp(s, "applications") == 0)
        return CK_MIXER_TAB_STREAMS;
    if (strcasecmp(s, "cards") == 0 || strcasecmp(s, "profiles") == 0 || strcasecmp(s, "bluetooth") == 0)
        return CK_MIXER_TAB_CARDS;
    if (strcasecmp(s, "alsa") == 0 || strcasecmp(s, "hardware") == 0)
        return CK_MIXER_TAB_ALSA;
    if (ok) *ok = false;
    return CK_MIXER_TAB_OUTPUTS;
}

static const char *tab_slug(CkMixerTab t) {
    switch (t) {
        case CK_MIXER_TAB_OUTPUTS: return "outputs";
        case CK_MIXER_TAB_INPUTS:  return "inputs";
        case CK_MIXER_TAB_STREAMS: return "apps";
        case CK_MIXER_TAB_CARDS:   return "profiles";
        case CK_MIXER_TAB_ALSA:    return "alsa";
        default:                   return "outputs";
    }
}

static void format_state_json(const AppState *app, char *out, size_t out_sz) {
    if (!app || !out || out_sz == 0) return;
    const CkPulseState *ps = &app->pulse_state;
    char srv[256], dsink[256], dsrc[256], psrc[256];
    json_escape(ps->server_name, srv, sizeof(srv));
    json_escape(ps->default_sink_name, dsink, sizeof(dsink));
    json_escape(ps->default_source_name, dsrc, sizeof(dsrc));
    json_escape(ps->peak_source_name, psrc, sizeof(psrc));

    size_t off = 0;
    off += (size_t)snprintf(
        out + off, out_sz - off,
        "{\"tab\":\"%s\",\"pulse_connected\":%s,\"server\":\"%s\","
        "\"default_sink\":\"%s\",\"default_source\":\"%s\","
        "\"peak_source\":\"%s\",\"mic_peak_pct\":%d,\"alsa_devices\":%zu,\"sinks\":[",
        tab_slug(app->current_tab),
        ps->connected ? "true" : "false",
        srv, dsink, dsrc, psrc, ps->input_peak_pct, app->num_devices
    );

    for (int i = 0; i < ps->sink_count && off + 256 < out_sz; ++i) {
        char nm[256], desc[256], port[128];
        json_escape(ps->sinks[i].name, nm, sizeof(nm));
        json_escape(ps->sinks[i].description, desc, sizeof(desc));
        json_escape(ps->sinks[i].active_port, port, sizeof(port));
        off += (size_t)snprintf(
            out + off, out_sz - off,
            "%s{\"index\":%u,\"name\":\"%s\",\"desc\":\"%s\",\"vol\":%d,\"muted\":%s,\"default\":%s,\"port\":\"%s\"}",
            (i > 0) ? "," : "",
            ps->sinks[i].index, nm, desc, ps->sinks[i].volume_pct,
            ps->sinks[i].muted ? "true" : "false",
            ps->sinks[i].is_default ? "true" : "false",
            port
        );
    }
    off += (size_t)snprintf(out + off, out_sz - off, "],\"sources\":[");
    for (int i = 0; i < ps->source_count && off + 256 < out_sz; ++i) {
        char nm[256], desc[256], port[128];
        json_escape(ps->sources[i].name, nm, sizeof(nm));
        json_escape(ps->sources[i].description, desc, sizeof(desc));
        json_escape(ps->sources[i].active_port, port, sizeof(port));
        off += (size_t)snprintf(
            out + off, out_sz - off,
            "%s{\"index\":%u,\"name\":\"%s\",\"desc\":\"%s\",\"vol\":%d,\"muted\":%s,\"default\":%s,\"port\":\"%s\"}",
            (i > 0) ? "," : "",
            ps->sources[i].index, nm, desc, ps->sources[i].volume_pct,
            ps->sources[i].muted ? "true" : "false",
            ps->sources[i].is_default ? "true" : "false",
            port
        );
    }
    off += (size_t)snprintf(out + off, out_sz - off, "],\"sink_inputs\":[");
    for (int i = 0; i < ps->sink_input_count && off + 256 < out_sz; ++i) {
        char anm[256], mnm[256];
        json_escape(ps->sink_inputs[i].app_name, anm, sizeof(anm));
        json_escape(ps->sink_inputs[i].media_name, mnm, sizeof(mnm));
        off += (size_t)snprintf(
            out + off, out_sz - off,
            "%s{\"index\":%u,\"sink\":%u,\"app\":\"%s\",\"media\":\"%s\",\"vol\":%d,\"muted\":%s}",
            (i > 0) ? "," : "",
            ps->sink_inputs[i].index, ps->sink_inputs[i].device_index,
            anm, mnm, ps->sink_inputs[i].volume_pct,
            ps->sink_inputs[i].muted ? "true" : "false"
        );
    }
    off += (size_t)snprintf(out + off, out_sz - off, "],\"source_outputs\":[");
    for (int i = 0; i < ps->source_output_count && off + 256 < out_sz; ++i) {
        char anm[256];
        json_escape(ps->source_outputs[i].app_name, anm, sizeof(anm));
        off += (size_t)snprintf(
            out + off, out_sz - off,
            "%s{\"index\":%u,\"source\":%u,\"app\":\"%s\",\"vol\":%d,\"muted\":%s}",
            (i > 0) ? "," : "",
            ps->source_outputs[i].index, ps->source_outputs[i].device_index,
            anm, ps->source_outputs[i].volume_pct,
            ps->source_outputs[i].muted ? "true" : "false"
        );
    }
    off += (size_t)snprintf(out + off, out_sz - off, "],\"cards\":[");
    for (int i = 0; i < ps->card_count && off + 256 < out_sz; ++i) {
        char nm[256], desc[256], act[256];
        json_escape(ps->cards[i].name, nm, sizeof(nm));
        json_escape(ps->cards[i].description, desc, sizeof(desc));
        json_escape(ps->cards[i].active_profile, act, sizeof(act));
        off += (size_t)snprintf(
            out + off, out_sz - off,
            "%s{\"index\":%u,\"name\":\"%s\",\"desc\":\"%s\",\"bt\":%s,\"active_profile\":\"%s\",\"profile_count\":%d}",
            (i > 0) ? "," : "",
            ps->cards[i].index, nm, desc,
            ps->cards[i].is_bluetooth ? "true" : "false",
            act, ps->cards[i].profile_count
        );
    }
    snprintf(out + off, out_sz - off, "]}");
}

static void publish_window_state(AppState *app) {
    if (!app || !app->top_level_shell || !XtIsRealized(app->top_level_shell)) return;
    Display *dpy = XtDisplay(app->top_level_shell);
    Window win = XtWindow(app->top_level_shell);
    if (!dpy || !win) return;
    if (!app->atom_state) app->atom_state = XInternAtom(dpy, "_CK_MIXER_STATE", False);
    if (!app->atom_utf8) app->atom_utf8 = XInternAtom(dpy, "UTF8_STRING", False);

    char json[16384];
    format_state_json(app, json, sizeof(json));
    XChangeProperty(dpy, win, app->atom_state, app->atom_utf8, 8, PropModeReplace,
                    (const unsigned char *)json, (int)strlen(json));
    XFlush(dpy);
}

/* Normalize ALSA column widths */
static void normalize_column_layout(AppState *app, MixerDevice *dev) {
    if (!app || !dev || !app->controls_container) return;

    Dimension max_w = 0;
    for (size_t i = 0; i < dev->num_controls; ++i) {
        MixerControl *ctrl = &dev->controls[i];
        if (!ctrl->column_form) continue;
        Dimension label_w = 0, value_w = 0, mute_w = 0, scale_w = 24;

        XtVaGetValues(ctrl->label_widget, XmNwidth, &label_w, NULL);
        XtVaGetValues(ctrl->value_label_widget, XmNwidth, &value_w, NULL);
        if (ctrl->mute_toggle_widget) {
            XtVaGetValues(ctrl->mute_toggle_widget, XmNwidth, &mute_w, NULL);
        }
        XtVaGetValues(ctrl->scale_widget, XmNwidth, &scale_w, NULL);
        if (scale_w == 0) scale_w = 24;

        Dimension text_w = label_w;
        if (value_w > text_w) text_w = value_w;
        if (mute_w > text_w)  text_w = mute_w;

        Dimension candidate = text_w + 16;
        if (candidate < scale_w + 16) candidate = scale_w + 16;
        if (candidate < MIN_COLUMN_WIDTH) candidate = MIN_COLUMN_WIDTH;
        if (candidate > max_w) max_w = candidate;
    }

    for (size_t i = 0; i < dev->num_controls; ++i) {
        MixerControl *ctrl = &dev->controls[i];
        if (!ctrl->column_form) continue;
        XtVaSetValues(ctrl->column_form, XmNwidth, max_w, NULL);

        Dimension scale_w = 0;
        XtVaGetValues(ctrl->scale_widget, XmNwidth, &scale_w, NULL);
        if (scale_w == 0) scale_w = 24;
        Dimension pad = (max_w > scale_w) ? (max_w - scale_w) / 2 : 0;

        XtVaSetValues(ctrl->scale_widget,
                      XmNleftAttachment,  XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      XmNleftOffset,      pad,
                      XmNrightOffset,     pad,
                      NULL);

        if (ctrl->mute_toggle_widget) {
            Dimension mute_w = 0;
            XtVaGetValues(ctrl->mute_toggle_widget, XmNwidth, &mute_w, NULL);
            if (mute_w == 0) mute_w = scale_w;
            Dimension mpad = (max_w > mute_w) ? (max_w - mute_w) / 2 : pad;
            XtVaSetValues(ctrl->mute_toggle_widget,
                          XmNleftAttachment,  XmATTACH_FORM,
                          XmNrightAttachment, XmATTACH_FORM,
                          XmNleftOffset,      mpad,
                          XmNrightOffset,     mpad,
                          NULL);
        }
    }
}

/* -------------------------------------------------------------------------
 * PipeWire / PulseAudio UI Callbacks & Live Sync
 * ------------------------------------------------------------------------- */

static void cb_pulse_wakeup(XtPointer client_data, int *source, XtInputId *id) {
    (void)source;
    (void)id;
    AppState *app = (AppState *)client_data;
    if (!app || !app->pulse) return;

    uint64_t prev_gen = app->pulse_state.topology_gen;
    int prev_peak = app->pulse_state.input_peak_pct;
    ck_mixer_pulse_snapshot(app->pulse, &app->pulse_state);

    bool peak_only = (app->pulse_state.topology_gen == prev_gen &&
                      app->pulse_state.input_peak_pct != prev_peak);
    sync_pulse_ui(app, peak_only);
}

static void cb_dev_scale_drag(Widget w, XtPointer client_data, XtPointer call_data) {
    PulseDevRow *row = (PulseDevRow *)client_data;
    if (!g_app || !row || g_app->updating_from_pulse || !g_app->pulse) return;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    int pct = cbs ? cbs->value : 0;
    g_app->dragging_scale = (cbs && cbs->reason == XmCR_DRAG) ? w : NULL;

    char buf[24];
    snprintf(buf, sizeof(buf), "%d%%", pct);
    set_xm_label(row->pct_lbl, buf);

    if (row->is_input) {
        ck_mixer_pulse_set_source_volume(g_app->pulse, row->pa_index, row->channels, pct);
    } else {
        ck_mixer_pulse_set_sink_volume(g_app->pulse, row->pa_index, row->channels, pct);
    }
}

static void cb_dev_mute_toggle(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)call_data;
    PulseDevRow *row = (PulseDevRow *)client_data;
    if (!g_app || !row || g_app->updating_from_pulse || !g_app->pulse) return;
    Boolean muted = XmToggleButtonGetState(w);
    if (row->is_input) {
        ck_mixer_pulse_set_source_mute(g_app->pulse, row->pa_index, muted != False);
    } else {
        ck_mixer_pulse_set_sink_mute(g_app->pulse, row->pa_index, muted != False);
    }
}

static void cb_dev_set_default(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    PulseDevRow *row = (PulseDevRow *)client_data;
    if (!g_app || !row || !g_app->pulse || !row->pa_name[0]) return;
    if (row->is_input) {
        ck_mixer_pulse_set_default_source(g_app->pulse, row->pa_name);
        ck_mixer_pulse_set_peak_source(g_app->pulse, row->pa_name);
    } else {
        ck_mixer_pulse_set_default_sink(g_app->pulse, row->pa_name);
    }
}

static void cb_dev_cycle_port(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    PulseDevRow *row = (PulseDevRow *)client_data;
    if (!g_app || !row || !g_app->pulse) return;

    const CkPulseDevice *list = row->is_input ? g_app->pulse_state.sources : g_app->pulse_state.sinks;
    int count = row->is_input ? g_app->pulse_state.source_count : g_app->pulse_state.sink_count;
    for (int i = 0; i < count; ++i) {
        if (list[i].index == row->pa_index && list[i].port_count > 1) {
            int cur = 0;
            for (int k = 0; k < list[i].port_count; ++k) {
                if (strcmp(list[i].ports[k].name, list[i].active_port) == 0) {
                    cur = k;
                    break;
                }
            }
            int next = (cur + 1) % list[i].port_count;
            if (row->is_input) {
                ck_mixer_pulse_set_source_port(g_app->pulse, row->pa_index, list[i].ports[next].name);
            } else {
                ck_mixer_pulse_set_sink_port(g_app->pulse, row->pa_index, list[i].ports[next].name);
            }
            break;
        }
    }
}

static void cb_stream_scale_drag(Widget w, XtPointer client_data, XtPointer call_data) {
    PulseStreamRow *row = (PulseStreamRow *)client_data;
    if (!g_app || !row || g_app->updating_from_pulse || !g_app->pulse) return;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    int pct = cbs ? cbs->value : 0;
    g_app->dragging_scale = (cbs && cbs->reason == XmCR_DRAG) ? w : NULL;

    char buf[24];
    snprintf(buf, sizeof(buf), "%d%%", pct);
    set_xm_label(row->pct_lbl, buf);

    if (row->is_capture) {
        ck_mixer_pulse_set_source_output_volume(g_app->pulse, row->pa_index, row->channels, pct);
    } else {
        ck_mixer_pulse_set_sink_input_volume(g_app->pulse, row->pa_index, row->channels, pct);
    }
}

static void cb_stream_mute_toggle(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)call_data;
    PulseStreamRow *row = (PulseStreamRow *)client_data;
    if (!g_app || !row || g_app->updating_from_pulse || !g_app->pulse) return;
    Boolean muted = XmToggleButtonGetState(w);
    if (row->is_capture) {
        ck_mixer_pulse_set_source_output_mute(g_app->pulse, row->pa_index, muted != False);
    } else {
        ck_mixer_pulse_set_sink_input_mute(g_app->pulse, row->pa_index, muted != False);
    }
}

static void cb_stream_route_cycle(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    PulseStreamRow *row = (PulseStreamRow *)client_data;
    if (!g_app || !row || !g_app->pulse) return;

    const CkPulseDevice *devs = row->is_capture ? g_app->pulse_state.sources : g_app->pulse_state.sinks;
    int count = row->is_capture ? g_app->pulse_state.source_count : g_app->pulse_state.sink_count;
    if (count <= 1) return;

    int cur = 0;
    for (int i = 0; i < count; ++i) {
        if (devs[i].index == row->device_index) {
            cur = i;
            break;
        }
    }
    int next = (cur + 1) % count;
    if (row->is_capture) {
        ck_mixer_pulse_move_source_output(g_app->pulse, row->pa_index, devs[next].index);
    } else {
        ck_mixer_pulse_move_sink_input(g_app->pulse, row->pa_index, devs[next].index);
    }
}

static void populate_card_profiles_list(AppState *app) {
    if (!app || !app->profile_list) return;
    XmListDeleteAllItems(app->profile_list);

    const CkPulseState *ps = &app->pulse_state;
    if (ps->card_count <= 0) {
        XmString xs = XmStringCreateLocalized("(No PipeWire / PulseAudio cards detected)");
        XmListAddItemUnselected(app->profile_list, xs, 1);
        XmStringFree(xs);
        if (app->apply_profile_btn) XtSetSensitive(app->apply_profile_btn, False);
        return;
    }

    if (app->selected_card_pos < 0 || app->selected_card_pos >= ps->card_count) {
        app->selected_card_pos = 0;
    }
    const CkPulseCard *cd = &ps->cards[app->selected_card_pos];
    if (cd->profile_count <= 0) {
        XmString xs = XmStringCreateLocalized("(Card reports no switchable profiles)");
        XmListAddItemUnselected(app->profile_list, xs, 1);
        XmStringFree(xs);
        if (app->apply_profile_btn) XtSetSensitive(app->apply_profile_btn, False);
        return;
    }

    int active_pos = 0;
    for (int i = 0; i < cd->profile_count; ++i) {
        const CkPulseProfile *pr = &cd->profiles[i];
        bool is_act = (strcmp(pr->name, cd->active_profile) == 0);
        if (is_act) active_pos = i;
        char line[320];
        snprintf(line, sizeof(line), "%s%s  [%s]%s",
                 is_act ? "* " : "  ",
                 pr->description,
                 pr->name,
                 pr->available ? "" : " (unavailable)");
        XmString xs = XmStringCreateLocalized(line);
        XmListAddItemUnselected(app->profile_list, xs, i + 1);
        XmStringFree(xs);
    }
    app->selected_profile_pos = active_pos;
    XmListSelectPos(app->profile_list, active_pos + 1, False);
    if (app->apply_profile_btn) XtSetSensitive(app->apply_profile_btn, True);
}

static void cb_card_list_select(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    AppState *app = (AppState *)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (!app || !cbs || cbs->item_position < 1) return;
    int idx = cbs->item_position - 1;
    if (idx >= 0 && idx < app->pulse_state.card_count) {
        app->selected_card_pos = idx;
        populate_card_profiles_list(app);
    }
}

static void cb_apply_card_profile(Widget w, XtPointer client_data, XtPointer call_data);

static void cb_profile_list_select(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    AppState *app = (AppState *)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (!app || !cbs || cbs->item_position < 1) return;
    app->selected_profile_pos = cbs->item_position - 1;
    if (cbs->reason == XmCR_DEFAULT_ACTION) {
        cb_apply_card_profile(w, client_data, NULL);
    }
}

static void cb_apply_card_profile(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app || !app->pulse) return;
    const CkPulseState *ps = &app->pulse_state;
    if (app->selected_card_pos < 0 || app->selected_card_pos >= ps->card_count) return;
    const CkPulseCard *cd = &ps->cards[app->selected_card_pos];
    if (app->selected_profile_pos < 0 || app->selected_profile_pos >= cd->profile_count) return;
    ck_mixer_pulse_set_card_profile(app->pulse, cd->index, cd->profiles[app->selected_profile_pos].name);
}

static void draw_mic_peak_meter(AppState *app) {
    if (!app || !app->mic_meter_canvas || !XtIsRealized(app->mic_meter_canvas)) return;
    Display *dpy = XtDisplay(app->mic_meter_canvas);
    Window win = XtWindow(app->mic_meter_canvas);
    Dimension ww = 0, wh = 0;
    XtVaGetValues(app->mic_meter_canvas, XmNwidth, &ww, XmNheight, &wh, NULL);
    if (ww < 16 || wh < 8) return;

    if (!app->has_meter_gc) {
        XGCValues gcv;
        memset(&gcv, 0, sizeof(gcv));
        app->meter_gc = XCreateGC(dpy, win, 0, &gcv);
        app->has_meter_gc = true;
    }

    Colormap cmap = DefaultColormap(dpy, DefaultScreen(dpy));
    XColor c_bg = {0}, c_off = {0}, c_grn = {0}, c_amb = {0}, c_red = {0};
    XParseColor(dpy, cmap, "#1e2429", &c_bg);  XAllocColor(dpy, cmap, &c_bg);
    XParseColor(dpy, cmap, "#323c44", &c_off); XAllocColor(dpy, cmap, &c_off);
    XParseColor(dpy, cmap, "#38d67a", &c_grn); XAllocColor(dpy, cmap, &c_grn);
    XParseColor(dpy, cmap, "#f5b82e", &c_amb); XAllocColor(dpy, cmap, &c_amb);
    XParseColor(dpy, cmap, "#e84848", &c_red); XAllocColor(dpy, cmap, &c_red);

    XSetForeground(dpy, app->meter_gc, c_bg.pixel);
    XFillRectangle(dpy, win, app->meter_gc, 0, 0, ww, wh);

    int pct = app->pulse_state.input_peak_pct;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;

    int segs = 25;
    int pad = 4;
    int gap = 2;
    int inner_w = (int)ww - pad * 2;
    int seg_w = (inner_w - (segs - 1) * gap) / segs;
    if (seg_w < 2) seg_w = 2;
    int seg_h = (int)wh - pad * 2;
    if (seg_h < 4) seg_h = 4;

    for (int i = 0; i < segs; ++i) {
        int thresh = (i * 100) / segs + 2;
        if (pct >= thresh) {
            if (i >= 22) XSetForeground(dpy, app->meter_gc, c_red.pixel);
            else if (i >= 17) XSetForeground(dpy, app->meter_gc, c_amb.pixel);
            else XSetForeground(dpy, app->meter_gc, c_grn.pixel);
        } else {
            XSetForeground(dpy, app->meter_gc, c_off.pixel);
        }
        int sx = pad + i * (seg_w + gap);
        XFillRectangle(dpy, win, app->meter_gc, sx, pad, (unsigned int)seg_w, (unsigned int)seg_h);
    }

    char ptxt[32];
    snprintf(ptxt, sizeof(ptxt), "%3d%%", pct);
    set_xm_label(app->mic_meter_pct_lbl, ptxt);

    char mtitle[256];
    if (app->pulse_state.peak_source_name[0]) {
        const char *desc = app->pulse_state.peak_source_name;
        for (int i = 0; i < app->pulse_state.source_count; ++i) {
            if (strcmp(app->pulse_state.sources[i].name, app->pulse_state.peak_source_name) == 0) {
                desc = app->pulse_state.sources[i].description;
                break;
            }
        }
        snprintf(mtitle, sizeof(mtitle), "Live Input Level (%s):", desc);
    } else {
        snprintf(mtitle, sizeof(mtitle), "Live Input Level (no active microphone):");
    }
    set_xm_label(app->mic_meter_title_lbl, mtitle);
}

static void cb_mic_meter_expose(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    draw_mic_peak_meter((AppState *)client_data);
}

static const char *find_dev_desc(const CkPulseDevice *devs, int count, uint32_t idx, const char *fallback) {
    for (int i = 0; i < count; ++i) {
        if (devs[i].index == idx) return devs[i].description;
    }
    return fallback;
}

static void sync_dev_rows(
    AppState *app,
    PulseDevRow *rows,
    Widget empty_lbl,
    const CkPulseDevice *devs,
    int count,
    const char *empty_msg
) {
    if (empty_lbl) {
        set_xm_label(empty_lbl, empty_msg);
        if (count == 0) XtManageChild(empty_lbl);
        else XtUnmanageChild(empty_lbl);
    }

    int max_scale = app->allow_overamp ? 150 : 100;
    for (int i = 0; i < CK_PULSE_MAX_DEVICES; ++i) {
        PulseDevRow *r = &rows[i];
        if (!r->frame) continue;
        if (i >= count) {
            if (XtIsManaged(r->frame)) XtUnmanageChild(r->frame);
            continue;
        }

        const CkPulseDevice *d = &devs[i];
        r->pa_index = d->index;
        r->channels = d->channels ? d->channels : 2;
        snprintf(r->pa_name, sizeof(r->pa_name), "%s", d->name);

        char title[280];
        if (d->active_port[0]) {
            snprintf(title, sizeof(title), "%s%s%s  [Port: %s]",
                     d->is_default ? "* " : "",
                     d->description,
                     d->is_default ? " (Default)" : "",
                     d->active_port);
        } else {
            snprintf(title, sizeof(title), "%s%s%s",
                     d->is_default ? "* " : "",
                     d->description,
                     d->is_default ? " (Default)" : "");
        }
        set_xm_label(r->title_lbl, title);

        int eff_max = (d->volume_pct > max_scale) ? 150 : max_scale;
        int clamped_v = d->volume_pct > eff_max ? eff_max : d->volume_pct;
        if (clamped_v < 0) clamped_v = 0;

        if (app->dragging_scale != r->scale) {
            XtVaSetValues(r->scale, XmNmaximum, eff_max, XmNvalue, clamped_v, NULL);
            char pbuf[24];
            snprintf(pbuf, sizeof(pbuf), "%d%%", d->volume_pct);
            set_xm_label(r->pct_lbl, pbuf);
        }

        XmToggleButtonSetState(r->mute_toggle, d->muted ? True : False, False);
        set_xm_label(r->default_btn, d->is_default ? "Default" : "Set Default");
        XtSetSensitive(r->default_btn, d->is_default ? False : True);

        if (d->port_count > 1) {
            if (!XtIsManaged(r->port_btn)) XtManageChild(r->port_btn);
            XtVaSetValues(r->title_lbl,
                          XmNrightAttachment, XmATTACH_WIDGET,
                          XmNrightWidget, r->port_btn,
                          XmNrightOffset, 8,
                          NULL);
        } else {
            if (XtIsManaged(r->port_btn)) XtUnmanageChild(r->port_btn);
            XtVaSetValues(r->title_lbl,
                          XmNrightAttachment, XmATTACH_WIDGET,
                          XmNrightWidget, r->default_btn,
                          XmNrightOffset, 8,
                          NULL);
        }

        if (!XtIsManaged(r->frame)) XtManageChild(r->frame);
    }
}

static void sync_pulse_ui(AppState *app, bool peak_only) {
    if (!app) return;
    draw_mic_peak_meter(app);
    if (peak_only) {
        publish_window_state(app);
        return;
    }

    app->updating_from_pulse = true;
    const CkPulseState *ps = &app->pulse_state;

    char banner[384];
    if (ps->connected) {
        const char *def_out = ps->default_sink_name[0] ? ps->default_sink_name : "none";
        for (int i = 0; i < ps->sink_count; ++i) {
            if (ps->sinks[i].is_default) {
                def_out = ps->sinks[i].description;
                break;
            }
        }
        snprintf(banner, sizeof(banner),
                 "Audio Server: %s   |   Default Output: %s",
                 ps->server_name[0] ? ps->server_name : "PipeWire / PulseAudio",
                 def_out);
    } else if (app->num_devices > 0) {
        snprintf(banner, sizeof(banner),
                 "Audio Server: PipeWire / PulseAudio offline — using ALSA Hardware fallback (%zu card%s)",
                 app->num_devices, app->num_devices == 1 ? "" : "s");
    } else {
        snprintf(banner, sizeof(banner),
                 "Audio Server: No PipeWire / PulseAudio server or ALSA sound cards detected");
    }
    set_xm_label(app->server_banner_lbl, banner);

    sync_dev_rows(
        app, app->out_rows, app->out_empty_lbl, ps->sinks, ps->sink_count,
        ps->connected
            ? "(No output sinks currently available — check Cards & Profiles)"
            : "(PipeWire / PulseAudio server not connected — use ALSA Hardware tab if available)"
    );

    sync_dev_rows(
        app, app->in_rows, app->in_empty_lbl, ps->sources, ps->source_count,
        ps->connected
            ? "(No microphone input sources detected — enable Show Monitor Sources in View menu if needed)"
            : "(PipeWire / PulseAudio server not connected)"
    );

    /* Application Playback + Capture Streams */
    int total_streams = 0;
    int max_scale = app->allow_overamp ? 150 : 100;
    for (int i = 0; i < ps->sink_input_count && total_streams < CK_PULSE_MAX_STREAMS; ++i) {
        PulseStreamRow *r = &app->stream_rows[total_streams++];
        const CkPulseStream *st = &ps->sink_inputs[i];
        r->is_capture = false;
        r->pa_index = st->index;
        r->device_index = st->device_index;
        r->channels = st->channels ? st->channels : 2;

        char ttl[280];
        snprintf(ttl, sizeof(ttl), "[Playback] %s — %s", st->app_name, st->media_name);
        set_xm_label(r->title_lbl, ttl);

        char rt[200];
        snprintf(rt, sizeof(rt), "Output: %s",
                 find_dev_desc(ps->sinks, ps->sink_count, st->device_index, "Default Output"));
        set_xm_label(r->route_lbl, rt);

        int eff_max = (st->volume_pct > max_scale) ? 150 : max_scale;
        int cv = st->volume_pct > eff_max ? eff_max : st->volume_pct;
        if (app->dragging_scale != r->scale) {
            XtVaSetValues(r->scale, XmNmaximum, eff_max, XmNvalue, cv < 0 ? 0 : cv, NULL);
            char pbuf[24];
            snprintf(pbuf, sizeof(pbuf), "%d%%", st->volume_pct);
            set_xm_label(r->pct_lbl, pbuf);
        }
        XmToggleButtonSetState(r->mute_toggle, st->muted ? True : False, False);
        XtSetSensitive(r->route_btn, ps->sink_count > 1 ? True : False);
        if (!XtIsManaged(r->frame)) XtManageChild(r->frame);
    }

    for (int i = 0; i < ps->source_output_count && total_streams < CK_PULSE_MAX_STREAMS; ++i) {
        PulseStreamRow *r = &app->stream_rows[total_streams++];
        const CkPulseStream *st = &ps->source_outputs[i];
        r->is_capture = true;
        r->pa_index = st->index;
        r->device_index = st->device_index;
        r->channels = st->channels ? st->channels : 1;

        char ttl[280];
        snprintf(ttl, sizeof(ttl), "[Capture]  %s — %s", st->app_name, st->media_name);
        set_xm_label(r->title_lbl, ttl);

        char rt[200];
        snprintf(rt, sizeof(rt), "Input: %s",
                 find_dev_desc(ps->sources, ps->source_count, st->device_index, "Default Microphone"));
        set_xm_label(r->route_lbl, rt);

        int eff_max = (st->volume_pct > max_scale) ? 150 : max_scale;
        int cv = st->volume_pct > eff_max ? eff_max : st->volume_pct;
        if (app->dragging_scale != r->scale) {
            XtVaSetValues(r->scale, XmNmaximum, eff_max, XmNvalue, cv < 0 ? 0 : cv, NULL);
            char pbuf[24];
            snprintf(pbuf, sizeof(pbuf), "%d%%", st->volume_pct);
            set_xm_label(r->pct_lbl, pbuf);
        }
        XmToggleButtonSetState(r->mute_toggle, st->muted ? True : False, False);
        XtSetSensitive(r->route_btn, ps->source_count > 1 ? True : False);
        if (!XtIsManaged(r->frame)) XtManageChild(r->frame);
    }

    for (int i = total_streams; i < CK_PULSE_MAX_STREAMS; ++i) {
        if (app->stream_rows[i].frame && XtIsManaged(app->stream_rows[i].frame)) {
            XtUnmanageChild(app->stream_rows[i].frame);
        }
    }
    if (app->stream_empty_lbl) {
        if (total_streams == 0) XtManageChild(app->stream_empty_lbl);
        else XtUnmanageChild(app->stream_empty_lbl);
    }

    /* Cards & Profiles signature diff so selection stays stable */
    char sig[1024] = {0};
    size_t so = 0;
    for (int i = 0; i < ps->card_count && so + 160 < sizeof(sig); ++i) {
        so += (size_t)snprintf(sig + so, sizeof(sig) - so, "%u:%s:%s;",
                               ps->cards[i].index, ps->cards[i].name, ps->cards[i].active_profile);
    }
    if (strcmp(sig, app->last_cards_sig) != 0 || ps->card_count == 0) {
        snprintf(app->last_cards_sig, sizeof(app->last_cards_sig), "%s", sig);
        if (app->card_list) {
            XmListDeleteAllItems(app->card_list);
            if (ps->card_count == 0) {
                XmString xs = XmStringCreateLocalized("(No PipeWire / PulseAudio hardware or Bluetooth cards)");
                XmListAddItemUnselected(app->card_list, xs, 1);
                XmStringFree(xs);
            } else {
                if (app->selected_card_pos >= ps->card_count) app->selected_card_pos = 0;
                for (int i = 0; i < ps->card_count; ++i) {
                    const CkPulseCard *cd = &ps->cards[i];
                    char line[320];
                    snprintf(line, sizeof(line), "%s%s  —  Active: %s",
                             cd->is_bluetooth ? "[Bluetooth] " : "[Audio Card] ",
                             cd->description,
                             cd->active_profile[0] ? cd->active_profile : "none");
                    XmString xs = XmStringCreateLocalized(line);
                    XmListAddItemUnselected(app->card_list, xs, i + 1);
                    XmStringFree(xs);
                }
                XmListSelectPos(app->card_list, app->selected_card_pos + 1, False);
            }
            populate_card_profiles_list(app);
        }
    }

    app->updating_from_pulse = false;
    publish_window_state(app);
}

static void handle_ipc_command(AppState *app, const char *cmd) {
    if (!app || !cmd || !cmd[0]) return;
    if (strncmp(cmd, "tab:", 4) == 0) {
        bool ok = false;
        CkMixerTab t = parse_tab_name(cmd + 4, &ok);
        if (ok) switch_to_tab(app, t);
    } else if (strncmp(cmd, "set-default-sink:", 17) == 0 && app->pulse) {
        ck_mixer_pulse_set_default_sink(app->pulse, cmd + 17);
    } else if (strncmp(cmd, "set-default-source:", 19) == 0 && app->pulse) {
        ck_mixer_pulse_set_default_source(app->pulse, cmd + 19);
        ck_mixer_pulse_set_peak_source(app->pulse, cmd + 19);
    } else if (strncmp(cmd, "set-sink-vol:", 13) == 0 && app->pulse) {
        unsigned int idx = 0;
        int pct = 0;
        if (sscanf(cmd + 13, "%u:%d", &idx, &pct) == 2) {
            ck_mixer_pulse_set_sink_volume(app->pulse, idx, 2, pct);
        }
    } else if (strncmp(cmd, "set-sink-mute:", 14) == 0 && app->pulse) {
        unsigned int idx = 0;
        int m = 0;
        if (sscanf(cmd + 14, "%u:%d", &idx, &m) == 2) {
            ck_mixer_pulse_set_sink_mute(app->pulse, idx, m != 0);
        }
    } else if (strncmp(cmd, "set-source-vol:", 15) == 0 && app->pulse) {
        unsigned int idx = 0;
        int pct = 0;
        if (sscanf(cmd + 15, "%u:%d", &idx, &pct) == 2) {
            ck_mixer_pulse_set_source_volume(app->pulse, idx, 2, pct);
        }
    } else if (strncmp(cmd, "set-source-mute:", 16) == 0 && app->pulse) {
        unsigned int idx = 0;
        int m = 0;
        if (sscanf(cmd + 16, "%u:%d", &idx, &m) == 2) {
            ck_mixer_pulse_set_source_mute(app->pulse, idx, m != 0);
        }
    } else if (strncmp(cmd, "move-sink-input:", 16) == 0 && app->pulse) {
        unsigned int idx = 0, target = 0;
        if (sscanf(cmd + 16, "%u:%u", &idx, &target) == 2) {
            ck_mixer_pulse_move_sink_input(app->pulse, idx, target);
        }
    } else if (strncmp(cmd, "set-sink-input-vol:", 19) == 0 && app->pulse) {
        unsigned int idx = 0;
        int pct = 0;
        if (sscanf(cmd + 19, "%u:%d", &idx, &pct) == 2) {
            ck_mixer_pulse_set_sink_input_volume(app->pulse, idx, 2, pct);
        }
    } else if (strncmp(cmd, "set-card-profile:", 17) == 0 && app->pulse) {
        unsigned int idx = 0;
        char prof[128] = {0};
        if (sscanf(cmd + 17, "%u:%127s", &idx, prof) == 2) {
            ck_mixer_pulse_set_card_profile(app->pulse, idx, prof);
        }
    } else if (strcmp(cmd, "refresh") == 0 && app->pulse) {
        ck_mixer_pulse_refresh(app->pulse);
    }
}

static void toplevel_prop_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)cont;
    AppState *app = (AppState *)client_data;
    if (!app || !ev || ev->type != PropertyNotify) return;
    Display *dpy = XtDisplay(w);
    if (!app->atom_ipc) app->atom_ipc = XInternAtom(dpy, "_CK_MIXER_IPC", False);
    if (ev->xproperty.atom != app->atom_ipc || ev->xproperty.state != PropertyNewValue) return;

    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, rem = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(dpy, XtWindow(w), app->atom_ipc, 0, 1024, True, AnyPropertyType,
                           &actual, &fmt, &nitems, &rem, &data) == Success && data) {
        if (nitems > 0) {
            char cmd[1025];
            size_t cp = nitems < sizeof(cmd) - 1 ? (size_t)nitems : sizeof(cmd) - 1;
            memcpy(cmd, data, cp);
            cmd[cp] = '\0';
            handle_ipc_command(app, cmd);
        }
        XFree(data);
    }
}

/* -------------------------------------------------------------------------
 * main
 * ------------------------------------------------------------------------- */

int main(int argc, char **argv) {
    AppState app;
    app_init_state(&app);
    g_app = &app;

    bool dump_json = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--dump-json") == 0) {
            dump_json = true;
            for (int j = i; j < argc - 1; ++j) argv[j] = argv[j + 1];
            argc--;
            i--;
        } else if (strcmp(argv[i], "--tab") == 0 && i + 1 < argc) {
            bool ok = false;
            CkMixerTab t = parse_tab_name(argv[i + 1], &ok);
            if (ok) {
                app.current_tab = t;
                app.tab_explicit = true;
            }
            for (int j = i; j < argc - 2; ++j) argv[j] = argv[j + 2];
            argc -= 2;
            i--;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: ck-mixer [--tab outputs|inputs|apps|profiles|alsa] [--dump-json] [-session <id>]\n");
            return 0;
        }
    }

    /* Enumerate ALSA hardware devices (unless disabled by CK_MIXER_NO_ALSA=1) */
    const char *no_alsa = getenv("CK_MIXER_NO_ALSA");
    if (!no_alsa || strcmp(no_alsa, "1") != 0) {
        (void)alsa_enumerate_devices(&app);
    }

    /* Start PipeWire / PulseAudio backend */
    app.pulse = ck_mixer_pulse_create(app.include_monitors);
    if (app.pulse) {
        ck_mixer_pulse_wait_ready(app.pulse, dump_json ? 1500 : 350);
        if (dump_json) {
            /* Allow one peak-meter cycle if a source is active */
            usleep(120000);
        }
        ck_mixer_pulse_snapshot(app.pulse, &app.pulse_state);
    }

    if (dump_json) {
        char json[16384];
        format_state_json(&app, json, sizeof(json));
        printf("%s\n", json);
        if (app.pulse) ck_mixer_pulse_destroy(app.pulse);
        free(app.devices);
        return 0;
    }

    char *session_id = session_parse_argument(&argc, argv);
    app.session_data = session_data_create(session_id);
    free(session_id);
    init_exec_path(&app, argv[0]);
    load_view_state(&app);

    if (!app.tab_explicit && !app.pulse_state.connected && app.num_devices > 0) {
        app.current_tab = CK_MIXER_TAB_ALSA;
    }

    ui_create_main_window(&app, &argc, argv);
    ui_build_device_list(&app);
    ui_select_initial_device(&app);
    alsa_register_poll_descriptors(&app);

    if (app.pulse) {
        int pfd = ck_mixer_pulse_get_wakeup_fd(app.pulse);
        if (pfd >= 0) {
            app.pulse_input_id = XtAppAddInput(
                app.app_context, pfd, (XtPointer)XtInputReadMask, cb_pulse_wakeup, (XtPointer)&app
            );
            app.has_pulse_input = true;
        }
    }

    XtRealizeWidget(app.top_level_shell);
    XtAddEventHandler(app.top_level_shell, PropertyChangeMask, False, toplevel_prop_eh, (XtPointer)&app);
    sync_pulse_ui(&app, false);

    XtAppMainLoop(app.app_context);

    if (app.has_pulse_input) {
        XtRemoveInput(app.pulse_input_id);
    }
    if (app.pulse) {
        ck_mixer_pulse_destroy(app.pulse);
    }
    for (size_t i = 0; i < app.num_devices; ++i) {
        alsa_close_device(&app.devices[i]);
        free(app.devices[i].controls);
    }
    free(app.devices);
    free(app.mixer_input_ids);
    return EXIT_SUCCESS;
}

/* -------------------------------------------------------------------------
 * App state & config
 * ------------------------------------------------------------------------- */

static void app_init_state(AppState *app) {
    memset(app, 0, sizeof(*app));
    app->current_device_index = -1;
    app->show_device_combo = true;
    app->current_tab = CK_MIXER_TAB_OUTPUTS;
}

static void init_exec_path(AppState *app, const char *argv0) {
    if (!app) return;
    memset(app->exec_path, 0, sizeof(app->exec_path));
    ssize_t len = readlink("/proc/self/exe", app->exec_path, sizeof(app->exec_path) - 1);
    if (len > 0) {
        app->exec_path[len] = '\0';
        return;
    }
    if (argv0 && argv0[0]) {
        snprintf(app->exec_path, sizeof(app->exec_path), "%s", argv0);
    }
}

static void load_view_state(AppState *app) {
    if (!app) return;
    int val = config_read_int_map(VIEW_STATE_FILENAME, "show_device_combo", 1);
    app->show_device_combo = (val != 0);
    app->allow_overamp = (config_read_int_map(VIEW_STATE_FILENAME, "allow_overamp", 0) != 0);
}

static void save_view_state(const AppState *app) {
    if (!app) return;
    config_write_int_map(VIEW_STATE_FILENAME, "show_device_combo", app->show_device_combo ? 1 : 0);
    config_write_int_map(VIEW_STATE_FILENAME, "allow_overamp", app->allow_overamp ? 1 : 0);
}

/* -------------------------------------------------------------------------
 * ALSA device & controls
 * ------------------------------------------------------------------------- */

static int alsa_enumerate_devices(AppState *app) {
    void **hints = NULL;
    int err = snd_device_name_hint(-1, "ctl", &hints);
    if (err < 0) {
        app->devices = NULL;
        app->num_devices = 0;
        return 0;
    }

    int max_devices = 0;
    for (void **p = hints; *p != NULL; ++p) max_devices++;
    if (max_devices == 0) {
        snd_device_name_free_hint(hints);
        app->devices = NULL;
        app->num_devices = 0;
        return 0;
    }

    app->devices = (MixerDevice *)calloc((size_t)max_devices, sizeof(MixerDevice));
    if (!app->devices) {
        snd_device_name_free_hint(hints);
        app->num_devices = 0;
        return 0;
    }

    app->num_devices = 0;
    for (void **p = hints; *p != NULL; ++p) {
        char *name = snd_device_name_get_hint(*p, "NAME");
        char *desc = snd_device_name_get_hint(*p, "DESC");
        char *ioid = snd_device_name_get_hint(*p, "IOID");

        if (!name || strcmp(name, "null") == 0) {
            free(name);
            free(desc);
            free(ioid);
            continue;
        }

        MixerDevice *dev = &app->devices[app->num_devices];
        memset(dev, 0, sizeof(*dev));
        snprintf(dev->alsa_name, sizeof(dev->alsa_name), "%s", name);
        if (desc && desc[0] != '\0') {
            char *nl = strchr(desc, '\n');
            if (nl) *nl = '\0';
            snprintf(dev->display_name, sizeof(dev->display_name), "%s (%s)", name, desc);
        } else {
            snprintf(dev->display_name, sizeof(dev->display_name), "%s", name);
        }
        app->num_devices++;

        free(name);
        free(desc);
        free(ioid);
    }

    snd_device_name_free_hint(hints);
    if (app->num_devices == 0) {
        free(app->devices);
        app->devices = NULL;
    }
    return (int)app->num_devices;
}

static int alsa_open_device(MixerDevice *dev) {
    if (!dev) return -1;
    int err;
    if (dev->handle) {
        snd_mixer_close(dev->handle);
        dev->handle = NULL;
    }
    if ((err = snd_mixer_open(&dev->handle, 0)) < 0) return err;
    if ((err = snd_mixer_attach(dev->handle, dev->alsa_name)) < 0 ||
        (err = snd_mixer_selem_register(dev->handle, NULL, NULL)) < 0 ||
        (err = snd_mixer_load(dev->handle)) < 0) {
        snd_mixer_close(dev->handle);
        dev->handle = NULL;
        return err;
    }
    return alsa_build_controls_for_device(dev);
}

static void alsa_close_device(MixerDevice *dev) {
    if (!dev) return;
    if (dev->handle) {
        snd_mixer_close(dev->handle);
        dev->handle = NULL;
    }
}

static int alsa_build_controls_for_device(MixerDevice *dev) {
    if (!dev || !dev->handle) return -1;
    free(dev->controls);
    dev->controls = NULL;
    dev->num_controls = 0;

    size_t count = 0;
    for (snd_mixer_elem_t *elem = snd_mixer_first_elem(dev->handle);
         elem; elem = snd_mixer_elem_next(elem)) {
        if (snd_mixer_selem_is_active(elem) && snd_mixer_selem_has_playback_volume(elem)) {
            count++;
        }
    }
    if (count == 0) return 0;

    dev->controls = (MixerControl *)calloc(count, sizeof(MixerControl));
    if (!dev->controls) return -1;

    size_t idx = 0;
    for (snd_mixer_elem_t *elem = snd_mixer_first_elem(dev->handle);
         elem && idx < count; elem = snd_mixer_elem_next(elem)) {
        if (!snd_mixer_selem_is_active(elem) || !snd_mixer_selem_has_playback_volume(elem))
            continue;

        MixerControl *ctrl = &dev->controls[idx];
        memset(ctrl, 0, sizeof(*ctrl));
        ctrl->elem = elem;
        const char *name = snd_mixer_selem_get_name(elem);
        snprintf(ctrl->name, sizeof(ctrl->name), "%s", name ? name : "Unknown");
        snd_mixer_selem_get_playback_volume_range(elem, &ctrl->vol_min, &ctrl->vol_max);
        ctrl->has_playback_volume = true;
        ctrl->has_playback_switch = snd_mixer_selem_has_playback_switch(elem);
        ctrl->has_capture_volume  = snd_mixer_selem_has_capture_volume(elem);
        ctrl->has_capture_switch  = snd_mixer_selem_has_capture_switch(elem);
        ctrl->is_enum             = snd_mixer_selem_is_enumerated(elem);
        ctrl->is_stereo =
            snd_mixer_selem_has_playback_channel(elem, SND_MIXER_SCHN_FRONT_LEFT) &&
            snd_mixer_selem_has_playback_channel(elem, SND_MIXER_SCHN_FRONT_RIGHT);

        long v = 0;
        if (snd_mixer_selem_get_playback_volume(elem, SND_MIXER_SCHN_FRONT_LEFT, &v) >= 0) {
            ctrl->cur_playback_value = v;
        }
        int sw = 1;
        if (ctrl->has_playback_switch) {
            if (snd_mixer_selem_get_playback_switch(elem, SND_MIXER_SCHN_FRONT_LEFT, &sw) >= 0) {
                ctrl->cur_mute_state = sw;
            } else {
                ctrl->cur_mute_state = 1;
            }
        }
        idx++;
    }
    dev->num_controls = idx;
    return 0;
}

static void alsa_refresh_device_controls(AppState *app, MixerDevice *dev) {
    if (!app || !dev || !dev->controls || dev->num_controls == 0) return;
    app->updating_from_alsa = true;

    for (size_t i = 0; i < dev->num_controls; ++i) {
        MixerControl *ctrl = &dev->controls[i];
        if (!ctrl->elem) continue;
        long v = 0;
        if (snd_mixer_selem_get_playback_volume(ctrl->elem, SND_MIXER_SCHN_FRONT_LEFT, &v) >= 0) {
            ctrl->cur_playback_value = v;
            int percent = volume_to_percent(ctrl, v);
            if (ctrl->scale_widget) XmScaleSetValue(ctrl->scale_widget, percent);
            if (ctrl->value_label_widget) {
                char buf[16];
                snprintf(buf, sizeof(buf), "%d%%", percent);
                set_xm_label(ctrl->value_label_widget, buf);
            }
        }
        if (ctrl->has_playback_switch && ctrl->mute_toggle_widget) {
            int sw = 1;
            if (snd_mixer_selem_get_playback_switch(ctrl->elem, SND_MIXER_SCHN_FRONT_LEFT, &sw) >= 0) {
                ctrl->cur_mute_state = sw;
                XmToggleButtonSetState(ctrl->mute_toggle_widget, (sw == 0) ? True : False, False);
            }
        }
    }
    app->updating_from_alsa = false;
}

/* -------------------------------------------------------------------------
 * UI Construction
 * ------------------------------------------------------------------------- */

static void switch_to_tab(AppState *app, CkMixerTab tab) {
    if (!app || tab < 0 || tab >= CK_MIXER_TAB_COUNT) return;
    app->current_tab = tab;
    for (int i = 0; i < CK_MIXER_TAB_COUNT; ++i) {
        if (app->tab_pages[i]) {
            if (i == (int)tab) XtManageChild(app->tab_pages[i]);
            else XtUnmanageChild(app->tab_pages[i]);
        }
        if (app->tab_buttons[i]) {
            XmToggleButtonSetState(app->tab_buttons[i], (i == (int)tab) ? True : False, False);
        }
    }
    if (tab == CK_MIXER_TAB_INPUTS) {
        draw_mic_peak_meter(app);
    }
    publish_window_state(app);
}

static void cb_tab_toggle(Widget w, XtPointer client_data, XtPointer call_data) {
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && !cbs->set) {
        XmToggleButtonSetState(w, True, False);
        return;
    }
    if (g_app) switch_to_tab(g_app, (CkMixerTab)(intptr_t)client_data);
}

static void cb_toggle_monitors(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    app->include_monitors = (XmToggleButtonGetState(w) != False);
    if (app->pulse) ck_mixer_pulse_set_include_monitors(app->pulse, app->include_monitors);
}

static void cb_toggle_overamp(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    app->allow_overamp = (XmToggleButtonGetState(w) != False);
    save_view_state(app);
    sync_pulse_ui(app, false);
}

static void cb_refresh_pulse(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (app && app->pulse) ck_mixer_pulse_refresh(app->pulse);
}

static void build_pulse_dev_rows(Widget parent_rc, PulseDevRow *rows, bool is_input) {
    for (int i = 0; i < CK_PULSE_MAX_DEVICES; ++i) {
        PulseDevRow *r = &rows[i];
        memset(r, 0, sizeof(*r));
        r->is_input = is_input;
        r->slot_idx = i;

        r->frame = XtVaCreateWidget(
            "devRowFrame", xmFrameWidgetClass, parent_rc,
            XmNshadowType, XmSHADOW_ETCHED_IN,
            NULL
        );
        double row_scale = ck_dpi_get_widget_scale(parent_rc);
        Widget form = XtVaCreateManagedWidget(
            "devRowForm", xmFormWidgetClass, r->frame,
            XmNmarginWidth, ck_dpi_scale_dim(8, row_scale),
            XmNmarginHeight, ck_dpi_scale_dim(6, row_scale),
            XmNwidth, ck_dpi_scale_dim(650, row_scale),
            NULL
        );

        r->default_btn = XtVaCreateManagedWidget(
            "setDefaultBtn", xmPushButtonWidgetClass, form,
            XmNlabelString, XmStringCreateLocalized("Set Default"),
            XmNtopAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL
        );
        XtAddCallback(r->default_btn, XmNactivateCallback, cb_dev_set_default, (XtPointer)r);

        r->port_btn = XtVaCreateWidget(
            "switchPortBtn", xmPushButtonWidgetClass, form,
            XmNlabelString, XmStringCreateLocalized("Switch Port"),
            XmNtopAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, r->default_btn,
            XmNrightOffset, 6,
            NULL
        );
        XtAddCallback(r->port_btn, XmNactivateCallback, cb_dev_cycle_port, (XtPointer)r);

        r->title_lbl = XtVaCreateManagedWidget(
            "devTitle", xmLabelWidgetClass, form,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNtopAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, r->default_btn,
            XmNrightOffset, 96,
            NULL
        );

        r->mute_toggle = XtVaCreateManagedWidget(
            "devMute", xmToggleButtonWidgetClass, form,
            XmNlabelString, XmStringCreateLocalized("Mute"),
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, r->default_btn,
            XmNtopOffset, 6,
            XmNrightAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_FORM,
            NULL
        );
        XtAddCallback(r->mute_toggle, XmNvalueChangedCallback, cb_dev_mute_toggle, (XtPointer)r);

        r->pct_lbl = XtVaCreateManagedWidget(
            "devPct", xmLabelWidgetClass, form,
            XmNalignment, XmALIGNMENT_END,
            XmNwidth, 48,
            XmNrecomputeSize, False,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, r->default_btn,
            XmNtopOffset, 8,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, r->mute_toggle,
            XmNrightOffset, 8,
            NULL
        );

        r->scale = XtVaCreateManagedWidget(
            "devScale", xmScaleWidgetClass, form,
            XmNorientation, XmHORIZONTAL,
            XmNminimum, 0,
            XmNmaximum, 100,
            XmNvalue, 75,
            XmNshowValue, False,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, r->default_btn,
            XmNtopOffset, 6,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, r->pct_lbl,
            XmNrightOffset, 8,
            XmNbottomAttachment, XmATTACH_FORM,
            NULL
        );
        XtAddCallback(r->scale, XmNvalueChangedCallback, cb_dev_scale_drag, (XtPointer)r);
        XtAddCallback(r->scale, XmNdragCallback, cb_dev_scale_drag, (XtPointer)r);
    }
}

static void build_pulse_stream_rows(Widget parent_rc, PulseStreamRow *rows) {
    for (int i = 0; i < CK_PULSE_MAX_STREAMS; ++i) {
        PulseStreamRow *r = &rows[i];
        memset(r, 0, sizeof(*r));
        r->slot_idx = i;

        r->frame = XtVaCreateWidget(
            "streamRowFrame", xmFrameWidgetClass, parent_rc,
            XmNshadowType, XmSHADOW_ETCHED_IN,
            NULL
        );
        double row_scale = ck_dpi_get_widget_scale(parent_rc);
        Widget form = XtVaCreateManagedWidget(
            "streamRowForm", xmFormWidgetClass, r->frame,
            XmNmarginWidth, ck_dpi_scale_dim(8, row_scale),
            XmNmarginHeight, ck_dpi_scale_dim(6, row_scale),
            XmNwidth, ck_dpi_scale_dim(650, row_scale),
            NULL
        );

        r->route_btn = XtVaCreateManagedWidget(
            "switchDeviceBtn", xmPushButtonWidgetClass, form,
            XmNlabelString, XmStringCreateLocalized("Switch Device"),
            XmNtopAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL
        );
        XtAddCallback(r->route_btn, XmNactivateCallback, cb_stream_route_cycle, (XtPointer)r);

        r->route_lbl = XtVaCreateManagedWidget(
            "streamRoute", xmLabelWidgetClass, form,
            XmNalignment, XmALIGNMENT_END,
            XmNtopAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, r->route_btn,
            XmNrightOffset, 8,
            NULL
        );

        r->title_lbl = XtVaCreateManagedWidget(
            "streamTitle", xmLabelWidgetClass, form,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNtopAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, r->route_lbl,
            XmNrightOffset, 8,
            NULL
        );

        r->mute_toggle = XtVaCreateManagedWidget(
            "streamMute", xmToggleButtonWidgetClass, form,
            XmNlabelString, XmStringCreateLocalized("Mute"),
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, r->route_btn,
            XmNtopOffset, 6,
            XmNrightAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_FORM,
            NULL
        );
        XtAddCallback(r->mute_toggle, XmNvalueChangedCallback, cb_stream_mute_toggle, (XtPointer)r);

        r->pct_lbl = XtVaCreateManagedWidget(
            "streamPct", xmLabelWidgetClass, form,
            XmNalignment, XmALIGNMENT_END,
            XmNwidth, 48,
            XmNrecomputeSize, False,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, r->route_btn,
            XmNtopOffset, 8,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, r->mute_toggle,
            XmNrightOffset, 8,
            NULL
        );

        r->scale = XtVaCreateManagedWidget(
            "streamScale", xmScaleWidgetClass, form,
            XmNorientation, XmHORIZONTAL,
            XmNminimum, 0,
            XmNmaximum, 100,
            XmNvalue, 100,
            XmNshowValue, False,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, r->route_btn,
            XmNtopOffset, 6,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, r->pct_lbl,
            XmNrightOffset, 8,
            XmNbottomAttachment, XmATTACH_FORM,
            NULL
        );
        XtAddCallback(r->scale, XmNvalueChangedCallback, cb_stream_scale_drag, (XtPointer)r);
        XtAddCallback(r->scale, XmNdragCallback, cb_stream_scale_drag, (XtPointer)r);
    }
}

static void ui_create_main_window(AppState *app, int *argc, char **argv) {
    XtSetLanguageProc(NULL, NULL, NULL);

    app->top_level_shell = XtVaAppInitialize(
        &app->app_context, "CkMixer", NULL, 0, argc, argv, NULL, NULL
    );
    XtVaSetValues(app->top_level_shell,
                  XmNtitle, "Volume Control",
                  XmNiconName, "Volume",
                  NULL);

    if (app->session_data && session_load(app->top_level_shell, app->session_data)) {
        session_apply_geometry(app->top_level_shell, app->session_data, "x", "y", "w", "h");
        if (session_data_has(app->session_data, "show_device_combo")) {
            int saved_show = session_data_get_int(app->session_data, "show_device_combo", app->show_device_combo ? 1 : 0);
            app->show_device_combo = (saved_show != 0);
        }
    }

    double win_scale = ck_dpi_get_widget_scale(app->top_level_shell);
    app->main_form = XtVaCreateManagedWidget(
        "mainForm", xmFormWidgetClass, app->top_level_shell,
        XmNwidth, ck_dpi_scale_dim(MIN_WINDOW_WIDTH, win_scale),
        XmNheight, ck_dpi_scale_dim(MIN_WINDOW_HEIGHT, win_scale),
        NULL
    );

    /* Menu bar */
    Widget menubar = XmCreateMenuBar(app->main_form, "menubar", NULL, 0);
    XtManageChild(menubar);
    XtVaSetValues(menubar,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopAttachment, XmATTACH_FORM,
                  NULL);
    app->menubar = menubar;

    Widget window_pane = XmCreatePulldownMenu(menubar, "windowMenu", NULL, 0);
    XtVaCreateManagedWidget("windowCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, XmStringCreateLocalized("Window"),
                            XmNmnemonic, 'W',
                            XmNsubMenuId, window_pane, NULL);

    Widget refresh_item = XtVaCreateManagedWidget(
        "refreshItem", xmPushButtonWidgetClass, window_pane,
        XmNlabelString, XmStringCreateLocalized("Refresh Audio Devices"),
        NULL
    );
    XtAddCallback(refresh_item, XmNactivateCallback, cb_refresh_pulse, (XtPointer)app);
    XtVaCreateManagedWidget("winSep", xmSeparatorGadgetClass, window_pane, NULL);

    Widget close_item = XtVaCreateManagedWidget(
        "closeItem", xmPushButtonWidgetClass, window_pane,
        XmNlabelString, XmStringCreateLocalized("Close"),
        XmNaccelerator, "Alt<Key>F4",
        XmNacceleratorText, XmStringCreateLocalized("Alt+F4"),
        NULL
    );
    XtAddCallback(close_item, XmNactivateCallback, menu_close_cb, (XtPointer)app);

    Widget view_pane = XmCreatePulldownMenu(menubar, "viewMenu", NULL, 0);
    XtVaCreateManagedWidget("viewCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, XmStringCreateLocalized("View"),
                            XmNmnemonic, 'V',
                            XmNsubMenuId, view_pane, NULL);
    app->view_menu_pane = view_pane;

    app->overamp_toggle_item = XtVaCreateManagedWidget(
        "overampToggle", xmToggleButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Allow Over-Amplification (150%)"),
        XmNset, app->allow_overamp ? True : False,
        NULL
    );
    XtAddCallback(app->overamp_toggle_item, XmNvalueChangedCallback, cb_toggle_overamp, (XtPointer)app);

    app->mon_toggle_item = XtVaCreateManagedWidget(
        "monitorSourcesToggle", xmToggleButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Show Monitor Input Sources"),
        XmNset, app->include_monitors ? True : False,
        NULL
    );
    XtAddCallback(app->mon_toggle_item, XmNvalueChangedCallback, cb_toggle_monitors, (XtPointer)app);

    app->view_toggle = XtVaCreateManagedWidget(
        "showDeviceToggle", xmToggleButtonWidgetClass, view_pane,
        XmNlabelString, XmStringCreateLocalized("Show ALSA device selector"),
        XmNmnemonic, 'S',
        XmNset, app->show_device_combo ? True : False,
        NULL
    );
    XtAddCallback(app->view_toggle, XmNvalueChangedCallback, view_toggle_cb, (XtPointer)app);
    XtVaCreateManagedWidget("filterSeparator", xmSeparatorGadgetClass, view_pane, NULL);

    Widget help_pane = XmCreatePulldownMenu(menubar, "helpMenu", NULL, 0);
    Widget help_cascade = XtVaCreateManagedWidget(
        "helpCascade", xmCascadeButtonWidgetClass, menubar,
        XmNlabelString, XmStringCreateLocalized("Help"),
        XmNmnemonic, 'H',
        XmNsubMenuId, help_pane,
        NULL
    );
    XtVaSetValues(menubar, XmNmenuHelpWidget, help_cascade, NULL);
    Widget about_item = XtVaCreateManagedWidget(
        "aboutMixer", xmPushButtonWidgetClass, help_pane,
        XmNlabelString, XmStringCreateLocalized("About Mixer"),
        NULL
    );
    XtAddCallback(about_item, XmNactivateCallback, about_menu_cb, (XtPointer)app);

    /* Server status banner + Segmented Tab Bar */
    app->server_banner_lbl = XtVaCreateManagedWidget(
        "serverBanner", xmLabelWidgetClass, app->main_form,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, menubar,
        XmNtopOffset, 6,
        XmNleftAttachment, XmATTACH_FORM,
        XmNleftOffset, 10,
        XmNrightAttachment, XmATTACH_FORM,
        XmNrightOffset, 10,
        NULL
    );

    app->tab_bar_rc = XtVaCreateManagedWidget(
        "mixerTabBar", xmRowColumnWidgetClass, app->main_form,
        XmNorientation, XmHORIZONTAL,
        XmNpacking, XmPACK_TIGHT,
        XmNspacing, 4,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, app->server_banner_lbl,
        XmNtopOffset, 6,
        XmNleftAttachment, XmATTACH_FORM,
        XmNleftOffset, 10,
        NULL
    );

    const char *tab_titles[CK_MIXER_TAB_COUNT] = {
        "Outputs",
        "Input / Mic",
        "Applications",
        "Card Profiles",
        "ALSA Hardware"
    };
    for (int i = 0; i < CK_MIXER_TAB_COUNT; ++i) {
        XmString xs = XmStringCreateLocalized((char *)tab_titles[i]);
        app->tab_buttons[i] = XtVaCreateManagedWidget(
            "mixerTabBtn", xmToggleButtonWidgetClass, app->tab_bar_rc,
            XmNlabelString, xs,
            XmNindicatorOn, False,
            XmNshadowThickness, 2,
            XmNmarginWidth, 8,
            XmNmarginHeight, 4,
            NULL
        );
        XmStringFree(xs);
        XtAddCallback(app->tab_buttons[i], XmNvalueChangedCallback, cb_tab_toggle, (XtPointer)(intptr_t)i);
    }

    Widget deck_frame = XtVaCreateManagedWidget(
        "deckFrame", xmFrameWidgetClass, app->main_form,
        XmNshadowType, XmSHADOW_ETCHED_IN,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, app->tab_bar_rc,
        XmNtopOffset, 6,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNbottomOffset, 10,
        XmNleftAttachment, XmATTACH_FORM,
        XmNleftOffset, 10,
        XmNrightAttachment, XmATTACH_FORM,
        XmNrightOffset, 10,
        NULL
    );
    app->page_deck = XtVaCreateManagedWidget("pageDeck", xmFormWidgetClass, deck_frame, NULL);

    for (int i = 0; i < CK_MIXER_TAB_COUNT; ++i) {
        app->tab_pages[i] = XtVaCreateWidget(
            "mixerPage", xmFormWidgetClass, app->page_deck,
            XmNtopAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNmarginWidth, 10,
            XmNmarginHeight, 8,
            NULL
        );
    }

    /* --- Page 0: Output Devices --- */
    Widget p0 = app->tab_pages[CK_MIXER_TAB_OUTPUTS];
    Widget out_sw = XtVaCreateManagedWidget(
        "outScroll", xmScrolledWindowWidgetClass, p0,
        XmNscrollingPolicy, XmAUTOMATIC,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    app->out_rows_rc = XtVaCreateManagedWidget(
        "outRowsRC", xmRowColumnWidgetClass, out_sw,
        XmNorientation, XmVERTICAL,
        XmNspacing, 8,
        XmNmarginWidth, 4,
        XmNmarginHeight, 4,
        NULL
    );
    app->out_empty_lbl = XtVaCreateManagedWidget("outEmpty", xmLabelWidgetClass, app->out_rows_rc, NULL);
    build_pulse_dev_rows(app->out_rows_rc, app->out_rows, false);

    /* --- Page 1: Input / Microphone + Peak Meter --- */
    Widget p1 = app->tab_pages[CK_MIXER_TAB_INPUTS];
    app->mic_meter_title_lbl = XtVaCreateManagedWidget(
        "micMeterTitle", xmLabelWidgetClass, p1,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    set_xm_label(app->mic_meter_title_lbl, "Live Input Level:");

    app->mic_meter_pct_lbl = XtVaCreateManagedWidget(
        "micMeterPct", xmLabelWidgetClass, p1,
        XmNalignment, XmALIGNMENT_END,
        XmNwidth, 52,
        XmNrecomputeSize, False,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, app->mic_meter_title_lbl,
        XmNtopOffset, 6,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    set_xm_label(app->mic_meter_pct_lbl, "  0%");

    Widget meter_frame = XtVaCreateManagedWidget(
        "micMeterFrame", xmFrameWidgetClass, p1,
        XmNshadowType, XmSHADOW_IN,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, app->mic_meter_title_lbl,
        XmNtopOffset, 4,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_WIDGET,
        XmNrightWidget, app->mic_meter_pct_lbl,
        XmNrightOffset, 8,
        NULL
    );
    app->mic_meter_canvas = XtVaCreateManagedWidget(
        "micMeterCanvas", xmDrawingAreaWidgetClass, meter_frame,
        XmNheight, 24,
        NULL
    );
    XtAddCallback(app->mic_meter_canvas, XmNexposeCallback, cb_mic_meter_expose, (XtPointer)app);
    XtAddCallback(app->mic_meter_canvas, XmNresizeCallback, cb_mic_meter_expose, (XtPointer)app);

    Widget in_sw = XtVaCreateManagedWidget(
        "inScroll", xmScrolledWindowWidgetClass, p1,
        XmNscrollingPolicy, XmAUTOMATIC,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, meter_frame,
        XmNtopOffset, 10,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    app->in_rows_rc = XtVaCreateManagedWidget(
        "inRowsRC", xmRowColumnWidgetClass, in_sw,
        XmNorientation, XmVERTICAL,
        XmNspacing, 8,
        XmNmarginWidth, 4,
        XmNmarginHeight, 4,
        NULL
    );
    app->in_empty_lbl = XtVaCreateManagedWidget("inEmpty", xmLabelWidgetClass, app->in_rows_rc, NULL);
    build_pulse_dev_rows(app->in_rows_rc, app->in_rows, true);

    /* --- Page 2: Applications (Playback & Capture Streams) --- */
    Widget p2 = app->tab_pages[CK_MIXER_TAB_STREAMS];
    Widget st_sw = XtVaCreateManagedWidget(
        "streamScroll", xmScrolledWindowWidgetClass, p2,
        XmNscrollingPolicy, XmAUTOMATIC,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    app->stream_rows_rc = XtVaCreateManagedWidget(
        "streamRowsRC", xmRowColumnWidgetClass, st_sw,
        XmNorientation, XmVERTICAL,
        XmNspacing, 8,
        XmNmarginWidth, 4,
        XmNmarginHeight, 4,
        NULL
    );
    app->stream_empty_lbl = XtVaCreateManagedWidget(
        "streamEmpty", xmLabelWidgetClass, app->stream_rows_rc, NULL
    );
    set_xm_label(app->stream_empty_lbl,
                 "(No applications are currently playing or recording audio)");
    build_pulse_stream_rows(app->stream_rows_rc, app->stream_rows);

    /* --- Page 3: Cards & Profiles (Bluetooth A2DP / HSP-HFP, HDMI, Pro Audio) --- */
    Widget p3 = app->tab_pages[CK_MIXER_TAB_CARDS];
    Widget card_lbl = XtVaCreateManagedWidget(
        "cardHdr", xmLabelWidgetClass, p3,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    set_xm_label(card_lbl, "Sound Cards & Bluetooth Audio Devices:");

    app->card_list = XmCreateScrolledList(p3, "cardList", NULL, 0);
    XtVaSetValues(XtParent(app->card_list),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, card_lbl,
                  XmNtopOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_POSITION,
                  XmNbottomPosition, 44,
                  NULL);
    XtAddCallback(app->card_list, XmNbrowseSelectionCallback, cb_card_list_select, (XtPointer)app);
    XtManageChild(app->card_list);

    Widget prof_lbl = XtVaCreateManagedWidget(
        "profHdr", xmLabelWidgetClass, p3,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, XtParent(app->card_list),
        XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    set_xm_label(prof_lbl, "Card Profiles (e.g. High Fidelity A2DP vs Headset HSP/HFP, Analog, Pro Audio, Off):");

    app->apply_profile_btn = XtVaCreateManagedWidget(
        "applyProfileBtn", xmPushButtonWidgetClass, p3,
        XmNlabelString, XmStringCreateLocalized("Activate Selected Profile"),
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    XtAddCallback(app->apply_profile_btn, XmNactivateCallback, cb_apply_card_profile, (XtPointer)app);

    app->profile_list = XmCreateScrolledList(p3, "profileList", NULL, 0);
    XtVaSetValues(XtParent(app->profile_list),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, prof_lbl,
                  XmNtopOffset, 4,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, app->apply_profile_btn,
                  XmNbottomOffset, 6,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtAddCallback(app->profile_list, XmNbrowseSelectionCallback, cb_profile_list_select, (XtPointer)app);
    XtAddCallback(app->profile_list, XmNdefaultActionCallback, cb_profile_list_select, (XtPointer)app);
    XtManageChild(app->profile_list);

    /* --- Page 4: Classic ALSA Hardware Mixer --- */
    Widget p4 = app->tab_pages[CK_MIXER_TAB_ALSA];
    if (app->num_devices == 0) {
        app->alsa_empty_lbl = XtVaCreateManagedWidget(
            "alsaEmpty", xmLabelWidgetClass, p4,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNtopAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            NULL
        );
        set_xm_label(app->alsa_empty_lbl,
                     "No hardware ALSA control devices detected.\n"
                     "Use the Output Devices, Input / Microphone, and Applications tabs\n"
                     "to control PipeWire / PulseAudio virtual and Bluetooth devices.");
    } else {
        app->top_bar_form = XtVaCreateManagedWidget(
            "topBar", xmFormWidgetClass, p4,
            XmNtopAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL
        );
        app->device_combo = XtVaCreateManagedWidget(
            "deviceCombo", xmComboBoxWidgetClass, app->top_bar_form,
            XmNtopAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNmarginWidth, 4,
            XmNmarginHeight, 4,
            XmNcomboBoxType, XmDROP_DOWN_LIST,
            XmNvisibleItemCount, 10,
            NULL
        );
        app->top_separator = XtVaCreateManagedWidget(
            "topSeparator", xmSeparatorGadgetClass, p4,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, app->top_bar_form,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL
        );
        app->controls_container = XtVaCreateManagedWidget(
            "controlsContainer", xmRowColumnWidgetClass, p4,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, app->top_separator,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_FORM,
            XmNorientation, XmHORIZONTAL,
            XmNpacking, XmPACK_TIGHT,
            XmNspacing, 6,
            XmNmarginWidth, 8,
            XmNmarginHeight, 8,
            NULL
        );
        update_device_combo_visibility(app, app->show_device_combo ? True : False);
    }

    switch_to_tab(app, app->current_tab);
    ui_register_wm_protocols(app);
}

static void ui_register_wm_protocols(AppState *app) {
    if (!app || !app->top_level_shell) return;
    Atom wm_delete = XmInternAtom(XtDisplay(app->top_level_shell), "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(app->top_level_shell, wm_delete, cb_wm_delete, (XtPointer)app);
    XmActivateWMProtocol(app->top_level_shell, wm_delete);

    Atom wm_save = XmInternAtom(XtDisplay(app->top_level_shell), "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(app->top_level_shell, wm_save, cb_wm_save, (XtPointer)app);
    XmActivateWMProtocol(app->top_level_shell, wm_save);
}

static void ui_build_device_list(AppState *app) {
    if (!app || !app->device_combo || !app->devices || app->num_devices == 0) return;
    for (size_t i = 0; i < app->num_devices; ++i) {
        XmString s = XmStringCreateLocalized(app->devices[i].display_name);
        XmComboBoxAddItem(app->device_combo, s, (int)i + 1, False);
        XmStringFree(s);
    }
    XtAddCallback(app->device_combo, XmNselectionCallback, cb_device_selection, (XtPointer)app);
}

static void ui_select_initial_device(AppState *app) {
    if (!app || app->num_devices == 0 || !app->device_combo) return;
    int index = 0;
    if (app->session_data) {
        int saved = session_data_get_int(app->session_data, "device_index", 0);
        if (saved >= 0 && (size_t)saved < app->num_devices) index = saved;
    }
    app->current_device_index = index;
    MixerDevice *dev = &app->devices[index];
    if (alsa_open_device(dev) < 0) {
        app_set_status(app, "Failed to open ALSA mixer device");
        return;
    }
    XtVaSetValues(app->device_combo, XmNselectedPosition, index + 1, NULL);
    ui_rebuild_controls_for_current_device(app);
}

static void ui_rebuild_controls_for_current_device(AppState *app) {
    if (!app || !app->controls_container) return;
    MixerDevice *dev = app_get_current_device(app);
    if (!dev) return;

    Widget *children = NULL;
    Cardinal num_children = 0;
    XtVaGetValues(app->controls_container, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    for (Cardinal i = 0; i < num_children; ++i) XtDestroyWidget(children[i]);

    if (!dev->controls || dev->num_controls == 0) return;

    for (size_t i = 0; i < dev->num_controls; ++i) {
        MixerControl *ctrl = &dev->controls[i];
        if (!filter_is_visible(app, ctrl->name)) {
            ctrl->column_form = NULL;
            ctrl->label_widget = NULL;
            ctrl->value_label_widget = NULL;
            ctrl->scale_widget = NULL;
            ctrl->mute_toggle_widget = NULL;
            continue;
        }

        Widget col = XtVaCreateManagedWidget(
            "controlColumn", xmFormWidgetClass, app->controls_container,
            XmNmarginWidth, 4, XmNmarginHeight, 4, NULL
        );
        ctrl->column_form = col;

        XmString s_name = XmStringCreateLocalized(ctrl->name);
        ctrl->label_widget = XtVaCreateManagedWidget(
            "controlLabel", xmLabelWidgetClass, col,
            XmNlabelString, s_name,
            XmNtopAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNalignment, XmALIGNMENT_CENTER,
            NULL
        );
        XmStringFree(s_name);

        Widget bottom_anchor = NULL;
        if (ctrl->has_playback_switch) {
            Widget mute_toggle = XtVaCreateManagedWidget(
                "muteToggle", xmToggleButtonWidgetClass, col,
                XmNlabelString, XmStringCreateLocalized("Mute"),
                XmNbottomAttachment, XmATTACH_FORM,
                XmNleftAttachment, XmATTACH_FORM,
                XmNrightAttachment, XmATTACH_FORM,
                NULL
            );
            ctrl->mute_toggle_widget = mute_toggle;
            XmToggleButtonSetState(mute_toggle, (ctrl->cur_mute_state == 0) ? True : False, False);
            XtAddCallback(mute_toggle, XmNvalueChangedCallback, cb_mute_toggled, (XtPointer)ctrl);
            XtVaGetValues(mute_toggle, XmNheight, &g_mute_control_height, NULL);
            if (g_mute_control_height == 0) g_mute_control_height = 28;
            bottom_anchor = mute_toggle;
        } else {
            Dimension spacer_h = (g_mute_control_height > 0) ? g_mute_control_height : 28;
            bottom_anchor = XtVaCreateManagedWidget(
                "muteSpacer", xmLabelWidgetClass, col,
                XmNlabelString, XmStringCreateLocalized(""),
                XmNrecomputeSize, False,
                XmNheight, spacer_h,
                XmNbottomAttachment, XmATTACH_FORM,
                XmNleftAttachment, XmATTACH_FORM,
                XmNrightAttachment, XmATTACH_FORM,
                NULL
            );
        }

        int percent = volume_to_percent(ctrl, ctrl->cur_playback_value);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d%%", percent);
        XmString s_val = XmStringCreateLocalized(buf);
        ctrl->value_label_widget = XtVaCreateManagedWidget(
            "valueLabel", xmLabelWidgetClass, col,
            XmNlabelString, s_val,
            XmNalignment, XmALIGNMENT_CENTER,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_WIDGET,
            XmNbottomWidget, bottom_anchor,
            XmNbottomOffset, 2,
            NULL
        );
        XmStringFree(s_val);

        ctrl->scale_widget = XtVaCreateManagedWidget(
            "volumeScale", xmScaleWidgetClass, col,
            XmNorientation, XmVERTICAL,
            XmNminimum, 0,
            XmNmaximum, 100,
            XmNvalue, percent,
            XmNshowValue, False,
            XmNprocessingDirection, XmMAX_ON_TOP,
            XmNscaleWidth, 24,
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, ctrl->label_widget,
            XmNtopOffset, 4,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_WIDGET,
            XmNbottomWidget, ctrl->value_label_widget,
            XmNbottomOffset, 4,
            NULL
        );
        XtAddCallback(ctrl->scale_widget, XmNvalueChangedCallback, cb_scale_value_changed, (XtPointer)ctrl);
        XtAddCallback(ctrl->scale_widget, XmNdragCallback, cb_scale_value_changed, (XtPointer)ctrl);
    }
    normalize_column_layout(app, dev);
}

/* -------------------------------------------------------------------------
 * ALSA & Window Callbacks
 * ------------------------------------------------------------------------- */

static void cb_wm_delete(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    if (app->session_data) {
        session_capture_geometry(app->top_level_shell, app->session_data, "x", "y", "w", "h");
        if (app->current_device_index >= 0) {
            session_data_set_int(app->session_data, "device_index", app->current_device_index);
        }
        session_data_set_int(app->session_data, "show_device_combo", app->show_device_combo ? 1 : 0);
        session_save(app->top_level_shell, app->session_data, app->exec_path);
    }
    save_view_state(app);
    XtAppSetExitFlag(app->app_context);
}

static void cb_wm_save(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app || !app->session_data) return;
    session_capture_geometry(app->top_level_shell, app->session_data, "x", "y", "w", "h");
    if (app->current_device_index >= 0) {
        session_data_set_int(app->session_data, "device_index", app->current_device_index);
    }
    session_data_set_int(app->session_data, "show_device_combo", app->show_device_combo ? 1 : 0);
    session_save(app->top_level_shell, app->session_data, app->exec_path);
    save_view_state(app);
}

static void cb_device_selection(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    AppState *app = (AppState *)client_data;
    XmComboBoxCallbackStruct *cbs = (XmComboBoxCallbackStruct *)call_data;
    if (!app || !cbs) return;
    int new_index = cbs->item_position - 1;
    if (new_index < 0 || (size_t)new_index >= app->num_devices || new_index == app->current_device_index) {
        return;
    }

    MixerDevice *old_dev = app_get_current_device(app);
    if (old_dev) {
        alsa_close_device(old_dev);
        free(old_dev->controls);
        old_dev->controls = NULL;
        old_dev->num_controls = 0;
    }

    app->current_device_index = new_index;
    if (app->session_data) {
        session_data_set_int(app->session_data, "device_index", app->current_device_index);
    }
    MixerDevice *new_dev = app_get_current_device(app);
    if (!new_dev || alsa_open_device(new_dev) < 0) return;

    ui_rebuild_controls_for_current_device(app);
    alsa_register_poll_descriptors(app);
}

static void cb_scale_value_changed(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    MixerControl *ctrl = (MixerControl *)client_data;
    if (!ctrl || !ctrl->elem || !g_app || g_app->updating_from_alsa) return;
    int percent = 0;
    XmScaleGetValue(ctrl->scale_widget, &percent);
    long raw = percent_to_volume(ctrl, percent);
    snd_mixer_selem_set_playback_volume_all(ctrl->elem, raw);
    ctrl->cur_playback_value = raw;
    if (ctrl->value_label_widget) {
        char buf[16];
        snprintf(buf, sizeof(buf), "%d%%", percent);
        set_xm_label(ctrl->value_label_widget, buf);
    }
}

static void cb_mute_toggled(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)call_data;
    MixerControl *ctrl = (MixerControl *)client_data;
    if (!ctrl || !ctrl->elem || !g_app || g_app->updating_from_alsa) return;
    int alsa_switch = XmToggleButtonGetState(w) ? 0 : 1;
    snd_mixer_selem_set_playback_switch_all(ctrl->elem, alsa_switch);
    ctrl->cur_mute_state = alsa_switch;
}

static void alsa_register_poll_descriptors(AppState *app) {
    if (app->mixer_input_ids && app->mixer_input_count > 0) {
        for (int i = 0; i < app->mixer_input_count; ++i) {
            XtRemoveInput(app->mixer_input_ids[i]);
        }
        free(app->mixer_input_ids);
        app->mixer_input_ids = NULL;
        app->mixer_input_count = 0;
    }
    MixerDevice *dev = app_get_current_device(app);
    if (!dev || !dev->handle) return;
    int count = snd_mixer_poll_descriptors_count(dev->handle);
    if (count <= 0) return;

    struct pollfd *pfds = (struct pollfd *)calloc((size_t)count, sizeof(struct pollfd));
    if (!pfds) return;
    if (snd_mixer_poll_descriptors(dev->handle, pfds, count) < 0) {
        free(pfds);
        return;
    }
    app->mixer_input_ids = (XtInputId *)calloc((size_t)count, sizeof(XtInputId));
    if (!app->mixer_input_ids) {
        free(pfds);
        return;
    }
    for (int i = 0; i < count; ++i) {
        app->mixer_input_ids[i] = XtAppAddInput(
            app->app_context, pfds[i].fd, (XtPointer)XtInputReadMask, cb_mixer_fd_input, (XtPointer)app
        );
        app->mixer_input_count++;
    }
    free(pfds);
}

static void cb_mixer_fd_input(XtPointer client_data, int *source, XtInputId *id) {
    (void)source;
    (void)id;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    MixerDevice *dev = app_get_current_device(app);
    if (!dev || !dev->handle) return;
    snd_mixer_handle_events(dev->handle);
    alsa_refresh_device_controls(app, dev);
}

static void app_set_status(AppState *app, const char *text) {
    (void)app;
    (void)text;
}

static MixerDevice *app_get_current_device(AppState *app) {
    if (!app || app->current_device_index < 0 || (size_t)app->current_device_index >= app->num_devices)
        return NULL;
    return &app->devices[app->current_device_index];
}

static int volume_to_percent(const MixerControl *ctrl, long v) {
    if (!ctrl || ctrl->vol_max <= ctrl->vol_min) return 0;
    if (v < ctrl->vol_min) v = ctrl->vol_min;
    if (v > ctrl->vol_max) v = ctrl->vol_max;
    long range = ctrl->vol_max - ctrl->vol_min;
    int percent = (int)(((v - ctrl->vol_min) * 100 + range / 2) / range);
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    return percent;
}

static long percent_to_volume(const MixerControl *ctrl, int percent) {
    if (!ctrl || ctrl->vol_max <= ctrl->vol_min) return 0;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    long range = ctrl->vol_max - ctrl->vol_min;
    return ctrl->vol_min + (percent * range + 50) / 100;
}

static void update_device_combo_visibility(AppState *app, Boolean visible) {
    if (!app) return;
    app->show_device_combo = (visible != False);
    if (app->view_toggle) XmToggleButtonSetState(app->view_toggle, visible, False);
    if (app->top_bar_form) {
        if (visible) XtManageChild(app->top_bar_form);
        else XtUnmanageChild(app->top_bar_form);
    }
    if (app->top_separator) {
        if (visible && app->top_bar_form) {
            XtVaSetValues(app->top_separator,
                          XmNtopAttachment, XmATTACH_WIDGET,
                          XmNtopWidget, app->top_bar_form,
                          XmNtopOffset, 0, NULL);
        } else {
            XtVaSetValues(app->top_separator,
                          XmNtopAttachment, XmATTACH_FORM,
                          XmNtopOffset, 0, NULL);
        }
    }
    save_view_state(app);
}

static void view_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)call_data;
    update_device_combo_visibility((AppState *)client_data, XmToggleButtonGetState(w));
}

static void menu_close_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (app) cb_wm_delete(app->top_level_shell, (XtPointer)app, NULL);
}

static int filter_find_or_add(AppState *app, const char *name) {
    if (!app || !name || !name[0]) return -1;
    for (size_t i = 0; i < app->filter_count; ++i) {
        if (strcmp(app->filter_names[i], name) == 0) return (int)i;
    }
    size_t new_count = app->filter_count + 1;
    char **new_names = (char **)realloc(app->filter_names, new_count * sizeof(char *));
    int *new_vis = (int *)realloc(app->filter_visible, new_count * sizeof(int));
    Widget *new_items = (Widget *)realloc(app->filter_menu_items, new_count * sizeof(Widget));
    if (!new_names || !new_vis || !new_items) return -1;
    app->filter_names = new_names;
    app->filter_visible = new_vis;
    app->filter_menu_items = new_items;

    app->filter_names[app->filter_count] = strdup(name);
    char key[256];
    filter_make_key(name, key, sizeof(key));
    int visible = config_read_int_map(VIEW_STATE_FILENAME, key, 1);
    app->filter_visible[app->filter_count] = visible;
    app->filter_menu_items[app->filter_count] = NULL;

    if (app->view_menu_pane) {
        Widget item = XtVaCreateManagedWidget(
            name, xmToggleButtonWidgetClass, app->view_menu_pane,
            XmNlabelString, XmStringCreateLocalized((char *)name),
            XmNset, visible ? True : False,
            NULL
        );
        XtAddCallback(item, XmNvalueChangedCallback, filter_toggle_cb, (XtPointer)app);
        app->filter_menu_items[app->filter_count] = item;
    }
    app->filter_count = new_count;
    return (int)(new_count - 1);
}

static void filter_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)call_data;
    AppState *app = (AppState *)client_data;
    if (!app) return;
    for (size_t i = 0; i < app->filter_count; ++i) {
        if (app->filter_menu_items[i] == w) {
            app->filter_visible[i] = XmToggleButtonGetState(w) ? 1 : 0;
            char key[256];
            filter_make_key(app->filter_names[i], key, sizeof(key));
            config_write_int_map(VIEW_STATE_FILENAME, key, app->filter_visible[i]);
            ui_rebuild_controls_for_current_device(app);
            break;
        }
    }
}

static Boolean filter_is_visible(AppState *app, const char *name) {
    if (!app || !name) return True;
    int idx = filter_find_or_add(app, name);
    return (idx < 0 || app->filter_visible[idx]) ? True : False;
}

static void filter_make_key(const char *name, char *buf, size_t len) {
    if (!buf || len == 0) return;
    if (!name) name = "";
    size_t i = 0;
    for (; i < len - 1 && name[i]; ++i) {
        char c = name[i];
        if (c == ' ' || c == '\t' || c == '/') c = '_';
        buf[i] = c;
    }
    buf[i] = '\0';
}

static void about_dialog_close_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    Widget shell = (Widget)client_data;
    if (shell && XtIsWidget(shell)) XtDestroyWidget(shell);
}

static void about_dialog_destroy_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    (void)client_data;
    g_about_shell = NULL;
}

static void about_menu_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    show_about_dialog((AppState *)client_data);
}

static void show_about_dialog(AppState *app) {
    if (!app) return;
    if (g_about_shell && XtIsWidget(g_about_shell)) {
        XtPopup(g_about_shell, XtGrabNone);
        return;
    }

    Arg shell_args[6];
    int sn = 0;
    XtSetArg(shell_args[sn], XmNtitle, "About Volume Control"); sn++;
    XtSetArg(shell_args[sn], XmNallowShellResize, True); sn++;
    XtSetArg(shell_args[sn], XmNheight, 350); sn++;
    XtSetArg(shell_args[sn], XmNtransientFor, app->top_level_shell); sn++;
    g_about_shell = XmCreateDialogShell(app->top_level_shell, "aboutMixerShell", shell_args, sn);
    if (!g_about_shell) return;
    XtAddCallback(g_about_shell, XmNdestroyCallback, about_dialog_destroy_cb, (XtPointer)app);

    Widget form = XmCreateForm(g_about_shell, "aboutForm", NULL, 0);
    XtManageChild(form);

    Arg args[6];
    int n = 0;
    XtSetArg(args[n], XmNtopAttachment, XmATTACH_FORM); n++;
    XtSetArg(args[n], XmNleftAttachment, XmATTACH_FORM); n++;
    XtSetArg(args[n], XmNrightAttachment, XmATTACH_FORM); n++;
    XtSetArg(args[n], XmNbottomAttachment, XmATTACH_FORM); n++;
    Widget notebook = XmCreateNotebook(form, "aboutNotebook", args, n);
    XtVaSetValues(notebook, XmNmarginWidth, 12, XmNmarginHeight, 12, NULL);
    XtManageChild(notebook);

    Widget ok = XtVaCreateManagedWidget(
        "aboutOk", xmPushButtonWidgetClass, form,
        XmNlabelString, XmStringCreateLocalized("OK"),
        XmNbottomAttachment, XmATTACH_FORM,
        XmNbottomOffset, 8,
        XmNleftAttachment, XmATTACH_POSITION,
        XmNrightAttachment, XmATTACH_POSITION,
        XmNleftPosition, 40,
        XmNrightPosition, 60,
        NULL
    );
    XtVaSetValues(notebook,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, ok,
                  XmNbottomOffset, 8,
                  NULL);
    XtAddCallback(ok, XmNactivateCallback, about_dialog_close_cb, (XtPointer)g_about_shell);

    about_add_standard_pages(
        notebook, 1, "About",
        "CK-Core Volume Control & Audio Router",
        "PipeWire / PulseAudio & ALSA Mixer for CK Core CDE\n(c) 2025-2026 by Dr. C. Klukas",
        True
    );

    XtRealizeWidget(g_about_shell);
    Atom wm_delete = XmInternAtom(XtDisplay(g_about_shell), "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_about_shell, wm_delete, about_dialog_close_cb, (XtPointer)g_about_shell);
    XmActivateWMProtocol(g_about_shell, wm_delete);
    XtPopup(g_about_shell, XtGrabNone);
}
