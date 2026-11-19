/*
 * ck-admin.c - CK Core CDE Motif System Administration Dialog
 *              XmTabStack console for Default Applications (mimeapps.list),
 *              Date/Time & NTP (org.freedesktop.timedate1), and Firmware
 *              Updates (org.freedesktop.fwupd), with CDE -session support.
 */

#define _GNU_SOURCE
#include "ck-admin.h"

#include "../shared/about_dialog.h"
#include "../shared/session_utils.h"

#include <Dt/Dt.h>
#include <Dt/Session.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <Xm/CascadeB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/List.h>
#include <Xm/MainW.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/RowColumn.h>
#include <Xm/SeparatoG.h>
#include <Xm/TabStack.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

typedef struct {
    XtAppContext app_ctx;
    Display     *dpy;
    Widget       toplevel;
    Widget       main_win;
    Widget       tab_stack;
    Widget       tab_pages[CK_ADMIN_TAB_COUNT];
    Widget       status_lbl;

    /* Tab 0: Default Applications */
    Widget       def_path_lbl;
    Widget       def_opt_menus[CK_DEFAULT_COUNT];
    Widget       def_pulldowns[CK_DEFAULT_COUNT];
    Widget       def_items[CK_DEFAULT_COUNT][CK_ADMIN_MAX_CANDIDATES];
    int          def_item_counts[CK_DEFAULT_COUNT];

    /* Tab 1: Date, Time & NTP */
    Widget       dt_info_lbl;
    Widget       dt_ntp_toggle;
    Widget       dt_filter_tf;
    Widget       dt_tz_list;
    char         dt_filtered_tzs[CK_ADMIN_MAX_TIMEZONES][80];
    int          dt_filtered_count;
    char         dt_selected_tz[128];

    /* Tab 2: Firmware Updates */
    Widget       fw_hdr_lbl;
    Widget       fw_dev_list;
    Widget       fw_detail_lbl;
    int          fw_selected_idx;

    CkAdminModel model;
    CkAdminTab   current_tab;

    SessionData *session_data;
    char         exec_path[PATH_MAX];

    Atom         atom_state;
    Atom         atom_ipc;
    Atom         atom_utf8;
} CkAdminApp;

static CkAdminApp g_adm = {0};

static void refresh_ui_all(void);
static void publish_admin_state(void);

static const char *tab_to_slug(CkAdminTab tab) {
    switch (tab) {
        case CK_ADMIN_TAB_DEFAULT_APPS: return "default-apps";
        case CK_ADMIN_TAB_DATETIME:     return "datetime";
        case CK_ADMIN_TAB_FIRMWARE:     return "firmware";
        default:                        return "default-apps";
    }
}

static CkAdminTab parse_tab_slug(const char *s) {
    if (!s) return CK_ADMIN_TAB_DEFAULT_APPS;
    if (strcasecmp(s, "datetime") == 0 || strcasecmp(s, "time") == 0 || strcasecmp(s, "ntp") == 0) {
        return CK_ADMIN_TAB_DATETIME;
    }
    if (strcasecmp(s, "firmware") == 0 || strcasecmp(s, "fwupd") == 0) {
        return CK_ADMIN_TAB_FIRMWARE;
    }
    return CK_ADMIN_TAB_DEFAULT_APPS;
}

static CkAdminTab query_selected_tab(void) {
    if (!g_adm.tab_stack) return g_adm.current_tab;
    Widget sel = XmTabStackGetSelectedTab(g_adm.tab_stack);
    for (int i = 0; i < CK_ADMIN_TAB_COUNT; ++i) {
        if (sel && sel == g_adm.tab_pages[i]) {
            g_adm.current_tab = (CkAdminTab)i;
            return g_adm.current_tab;
        }
    }
    return g_adm.current_tab;
}

static void select_admin_tab(CkAdminTab tab) {
    if (tab < 0 || tab >= CK_ADMIN_TAB_COUNT) tab = CK_ADMIN_TAB_DEFAULT_APPS;
    g_adm.current_tab = tab;
    if (g_adm.tab_pages[tab]) {
        XmTabStackSelectTab(g_adm.tab_pages[tab], False);
    }
    publish_admin_state();
}

