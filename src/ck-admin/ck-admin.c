/*
 * ck-admin.c - CK Core CDE Motif System Administration Dialog
 *              XmTabStack console for Default Applications (mimeapps.list),
 *              Date/Time & NTP (org.freedesktop.timedate1), Firmware
 *              Updates (org.freedesktop.fwupd) and Users
 *              (org.freedesktop.Accounts), with CDE -session support.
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
#include <time.h>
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

    /* Tab 3: Users */
    Widget       us_hdr_lbl;
    Widget       us_list;
    Widget       us_detail_lbl;
    Widget       us_realname_tf;
    Widget       us_admin_toggle;
    Widget       us_locked_toggle;
    Widget       us_autologin_toggle;
    Widget       us_rename_btn;
    Widget       us_password_btn;
    Widget       us_delete_btn;
    Widget       us_add_btn;
    char         us_selected[64];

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
static void refresh_users_tab(void);
static void publish_admin_state(void);

static const char *tab_to_slug(CkAdminTab tab) {
    switch (tab) {
        case CK_ADMIN_TAB_DEFAULT_APPS: return "default-apps";
        case CK_ADMIN_TAB_DATETIME:     return "datetime";
        case CK_ADMIN_TAB_FIRMWARE:     return "firmware";
        case CK_ADMIN_TAB_USERS:        return "users";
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
    if (strcasecmp(s, "users") == 0 || strcasecmp(s, "accounts") == 0) {
        return CK_ADMIN_TAB_USERS;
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
 * Tab 3 Callbacks: Users (org.freedesktop.Accounts)
 * ------------------------------------------------------------------------- */
#define CK_ADMIN_MAX_SECRET 256

/* A text field that shows '*' and keeps the typed text in a private buffer,
 * so the plaintext never sits in the widget's own value. */
typedef struct {
    Widget tf;
    char   buf[CK_ADMIN_MAX_SECRET];
    size_t len;
    bool   suppress;
} SecretField;

static void secret_modify_verify_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    SecretField *sf = (SecretField *)client_data;
    XmTextVerifyCallbackStruct *cbs = (XmTextVerifyCallbackStruct *)call_data;
    if (!sf || !cbs || sf->suppress) return;

    long start = cbs->startPos;
    long end = cbs->endPos;
    if (start < 0) start = 0;
    if (end < start) end = start;
    if ((size_t)start > sf->len) start = (long)sf->len;
    if ((size_t)end > sf->len) end = (long)sf->len;
    size_t del_len = (size_t)(end - start);
    int add_len = (cbs->text && cbs->text->ptr && cbs->text->length > 0) ? cbs->text->length : 0;

    if (sf->len - del_len + (size_t)add_len >= sizeof(sf->buf) - 1) {
        cbs->doit = False;
        return;
    }
    if (del_len > 0) {
        memmove(sf->buf + start, sf->buf + end, sf->len - (size_t)end + 1);
        sf->len -= del_len;
    }
    if (add_len > 0) {
        memmove(sf->buf + start + add_len, sf->buf + start, sf->len - (size_t)start + 1);
        memcpy(sf->buf + start, cbs->text->ptr, (size_t)add_len);
        sf->len += (size_t)add_len;
        sf->buf[sf->len] = '\0';
        for (int i = 0; i < add_len; ++i) cbs->text->ptr[i] = '*';
    }
}

static void secret_clear(SecretField *sf) {
    if (!sf) return;
    explicit_bzero(sf->buf, sizeof(sf->buf));
    sf->len = 0;
    if (sf->tf) {
        sf->suppress = true;
        XmTextFieldSetString(sf->tf, "");
        sf->suppress = false;
    }
}

static void secret_attach(SecretField *sf, Widget tf) {
    memset(sf, 0, sizeof(*sf));
    sf->tf = tf;
    XtAddCallback(tf, XmNmodifyVerifyCallback, secret_modify_verify_cb, sf);
}

static char *dup_tf_text(Widget tf) {
    char *s = tf ? XmTextFieldGetString(tf) : NULL;
    if (!s) return NULL;
    char *copy = strdup(s);
    XtFree(s);
    if (copy) {
        /* trim surrounding blanks */
        char *p = copy;
        while (*p == ' ' || *p == '\t') p++;
        if (p != copy) memmove(copy, p, strlen(p) + 1);
        size_t n = strlen(copy);
        while (n > 0 && (copy[n - 1] == ' ' || copy[n - 1] == '\t')) copy[--n] = '\0';
    }
    return copy;
}

static void begin_authorization_wait(void) {
    set_status("Waiting for authorization...");
    if (g_adm.toplevel) XmUpdateDisplay(g_adm.toplevel);
}

static const CkUserAccount *selected_user(void) {
    return g_adm.us_selected[0] ? ck_admin_users_find(&g_adm.model.users, g_adm.us_selected) : NULL;
}

static Widget dialog_field_row(Widget form, Widget above, const char *name, const char *label) {
    Widget tf = XtVaCreateManagedWidget(
        name, xmTextFieldWidgetClass, form,
        XmNcolumns, 28,
        XmNtopAttachment, above ? XmATTACH_WIDGET : XmATTACH_FORM,
        XmNtopWidget, above,
        XmNtopOffset, above ? 6 : 12,
        XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 150,
        XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 12,
        NULL
    );
    XmString xs = XmStringCreateLocalized((char *)label);
    XtVaCreateManagedWidget(
        "fieldLbl", xmLabelWidgetClass, form,
        XmNlabelString, xs,
        XmNalignment, XmALIGNMENT_END,
        XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 12,
        XmNrightAttachment, XmATTACH_WIDGET, XmNrightWidget, tf, XmNrightOffset, 8,
        XmNtopAttachment, XmATTACH_OPPOSITE_WIDGET, XmNtopWidget, tf,
        XmNbottomAttachment, XmATTACH_OPPOSITE_WIDGET, XmNbottomWidget, tf,
        NULL
    );
    XmStringFree(xs);
    return tf;
}

static Widget dialog_button_row(Widget form, Widget above, const char *ok_label,
                                XtCallbackProc ok_cb, XtCallbackProc cancel_cb, Widget *out_ok) {
    Widget sep = XtVaCreateManagedWidget(
        "dlgSep", xmSeparatorGadgetClass, form,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, above, XmNtopOffset, 10,
        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL
    );
    Widget row = XtVaCreateManagedWidget(
        "dlgBtnRow", xmRowColumnWidgetClass, form,
        XmNorientation, XmHORIZONTAL, XmNspacing, 8,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, sep, XmNtopOffset, 8,
        XmNbottomAttachment, XmATTACH_FORM, XmNbottomOffset, 10,
        XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 12,
        NULL
    );
    XmString ok_xs = XmStringCreateLocalized((char *)ok_label);
    Widget ok = XtVaCreateManagedWidget("dlgOkBtn", xmPushButtonWidgetClass, row,
                                        XmNlabelString, ok_xs, XmNmarginWidth, 10, NULL);
    XmStringFree(ok_xs);
    XtAddCallback(ok, XmNactivateCallback, ok_cb, NULL);
    XmString cancel_xs = XmStringCreateLocalized("Cancel");
    Widget cancel = XtVaCreateManagedWidget("dlgCancelBtn", xmPushButtonWidgetClass, row,
                                            XmNlabelString, cancel_xs, XmNmarginWidth, 10, NULL);
    XmStringFree(cancel_xs);
    XtAddCallback(cancel, XmNactivateCallback, cancel_cb, NULL);
    XtVaSetValues(form, XmNdefaultButton, ok, XmNcancelButton, cancel, NULL);
    if (out_ok) *out_ok = ok;
    return row;
}

static Widget create_form_dialog(const char *name, const char *title) {
    Arg a[4];
    int n = 0;
    XmString t = XmStringCreateLocalized((char *)title);
    XtSetArg(a[n], XmNdialogTitle, t); n++;
    XtSetArg(a[n], XmNautoUnmanage, False); n++;
    XtSetArg(a[n], XmNdialogStyle, XmDIALOG_FULL_APPLICATION_MODAL); n++;
    Widget form = XmCreateFormDialog(g_adm.toplevel, (char *)name, a, n);
    XmStringFree(t);
    return form;
}

static Widget dialog_message_label(Widget form, Widget above) {
    return XtVaCreateManagedWidget(
        "dlgMsgLbl", xmLabelWidgetClass, form,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNlabelString, XmStringCreateLocalized(" "),
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, above, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 12,
        XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 12,
        NULL
    );
}

/* --- Add User dialog --- */
static struct {
    Widget      form;
    Widget      name_tf;
    Widget      real_tf;
    SecretField pw;
    SecretField pw2;
    Widget      admin_toggle;
    Widget      msg_lbl;
} g_add_dlg;

static void add_user_close(void) {
    secret_clear(&g_add_dlg.pw);
    secret_clear(&g_add_dlg.pw2);
    if (g_add_dlg.form) XtUnmanageChild(g_add_dlg.form);
}

static void add_user_cancel_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    add_user_close();
}

static void add_user_ok_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    char *user = dup_tf_text(g_add_dlg.name_tf);
    char *real = dup_tf_text(g_add_dlg.real_tf);
    bool admin = XmToggleButtonGetState(g_add_dlg.admin_toggle) ? true : false;
    char err[256] = {0};
    const char *problem = NULL;

    if (!user || !ck_admin_user_name_valid(user)) {
        problem = "User names start with a lowercase letter and use only a-z, 0-9, '_' and '-'.";
    } else if (ck_admin_users_find(&g_adm.model.users, user)) {
        problem = "A user with this name already exists.";
    } else if (g_add_dlg.pw.len > 0 && strcmp(g_add_dlg.pw.buf, g_add_dlg.pw2.buf) != 0) {
        problem = "The two passwords do not match.";
    } else if (g_add_dlg.pw.len > 0 && !g_adm.model.users.can_set_password) {
        problem = "This build cannot hash passwords; leave the password empty and use passwd(1).";
    }
    if (problem) {
        set_label(g_add_dlg.msg_lbl, problem);
        free(user);
        free(real);
        return;
    }

    begin_authorization_wait();
    if (!ck_admin_users_create(&g_adm.model.users, user, real ? real : "", admin, err, sizeof(err))) {
        char msg[320];
        snprintf(msg, sizeof(msg), "Could not create the user: %s", err[0] ? err : "permission denied");
        set_label(g_add_dlg.msg_lbl, msg);
        set_status(msg);
        free(user);
        free(real);
        return;
    }
    char msg[320];
    snprintf(msg, sizeof(msg), "Created user %s.", user);
    if (g_add_dlg.pw.len > 0) {
        if (!ck_admin_users_set_password(&g_adm.model.users, user, g_add_dlg.pw.buf, err, sizeof(err))) {
            snprintf(msg, sizeof(msg), "Created user %s, but setting the password failed: %s",
                     user, err[0] ? err : "permission denied");
        }
    } else {
        snprintf(msg, sizeof(msg), "Created user %s. Set a password before the first login.", user);
    }
    snprintf(g_adm.us_selected, sizeof(g_adm.us_selected), "%s", user);
    free(user);
    free(real);
    add_user_close();
    set_status(msg);
    refresh_ui_all();
}

