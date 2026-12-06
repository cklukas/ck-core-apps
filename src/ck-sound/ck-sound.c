/*
 * ck-sound.c — Sound & MIDI Control Panel for CK Core CDE.
 *
 * Provides Windows 95 Multimedia-Properties-style configuration for:
 *   - General MIDI output routing (Auto Hardware / FluidSynth / ALSA Sequencer)
 *   - SoundFont (.sf2 / .sf3) selection, custom import, and verified downloads
 *   - Synthesizer Reverb, Chorus, Gain, Virtual MIDI Port daemon, and Test MIDI
 *   - Master ALSA playback volume overview and shortcuts to ck-mixer / dtstyle
 */

#define _POSIX_C_SOURCE 200809L

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <Xm/CascadeB.h>
#include <Xm/DialogS.h>
#include <Xm/DrawingA.h>
#include <Xm/FileSB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/MessageB.h>
#include <Xm/Notebook.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/Scale.h>
#include <Xm/Separator.h>
#include <Xm/ToggleB.h>

#include <alsa/asoundlib.h>
#include <ctype.h>
#include <curl/curl.h>
#include <limits.h>
#include <pulse/simple.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "../shared/about_dialog.h"
#include "../shared/dpi_utils.h"
#include "../shared/midi/midi_config.h"
#include "../shared/midi/midi_engine.h"
#include "../shared/midi/smf_parser.h"
#include "../shared/midi/soundfont_catalog.h"
#include "../shared/session_utils.h"
#include "icons/ck-sound.l.pm"
#include "icons/ck-sound.m.pm"

#define CK_MIDI_SINGLETON_ATOM "_CK_MIDI_SINGLETON"
#define CK_MIDI_CLIENT_ATOM    "_CK_MIDI_CLIENT"
#define CK_MIDI_RELOAD_ATOM    "_CK_MIDI_RELOAD_CONFIG"

typedef struct {
    XtAppContext app_ctx;
    Widget toplevel;
    Widget notebook;
    Widget status_label;

    /* MIDI tab widgets */
    Widget mode_pulldown;
    Widget mode_option;
    Widget mode_items[3];
    Widget port_pulldown;
    Widget port_option;
    Widget resolved_label;

    Widget sf_list;
    Widget sf_detail_label;
    Widget btn_sf_use;
    Widget btn_sf_download;
    Widget btn_sf_add;
    Widget btn_sf_remove;

    Widget toggle_reverb;
    Widget toggle_chorus;
    Widget toggle_daemon;
    Widget scale_gain;
    Widget btn_test_midi;

    /* Audio tab widgets */
    Widget audio_card_label;
    Widget scale_master_vol;
    Widget toggle_master_mute;

    /* Download modal state (double-buffered flicker-free status readout) */
    Widget dl_dialog;
    Widget dl_canvas;
    Pixmap dl_backbuf;
    Dimension dl_buf_w;
    Dimension dl_buf_h;
    GC dl_gc;
    XmRenderTable dl_rt;
    Dimension dl_line_h;
    Pixel dl_bg;
    Pixel dl_fg;
    Pixel dl_ts;
    Pixel dl_bs;
    Pixel dl_sel;
    bool dl_win_attrs_set;
    char dl_line1[256];
    char dl_line2[256];
    int last_dl_pct;
    uint64_t last_dl_ui_ms;
    bool dl_cancel_requested;
    bool dl_in_progress;

    /* Data & state */
    SessionData *session_data;
    char exec_path[PATH_MAX];
    int initial_page;

    CkMidiConfig cfg;
    CkAlsaMidiPort ports[CK_MAX_ALSA_MIDI_PORTS];
    int port_count;
    int selected_port_idx;

    CkSoundFontList sf_catalog;
    int selected_sf_idx;

    CkMidiEngine *test_engine;
    CkSmfSong test_song;
    bool test_playing;
    XtIntervalId test_timer;

    /* ALSA master volume handle (optional on headless systems) */
    snd_mixer_t *alsa_mixer;
    snd_mixer_elem_t *master_elem;
    long master_min;
    long master_max;
    bool updating_audio_ui;
} CkSoundApp;

static CkSoundApp g_app;

static void set_label_text(Widget w, const char *text)
{
    if (!w) return;
    XmString xs = XmStringCreateLocalized((char *)(text ? text : ""));
    XtVaSetValues(w, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void set_status(const char *msg)
{
    set_label_text(g_app.status_label, msg ? msg : "");
}

static void spawn_detached(const char *prog, const char *arg1)
{
    char sibling[PATH_MAX];
    const char *use_prog = prog;
    if (prog && strchr(prog, '/') == NULL && g_app.exec_path[0]) {
        snprintf(sibling, sizeof(sibling), "%s", g_app.exec_path);
        char *slash = strrchr(sibling, '/');
        if (slash) {
            *(slash + 1) = '\0';
            strncat(sibling, prog, sizeof(sibling) - strlen(sibling) - 1);
            if (access(sibling, X_OK) == 0) {
                use_prog = sibling;
            }
        }
    }

    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (arg1) {
            char *argv[] = { (char *)use_prog, (char *)arg1, NULL };
            execvp(argv[0], argv);
        } else {
            char *argv[] = { (char *)use_prog, NULL };
            execvp(argv[0], argv);
        }
        _exit(127);
    }
}

static int ignore_x_err_cb(Display *dpy, XErrorEvent *ev)
{
    (void)dpy;
    (void)ev;
    return 0;
}

static void send_reload_event_to_win(Display *dpy, Window win, Atom reload_atom)
{
    if (win == None) return;
    XClientMessageEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = ClientMessage;
    ev.window = win;
    ev.message_type = reload_atom;
    ev.format = 32;
    ev.data.l[0] = 1;
    XSendEvent(dpy, win, False, NoEventMask, (XEvent *)&ev);
}

static void broadcast_reload_tree(Display *dpy, Window w, Atom client_atom,
                                  Atom reload_atom, int depth, Window *sent_list,
                                  int *sent_count, int max_sent)
{
    if (w == None || depth > 4 || *sent_count >= max_sent) return;

    Atom actual_type = None;
    int actual_fmt = 0;
    unsigned long nitems = 0, bytes_after = 0;
    unsigned char *prop = NULL;
    if (XGetWindowProperty(dpy, w, client_atom, 0, 1, False, AnyPropertyType,
                           &actual_type, &actual_fmt, &nitems, &bytes_after, &prop) == Success) {
        if (prop) XFree(prop);
        if (actual_type != None && nitems > 0) {
            bool already = false;
            for (int i = 0; i < *sent_count; ++i) {
                if (sent_list[i] == w) {
                    already = true;
                    break;
                }
            }
            if (!already) {
                send_reload_event_to_win(dpy, w, reload_atom);
                sent_list[(*sent_count)++] = w;
            }
            return;
        }
    }

    if (depth == 4) return;

    Window root_ret = None, parent_ret = None;
    Window *children = NULL;
    unsigned int nchildren = 0;
    if (XQueryTree(dpy, w, &root_ret, &parent_ret, &children, &nchildren) && children) {
        for (unsigned int i = 0; i < nchildren && *sent_count < max_sent; ++i) {
            broadcast_reload_tree(dpy, children[i], client_atom, reload_atom,
                                  depth + 1, sent_list, sent_count, max_sent);
        }
        XFree(children);
    }
}

static void notify_running_ck_midi_reload(void)
{
    Display *dpy = XtDisplay(g_app.toplevel);
    if (!dpy) return;
    Atom reload_atom = XInternAtom(dpy, CK_MIDI_RELOAD_ATOM, False);
    if (reload_atom == None) return;

    Window sent_list[64];
    int sent_count = 0;

    int (*old_err)(Display *, XErrorEvent *) = XSetErrorHandler(ignore_x_err_cb);

    Atom sel_atom = XInternAtom(dpy, CK_MIDI_SINGLETON_ATOM, True);
    if (sel_atom != None) {
        Window owner = XGetSelectionOwner(dpy, sel_atom);
        if (owner != None) {
            send_reload_event_to_win(dpy, owner, reload_atom);
            sent_list[sent_count++] = owner;
        }
    }

    Atom client_atom = XInternAtom(dpy, CK_MIDI_CLIENT_ATOM, True);
    if (client_atom != None) {
        broadcast_reload_tree(dpy, DefaultRootWindow(dpy), client_atom, reload_atom,
                              0, sent_list, &sent_count, 64);
    }

    XSync(dpy, False);
    XSetErrorHandler(old_err);
}

static void sync_cfg_from_widgets(void);
static void rebuild_port_menu(void);

static bool commit_live_midi_config(const char *status_msg, bool refresh_ports)
{
    sync_cfg_from_widgets();
    if (!ck_midi_config_save(&g_app.cfg)) {
        set_status("Error saving ~/.config/ck-core/midi.conf");
        return false;
    }
    ck_midi_daemon_set_enabled(g_app.cfg.virtual_port, NULL);
    notify_running_ck_midi_reload();
    if (g_app.test_engine && g_app.test_playing) {
        ck_midi_engine_reload_config(g_app.test_engine, &g_app.cfg);
    }
    if (refresh_ports) {
        rebuild_port_menu();
    }
    if (status_msg && status_msg[0]) {
        set_status(status_msg);
    }
    return true;
}

/* ---------- Live Routing Summary ---------- */

static void update_resolved_routing_ui(void)
{
    char resolved[256];
    bool is_hw = false;
    ck_midi_describe_resolved_output(&g_app.cfg, resolved, sizeof(resolved), &is_hw);

    char line[320];
    snprintf(line, sizeof(line), "Active Route: %s", resolved);
    set_label_text(g_app.resolved_label, line);

    if (g_app.port_option) {
        XtSetSensitive(g_app.port_option, g_app.cfg.output_mode == CK_MIDI_OUT_ALSA_SEQ);
    }
}

/* ---------- Port Dropdown ---------- */

static void on_port_item_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    int idx = (int)(intptr_t)client_data;
    if (idx >= 0 && idx < g_app.port_count) {
        g_app.selected_port_idx = idx;
        snprintf(g_app.cfg.alsa_port, sizeof(g_app.cfg.alsa_port), "%s", g_app.ports[idx].addr);
        snprintf(g_app.cfg.alsa_port_name, sizeof(g_app.cfg.alsa_port_name), "%s",
                 g_app.ports[idx].port_name[0] ? g_app.ports[idx].port_name : g_app.ports[idx].client_name);
        update_resolved_routing_ui();
        char msg[240];
        snprintf(msg, sizeof(msg), "Activated MIDI destination port: %s", g_app.ports[idx].display_name);
        commit_live_midi_config(msg, false);
    }
}