static void set_label(Widget w, const char *txt) {
    if (!w) return;
    XmString xs = XmStringCreateLocalized((char *)(txt ? txt : ""));
    XtVaSetValues(w, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void set_status(const char *msg) {
    set_label(g_adm.status_lbl, msg);
}

static void init_exec_path(const char *argv0) {
    ssize_t len = readlink("/proc/self/exe", g_adm.exec_path, sizeof(g_adm.exec_path) - 1);
    if (len > 0) {
        g_adm.exec_path[len] = '\0';
        return;
    }
    snprintf(g_adm.exec_path, sizeof(g_adm.exec_path), "%s",
             (argv0 && argv0[0]) ? argv0 : "ck-admin");
}

static void publish_admin_state(void) {
    if (!g_adm.dpy || !g_adm.toplevel || !XtIsRealized(g_adm.toplevel)) return;
    Window win = XtWindow(g_adm.toplevel);
    if (!win) return;
    if (!g_adm.atom_state) g_adm.atom_state = XInternAtom(g_adm.dpy, "_CK_ADMIN_STATE", False);
    if (!g_adm.atom_utf8) g_adm.atom_utf8 = XInternAtom(g_adm.dpy, "UTF8_STRING", False);

    CkAdminTab cur = query_selected_tab();
    char json[16384];
    ck_admin_format_summary_json(&g_adm.model, tab_to_slug(cur), json, sizeof(json));
    XChangeProperty(g_adm.dpy, win, g_adm.atom_state, g_adm.atom_utf8, 8,
                    PropModeReplace, (const unsigned char *)json, (int)strlen(json));
    XFlush(g_adm.dpy);
}

/* -------------------------------------------------------------------------
 * Tab 0 Callbacks: Default Applications
 * ------------------------------------------------------------------------- */
typedef struct {
    int cat;
    int idx;
} DefItemRef;

static DefItemRef g_def_refs[CK_DEFAULT_COUNT][CK_ADMIN_MAX_CANDIDATES];

static void def_item_activate_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    const DefItemRef *ref = (const DefItemRef *)client_data;
    if (!ref) return;
    CkCategoryChoices *ch = &g_adm.model.defaults.categories[ref->cat];
    if (ref->idx >= 0 && ref->idx < ch->candidate_count) {
        ck_admin_defaults_set(&g_adm.model.defaults,
                              (CkDefaultAppCategory)ref->cat,
                              ch->candidates[ref->idx].desktop_id);
        publish_admin_state();
    }
}

static void def_apply_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    if (ck_admin_defaults_save(&g_adm.model.defaults)) {
        char msg[640];
        snprintf(msg, sizeof(msg), "Saved XDG default applications to %s",
                 g_adm.model.defaults.mimeapps_path);
        set_status(msg);
    } else {
        set_status("Error: failed to write mimeapps.list");
    }
    publish_admin_state();
}

static void rebuild_default_apps_menus(void) {
    char pbuf[640];
    snprintf(pbuf, sizeof(pbuf), "XDG Configuration File:  %s",
             g_adm.model.defaults.mimeapps_path);
    set_label(g_adm.def_path_lbl, pbuf);

    for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
        Widget pd = g_adm.def_pulldowns[c];
        Widget om = g_adm.def_opt_menus[c];
        if (!pd || !om) continue;

        for (int i = 0; i < g_adm.def_item_counts[c]; ++i) {
            if (g_adm.def_items[c][i]) {
                XtDestroyWidget(g_adm.def_items[c][i]);
                g_adm.def_items[c][i] = NULL;
            }
        }
        g_adm.def_item_counts[c] = 0;

        const CkCategoryChoices *ch = &g_adm.model.defaults.categories[c];
        int sel_idx = 0;
        for (int i = 0; i < ch->candidate_count && i < CK_ADMIN_MAX_CANDIDATES; ++i) {
            char lbl[280];
            snprintf(lbl, sizeof(lbl), "%s (%s)",
                     ch->candidates[i].name, ch->candidates[i].desktop_id);
            XmString xs = XmStringCreateLocalized(lbl);
            g_def_refs[c][i].cat = c;
            g_def_refs[c][i].idx = i;
            Widget item = XtVaCreateManagedWidget(
                "defOptItem", xmPushButtonWidgetClass, pd,
                XmNlabelString, xs,
                XmNmarginHeight, 3,
                NULL
            );
            XmStringFree(xs);
            XtAddCallback(item, XmNactivateCallback, def_item_activate_cb, &g_def_refs[c][i]);
            g_adm.def_items[c][i] = item;
            g_adm.def_item_counts[c]++;

            if (strcmp(ch->candidates[i].desktop_id, ch->current_desktop) == 0) {
                sel_idx = i;
            }
        }
        Widget ob = XmOptionButtonGadget(om);
        if (ob) {
            XtVaSetValues(ob, XmNmarginHeight, 3, XmNmarginTop, 2, XmNmarginBottom, 2, NULL);
        }
        if (g_adm.def_item_counts[c] > 0 && g_adm.def_items[c][sel_idx]) {
            XtVaSetValues(om, XmNmenuHistory, g_adm.def_items[c][sel_idx], NULL);
        }
    }
}

/* -------------------------------------------------------------------------
 * Tab 1 Callbacks: Date, Time & NTP
 * ------------------------------------------------------------------------- */