static void users_add_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    if (!g_add_dlg.form) {
        Widget f = create_form_dialog("addUserDialog", "Add User");
        g_add_dlg.form = f;
        g_add_dlg.name_tf = dialog_field_row(f, NULL, "addUserName", "User name:");
        g_add_dlg.real_tf = dialog_field_row(f, g_add_dlg.name_tf, "addRealName", "Full name:");
        Widget pw = dialog_field_row(f, g_add_dlg.real_tf, "addPassword", "Password:");
        secret_attach(&g_add_dlg.pw, pw);
        Widget pw2 = dialog_field_row(f, pw, "addPassword2", "Confirm password:");
        secret_attach(&g_add_dlg.pw2, pw2);
        g_add_dlg.admin_toggle = XtVaCreateManagedWidget(
            "addAdminToggle", xmToggleButtonWidgetClass, f,
            XmNlabelString, XmStringCreateLocalized("Administrator (may install software and change system settings)"),
            XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, pw2, XmNtopOffset, 8,
            XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 146,
            NULL
        );
        g_add_dlg.msg_lbl = dialog_message_label(f, g_add_dlg.admin_toggle);
        dialog_button_row(f, g_add_dlg.msg_lbl, "Add User", add_user_ok_cb, add_user_cancel_cb, NULL);
    }
    XmTextFieldSetString(g_add_dlg.name_tf, "");
    XmTextFieldSetString(g_add_dlg.real_tf, "");
    secret_clear(&g_add_dlg.pw);
    secret_clear(&g_add_dlg.pw2);
    XmToggleButtonSetState(g_add_dlg.admin_toggle, False, False);
    set_label(g_add_dlg.msg_lbl, g_adm.model.users.can_set_password
                                     ? "Without a password the account stays locked until one is set."
                                     : "Passwords are set with passwd(1) in this build.");
    XtSetSensitive(g_add_dlg.pw.tf, g_adm.model.users.can_set_password ? True : False);
    XtSetSensitive(g_add_dlg.pw2.tf, g_adm.model.users.can_set_password ? True : False);
    XtManageChild(g_add_dlg.form);
    XmProcessTraversal(g_add_dlg.name_tf, XmTRAVERSE_CURRENT);
}