static void rebuild_port_menu(void)
{
    if (!g_app.port_pulldown) return;

    WidgetList children = NULL;
    Cardinal num_children = 0;
    XtVaGetValues(g_app.port_pulldown, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    while (num_children > 0) {
        XtDestroyWidget(children[--num_children]);
    }

    g_app.port_count = ck_midi_list_alsa_ports(g_app.ports, CK_MAX_ALSA_MIDI_PORTS);
    g_app.selected_port_idx = -1;

    if (g_app.port_count == 0) {
        XmString xs = XmStringCreateLocalized("(No external ALSA MIDI ports detected)");
        Widget item = XtVaCreateManagedWidget("portNone", xmPushButtonWidgetClass,
                                              g_app.port_pulldown,
                                              XmNlabelString, xs,
                                              XmNsensitive, False,
                                              NULL);
        XmStringFree(xs);
        if (g_app.port_option) {
            XtVaSetValues(g_app.port_option, XmNmenuHistory, item, NULL);
        }
        update_resolved_routing_ui();
        return;
    }

    Widget active_item = NULL;
    for (int i = 0; i < g_app.port_count; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "portItem%d", i);
        char short_disp[48];
        if (strlen(g_app.ports[i].display_name) > 42) {
            snprintf(short_disp, sizeof(short_disp), "%.39s...", g_app.ports[i].display_name);
        } else {
            snprintf(short_disp, sizeof(short_disp), "%s", g_app.ports[i].display_name);
        }
        XmString xs = XmStringCreateLocalized(short_disp);
        Widget item = XtVaCreateManagedWidget(name, xmPushButtonWidgetClass,
                                              g_app.port_pulldown,
                                              XmNlabelString, xs,
                                              NULL);
        XmStringFree(xs);
        XtAddCallback(item, XmNactivateCallback, on_port_item_cb, (XtPointer)(intptr_t)i);

        if ((g_app.cfg.alsa_port[0] && strcmp(g_app.ports[i].addr, g_app.cfg.alsa_port) == 0) ||
            (active_item == NULL && i == 0)) {
            active_item = item;
            g_app.selected_port_idx = i;
        }
    }

    if (!g_app.cfg.alsa_port[0] && g_app.selected_port_idx >= 0) {
        snprintf(g_app.cfg.alsa_port, sizeof(g_app.cfg.alsa_port), "%s",
                 g_app.ports[g_app.selected_port_idx].addr);
        snprintf(g_app.cfg.alsa_port_name, sizeof(g_app.cfg.alsa_port_name), "%s",
                 g_app.ports[g_app.selected_port_idx].port_name);
    }

    if (g_app.port_option && active_item) {
        XtVaSetValues(g_app.port_option, XmNmenuHistory, active_item, NULL);
    }
    update_resolved_routing_ui();
}

/* ---------- SoundFont Catalog UI ---------- */

static void update_sf_buttons_and_detail(void)
{
    int idx = g_app.selected_sf_idx;
    if (idx < 0 || idx >= g_app.sf_catalog.count) {
        XtSetSensitive(g_app.btn_sf_use, False);
        XtSetSensitive(g_app.btn_sf_download, False);
        XtSetSensitive(g_app.btn_sf_remove, False);
        set_label_text(g_app.sf_detail_label, "Select a SoundFont bank above.");
        return;
    }

    const CkSoundFontEntry *e = &g_app.sf_catalog.items[idx];
    bool installed = (e->status != CK_SF_AVAILABLE_ONLINE && e->path[0] != '\0');
    bool can_download = (e->status == CK_SF_AVAILABLE_ONLINE && e->remote_index >= 0);
    bool can_remove = (e->status == CK_SF_DOWNLOADED || e->status == CK_SF_CUSTOM);

    XtSetSensitive(g_app.btn_sf_use, installed ? True : False);
    XtSetSensitive(g_app.btn_sf_download, can_download ? True : False);
    XtSetSensitive(g_app.btn_sf_remove, can_remove ? True : False);

    char sz[32];
    ck_soundfont_format_size(e->size_bytes, sz, sizeof(sz));
    char detail[1280];
    if (installed) {
        char pretty_path[1024];
        const char *home = getenv("HOME");
        size_t hlen = (home && home[0]) ? strlen(home) : 0;
        if (hlen > 1 && strncmp(e->path, home, hlen) == 0 && e->path[hlen] == '/') {
            snprintf(pretty_path, sizeof(pretty_path), "~%s", e->path + hlen);
        } else {
            snprintf(pretty_path, sizeof(pretty_path), "%s", e->path);
        }
        const char *shown_path = pretty_path;
        char elided_path[64];
        size_t plen = strlen(pretty_path);
        if (plen > 38) {
            snprintf(elided_path, sizeof(elided_path), "%.14s...%s",
                     pretty_path, pretty_path + plen - 21);
            shown_path = elided_path;
        }
        snprintf(detail, sizeof(detail), "%s (%s, %s) - %s",
                 e->filename, sz, e->license, shown_path);
    } else {
        snprintf(detail, sizeof(detail),
                 "%s (~%s download, %s) - Click 'Download...' to install",
                 e->filename, sz, e->license);
    }
    set_label_text(g_app.sf_detail_label, detail);
}

static void refresh_soundfont_list_ex(bool prefer_active)
{
    if (!g_app.sf_list) return;

    int prev_idx = g_app.selected_sf_idx;
    char prev_id[64] = {0};
    char prev_path[1024] = {0};
    if (prev_idx >= 0 && prev_idx < g_app.sf_catalog.count) {
        snprintf(prev_id, sizeof(prev_id), "%s", g_app.sf_catalog.items[prev_idx].id);
        snprintf(prev_path, sizeof(prev_path), "%s", g_app.sf_catalog.items[prev_idx].path);
    }

    int old_count = 0;
    int prev_top = 1;
    XtVaGetValues(g_app.sf_list,
                  XmNitemCount, &old_count,
                  XmNtopItemPosition, &prev_top,
                  NULL);

    ck_soundfont_catalog_scan(&g_app.sf_catalog);

    char active_sf[1024];
    ck_soundfont_resolve_active_path(&g_app.cfg, active_sf, sizeof(active_sf));

    XmString xs_items[CK_MAX_SOUNDFONTS];
    int active_pos = 0;
    int match_id_pos = 0;
    int match_path_pos = 0;

    for (int i = 0; i < g_app.sf_catalog.count; ++i) {
        const CkSoundFontEntry *e = &g_app.sf_catalog.items[i];
        bool is_active = (e->path[0] && active_sf[0] && strcmp(e->path, active_sf) == 0);
        if (is_active && active_pos == 0) {
            active_pos = i + 1;
        }
        if (prev_id[0] && strcmp(e->id, prev_id) == 0 && match_id_pos == 0) {
            match_id_pos = i + 1;
        }
        if (prev_path[0] && e->path[0] && strcmp(e->path, prev_path) == 0 && match_path_pos == 0) {
            match_path_pos = i + 1;
        }

        char sz[32];
        ck_soundfont_format_size(e->size_bytes, sz, sizeof(sz));
        char row[320];
        snprintf(row, sizeof(row), "%s%s  [%s - %s, %s]",
                 is_active ? "[Active] " : "",
                 e->display_name,
                 ck_soundfont_status_label(e->status),
                 sz,
                 e->license);
        xs_items[i] = XmStringCreateLocalized(row);
    }

    if (g_app.sf_catalog.count == 0) {
        XmListDeleteAllItems(g_app.sf_list);
        g_app.selected_sf_idx = -1;
    } else {
        if (old_count == g_app.sf_catalog.count) {
            /* Replace items in-place so order, scroll offset, and layout never jump */
            XmListReplaceItemsPosUnselected(g_app.sf_list, xs_items, g_app.sf_catalog.count, 1);
        } else {
            XmListDeleteAllItems(g_app.sf_list);
            XmListAddItemsUnselected(g_app.sf_list, xs_items, g_app.sf_catalog.count, 1);
            if (prev_top > 1) {
                int max_top = g_app.sf_catalog.count;
                XmListSetPos(g_app.sf_list, prev_top <= max_top ? prev_top : max_top);
            }
        }

        int select_pos = 1;
        if ((prefer_active || prev_idx < 0) && active_pos >= 1) {
            select_pos = active_pos;
        } else if (match_id_pos >= 1) {
            select_pos = match_id_pos;
        } else if (match_path_pos >= 1) {
            select_pos = match_path_pos;
        } else if (prev_idx >= 0) {
            select_pos = prev_idx + 1;
            if (select_pos > g_app.sf_catalog.count) {
                select_pos = g_app.sf_catalog.count;
            }
        }
        XmListSelectPos(g_app.sf_list, select_pos, False);
        g_app.selected_sf_idx = select_pos - 1;
    }

    for (int i = 0; i < g_app.sf_catalog.count; ++i) {
        XmStringFree(xs_items[i]);
    }

    update_sf_buttons_and_detail();
    update_resolved_routing_ui();
}

static void refresh_soundfont_list(void)
{
    refresh_soundfont_list_ex(false);
}

static void on_sf_select_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs && cbs->item_position >= 1 && cbs->item_position <= g_app.sf_catalog.count) {
        g_app.selected_sf_idx = cbs->item_position - 1;
        update_sf_buttons_and_detail();
    }
}

static void on_sf_use_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    int idx = g_app.selected_sf_idx;
    if (idx < 0 || idx >= g_app.sf_catalog.count) return;
    const CkSoundFontEntry *e = &g_app.sf_catalog.items[idx];
    if (e->status == CK_SF_AVAILABLE_ONLINE || !e->path[0]) return;

    char chosen_name[160];
    snprintf(chosen_name, sizeof(chosen_name), "%s", e->display_name);
    snprintf(g_app.cfg.soundfont, sizeof(g_app.cfg.soundfont), "%s", e->path);
    refresh_soundfont_list();

    char msg[256];
    snprintf(msg, sizeof(msg), "Activated SoundFont: %s", chosen_name);
    commit_live_midi_config(msg, false);
}

/* ---------- SoundFont Download Progress Dialog ---------- */

static uint64_t sound_monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0) {
        return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000L);
    }
    return 0;
}

static bool set_dl_lines(const char *line1, const char *line2)
{
    char t1[sizeof(g_app.dl_line1)];
    char t2[sizeof(g_app.dl_line2)];
    snprintf(t1, sizeof(t1), "%s", line1 ? line1 : "");
    snprintf(t2, sizeof(t2), "%s", line2 ? line2 : "");
    bool changed = false;
    if (strcmp(g_app.dl_line1, t1) != 0) {
        memcpy(g_app.dl_line1, t1, sizeof(t1));
        changed = true;
    }
    if (strcmp(g_app.dl_line2, t2) != 0) {
        memcpy(g_app.dl_line2, t2, sizeof(t2));
        changed = true;
    }
    return changed;
}