static void rebuild_timezone_list(void) {
    if (!g_adm.dt_tz_list) return;
    char filter[128] = {0};
    if (g_adm.dt_filter_tf) {
        char *s = XmTextFieldGetString(g_adm.dt_filter_tf);
        if (s) {
            snprintf(filter, sizeof(filter), "%s", s);
            XtFree(s);
        }
    }

    XmListDeleteAllItems(g_adm.dt_tz_list);
    g_adm.dt_filtered_count = 0;
    int sel_pos = 0;

    for (int i = 0; i < g_adm.model.datetime.tz_count; ++i) {
        const char *tz = g_adm.model.datetime.timezones[i];
        if (filter[0] && strcasestr(tz, filter) == NULL) continue;
        int idx = g_adm.dt_filtered_count++;
        snprintf(g_adm.dt_filtered_tzs[idx], sizeof(g_adm.dt_filtered_tzs[0]), "%s", tz);
        if (strcmp(tz, g_adm.dt_selected_tz[0] ? g_adm.dt_selected_tz : g_adm.model.datetime.timezone) == 0) {
            sel_pos = idx + 1;
        }
    }

    if (g_adm.dt_filtered_count > 0) {
        XmString *items = (XmString *)calloc((size_t)g_adm.dt_filtered_count, sizeof(XmString));
        if (items) {
            for (int i = 0; i < g_adm.dt_filtered_count; ++i) {
                items[i] = XmStringCreateLocalized(g_adm.dt_filtered_tzs[i]);
            }
            XmListAddItemsUnselected(g_adm.dt_tz_list, items, g_adm.dt_filtered_count, 1);
            for (int i = 0; i < g_adm.dt_filtered_count; ++i) XmStringFree(items[i]);
            free(items);
        }
        if (sel_pos >= 1) {
            XmListSelectPos(g_adm.dt_tz_list, sel_pos, False);
            XmListSetPos(g_adm.dt_tz_list, sel_pos > 3 ? sel_pos - 2 : 1);
        }
    }
}

static void dt_filter_changed_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    rebuild_timezone_list();
}

static void dt_tz_select_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs && cbs->item_position >= 1 && cbs->item_position <= g_adm.dt_filtered_count) {
        snprintf(g_adm.dt_selected_tz, sizeof(g_adm.dt_selected_tz),
                 "%s", g_adm.dt_filtered_tzs[cbs->item_position - 1]);
    }
}

static void dt_ntp_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    bool en = (cbs && cbs->set);
    char err[192];
    if (ck_admin_datetime_set_ntp(&g_adm.model.datetime, en, err, sizeof(err))) {
        set_status(en ? "Enabled automatic NTP time synchronization."
                      : "Disabled automatic NTP time synchronization.");
    } else {
        char msg[256];
        snprintf(msg, sizeof(msg), "SetNTP failed: %s", err[0] ? err : "permission denied");
        set_status(msg);
    }
    refresh_ui_all();
}

static void dt_apply_tz_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    const char *tz = g_adm.dt_selected_tz[0] ? g_adm.dt_selected_tz : g_adm.model.datetime.timezone;
    if (!tz[0]) return;
    char err[192];
    if (ck_admin_datetime_set_timezone(&g_adm.model.datetime, tz, err, sizeof(err))) {
        char msg[256];
        snprintf(msg, sizeof(msg), "Updated system timezone to %s.", g_adm.model.datetime.timezone);
        set_status(msg);
    } else {
        char msg[256];
        snprintf(msg, sizeof(msg), "SetTimezone failed: %s", err[0] ? err : "permission denied");
        set_status(msg);
    }
    refresh_ui_all();
}

/* -------------------------------------------------------------------------
 * Tab 2 Callbacks: Firmware Updates (fwupd)
 * ------------------------------------------------------------------------- */
static void update_fw_detail_label(void) {
    if (!g_adm.fw_detail_lbl) return;
    const CkFirmwareState *fw = &g_adm.model.firmware;
    if (fw->device_count <= 0) {
        set_label(g_adm.fw_detail_lbl,
                  fw->available
                      ? "No firmware-managed hardware devices reported by fwupd on this machine."
                      : "Start fwupd.service or run on bare-metal hardware to inspect UEFI/NVMe/Thunderbolt firmware.");
        return;
    }
    int idx = g_adm.fw_selected_idx;
    if (idx < 0 || idx >= fw->device_count) idx = 0;
    const CkFwDevice *dv = &fw->devices[idx];
    char buf[640];
    snprintf(
        buf, sizeof(buf),
        "Selected Device:   %s (%s)\n"
        "Device ID:         %s\n"
        "Installed Version: %s    |    Available Release: %s\n"
        "Summary:           %s",
        dv->name, dv->vendor[0] ? dv->vendor : "Hardware Vendor",
        dv->device_id[0] ? dv->device_id : "n/a",
        dv->version,
        dv->has_update ? dv->available_version : "Up to date",
        dv->summary[0] ? dv->summary : (dv->updatable ? "Field-updatable firmware device" : "Read-only firmware")
    );
    set_label(g_adm.fw_detail_lbl, buf);
}

static void fw_dev_select_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs && cbs->item_position >= 1 && cbs->item_position <= g_adm.model.firmware.device_count) {
        g_adm.fw_selected_idx = cbs->item_position - 1;
        update_fw_detail_label();
    }
}

static void fw_refresh_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    char err[192];
    bool ok = ck_admin_firmware_refresh(&g_adm.model.firmware, err, sizeof(err));
    set_status(ok ? g_adm.model.firmware.status_msg
                  : (err[0] ? err : g_adm.model.firmware.status_msg));
    refresh_ui_all();
}