/* --- Set Password dialog --- */
static struct {
    Widget      form;
    Widget      title_lbl;
    SecretField pw;
    SecretField pw2;
    Widget      msg_lbl;
} g_pw_dlg;

static void password_close(void) {
    secret_clear(&g_pw_dlg.pw);
    secret_clear(&g_pw_dlg.pw2);
    if (g_pw_dlg.form) XtUnmanageChild(g_pw_dlg.form);
}

static void password_cancel_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    password_close();
}

static void password_ok_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    const CkUserAccount *u = selected_user();
    if (!u) {
        password_close();
        return;
    }
    if (g_pw_dlg.pw.len == 0) {
        set_label(g_pw_dlg.msg_lbl, "Enter a password.");
        return;
    }
    if (strcmp(g_pw_dlg.pw.buf, g_pw_dlg.pw2.buf) != 0) {
        set_label(g_pw_dlg.msg_lbl, "The two passwords do not match.");
        return;
    }
    char user[64];
    snprintf(user, sizeof(user), "%s", u->user_name);
    char err[256] = {0};
    begin_authorization_wait();
    if (!ck_admin_users_set_password(&g_adm.model.users, user, g_pw_dlg.pw.buf, err, sizeof(err))) {
        char msg[320];
        snprintf(msg, sizeof(msg), "Could not set the password: %s", err[0] ? err : "permission denied");
        set_label(g_pw_dlg.msg_lbl, msg);
        set_status(msg);
        return;
    }
    password_close();
    char msg[160];
    snprintf(msg, sizeof(msg), "Password changed for %s.", user);
    set_status(msg);
    refresh_ui_all();
}