static void draw_dl_status(void)
{
    if (!g_app.dl_canvas || !XtIsRealized(g_app.dl_canvas)) return;
    Display *dpy = XtDisplay(g_app.dl_canvas);
    Window win = XtWindow(g_app.dl_canvas);
    int screen = DefaultScreen(dpy);

    if (!g_app.dl_win_attrs_set) {
        XSetWindowAttributes swa;
        swa.bit_gravity = NorthWestGravity;
        swa.background_pixmap = None;
        XChangeWindowAttributes(dpy, win, CWBitGravity | CWBackPixmap, &swa);
        g_app.dl_win_attrs_set = true;
    }

    Dimension w = 0, h = 0;
    XtVaGetValues(g_app.dl_canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 60 || h < 16) return;

    if (!g_app.dl_gc) {
        g_app.dl_gc = XCreateGC(dpy, win, 0, NULL);
    }

    if (g_app.dl_backbuf == None || w > g_app.dl_buf_w || h > g_app.dl_buf_h) {
        Dimension alloc_w = w > 1024 ? w : 1024;
        Dimension alloc_h = h > 160 ? h : 160;
        Pixmap next_buf = XCreatePixmap(dpy, win, alloc_w, alloc_h,
                                        (unsigned int)DefaultDepth(dpy, screen));
        if (g_app.dl_backbuf != None) {
            XFreePixmap(dpy, g_app.dl_backbuf);
        }
        g_app.dl_backbuf = next_buf;
        g_app.dl_buf_w = alloc_w;
        g_app.dl_buf_h = alloc_h;
    }

    XSetForeground(dpy, g_app.dl_gc, g_app.dl_bg);
    XFillRectangle(dpy, g_app.dl_backbuf, g_app.dl_gc, 0, 0, w, h);

    XSetForeground(dpy, g_app.dl_gc, g_app.dl_fg);
    XSetBackground(dpy, g_app.dl_gc, g_app.dl_bg);

    int line_h = g_app.dl_line_h > 0 ? (int)g_app.dl_line_h : 18;
    XRectangle clip = { 0, 0, (unsigned short)w, (unsigned short)h };

    if (g_app.dl_line1[0]) {
        XmString xs1 = XmStringCreateLocalized(g_app.dl_line1);
        XmStringDraw(dpy, g_app.dl_backbuf, g_app.dl_rt, xs1, g_app.dl_gc,
                     2, 2, w > 4 ? (Dimension)(w - 4) : 1,
                     XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &clip);
        XmStringFree(xs1);
    }
    if (g_app.dl_line2[0]) {
        XmString xs2 = XmStringCreateLocalized(g_app.dl_line2);
        XmStringDraw(dpy, g_app.dl_backbuf, g_app.dl_rt, xs2, g_app.dl_gc,
                     2, (Position)(6 + line_h), w > 4 ? (Dimension)(w - 4) : 1,
                     XmALIGNMENT_BEGINNING, XmSTRING_DIRECTION_L_TO_R, &clip);
        XmStringFree(xs2);
    }

    /* Sunken 3D beveled progress bar inside the same off-screen pixmap */
    int bar_x = 0;
    int bar_y = 2 * line_h + 16;
    int bar_w = (int)w;
    int bar_h = 20;
    if (bar_y + bar_h <= (int)h && bar_w > 12) {
        XSetForeground(dpy, g_app.dl_gc, g_app.dl_sel);
        XFillRectangle(dpy, g_app.dl_backbuf, g_app.dl_gc,
                       bar_x + 2, bar_y + 2,
                       (unsigned int)(bar_w - 4), (unsigned int)(bar_h - 4));

        /* 2px sunken shadow border */
        XSetForeground(dpy, g_app.dl_gc, g_app.dl_bs);
        XDrawLine(dpy, g_app.dl_backbuf, g_app.dl_gc, bar_x, bar_y, bar_x + bar_w - 1, bar_y);
        XDrawLine(dpy, g_app.dl_backbuf, g_app.dl_gc, bar_x, bar_y, bar_x, bar_y + bar_h - 1);
        XDrawLine(dpy, g_app.dl_backbuf, g_app.dl_gc, bar_x + 1, bar_y + 1, bar_x + bar_w - 2, bar_y + 1);
        XDrawLine(dpy, g_app.dl_backbuf, g_app.dl_gc, bar_x + 1, bar_y + 1, bar_x + 1, bar_y + bar_h - 2);

        XSetForeground(dpy, g_app.dl_gc, g_app.dl_ts);
        XDrawLine(dpy, g_app.dl_backbuf, g_app.dl_gc, bar_x, bar_y + bar_h - 1, bar_x + bar_w - 1, bar_y + bar_h - 1);
        XDrawLine(dpy, g_app.dl_backbuf, g_app.dl_gc, bar_x + bar_w - 1, bar_y, bar_x + bar_w - 1, bar_y + bar_h - 1);
        XDrawLine(dpy, g_app.dl_backbuf, g_app.dl_gc, bar_x + 1, bar_y + bar_h - 2, bar_x + bar_w - 2, bar_y + bar_h - 2);
        XDrawLine(dpy, g_app.dl_backbuf, g_app.dl_gc, bar_x + bar_w - 2, bar_y + 1, bar_x + bar_w - 2, bar_y + bar_h - 2);

        int pct = g_app.last_dl_pct < 0 ? 0 : (g_app.last_dl_pct > 100 ? 100 : g_app.last_dl_pct);
        int inner_w = bar_w - 6;
        int fill_w = (inner_w * pct) / 100;
        if (fill_w > 0) {
            XSetForeground(dpy, g_app.dl_gc, g_app.dl_fg);
            XFillRectangle(dpy, g_app.dl_backbuf, g_app.dl_gc,
                           bar_x + 3, bar_y + 3,
                           (unsigned int)fill_w, (unsigned int)(bar_h - 6));
        }
    }

    XCopyArea(dpy, g_app.dl_backbuf, win, g_app.dl_gc, 0, 0, w, h, 0, 0);
    XFlush(dpy);
}

static void on_dl_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    draw_dl_status();
}

static void on_dl_cancel_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    g_app.dl_cancel_requested = true;
}

static bool download_progress_pump(void *user_data, uint64_t dl_now, uint64_t dl_total)
{
    const char *sf_name = (const char *)user_data;
    int pct = 0;
    if (dl_total > 0) {
        pct = (int)((dl_now * 100ULL) / dl_total);
        if (pct > 100) pct = 100;
    }

    bool pct_changed = (pct != g_app.last_dl_pct);
    if (pct_changed) {
        g_app.last_dl_pct = pct;
    }

    uint64_t now_ms = sound_monotonic_ms();
    bool finished_bytes = (dl_total > 0 && dl_now >= dl_total);
    if (pct_changed || finished_bytes || (now_ms - g_app.last_dl_ui_ms) >= 40ULL) {
        g_app.last_dl_ui_ms = now_ms;

        char l1[256], l2[256], now_s[32], tot_s[32];
        ck_soundfont_format_size(dl_now, now_s, sizeof(now_s));
        if (finished_bytes) {
            snprintf(l1, sizeof(l1), "Verifying SHA-256 & installing %s...", sf_name);
            ck_soundfont_format_size(dl_total, tot_s, sizeof(tot_s));
            snprintf(l2, sizeof(l2), "%s / %s  (100%%)", now_s, tot_s);
        } else if (dl_total > 0) {
            snprintf(l1, sizeof(l1), "Downloading %s...", sf_name);
            ck_soundfont_format_size(dl_total, tot_s, sizeof(tot_s));
            snprintf(l2, sizeof(l2), "%s / %s  (%d%%)", now_s, tot_s, pct);
        } else if (dl_now > 0) {
            snprintf(l1, sizeof(l1), "Downloading %s...", sf_name);
            snprintf(l2, sizeof(l2), "%s received", now_s);
        } else {
            snprintf(l1, sizeof(l1), "Connecting to mirror for %s...", sf_name);
            snprintf(l2, sizeof(l2), "0 B  (0%%)");
        }

        if (set_dl_lines(l1, l2) || pct_changed) {
            draw_dl_status();
        }

        while (XtAppPending(g_app.app_ctx)) {
            XtAppProcessEvent(g_app.app_ctx, XtIMAll);
        }
    }
    return !g_app.dl_cancel_requested;
}

static void ensure_download_dialog(void)
{
    if (g_app.dl_dialog) return;
    Widget shell = XmCreateDialogShell(g_app.toplevel, "downloadShell", NULL, 0);
    XtVaSetValues(shell, XmNtitle, "Downloading SoundFont", NULL);

    Widget form = XtVaCreateWidget("dlForm", xmFormWidgetClass, shell,
                                   XmNdialogStyle, XmDIALOG_FULL_APPLICATION_MODAL,
                                   XmNmarginWidth, 16,
                                   XmNmarginHeight, 14,
                                   NULL);

    Widget ref_lbl = XtVaCreateWidget("dlProbeLabel", xmLabelWidgetClass, form, NULL);
    XmRenderTable probe_rt = NULL;
    XtVaGetValues(ref_lbl,
                  XmNrenderTable, &probe_rt,
                  XmNbackground, &g_app.dl_bg,
                  XmNforeground, &g_app.dl_fg,
                  NULL);
    XmGetColors(XtScreen(form), DefaultColormapOfScreen(XtScreen(form)),
                g_app.dl_bg, NULL, &g_app.dl_ts, &g_app.dl_bs, &g_app.dl_sel);
    if (probe_rt) {
        g_app.dl_rt = XmRenderTableCopy(probe_rt, NULL, 0);
    }
    XmString probe_xs = XmStringCreateLocalized("Verifying SHA-256 & installing MuseScore_General.sf3...   ");
    g_app.dl_line_h = g_app.dl_rt ? XmStringHeight(g_app.dl_rt, probe_xs) : 18;
    if (g_app.dl_line_h < 14) g_app.dl_line_h = 18;
    Dimension probe_w = g_app.dl_rt ? XmStringWidth(g_app.dl_rt, probe_xs) : 520;
    XmStringFree(probe_xs);
    XtDestroyWidget(ref_lbl);

    Dimension dlg_w = probe_w + 40;
    if (dlg_w < 560) dlg_w = 560;
    Dimension canvas_h = (Dimension)(2 * (int)g_app.dl_line_h + 40);

    XtVaSetValues(form, XmNwidth, dlg_w, NULL);

    g_app.dl_canvas = XtVaCreateManagedWidget("dlCanvas", xmDrawingAreaWidgetClass, form,
                                              XmNresizePolicy, XmRESIZE_NONE,
                                              XmNmarginWidth, 0,
                                              XmNmarginHeight, 0,
                                              XmNbackground, g_app.dl_bg,
                                              XmNforeground, g_app.dl_fg,
                                              XmNwidth, (Dimension)(dlg_w - 32),
                                              XmNheight, canvas_h,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              NULL);
    XtAddCallback(g_app.dl_canvas, XmNexposeCallback, on_dl_expose_cb, NULL);
    XtAddCallback(g_app.dl_canvas, XmNresizeCallback, on_dl_expose_cb, NULL);

    XmString cancel_xs = XmStringCreateLocalized("Cancel");
    Widget btn_cancel = XtVaCreateManagedWidget("dlCancel", xmPushButtonWidgetClass, form,
                                                XmNlabelString, cancel_xs,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, g_app.dl_canvas,
                                                XmNtopOffset, 12,
                                                XmNbottomAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                XmNmarginWidth, 14,
                                                XmNmarginHeight, 4,
                                                NULL);
    XmStringFree(cancel_xs);
    XtAddCallback(btn_cancel, XmNactivateCallback, on_dl_cancel_cb, NULL);

    g_app.dl_dialog = form;
}