/* -------------------------------------------------------------------------
 * Refresh All Tabs, Session Save/Restore & Automation IPC
 * ------------------------------------------------------------------------- */
static void refresh_ui_all(void) {
    rebuild_default_apps_menus();

    /* Date/Time tab */
    char dt_txt[768];
    snprintf(
        dt_txt, sizeof(dt_txt),
        "Active Timezone:    %s\n"
        "Local System Time:  %s    |    UTC: %s\n"
        "NTP Service State:  %s",
        g_adm.model.datetime.timezone,
        g_adm.model.datetime.local_time_str,
        g_adm.model.datetime.utc_time_str,
        g_adm.model.datetime.status_msg
    );
    set_label(g_adm.dt_info_lbl, dt_txt);
    if (g_adm.dt_ntp_toggle) {
        XmToggleButtonSetState(g_adm.dt_ntp_toggle, g_adm.model.datetime.ntp_enabled, False);
        XtSetSensitive(g_adm.dt_ntp_toggle, g_adm.model.datetime.can_ntp ? True : False);
    }
    if (!g_adm.dt_selected_tz[0]) {
        snprintf(g_adm.dt_selected_tz, sizeof(g_adm.dt_selected_tz),
                 "%s", g_adm.model.datetime.timezone);
    }
    rebuild_timezone_list();

    /* Firmware tab */
    set_label(g_adm.fw_hdr_lbl, g_adm.model.firmware.status_msg);
    if (g_adm.fw_dev_list) {
        XmListDeleteAllItems(g_adm.fw_dev_list);
        int cnt = g_adm.model.firmware.device_count;
        if (cnt == 0) {
            XmString xs = XmStringCreateLocalized("(No firmware devices reported)");
            XmListAddItemUnselected(g_adm.fw_dev_list, xs, 1);
            XmStringFree(xs);
        } else {
            if (g_adm.fw_selected_idx >= cnt) g_adm.fw_selected_idx = 0;
            XmString *items = (XmString *)calloc((size_t)cnt, sizeof(XmString));
            if (items) {
                for (int i = 0; i < cnt; ++i) {
                    const CkFwDevice *dv = &g_adm.model.firmware.devices[i];
                    char row[256];
                    if (dv->has_update) {
                        snprintf(row, sizeof(row), "* %-30s  v%-12s -> UPDATE v%s",
                                 dv->name, dv->version, dv->available_version);
                    } else {
                        snprintf(row, sizeof(row), "  %-30s  v%-12s  [%s]",
                                 dv->name, dv->version,
                                 dv->updatable ? "Up to date" : "Read-only");
                    }
                    items[i] = XmStringCreateLocalized(row);
                }
                XmListAddItemsUnselected(g_adm.fw_dev_list, items, cnt, 1);
                for (int i = 0; i < cnt; ++i) XmStringFree(items[i]);
                free(items);
                XmListSelectPos(g_adm.fw_dev_list, g_adm.fw_selected_idx + 1, False);
            }
        }
    }
    update_fw_detail_label();
    publish_admin_state();
}

static void handle_admin_ipc(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    if (strncmp(cmd, "tab:", 4) == 0) {
        select_admin_tab(parse_tab_slug(cmd + 4));
    } else if (strcmp(cmd, "poll") == 0) {
        ck_admin_model_load_all(&g_adm.model);
        refresh_ui_all();
    } else if (strncmp(cmd, "set-default:", 12) == 0) {
        char buf[256];
        snprintf(buf, sizeof(buf), "%.255s", cmd + 12);
        char *col = strchr(buf, ':');
        if (col) {
            *col = '\0';
            int cat = ck_admin_category_from_slug(buf);
            if (cat >= 0) {
                ck_admin_defaults_set(&g_adm.model.defaults, (CkDefaultAppCategory)cat, col + 1);
                ck_admin_defaults_save(&g_adm.model.defaults);
                ck_admin_defaults_load(&g_adm.model.defaults);
                refresh_ui_all();
            }
        }
    } else if (strncmp(cmd, "set-timezone:", 13) == 0) {
        char err[192];
        if (ck_admin_datetime_set_timezone(&g_adm.model.datetime, cmd + 13, err, sizeof(err))) {
            snprintf(g_adm.dt_selected_tz, sizeof(g_adm.dt_selected_tz), "%.127s", cmd + 13);
        }
        refresh_ui_all();
    } else if (strncmp(cmd, "set-ntp:", 8) == 0) {
        char err[192];
        ck_admin_datetime_set_ntp(&g_adm.model.datetime, atoi(cmd + 8) != 0, err, sizeof(err));
        refresh_ui_all();
    } else if (strcmp(cmd, "fwupd-refresh") == 0) {
        char err[192];
        ck_admin_firmware_refresh(&g_adm.model.firmware, err, sizeof(err));
        refresh_ui_all();
    }
}