static void users_password_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    const CkUserAccount *u = selected_user();
    if (!u) return;
    if (!g_pw_dlg.form) {
        Widget f = create_form_dialog("setPasswordDialog", "Set Password");
        g_pw_dlg.form = f;
        g_pw_dlg.title_lbl = XtVaCreateManagedWidget(
            "pwTitleLbl", xmLabelWidgetClass, f,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNtopAttachment, XmATTACH_FORM, XmNtopOffset, 12,
            XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 12,
            XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 12,
            NULL
        );
        Widget pw = dialog_field_row(f, g_pw_dlg.title_lbl, "newPassword", "New password:");
        secret_attach(&g_pw_dlg.pw, pw);
        Widget pw2 = dialog_field_row(f, pw, "newPassword2", "Confirm password:");
        secret_attach(&g_pw_dlg.pw2, pw2);
        g_pw_dlg.msg_lbl = dialog_message_label(f, pw2);
        dialog_button_row(f, g_pw_dlg.msg_lbl, "Set Password", password_ok_cb, password_cancel_cb, NULL);
    }
    char title[160];
    snprintf(title, sizeof(title), "New password for %.32s (%.100s):",
             u->user_name, u->real_name[0] ? u->real_name : "no full name");
    set_label(g_pw_dlg.title_lbl, title);
    set_label(g_pw_dlg.msg_lbl, " ");
    secret_clear(&g_pw_dlg.pw);
    secret_clear(&g_pw_dlg.pw2);
    XtManageChild(g_pw_dlg.form);
    XmProcessTraversal(g_pw_dlg.pw.tf, XmTRAVERSE_CURRENT);
}

/* --- Delete User dialog --- */
static struct {
    Widget form;
    Widget question_lbl;
    Widget remove_files_toggle;
} g_del_dlg;

static void delete_cancel_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    if (g_del_dlg.form) XtUnmanageChild(g_del_dlg.form);
}

static void delete_ok_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    const CkUserAccount *u = selected_user();
    if (g_del_dlg.form) XtUnmanageChild(g_del_dlg.form);
    if (!u) return;
    char user[64];
    snprintf(user, sizeof(user), "%s", u->user_name);
    bool remove_files = XmToggleButtonGetState(g_del_dlg.remove_files_toggle) ? true : false;
    char err[256] = {0};
    begin_authorization_wait();
    char msg[320];
    if (ck_admin_users_delete(&g_adm.model.users, user, remove_files, err, sizeof(err))) {
        snprintf(msg, sizeof(msg), remove_files ? "Deleted user %s and their files."
                                                : "Deleted user %s; their home folder was kept.", user);
        g_adm.us_selected[0] = '\0';
    } else {
        snprintf(msg, sizeof(msg), "Could not delete %.32s: %.240s", user, err[0] ? err : "permission denied");
    }
    set_status(msg);
    refresh_ui_all();
}