static void on_sf_download_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (g_app.dl_in_progress) return;

    int idx = g_app.selected_sf_idx;
    if (idx < 0 || idx >= g_app.sf_catalog.count) return;
    CkSoundFontEntry entry = g_app.sf_catalog.items[idx];
    if (entry.status != CK_SF_AVAILABLE_ONLINE || entry.remote_index < 0) return;

    ensure_download_dialog();
    g_app.dl_cancel_requested = false;
    g_app.dl_in_progress = true;
    g_app.last_dl_pct = 0;
    g_app.last_dl_ui_ms = 0;

    char init_l1[256];
    snprintf(init_l1, sizeof(init_l1), "Connecting to mirror for %s...", entry.filename);
    set_dl_lines(init_l1, "0 B  (0%)");

    XtManageChild(g_app.dl_dialog);
    XSync(XtDisplay(g_app.toplevel), False);
    while (XtAppPending(g_app.app_ctx)) {
        XtAppProcessEvent(g_app.app_ctx, XtIMAll);
    }
    draw_dl_status();

    char installed_path[1024] = {0};
    char err_msg[256] = {0};
    bool ok = ck_soundfont_download_remote(entry.remote_index,
                                           download_progress_pump,
                                           (void *)entry.filename,
                                           installed_path, sizeof(installed_path),
                                           err_msg, sizeof(err_msg));

    XtUnmanageChild(g_app.dl_dialog);
    g_app.dl_in_progress = false;

    if (ok) {
        snprintf(g_app.cfg.soundfont, sizeof(g_app.cfg.soundfont), "%s", installed_path);
        refresh_soundfont_list_ex(true);
        char msg[300];
        snprintf(msg, sizeof(msg), "Installed and activated %s", entry.filename);
        commit_live_midi_config(msg, false);
    } else {
        set_status(err_msg[0] ? err_msg : "SoundFont download failed");
    }
}

/* ---------- Add Custom / Remove SoundFont ---------- */

static void on_custom_file_ok_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call_data;
    char *path = NULL;
    if (cbs && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path) {
        if (ck_soundfont_add_custom_path(path)) {
            snprintf(g_app.cfg.soundfont, sizeof(g_app.cfg.soundfont), "%s", path);
            refresh_soundfont_list_ex(true);
            commit_live_midi_config("Added and activated custom SoundFont bank.", false);
        } else {
            set_status("Selected file is not a valid RIFF sfbk (.sf2 / .sf3) SoundFont.");
        }
        XtFree(path);
    }
    XtUnmanageChild(w);
}

static void on_fsb_cancel_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)client_data;
    (void)call_data;
    XtUnmanageChild(w);
}

static void on_refresh_ports_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    rebuild_port_menu();
}

static void on_sf_add_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    static Widget fsb = NULL;
    if (!fsb) {
        fsb = XmCreateFileSelectionDialog(g_app.toplevel, "sfFileDialog", NULL, 0);
        XtVaSetValues(XtParent(fsb), XmNtitle, "Select SoundFont (.sf2 / .sf3)", NULL);
        XmString pat = XmStringCreateLocalized("*.sf*");
        XtVaSetValues(fsb, XmNpattern, pat, NULL);
        XmStringFree(pat);
        XtAddCallback(fsb, XmNokCallback, on_custom_file_ok_cb, NULL);
        XtAddCallback(fsb, XmNcancelCallback, on_fsb_cancel_cb, NULL);
        Widget help_btn = XmFileSelectionBoxGetChild(fsb, XmDIALOG_HELP_BUTTON);
        if (help_btn) XtUnmanageChild(help_btn);
    }
    XtManageChild(fsb);
}

static void on_sf_remove_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    int idx = g_app.selected_sf_idx;
    if (idx < 0 || idx >= g_app.sf_catalog.count) return;
    CkSoundFontEntry entry = g_app.sf_catalog.items[idx];
    if (ck_soundfont_remove_entry(&entry)) {
        if (strcmp(g_app.cfg.soundfont, entry.path) == 0) {
            g_app.cfg.soundfont[0] = '\0';
        }
        refresh_soundfont_list();
        commit_live_midi_config("Removed SoundFont entry.", false);
    } else {
        set_status("Could not remove SoundFont entry.");
    }
}

/* ---------- Test MIDI Button ---------- */

static void sync_cfg_from_widgets(void)
{
    if (g_app.toggle_reverb)
        g_app.cfg.reverb = XmToggleButtonGetState(g_app.toggle_reverb);
    if (g_app.toggle_chorus)
        g_app.cfg.chorus = XmToggleButtonGetState(g_app.toggle_chorus);
    if (g_app.toggle_daemon)
        g_app.cfg.virtual_port = XmToggleButtonGetState(g_app.toggle_daemon);
    if (g_app.scale_gain) {
        int val = 60;
        XmScaleGetValue(g_app.scale_gain, &val);
        g_app.cfg.gain_percent = val;
    }
}

static void stop_test_midi(void)
{
    if (g_app.test_timer != 0) {
        XtRemoveTimeOut(g_app.test_timer);
        g_app.test_timer = 0;
    }
    if (g_app.test_engine) {
        ck_midi_engine_stop(g_app.test_engine);
        ck_midi_engine_destroy(g_app.test_engine);
        g_app.test_engine = NULL;
    }
    ck_smf_free(&g_app.test_song);
    g_app.test_playing = false;
    set_label_text(g_app.btn_test_midi, "Test MIDI");
}

static void on_test_poll_timer(XtPointer client_data, XtIntervalId *id)
{
    (void)client_data;
    (void)id;
    g_app.test_timer = 0;
    if (!g_app.test_engine || !g_app.test_playing) return;

    CkMidiLiveState st;
    ck_midi_engine_get_state(g_app.test_engine, &st);
    if (!st.playing) {
        stop_test_midi();
        set_status("MIDI test sequence finished.");
        return;
    }
    g_app.test_timer = XtAppAddTimeOut(g_app.app_ctx, 150, on_test_poll_timer, NULL);
}

static void on_test_midi_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    if (g_app.test_playing) {
        stop_test_midi();
        set_status("Stopped MIDI test.");
        return;
    }

    sync_cfg_from_widgets();
    if (!g_app.test_engine) {
        g_app.test_engine = ck_midi_engine_create(&g_app.cfg);
        ck_smf_build_test_song(&g_app.test_song);
        ck_midi_engine_load_song(g_app.test_engine, &g_app.test_song);
    } else {
        ck_midi_engine_reload_config(g_app.test_engine, &g_app.cfg);
        ck_midi_engine_seek_us(g_app.test_engine, 0);
    }

    if (!ck_midi_engine_play(g_app.test_engine)) {
        CkMidiLiveState st;
        ck_midi_engine_get_state(g_app.test_engine, &st);
        set_status(st.last_error[0] ? st.last_error : "Failed to start MIDI test output.");
        return;
    }

    CkMidiLiveState st;
    ck_midi_engine_get_state(g_app.test_engine, &st);
    g_app.test_playing = true;
    set_label_text(g_app.btn_test_midi, "Stop Test");

    char msg[240];
    snprintf(msg, sizeof(msg), "Playing General MIDI test via %s...", st.backend_label);
    set_status(msg);
    g_app.test_timer = XtAppAddTimeOut(g_app.app_ctx, 150, on_test_poll_timer, NULL);
}

/* ---------- Mode Callbacks & Apply / OK ---------- */

static void on_mode_select_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    g_app.cfg.output_mode = (CkMidiOutputMode)(intptr_t)client_data;
    update_resolved_routing_ui();

    char resolved[256];
    bool is_hw = false;
    ck_midi_describe_resolved_output(&g_app.cfg, resolved, sizeof(resolved), &is_hw);
    char msg[300];
    snprintf(msg, sizeof(msg), "Activated MIDI output route: %s", resolved);
    commit_live_midi_config(msg, false);
}

static void on_synth_param_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    bool refresh_ports = (client_data != NULL);
    const char *msg = "Updated synthesizer settings.";
    if (w == g_app.toggle_daemon) {
        msg = XmToggleButtonGetState(w)
              ? "Enabled Virtual MIDI Port ('CK Core Synth')."
              : "Disabled Virtual MIDI Port ('CK Core Synth').";
    }
    commit_live_midi_config(msg, refresh_ports);
}

static void apply_configuration(void)
{
    commit_live_midi_config("Saved Sound & MIDI configuration.", true);
}

static void on_apply_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    (void)call_data;
    apply_configuration();
}

static void on_quit_cb(Widget w, XtPointer client_data, XtPointer call_data);

static void on_ok_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    apply_configuration();
    on_quit_cb(w, client_data, call_data);
}

/* ---------- ALSA Master Volume (Graceful on Headless Systems) ---------- */

static void init_alsa_master_mixer(char *card_summary, size_t summary_len)
{
    snprintf(card_summary, summary_len, "Default ALSA Device: PipeWire / Headless (no hardware mixer controls)");
    int card = -1;
    if (snd_card_next(&card) >= 0 && card >= 0) {
        char *cname = NULL;
        if (snd_card_get_name(card, &cname) == 0 && cname) {
            snprintf(card_summary, summary_len, "Primary Sound Card: %s (hw:%d)", cname, card);
            free(cname);
        }
    }

    if (snd_mixer_open(&g_app.alsa_mixer, 0) < 0) {
        g_app.alsa_mixer = NULL;
        return;
    }
    if (snd_mixer_attach(g_app.alsa_mixer, "default") < 0 ||
        snd_mixer_selem_register(g_app.alsa_mixer, NULL, NULL) < 0 ||
        snd_mixer_load(g_app.alsa_mixer) < 0) {
        snd_mixer_close(g_app.alsa_mixer);
        g_app.alsa_mixer = NULL;
        return;
    }

    const char *preferred[] = { "Master", "PCM", "Speaker", "Headphone", NULL };
    for (int p = 0; preferred[p] && !g_app.master_elem; ++p) {
        for (snd_mixer_elem_t *el = snd_mixer_first_elem(g_app.alsa_mixer);
             el; el = snd_mixer_elem_next(el)) {
            if (snd_mixer_selem_is_active(el) &&
                snd_mixer_selem_has_playback_volume(el) &&
                strcasecmp(snd_mixer_selem_get_name(el), preferred[p]) == 0) {
                g_app.master_elem = el;
                break;
            }
        }
    }
    if (!g_app.master_elem) {
        for (snd_mixer_elem_t *el = snd_mixer_first_elem(g_app.alsa_mixer);
             el; el = snd_mixer_elem_next(el)) {
            if (snd_mixer_selem_is_active(el) && snd_mixer_selem_has_playback_volume(el)) {
                g_app.master_elem = el;
                break;
            }
        }
    }
    if (g_app.master_elem) {
        snd_mixer_selem_get_playback_volume_range(g_app.master_elem,
                                                  &g_app.master_min, &g_app.master_max);
    }
}