static void admin_prop_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)client_data; (void)cont;
    if (!ev || ev->type != PropertyNotify || !g_adm.dpy) return;
    if (!g_adm.atom_ipc) g_adm.atom_ipc = XInternAtom(g_adm.dpy, "_CK_ADMIN_IPC", False);
    if (ev->xproperty.atom != g_adm.atom_ipc || ev->xproperty.state != PropertyNewValue) return;

    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, rem = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(g_adm.dpy, XtWindow(w), g_adm.atom_ipc, 0, 1024, True,
                           AnyPropertyType, &actual, &fmt, &nitems, &rem, &data) == Success && data) {
        if (nitems > 0) {
            char cmd[1025];
            size_t cp = nitems < sizeof(cmd) - 1 ? (size_t)nitems : sizeof(cmd) - 1;
            memcpy(cmd, data, cp);
            cmd[cp] = '\0';
            handle_admin_ipc(cmd);
        }
        XFree(data);
    }
}

static void session_save_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)client_data; (void)call_data;
    if (!g_adm.session_data) return;
    session_capture_geometry(w, g_adm.session_data, "x", "y", "w", "h");
    session_data_set(g_adm.session_data, "tab", tab_to_slug(query_selected_tab()));
    session_save(w, g_adm.session_data, g_adm.exec_path);
}

static void quit_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    XtAppSetExitFlag(g_adm.app_ctx);
}

static void refresh_menu_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    ck_admin_model_load_all(&g_adm.model);
    refresh_ui_all();
    set_status("Refreshed system configuration state.");
}

static void view_tab_menu_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    select_admin_tab((CkAdminTab)(intptr_t)client_data);
}

static void about_admin_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    static Widget about_shell = NULL;
    if (about_shell && XtIsWidget(about_shell)) {
        XtPopup(about_shell, XtGrabNone);
        return;
    }
    Widget nb = about_dialog_build(g_adm.toplevel, "aboutAdmin",
                                   "About System Administration", &about_shell);
    if (nb) {
        about_add_standard_pages(
            nb, 1, "System Administration", "CK Core System Administration (ck-admin)",
            "XDG Default Applications, Date/Time & NTP (timedate1),\n"
            "and Hardware Firmware Updates (fwupd) for CK Core CDE.",
            True
        );
    }
    if (about_shell) XtPopup(about_shell, XtGrabNone);
}

static Widget add_menu_btn(Widget menu, const char *lbl, XtCallbackProc cb, XtPointer data) {
    XmString xs = XmStringCreateLocalized((char *)lbl);
    Widget b = XtVaCreateManagedWidget("menuItem", xmPushButtonGadgetClass, menu,
                                       XmNlabelString, xs, NULL);
    XmStringFree(xs);
    if (cb) XtAddCallback(b, XmNactivateCallback, cb, data);
    return b;
}

static Widget create_tab_page(const char *name, const char *tab_title) {
    XmString xl = XmStringCreateLocalized((char *)tab_title);
    Widget page = XmCreateForm(g_adm.tab_stack, (char *)name, NULL, 0);
    XtVaSetValues(page,
                  XmNtabLabelString, xl,
                  XmNmarginWidth, 12,
                  XmNmarginHeight, 10,
                  NULL);
    XmStringFree(xl);
    XtManageChild(page);
    return page;
}