static void users_delete_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    const CkUserAccount *u = selected_user();
    if (!u) return;
    if (!g_del_dlg.form) {
        Widget f = create_form_dialog("deleteUserDialog", "Delete User");
        g_del_dlg.form = f;
        g_del_dlg.question_lbl = XtVaCreateManagedWidget(
            "delQuestionLbl", xmLabelWidgetClass, f,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNtopAttachment, XmATTACH_FORM, XmNtopOffset, 12,
            XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 12,
            XmNrightAttachment, XmATTACH_FORM, XmNrightOffset, 12,
            NULL
        );
        g_del_dlg.remove_files_toggle = XtVaCreateManagedWidget(
            "delRemoveFilesToggle", xmToggleButtonWidgetClass, f,
            XmNlabelString, XmStringCreateLocalized("Also delete the home folder and all of its files"),
            XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_del_dlg.question_lbl, XmNtopOffset, 10,
            XmNleftAttachment, XmATTACH_FORM, XmNleftOffset, 12,
            NULL
        );
        dialog_button_row(f, g_del_dlg.remove_files_toggle, "Delete User", delete_ok_cb, delete_cancel_cb, NULL);
        /* Deleting is irreversible: Return and the initial focus go to Cancel. */
        Widget cancel = NULL;
        XtVaGetValues(f, XmNcancelButton, &cancel, NULL);
        if (cancel) XtVaSetValues(f, XmNdefaultButton, cancel, XmNinitialFocus, cancel, NULL);
    }
    char q[400];
    snprintf(q, sizeof(q), "Delete the user account %s (%s)?\nThe user can no longer log in. This cannot be undone.",
             u->user_name, u->real_name[0] ? u->real_name : "no full name");
    set_label(g_del_dlg.question_lbl, q);
    XmToggleButtonSetState(g_del_dlg.remove_files_toggle, False, False);
    XtManageChild(g_del_dlg.form);
    Widget cancel = NULL;
    XtVaGetValues(g_del_dlg.form, XmNcancelButton, &cancel, NULL);
    if (cancel) XmProcessTraversal(cancel, XmTRAVERSE_CURRENT);
}

/* --- Inline edits on the Users tab --- */
static void users_rename_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    const CkUserAccount *u = selected_user();
    if (!u) return;
    char *real = dup_tf_text(g_adm.us_realname_tf);
    if (!real) return;
    if (strcmp(real, u->real_name) == 0) {
        free(real);
        return;
    }
    char user[64];
    snprintf(user, sizeof(user), "%s", u->user_name);
    char err[256] = {0};
    char msg[320];
    begin_authorization_wait();
    if (ck_admin_users_set_real_name(&g_adm.model.users, user, real, err, sizeof(err))) {
        snprintf(msg, sizeof(msg), "Changed the full name of %s.", user);
    } else {
        snprintf(msg, sizeof(msg), "Could not change the full name: %s", err[0] ? err : "permission denied");
    }
    free(real);
    set_status(msg);
    refresh_ui_all();
}

typedef enum { USER_FLAG_ADMIN, USER_FLAG_LOCKED, USER_FLAG_AUTOLOGIN } UserFlag;

static void users_flag_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    const CkUserAccount *u = selected_user();
    if (!u || !cbs) return;
    bool on = cbs->set ? true : false;
    char user[64];
    snprintf(user, sizeof(user), "%s", u->user_name);
    char err[256] = {0};
    bool ok = false;
    const char *what = "";
    begin_authorization_wait();
    switch ((UserFlag)(intptr_t)client_data) {
        case USER_FLAG_ADMIN:
            what = on ? "is now an Administrator" : "is now a Standard user";
            ok = ck_admin_users_set_administrator(&g_adm.model.users, user, on, err, sizeof(err));
            break;
        case USER_FLAG_LOCKED:
            what = on ? "is now locked and cannot log in" : "is unlocked";
            ok = ck_admin_users_set_locked(&g_adm.model.users, user, on, err, sizeof(err));
            break;
        case USER_FLAG_AUTOLOGIN:
            what = on ? "logs in automatically" : "no longer logs in automatically";
            ok = ck_admin_users_set_automatic_login(&g_adm.model.users, user, on, err, sizeof(err));
            break;
    }
    char msg[320];
    if (ok) snprintf(msg, sizeof(msg), "%s %s.", user, what);
    else snprintf(msg, sizeof(msg), "Change refused for %.32s: %.240s", user, err[0] ? err : "permission denied");
    set_status(msg);
    /* Refresh even on failure so the toggle snaps back to the real state. */
    refresh_ui_all();
}