static void sync_master_audio_widgets(void)
{
    if (!g_app.scale_master_vol || !g_app.toggle_master_mute) return;
    if (!g_app.master_elem || g_app.master_max <= g_app.master_min) {
        XtSetSensitive(g_app.scale_master_vol, False);
        XtSetSensitive(g_app.toggle_master_mute, False);
        return;
    }
    g_app.updating_audio_ui = true;
    long v = g_app.master_min;
    snd_mixer_selem_get_playback_volume(g_app.master_elem, SND_MIXER_SCHN_FRONT_LEFT, &v);
    int pct = (int)(((v - g_app.master_min) * 100L) / (g_app.master_max - g_app.master_min));
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    XmScaleSetValue(g_app.scale_master_vol, pct);

    if (snd_mixer_selem_has_playback_switch(g_app.master_elem)) {
        int sw = 1;
        snd_mixer_selem_get_playback_switch(g_app.master_elem, SND_MIXER_SCHN_FRONT_LEFT, &sw);
        XmToggleButtonSetState(g_app.toggle_master_mute, sw == 0 ? True : False, False);
    } else {
        XtSetSensitive(g_app.toggle_master_mute, False);
    }
    g_app.updating_audio_ui = false;
}

static void on_master_vol_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    if (g_app.updating_audio_ui || !g_app.master_elem) return;
    XmScaleCallbackStruct *cbs = (XmScaleCallbackStruct *)call_data;
    if (!cbs) return;
    long raw = g_app.master_min + ((long)cbs->value * (g_app.master_max - g_app.master_min)) / 100L;
    snd_mixer_selem_set_playback_volume_all(g_app.master_elem, raw);
}

static void on_master_mute_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)client_data;
    if (g_app.updating_audio_ui || !g_app.master_elem) return;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (!cbs) return;
    snd_mixer_selem_set_playback_switch_all(g_app.master_elem, cbs->set ? 0 : 1);
}

/* ---------- Launchers, About & Session ---------- */

static void on_open_mixer_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    spawn_detached("ck-mixer", NULL);
}

static void on_open_midi_player_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    spawn_detached("ck-midi", NULL);
}

static void on_open_dtstyle_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    spawn_detached("dtstyle", "-beep");
}

static void on_about_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    static Widget about_shell = NULL;
    if (!about_shell) {
        Widget nb = about_dialog_build(g_app.toplevel, "aboutSound", "About Sound & MIDI", &about_shell);
        about_add_standard_pages(nb, 1, "Sound & MIDI",
                                 "Sound & MIDI Control Panel",
                                 "General MIDI routing, SoundFont bank manager, and audio controls",
                                 True);
    }
    XtManageChild(about_shell);
    XtPopup(XtParent(about_shell), XtGrabNone);
}

static void on_save_yourself_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    if (!g_app.session_data) return;
    session_capture_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
    int cur_page = 1;
    if (g_app.notebook) {
        XtVaGetValues(g_app.notebook, XmNcurrentPageNumber, &cur_page, NULL);
    }
    session_data_set_int(g_app.session_data, "page", cur_page);
    session_save(g_app.toplevel, g_app.session_data, g_app.exec_path);
}

static void on_quit_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w; (void)client_data; (void)call_data;
    stop_test_midi();
    if (g_app.test_engine) {
        ck_midi_engine_destroy(g_app.test_engine);
        g_app.test_engine = NULL;
    }
    ck_smf_free(&g_app.test_song);
    if (g_app.alsa_mixer) {
        snd_mixer_close(g_app.alsa_mixer);
        g_app.alsa_mixer = NULL;
    }
    if (g_app.toplevel && XtDisplay(g_app.toplevel)) {
        Display *dpy = XtDisplay(g_app.toplevel);
        if (g_app.dl_backbuf != None) XFreePixmap(dpy, g_app.dl_backbuf);
        if (g_app.dl_gc) XFreeGC(dpy, g_app.dl_gc);
    }
    if (g_app.dl_rt) {
        XmRenderTableFree(g_app.dl_rt);
        g_app.dl_rt = NULL;
    }
    session_data_free(g_app.session_data);
    curl_global_cleanup();
    exit(0);
}

/* ---------- UI Construction ---------- */

static Widget create_titled_frame(Widget parent, const char *name, const char *title, Widget *out_inner_form)
{
    Widget frame = XtVaCreateManagedWidget(name, xmFrameWidgetClass, parent,
                                           XmNshadowType, XmSHADOW_ETCHED_IN,
                                           XmNmarginWidth, 8,
                                           XmNmarginHeight, 6,
                                           NULL);
    XmString xs = XmStringCreateLocalized((char *)title);
    XtVaCreateManagedWidget("frameTitle", xmLabelWidgetClass, frame,
                            XmNchildType, XmFRAME_TITLE_CHILD,
                            XmNchildHorizontalAlignment, XmALIGNMENT_BEGINNING,
                            XmNlabelString, xs,
                            NULL);
    XmStringFree(xs);

    Widget inner = XtVaCreateManagedWidget("frameForm", xmFormWidgetClass, frame,
                                           XmNfractionBase, 100,
                                           NULL);
    if (out_inner_form) *out_inner_form = inner;
    return frame;
}