static void build_admin_ui(void) {
    g_adm.main_win = XtVaCreateManagedWidget("adminMainWin", xmMainWindowWidgetClass,
                                             g_adm.toplevel, NULL);

    Widget mbar = XmCreateMenuBar(g_adm.main_win, "menuBar", NULL, 0);
    XtManageChild(mbar);

    Widget file_pd = XmCreatePulldownMenu(mbar, "filePD", NULL, 0);
    XtVaCreateManagedWidget("File", xmCascadeButtonWidgetClass, mbar, XmNsubMenuId, file_pd, NULL);
    add_menu_btn(file_pd, "Save Default Applications", def_apply_cb, NULL);
    add_menu_btn(file_pd, "Refresh All", refresh_menu_cb, NULL);
    XtVaCreateManagedWidget("fSep", xmSeparatorGadgetClass, file_pd, NULL);
    add_menu_btn(file_pd, "Close", quit_cb, NULL);

    Widget view_pd = XmCreatePulldownMenu(mbar, "viewPD", NULL, 0);
    XtVaCreateManagedWidget("View", xmCascadeButtonWidgetClass, mbar, XmNsubMenuId, view_pd, NULL);
    add_menu_btn(view_pd, "Default Applications", view_tab_menu_cb, (XtPointer)CK_ADMIN_TAB_DEFAULT_APPS);
    add_menu_btn(view_pd, "Date, Time & NTP", view_tab_menu_cb, (XtPointer)CK_ADMIN_TAB_DATETIME);
    add_menu_btn(view_pd, "Firmware Updates", view_tab_menu_cb, (XtPointer)CK_ADMIN_TAB_FIRMWARE);

    Widget help_pd = XmCreatePulldownMenu(mbar, "helpPD", NULL, 0);
    Widget help_cas = XtVaCreateManagedWidget("Help", xmCascadeButtonWidgetClass, mbar,
                                              XmNsubMenuId, help_pd, NULL);
    XtVaSetValues(mbar, XmNmenuHelpWidget, help_cas, NULL);
    add_menu_btn(help_pd, "About System Administration...", about_admin_cb, NULL);

    Widget work = XtVaCreateManagedWidget(
        "adminWorkForm", xmFormWidgetClass, g_adm.main_win,
        XmNwidth, 700, NULL
    );
    XtVaSetValues(g_adm.main_win, XmNmenuBar, mbar, XmNworkWindow, work, NULL);

    Widget status_frame = XtVaCreateManagedWidget(
        "statusFrame", xmFrameWidgetClass, work,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNbottomOffset, 6, XmNleftOffset, 10, XmNrightOffset, 10,
        XmNshadowType, XmSHADOW_IN, NULL
    );
    g_adm.status_lbl = XtVaCreateManagedWidget(
        "statusLbl", xmLabelWidgetClass, status_frame,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNmarginWidth, 8, XmNmarginHeight, 4, NULL
    );
    set_status("Ready.");

    g_adm.tab_stack = XmCreateTabStack(work, "adminTabStack", NULL, 0);
    XtVaSetValues(g_adm.tab_stack,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, status_frame,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopOffset, 8, XmNbottomOffset, 6,
                  XmNleftOffset, 10, XmNrightOffset, 10,
                  NULL);
    XtManageChild(g_adm.tab_stack);

    /* --- Tab 0: Default Applications --- */
    Widget p0 = create_tab_page("defaultAppsPage", "Default Applications");
    g_adm.tab_pages[CK_ADMIN_TAB_DEFAULT_APPS] = p0;

    g_adm.def_path_lbl = XtVaCreateManagedWidget(
        "defPathLbl", xmLabelWidgetClass, p0,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    Widget def_sep1 = XtVaCreateManagedWidget(
        "defSep1", xmSeparatorGadgetClass, p0,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, g_adm.def_path_lbl,
        XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    Widget prev_anchor = def_sep1;
    for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
        g_adm.def_pulldowns[c] = XmCreatePulldownMenu(p0, "defPD", NULL, 0);
        Arg oa[10];
        int on = 0;
        XtSetArg(oa[on], XmNsubMenuId, g_adm.def_pulldowns[c]); on++;
        XtSetArg(oa[on], XmNtopAttachment, XmATTACH_WIDGET); on++;
        XtSetArg(oa[on], XmNtopWidget, prev_anchor); on++;
        XtSetArg(oa[on], XmNtopOffset, (c == 0) ? 10 : 6); on++;
        XtSetArg(oa[on], XmNleftAttachment, XmATTACH_FORM); on++;
        XtSetArg(oa[on], XmNleftOffset, 156); on++;
        XtSetArg(oa[on], XmNmarginHeight, 2); on++;
        g_adm.def_opt_menus[c] = XmCreateOptionMenu(p0, "defOpt", oa, on);
        XtManageChild(g_adm.def_opt_menus[c]);

        char lbl_txt[64];
        snprintf(lbl_txt, sizeof(lbl_txt), "%s:", ck_admin_category_label((CkDefaultAppCategory)c));
        XmString lxs = XmStringCreateLocalized(lbl_txt);
        XtVaCreateManagedWidget(
            "defCatLbl", xmLabelWidgetClass, p0,
            XmNlabelString, lxs,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_WIDGET,
            XmNrightWidget, g_adm.def_opt_menus[c],
            XmNrightOffset, 8,
            XmNtopAttachment, XmATTACH_OPPOSITE_WIDGET,
            XmNtopWidget, g_adm.def_opt_menus[c],
            XmNbottomAttachment, XmATTACH_OPPOSITE_WIDGET,
            XmNbottomWidget, g_adm.def_opt_menus[c],
            NULL
        );
        XmStringFree(lxs);
        prev_anchor = g_adm.def_opt_menus[c];
    }

    Widget def_sep2 = XtVaCreateManagedWidget(
        "defSep2", xmSeparatorGadgetClass, p0,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, prev_anchor,
        XmNtopOffset, 10,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    Widget def_btn_row = XtVaCreateManagedWidget(
        "defBtnRow", xmRowColumnWidgetClass, p0,
        XmNorientation, XmHORIZONTAL, XmNspacing, 8,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, def_sep2,
        XmNtopOffset, 8,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNbottomOffset, 4,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    XmString apply_xs = XmStringCreateLocalized("Apply Default Applications");
    Widget b_save_def = XtVaCreateManagedWidget(
        "defApplyBtn", xmPushButtonWidgetClass, def_btn_row,
        XmNlabelString, apply_xs,
        XmNmarginWidth, 10, XmNmarginHeight, 4,
        NULL
    );
    XmStringFree(apply_xs);
    XtAddCallback(b_save_def, XmNactivateCallback, def_apply_cb, NULL);

    /* --- Tab 1: Date, Time & NTP --- */
    Widget p1 = create_tab_page("dateTimePage", "Date, Time & NTP");
    g_adm.tab_pages[CK_ADMIN_TAB_DATETIME] = p1;

    g_adm.dt_info_lbl = XtVaCreateManagedWidget(
        "dtInfoLbl", xmLabelWidgetClass, p1,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM, NULL
    );
    g_adm.dt_ntp_toggle = XtVaCreateManagedWidget(
        "dtNtpToggle", xmToggleButtonWidgetClass, p1,
        XmNlabelString, XmStringCreateLocalized("Synchronize clock automatically over Network Time Protocol (NTP)"),
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_adm.dt_info_lbl, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    XtAddCallback(g_adm.dt_ntp_toggle, XmNvalueChangedCallback, dt_ntp_toggle_cb, NULL);

    Widget flt_row = XtVaCreateManagedWidget(
        "dtFilterRow", xmRowColumnWidgetClass, p1,
        XmNorientation, XmHORIZONTAL, XmNspacing, 8,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_adm.dt_ntp_toggle, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    XtVaCreateManagedWidget(
        "dtFilterLbl", xmLabelWidgetClass, flt_row,
        XmNlabelString, XmStringCreateLocalized("Filter Timezones:"), NULL
    );
    g_adm.dt_filter_tf = XtVaCreateManagedWidget(
        "dtFilterTF", xmTextFieldWidgetClass, flt_row, XmNcolumns, 28, NULL
    );
    XtAddCallback(g_adm.dt_filter_tf, XmNvalueChangedCallback, dt_filter_changed_cb, NULL);

    Widget dt_btn_row = XtVaCreateManagedWidget(
        "dtBtnRow", xmRowColumnWidgetClass, p1,
        XmNorientation, XmHORIZONTAL, XmNspacing, 8,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    Widget b_apply_tz = XtVaCreateManagedWidget(
        "dtApplyTzBtn", xmPushButtonWidgetClass, dt_btn_row,
        XmNlabelString, XmStringCreateLocalized("Apply Selected Timezone"), NULL
    );
    XtAddCallback(b_apply_tz, XmNactivateCallback, dt_apply_tz_cb, NULL);

    g_adm.dt_tz_list = XmCreateScrolledList(p1, "dtTzList", NULL, 0);
    XtVaSetValues(g_adm.dt_tz_list, XmNvisibleItemCount, 8, NULL);
    XtVaSetValues(XtParent(g_adm.dt_tz_list),
                  XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, flt_row, XmNtopOffset, 6,
                  XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, dt_btn_row, XmNbottomOffset, 6,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(g_adm.dt_tz_list, XmNbrowseSelectionCallback, dt_tz_select_cb, NULL);
    XtAddCallback(g_adm.dt_tz_list, XmNdefaultActionCallback, dt_apply_tz_cb, NULL);
    XtManageChild(g_adm.dt_tz_list);

    /* --- Tab 2: Firmware Updates --- */
    Widget p2 = create_tab_page("firmwarePage", "Firmware Updates");
    g_adm.tab_pages[CK_ADMIN_TAB_FIRMWARE] = p2;

    g_adm.fw_hdr_lbl = XtVaCreateManagedWidget(
        "fwHdrLbl", xmLabelWidgetClass, p2,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM, NULL
    );

    Widget fw_btn_row = XtVaCreateManagedWidget(
        "fwBtnRow", xmRowColumnWidgetClass, p2,
        XmNorientation, XmHORIZONTAL, XmNspacing, 8,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    Widget b_fw_ref = XtVaCreateManagedWidget(
        "fwRefreshBtn", xmPushButtonWidgetClass, fw_btn_row,
        XmNlabelString, XmStringCreateLocalized("Refresh Metadata & Check Updates"), NULL
    );
    XtAddCallback(b_fw_ref, XmNactivateCallback, fw_refresh_cb, NULL);

    g_adm.fw_detail_lbl = XtVaCreateManagedWidget(
        "fwDetailLbl", xmLabelWidgetClass, p2,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, fw_btn_row, XmNbottomOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM, NULL
    );

    g_adm.fw_dev_list = XmCreateScrolledList(p2, "fwDevList", NULL, 0);
    XtVaSetValues(g_adm.fw_dev_list, XmNvisibleItemCount, 6, NULL);
    XtVaSetValues(XtParent(g_adm.fw_dev_list),
                  XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_adm.fw_hdr_lbl, XmNtopOffset, 6,
                  XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, g_adm.fw_detail_lbl, XmNbottomOffset, 8,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(g_adm.fw_dev_list, XmNbrowseSelectionCallback, fw_dev_select_cb, NULL);
    XtManageChild(g_adm.fw_dev_list);

    refresh_ui_all();
    select_admin_tab(g_adm.current_tab);
}

int main(int argc, char **argv) {
    init_exec_path(argc > 0 ? argv[0] : "ck-admin");
    char *session_id = session_parse_argument(&argc, argv);

    bool cli_summary = false;
    bool cli_action = false;
    bool explicit_tab = false;
    const char *set_def_cat = NULL;
    const char *set_def_desk = NULL;
    const char *set_tz = NULL;
    int set_ntp_val = -1;
    bool do_fw_refresh = false;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--tab") == 0 && i + 1 < argc) {
            g_adm.current_tab = parse_tab_slug(argv[++i]);
            explicit_tab = true;
        } else if (strcmp(argv[i], "--summary") == 0) {
            cli_summary = true;
        } else if (strcmp(argv[i], "--set-default") == 0 && i + 2 < argc) {
            set_def_cat = argv[++i];
            set_def_desk = argv[++i];
            cli_action = true;
        } else if (strcmp(argv[i], "--set-timezone") == 0 && i + 1 < argc) {
            set_tz = argv[++i];
            cli_action = true;
        } else if (strcmp(argv[i], "--set-ntp") == 0 && i + 1 < argc) {
            set_ntp_val = atoi(argv[++i]) != 0 ? 1 : 0;
            cli_action = true;
        } else if (strcmp(argv[i], "--fwupd-refresh") == 0) {
            do_fw_refresh = true;
            cli_action = true;
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: ck-admin [--tab default-apps|datetime|firmware] [-session <id>]\n"
                   "                [--summary] [--set-default <web|mail|files|editor|pdf|image> <app.desktop>]\n"
                   "                [--set-timezone <Area/City>] [--set-ntp <0|1>] [--fwupd-refresh]\n");
            free(session_id);
            return 0;
        }
    }

    if (cli_action || cli_summary) {
        ck_admin_model_load_all(&g_adm.model);
        char err[192] = {0};
        if (set_def_cat && set_def_desk) {
            int cat = ck_admin_category_from_slug(set_def_cat);
            if (cat < 0 ||
                !ck_admin_defaults_set(&g_adm.model.defaults, (CkDefaultAppCategory)cat, set_def_desk) ||
                !ck_admin_defaults_save(&g_adm.model.defaults)) {
                fprintf(stderr, "ck-admin: failed to set default application %s -> %s\n",
                        set_def_cat, set_def_desk);
                free(session_id);
                return 1;
            }
            ck_admin_defaults_load(&g_adm.model.defaults);
        }
        if (set_tz) {
            if (!ck_admin_datetime_set_timezone(&g_adm.model.datetime, set_tz, err, sizeof(err))) {
                fprintf(stderr, "ck-admin: SetTimezone(%s) failed: %s\n", set_tz, err);
                free(session_id);
                return 1;
            }
        }
        if (set_ntp_val >= 0) {
            if (!ck_admin_datetime_set_ntp(&g_adm.model.datetime, set_ntp_val != 0, err, sizeof(err))) {
                fprintf(stderr, "ck-admin: SetNTP(%d) failed: %s\n", set_ntp_val, err);
                free(session_id);
                return 1;
            }
        }
        if (do_fw_refresh) {
            if (!ck_admin_firmware_refresh(&g_adm.model.firmware, err, sizeof(err))) {
                fprintf(stderr, "ck-admin: RefreshMetadata failed: %s\n", err);
                free(session_id);
                return 1;
            }
        }
        if (cli_summary) {
            char json[16384];
            ck_admin_format_summary_json(&g_adm.model, tab_to_slug(g_adm.current_tab), json, sizeof(json));
            printf("%s\n", json);
        }
        free(session_id);
        return 0;
    }

    XtSetLanguageProc(NULL, NULL, NULL);
    g_adm.toplevel = XtVaOpenApplication(
        &g_adm.app_ctx,
        "CkAdmin",
        NULL, 0,
        &argc, argv,
        NULL,
        sessionShellWidgetClass,
        XmNtitle, "System Administration",
        XmNiconName, "SysAdmin",
        NULL
    );

    g_adm.dpy = XtDisplay(g_adm.toplevel);
    DtInitialize(g_adm.dpy, g_adm.toplevel, "ck-admin", "CkAdmin");

    g_adm.session_data = session_data_create(session_id);
    free(session_id);
    if (session_load(g_adm.toplevel, g_adm.session_data)) {
        const char *saved_tab = session_data_get(g_adm.session_data, "tab");
        if (!explicit_tab && saved_tab && saved_tab[0]) {
            g_adm.current_tab = parse_tab_slug(saved_tab);
        }
    }

    ck_admin_model_load_all(&g_adm.model);
    build_admin_ui();

    XtRealizeWidget(g_adm.toplevel);
    session_apply_geometry(g_adm.toplevel, g_adm.session_data, "x", "y", "w", "h");

    XClassHint ch = {
        .res_name = (char *)"ck-admin",
        .res_class = (char *)"CkAdmin",
    };
    XSetClassHint(g_adm.dpy, XtWindow(g_adm.toplevel), &ch);
    XtAddEventHandler(g_adm.toplevel, PropertyChangeMask, False, admin_prop_eh, NULL);

    Atom wm_del = XInternAtom(g_adm.dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_adm.toplevel, wm_del, quit_cb, NULL);
    Atom wm_save = XInternAtom(g_adm.dpy, "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(g_adm.toplevel, wm_save, session_save_cb, NULL);

    refresh_ui_all();
    XtAppMainLoop(g_adm.app_ctx);

    session_data_free(g_adm.session_data);
    return 0;
}