static void update_user_detail(void) {
    const CkUsersState *us = &g_adm.model.users;
    const CkUserAccount *u = selected_user();
    bool have = us->available && u != NULL;
    bool self = have && u->uid == (uint64_t)getuid();

    if (!have) {
        set_label(g_adm.us_detail_lbl,
                  us->available ? "Select a user account."
                                : "User management needs the accountsservice daemon (org.freedesktop.Accounts).");
        if (g_adm.us_realname_tf) XmTextFieldSetString(g_adm.us_realname_tf, "");
        /* Do not leave the previous (e.g. just deleted) account's flags showing. */
        XmToggleButtonSetState(g_adm.us_admin_toggle, False, False);
        XmToggleButtonSetState(g_adm.us_locked_toggle, False, False);
        XmToggleButtonSetState(g_adm.us_autologin_toggle, False, False);
    } else {
        char login[64] = "Never";
        if (u->login_time > 0) {
            time_t t = (time_t)u->login_time;
            struct tm tmv;
            if (localtime_r(&t, &tmv)) strftime(login, sizeof(login), "%Y-%m-%d %H:%M", &tmv);
        }
        char buf[768];
        snprintf(buf, sizeof(buf),
                 "User name:   %s%s    |    UID: %llu\n"
                 "Home folder: %s    |    Shell: %s\n"
                 "Last login:  %s",
                 u->user_name, self ? "  (this is you)" : "",
                 (unsigned long long)u->uid,
                 u->home_dir[0] ? u->home_dir : "-", u->shell[0] ? u->shell : "-",
                 login);
        set_label(g_adm.us_detail_lbl, buf);
        XmTextFieldSetString(g_adm.us_realname_tf, (char *)u->real_name);
        XmToggleButtonSetState(g_adm.us_admin_toggle, u->account_type == CK_ACCOUNT_ADMINISTRATOR, False);
        XmToggleButtonSetState(g_adm.us_locked_toggle, u->locked, False);
        XmToggleButtonSetState(g_adm.us_autologin_toggle, u->automatic_login, False);
    }
    XtSetSensitive(g_adm.us_realname_tf, have);
    XtSetSensitive(g_adm.us_rename_btn, have);
    /* The current user can never demote, lock or delete themselves here. */
    XtSetSensitive(g_adm.us_admin_toggle,
                   have && !(self && u->account_type == CK_ACCOUNT_ADMINISTRATOR));
    XtSetSensitive(g_adm.us_locked_toggle, have && !self);
    XtSetSensitive(g_adm.us_autologin_toggle, have);
    XtSetSensitive(g_adm.us_password_btn, have && us->can_set_password);
    XtSetSensitive(g_adm.us_delete_btn, have && !self);
    XtSetSensitive(g_adm.us_add_btn, us->available);
}

static void users_select_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    const CkUsersState *us = &g_adm.model.users;
    if (cbs && cbs->item_position >= 1 && cbs->item_position <= us->user_count) {
        snprintf(g_adm.us_selected, sizeof(g_adm.us_selected), "%s",
                 us->users[cbs->item_position - 1].user_name);
        update_user_detail();
    }
}