static void build_midi_page(Widget notebook)
{
    Widget page = XtVaCreateManagedWidget("midiPage", xmFormWidgetClass, notebook,
                                          XmNnotebookChildType, XmPAGE,
                                          XmNpageNumber, 1,
                                          XmNmarginWidth, 10,
                                          XmNmarginHeight, 10,
                                          NULL);

    XmString tab_xs = XmStringCreateLocalized("MIDI");
    XtVaCreateManagedWidget("midiTab", xmPushButtonWidgetClass, notebook,
                            XmNnotebookChildType, XmMAJOR_TAB,
                            XmNpageNumber, 1,
                            XmNlabelString, tab_xs,
                            NULL);
    XmStringFree(tab_xs);

    /* 1. Output Routing Frame */
    Widget out_form = NULL;
    Widget out_frame = create_titled_frame(page, "outFrame", "MIDI Music Playback", &out_form);
    XtVaSetValues(out_frame,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);

    g_app.mode_pulldown = XmCreatePulldownMenu(out_form, "modePulldown", NULL, 0);
    const char *mode_labels[3] = {
        "Auto (Hardware MIDI, else FluidSynth)",
        "Built-in Wavetable Synth (FluidSynth)",
        "External ALSA / PipeWire MIDI Port"
    };
    for (int i = 0; i < 3; ++i) {
        XmString mxs = XmStringCreateLocalized((char *)mode_labels[i]);
        g_app.mode_items[i] = XtVaCreateManagedWidget("modeItem", xmPushButtonWidgetClass,
                                                      g_app.mode_pulldown,
                                                      XmNlabelString, mxs,
                                                      NULL);
        XmStringFree(mxs);
        XtAddCallback(g_app.mode_items[i], XmNactivateCallback, on_mode_select_cb, (XtPointer)(intptr_t)i);
    }

    XmString mode_lbl = XmStringCreateLocalized("Output Mode:");
    Arg oargs[8];
    int on = 0;
    XtSetArg(oargs[on], XmNlabelString, mode_lbl); on++;
    XtSetArg(oargs[on], XmNsubMenuId, g_app.mode_pulldown); on++;
    XtSetArg(oargs[on], XmNmenuHistory, g_app.mode_items[(int)g_app.cfg.output_mode]); on++;
    XtSetArg(oargs[on], XmNtopAttachment, XmATTACH_FORM); on++;
    XtSetArg(oargs[on], XmNleftAttachment, XmATTACH_FORM); on++;
    g_app.mode_option = XmCreateOptionMenu(out_form, "modeOption", oargs, on);
    XtManageChild(g_app.mode_option);
    XmStringFree(mode_lbl);

    g_app.port_pulldown = XmCreatePulldownMenu(out_form, "portPulldown", NULL, 0);
    XmString port_lbl = XmStringCreateLocalized("MIDI Port:");
    on = 0;
    XtSetArg(oargs[on], XmNlabelString, port_lbl); on++;
    XtSetArg(oargs[on], XmNsubMenuId, g_app.port_pulldown); on++;
    XtSetArg(oargs[on], XmNtopAttachment, XmATTACH_WIDGET); on++;
    XtSetArg(oargs[on], XmNtopWidget, g_app.mode_option); on++;
    XtSetArg(oargs[on], XmNtopOffset, 6); on++;
    XtSetArg(oargs[on], XmNleftAttachment, XmATTACH_FORM); on++;
    g_app.port_option = XmCreateOptionMenu(out_form, "portOption", oargs, on);
    XtManageChild(g_app.port_option);
    XmStringFree(port_lbl);

    XmString ref_xs = XmStringCreateLocalized("Refresh Ports");
    Widget btn_refresh = XtVaCreateManagedWidget("btnRefreshPorts", xmPushButtonWidgetClass, out_form,
                                                 XmNlabelString, ref_xs,
                                                 XmNmarginWidth, 10,
                                                 XmNmarginHeight, 4,
                                                 XmNtopAttachment, XmATTACH_OPPOSITE_WIDGET,
                                                 XmNtopWidget, g_app.port_option,
                                                 XmNbottomAttachment, XmATTACH_OPPOSITE_WIDGET,
                                                 XmNbottomWidget, g_app.port_option,
                                                 XmNleftAttachment, XmATTACH_WIDGET,
                                                 XmNleftWidget, g_app.port_option,
                                                 XmNleftOffset, 10,
                                                 NULL);
    XmStringFree(ref_xs);
    XtAddCallback(btn_refresh, XmNactivateCallback, on_refresh_ports_cb, NULL);

    g_app.resolved_label = XtVaCreateManagedWidget("resolvedLabel", xmLabelWidgetClass, out_form,
                                                   XmNalignment, XmALIGNMENT_BEGINNING,
                                                   XmNrecomputeSize, False,
                                                   XmNtopAttachment, XmATTACH_WIDGET,
                                                   XmNtopWidget, g_app.port_option,
                                                   XmNtopOffset, 8,
                                                   XmNleftAttachment, XmATTACH_FORM,
                                                   XmNrightAttachment, XmATTACH_FORM,
                                                   XmNbottomAttachment, XmATTACH_FORM,
                                                   NULL);
    set_label_text(g_app.resolved_label, "Active Route: ---");

    /* 3. Synth Options & Test Frame (anchored at bottom of MIDI page) */
    Widget syn_form = NULL;
    Widget syn_frame = create_titled_frame(page, "synFrame", "Synthesizer & Virtual Port", &syn_form);
    XtVaSetValues(syn_frame,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  NULL);

    Widget toggles_rc = XtVaCreateManagedWidget("synToggles", xmRowColumnWidgetClass, syn_form,
                                                XmNorientation, XmHORIZONTAL,
                                                XmNspacing, 16,
                                                XmNtopAttachment, XmATTACH_FORM,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                NULL);

    XmString rev_xs = XmStringCreateLocalized("Reverb");
    g_app.toggle_reverb = XtVaCreateManagedWidget("toggleReverb", xmToggleButtonWidgetClass, toggles_rc,
                                                  XmNlabelString, rev_xs,
                                                  XmNset, g_app.cfg.reverb ? True : False,
                                                  NULL);
    XmStringFree(rev_xs);
    XtAddCallback(g_app.toggle_reverb, XmNvalueChangedCallback, on_synth_param_cb, NULL);

    XmString cho_xs = XmStringCreateLocalized("Chorus");
    g_app.toggle_chorus = XtVaCreateManagedWidget("toggleChorus", xmToggleButtonWidgetClass, toggles_rc,
                                                  XmNlabelString, cho_xs,
                                                  XmNset, g_app.cfg.chorus ? True : False,
                                                  NULL);
    XmStringFree(cho_xs);
    XtAddCallback(g_app.toggle_chorus, XmNvalueChangedCallback, on_synth_param_cb, NULL);

    XmString test_xs = XmStringCreateLocalized("Test MIDI");
    g_app.btn_test_midi = XtVaCreateManagedWidget("btnTestMidi", xmPushButtonWidgetClass, syn_form,
                                                  XmNlabelString, test_xs,
                                                  XmNtopAttachment, XmATTACH_FORM,
                                                  XmNrightAttachment, XmATTACH_FORM,
                                                  XmNmarginWidth, 14,
                                                  XmNmarginHeight, 4,
                                                  NULL);
    XmStringFree(test_xs);
    XtAddCallback(g_app.btn_test_midi, XmNactivateCallback, on_test_midi_cb, NULL);

    XmString gain_xs = XmStringCreateLocalized("Synth Gain (%):");
    g_app.scale_gain = XtVaCreateManagedWidget("scaleGain", xmScaleWidgetClass, syn_form,
                                               XmNtitleString, gain_xs,
                                               XmNorientation, XmHORIZONTAL,
                                               XmNshowValue, True,
                                               XmNminimum, 10,
                                               XmNmaximum, 200,
                                               XmNvalue, g_app.cfg.gain_percent,
                                               XmNtopAttachment, XmATTACH_WIDGET,
                                               XmNtopWidget, toggles_rc,
                                               XmNtopOffset, 4,
                                               XmNleftAttachment, XmATTACH_FORM,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               NULL);
    XmStringFree(gain_xs);
    XtAddCallback(g_app.scale_gain, XmNvalueChangedCallback, on_synth_param_cb, NULL);

    XmString dm_xs = XmStringCreateLocalized("Enable Virtual MIDI Port ('CK Core Synth') for external apps");
    g_app.toggle_daemon = XtVaCreateManagedWidget("toggleDaemon", xmToggleButtonWidgetClass, syn_form,
                                                  XmNlabelString, dm_xs,
                                                  XmNset, g_app.cfg.virtual_port ? True : False,
                                                  XmNtopAttachment, XmATTACH_WIDGET,
                                                  XmNtopWidget, g_app.scale_gain,
                                                  XmNtopOffset, 4,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  XmNbottomAttachment, XmATTACH_FORM,
                                                  NULL);
    XmStringFree(dm_xs);
    XtAddCallback(g_app.toggle_daemon, XmNvalueChangedCallback, on_synth_param_cb, (XtPointer)1);

    /* 2. SoundFont Bank Frame (fills flexible middle area) */
    Widget sf_form = NULL;
    Widget sf_frame = create_titled_frame(page, "sfFrame", "General MIDI SoundFont Banks (.sf2 / .sf3)", &sf_form);
    XtVaSetValues(sf_frame,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, out_frame,
                  XmNtopOffset, 6,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, syn_frame,
                  XmNbottomOffset, 6,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);

    Widget sf_btns = XtVaCreateManagedWidget("sfButtons", xmRowColumnWidgetClass, sf_form,
                                             XmNorientation, XmHORIZONTAL,
                                             XmNpacking, XmPACK_TIGHT,
                                             XmNspacing, 10,
                                             XmNmarginWidth, 0,
                                             XmNbottomAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             NULL);

    XmString b1 = XmStringCreateLocalized("Set Active");
    g_app.btn_sf_use = XtVaCreateManagedWidget("btnSfUse", xmPushButtonWidgetClass, sf_btns,
                                               XmNlabelString, b1,
                                               XmNmarginWidth, 12,
                                               XmNmarginHeight, 4,
                                               NULL);
    XmStringFree(b1);
    XtAddCallback(g_app.btn_sf_use, XmNactivateCallback, on_sf_use_cb, NULL);

    XmString b2 = XmStringCreateLocalized("Download...");
    g_app.btn_sf_download = XtVaCreateManagedWidget("btnSfDownload", xmPushButtonWidgetClass, sf_btns,
                                                    XmNlabelString, b2,
                                                    XmNmarginWidth, 12,
                                                    XmNmarginHeight, 4,
                                                    NULL);
    XmStringFree(b2);
    XtAddCallback(g_app.btn_sf_download, XmNactivateCallback, on_sf_download_cb, NULL);

    XmString b3 = XmStringCreateLocalized("Add Custom...");
    g_app.btn_sf_add = XtVaCreateManagedWidget("btnSfAdd", xmPushButtonWidgetClass, sf_btns,
                                               XmNlabelString, b3,
                                               XmNmarginWidth, 12,
                                               XmNmarginHeight, 4,
                                               NULL);
    XmStringFree(b3);
    XtAddCallback(g_app.btn_sf_add, XmNactivateCallback, on_sf_add_cb, NULL);

    XmString b4 = XmStringCreateLocalized("Remove");
    g_app.btn_sf_remove = XtVaCreateManagedWidget("btnSfRemove", xmPushButtonWidgetClass, sf_btns,
                                                  XmNlabelString, b4,
                                                  XmNmarginWidth, 12,
                                                  XmNmarginHeight, 4,
                                                  NULL);
    XmStringFree(b4);
    XtAddCallback(g_app.btn_sf_remove, XmNactivateCallback, on_sf_remove_cb, NULL);

    g_app.sf_detail_label = XtVaCreateManagedWidget("sfDetailLabel", xmLabelWidgetClass, sf_form,
                                                    XmNalignment, XmALIGNMENT_BEGINNING,
                                                    XmNrecomputeSize, False,
                                                    XmNbottomAttachment, XmATTACH_WIDGET,
                                                    XmNbottomWidget, sf_btns,
                                                    XmNbottomOffset, 8,
                                                    XmNleftAttachment, XmATTACH_FORM,
                                                    XmNrightAttachment, XmATTACH_FORM,
                                                    NULL);
    set_label_text(g_app.sf_detail_label, "Select a SoundFont bank above.");

    Arg largs[10];
    int ln = 0;
    XtSetArg(largs[ln], XmNselectionPolicy, XmBROWSE_SELECT); ln++;
    XtSetArg(largs[ln], XmNvisibleItemCount, 6); ln++;
    XtSetArg(largs[ln], XmNlistSizePolicy, XmCONSTANT); ln++;
    g_app.sf_list = XmCreateScrolledList(sf_form, "sfList", largs, ln);
    XtVaSetValues(XtParent(g_app.sf_list),
                  XmNheight, ck_dpi_scale_dim(155, ck_dpi_get_widget_scale(g_app.toplevel)),
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, g_app.sf_detail_label,
                  XmNbottomOffset, 8,
                  NULL);
    XtManageChild(g_app.sf_list);
    XtAddCallback(g_app.sf_list, XmNbrowseSelectionCallback, on_sf_select_cb, NULL);
    XtAddCallback(g_app.sf_list, XmNdefaultActionCallback, on_sf_use_cb, NULL);
}

static void build_audio_page(Widget notebook, const char *card_summary)
{
    Widget page = XtVaCreateManagedWidget("audioPage", xmFormWidgetClass, notebook,
                                          XmNnotebookChildType, XmPAGE,
                                          XmNpageNumber, 2,
                                          XmNmarginWidth, 10,
                                          XmNmarginHeight, 10,
                                          NULL);

    XmString tab_xs = XmStringCreateLocalized("Audio");
    XtVaCreateManagedWidget("audioTab", xmPushButtonWidgetClass, notebook,
                            XmNnotebookChildType, XmMAJOR_TAB,
                            XmNpageNumber, 2,
                            XmNlabelString, tab_xs,
                            NULL);
    XmStringFree(tab_xs);

    Widget hw_form = NULL;
    Widget hw_frame = create_titled_frame(page, "audioHwFrame", "Playback Volume & Device", &hw_form);
    XtVaSetValues(hw_frame,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);

    g_app.audio_card_label = XtVaCreateManagedWidget("audioCardLabel", xmLabelWidgetClass, hw_form,
                                                     XmNalignment, XmALIGNMENT_BEGINNING,
                                                     XmNtopAttachment, XmATTACH_FORM,
                                                     XmNleftAttachment, XmATTACH_FORM,
                                                     XmNrightAttachment, XmATTACH_FORM,
                                                     NULL);
    set_label_text(g_app.audio_card_label, card_summary);

    XmString vol_xs = XmStringCreateLocalized("Master Playback Volume (%):");
    g_app.scale_master_vol = XtVaCreateManagedWidget("scaleMasterVol", xmScaleWidgetClass, hw_form,
                                                     XmNtitleString, vol_xs,
                                                     XmNorientation, XmHORIZONTAL,
                                                     XmNshowValue, True,
                                                     XmNminimum, 0,
                                                     XmNmaximum, 100,
                                                     XmNvalue, 75,
                                                     XmNtopAttachment, XmATTACH_WIDGET,
                                                     XmNtopWidget, g_app.audio_card_label,
                                                     XmNtopOffset, 10,
                                                     XmNleftAttachment, XmATTACH_FORM,
                                                     XmNrightAttachment, XmATTACH_FORM,
                                                     NULL);
    XmStringFree(vol_xs);
    XtAddCallback(g_app.scale_master_vol, XmNvalueChangedCallback, on_master_vol_cb, NULL);
    XtAddCallback(g_app.scale_master_vol, XmNdragCallback, on_master_vol_cb, NULL);

    XmString mute_xs = XmStringCreateLocalized("Mute Master Output");
    g_app.toggle_master_mute = XtVaCreateManagedWidget("toggleMasterMute", xmToggleButtonWidgetClass, hw_form,
                                                       XmNlabelString, mute_xs,
                                                       XmNtopAttachment, XmATTACH_WIDGET,
                                                       XmNtopWidget, g_app.scale_master_vol,
                                                       XmNtopOffset, 8,
                                                       XmNleftAttachment, XmATTACH_FORM,
                                                       XmNbottomAttachment, XmATTACH_FORM,
                                                       NULL);
    XmStringFree(mute_xs);
    XtAddCallback(g_app.toggle_master_mute, XmNvalueChangedCallback, on_master_mute_cb, NULL);

    Widget tools_form = NULL;
    Widget tools_frame = create_titled_frame(page, "audioToolsFrame", "Desktop Audio Utilities", &tools_form);
    XtVaSetValues(tools_frame,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, hw_frame,
                  XmNtopOffset, 12,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);

    Widget rc = XtVaCreateManagedWidget("toolsRc", xmRowColumnWidgetClass, tools_form,
                                        XmNorientation, XmVERTICAL,
                                        XmNspacing, 8,
                                        XmNtopAttachment, XmATTACH_FORM,
                                        XmNbottomAttachment, XmATTACH_FORM,
                                        XmNleftAttachment, XmATTACH_FORM,
                                        NULL);

    XmString mx_xs = XmStringCreateLocalized("Open Multi-Channel Volume Control (ck-mixer)...");
    Widget btn_mixer = XtVaCreateManagedWidget("btnOpenMixer", xmPushButtonWidgetClass, rc,
                                               XmNlabelString, mx_xs,
                                               XmNmarginWidth, 12,
                                               XmNmarginHeight, 4,
                                               NULL);
    XmStringFree(mx_xs);
    XtAddCallback(btn_mixer, XmNactivateCallback, on_open_mixer_cb, NULL);

    XmString mp_xs = XmStringCreateLocalized("Open MIDI Player (ck-midi)...");
    Widget btn_midi = XtVaCreateManagedWidget("btnOpenMidi", xmPushButtonWidgetClass, rc,
                                              XmNlabelString, mp_xs,
                                              XmNmarginWidth, 12,
                                              XmNmarginHeight, 4,
                                              NULL);
    XmStringFree(mp_xs);
    XtAddCallback(btn_midi, XmNactivateCallback, on_open_midi_player_cb, NULL);

    XmString bs_xs = XmStringCreateLocalized("Open Style Manager System Bell (dtstyle)...");
    Widget btn_bell = XtVaCreateManagedWidget("btnOpenBell", xmPushButtonWidgetClass, rc,
                                              XmNlabelString, bs_xs,
                                              XmNmarginWidth, 12,
                                              XmNmarginHeight, 4,
                                              NULL);
    XmStringFree(bs_xs);
    XtAddCallback(btn_bell, XmNactivateCallback, on_open_dtstyle_cb, NULL);
}

static bool play_stereo_pcm_sink(const int16_t *stereo_pcm, size_t frames, int sample_rate)
{
    if (!stereo_pcm || frames == 0) return false;

    /* 1. Try PulseAudio / PipeWire-Pulse first with explicit prebuffering */
    pa_sample_spec ss = {
        .format = PA_SAMPLE_S16LE,
        .rate = (uint32_t)sample_rate,
        .channels = 2,
    };
    size_t byte_len = frames * 2 * sizeof(int16_t);
    pa_buffer_attr battr = {
        .maxlength = (uint32_t)-1,
        .tlength = 16384,
        .prebuf = (uint32_t)(byte_len < 8192 ? byte_len : 8192),
        .minreq = (uint32_t)-1,
        .fragsize = (uint32_t)-1,
    };

    int pa_err = 0;
    pa_simple *pa = pa_simple_new(NULL, "CDE System Bell", PA_STREAM_PLAYBACK,
                                  NULL, "System Bell", &ss, NULL, &battr, &pa_err);
    if (pa) {
        static const int16_t tail_silence[2048 * 2] = {0};
        bool ok = (pa_simple_write(pa, stereo_pcm, byte_len, &pa_err) == 0);
        if (ok) (void)pa_simple_write(pa, tail_silence, sizeof(tail_silence), &pa_err);
        if (ok) pa_simple_drain(pa, &pa_err);
        pa_simple_free(pa);
        if (ok) return true;
    }

    /* 2. Fallback to ALSA PCM default */
    snd_pcm_t *pcm = NULL;
    if (snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0) >= 0 && pcm) {
        if (snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                               2, (unsigned int)sample_rate, 1, 60000) >= 0) {
            snd_pcm_sframes_t written = snd_pcm_writei(pcm, stereo_pcm, (snd_pcm_uframes_t)frames);
            if (written < 0) {
                snd_pcm_recover(pcm, (int)written, 1);
                written = snd_pcm_writei(pcm, stereo_pcm, (snd_pcm_uframes_t)frames);
            }
            snd_pcm_drain(pcm);
            snd_pcm_close(pcm);
            return written > 0;
        }
        snd_pcm_close(pcm);
    }
    return false;
}

static void load_dt_beep_defaults(bool *out_midi, int *out_gm_prog,
                                  int *out_vol, int *out_pitch, int *out_dur_ms)
{
    *out_midi = false;
    *out_gm_prog = 14; /* Tubular Bells */
    *out_vol = 50;
    *out_pitch = 400;
    *out_dur_ms = 100;

    const char *home = getenv("HOME");
    if (!home || !home[0]) return;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/.dt/beep.conf", home);
    FILE *fp = fopen(path, "r");
    if (!fp) return;

    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p == '#' || *p == '\0') continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = p;
        char *v = eq + 1;
        char *end = v + strlen(v);
        while (end > v && isspace((unsigned char)end[-1])) *--end = '\0';
        if (strcasecmp(k, "mode") == 0) {
            *out_midi = (strcasecmp(v, "midi") == 0);
        } else if (strcasecmp(k, "gm_program") == 0) {
            int g = atoi(v);
            if (g >= 0 && g <= 127) *out_gm_prog = g;
        } else if (strcasecmp(k, "volume") == 0) {
            int vol = atoi(v);
            if (vol >= 0 && vol <= 100) *out_vol = vol;
        } else if (strcasecmp(k, "pitch") == 0) {
            int hz = atoi(v);
            if (hz >= 50 && hz <= 9000) *out_pitch = hz;
        } else if (strcasecmp(k, "duration_ms") == 0) {
            int d = atoi(v);
            if (d >= 30 && d <= 2000) *out_dur_ms = d;
        }
    }
    fclose(fp);
}

static int run_cli_system_bell(int argc, char **argv)
{
    bool use_midi = false;
    int gm_prog = 14;
    int vol_pct = 50;
    int pitch_hz = 400;
    int dur_ms = 100;
    load_dt_beep_defaults(&use_midi, &gm_prog, &vol_pct, &pitch_hz, &dur_ms);

    /* Positional overrides after --bell: [vol_pct] [pitch_hz] [dur_ms] [tone|midi] [gm_program] */
    if (argc >= 3 && argv[2][0] != '\0') vol_pct = atoi(argv[2]);
    if (argc >= 4 && argv[3][0] != '\0') pitch_hz = atoi(argv[3]);
    if (argc >= 5 && argv[4][0] != '\0') dur_ms = atoi(argv[4]);
    if (argc >= 6 && argv[5][0] != '\0') use_midi = (strcasecmp(argv[5], "midi") == 0);
    if (argc >= 7 && argv[6][0] != '\0') gm_prog = atoi(argv[6]);

    if (vol_pct <= 0) return 0;
    if (vol_pct > 100) vol_pct = 100;
    if (pitch_hz < 50) pitch_hz = 50;
    if (pitch_hz > 9000) pitch_hz = 9000;
    if (dur_ms < 40) dur_ms = 40;
    if (dur_ms > 2000) dur_ms = 2000;
    if (gm_prog < 0) gm_prog = 0;
    if (gm_prog > 127) gm_prog = 127;

    const int sample_rate = 48000;
    const size_t max_frames = (size_t)sample_rate * 3; /* up to 3.0s */
    int16_t *pcm = calloc(max_frames * 2, sizeof(int16_t));
    if (!pcm) return 1;

    if (use_midi) {
        CkMidiConfig cfg;
        ck_midi_config_load(&cfg);
        int note = ck_midi_hz_to_note(pitch_hz);
        int vel = (vol_pct * 127 + 50) / 100;
        if (vel < 1) vel = 1;
        if (vel > 127) vel = 127;

        /* 1. Live ALSA Sequencer hardware or running "CK Core Synth" daemon */
        if (ck_midi_play_alsa_seq_bell(&cfg, gm_prog, note, vel, dur_ms)) {
            free(pcm);
            return 0;
        }

        /* 2. Direct FluidSynth SoundFont note render */
        size_t midi_frames = ck_midi_render_fluidsynth_bell_pcm(&cfg, gm_prog, note, vel, dur_ms,
                                                                sample_rate, pcm, max_frames);
        if (midi_frames > 0) {
            play_stereo_pcm_sink(pcm, midi_frames, sample_rate);
            free(pcm);
            return 0;
        }
        /* If no SoundFont is installed yet, fall back gracefully to classic tone */
    }

    size_t tone_frames = ck_midi_synthesize_bell_pcm(vol_pct, pitch_hz, dur_ms,
                                                     sample_rate, pcm, max_frames);
    if (tone_frames > 0) {
        play_stereo_pcm_sink(pcm, tone_frames, sample_rate);
    }
    free(pcm);
    return 0;
}

static void apply_sound_dpi_metrics(double scale, Boolean resize_shell)
{
    if (!g_app.toplevel) return;
    if (scale < 0.5) scale = 1.0;

    Screen *scr = XtScreen(g_app.toplevel);
    int max_w = scr ? (WidthOfScreen(scr) - 32) : 1600;
    int max_h = scr ? (HeightOfScreen(scr) - 64) : 1200;
    if (max_w < 320) max_w = 320;
    if (max_h < 320) max_h = 320;

    Dimension want_w = ck_dpi_scale_dim(740, scale);
    Dimension want_h = ck_dpi_scale_dim(780, scale);
    Dimension min_w  = ck_dpi_scale_dim(680, scale);
    Dimension min_h  = ck_dpi_scale_dim(740, scale);
    if ((int)want_w > max_w) want_w = (Dimension)max_w;
    if ((int)want_h > max_h) want_h = (Dimension)max_h;
    if (min_w > want_w) min_w = want_w;
    if (min_h > want_h) min_h = want_h;

    if (g_app.sf_list && XtParent(g_app.sf_list)) {
        XtVaSetValues(XtParent(g_app.sf_list),
                      XmNheight, ck_dpi_scale_dim(155, scale),
                      NULL);
    }

    if (resize_shell) {
        XtVaSetValues(g_app.toplevel,
                      XmNminWidth, min_w,
                      XmNminHeight, min_h,
                      XmNwidth, want_w,
                      XmNheight, want_h,
                      NULL);
    } else {
        XtVaSetValues(g_app.toplevel,
                      XmNminWidth, min_w,
                      XmNminHeight, min_h,
                      NULL);
    }
}

static void on_sound_scale_change(Widget w, double old_scale, double new_scale, XtPointer closure)
{
    (void)w;
    (void)closure;
    if (new_scale <= 0.25 || (old_scale > 0.25 && new_scale == old_scale))
        return;
    apply_sound_dpi_metrics(new_scale, True);
}