static void refresh_users_tab(void) {
    if (!g_adm.us_list) return;
    const CkUsersState *us = &g_adm.model.users;
    set_label(g_adm.us_hdr_lbl, us->status_msg);
    XmListDeleteAllItems(g_adm.us_list);

    if (!selected_user()) {
        g_adm.us_selected[0] = '\0';
        for (int i = 0; i < us->user_count; ++i) {
            if (us->users[i].uid == (uint64_t)getuid()) {
                snprintf(g_adm.us_selected, sizeof(g_adm.us_selected), "%s", us->users[i].user_name);
                break;
            }
        }
        if (!g_adm.us_selected[0] && us->user_count > 0) {
            snprintf(g_adm.us_selected, sizeof(g_adm.us_selected), "%s", us->users[0].user_name);
        }
    }

    if (us->user_count == 0) {
        XmString xs = XmStringCreateLocalized(us->available ? "(No user accounts reported)"
                                                            : "(accountsservice is not running)");
        XmListAddItemUnselected(g_adm.us_list, xs, 1);
        XmStringFree(xs);
    } else {
        int sel_pos = 0;
        XmString *items = (XmString *)calloc((size_t)us->user_count, sizeof(XmString));
        if (items) {
            for (int i = 0; i < us->user_count; ++i) {
                const CkUserAccount *u = &us->users[i];
                char row[320];
                snprintf(row, sizeof(row), "%-16s  %-28s  %-13s%s%s",
                         u->user_name,
                         u->real_name[0] ? u->real_name : "-",
                         u->account_type == CK_ACCOUNT_ADMINISTRATOR ? "Administrator" : "Standard",
                         u->locked ? "  [locked]" : "",
                         u->automatic_login ? "  [automatic login]" : "");
                items[i] = XmStringCreateLocalized(row);
                if (strcmp(u->user_name, g_adm.us_selected) == 0) sel_pos = i + 1;
            }
            XmListAddItemsUnselected(g_adm.us_list, items, us->user_count, 1);
            for (int i = 0; i < us->user_count; ++i) XmStringFree(items[i]);
            free(items);
            if (sel_pos > 0) XmListSelectPos(g_adm.us_list, sel_pos, False);
        }
    }
    update_user_detail();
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

    refresh_users_tab();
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
            "Hardware Firmware Updates (fwupd) and Users (accountsservice)\n"
            "for CK Core CDE.",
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

/* The realized shell has the content's preferred size. Keep it within the
 * screen so small displays still get a usable window; the form then lays
 * the tabs out in the space that remains. */
static void fit_initial_size_to_screen(void) {
    Screen *scr = XtScreen(g_adm.toplevel);
    Dimension w = 0, h = 0;
    XtVaGetValues(g_adm.toplevel, XmNwidth, &w, XmNheight, &h, NULL);
    int max_w = WidthOfScreen(scr) * 9 / 10;
    int max_h = HeightOfScreen(scr) * 9 / 10;
    int new_w = (int)w > max_w ? max_w : (int)w;
    int new_h = (int)h > max_h ? max_h : (int)h;
    if (new_w > 0 && new_h > 0 && (new_w != (int)w || new_h != (int)h)) {
        XtVaSetValues(g_adm.toplevel, XmNwidth, (Dimension)new_w,
                      XmNheight, (Dimension)new_h, NULL);
    }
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
    add_menu_btn(view_pd, "Users", view_tab_menu_cb, (XtPointer)CK_ADMIN_TAB_USERS);

    Widget help_pd = XmCreatePulldownMenu(mbar, "helpPD", NULL, 0);
    Widget help_cas = XtVaCreateManagedWidget("Help", xmCascadeButtonWidgetClass, mbar,
                                              XmNsubMenuId, help_pd, NULL);
    XtVaSetValues(mbar, XmNmenuHelpWidget, help_cas, NULL);
    add_menu_btn(help_pd, "About System Administration...", about_admin_cb, NULL);

    /* No fixed width: the form takes the preferred size of the tab stack
     * (tab row and every page) and the status line, so the window opens
     * wide enough at any font size and display scale. */
    Widget work = XtVaCreateManagedWidget(
        "adminWorkForm", xmFormWidgetClass, g_adm.main_win, NULL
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
    Widget cat_lbls[CK_DEFAULT_COUNT];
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
        cat_lbls[c] = XtVaCreateManagedWidget(
            "defCatLbl", xmLabelWidgetClass, p0,
            XmNlabelString, lxs,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNleftAttachment, XmATTACH_FORM,
            XmNtopAttachment, XmATTACH_OPPOSITE_WIDGET,
            XmNtopWidget, g_adm.def_opt_menus[c],
            XmNbottomAttachment, XmATTACH_OPPOSITE_WIDGET,
            XmNbottomWidget, g_adm.def_opt_menus[c],
            NULL
        );
        XmStringFree(lxs);
        prev_anchor = g_adm.def_opt_menus[c];
    }
    /* Line the option menus up after the widest category label, measured
     * in the actual font, so the labels are not cut off at larger scales. */
    Dimension cat_w = 0;
    for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
        Dimension w = 0;
        XtVaGetValues(cat_lbls[c], XmNwidth, &w, NULL);
        if (w > cat_w) cat_w = w;
    }
    if (cat_w > 0) {
        for (int c = 0; c < CK_DEFAULT_COUNT; ++c) {
            XtVaSetValues(g_adm.def_opt_menus[c], XmNleftOffset, (int)cat_w + 12, NULL);
        }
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

    /* --- Tab 3: Users --- */
    Widget p3 = create_tab_page("usersPage", "Users");
    g_adm.tab_pages[CK_ADMIN_TAB_USERS] = p3;

    g_adm.us_hdr_lbl = XtVaCreateManagedWidget(
        "usHdrLbl", xmLabelWidgetClass, p3,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM, NULL
    );

    Widget us_btn_row = XtVaCreateManagedWidget(
        "usBtnRow", xmRowColumnWidgetClass, p3,
        XmNorientation, XmHORIZONTAL, XmNspacing, 8,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    g_adm.us_add_btn = XtVaCreateManagedWidget(
        "usAddBtn", xmPushButtonWidgetClass, us_btn_row,
        XmNlabelString, XmStringCreateLocalized("Add User..."), NULL
    );
    XtAddCallback(g_adm.us_add_btn, XmNactivateCallback, users_add_cb, NULL);
    g_adm.us_password_btn = XtVaCreateManagedWidget(
        "usPasswordBtn", xmPushButtonWidgetClass, us_btn_row,
        XmNlabelString, XmStringCreateLocalized("Set Password..."), NULL
    );
    XtAddCallback(g_adm.us_password_btn, XmNactivateCallback, users_password_cb, NULL);
    g_adm.us_delete_btn = XtVaCreateManagedWidget(
        "usDeleteBtn", xmPushButtonWidgetClass, us_btn_row,
        XmNlabelString, XmStringCreateLocalized("Delete User..."), NULL
    );
    XtAddCallback(g_adm.us_delete_btn, XmNactivateCallback, users_delete_cb, NULL);

    Widget us_flag_row = XtVaCreateManagedWidget(
        "usFlagRow", xmRowColumnWidgetClass, p3,
        XmNorientation, XmHORIZONTAL, XmNspacing, 16,
        XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, us_btn_row, XmNbottomOffset, 8,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    g_adm.us_admin_toggle = XtVaCreateManagedWidget(
        "usAdminToggle", xmToggleButtonWidgetClass, us_flag_row,
        XmNlabelString, XmStringCreateLocalized("Administrator"), NULL
    );
    XtAddCallback(g_adm.us_admin_toggle, XmNvalueChangedCallback, users_flag_toggle_cb,
                  (XtPointer)(intptr_t)USER_FLAG_ADMIN);
    g_adm.us_locked_toggle = XtVaCreateManagedWidget(
        "usLockedToggle", xmToggleButtonWidgetClass, us_flag_row,
        XmNlabelString, XmStringCreateLocalized("Account locked"), NULL
    );
    XtAddCallback(g_adm.us_locked_toggle, XmNvalueChangedCallback, users_flag_toggle_cb,
                  (XtPointer)(intptr_t)USER_FLAG_LOCKED);
    g_adm.us_autologin_toggle = XtVaCreateManagedWidget(
        "usAutologinToggle", xmToggleButtonWidgetClass, us_flag_row,
        XmNlabelString, XmStringCreateLocalized("Log in automatically"), NULL
    );
    XtAddCallback(g_adm.us_autologin_toggle, XmNvalueChangedCallback, users_flag_toggle_cb,
                  (XtPointer)(intptr_t)USER_FLAG_AUTOLOGIN);

    Widget us_name_row = XtVaCreateManagedWidget(
        "usNameRow", xmRowColumnWidgetClass, p3,
        XmNorientation, XmHORIZONTAL, XmNspacing, 8,
        XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, us_flag_row, XmNbottomOffset, 6,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    XtVaCreateManagedWidget(
        "usRealNameLbl", xmLabelWidgetClass, us_name_row,
        XmNlabelString, XmStringCreateLocalized("Full name:"), NULL
    );
    g_adm.us_realname_tf = XtVaCreateManagedWidget(
        "usRealNameTF", xmTextFieldWidgetClass, us_name_row, XmNcolumns, 32, NULL
    );
    XtAddCallback(g_adm.us_realname_tf, XmNactivateCallback, users_rename_cb, NULL);
    g_adm.us_rename_btn = XtVaCreateManagedWidget(
        "usRenameBtn", xmPushButtonWidgetClass, us_name_row,
        XmNlabelString, XmStringCreateLocalized("Apply Name"), NULL
    );
    XtAddCallback(g_adm.us_rename_btn, XmNactivateCallback, users_rename_cb, NULL);

    g_adm.us_detail_lbl = XtVaCreateManagedWidget(
        "usDetailLbl", xmLabelWidgetClass, p3,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, us_name_row, XmNbottomOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM, NULL
    );

    g_adm.us_list = XmCreateScrolledList(p3, "usUserList", NULL, 0);
    XtVaSetValues(g_adm.us_list, XmNvisibleItemCount, 6, NULL);
    XtVaSetValues(XtParent(g_adm.us_list),
                  XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_adm.us_hdr_lbl, XmNtopOffset, 6,
                  XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, g_adm.us_detail_lbl, XmNbottomOffset, 8,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(g_adm.us_list, XmNbrowseSelectionCallback, users_select_cb, NULL);
    XtManageChild(g_adm.us_list);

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
            printf("Usage: ck-admin [--tab default-apps|datetime|firmware|users] [-session <id>]\n"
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

    XtSetMappedWhenManaged(g_adm.toplevel, False);
    XtRealizeWidget(g_adm.toplevel);
    fit_initial_size_to_screen();
    session_apply_geometry(g_adm.toplevel, g_adm.session_data, "x", "y", "w", "h");
    XtMapWidget(g_adm.toplevel);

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