int main(int argc, char **argv)
{
    if (argc >= 2 && strcmp(argv[1], "--bell") == 0) {
        return run_cli_system_bell(argc, argv);
    }

    memset(&g_app, 0, sizeof(g_app));
    g_app.initial_page = 1;
    g_app.selected_sf_idx = -1;

    ssize_t exe_n = readlink("/proc/self/exe", g_app.exec_path, sizeof(g_app.exec_path) - 1);
    if (exe_n > 0) g_app.exec_path[exe_n] = '\0';
    else snprintf(g_app.exec_path, sizeof(g_app.exec_path), "%s", argv[0]);

    char *session_id = session_parse_argument(&argc, argv);
    g_app.session_data = session_data_create(session_id);
    free(session_id);

    {
        int out_argc = 1;
        for (int i = 1; i < argc; ++i) {
            if (strcmp(argv[i], "--tab") == 0 && i + 1 < argc) {
                const char *t = argv[++i];
                if (strcasecmp(t, "audio") == 0) g_app.initial_page = 2;
                else g_app.initial_page = 1;
                continue;
            }
            argv[out_argc++] = argv[i];
        }
        argv[out_argc] = NULL;
        argc = out_argc;
    }

    curl_global_init(CURL_GLOBAL_DEFAULT);
    ck_midi_config_load(&g_app.cfg);

    char card_summary[256];
    init_alsa_master_mixer(card_summary, sizeof(card_summary));

    XtSetLanguageProc(NULL, NULL, NULL);
    g_app.toplevel = XtVaAppInitialize(&g_app.app_ctx, "CkSound", NULL, 0,
                                       &argc, argv, NULL,
                                       XmNtitle, "Sound & MIDI",
                                       XmNiconName, "Sound & MIDI",
                                       XmNbaseWidth, 0,
                                       XmNbaseHeight, 0,
                                       XmNwidth, 740,
                                       XmNheight, 780,
                                       XmNminWidth, 680,
                                       XmNminHeight, 740,
                                       NULL);

    bool loaded_session = false;
    if (session_load(g_app.toplevel, g_app.session_data)) {
        session_apply_geometry(g_app.toplevel, g_app.session_data, "x", "y", "w", "h");
        g_app.initial_page = session_data_get_int(g_app.session_data, "page", g_app.initial_page);
        loaded_session = true;
    }

    Widget main_form = XtVaCreateManagedWidget("mainForm", xmFormWidgetClass, g_app.toplevel, NULL);

    /* Menu bar */
    Widget menubar = XmCreateMenuBar(main_form, "menubar", NULL, 0);
    XtVaSetValues(menubar,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(menubar);

    Widget file_menu = XmCreatePulldownMenu(menubar, "fileMenu", NULL, 0);
    XmString file_xs = XmStringCreateLocalized("File");
    XtVaCreateManagedWidget("fileCascade", xmCascadeButtonWidgetClass, menubar,
                            XmNlabelString, file_xs,
                            XmNmnemonic, 'F',
                            XmNsubMenuId, file_menu,
                            NULL);
    XmStringFree(file_xs);

    XmString fm_midi = XmStringCreateLocalized("Open MIDI Player...");
    Widget mi_midi = XtVaCreateManagedWidget("miMidi", xmPushButtonWidgetClass, file_menu,
                                             XmNlabelString, fm_midi, NULL);
    XmStringFree(fm_midi);
    XtAddCallback(mi_midi, XmNactivateCallback, on_open_midi_player_cb, NULL);

    XmString fm_mix = XmStringCreateLocalized("Open Volume Control...");
    Widget mi_mix = XtVaCreateManagedWidget("miMix", xmPushButtonWidgetClass, file_menu,
                                            XmNlabelString, fm_mix, NULL);
    XmStringFree(fm_mix);
    XtAddCallback(mi_mix, XmNactivateCallback, on_open_mixer_cb, NULL);

    XtVaCreateManagedWidget("sep", xmSeparatorWidgetClass, file_menu, NULL);

    XmString fm_exit = XmStringCreateLocalized("Exit");
    XmString acc_exit = XmStringCreateLocalized("Ctrl+Q");
    Widget mi_exit = XtVaCreateManagedWidget("miExit", xmPushButtonWidgetClass, file_menu,
                                             XmNlabelString, fm_exit,
                                             XmNaccelerator, "Ctrl<Key>q",
                                             XmNacceleratorText, acc_exit,
                                             NULL);
    XmStringFree(fm_exit);
    XmStringFree(acc_exit);
    XtAddCallback(mi_exit, XmNactivateCallback, on_quit_cb, NULL);

    Widget help_menu = XmCreatePulldownMenu(menubar, "helpMenu", NULL, 0);
    XmString help_xs = XmStringCreateLocalized("Help");
    Widget help_cascade = XtVaCreateManagedWidget("helpCascade", xmCascadeButtonWidgetClass, menubar,
                                                  XmNlabelString, help_xs,
                                                  XmNmnemonic, 'H',
                                                  XmNsubMenuId, help_menu,
                                                  NULL);
    XmStringFree(help_xs);
    XtVaSetValues(menubar, XmNmenuHelpWidget, help_cascade, NULL);

    XmString hm_about = XmStringCreateLocalized("About Sound & MIDI...");
    Widget mi_about = XtVaCreateManagedWidget("miAbout", xmPushButtonWidgetClass, help_menu,
                                              XmNlabelString, hm_about, NULL);
    XmStringFree(hm_about);
    XtAddCallback(mi_about, XmNactivateCallback, on_about_cb, NULL);

    /* Bottom status + OK / Apply / Close bar */
    Widget bottom_bar = XtVaCreateManagedWidget("bottomBar", xmFormWidgetClass, main_form,
                                                XmNbottomAttachment, XmATTACH_FORM,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                XmNmarginWidth, 10,
                                                XmNmarginHeight, 8,
                                                NULL);

    XmString close_xs = XmStringCreateLocalized("Close");
    Widget btn_close = XtVaCreateManagedWidget("btnClose", xmPushButtonWidgetClass, bottom_bar,
                                               XmNlabelString, close_xs,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               XmNtopAttachment, XmATTACH_FORM,
                                               XmNbottomAttachment, XmATTACH_FORM,
                                               XmNmarginWidth, 14,
                                               NULL);
    XmStringFree(close_xs);
    XtAddCallback(btn_close, XmNactivateCallback, on_quit_cb, NULL);

    XmString apply_xs = XmStringCreateLocalized("Apply");
    Widget btn_apply = XtVaCreateManagedWidget("btnApply", xmPushButtonWidgetClass, bottom_bar,
                                               XmNlabelString, apply_xs,
                                               XmNrightAttachment, XmATTACH_WIDGET,
                                               XmNrightWidget, btn_close,
                                               XmNrightOffset, 8,
                                               XmNtopAttachment, XmATTACH_FORM,
                                               XmNbottomAttachment, XmATTACH_FORM,
                                               XmNmarginWidth, 14,
                                               NULL);
    XmStringFree(apply_xs);
    XtAddCallback(btn_apply, XmNactivateCallback, on_apply_cb, NULL);

    XmString ok_xs = XmStringCreateLocalized("OK");
    Widget btn_ok = XtVaCreateManagedWidget("btnOk", xmPushButtonWidgetClass, bottom_bar,
                                            XmNlabelString, ok_xs,
                                            XmNrightAttachment, XmATTACH_WIDGET,
                                            XmNrightWidget, btn_apply,
                                            XmNrightOffset, 8,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNbottomAttachment, XmATTACH_FORM,
                                            XmNmarginWidth, 18,
                                            NULL);
    XmStringFree(ok_xs);
    XtAddCallback(btn_ok, XmNactivateCallback, on_ok_cb, NULL);

    g_app.status_label = XtVaCreateManagedWidget("statusLabel", xmLabelWidgetClass, bottom_bar,
                                                 XmNalignment, XmALIGNMENT_BEGINNING,
                                                 XmNrecomputeSize, False,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_WIDGET,
                                                 XmNrightWidget, btn_ok,
                                                 XmNrightOffset, 10,
                                                 XmNtopAttachment, XmATTACH_FORM,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 NULL);
    set_status("Ready.");

    Widget sep = XtVaCreateManagedWidget("bottomSep", xmSeparatorWidgetClass, main_form,
                                         XmNbottomAttachment, XmATTACH_WIDGET,
                                         XmNbottomWidget, bottom_bar,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         NULL);

    /* XmNotebook */
    g_app.notebook = XtVaCreateManagedWidget("notebook", xmNotebookWidgetClass, main_form,
                                             XmNorientation, XmVERTICAL,
                                             XmNbindingType, XmNONE,
                                             XmNbackPagePlacement, XmTOP_RIGHT,
                                             XmNbackPageSize, 0,
                                             XmNtopAttachment, XmATTACH_WIDGET,
                                             XmNtopWidget, menubar,
                                             XmNtopOffset, 6,
                                             XmNbottomAttachment, XmATTACH_WIDGET,
                                             XmNbottomWidget, sep,
                                             XmNbottomOffset, 6,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             XmNleftOffset, 8,
                                             XmNrightAttachment, XmATTACH_FORM,
                                             XmNrightOffset, 8,
                                             NULL);
    Widget scroller = XtNameToWidget(g_app.notebook, "PageScroller");
    if (scroller) XtUnmanageChild(scroller);

    build_midi_page(g_app.notebook);
    build_audio_page(g_app.notebook, card_summary);

    rebuild_port_menu();
    refresh_soundfont_list();
    sync_master_audio_widgets();

    apply_sound_dpi_metrics(ck_dpi_get_widget_scale(g_app.toplevel), !loaded_session);
    ck_dpi_register_scale_change(g_app.toplevel, on_sound_scale_change, NULL);

    XtRealizeWidget(g_app.toplevel);
    if (g_app.initial_page == 2) {
        XtVaSetValues(g_app.notebook, XmNcurrentPageNumber, 2, NULL);
    }
    {
        Display *dpy = XtDisplay(g_app.toplevel);
        int scount = 0;
        XIconSize *sizes = NULL;
        int max_w = 48;
        if (XGetIconSizes(dpy, RootWindow(dpy, DefaultScreen(dpy)), &sizes, &scount) && sizes && scount > 0) {
            max_w = sizes[0].max_width > 0 ? sizes[0].max_width : sizes[0].min_width;
            XFree(sizes);
        }
        about_set_window_icon_from_xpm(g_app.toplevel, max_w <= 32 ? ck_sound_m_pm : ck_sound_l_pm);
    }

    Atom wm_delete = XmInternAtom(XtDisplay(g_app.toplevel), "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_delete, on_quit_cb, NULL);

    Atom wm_save = XmInternAtom(XtDisplay(g_app.toplevel), "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_save, on_save_yourself_cb, NULL);

    XtAppMainLoop(g_app.app_ctx);
    return 0;
}
