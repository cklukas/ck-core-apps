/*
 * ck-status.c - Authentic CDE Motif Workstation & Laptop Status Console,
 *               FreeDesktop Notification Server, StatusNotifier Host,
 *               Native Wi-Fi & VPN Onboarding, NetworkManager SecretAgent,
 *               BlueZ Pairing Agent, MPRIS Transport, and Front Panel Gauge.
 */

#define _GNU_SOURCE
#include "ck-status.h"
#include "ck-ac-plug-icons.h"

#include "../shared/about_dialog.h"
#include "../shared/cde_palette.h"
#include "../shared/dpi_utils.h"
#include "../shared/session_utils.h"

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>
#include <X11/extensions/scrnsaver.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>

#include <Xm/CascadeB.h>
#include <Xm/DialogS.h>
#include <Xm/DrawingA.h>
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
#include <Xm/Separator.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>
#include <Xm/ToggleBG.h>

#include <ctype.h>
#include <dbus/dbus.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern void ck_status_set_raise_callback(void (*cb)(const char *tab, void *userdata));

typedef struct {
    char   buf[256];
    size_t len;
    bool   echo_on;
    bool   suppress;
    Widget tf;
} MaskedField;

typedef struct {
    XtAppContext app_ctx;
    Display *dpy;
    int screen_num;
    Visual *visual;
    Colormap cmap;
    int depth;

    Widget toplevel;
    bool gauge_mode;
    bool daemon_hidden;
    bool standalone;

    CkStatusModel model;
    CkStatusTab current_tab;

    /* Colors derived from Motif/CDE palette */
    Pixel bg_px, fg_px, ts_px, bs_px, sel_px;
    double bg_r, bg_g, bg_b;
    double fg_r, fg_g, fg_b;
    double ts_r, ts_g, ts_b;
    double bs_r, bs_g, bs_b;

    /* Console widgets */
    Widget main_win;
    Widget work_form;
    Widget tab_rc;
    Widget header_canvas;
    Widget tab_buttons[CK_TAB_COUNT];
    Widget tab_pages[CK_TAB_COUNT];

    /* Overview widgets */
    Widget ov_summary_lbl;
    Widget ov_media_lbl;
    Widget ov_mpris_prev_btn;
    Widget ov_mpris_play_btn;
    Widget ov_mpris_next_btn;
    Widget ov_dnd_toggle;
    Widget ov_wifi_toggle;
    Widget ov_bt_toggle;
    Widget ov_pin_toggle;

    /* Notifications & SNI Tray widgets */
    Widget notif_count_lbl;
    Widget notif_dnd_toggle;
    Widget notif_list;
    int selected_notif_idx;
    uint32_t notif_action_id;
    Widget notif_action_btns[CK_STATUS_MAX_NOTIF_ACTIONS];
    char notif_action_keys[CK_STATUS_MAX_NOTIF_ACTIONS][64];
    Widget sni_strip_rc;
    Widget sni_empty_lbl;
    int sni_btn_count;
    Widget sni_btns[CK_STATUS_MAX_SNI_ITEMS];
    Pixmap sni_pixmaps[CK_STATUS_MAX_SNI_ITEMS];

    /* Power tab widgets */
    Widget pwr_canvas;
    Widget pwr_detail_lbl;
    Widget pwr_prof_btns[3];
    Widget pwr_ac_opt;
    Widget pwr_ac_items[4];
    Widget pwr_bat_opt;
    Widget pwr_bat_items[5];
    Widget pwr_lid_opt;
    Widget pwr_lid_items[4];

    /* X11 Power / Lid / Display Ergonomics runtime state */
    bool is_wayland_session;
    bool x11_lid_initialized;
    bool x11_lid_closed;
    bool x11_idle_suspend_fired;
    char x11_clamshell_output[64];
    bool x11_clamshell_via_prop;
    RROutput x11_clamshell_rrout;
    RRCrtc   x11_clamshell_crtc;
    RRMode   x11_clamshell_mode;
    int      x11_clamshell_x;
    int      x11_clamshell_y;
    Rotation x11_clamshell_rot;
    time_t   x11_ergo_mtime;
    int      x11_ergo_last_min;

    /* Network & VPN tab widgets */
    Widget net_detail_lbl;
    Widget net_wifi_toggle;
    Widget net_ap_list;
    Widget net_vpn_list;
    int selected_ap_idx;
    int selected_vpn_idx;

    /* Native Motif Wi-Fi Onboarding Dialog */
    Widget wifi_dlg_shell;
    bool   wifi_dlg_open;
    bool   wifi_dlg_hidden;
    bool   wifi_dlg_rsn_sae;
    CkWifiSecurity wifi_dlg_sec;
    char   wifi_dlg_dev_path[128];
    char   wifi_dlg_ap_path[128];
    Widget wifi_ssid_tf;
    Widget wifi_sec_btns[3];
    Widget wifi_psk_box;
    MaskedField wifi_psk_mf;
    Widget wifi_eap_box;
    Widget wifi_eap_peap_tb;
    Widget wifi_eap_ttls_tb;
    Widget wifi_p2_mschap_tb;
    Widget wifi_p2_pap_tb;
    Widget wifi_ident_tf;
    Widget wifi_anon_tf;
    Widget wifi_ca_tf;
    Widget wifi_sysca_tb;
    MaskedField wifi_eap_pass_mf;
    Widget wifi_show_pw_tb;

    /* Native Motif NetworkManager SecretAgent Dialog */
    Widget secret_dlg_shell;
    bool   secret_dlg_open;
    CkSecretRequest active_secret_req;
    Widget secret_hdr_lbl;
    Widget secret_sub_lbl;
    MaskedField secret_mf;
    Widget secret_show_tb;

    /* Bluetooth tab widgets */
    Widget bt_detail_lbl;
    Widget bt_power_toggle;
    Widget bt_scan_toggle;
    Widget bt_dev_list;
    int selected_bt_idx;

    /* Native Motif BlueZ Agent1 Pairing Dialog */
    Widget bt_dlg_shell;
    bool   bt_dlg_open;
    CkBtAgentRequest active_bt_req;
    Widget bt_dlg_hdr_lbl;
    Widget bt_dlg_code_lbl;
    Widget bt_dlg_pin_box;
    Widget bt_dlg_pin_tf;
    Widget bt_dlg_accept_btn;
    Widget bt_dlg_reject_btn;

    /* Toast notification banner */
    Widget toast_shell;
    Widget toast_app_lbl;
    Widget toast_sum_lbl;
    Widget toast_body_lbl;
    Widget toast_actions_rc;
    Widget toast_action_btns[CK_STATUS_MAX_NOTIF_ACTIONS];
    char toast_action_keys[CK_STATUS_MAX_NOTIF_ACTIONS][64];
    char toast_default_key[64];
    uint32_t toast_notif_id;
    XtIntervalId toast_timer;

    /* Inline MPRIS2 Media Transport Popup */
    Widget media_popup_shell;
    bool   media_popup_open;
    Widget media_popup_hdr_lbl;
    Widget media_popup_title_lbl;
    Widget media_popup_artist_lbl;
    Widget media_popup_prev_btn;
    Widget media_popup_play_btn;
    Widget media_popup_stop_btn;
    Widget media_popup_next_btn;

    /* Gauge mode widgets */
    Widget gauge_canvas;
    Widget gauge_popup;

    /* Dynamic WM_HINTS icon pixmap */
    Pixmap icon_pixmap;
    int icon_w, icon_h;

    /* State / test IPC atoms */
    Atom atom_state;
    Atom atom_ipc;
    Atom atom_utf8;
    Atom atom_power_last_action;
    Atom atom_night_light_state;
    Atom atom_wayland_outputs;
    Atom atom_wm_request;
    Atom atom_x11_topology;
} CkStatusApp;

static CkStatusApp g_app = {0};

static void refresh_all_ui(void);
static void switch_to_tab(CkStatusTab tab);
static void publish_status_state(void);

static void set_label_text(Widget lbl, const char *txt) {
    if (!lbl) return;
    XmString xs = XmStringCreateLocalized((char *)(txt ? txt : ""));
    XtVaSetValues(lbl, XmNlabelString, xs, NULL);
    XmStringFree(xs);
}

static void json_esc(const char *src, char *dst, size_t dst_sz) {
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

/* -------------------------------------------------------------------------
 * Masked Password Field Helper (Typing, Pasting & Toggle Echo Safe)
 * ------------------------------------------------------------------------- */
static void masked_field_clear(MaskedField *mf) {
    if (!mf) return;
    volatile char *vp = mf->buf;
    for (size_t i = 0; i < sizeof(mf->buf); ++i) vp[i] = 0;
    mf->len = 0;
    if (mf->tf) {
        mf->suppress = true;
        XmTextFieldSetString(mf->tf, "");
        mf->suppress = false;
    }
}

static void masked_field_set_value(MaskedField *mf, const char *val) {
    if (!mf) return;
    masked_field_clear(mf);
    if (!val) return;
    snprintf(mf->buf, sizeof(mf->buf), "%s", val);
    mf->len = strlen(mf->buf);
    if (mf->tf) {
        mf->suppress = true;
        if (mf->echo_on) {
            XmTextFieldSetString(mf->tf, mf->buf);
        } else {
            char stars[256];
            memset(stars, '*', mf->len);
            stars[mf->len] = '\0';
            XmTextFieldSetString(mf->tf, stars);
        }
        mf->suppress = false;
    }
}

static void masked_field_set_echo(MaskedField *mf, bool echo_on) {
    if (!mf) return;
    mf->echo_on = echo_on;
    if (!mf->tf) return;
    mf->suppress = true;
    if (echo_on) {
        XmTextFieldSetString(mf->tf, mf->buf);
    } else {
        char stars[256];
        memset(stars, '*', mf->len);
        stars[mf->len] = '\0';
        XmTextFieldSetString(mf->tf, stars);
    }
    mf->suppress = false;
}

static void masked_field_modify_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    MaskedField *mf = (MaskedField *)client_data;
    if (!mf || mf->suppress) return;
    XmTextVerifyCallbackStruct *cbs = (XmTextVerifyCallbackStruct *)call_data;
    if (!cbs) return;

    long start = cbs->startPos < 0 ? 0 : cbs->startPos;
    long end = cbs->endPos < start ? start : cbs->endPos;
    if ((size_t)start > mf->len) start = (long)mf->len;
    if ((size_t)end > mf->len) end = (long)mf->len;

    size_t del_len = (size_t)(end - start);
    int add_len = (cbs->text && cbs->text->ptr && cbs->text->length > 0) ? cbs->text->length : 0;
    if (mf->len - del_len + (size_t)add_len >= sizeof(mf->buf) - 1) {
        cbs->doit = False;
        return;
    }
    if (del_len > 0) {
        memmove(mf->buf + start, mf->buf + end, mf->len - (size_t)end + 1);
        mf->len -= del_len;
    }
    if (add_len > 0) {
        memmove(mf->buf + start + add_len, mf->buf + start, mf->len - (size_t)start + 1);
        memcpy(mf->buf + start, cbs->text->ptr, (size_t)add_len);
        mf->len += (size_t)add_len;
        mf->buf[mf->len] = '\0';
        if (!mf->echo_on) {
            for (int i = 0; i < add_len; ++i) cbs->text->ptr[i] = '*';
        }
    }
}

static void popup_transient_dialog(Widget shell) {
    if (!shell || !g_app.dpy) return;
    if (!XtIsRealized(shell)) XtRealizeWidget(shell);
    XtPopup(shell, XtGrabNone);
    Window win = XtWindow(shell);
    if (win) {
        int sw = DisplayWidth(g_app.dpy, g_app.screen_num);
        int sh = DisplayHeight(g_app.dpy, g_app.screen_num);
        Dimension dw = 420, dh = 260;
        XtVaGetValues(shell, XmNwidth, &dw, XmNheight, &dh, NULL);
        if (dw < 120) dw = 420;
        if (dh < 80) dh = 260;
        int px = (sw - (int)dw) / 2;
        int py = (sh - (int)dh) / 2;
        if (px < 16) px = 16;
        if (py < 16) py = 16;
        XMoveWindow(g_app.dpy, win, px, py);
        XMapRaised(g_app.dpy, win);
        XFlush(g_app.dpy);
    }
}

/* -------------------------------------------------------------------------
 * 1. Native Motif Wi-Fi Onboarding Dialog (WPA2/3-PSK, WPA-EAP 802.1X, Hidden)
 * ------------------------------------------------------------------------- */
static void update_wifi_dlg_security_mode(CkWifiSecurity sec) {
    g_app.wifi_dlg_sec = sec;
    for (int i = 0; i < 3; ++i) {
        if (g_app.wifi_sec_btns[i]) {
            XmToggleButtonSetState(g_app.wifi_sec_btns[i], (i == (int)sec) ? True : False, False);
        }
    }
    if (g_app.wifi_psk_box) {
        if (sec == CK_WIFI_SEC_WPA_PSK) XtManageChild(g_app.wifi_psk_box);
        else XtUnmanageChild(g_app.wifi_psk_box);
    }
    if (g_app.wifi_eap_box) {
        if (sec == CK_WIFI_SEC_WPA_EAP) XtManageChild(g_app.wifi_eap_box);
        else XtUnmanageChild(g_app.wifi_eap_box);
    }
    if (g_app.wifi_show_pw_tb) {
        XtSetSensitive(g_app.wifi_show_pw_tb, (sec != CK_WIFI_SEC_OPEN) ? True : False);
    }
}

static void cb_wifi_sec_radio(Widget w, XtPointer client_data, XtPointer call_data) {
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && !cbs->set) {
        XmToggleButtonSetState(w, True, False);
        return;
    }
    update_wifi_dlg_security_mode((CkWifiSecurity)(intptr_t)client_data);
}

static void cb_wifi_show_pw(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)client_data;
    (void)call_data;
    bool show = (XmToggleButtonGetState(w) != False);
    masked_field_set_echo(&g_app.wifi_psk_mf, show);
    masked_field_set_echo(&g_app.wifi_eap_pass_mf, show);
}

static void cb_wifi_eap_radio(Widget w, XtPointer client_data, XtPointer call_data) {
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && !cbs->set) {
        XmToggleButtonSetState(w, True, False);
        return;
    }
    int which = (int)(intptr_t)client_data;
    XmToggleButtonSetState(g_app.wifi_eap_peap_tb, which == 0 ? True : False, False);
    XmToggleButtonSetState(g_app.wifi_eap_ttls_tb, which == 1 ? True : False, False);
}

static void cb_wifi_p2_radio(Widget w, XtPointer client_data, XtPointer call_data) {
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && !cbs->set) {
        XmToggleButtonSetState(w, True, False);
        return;
    }
    int which = (int)(intptr_t)client_data;
    XmToggleButtonSetState(g_app.wifi_p2_mschap_tb, which == 0 ? True : False, False);
    XmToggleButtonSetState(g_app.wifi_p2_pap_tb, which == 1 ? True : False, False);
}

static void close_wifi_dialog(void) {
    g_app.wifi_dlg_open = false;
    masked_field_clear(&g_app.wifi_psk_mf);
    masked_field_clear(&g_app.wifi_eap_pass_mf);
    if (g_app.wifi_dlg_shell && XtIsRealized(g_app.wifi_dlg_shell)) {
        XtPopdown(g_app.wifi_dlg_shell);
    }
    publish_status_state();
}

static void cb_wifi_dlg_cancel(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    close_wifi_dialog();
}

static void cb_wifi_dlg_connect(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    CkWifiOnboardingReq req;
    memset(&req, 0, sizeof(req));

    char *ssid_s = g_app.wifi_ssid_tf ? XmTextFieldGetString(g_app.wifi_ssid_tf) : NULL;
    snprintf(req.ssid, sizeof(req.ssid), "%s", ssid_s ? ssid_s : "");
    if (ssid_s) XtFree(ssid_s);
    if (!req.ssid[0]) return;

    snprintf(req.device_path, sizeof(req.device_path), "%s", g_app.wifi_dlg_dev_path);
    snprintf(req.ap_path, sizeof(req.ap_path), "%s", g_app.wifi_dlg_ap_path);
    req.hidden = g_app.wifi_dlg_hidden;
    req.security = g_app.wifi_dlg_sec;
    req.rsn_sae = g_app.wifi_dlg_rsn_sae;

    if (req.security == CK_WIFI_SEC_WPA_PSK) {
        snprintf(req.psk, sizeof(req.psk), "%s", g_app.wifi_psk_mf.buf);
    } else if (req.security == CK_WIFI_SEC_WPA_EAP) {
        bool is_ttls = g_app.wifi_eap_ttls_tb && XmToggleButtonGetState(g_app.wifi_eap_ttls_tb);
        bool is_pap = g_app.wifi_p2_pap_tb && XmToggleButtonGetState(g_app.wifi_p2_pap_tb);
        snprintf(req.eap_method, sizeof(req.eap_method), "%s", is_ttls ? "ttls" : "peap");
        snprintf(req.phase2_auth, sizeof(req.phase2_auth), "%s", is_pap ? "pap" : "mschapv2");

        char *id_s = g_app.wifi_ident_tf ? XmTextFieldGetString(g_app.wifi_ident_tf) : NULL;
        char *an_s = g_app.wifi_anon_tf ? XmTextFieldGetString(g_app.wifi_anon_tf) : NULL;
        char *ca_s = g_app.wifi_ca_tf ? XmTextFieldGetString(g_app.wifi_ca_tf) : NULL;
        snprintf(req.identity, sizeof(req.identity), "%s", id_s ? id_s : "");
        snprintf(req.anon_identity, sizeof(req.anon_identity), "%s", an_s ? an_s : "");
        snprintf(req.ca_cert_path, sizeof(req.ca_cert_path), "%s", ca_s ? ca_s : "");
        if (id_s) XtFree(id_s);
        if (an_s) XtFree(an_s);
        if (ca_s) XtFree(ca_s);

        req.system_ca_certs = g_app.wifi_sysca_tb && (XmToggleButtonGetState(g_app.wifi_sysca_tb) != False);
        snprintf(req.password, sizeof(req.password), "%s", g_app.wifi_eap_pass_mf.buf);
    }

    ck_status_net_add_and_activate_wifi(&req);
    close_wifi_dialog();
    usleep(80000);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void ensure_wifi_dialog(void) {
    if (g_app.wifi_dlg_shell || !g_app.toplevel) return;

    Arg args[6];
    int n = 0;
    XtSetArg(args[n], XmNtitle, "Connect to Wi-Fi Network"); n++;
    XtSetArg(args[n], XmNallowShellResize, True); n++;
    XtSetArg(args[n], XmNtransientFor, g_app.toplevel); n++;
    g_app.wifi_dlg_shell = XmCreateDialogShell(g_app.toplevel, "wifiConnectShell", args, n);

    double sc = ck_dpi_get_widget_scale(g_app.toplevel);
    Widget rc = XtVaCreateManagedWidget(
        "wifiDlgRC", xmRowColumnWidgetClass, g_app.wifi_dlg_shell,
        XmNorientation, XmVERTICAL,
        XmNmarginWidth, ck_dpi_scale_dim(14, sc),
        XmNmarginHeight, ck_dpi_scale_dim(12, sc),
        XmNspacing, ck_dpi_scale_dim(6, sc),
        XmNwidth, ck_dpi_scale_dim(430, sc),
        NULL
    );

    XtVaCreateManagedWidget("wSsidLbl", xmLabelWidgetClass, rc,
                            XmNlabelString, XmStringCreateLocalized("Network Name (SSID):"),
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.wifi_ssid_tf = XtVaCreateManagedWidget("wifiSsidTF", xmTextFieldWidgetClass, rc, XmNcolumns, 34, NULL);

    XtVaCreateManagedWidget("wSecLbl", xmLabelWidgetClass, rc,
                            XmNlabelString, XmStringCreateLocalized("Wireless Security:"),
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    Widget sec_row = XtVaCreateManagedWidget(
        "wSecRow", xmRowColumnWidgetClass, rc,
        XmNorientation, XmHORIZONTAL, XmNspacing, 6, NULL
    );
    const char *sec_names[3] = {"Open", "WPA2 / WPA3 Personal", "WPA-Enterprise (802.1X)"};
    for (int i = 0; i < 3; ++i) {
        g_app.wifi_sec_btns[i] = XtVaCreateManagedWidget(
            "wSecBtn", xmToggleButtonWidgetClass, sec_row,
            XmNlabelString, XmStringCreateLocalized((char *)sec_names[i]),
            XmNindicatorType, XmONE_OF_MANY,
            NULL
        );
        XtAddCallback(g_app.wifi_sec_btns[i], XmNvalueChangedCallback, cb_wifi_sec_radio, (XtPointer)(intptr_t)i);
    }

    /* Personal PSK box */
    g_app.wifi_psk_box = XtVaCreateManagedWidget(
        "wifiPskBox", xmRowColumnWidgetClass, rc,
        XmNorientation, XmVERTICAL, XmNspacing, 4, NULL
    );
    XtVaCreateManagedWidget("pskLbl", xmLabelWidgetClass, g_app.wifi_psk_box,
                            XmNlabelString, XmStringCreateLocalized("Wi-Fi Passphrase (WPA2 / WPA3):"),
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.wifi_psk_mf.tf = XtVaCreateManagedWidget("wifiPskTF", xmTextFieldWidgetClass, g_app.wifi_psk_box,
                                                   XmNcolumns, 34, NULL);
    XtAddCallback(g_app.wifi_psk_mf.tf, XmNmodifyVerifyCallback, masked_field_modify_cb, &g_app.wifi_psk_mf);
    XtAddCallback(g_app.wifi_psk_mf.tf, XmNactivateCallback, cb_wifi_dlg_connect, NULL);

    /* Enterprise 802.1X box */
    g_app.wifi_eap_box = XtVaCreateWidget(
        "wifiEapBox", xmRowColumnWidgetClass, rc,
        XmNorientation, XmVERTICAL, XmNspacing, 4, NULL
    );
    Widget eap_row = XtVaCreateManagedWidget(
        "eapRow", xmRowColumnWidgetClass, g_app.wifi_eap_box,
        XmNorientation, XmHORIZONTAL, XmNspacing, 8, NULL
    );
    XtVaCreateManagedWidget("eapLbl", xmLabelWidgetClass, eap_row,
                            XmNlabelString, XmStringCreateLocalized("EAP:"), NULL);
    g_app.wifi_eap_peap_tb = XtVaCreateManagedWidget(
        "eapPeap", xmToggleButtonWidgetClass, eap_row,
        XmNlabelString, XmStringCreateLocalized("PEAP"),
        XmNindicatorType, XmONE_OF_MANY, XmNset, True, NULL
    );
    g_app.wifi_eap_ttls_tb = XtVaCreateManagedWidget(
        "eapTtls", xmToggleButtonWidgetClass, eap_row,
        XmNlabelString, XmStringCreateLocalized("TTLS"),
        XmNindicatorType, XmONE_OF_MANY, NULL
    );
    XtAddCallback(g_app.wifi_eap_peap_tb, XmNvalueChangedCallback, cb_wifi_eap_radio, (XtPointer)0);
    XtAddCallback(g_app.wifi_eap_ttls_tb, XmNvalueChangedCallback, cb_wifi_eap_radio, (XtPointer)1);

    XtVaCreateManagedWidget("p2Lbl", xmLabelWidgetClass, eap_row,
                            XmNlabelString, XmStringCreateLocalized("  Inner:"), NULL);
    g_app.wifi_p2_mschap_tb = XtVaCreateManagedWidget(
        "p2Mschap", xmToggleButtonWidgetClass, eap_row,
        XmNlabelString, XmStringCreateLocalized("MSCHAPv2"),
        XmNindicatorType, XmONE_OF_MANY, XmNset, True, NULL
    );
    g_app.wifi_p2_pap_tb = XtVaCreateManagedWidget(
        "p2Pap", xmToggleButtonWidgetClass, eap_row,
        XmNlabelString, XmStringCreateLocalized("PAP"),
        XmNindicatorType, XmONE_OF_MANY, NULL
    );
    XtAddCallback(g_app.wifi_p2_mschap_tb, XmNvalueChangedCallback, cb_wifi_p2_radio, (XtPointer)0);
    XtAddCallback(g_app.wifi_p2_pap_tb, XmNvalueChangedCallback, cb_wifi_p2_radio, (XtPointer)1);

    XtVaCreateManagedWidget("idLbl", xmLabelWidgetClass, g_app.wifi_eap_box,
                            XmNlabelString, XmStringCreateLocalized("Username / Identity:"),
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.wifi_ident_tf = XtVaCreateManagedWidget("wifiIdentTF", xmTextFieldWidgetClass, g_app.wifi_eap_box,
                                                  XmNcolumns, 34, NULL);

    XtVaCreateManagedWidget("anLbl", xmLabelWidgetClass, g_app.wifi_eap_box,
                            XmNlabelString, XmStringCreateLocalized("Anonymous Identity (optional):"),
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.wifi_anon_tf = XtVaCreateManagedWidget("wifiAnonTF", xmTextFieldWidgetClass, g_app.wifi_eap_box,
                                                 XmNcolumns, 34, NULL);

    g_app.wifi_sysca_tb = XtVaCreateManagedWidget(
        "wifiSysCaTB", xmToggleButtonWidgetClass, g_app.wifi_eap_box,
        XmNlabelString, XmStringCreateLocalized("Use System CA Certificates"),
        XmNset, True, NULL
    );
    XtVaCreateManagedWidget("caLbl", xmLabelWidgetClass, g_app.wifi_eap_box,
                            XmNlabelString, XmStringCreateLocalized("Custom CA Certificate Path (if not using System CA):"),
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.wifi_ca_tf = XtVaCreateManagedWidget("wifiCaTF", xmTextFieldWidgetClass, g_app.wifi_eap_box,
                                               XmNcolumns, 34, NULL);

    XtVaCreateManagedWidget("epwLbl", xmLabelWidgetClass, g_app.wifi_eap_box,
                            XmNlabelString, XmStringCreateLocalized("802.1X Password:"),
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.wifi_eap_pass_mf.tf = XtVaCreateManagedWidget("wifiEapPassTF", xmTextFieldWidgetClass, g_app.wifi_eap_box,
                                                        XmNcolumns, 34, NULL);
    XtAddCallback(g_app.wifi_eap_pass_mf.tf, XmNmodifyVerifyCallback, masked_field_modify_cb, &g_app.wifi_eap_pass_mf);
    XtAddCallback(g_app.wifi_eap_pass_mf.tf, XmNactivateCallback, cb_wifi_dlg_connect, NULL);

    g_app.wifi_show_pw_tb = XtVaCreateManagedWidget(
        "wifiShowPwTB", xmToggleButtonWidgetClass, rc,
        XmNlabelString, XmStringCreateLocalized("Show password"),
        NULL
    );
    XtAddCallback(g_app.wifi_show_pw_tb, XmNvalueChangedCallback, cb_wifi_show_pw, NULL);

    XtVaCreateManagedWidget("wDlgSep", xmSeparatorGadgetClass, rc, NULL);
    Widget btn_row = XtVaCreateManagedWidget(
        "wDlgBtns", xmRowColumnWidgetClass, rc,
        XmNorientation, XmHORIZONTAL, XmNspacing, 10, NULL
    );
    Widget b_ok = XtVaCreateManagedWidget(
        "wifiConnectBtn", xmPushButtonWidgetClass, btn_row,
        XmNlabelString, XmStringCreateLocalized("Connect"), NULL
    );
    XtAddCallback(b_ok, XmNactivateCallback, cb_wifi_dlg_connect, NULL);

    Widget b_cn = XtVaCreateManagedWidget(
        "wifiCancelBtn", xmPushButtonWidgetClass, btn_row,
        XmNlabelString, XmStringCreateLocalized("Cancel"), NULL
    );
    XtAddCallback(b_cn, XmNactivateCallback, cb_wifi_dlg_cancel, NULL);

    Atom wm_del = XInternAtom(g_app.dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.wifi_dlg_shell, wm_del, cb_wifi_dlg_cancel, NULL);
}

static void open_wifi_onboarding_dialog(const CkWifiAp *ap, bool hidden) {
    ensure_wifi_dialog();
    if (!g_app.wifi_dlg_shell) return;

    g_app.wifi_dlg_hidden = hidden;
    g_app.wifi_dlg_rsn_sae = ap ? ap->rsn_sae : false;
    snprintf(g_app.wifi_dlg_dev_path, sizeof(g_app.wifi_dlg_dev_path), "%s",
             (ap && ap->device_dbus_path[0]) ? ap->device_dbus_path : g_app.model.net.wifi_device_path);
    snprintf(g_app.wifi_dlg_ap_path, sizeof(g_app.wifi_dlg_ap_path), "%s",
             (!hidden && ap) ? ap->ap_dbus_path : "/");

    XmTextFieldSetString(g_app.wifi_ssid_tf, (!hidden && ap) ? (char *)ap->ssid : "");
    XtVaSetValues(g_app.wifi_ssid_tf, XmNeditable, hidden ? True : False, NULL);

    XmToggleButtonSetState(g_app.wifi_show_pw_tb, False, False);
    g_app.wifi_psk_mf.echo_on = false;
    g_app.wifi_eap_pass_mf.echo_on = false;
    masked_field_clear(&g_app.wifi_psk_mf);
    masked_field_clear(&g_app.wifi_eap_pass_mf);
    XmTextFieldSetString(g_app.wifi_ident_tf, "");
    XmTextFieldSetString(g_app.wifi_anon_tf, "");
    XmTextFieldSetString(g_app.wifi_ca_tf, "");

    CkWifiSecurity sec = ap ? ap->security : CK_WIFI_SEC_WPA_PSK;
    update_wifi_dlg_security_mode(sec);

    g_app.wifi_dlg_open = true;
    popup_transient_dialog(g_app.wifi_dlg_shell);
    publish_status_state();
}

/* -------------------------------------------------------------------------
 * 2. Native Motif NetworkManager SecretAgent Dialog
 * ------------------------------------------------------------------------- */
static void close_secret_dialog(void) {
    g_app.secret_dlg_open = false;
    masked_field_clear(&g_app.secret_mf);
    if (g_app.secret_dlg_shell && XtIsRealized(g_app.secret_dlg_shell)) {
        XtPopdown(g_app.secret_dlg_shell);
    }
    publish_status_state();
}

static void cb_secret_show_toggle(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)client_data; (void)call_data;
    masked_field_set_echo(&g_app.secret_mf, XmToggleButtonGetState(w) != False);
}

static void cb_secret_submit(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    char val[256];
    snprintf(val, sizeof(val), "%s", g_app.secret_mf.buf);
    close_secret_dialog();
    ck_status_dbus_secret_reply(true, val);
    memset(val, 0, sizeof(val));
    usleep(60000);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void cb_secret_cancel(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    close_secret_dialog();
    ck_status_dbus_secret_reply(false, NULL);
}

static void ensure_secret_dialog(void) {
    if (g_app.secret_dlg_shell || !g_app.toplevel) return;

    Arg args[6];
    int n = 0;
    XtSetArg(args[n], XmNtitle, "Network Authentication Required"); n++;
    XtSetArg(args[n], XmNallowShellResize, True); n++;
    XtSetArg(args[n], XmNtransientFor, g_app.toplevel); n++;
    g_app.secret_dlg_shell = XmCreateDialogShell(g_app.toplevel, "nmSecretAgentShell", args, n);

    double sc = ck_dpi_get_widget_scale(g_app.toplevel);
    Widget rc = XtVaCreateManagedWidget(
        "secDlgRC", xmRowColumnWidgetClass, g_app.secret_dlg_shell,
        XmNorientation, XmVERTICAL,
        XmNmarginWidth, ck_dpi_scale_dim(14, sc),
        XmNmarginHeight, ck_dpi_scale_dim(12, sc),
        XmNspacing, ck_dpi_scale_dim(6, sc),
        XmNwidth, ck_dpi_scale_dim(400, sc),
        NULL
    );

    g_app.secret_hdr_lbl = XtVaCreateManagedWidget(
        "secHdr", xmLabelWidgetClass, rc,
        XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );
    g_app.secret_sub_lbl = XtVaCreateManagedWidget(
        "secSub", xmLabelWidgetClass, rc,
        XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );

    g_app.secret_mf.tf = XtVaCreateManagedWidget("secPassTF", xmTextFieldWidgetClass, rc, XmNcolumns, 32, NULL);
    XtAddCallback(g_app.secret_mf.tf, XmNmodifyVerifyCallback, masked_field_modify_cb, &g_app.secret_mf);
    XtAddCallback(g_app.secret_mf.tf, XmNactivateCallback, cb_secret_submit, NULL);

    g_app.secret_show_tb = XtVaCreateManagedWidget(
        "secShowTB", xmToggleButtonWidgetClass, rc,
        XmNlabelString, XmStringCreateLocalized("Show password"), NULL
    );
    XtAddCallback(g_app.secret_show_tb, XmNvalueChangedCallback, cb_secret_show_toggle, NULL);

    XtVaCreateManagedWidget("secSep", xmSeparatorGadgetClass, rc, NULL);
    Widget brow = XtVaCreateManagedWidget(
        "secBtns", xmRowColumnWidgetClass, rc,
        XmNorientation, XmHORIZONTAL, XmNspacing, 10, NULL
    );
    Widget b_ok = XtVaCreateManagedWidget(
        "secConnectBtn", xmPushButtonWidgetClass, brow,
        XmNlabelString, XmStringCreateLocalized("Authenticate"), NULL
    );
    XtAddCallback(b_ok, XmNactivateCallback, cb_secret_submit, NULL);

    Widget b_cn = XtVaCreateManagedWidget(
        "secCancelBtn", xmPushButtonWidgetClass, brow,
        XmNlabelString, XmStringCreateLocalized("Cancel"), NULL
    );
    XtAddCallback(b_cn, XmNactivateCallback, cb_secret_cancel, NULL);

    Atom wm_del = XInternAtom(g_app.dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.secret_dlg_shell, wm_del, cb_secret_cancel, NULL);
}

static void on_nm_secret_prompt(const CkSecretRequest *req, void *userdata) {
    (void)userdata;
    if (!req || g_app.gauge_mode) return;
    ensure_secret_dialog();
    if (!g_app.secret_dlg_shell) return;

    g_app.active_secret_req = *req;
    char hdr[192], sub[192];
    snprintf(hdr, sizeof(hdr), "Authentication required for %s \"%s\"",
             req->is_vpn ? "VPN" : "Wi-Fi network", req->conn_id);
    snprintf(sub, sizeof(sub), "Enter %s (%s):", req->secret_key, req->setting_name);
    set_label_text(g_app.secret_hdr_lbl, hdr);
    set_label_text(g_app.secret_sub_lbl, sub);

    XmToggleButtonSetState(g_app.secret_show_tb, False, False);
    g_app.secret_mf.echo_on = false;
    masked_field_clear(&g_app.secret_mf);

    g_app.secret_dlg_open = true;
    popup_transient_dialog(g_app.secret_dlg_shell);
    publish_status_state();
}

static void on_nm_secret_cancel(const char *conn_path, void *userdata) {
    (void)conn_path;
    (void)userdata;
    close_secret_dialog();
}

/* -------------------------------------------------------------------------
 * 3. Native Motif BlueZ Agent1 Pairing & Passkey Confirmation Dialog
 * ------------------------------------------------------------------------- */
static void close_bt_agent_dialog(void) {
    g_app.bt_dlg_open = false;
    if (g_app.bt_dlg_pin_tf) XmTextFieldSetString(g_app.bt_dlg_pin_tf, "");
    if (g_app.bt_dlg_shell && XtIsRealized(g_app.bt_dlg_shell)) {
        XtPopdown(g_app.bt_dlg_shell);
    }
    publish_status_state();
}

static void cb_bt_agent_accept(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    char entered[64] = {0};
    if (g_app.bt_dlg_pin_tf) {
        char *s = XmTextFieldGetString(g_app.bt_dlg_pin_tf);
        if (s) {
            snprintf(entered, sizeof(entered), "%s", s);
            XtFree(s);
        }
    }
    CkBtAgentReqType rtype = g_app.active_bt_req.type;
    close_bt_agent_dialog();
    if (rtype != CK_BT_AGENT_DISPLAY_PIN) {
        ck_status_dbus_bt_agent_reply(true, entered);
    }
    usleep(60000);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void cb_bt_agent_reject(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    CkBtAgentReqType rtype = g_app.active_bt_req.type;
    close_bt_agent_dialog();
    if (rtype != CK_BT_AGENT_DISPLAY_PIN) {
        ck_status_dbus_bt_agent_reply(false, NULL);
    }
}

static void ensure_bt_agent_dialog(void) {
    if (g_app.bt_dlg_shell || !g_app.toplevel) return;

    Arg args[6];
    int n = 0;
    XtSetArg(args[n], XmNtitle, "Bluetooth Pairing Request"); n++;
    XtSetArg(args[n], XmNallowShellResize, True); n++;
    XtSetArg(args[n], XmNtransientFor, g_app.toplevel); n++;
    g_app.bt_dlg_shell = XmCreateDialogShell(g_app.toplevel, "bluezAgentShell", args, n);

    double sc = ck_dpi_get_widget_scale(g_app.toplevel);
    Widget rc = XtVaCreateManagedWidget(
        "btDlgRC", xmRowColumnWidgetClass, g_app.bt_dlg_shell,
        XmNorientation, XmVERTICAL,
        XmNmarginWidth, ck_dpi_scale_dim(14, sc),
        XmNmarginHeight, ck_dpi_scale_dim(12, sc),
        XmNspacing, ck_dpi_scale_dim(8, sc),
        XmNwidth, ck_dpi_scale_dim(400, sc),
        NULL
    );

    g_app.bt_dlg_hdr_lbl = XtVaCreateManagedWidget(
        "btDlgHdr", xmLabelWidgetClass, rc,
        XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );
    g_app.bt_dlg_code_lbl = XtVaCreateManagedWidget(
        "btDlgCode", xmLabelWidgetClass, rc,
        XmNalignment, XmALIGNMENT_CENTER, NULL
    );

    g_app.bt_dlg_pin_box = XtVaCreateWidget(
        "btDlgPinBox", xmRowColumnWidgetClass, rc,
        XmNorientation, XmVERTICAL, XmNspacing, 4, NULL
    );
    XtVaCreateManagedWidget("btPinPrompt", xmLabelWidgetClass, g_app.bt_dlg_pin_box,
                            XmNlabelString, XmStringCreateLocalized("Enter PIN / Passkey:"),
                            XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.bt_dlg_pin_tf = XtVaCreateManagedWidget("btDlgPinTF", xmTextFieldWidgetClass, g_app.bt_dlg_pin_box,
                                                  XmNcolumns, 20, NULL);
    XtAddCallback(g_app.bt_dlg_pin_tf, XmNactivateCallback, cb_bt_agent_accept, NULL);

    XtVaCreateManagedWidget("btDlgSep", xmSeparatorGadgetClass, rc, NULL);
    Widget brow = XtVaCreateManagedWidget(
        "btDlgBtns", xmRowColumnWidgetClass, rc,
        XmNorientation, XmHORIZONTAL, XmNspacing, 10, NULL
    );
    g_app.bt_dlg_accept_btn = XtVaCreateManagedWidget(
        "btDlgAcceptBtn", xmPushButtonWidgetClass, brow,
        XmNlabelString, XmStringCreateLocalized("Confirm & Pair"), NULL
    );
    XtAddCallback(g_app.bt_dlg_accept_btn, XmNactivateCallback, cb_bt_agent_accept, NULL);

    g_app.bt_dlg_reject_btn = XtVaCreateManagedWidget(
        "btDlgRejectBtn", xmPushButtonWidgetClass, brow,
        XmNlabelString, XmStringCreateLocalized("Reject"), NULL
    );
    XtAddCallback(g_app.bt_dlg_reject_btn, XmNactivateCallback, cb_bt_agent_reject, NULL);

    Atom wm_del = XInternAtom(g_app.dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.bt_dlg_shell, wm_del, cb_bt_agent_reject, NULL);
}

static void on_bt_agent_prompt(const CkBtAgentRequest *req, void *userdata) {
    (void)userdata;
    if (!req || g_app.gauge_mode) return;
    ensure_bt_agent_dialog();
    if (!g_app.bt_dlg_shell) return;

    g_app.active_bt_req = *req;
    char hdr[256], code[128];

    if (req->type == CK_BT_AGENT_CONFIRM_PASSKEY) {
        snprintf(hdr, sizeof(hdr),
                 "Bluetooth device \"%s\" wants to pair.\nDoes this numeric code match on the device?",
                 req->device_label);
        snprintf(code, sizeof(code), "[  %06u  ]", (unsigned int)req->passkey);
        XtUnmanageChild(g_app.bt_dlg_pin_box);
        set_label_text(g_app.bt_dlg_accept_btn, "Confirm & Pair");
        set_label_text(g_app.bt_dlg_reject_btn, "Reject");
        XtManageChild(g_app.bt_dlg_reject_btn);
    } else if (req->type == CK_BT_AGENT_REQ_PINCODE || req->type == CK_BT_AGENT_REQ_PASSKEY) {
        snprintf(hdr, sizeof(hdr), "Enter %s for Bluetooth device \"%s\":",
                 req->type == CK_BT_AGENT_REQ_PINCODE ? "PIN code" : "6-digit passkey",
                 req->device_label);
        code[0] = '\0';
        XmTextFieldSetString(g_app.bt_dlg_pin_tf, "");
        XtManageChild(g_app.bt_dlg_pin_box);
        set_label_text(g_app.bt_dlg_accept_btn, "Pair");
        set_label_text(g_app.bt_dlg_reject_btn, "Cancel");
        XtManageChild(g_app.bt_dlg_reject_btn);
    } else if (req->type == CK_BT_AGENT_DISPLAY_PIN) {
        snprintf(hdr, sizeof(hdr), "Type this pairing code on \"%s\":", req->device_label);
        snprintf(code, sizeof(code), "[  %s  ]", req->pincode);
        XtUnmanageChild(g_app.bt_dlg_pin_box);
        set_label_text(g_app.bt_dlg_accept_btn, "OK");
        XtUnmanageChild(g_app.bt_dlg_reject_btn);
    } else {
        snprintf(hdr, sizeof(hdr), "Allow Bluetooth service access for \"%s\"%s%s?",
                 req->device_label,
                 req->service_uuid[0] ? "\nService UUID: " : "",
                 req->service_uuid);
        code[0] = '\0';
        XtUnmanageChild(g_app.bt_dlg_pin_box);
        set_label_text(g_app.bt_dlg_accept_btn, "Allow");
        set_label_text(g_app.bt_dlg_reject_btn, "Deny");
        XtManageChild(g_app.bt_dlg_reject_btn);
    }

    set_label_text(g_app.bt_dlg_hdr_lbl, hdr);
    set_label_text(g_app.bt_dlg_code_lbl, code);
    g_app.bt_dlg_open = true;
    popup_transient_dialog(g_app.bt_dlg_shell);
    publish_status_state();
}

static void on_bt_agent_cancel(void *userdata) {
    (void)userdata;
    close_bt_agent_dialog();
}

/* -------------------------------------------------------------------------
 * Theme & Cairo Rendering
 * ------------------------------------------------------------------------- */
static void pixel_to_rgb(Display *dpy, Colormap cmap, Pixel px, double *r, double *g, double *b) {
    XColor xc = {.pixel = px};
    if (dpy && XQueryColor(dpy, cmap, &xc)) {
        *r = (double)xc.red / 65535.0;
        *g = (double)xc.green / 65535.0;
        *b = (double)xc.blue / 65535.0;
    } else {
        *r = 0.68;
        *g = 0.68;
        *b = 0.70;
    }
}

static void refresh_theme_colors(Widget ref_w) {
    if (!ref_w || !g_app.dpy) return;
    XtVaGetValues(ref_w, XmNbackground, &g_app.bg_px, XmNforeground, &g_app.fg_px, NULL);
    XmGetColors(XtScreen(ref_w), g_app.cmap, g_app.bg_px,
                &g_app.fg_px, &g_app.ts_px, &g_app.bs_px, &g_app.sel_px);
    pixel_to_rgb(g_app.dpy, g_app.cmap, g_app.bg_px, &g_app.bg_r, &g_app.bg_g, &g_app.bg_b);
    pixel_to_rgb(g_app.dpy, g_app.cmap, g_app.fg_px, &g_app.fg_r, &g_app.fg_g, &g_app.fg_b);
    pixel_to_rgb(g_app.dpy, g_app.cmap, g_app.ts_px, &g_app.ts_r, &g_app.ts_g, &g_app.ts_b);
    pixel_to_rgb(g_app.dpy, g_app.cmap, g_app.bs_px, &g_app.bs_r, &g_app.bs_g, &g_app.bs_b);
}

static void draw_bevel_box(cairo_t *cr, double x, double y, double w, double h, bool recessed) {
    double r1 = recessed ? g_app.bs_r : g_app.ts_r;
    double g1 = recessed ? g_app.bs_g : g_app.ts_g;
    double b1 = recessed ? g_app.bs_b : g_app.ts_b;
    double r2 = recessed ? g_app.ts_r : g_app.bs_r;
    double g2 = recessed ? g_app.ts_g : g_app.bs_g;
    double b2 = recessed ? g_app.ts_b : g_app.bs_b;

    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgb(cr, r1, g1, b1);
    cairo_move_to(cr, x + 0.5, y + h - 0.5);
    cairo_line_to(cr, x + 0.5, y + 0.5);
    cairo_line_to(cr, x + w - 0.5, y + 0.5);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, r2, g2, b2);
    cairo_move_to(cr, x + w - 0.5, y + 0.5);
    cairo_line_to(cr, x + w - 0.5, y + h - 0.5);
    cairo_line_to(cr, x + 0.5, y + h - 0.5);
    cairo_stroke(cr);
}

static void draw_ac_plug_sprite(cairo_t *cr, double x, double y, double target_sz, bool large) {
    int sw = large ? CK_AC_PLUG_LARGE_W : CK_AC_PLUG_SMALL_W;
    int sh = large ? CK_AC_PLUG_LARGE_H : CK_AC_PLUG_SMALL_H;
    const uint32_t *src = large ? ck_ac_plug_40x40 : ck_ac_plug_18x18;
    cairo_surface_t *img = cairo_image_surface_create_for_data(
        (unsigned char *)src, CAIRO_FORMAT_ARGB32, sw, sh, sw * 4
    );
    cairo_save(cr);
    cairo_translate(cr, floor(x), floor(y));
    double sc = target_sz / (double)sw;
    if (fabs(sc - 1.0) > 0.02) {
        cairo_scale(cr, sc, sc);
    }
    cairo_set_source_surface(cr, img, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(img);
}

static void draw_aa_battery_cell(
    cairo_t *cr, double x, double y, double body_w, double body_h,
    int pct, bool ac_online
) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    double cap_w = fmax(2.0, floor(body_h * 0.24));
    double cap_h = fmax(4.0, floor(body_h * 0.46));

    cairo_set_source_rgb(cr, 0.72, 0.76, 0.80);
    cairo_set_line_width(cr, (body_h >= 24.0) ? 2.0 : 1.0);
    cairo_rectangle(cr, x + 0.5, y + 0.5, body_w - 1.0, body_h - 1.0);
    cairo_stroke(cr);

    cairo_set_source_rgb(cr, 0.78, 0.82, 0.86);
    cairo_rectangle(cr, x + body_w + 0.5, y + floor((body_h - cap_h) * 0.5), cap_w, cap_h);
    cairo_fill(cr);

    int cells = 4;
    double pad = (body_h >= 24.0) ? 4.0 : 2.0;
    double gap = (body_h >= 24.0) ? 3.0 : 1.5;
    double inner_w = body_w - pad * 2.0;
    double inner_h = body_h - pad * 2.0;
    double cw = (inner_w - (cells - 1) * gap) / (double)cells;
    for (int i = 0; i < cells; ++i) {
        int thresh = i * 25 + 6;
        if (pct >= thresh) {
            if (pct <= 15 && !ac_online) cairo_set_source_rgb(cr, 0.92, 0.26, 0.26);
            else if (pct <= 28 && !ac_online) cairo_set_source_rgb(cr, 0.95, 0.72, 0.20);
            else cairo_set_source_rgb(cr, 0.24, 0.84, 0.48);
        } else {
            cairo_set_source_rgb(cr, 0.22, 0.26, 0.30);
        }
        cairo_rectangle(cr, x + pad + i * (cw + gap), y + pad, fmax(1.5, cw), fmax(2.0, inner_h));
        cairo_fill(cr);
    }
}

static void render_instrument_cluster(cairo_t *cr, int w, int h, bool with_outer_bevel) {
    const CkStatusModel *m = &g_app.model;
    cairo_set_source_rgb(cr, g_app.bg_r, g_app.bg_g, g_app.bg_b);
    cairo_paint(cr);
    if (with_outer_bevel) {
        draw_bevel_box(cr, 0, 0, w, h, false);
    }

    double pad = with_outer_bevel ? ((w >= 72) ? 5.0 : 3.0) : 2.0;
    double gap_mid = 3.0;
    double top_h = floor((h - pad * 2.0 - gap_mid) * 0.49);
    double bot_y = pad + top_h + gap_mid;
    double bot_h = h - bot_y - pad;
    double half_w = floor((w - pad * 2.0 - gap_mid) * 0.5);
    double q2_x = pad + half_w + gap_mid;
    double q2_w = w - pad - q2_x;

    cairo_set_source_rgb(cr, 0.13, 0.16, 0.19);
    cairo_rectangle(cr, pad, pad, half_w, top_h);
    cairo_rectangle(cr, q2_x, pad, q2_w, top_h);
    cairo_rectangle(cr, pad, bot_y, w - pad * 2.0, bot_h);
    cairo_fill(cr);

    draw_bevel_box(cr, pad, pad, half_w, top_h, true);
    draw_bevel_box(cr, q2_x, pad, q2_w, top_h, true);
    draw_bevel_box(cr, pad, bot_y, w - pad * 2.0, bot_h, true);

    int active_bars = 0;
    if (m->net.connected) {
        if (m->net.wifi_present && m->net.signal_pct > 0) {
            active_bars = (m->net.signal_pct + 24) / 25;
            if (active_bars > 4) active_bars = 4;
        } else {
            active_bars = 4;
        }
    }
    double bw = fmax(3.0, floor((half_w - 8.0) / 5.2));
    double gap = fmax(1.5, floor(bw * 0.42));
    double bx0 = pad + floor((half_w - (4.0 * bw + 3.0 * gap)) * 0.5);
    for (int b = 0; b < 4; ++b) {
        double bh = floor((top_h - 5.0) * (0.30 + 0.23 * b));
        double by = pad + top_h - 2.5 - bh;
        if (b < active_bars) cairo_set_source_rgb(cr, 0.22, 0.84, 0.58);
        else cairo_set_source_rgb(cr, 0.28, 0.33, 0.37);
        cairo_rectangle(cr, bx0 + b * (bw + gap), by, bw, bh);
        cairo_fill(cr);
    }

    double bt_cx = q2_x + q2_w * 0.31;
    double bt_cy = pad + top_h * 0.50;
    double bt_r = fmin(q2_w * 0.24, top_h * 0.35);
    if (m->bt.adapter_present && m->bt.powered) cairo_set_source_rgb(cr, 0.35, 0.68, 0.98);
    else cairo_set_source_rgb(cr, 0.35, 0.38, 0.42);
    cairo_set_line_width(cr, (w >= 64) ? 1.5 : 1.2);
    cairo_move_to(cr, bt_cx, bt_cy - bt_r);
    cairo_line_to(cr, bt_cx, bt_cy + bt_r);
    cairo_line_to(cr, bt_cx + bt_r * 0.75, bt_cy + bt_r * 0.45);
    cairo_line_to(cr, bt_cx - bt_r * 0.65, bt_cy - bt_r * 0.45);
    cairo_move_to(cr, bt_cx - bt_r * 0.65, bt_cy + bt_r * 0.45);
    cairo_line_to(cr, bt_cx + bt_r * 0.75, bt_cy - bt_r * 0.45);
    cairo_line_to(cr, bt_cx, bt_cy - bt_r);
    cairo_stroke(cr);

    double lamp_cx = q2_x + q2_w * 0.72;
    double lamp_cy = bt_cy;
    double lamp_r = fmin(q2_w * 0.21, top_h * 0.30);
    if (m->unread_count > 0) cairo_set_source_rgb(cr, 0.98, 0.66, 0.16);
    else if (m->sni_count > 0) cairo_set_source_rgb(cr, 0.32, 0.78, 0.82);
    else cairo_set_source_rgb(cr, 0.28, 0.32, 0.35);
    cairo_arc(cr, lamp_cx, lamp_cy, lamp_r, 0, 2.0 * M_PI);
    cairo_fill(cr);

    double gx = pad + 3.0;
    double gy = bot_y + 2.0;
    double gw = (w - pad * 2.0) - 6.0;
    double gh = bot_h - 4.0;

    if (m->battery.present) {
        int pct = (m->battery.capacity_pct >= 0) ? m->battery.capacity_pct : 0;
        double bat_h = fmax(9.0, fmin(13.0, floor(gh * 0.64)));
        double bat_w = floor(bat_h * 2.25);
        double bat_y = gy + floor((gh - bat_h) * 0.5);
        draw_aa_battery_cell(cr, gx, bat_y, bat_w, bat_h, pct, m->battery.ac_online);

        char txt[16];
        snprintf(txt, sizeof(txt), "%d%%", pct);
        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, (w < 60) ? 8.5 : 9.0);
        cairo_text_extents_t ext;
        cairo_text_extents(cr, txt, &ext);
        double text_x = gx + gw - ext.width - 1.0;

        double cur_x = gx + bat_w + fmax(3.0, floor(bat_h * 0.24)) + 2.0;
        double p_sz = fmin(13.0, gh - 2.0);
        if (m->battery.ac_online && (cur_x + p_sz + 2.0 <= text_x)) {
            draw_ac_plug_sprite(cr, cur_x, gy + floor((gh - p_sz) * 0.5), p_sz, false);
        }

        cairo_set_source_rgb(cr, 0.92, 0.95, 0.94);
        cairo_move_to(cr, text_x, gy + (gh + ext.height) * 0.5 - 0.5);
        cairo_show_text(cr, txt);
    } else {
        double p_sz = fmin(18.0, gh);
        draw_ac_plug_sprite(cr, gx + 1.0, gy + floor((gh - p_sz) * 0.5), p_sz, false);

        char txt[24];
        snprintf(txt, sizeof(txt), "%d%%", m->load.cpu_usage_pct);
        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_text_extents_t ext;
        cairo_set_source_rgb(cr, 0.68, 0.76, 0.82);
        cairo_set_font_size(cr, 7.5);
        cairo_move_to(cr, gx + p_sz + 4.0, gy + gh * 0.44);
        cairo_show_text(cr, "CPU");

        cairo_set_font_size(cr, (w < 60) ? 8.5 : 9.5);
        cairo_text_extents(cr, txt, &ext);
        cairo_set_source_rgb(cr, 0.34, 0.90, 0.62);
        cairo_move_to(cr, gx + gw - ext.width - 1.0, gy + gh * 0.84);
        cairo_show_text(cr, txt);
    }
}

static void query_icon_target_size(int *out_w, int *out_h) {
    *out_w = 48;
    *out_h = 48;
    if (!g_app.dpy) return;
    XIconSize *list = NULL;
    int count = 0;
    if (XGetIconSizes(g_app.dpy, DefaultRootWindow(g_app.dpy), &list, &count) && list && count > 0) {
        if (list[0].max_width >= 64 && list[0].max_height >= 64) {
            *out_w = 96;
            *out_h = 96;
        }
        XFree(list);
    }
}

static void update_wm_icon_pixmap(void) {
    if (!g_app.dpy || !g_app.toplevel || !XtIsRealized(g_app.toplevel) || g_app.gauge_mode) return;
    int iw = 48, ih = 48;
    query_icon_target_size(&iw, &ih);
    if (!g_app.icon_pixmap || g_app.icon_w != iw || g_app.icon_h != ih) {
        if (g_app.icon_pixmap) XFreePixmap(g_app.dpy, g_app.icon_pixmap);
        g_app.icon_pixmap = XCreatePixmap(g_app.dpy, XtWindow(g_app.toplevel),
                                          (unsigned int)iw, (unsigned int)ih, (unsigned int)g_app.depth);
        g_app.icon_w = iw;
        g_app.icon_h = ih;
    }
    cairo_surface_t *surf = cairo_xlib_surface_create(g_app.dpy, g_app.icon_pixmap, g_app.visual, iw, ih);
    cairo_t *cr = cairo_create(surf);
    render_instrument_cluster(cr, iw, ih, true);
    cairo_destroy(cr);
    cairo_surface_flush(surf);
    cairo_surface_destroy(surf);

    Window win = XtWindow(g_app.toplevel);
    XWMHints *hints = XGetWMHints(g_app.dpy, win);
    if (!hints) hints = XAllocWMHints();
    if (hints) {
        hints->flags |= IconPixmapHint;
        hints->icon_pixmap = g_app.icon_pixmap;
        XSetWMHints(g_app.dpy, win, hints);
        XFree(hints);
    }
    XFlush(g_app.dpy);
}

static void get_gauge_fp_path(char *out, size_t sz) {
    const char *home = getenv("HOME");
    snprintf(out, sz, "%s/.dt/types/ckstatus_gauge.fp", (home && home[0]) ? home : "/var/tmp");
}

static bool is_gauge_pinned_in_fp(void) {
    char p[1024];
    get_gauge_fp_path(p, sizeof(p));
    struct stat st;
    return stat(p, &st) == 0 && st.st_size > 0;
}

static void request_front_panel_reload(void) {
    if (!g_app.dpy) return;
    Window root = DefaultRootWindow(g_app.dpy);
    Atom info_a = XInternAtom(g_app.dpy, "_MOTIF_WM_INFO", False);
    Atom act = None;
    int fmt = 0;
    unsigned long n = 0, rem = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(g_app.dpy, root, info_a, 0, 2, False, AnyPropertyType,
                           &act, &fmt, &n, &rem, &data) == Success && data && n >= 2) {
        Window wm_w = (Window)((unsigned long *)data)[1];
        XFree(data);
        Atom req_a = XInternAtom(g_app.dpy, "_DT_WM_REQUEST", False);
        const char cmd[] = "f.restart -noconfirm";
        XChangeProperty(g_app.dpy, wm_w, req_a, XA_STRING, 8, PropModeAppend,
                        (const unsigned char *)cmd, (int)sizeof(cmd));
        XFlush(g_app.dpy);
    }
}

static void set_gauge_pinned_in_fp(bool pin) {
    const char *home = getenv("HOME");
    if (!home || !home[0]) return;
    char d1[1024], d2[1024], fp_path[1088];
    snprintf(d1, sizeof(d1), "%s/.dt/types", home);
    snprintf(d2, sizeof(d2), "%s/.dt/types/fp_dynamic", home);
    mkdir(d1, 0755);
    mkdir(d2, 0755);
    get_gauge_fp_path(fp_path, sizeof(fp_path));

    if (pin) {
        FILE *f = fopen(fp_path, "w");
        if (f) {
            fprintf(
                f,
                "CONTROL Blank2\n"
                "{\n"
                "  TYPE            client\n"
                "  CONTAINER_NAME  Top\n"
                "  CONTAINER_TYPE  BOX\n"
                "  POSITION_HINTS  8\n"
                "  CLIENT_NAME     ck-status-gauge\n"
                "  CLIENT_GEOMETRY 74x54\n"
                "  LABEL           System Status\n"
                "}\n"
            );
            fclose(f);
        }
        request_front_panel_reload();
        if (fork() == 0) {
            usleep(900000);
            execlp("ck-status", "ck-status", "--gauge", (char *)NULL);
            _exit(127);
        }
    } else {
        unlink(fp_path);
        int rc = system("pkill -TERM -f 'ck-status --gauge' >/dev/null 2>&1");
        (void)rc;
        request_front_panel_reload();
    }
}

/* -------------------------------------------------------------------------
 * Toast Notification Banner
 * ------------------------------------------------------------------------- */
static void dismiss_toast_timeout_cb(XtPointer client_data, XtIntervalId *id) {
    (void)client_data;
    (void)id;
    g_app.toast_timer = 0;
    g_app.toast_notif_id = 0;
    if (g_app.toast_shell && XtIsRealized(g_app.toast_shell)) {
        XtPopdown(g_app.toast_shell);
    }
    publish_status_state();
}

static void toast_action_btn_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    int idx = (int)(intptr_t)client_data;
    if (idx < 0 || idx >= CK_STATUS_MAX_NOTIF_ACTIONS) return;
    uint32_t nid = g_app.toast_notif_id;
    char key[64];
    snprintf(key, sizeof(key), "%s", g_app.toast_action_keys[idx]);
    if (g_app.toast_timer) {
        XtRemoveTimeOut(g_app.toast_timer);
        g_app.toast_timer = 0;
    }
    g_app.toast_notif_id = 0;
    if (g_app.toast_shell) XtPopdown(g_app.toast_shell);
    if (nid > 0 && key[0]) {
        ck_status_dbus_invoke_action(&g_app.model, nid, key);
    }
    refresh_all_ui();
}

static void toast_click_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)w; (void)client_data; (void)cont;
    if (!ev || ev->type != ButtonPress) return;
    if (g_app.toast_timer) {
        XtRemoveTimeOut(g_app.toast_timer);
        g_app.toast_timer = 0;
    }
    uint32_t nid = g_app.toast_notif_id;
    char def_key[64];
    snprintf(def_key, sizeof(def_key), "%s", g_app.toast_default_key);
    g_app.toast_notif_id = 0;
    if (g_app.toast_shell) XtPopdown(g_app.toast_shell);
    if (ev->xbutton.button == Button1) {
        if (nid > 0 && def_key[0]) {
            ck_status_dbus_invoke_action(&g_app.model, nid, def_key);
            refresh_all_ui();
            return;
        }
        if (g_app.toplevel && !g_app.gauge_mode) {
            XtMapWidget(g_app.toplevel);
            XRaiseWindow(g_app.dpy, XtWindow(g_app.toplevel));
            switch_to_tab(CK_TAB_NOTIFICATIONS);
        }
    }
    publish_status_state();
}

static void ensure_toast_banner(void) {
    if (g_app.toast_shell || !g_app.toplevel) return;
    g_app.toast_shell = XtVaAppCreateShell(
        "ckNotifyBanner", "CkStatus",
        topLevelShellWidgetClass, g_app.dpy,
        XmNoverrideRedirect, True,
        XmNsaveUnder, True,
        XmNallowShellResize, True,
        NULL
    );
    double sc = ck_dpi_get_widget_scale(g_app.toplevel);
    Widget outer = XtVaCreateManagedWidget(
        "toastFrame", xmFrameWidgetClass, g_app.toast_shell,
        XmNshadowType, XmSHADOW_OUT,
        XmNshadowThickness, ck_dpi_scale_dim(3, sc),
        XmNwidth, ck_dpi_scale_dim(356, sc),
        NULL
    );
    Widget rc = XtVaCreateManagedWidget(
        "toastRC", xmRowColumnWidgetClass, outer,
        XmNorientation, XmVERTICAL,
        XmNmarginWidth, ck_dpi_scale_dim(10, sc),
        XmNmarginHeight, ck_dpi_scale_dim(8, sc),
        XmNspacing, ck_dpi_scale_dim(4, sc),
        NULL
    );
    g_app.toast_app_lbl = XtVaCreateManagedWidget("toastApp", xmLabelWidgetClass, rc,
                                                  XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    XtVaCreateManagedWidget("toastSep", xmSeparatorGadgetClass, rc, NULL);
    g_app.toast_sum_lbl = XtVaCreateManagedWidget("toastSummary", xmLabelWidgetClass, rc,
                                                  XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.toast_body_lbl = XtVaCreateManagedWidget("toastBody", xmLabelWidgetClass, rc,
                                                   XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    g_app.toast_actions_rc = XtVaCreateWidget(
        "toastActionsRC", xmRowColumnWidgetClass, rc,
        XmNorientation, XmHORIZONTAL,
        XmNpacking, XmPACK_TIGHT,
        XmNspacing, 6,
        XmNmarginHeight, 2,
        NULL
    );
    for (int i = 0; i < CK_STATUS_MAX_NOTIF_ACTIONS; ++i) {
        char bname[32];
        snprintf(bname, sizeof(bname), "toastActBtn%d", i);
        g_app.toast_action_btns[i] = XtVaCreateWidget(
            bname, xmPushButtonWidgetClass, g_app.toast_actions_rc,
            XmNmarginWidth, 8,
            XmNmarginHeight, 3,
            NULL
        );
        XtAddCallback(g_app.toast_action_btns[i], XmNactivateCallback,
                      toast_action_btn_cb, (XtPointer)(intptr_t)i);
    }
    XtAddEventHandler(outer, ButtonPressMask, False, toast_click_eh, NULL);
    XtAddEventHandler(rc, ButtonPressMask, False, toast_click_eh, NULL);
    XtAddEventHandler(g_app.toast_sum_lbl, ButtonPressMask, False, toast_click_eh, NULL);
    XtAddEventHandler(g_app.toast_body_lbl, ButtonPressMask, False, toast_click_eh, NULL);
}

static void wrap_toast_body(const char *src, char *dst, size_t dst_sz, int max_col) {
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (!src || !src[0]) return;

    size_t di = 0;
    int col = 0;
    const char *p = src;
    while (*p && di + 1 < dst_sz) {
        if (*p == '\n') {
            dst[di++] = *p++;
            col = 0;
            continue;
        }
        const char *w_end = p;
        while (*w_end && *w_end != ' ' && *w_end != '\t' && *w_end != '\n') w_end++;
        int w_len = (int)(w_end - p);
        if (col > 0 && col + w_len > max_col) {
            dst[di++] = '\n';
            col = 0;
            while (*p == ' ' || *p == '\t') p++;
            continue;
        }
        while (p < w_end && di + 1 < dst_sz) {
            dst[di++] = *p++;
            col++;
        }
        while ((*p == ' ' || *p == '\t') && di + 1 < dst_sz) {
            if (col >= max_col) {
                dst[di++] = '\n';
                col = 0;
                while (*p == ' ' || *p == '\t') p++;
                break;
            }
            dst[di++] = *p++;
            col++;
        }
    }
    dst[di] = '\0';
}

static void on_dbus_toast(const CkNotification *notif, void *userdata) {
    (void)userdata;
    if (!notif || g_app.gauge_mode) return;
    ensure_toast_banner();
    if (!g_app.toast_shell) return;

    g_app.toast_notif_id = notif->id;
    g_app.toast_default_key[0] = '\0';
    int visible_btns = 0;
    for (int i = 0; i < CK_STATUS_MAX_NOTIF_ACTIONS; ++i) {
        g_app.toast_action_keys[i][0] = '\0';
        if (g_app.toast_action_btns[i]) XtUnmanageChild(g_app.toast_action_btns[i]);
    }
    for (int i = 0; i < notif->action_count && i < CK_STATUS_MAX_NOTIF_ACTIONS; ++i) {
        const char *akey = notif->action_keys[i];
        const char *albl = notif->action_labels[i];
        if (!akey || !akey[0]) continue;
        if (strcmp(akey, "default") == 0) {
            snprintf(g_app.toast_default_key, sizeof(g_app.toast_default_key), "%s", akey);
            if (!albl || !albl[0] || strcmp(albl, "default") == 0) continue;
        }
        snprintf(g_app.toast_action_keys[visible_btns], sizeof(g_app.toast_action_keys[0]), "%s", akey);
        set_label_text(g_app.toast_action_btns[visible_btns], (albl && albl[0]) ? albl : akey);
        XtManageChild(g_app.toast_action_btns[visible_btns]);
        visible_btns++;
    }
    if (g_app.toast_actions_rc) {
        if (visible_btns > 0) XtManageChild(g_app.toast_actions_rc);
        else XtUnmanageChild(g_app.toast_actions_rc);
    }

    char hdr[128], wrapped_body[512];
    const char *urg = (notif->urgency == 2) ? " [CRITICAL]" : "";
    snprintf(hdr, sizeof(hdr), "%s  |  %s%s", notif->app_name, notif->time_str, urg);
    wrap_toast_body(notif->body, wrapped_body, sizeof(wrapped_body), 48);
    set_label_text(g_app.toast_app_lbl, hdr);
    set_label_text(g_app.toast_sum_lbl, notif->summary);
    set_label_text(g_app.toast_body_lbl, wrapped_body);

    int sw = DisplayWidth(g_app.dpy, g_app.screen_num);
    int sh = DisplayHeight(g_app.dpy, g_app.screen_num);
    XtPopup(g_app.toast_shell, XtGrabNone);
    Dimension tw = 0, th = 0;
    XtVaGetValues(g_app.toast_shell, XmNwidth, &tw, XmNheight, &th, NULL);
    int bw = (tw > 40) ? (int)tw : 364;
    int bh = (th > 24) ? (int)th : (visible_btns > 0 ? 132 : 96);
    int tx = sw - bw - 16;
    int ty = sh - bh - 96;
    if (tx < 8) tx = 8;
    if (ty < 8) ty = 8;
    XtMoveWidget(g_app.toast_shell, (Position)tx, (Position)ty);
    if (XtIsRealized(g_app.toast_shell)) {
        XRaiseWindow(g_app.dpy, XtWindow(g_app.toast_shell));
    }

    if (g_app.toast_timer) XtRemoveTimeOut(g_app.toast_timer);
    unsigned long ms = (notif->expire_ms > 0) ? (unsigned long)notif->expire_ms
                                               : (visible_btns > 0 ? 8000UL : 4500UL);
    if (ms > 15000UL) ms = 15000UL;
    g_app.toast_timer = XtAppAddTimeOut(g_app.app_ctx, ms, dismiss_toast_timeout_cb, NULL);
}

/* -------------------------------------------------------------------------
 * Inline MPRIS2 Media Transport Popup
 * ------------------------------------------------------------------------- */
static void mpris_popup_action_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)call_data;
    const char *method = (const char *)client_data;
    if (!method) return;
    ck_status_mpris_action(&g_app.model.mpris, method);
    usleep(50000);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void hide_media_popup(void) {
    g_app.media_popup_open = false;
    if (g_app.media_popup_shell && XtIsRealized(g_app.media_popup_shell)) {
        XtPopdown(g_app.media_popup_shell);
    }
    publish_status_state();
}

static void close_media_popup_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)client_data;
    (void)call_data;
    hide_media_popup();
}

static void ensure_media_popup(void) {
    if (g_app.media_popup_shell || !g_app.toplevel) return;
    g_app.media_popup_shell = XtVaAppCreateShell(
        "ckMediaTransportPopup", "CkStatus",
        topLevelShellWidgetClass, g_app.dpy,
        XmNoverrideRedirect, True,
        XmNsaveUnder, True,
        XmNallowShellResize, True,
        NULL
    );
    double sc = ck_dpi_get_widget_scale(g_app.toplevel);
    Widget outer = XtVaCreateManagedWidget(
        "mediaPopupFrame", xmFrameWidgetClass, g_app.media_popup_shell,
        XmNshadowType, XmSHADOW_OUT,
        XmNshadowThickness, ck_dpi_scale_dim(3, sc),
        XmNwidth, ck_dpi_scale_dim(356, sc),
        NULL
    );
    Widget rc = XtVaCreateManagedWidget(
        "mediaPopupRC", xmRowColumnWidgetClass, outer,
        XmNorientation, XmVERTICAL,
        XmNmarginWidth, ck_dpi_scale_dim(10, sc),
        XmNmarginHeight, ck_dpi_scale_dim(8, sc),
        XmNspacing, ck_dpi_scale_dim(5, sc),
        NULL
    );
    g_app.media_popup_hdr_lbl = XtVaCreateManagedWidget(
        "mediaPopupHdr", xmLabelWidgetClass, rc,
        XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );
    XtVaCreateManagedWidget("mediaPopupSep1", xmSeparatorGadgetClass, rc, NULL);
    g_app.media_popup_title_lbl = XtVaCreateManagedWidget(
        "mediaPopupTitle", xmLabelWidgetClass, rc,
        XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );
    g_app.media_popup_artist_lbl = XtVaCreateManagedWidget(
        "mediaPopupArtist", xmLabelWidgetClass, rc,
        XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );
    XtVaCreateManagedWidget("mediaPopupSep2", xmSeparatorGadgetClass, rc, NULL);

    Widget btn_rc = XtVaCreateManagedWidget(
        "mediaPopupBtns", xmRowColumnWidgetClass, rc,
        XmNorientation, XmHORIZONTAL,
        XmNpacking, XmPACK_TIGHT,
        XmNspacing, 6,
        NULL
    );
    XmString xs_prev = XmStringCreateLocalized("|<< Prev");
    g_app.media_popup_prev_btn = XtVaCreateManagedWidget(
        "mpPrev", xmPushButtonWidgetClass, btn_rc, XmNlabelString, xs_prev, NULL);
    XmStringFree(xs_prev);
    XtAddCallback(g_app.media_popup_prev_btn, XmNactivateCallback, mpris_popup_action_cb, (XtPointer)"Previous");

    XmString xs_play = XmStringCreateLocalized("Play / Pause");
    g_app.media_popup_play_btn = XtVaCreateManagedWidget(
        "mpPlay", xmPushButtonWidgetClass, btn_rc, XmNlabelString, xs_play, NULL);
    XmStringFree(xs_play);
    XtAddCallback(g_app.media_popup_play_btn, XmNactivateCallback, mpris_popup_action_cb, (XtPointer)"PlayPause");

    XmString xs_stop = XmStringCreateLocalized("Stop");
    g_app.media_popup_stop_btn = XtVaCreateManagedWidget(
        "mpStop", xmPushButtonWidgetClass, btn_rc, XmNlabelString, xs_stop, NULL);
    XmStringFree(xs_stop);
    XtAddCallback(g_app.media_popup_stop_btn, XmNactivateCallback, mpris_popup_action_cb, (XtPointer)"Stop");

    XmString xs_next = XmStringCreateLocalized("Next >>|");
    g_app.media_popup_next_btn = XtVaCreateManagedWidget(
        "mpNext", xmPushButtonWidgetClass, btn_rc, XmNlabelString, xs_next, NULL);
    XmStringFree(xs_next);
    XtAddCallback(g_app.media_popup_next_btn, XmNactivateCallback, mpris_popup_action_cb, (XtPointer)"Next");

    XmString xs_cls = XmStringCreateLocalized("Close");
    Widget cls_btn = XtVaCreateManagedWidget(
        "mpClose", xmPushButtonWidgetClass, btn_rc, XmNlabelString, xs_cls, NULL);
    XmStringFree(xs_cls);
    XtAddCallback(cls_btn, XmNactivateCallback, close_media_popup_cb, NULL);
}

static void refresh_media_popup_ui(void) {
    if (!g_app.media_popup_shell) return;
    const CkMprisState *mp = &g_app.model.mpris;
    char hdr[192], ttl[256], art[256];
    if (mp->available) {
        snprintf(hdr, sizeof(hdr), "MPRIS2 Media Transport  |  %s (%s)",
                 mp->identity[0] ? mp->identity : "Session Player",
                 mp->playback_status[0] ? mp->playback_status : "Ready");
        snprintf(ttl, sizeof(ttl), "Track:   %s", mp->title[0] ? mp->title : "(Untitled)");
        snprintf(art, sizeof(art), "Artist:  %s", mp->artist[0] ? mp->artist : "(Unknown Artist)");
    } else {
        snprintf(hdr, sizeof(hdr), "MPRIS2 Media Transport  |  Idle");
        snprintf(ttl, sizeof(ttl), "Track:   (No active MPRIS2 session player)");
        snprintf(art, sizeof(art), "Artist:  Launch ck-audio, ck-video, or browser media");
    }
    set_label_text(g_app.media_popup_hdr_lbl, hdr);
    set_label_text(g_app.media_popup_title_lbl, ttl);
    set_label_text(g_app.media_popup_artist_lbl, art);

    Boolean sens = mp->available ? True : False;
    if (g_app.media_popup_prev_btn) XtSetSensitive(g_app.media_popup_prev_btn, sens);
    if (g_app.media_popup_play_btn) {
        XtSetSensitive(g_app.media_popup_play_btn, sens);
        set_label_text(g_app.media_popup_play_btn,
                       (mp->available && strcasecmp(mp->playback_status, "Playing") == 0)
                           ? "Pause"
                           : "Play / Pause");
    }
    if (g_app.media_popup_stop_btn) XtSetSensitive(g_app.media_popup_stop_btn, sens);
    if (g_app.media_popup_next_btn) XtSetSensitive(g_app.media_popup_next_btn, sens);
}

static void show_media_popup(void) {
    ensure_media_popup();
    if (!g_app.media_popup_shell) return;
    ck_status_hw_poll(&g_app.model);
    refresh_media_popup_ui();

    int sw = DisplayWidth(g_app.dpy, g_app.screen_num);
    int sh = DisplayHeight(g_app.dpy, g_app.screen_num);
    XtPopup(g_app.media_popup_shell, XtGrabNone);
    Dimension pw = 0, ph = 0;
    XtVaGetValues(g_app.media_popup_shell, XmNwidth, &pw, XmNheight, &ph, NULL);
    int bw = (pw > 40) ? (int)pw : 364;
    int bh = (ph > 24) ? (int)ph : 148;
    int px = (sw - bw) / 2;
    int py = sh - bh - 96;
    if (g_app.toplevel && XtIsRealized(g_app.toplevel) && g_app.gauge_mode) {
        Window child_ret = None;
        int rx = 0, ry = 0;
        if (XTranslateCoordinates(g_app.dpy, XtWindow(g_app.toplevel),
                                  DefaultRootWindow(g_app.dpy), 0, 0, &rx, &ry, &child_ret)) {
            px = rx - bw / 2 + 36;
            py = ry - bh - 12;
        }
    }
    if (px + bw > sw - 8) px = sw - bw - 8;
    if (px < 8) px = 8;
    if (py < 8) py = 8;
    XtMoveWidget(g_app.media_popup_shell, (Position)px, (Position)py);
    if (XtIsRealized(g_app.media_popup_shell)) {
        XRaiseWindow(g_app.dpy, XtWindow(g_app.media_popup_shell));
    }
    g_app.media_popup_open = true;
    publish_status_state();
}

static void toggle_media_popup_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w;
    (void)client_data;
    (void)call_data;
    if (g_app.media_popup_open) hide_media_popup();
    else show_media_popup();
}

static void on_dbus_state_changed(void *userdata) {
    (void)userdata;
    refresh_all_ui();
}

static void on_dbus_raise_tab(const char *tab_name, void *userdata) {
    (void)userdata;
    if (g_app.gauge_mode || !g_app.toplevel) return;
    g_app.daemon_hidden = false;
    XtMapWidget(g_app.toplevel);
    if (XtIsRealized(g_app.toplevel)) {
        Window win = XtWindow(g_app.toplevel);
        Window root = DefaultRootWindow(g_app.dpy);
        XMapRaised(g_app.dpy, win);
        Atom net_active = XInternAtom(g_app.dpy, "_NET_ACTIVE_WINDOW", False);
        XEvent aev;
        memset(&aev, 0, sizeof(aev));
        aev.xclient.type = ClientMessage;
        aev.xclient.window = win;
        aev.xclient.message_type = net_active;
        aev.xclient.format = 32;
        aev.xclient.data.l[0] = 2;
        aev.xclient.data.l[1] = CurrentTime;
        XSendEvent(g_app.dpy, root, False,
                   SubstructureRedirectMask | SubstructureNotifyMask, &aev);
        XFlush(g_app.dpy);
    }
    if (!tab_name) return;
    if (strcasecmp(tab_name, "notifications") == 0 || strcasecmp(tab_name, "tray") == 0 ||
        strcasecmp(tab_name, "notify") == 0) {
        ck_status_model_mark_all_read(&g_app.model);
        switch_to_tab(CK_TAB_NOTIFICATIONS);
    } else if (strcasecmp(tab_name, "power") == 0 || strcasecmp(tab_name, "battery") == 0) {
        switch_to_tab(CK_TAB_POWER);
    } else if (strcasecmp(tab_name, "network") == 0 || strcasecmp(tab_name, "wifi") == 0) {
        switch_to_tab(CK_TAB_NETWORK);
    } else if (strcasecmp(tab_name, "bluetooth") == 0 || strcasecmp(tab_name, "bt") == 0) {
        switch_to_tab(CK_TAB_BLUETOOTH);
    } else {
        switch_to_tab(CK_TAB_OVERVIEW);
    }
    refresh_all_ui();
}

/* -------------------------------------------------------------------------
 * Console Header Instrument Strip & Power Fuel-Gauge Canvas Drawing
 * ------------------------------------------------------------------------- */
static void draw_header_strip_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)client_data; (void)call_data;
    if (!XtIsRealized(w)) return;
    Dimension ww = 0, wh = 0;
    XtVaGetValues(w, XmNwidth, &ww, XmNheight, &wh, NULL);
    if (ww < 20 || wh < 20) return;

    refresh_theme_colors(w);
    cairo_surface_t *surf = cairo_xlib_surface_create(g_app.dpy, XtWindow(w), g_app.visual, ww, wh);
    cairo_t *cr = cairo_create(surf);

    cairo_set_source_rgb(cr, g_app.bg_r, g_app.bg_g, g_app.bg_b);
    cairo_paint(cr);

    const CkStatusModel *m = &g_app.model;
    const char *titles[4] = {
        m->battery.present ? "POWER / BATTERY" : "AC POWER / LOAD",
        "NETWORK / WI-FI",
        "BLUETOOTH",
        "NOTIFICATIONS & TRAY"
    };
    char vals[4][96];

    if (m->battery.present) {
        snprintf(vals[0], sizeof(vals[0]), "%d%%  (%s)", m->battery.capacity_pct, m->battery.status_text);
    } else {
        snprintf(vals[0], sizeof(vals[0]), "AC  |  CPU %d%%", m->load.cpu_usage_pct);
    }
    if (m->net.connected) {
        if (m->net.ssid[0]) {
            snprintf(vals[1], sizeof(vals[1]), "%s (%d%%)", m->net.ssid, m->net.signal_pct);
        } else {
            snprintf(vals[1], sizeof(vals[1]), "%s  %s",
                     m->net.primary_iface[0] ? m->net.primary_iface : "Wired",
                     m->net.ipv4[0] ? m->net.ipv4 : "Connected");
        }
    } else {
        snprintf(vals[1], sizeof(vals[1]), "Offline");
    }
    if (m->bt.adapter_present) {
        snprintf(vals[2], sizeof(vals[2]), "%s (%d dev)",
                 m->bt.powered ? (m->bt.discovering ? "Scanning" : "Powered On") : "Off",
                 m->bt.device_count);
    } else {
        snprintf(vals[2], sizeof(vals[2]), "No Adapter");
    }
    snprintf(vals[3], sizeof(vals[3]), "%d unread  |  %d tray", m->unread_count, m->sni_count);

    double sc = ck_dpi_get_widget_scale(w);
    double gap = floor(8.0 * sc);
    double pad_v = floor(6.0 * sc);
    double card_w = ((double)ww - gap * 5.0) / 4.0;
    double card_h = fmax(24.0 * sc, (double)wh - pad_v * 2.0);
    double clip_pad = fmax(2.0, floor(2.0 * sc));

    for (int i = 0; i < 4; ++i) {
        double cx = gap + i * (card_w + gap);
        double cy = pad_v;
        cairo_set_source_rgb(cr, 0.14, 0.17, 0.20);
        cairo_rectangle(cr, cx, cy, card_w, card_h);
        cairo_fill(cr);
        draw_bevel_box(cr, cx, cy, card_w, card_h, true);

        cairo_save(cr);
        cairo_rectangle(cr, cx + clip_pad, cy + clip_pad,
                        fmax(1.0, card_w - clip_pad * 2.0),
                        fmax(1.0, card_h - clip_pad * 2.0));
        cairo_clip(cr);

        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 10.0 * sc);
        cairo_set_source_rgb(cr, 0.72, 0.79, 0.84);
        cairo_move_to(cr, cx + 8.0 * sc, cy + 16.0 * sc);
        cairo_show_text(cr, titles[i]);

        cairo_set_font_size(cr, 11.5 * sc);
        if ((i == 3 && m->unread_count > 0)) cairo_set_source_rgb(cr, 0.98, 0.72, 0.22);
        else cairo_set_source_rgb(cr, 0.34, 0.90, 0.62);
        cairo_move_to(cr, cx + 8.0 * sc, cy + 36.0 * sc);
        cairo_show_text(cr, vals[i]);
        cairo_restore(cr);
    }

    cairo_destroy(cr);
    cairo_surface_destroy(surf);
}

static void header_strip_click_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)client_data; (void)cont;
    if (!ev || ev->type != ButtonPress || ev->xbutton.button != Button1) return;
    Dimension ww = 1;
    XtVaGetValues(w, XmNwidth, &ww, NULL);
    int col = (ev->xbutton.x * 4) / (int)(ww > 0 ? ww : 1);
    if (col == 0) switch_to_tab(CK_TAB_POWER);
    else if (col == 1) switch_to_tab(CK_TAB_NETWORK);
    else if (col == 2) switch_to_tab(CK_TAB_BLUETOOTH);
    else switch_to_tab(CK_TAB_NOTIFICATIONS);
}

static void draw_power_gauge_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)client_data; (void)call_data;
    if (!XtIsRealized(w)) return;
    Dimension ww = 0, wh = 0;
    XtVaGetValues(w, XmNwidth, &ww, XmNheight, &wh, NULL);
    if (ww < 20 || wh < 20) return;

    refresh_theme_colors(w);
    cairo_surface_t *surf = cairo_xlib_surface_create(g_app.dpy, XtWindow(w), g_app.visual, ww, wh);
    cairo_t *cr = cairo_create(surf);

    cairo_set_source_rgb(cr, 0.13, 0.16, 0.19);
    cairo_paint(cr);
    draw_bevel_box(cr, 0, 0, ww, wh, true);

    const CkBatteryState *b = &g_app.model.battery;
    const CkSystemLoadState *ld = &g_app.model.load;
    double sc = ck_dpi_get_widget_scale(w);
    double plug_sz = floor(40.0 * sc);

    if (b->present) {
        int pct = (b->capacity_pct >= 0) ? b->capacity_pct : 0;
        double bat_h = fmax(28.0 * sc, fmin(38.0 * sc, (double)wh - 24.0 * sc));
        double bat_w = floor(bat_h * 2.35);
        double bx = floor(16.0 * sc);
        double by = floor(((double)wh - bat_h) * 0.5);
        draw_aa_battery_cell(cr, bx, by, bat_w, bat_h, pct, b->ac_online);

        double info_x = bx + bat_w + floor(bat_h * 0.24) + floor(16.0 * sc);
        if (b->ac_online) {
            draw_ac_plug_sprite(cr, info_x, floor(((double)wh - plug_sz) * 0.5), plug_sz, true);
            info_x += floor(52.0 * sc);
        }

        char line1[128], line2[160];
        snprintf(line1, sizeof(line1), "%d%%  —  %s%s",
                 pct, b->status_text, b->ac_online ? " (AC Mains)" : "");
        snprintf(line2, sizeof(line2), "Draw: %.2f W   |   CPU: %d%%   |   Load: %.2f, %.2f, %.2f",
                 (double)b->power_mw / 1000.0, ld->cpu_usage_pct,
                 ld->load_1m, ld->load_5m, ld->load_15m);

        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 14.0 * sc);
        cairo_set_source_rgb(cr, 0.34, 0.90, 0.62);
        cairo_move_to(cr, info_x, (double)wh * 0.43);
        cairo_show_text(cr, line1);

        cairo_set_font_size(cr, 11.5 * sc);
        cairo_set_source_rgb(cr, 0.78, 0.84, 0.88);
        cairo_move_to(cr, info_x, (double)wh * 0.74);
        cairo_show_text(cr, line2);
    } else {
        draw_ac_plug_sprite(cr, floor(16.0 * sc), floor(((double)wh - plug_sz) * 0.5), plug_sz, true);

        char line1[128], line2[160];
        snprintf(line1, sizeof(line1), "AC MAINS ONLINE  —  Desktop Workstation");
        snprintf(line2, sizeof(line2), "CPU Activity: %d%% (%d cores)   |   Load Avg: %.2f, %.2f, %.2f",
                 ld->cpu_usage_pct, ld->cpu_cores, ld->load_1m, ld->load_5m, ld->load_15m);

        cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 13.5 * sc);
        cairo_set_source_rgb(cr, 0.34, 0.90, 0.62);
        cairo_move_to(cr, floor(68.0 * sc), (double)wh * 0.43);
        cairo_show_text(cr, line1);

        cairo_set_font_size(cr, 11.5 * sc);
        cairo_set_source_rgb(cr, 0.78, 0.84, 0.88);
        cairo_move_to(cr, floor(68.0 * sc), (double)wh * 0.75);
        cairo_show_text(cr, line2);
    }

    cairo_destroy(cr);
    cairo_surface_destroy(surf);
}

static Pixmap create_pixmap_from_argb(const uint32_t *argb, int w, int h) {
    if (!g_app.dpy || !argb || w <= 0 || h <= 0) return None;
    int dst_sz = ck_dpi_scale_px(24, ck_dpi_get_widget_scale(g_app.toplevel));
    Pixmap pm = XCreatePixmap(g_app.dpy, XtWindow(g_app.toplevel),
                              (unsigned int)dst_sz, (unsigned int)dst_sz, (unsigned int)g_app.depth);
    cairo_surface_t *dst = cairo_xlib_surface_create(g_app.dpy, pm, g_app.visual, dst_sz, dst_sz);
    cairo_t *cr = cairo_create(dst);
    cairo_set_source_rgb(cr, g_app.bg_r, g_app.bg_g, g_app.bg_b);
    cairo_paint(cr);

    cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    unsigned char *dst_px = cairo_image_surface_get_data(img);
    int stride = cairo_image_surface_get_stride(img);
    cairo_surface_flush(img);
    for (int y = 0; y < h; ++y) {
        uint32_t *row = (uint32_t *)(dst_px + y * stride);
        for (int x = 0; x < w; ++x) {
            uint32_t p = argb[y * w + x];
            uint32_t a = (p >> 24) & 0xffU;
            uint32_t r = (((p >> 16) & 0xffU) * a) / 255U;
            uint32_t g = (((p >> 8) & 0xffU) * a) / 255U;
            uint32_t b = ((p & 0xffU) * a) / 255U;
            row[x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
    cairo_surface_mark_dirty(img);
    cairo_scale(cr, (double)dst_sz / (double)w, (double)dst_sz / (double)h);
    cairo_set_source_surface(cr, img, 0, 0);
    cairo_paint(cr);
    cairo_surface_destroy(img);
    cairo_destroy(cr);
    cairo_surface_flush(dst);
    cairo_surface_destroy(dst);
    return pm;
}

static void sni_btn_event_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)w; (void)cont;
    if (!ev || ev->type != ButtonPress) return;
    int idx = (int)(intptr_t)client_data;
    if (idx < 0 || idx >= g_app.model.sni_count) return;
    ck_status_dbus_sni_activate(&g_app.model.sni_items[idx], ev->xbutton.x_root, ev->xbutton.y_root, (int)ev->xbutton.button);
}

static void rebuild_sni_strip(void) {
    if (!g_app.sni_strip_rc || !XtIsRealized(g_app.toplevel)) return;
    for (int i = 0; i < g_app.sni_btn_count; ++i) {
        if (g_app.sni_btns[i]) XtDestroyWidget(g_app.sni_btns[i]);
        if (g_app.sni_pixmaps[i]) XFreePixmap(g_app.dpy, g_app.sni_pixmaps[i]);
        g_app.sni_btns[i] = NULL;
        g_app.sni_pixmaps[i] = None;
    }
    g_app.sni_btn_count = 0;

    if (g_app.model.sni_count == 0) {
        if (g_app.sni_empty_lbl) XtManageChild(g_app.sni_empty_lbl);
        return;
    }
    if (g_app.sni_empty_lbl) XtUnmanageChild(g_app.sni_empty_lbl);

    for (int i = 0; i < g_app.model.sni_count; ++i) {
        const CkSniItem *it = &g_app.model.sni_items[i];
        char caption[160];
        snprintf(caption, sizeof(caption), " %s (%s) ",
                 it->title[0] ? it->title : it->id, it->status);
        XmString xs = XmStringCreateLocalized(caption);
        Widget btn = XtVaCreateManagedWidget("sniItemBtn", xmPushButtonWidgetClass, g_app.sni_strip_rc,
                                             XmNlabelString, xs, NULL);
        XmStringFree(xs);
        if (it->argb_pixels && it->icon_w > 0 && it->icon_h > 0) {
            Pixmap pm = create_pixmap_from_argb(it->argb_pixels, it->icon_w, it->icon_h);
            if (pm != None) {
                XtVaSetValues(btn, XmNlabelType, XmPIXMAP_AND_STRING, XmNlabelPixmap, pm, NULL);
                g_app.sni_pixmaps[i] = pm;
            }
        }
        XtAddEventHandler(btn, ButtonPressMask, False, sni_btn_event_eh, (XtPointer)(intptr_t)i);
        g_app.sni_btns[i] = btn;
        g_app.sni_btn_count++;
    }
}

/* -------------------------------------------------------------------------
 * Refresh All UI Views & Window State Publishing
 * ------------------------------------------------------------------------- */
static void populate_xm_list_keep_sel(Widget list_w, char items[][256], int count, int sel_idx) {
    if (!list_w) return;
    XmListDeleteAllItems(list_w);
    if (count <= 0) return;
    XmString *xitems = (XmString *)calloc((size_t)count, sizeof(XmString));
    if (!xitems) return;
    for (int i = 0; i < count; ++i) xitems[i] = XmStringCreateLocalized(items[i]);
    XmListAddItemsUnselected(list_w, xitems, count, 1);
    for (int i = 0; i < count; ++i) XmStringFree(xitems[i]);
    free(xitems);
    if (sel_idx >= 0 && sel_idx < count) {
        XmListSelectPos(list_w, sel_idx + 1, False);
    }
}

static void draw_gauge_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)client_data; (void)call_data;
    if (!XtIsRealized(w)) return;
    Dimension ww = 0, wh = 0;
    XtVaGetValues(w, XmNwidth, &ww, XmNheight, &wh, NULL);
    if (ww < 8 || wh < 8) return;
    refresh_theme_colors(w);
    cairo_surface_t *surf = cairo_xlib_surface_create(g_app.dpy, XtWindow(w), g_app.visual, ww, wh);
    cairo_t *cr = cairo_create(surf);
    render_instrument_cluster(cr, (int)ww, (int)wh, false);
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
}

static const char *tab_name_slug(CkStatusTab t) {
    switch (t) {
        case CK_TAB_OVERVIEW:      return "overview";
        case CK_TAB_NOTIFICATIONS: return "notifications";
        case CK_TAB_POWER:         return "power";
        case CK_TAB_NETWORK:       return "network";
        case CK_TAB_BLUETOOTH:     return "bluetooth";
        default:                   return "overview";
    }
}

static void refresh_notif_action_buttons(void) {
    const CkStatusModel *m = &g_app.model;
    g_app.notif_action_id = 0;
    for (int i = 0; i < CK_STATUS_MAX_NOTIF_ACTIONS; ++i) {
        g_app.notif_action_keys[i][0] = '\0';
        if (g_app.notif_action_btns[i]) XtUnmanageChild(g_app.notif_action_btns[i]);
    }
    if (m->notif_count <= 0) return;
    int idx = g_app.selected_notif_idx;
    if (idx < 0 || idx >= m->notif_count) idx = 0;
    const CkNotification *n = &m->notifs[idx];
    g_app.notif_action_id = n->id;
    int vis = 0;
    for (int i = 0; i < n->action_count && i < CK_STATUS_MAX_NOTIF_ACTIONS; ++i) {
        const char *akey = n->action_keys[i];
        const char *albl = n->action_labels[i];
        if (!akey || !akey[0]) continue;
        snprintf(g_app.notif_action_keys[vis], sizeof(g_app.notif_action_keys[0]), "%s", akey);
        if (g_app.notif_action_btns[vis]) {
            set_label_text(g_app.notif_action_btns[vis], (albl && albl[0]) ? albl : akey);
            XtManageChild(g_app.notif_action_btns[vis]);
        }
        vis++;
    }
}

static void publish_status_state(void) {
    if (!g_app.dpy || !g_app.toplevel || !XtIsRealized(g_app.toplevel)) return;
    Window win = XtWindow(g_app.toplevel);
    if (!win) return;
    if (!g_app.atom_state) g_app.atom_state = XInternAtom(g_app.dpy, "_CK_STATUS_STATE", False);
    if (!g_app.atom_utf8) g_app.atom_utf8 = XInternAtom(g_app.dpy, "UTF8_STRING", False);

    const CkStatusModel *m = &g_app.model;
    char json[16384];
    char ssid_e[128], mp_t[256], mp_a[256], mp_st[64], sec_id[192], bt_lbl[192];
    char pprof_e[64], lid_e[64];
    json_esc(m->net.ssid, ssid_e, sizeof(ssid_e));
    json_esc(m->mpris.title, mp_t, sizeof(mp_t));
    json_esc(m->mpris.artist, mp_a, sizeof(mp_a));
    json_esc(m->mpris.playback_status, mp_st, sizeof(mp_st));
    json_esc(g_app.active_secret_req.conn_id, sec_id, sizeof(sec_id));
    json_esc(g_app.active_bt_req.device_label, bt_lbl, sizeof(bt_lbl));
    json_esc(m->battery.power_profile, pprof_e, sizeof(pprof_e));
    json_esc(m->power_policy.lid_action, lid_e, sizeof(lid_e));

    size_t off = 0;
    off += (size_t)snprintf(
        json + off, sizeof(json) - off,
        "{\"tab\":\"%s\",\"power_profile\":\"%s\",\"ac_suspend_sec\":%d,\"bat_suspend_sec\":%d,\"lid_action\":\"%s\","
        "\"wifi_enabled\":%s,\"active_ssid\":\"%s\","
        "\"wifi_dlg_open\":%s,\"secret_dlg_open\":%s,\"secret_conn\":\"%s\","
        "\"bt_powered\":%s,\"bt_discovering\":%s,\"bt_dlg_open\":%s,\"bt_dlg_device\":\"%s\",\"bt_dlg_passkey\":%u,"
        "\"mpris_available\":%s,\"mpris_status\":\"%s\",\"mpris_title\":\"%s\",\"mpris_artist\":\"%s\","
        "\"media_popup_open\":%s,\"toast_notif_id\":%u,"
        "\"aps\":[",
        tab_name_slug(g_app.current_tab),
        pprof_e,
        m->power_policy.ac_suspend_sec,
        m->power_policy.bat_suspend_sec,
        lid_e,
        m->net.wifi_enabled ? "true" : "false",
        ssid_e,
        g_app.wifi_dlg_open ? "true" : "false",
        g_app.secret_dlg_open ? "true" : "false",
        sec_id,
        m->bt.powered ? "true" : "false",
        m->bt.discovering ? "true" : "false",
        g_app.bt_dlg_open ? "true" : "false",
        bt_lbl,
        (unsigned int)g_app.active_bt_req.passkey,
        m->mpris.available ? "true" : "false",
        mp_st, mp_t, mp_a,
        g_app.media_popup_open ? "true" : "false",
        (unsigned int)g_app.toast_notif_id
    );

    for (int i = 0; i < m->net.ap_count && off + 220 < sizeof(json); ++i) {
        char s[128];
        json_esc(m->net.aps[i].ssid, s, sizeof(s));
        off += (size_t)snprintf(
            json + off, sizeof(json) - off,
            "%s{\"ssid\":\"%s\",\"sec\":%d,\"saved\":%s,\"in_use\":%s}",
            i > 0 ? "," : "", s, (int)m->net.aps[i].security,
            m->net.aps[i].saved ? "true" : "false",
            m->net.aps[i].in_use ? "true" : "false"
        );
    }
    off += (size_t)snprintf(json + off, sizeof(json) - off, "],\"vpns\":[");
    for (int i = 0; i < m->net.vpn_count && off + 220 < sizeof(json); ++i) {
        char vid[192];
        json_esc(m->net.vpns[i].id, vid, sizeof(vid));
        off += (size_t)snprintf(
            json + off, sizeof(json) - off,
            "%s{\"id\":\"%s\",\"active\":%s}",
            i > 0 ? "," : "", vid, m->net.vpns[i].active ? "true" : "false"
        );
    }
    off += (size_t)snprintf(json + off, sizeof(json) - off, "],\"bt_devices\":[");
    for (int i = 0; i < m->bt.device_count && off + 220 < sizeof(json); ++i) {
        char dn[128], da[64];
        json_esc(m->bt.devices[i].name, dn, sizeof(dn));
        json_esc(m->bt.devices[i].address, da, sizeof(da));
        off += (size_t)snprintf(
            json + off, sizeof(json) - off,
            "%s{\"name\":\"%s\",\"addr\":\"%s\",\"paired\":%s,\"trusted\":%s,\"connected\":%s}",
            i > 0 ? "," : "", dn, da,
            m->bt.devices[i].paired ? "true" : "false",
            m->bt.devices[i].trusted ? "true" : "false",
            m->bt.devices[i].connected ? "true" : "false"
        );
    }
    off += (size_t)snprintf(json + off, sizeof(json) - off, "],\"notifs\":[");
    for (int i = 0; i < m->notif_count && i < 8 && off + 512 < sizeof(json); ++i) {
        const CkNotification *n = &m->notifs[i];
        char ns[160];
        json_esc(n->summary, ns, sizeof(ns));
        off += (size_t)snprintf(
            json + off, sizeof(json) - off,
            "%s{\"id\":%u,\"summary\":\"%s\",\"resident\":%s,\"actions\":[",
            i > 0 ? "," : "", (unsigned int)n->id, ns, n->resident ? "true" : "false"
        );
        for (int ai = 0; ai < n->action_count && ai < CK_STATUS_MAX_NOTIF_ACTIONS && off + 160 < sizeof(json); ++ai) {
            char ak[80], al[80];
            json_esc(n->action_keys[ai], ak, sizeof(ak));
            json_esc(n->action_labels[ai], al, sizeof(al));
            off += (size_t)snprintf(json + off, sizeof(json) - off,
                                    "%s{\"key\":\"%s\",\"label\":\"%s\"}",
                                    ai > 0 ? "," : "", ak, al);
        }
        off += (size_t)snprintf(json + off, sizeof(json) - off, "]}");
    }
    snprintf(json + off, sizeof(json) - off, "]}");

    XChangeProperty(g_app.dpy, win, g_app.atom_state, g_app.atom_utf8, 8, PropModeReplace,
                    (const unsigned char *)json, (int)strlen(json));
    XFlush(g_app.dpy);
}

static void refresh_all_ui(void) {
    refresh_media_popup_ui();
    if (g_app.gauge_mode) {
        if (g_app.gauge_canvas && XtIsRealized(g_app.gauge_canvas)) {
            draw_gauge_cb(g_app.gauge_canvas, NULL, NULL);
        }
        publish_status_state();
        return;
    }

    update_wm_icon_pixmap();
    if (g_app.header_canvas && XtIsRealized(g_app.header_canvas)) {
        draw_header_strip_cb(g_app.header_canvas, NULL, NULL);
    }
    if (g_app.pwr_canvas && XtIsRealized(g_app.pwr_canvas)) {
        draw_power_gauge_cb(g_app.pwr_canvas, NULL, NULL);
    }

    const CkStatusModel *m = &g_app.model;

    char au_line[384];
    if (m->audio.available) {
        snprintf(au_line, sizeof(au_line), "%s (%d%%%s)  |  Mic: %s (%d%%%s)",
                 m->audio.sink_desc[0] ? m->audio.sink_desc : "Default",
                 m->audio.sink_vol_pct,
                 m->audio.sink_muted ? ", Muted" : "",
                 m->audio.source_desc[0] ? m->audio.source_desc : "Default",
                 m->audio.source_vol_pct,
                 m->audio.source_muted ? ", Muted" : "");
    } else {
        snprintf(au_line, sizeof(au_line), "Open Audio Mixer (ck-mixer) to configure PipeWire / ALSA");
    }

    char ov[1408];
    snprintf(
        ov, sizeof(ov),
        "Power Source:      %s%s\n"
        "Primary Network:   %s  (%s)\n"
        "Bluetooth Radio:   %s\n"
        "Audio Routing:     %s\n"
        "Software Updates:  %s\n"
        "Notifications:     %d total (%d unread)  |  Do Not Disturb: %s",
        m->battery.present ? m->battery.status_text : "Workstation AC",
        m->battery.present ? "" : " (No internal battery)",
        m->net.connected ? (m->net.ssid[0] ? m->net.ssid :
                            (m->net.primary_iface[0] ? m->net.primary_iface : "Online")) : "Disconnected",
        m->net.ipv4[0] ? m->net.ipv4 : "no IPv4",
        m->bt.adapter_present ? (m->bt.powered ? "Powered On" : "Powered Off") : "Not Present",
        au_line,
        m->updates.summary[0] ? m->updates.summary : "Up to date",
        m->notif_count, m->unread_count, m->dnd_enabled ? "ON" : "OFF"
    );
    set_label_text(g_app.ov_summary_lbl, ov);

    char mpris_txt[448];
    if (m->mpris.available) {
        snprintf(mpris_txt, sizeof(mpris_txt), "Media (%s — %s):  %s%s%s",
                 m->mpris.identity,
                 m->mpris.playback_status,
                 m->mpris.title[0] ? m->mpris.title : "(Untitled)",
                 m->mpris.artist[0] ? " — " : "",
                 m->mpris.artist);
    } else {
        snprintf(mpris_txt, sizeof(mpris_txt), "Media Player (MPRIS):  (No active session player)");
    }
    set_label_text(g_app.ov_media_lbl, mpris_txt);
    if (g_app.ov_mpris_prev_btn) XtSetSensitive(g_app.ov_mpris_prev_btn, m->mpris.available ? True : False);
    if (g_app.ov_mpris_play_btn) XtSetSensitive(g_app.ov_mpris_play_btn, m->mpris.available ? True : False);
    if (g_app.ov_mpris_next_btn) XtSetSensitive(g_app.ov_mpris_next_btn, m->mpris.available ? True : False);

    if (g_app.ov_dnd_toggle) XmToggleButtonSetState(g_app.ov_dnd_toggle, m->dnd_enabled, False);
    if (g_app.ov_wifi_toggle) XmToggleButtonSetState(g_app.ov_wifi_toggle, m->net.wifi_enabled, False);
    if (g_app.ov_bt_toggle) XmToggleButtonSetState(g_app.ov_bt_toggle, m->bt.powered, False);
    if (g_app.ov_pin_toggle) XmToggleButtonSetState(g_app.ov_pin_toggle, is_gauge_pinned_in_fp(), False);

    /* Notifications & SNI */
    char ncnt[160];
    snprintf(ncnt, sizeof(ncnt), "Desktop Notifications (%d stored, %d unread):",
             m->notif_count, m->unread_count);
    set_label_text(g_app.notif_count_lbl, ncnt);
    if (g_app.notif_dnd_toggle) XmToggleButtonSetState(g_app.notif_dnd_toggle, m->dnd_enabled, False);

    char nlines[CK_STATUS_MAX_NOTIFICATIONS][256];
    if (m->notif_count == 0) {
        snprintf(nlines[0], sizeof(nlines[0]), "(No desktop notifications received in this session)");
        populate_xm_list_keep_sel(g_app.notif_list, nlines, 1, -1);
    } else {
        for (int i = 0; i < m->notif_count; ++i) {
            const CkNotification *n = &m->notifs[i];
            char act_tag[48] = "";
            if (n->action_count > 0) {
                snprintf(act_tag, sizeof(act_tag), " [%d action%s]",
                         n->action_count, n->action_count == 1 ? "" : "s");
            }
            snprintf(nlines[i], sizeof(nlines[i]), "%s[%s] %s: %s -- %s%s",
                     n->unread ? "* " : "  ", n->time_str, n->app_name, n->summary, n->body, act_tag);
        }
        populate_xm_list_keep_sel(g_app.notif_list, nlines, m->notif_count, g_app.selected_notif_idx);
    }
    refresh_notif_action_buttons();
    rebuild_sni_strip();

    /* Power tab */
    char pwr[512];
    if (m->battery.present) {
        char rem[64] = "Estimating...";
        if (m->battery.minutes_remaining > 0) {
            snprintf(rem, sizeof(rem), "%dh %02dm",
                     m->battery.minutes_remaining / 60, m->battery.minutes_remaining % 60);
        } else if (m->battery.full) {
            snprintf(rem, sizeof(rem), "Fully Charged");
        }
        snprintf(
            pwr, sizeof(pwr),
            "Battery Device:    %s (%s)\n"
            "State / Charge:    %s -- %d%%\n"
            "AC Adapter:        %s\n"
            "Power Draw / Rate: %.2f W\n"
            "Remaining Time:    %s\n"
            "Platform Profile:  %s",
            m->battery.bat_name, m->battery.model_name[0] ? m->battery.model_name : "Standard Pack",
            m->battery.status_text, m->battery.capacity_pct,
            m->battery.ac_online ? "Online" : "On Battery",
            (double)m->battery.power_mw / 1000.0,
            rem,
            m->battery.power_profile
        );
    } else {
        snprintf(
            pwr, sizeof(pwr),
            "Power Configuration: Desktop Workstation (AC Mains Online)\n"
            "Battery Pack:        None detected under /sys/class/power_supply\n"
            "CPU & System Load:   %d%% active across %d core(s)  |  Load avg %.2f, %.2f, %.2f\n"
            "Platform Profile:    %s",
            m->load.cpu_usage_pct, m->load.cpu_cores,
            m->load.load_1m, m->load.load_5m, m->load.load_15m,
            m->battery.power_profile
        );
    }
    set_label_text(g_app.pwr_detail_lbl, pwr);

    /* Sync Power Profile radio buttons & Policy OptionMenus */
    const char *prof_keys[3] = {"power-saver", "balanced", "performance"};
    int active_prof_idx = 1;
    for (int i = 0; i < 3; ++i) {
        if (strcasecmp(m->battery.power_profile, prof_keys[i]) == 0) {
            active_prof_idx = i;
            break;
        }
    }
    for (int i = 0; i < 3; ++i) {
        if (g_app.pwr_prof_btns[i]) {
            XmToggleButtonSetState(g_app.pwr_prof_btns[i], (i == active_prof_idx), False);
        }
    }
    if (g_app.pwr_ac_opt) {
        static const int ac_vals[4] = {0, 900, 1800, 3600};
        int sel = 0;
        for (int i = 0; i < 4; ++i) {
            if (m->power_policy.ac_suspend_sec == ac_vals[i]) { sel = i; break; }
        }
        if (g_app.pwr_ac_items[sel]) {
            XtVaSetValues(g_app.pwr_ac_opt, XmNmenuHistory, g_app.pwr_ac_items[sel], NULL);
        }
    }
    if (g_app.pwr_bat_opt) {
        static const int bat_vals[5] = {0, 300, 600, 900, 1800};
        int sel = 3;
        for (int i = 0; i < 5; ++i) {
            if (m->power_policy.bat_suspend_sec == bat_vals[i]) { sel = i; break; }
        }
        if (g_app.pwr_bat_items[sel]) {
            XtVaSetValues(g_app.pwr_bat_opt, XmNmenuHistory, g_app.pwr_bat_items[sel], NULL);
        }
    }
    if (g_app.pwr_lid_opt) {
        static const char *lid_vals[4] = {"docked-clamshell", "suspend", "lock", "nothing"};
        int sel = 0;
        for (int i = 0; i < 4; ++i) {
            if (strcasecmp(m->power_policy.lid_action, lid_vals[i]) == 0) { sel = i; break; }
        }
        if (g_app.pwr_lid_items[sel]) {
            XtVaSetValues(g_app.pwr_lid_opt, XmNmenuHistory, g_app.pwr_lid_items[sel], NULL);
        }
    }

    /* Network & VPN tab */
    char net_txt[512];
    snprintf(
        net_txt, sizeof(net_txt),
        "Primary Interface: %s (%s)   |   IPv4: %s   |   RX %.1f / TX %.1f MiB\n"
        "Wi-Fi Subsystem:   %s%s",
        m->net.primary_iface[0] ? m->net.primary_iface : "(none)",
        m->net.connected ? "Link Up" : "Offline",
        m->net.ipv4[0] ? m->net.ipv4 : "--",
        (double)m->net.rx_bytes / (1024.0 * 1024.0),
        (double)m->net.tx_bytes / (1024.0 * 1024.0),
        m->net.wifi_present ? (m->net.wifi_enabled ? "Enabled — " : "Disabled ") : "No wireless adapter",
        m->net.ssid[0] ? m->net.ssid : (m->net.wifi_present ? "Not associated" : "")
    );
    set_label_text(g_app.net_detail_lbl, net_txt);
    if (g_app.net_wifi_toggle) XmToggleButtonSetState(g_app.net_wifi_toggle, m->net.wifi_enabled, False);

    char aplines[CK_STATUS_MAX_WIFI_APS][256];
    if (m->net.ap_count == 0) {
        snprintf(aplines[0], sizeof(aplines[0]),
                 m->net.wifi_present ? "(No Wi-Fi access points reported)" : "(Wired Ethernet workstation - no Wi-Fi hardware)");
        populate_xm_list_keep_sel(g_app.net_ap_list, aplines, 1, -1);
    } else {
        if (g_app.selected_ap_idx >= m->net.ap_count) g_app.selected_ap_idx = 0;
        for (int i = 0; i < m->net.ap_count; ++i) {
            const CkWifiAp *ap = &m->net.aps[i];
            const char *sec_lbl = "[Open]";
            if (ap->security == CK_WIFI_SEC_WPA_EAP) sec_lbl = "[WPA-Enterprise 802.1X]";
            else if (ap->security == CK_WIFI_SEC_WPA_PSK) sec_lbl = ap->rsn_sae ? "[WPA3-SAE]" : "[WPA2/WPA3-PSK]";
            snprintf(aplines[i], sizeof(aplines[i]), "%s%-26s  Signal: %3d%%  %s%s",
                     ap->in_use ? "* " : "  ",
                     ap->ssid,
                     ap->signal_pct,
                     sec_lbl,
                     ap->saved ? "  [Saved]" : "");
        }
        populate_xm_list_keep_sel(g_app.net_ap_list, aplines, m->net.ap_count, g_app.selected_ap_idx);
    }

    char vpnlines[CK_STATUS_MAX_VPNS][256];
    if (m->net.vpn_count == 0) {
        snprintf(vpnlines[0], sizeof(vpnlines[0]), "(No saved NetworkManager VPN or WireGuard profiles)");
        populate_xm_list_keep_sel(g_app.net_vpn_list, vpnlines, 1, -1);
    } else {
        if (g_app.selected_vpn_idx >= m->net.vpn_count) g_app.selected_vpn_idx = 0;
        for (int i = 0; i < m->net.vpn_count; ++i) {
            const CkVpnProfile *vp = &m->net.vpns[i];
            snprintf(vpnlines[i], sizeof(vpnlines[i]), "%s%-30s  [%s]  —  %s",
                     vp->active ? "* " : "  ",
                     vp->id,
                     vp->type,
                     vp->active ? "Connected" : "Disconnected");
        }
        populate_xm_list_keep_sel(g_app.net_vpn_list, vpnlines, m->net.vpn_count, g_app.selected_vpn_idx);
    }

    /* Bluetooth tab */
    char bt_txt[320];
    snprintf(
        bt_txt, sizeof(bt_txt),
        "Bluetooth Adapter: %s   |   BlueZ Agent: Active (KeyboardDisplay)\n"
        "Radio State:       %s%s   (BlueZ D-Bus: %s)",
        m->bt.adapter_present ? m->bt.adapter_name : "No Bluetooth controller detected",
        m->bt.powered ? "Powered ON" : "Powered OFF",
        m->bt.discovering ? " — Discovering nearby devices..." : "",
        m->bt.bluez_available ? "Active" : "Unavailable"
    );
    set_label_text(g_app.bt_detail_lbl, bt_txt);
    if (g_app.bt_power_toggle) XmToggleButtonSetState(g_app.bt_power_toggle, m->bt.powered, False);
    if (g_app.bt_scan_toggle) XmToggleButtonSetState(g_app.bt_scan_toggle, m->bt.discovering, False);

    char btlines[CK_STATUS_MAX_BT_DEVICES][256];
    if (m->bt.device_count == 0) {
        snprintf(btlines[0], sizeof(btlines[0]), "(No paired or discovered Bluetooth devices — click Scan Devices)");
        populate_xm_list_keep_sel(g_app.bt_dev_list, btlines, 1, -1);
    } else {
        if (g_app.selected_bt_idx >= m->bt.device_count) g_app.selected_bt_idx = 0;
        for (int i = 0; i < m->bt.device_count; ++i) {
            const CkBtDevice *dv = &m->bt.devices[i];
            snprintf(btlines[i], sizeof(btlines[i]), "%s%-24s  [%s]  %s%s",
                     dv->connected ? "* " : "  ",
                     dv->name,
                     dv->address,
                     dv->connected ? "Connected" : (dv->paired ? "Paired" : "Discovered"),
                     dv->trusted ? " [Trusted]" : "");
        }
        populate_xm_list_keep_sel(g_app.bt_dev_list, btlines, m->bt.device_count, g_app.selected_bt_idx);
    }

    publish_status_state();
}

/* -------------------------------------------------------------------------
 * UI Callbacks & Automation IPC
 * ------------------------------------------------------------------------- */
static void switch_to_tab(CkStatusTab tab) {
    if (tab < 0 || tab >= CK_TAB_COUNT) return;
    g_app.current_tab = tab;
    for (int i = 0; i < CK_TAB_COUNT; ++i) {
        if (g_app.tab_pages[i]) {
            if (i == (int)tab) XtManageChild(g_app.tab_pages[i]);
            else XtUnmanageChild(g_app.tab_pages[i]);
        }
        if (g_app.tab_buttons[i]) {
            XmToggleButtonSetState(g_app.tab_buttons[i], (i == (int)tab), False);
        }
    }
    if (tab == CK_TAB_NOTIFICATIONS && g_app.model.unread_count > 0) {
        ck_status_model_mark_all_read(&g_app.model);
        refresh_all_ui();
    } else {
        publish_status_state();
    }
}

static void tab_btn_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && !cbs->set) {
        XmToggleButtonSetState(w, True, False);
        return;
    }
    switch_to_tab((CkStatusTab)(intptr_t)client_data);
}

static void toggle_dnd_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    g_app.model.dnd_enabled = (cbs && cbs->set);
    refresh_all_ui();
}

static void toggle_wifi_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    ck_status_net_set_wifi_enabled(&g_app.model, cbs && cbs->set);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void toggle_bt_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    ck_status_bt_set_powered(&g_app.model, cbs && cbs->set);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void toggle_bt_scan_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    ck_status_bt_set_discovery(&g_app.model, cbs && cbs->set);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void toggle_pin_gauge_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    set_gauge_pinned_in_fp(cbs && cbs->set);
    refresh_all_ui();
}

static void net_ap_select_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs && cbs->item_position >= 1) {
        g_app.selected_ap_idx = cbs->item_position - 1;
    }
}

static void connect_selected_wifi_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    int idx = g_app.selected_ap_idx;
    if (idx < 0 || idx >= g_app.model.net.ap_count) return;
    const CkWifiAp *ap = &g_app.model.net.aps[idx];

    if (ap->saved && ap->saved_conn_path[0]) {
        ck_status_net_activate_saved(ap->saved_conn_path, ap->device_dbus_path, ap->ap_dbus_path);
        usleep(60000);
        ck_status_dbus_step();
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
        return;
    }
    if (ap->security == CK_WIFI_SEC_OPEN) {
        CkWifiOnboardingReq req;
        memset(&req, 0, sizeof(req));
        snprintf(req.ssid, sizeof(req.ssid), "%s", ap->ssid);
        snprintf(req.device_path, sizeof(req.device_path), "%s", ap->device_dbus_path);
        snprintf(req.ap_path, sizeof(req.ap_path), "%s", ap->ap_dbus_path);
        req.security = CK_WIFI_SEC_OPEN;
        ck_status_net_add_and_activate_wifi(&req);
        usleep(60000);
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
        return;
    }
    open_wifi_onboarding_dialog(ap, false);
}

static void disconnect_wifi_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    if (g_app.model.net.active_wifi_conn_path[0]) {
        ck_status_net_deactivate_active(g_app.model.net.active_wifi_conn_path);
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    }
}

static void hidden_wifi_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    open_wifi_onboarding_dialog(NULL, true);
}

static void net_vpn_select_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs && cbs->item_position >= 1) {
        g_app.selected_vpn_idx = cbs->item_position - 1;
    }
}

static void vpn_action_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    bool connect = ((intptr_t)client_data != 0);
    int idx = g_app.selected_vpn_idx;
    if (idx < 0 || idx >= g_app.model.net.vpn_count) return;
    const CkVpnProfile *vp = &g_app.model.net.vpns[idx];
    if (connect) {
        ck_status_net_activate_saved(vp->conn_path, "/", "/");
    } else if (vp->active && vp->active_conn_path[0]) {
        ck_status_net_deactivate_active(vp->active_conn_path);
    }
    usleep(60000);
    ck_status_dbus_step();
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void mpris_btn_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    const char *method = (const char *)client_data;
    if (!method) return;
    ck_status_mpris_action(&g_app.model.mpris, method);
    usleep(50000);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void mark_read_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    ck_status_model_mark_all_read(&g_app.model);
    refresh_all_ui();
}

static void clear_notifs_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    ck_status_model_clear_notifications(&g_app.model);
    refresh_all_ui();
}

static void send_test_notif_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    uint32_t nid = ck_status_model_add_notification(
        &g_app.model, 0, "System Status", "Workstation Status Check",
        "Desktop notifications and central Switch lamp are active.", 1, 5000
    );
    CkNotification *n = ck_status_model_find_notification(&g_app.model, nid);
    if (n) {
        n->action_count = 2;
        snprintf(n->action_keys[0], sizeof(n->action_keys[0]), "ack");
        snprintf(n->action_labels[0], sizeof(n->action_labels[0]), "Acknowledge");
        snprintf(n->action_keys[1], sizeof(n->action_keys[1]), "open");
        snprintf(n->action_labels[1], sizeof(n->action_labels[1]), "Open Console");
        on_dbus_toast(n, NULL);
    }
    refresh_all_ui();
}

static void notif_select_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs && cbs->item_position >= 1) {
        g_app.selected_notif_idx = cbs->item_position - 1;
        refresh_notif_action_buttons();
    }
}

static void notif_action_btn_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    int idx = (int)(intptr_t)client_data;
    if (idx < 0 || idx >= CK_STATUS_MAX_NOTIF_ACTIONS) return;
    uint32_t nid = g_app.notif_action_id;
    char key[64];
    snprintf(key, sizeof(key), "%s", g_app.notif_action_keys[idx]);
    if (nid > 0 && key[0]) {
        if (g_app.toast_notif_id == nid) {
            if (g_app.toast_timer) { XtRemoveTimeOut(g_app.toast_timer); g_app.toast_timer = 0; }
            g_app.toast_notif_id = 0;
            if (g_app.toast_shell) XtPopdown(g_app.toast_shell);
        }
        ck_status_dbus_invoke_action(&g_app.model, nid, key);
        refresh_all_ui();
    }
}

static void spawn_cmd_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    const char *cmd = (const char *)client_data;
    if (!cmd) return;
    if (fork() == 0) {
        setsid();
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
}

static void bt_select_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call_data;
    if (cbs && cbs->item_position >= 1) {
        g_app.selected_bt_idx = cbs->item_position - 1;
    }
}

static void bt_connect_action_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    bool connect = ((intptr_t)client_data != 0);
    int idx = g_app.selected_bt_idx;
    if (idx >= 0 && idx < g_app.model.bt.device_count) {
        ck_status_bt_set_device_connected(g_app.model.bt.devices[idx].dbus_path, connect);
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    }
}

static void bt_pair_action_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    int idx = g_app.selected_bt_idx;
    if (idx >= 0 && idx < g_app.model.bt.device_count) {
        ck_status_bt_pair_device(g_app.model.bt.devices[idx].dbus_path);
        usleep(60000);
        ck_status_dbus_step();
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    }
}

static void bt_trust_toggle_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    int idx = g_app.selected_bt_idx;
    if (idx >= 0 && idx < g_app.model.bt.device_count) {
        bool next_trust = !g_app.model.bt.devices[idx].trusted;
        ck_status_bt_set_device_trusted(g_app.model.bt.devices[idx].dbus_path, next_trust);
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    }
}

static void bt_forget_action_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    int idx = g_app.selected_bt_idx;
    if (idx >= 0 && idx < g_app.model.bt.device_count && g_app.model.bt.adapter_path[0]) {
        ck_status_bt_remove_device(g_app.model.bt.adapter_path, g_app.model.bt.devices[idx].dbus_path);
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    }
}

static void open_software_updates_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    const char *store = g_app.model.updates.store_cmd;
    if (fork() == 0) {
        setsid();
        if (store && store[0]) execlp(store, store, (char *)NULL);
        execl("/usr/dt/bin/dtterm", "dtterm", "-title", "System Package Updates",
              "-e", "/bin/sh", "-c",
              "echo '=== Upgradable APT Packages ==='; apt list --upgradable 2>/dev/null; "
              "echo ''; echo 'Run: sudo apt update && sudo apt upgrade'; exec ${SHELL:-/bin/sh}",
              (char *)NULL);
        _exit(127);
    }
}

static void open_quick_launch_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    if (fork() == 0) {
        setsid();
        execlp("ck-launch", "ck-launch", (char *)NULL);
        _exit(127);
    }
}

static void refresh_now_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    ck_status_dbus_step();
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void hide_window_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    if (g_app.toplevel && XtIsRealized(g_app.toplevel)) {
        g_app.daemon_hidden = true;
        XWithdrawWindow(g_app.dpy, XtWindow(g_app.toplevel), g_app.screen_num);
    }
}

static void quit_app_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    XtAppSetExitFlag(g_app.app_ctx);
}

static void about_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    static Widget about_shell = NULL;
    if (about_shell && XtIsWidget(about_shell)) {
        XtPopup(about_shell, XtGrabNone);
        return;
    }
    Widget nb = about_dialog_build(g_app.toplevel, "aboutStatus", "About System Status", &about_shell);
    if (nb) {
        about_add_standard_pages(
            nb, 1, "Status", "CK Core System Status & Notifications",
            "Workstation & Laptop Power, Native Wi-Fi/VPN Onboarding,\n"
            "BlueZ Pairing Agent, MPRIS & StatusNotifier Host for CK Core CDE.",
            True
        );
    }
    if (about_shell) XtPopup(about_shell, XtGrabNone);
}

static CkStatusTab parse_tab_arg(const char *s);

/* -------------------------------------------------------------------------
 * WP-18: Power Policy UI Callbacks, Wayland Sync & X11 Ergonomics / Lid / Idle
 * ------------------------------------------------------------------------- */
static bool detect_wayland_session_root(void) {
    if (!g_app.dpy) return false;
    if (!g_app.atom_wayland_outputs) {
        g_app.atom_wayland_outputs = XInternAtom(g_app.dpy, "_DT_WAYLAND_OUTPUTS", False);
    }
    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, rem = 0;
    unsigned char *data = NULL;
    bool is_wl = false;
    if (XGetWindowProperty(g_app.dpy, DefaultRootWindow(g_app.dpy),
                           g_app.atom_wayland_outputs, 0, 64, False, AnyPropertyType,
                           &actual, &fmt, &nitems, &rem, &data) == Success && data) {
        if (actual != None && nitems > 0) is_wl = true;
        XFree(data);
    }
    return is_wl;
}

static void notify_wayland_power_policy_reload(void) {
    if (!g_app.dpy || !g_app.is_wayland_session) return;
    if (!g_app.atom_wm_request) g_app.atom_wm_request = XInternAtom(g_app.dpy, "_DT_WM_REQUEST", False);
    if (!g_app.atom_utf8) g_app.atom_utf8 = XInternAtom(g_app.dpy, "UTF8_STRING", False);
    const char *req = "f.reload_power_policy";
    XChangeProperty(g_app.dpy, DefaultRootWindow(g_app.dpy),
                    g_app.atom_wm_request, g_app.atom_utf8, 8, PropModeReplace,
                    (const unsigned char *)req, (int)strlen(req));
    XFlush(g_app.dpy);
}

static void publish_x11_power_action(const char *msg) {
    if (!g_app.dpy || !msg) return;
    if (!g_app.atom_power_last_action) {
        g_app.atom_power_last_action = XInternAtom(g_app.dpy, "_DT_POWER_POLICY_LAST_ACTION", False);
    }
    if (!g_app.atom_utf8) g_app.atom_utf8 = XInternAtom(g_app.dpy, "UTF8_STRING", False);
    XChangeProperty(g_app.dpy, DefaultRootWindow(g_app.dpy),
                    g_app.atom_power_last_action, g_app.atom_utf8, 8, PropModeReplace,
                    (const unsigned char *)msg, (int)strlen(msg));
    XFlush(g_app.dpy);
}

static void x11_kelvin_to_rgb(int temp_k, double *out_r, double *out_g, double *out_b) {
    if (temp_k < 2700) temp_k = 2700;
    if (temp_k > 6500) temp_k = 6500;
    if (temp_k >= 6500) {
        *out_r = 1.0; *out_g = 1.0; *out_b = 1.0;
        return;
    }
    double t = (double)temp_k / 100.0;
    double ref_t = 65.0;
    double g_raw = (99.4708025861 * log(t) - 161.1195681661) / 255.0;
    double g_ref = (99.4708025861 * log(ref_t) - 161.1195681661) / 255.0;
    double b_raw = (t <= 19.0) ? 0.0 : (138.5177312231 * log(t - 10.0) - 305.0447927307) / 255.0;
    double b_ref = (138.5177312231 * log(ref_t - 10.0) - 305.0447927307) / 255.0;
    double g = (g_ref > 0.01) ? (g_raw / g_ref) : 1.0;
    double b = (b_ref > 0.01) ? (b_raw / b_ref) : 1.0;
    if (g < 0.50) g = 0.50;
    if (g > 1.0) g = 1.0;
    if (b < 0.20) b = 0.20;
    if (b > 1.0) b = 1.0;
    if (b >= g) b = g - 0.02;
    *out_r = 1.0; *out_g = g; *out_b = b;
}

static void apply_x11_display_ergonomics(bool force) {
    if (!g_app.dpy || g_app.is_wayland_session || g_app.gauge_mode) return;
    const char *home = getenv("HOME");
    if (!home || !home[0]) return;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/.dt/display_ergonomics.conf", home);
    struct stat sb;
    if (stat(path, &sb) != 0) return;

    int now_min = 0;
    const char *ov_min = getenv("CK_NIGHT_LIGHT_TEST_MINUTES");
    if (ov_min && ov_min[0]) {
        now_min = atoi(ov_min);
        if (now_min < 0) now_min = 0;
        if (now_min > 1439) now_min = 1439;
    } else {
        time_t now = time(NULL);
        struct tm ltm;
        if (localtime_r(&now, &ltm)) now_min = ltm.tm_hour * 60 + ltm.tm_min;
    }
    if (!force && sb.st_mtime == g_app.x11_ergo_mtime && now_min == g_app.x11_ergo_last_min) {
        return;
    }
    g_app.x11_ergo_mtime = sb.st_mtime;
    g_app.x11_ergo_last_min = now_min;

    bool nl_en = false;
    char nl_mode[24] = "off";
    int nl_temp = 4000, nl_start = 1200, nl_end = 360;
    struct { char name[64]; int val; } vrr_rules[16];
    int vrr_cnt = 0;

    FILE *fp = fopen(path, "r");
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (strcmp(k, "night_light_enabled") == 0) nl_en = (atoi(v) != 0);
        else if (strcmp(k, "night_light_mode") == 0) snprintf(nl_mode, sizeof(nl_mode), "%s", v);
        else if (strcmp(k, "night_light_temp") == 0) nl_temp = atoi(v);
        else if (strcmp(k, "night_light_start_min") == 0) nl_start = atoi(v);
        else if (strcmp(k, "night_light_end_min") == 0) nl_end = atoi(v);
        else if (strncmp(k, "vrr.", 4) == 0 && k[4] && vrr_cnt < 16) {
            snprintf(vrr_rules[vrr_cnt].name, sizeof(vrr_rules[0].name), "%.63s", k + 4);
            vrr_rules[vrr_cnt].val = atoi(v) != 0 ? 1 : 0;
            vrr_cnt++;
        }
    }
    fclose(fp);

    bool active = false;
    if (nl_en && strcmp(nl_mode, "off") != 0) {
        if (strcmp(nl_mode, "always") == 0) active = true;
        else {
            int sm = (strcmp(nl_mode, "sunset") == 0) ? (19 * 60 + 30) : nl_start;
            int em = (strcmp(nl_mode, "sunset") == 0) ? (6 * 60 + 30) : nl_end;
            sm = ((sm % 1440) + 1440) % 1440;
            em = ((em % 1440) + 1440) % 1440;
            active = (sm == em) ? true :
                     (sm > em ? (now_min >= sm || now_min < em) : (now_min >= sm && now_min < em));
        }
    }

    double mr = 1.0, mg = 1.0, mb = 1.0;
    if (active) x11_kelvin_to_rgb(nl_temp, &mr, &mg, &mb);

    int ev_base = 0, err_base = 0;
    bool any_vrr = false;
    Window root = DefaultRootWindow(g_app.dpy);
    if (XRRQueryExtension(g_app.dpy, &ev_base, &err_base)) {
        XRRScreenResources *sr = XRRGetScreenResourcesCurrent(g_app.dpy, root);
        if (sr) {
            for (int c = 0; c < sr->ncrtc; ++c) {
                int gsz = XRRGetCrtcGammaSize(g_app.dpy, sr->crtcs[c]);
                if (gsz > 1) {
                    XRRCrtcGamma *gm = XRRAllocGamma(gsz);
                    if (gm) {
                        for (int i = 0; i < gsz; ++i) {
                            double u = (double)i / (double)(gsz - 1);
                            gm->red[i]   = (unsigned short)(u * 65535.0 * mr + 0.5);
                            gm->green[i] = (unsigned short)(u * 65535.0 * mg + 0.5);
                            gm->blue[i]  = (unsigned short)(u * 65535.0 * mb + 0.5);
                        }
                        XRRSetCrtcGamma(g_app.dpy, sr->crtcs[c], gm);
                        XRRFreeGamma(gm);
                    }
                }
            }
            Atom a_vr = XInternAtom(g_app.dpy, "VariableRefresh", False);
            Atom a_fb = XInternAtom(g_app.dpy, "_DT_VRR_ENABLED", False);
            for (int o = 0; o < sr->noutput; ++o) {
                XRROutputInfo *oi = XRRGetOutputInfo(g_app.dpy, sr, sr->outputs[o]);
                if (!oi) continue;
                for (int r = 0; r < vrr_cnt; ++r) {
                    if (oi->name && strcmp(oi->name, vrr_rules[r].name) == 0) {
                        long v32 = vrr_rules[r].val;
                        if (v32) any_vrr = true;
                        XRRChangeOutputProperty(g_app.dpy, sr->outputs[o], a_fb, XA_INTEGER, 32,
                                                PropModeReplace, (const unsigned char *)&v32, 1);
                        int nprops = 0;
                        Atom *props = XRRListOutputProperties(g_app.dpy, sr->outputs[o], &nprops);
                        if (props) {
                            for (int p = 0; p < nprops; ++p) {
                                if (props[p] == a_vr) {
                                    XRRChangeOutputProperty(g_app.dpy, sr->outputs[o], a_vr, XA_INTEGER, 32,
                                                            PropModeReplace, (const unsigned char *)&v32, 1);
                                    break;
                                }
                            }
                            XFree(props);
                        }
                    }
                }
                XRRFreeOutputInfo(oi);
            }
            XRRFreeScreenResources(sr);
        }
    }

    if (!g_app.atom_night_light_state) {
        g_app.atom_night_light_state = XInternAtom(g_app.dpy, "_DT_NIGHT_LIGHT_STATE", False);
    }
    if (!g_app.atom_utf8) g_app.atom_utf8 = XInternAtom(g_app.dpy, "UTF8_STRING", False);
    char nls[256];
    snprintf(nls, sizeof(nls),
             "enabled=%d active=%d mode=%s temp=%d r_permille=%d g_permille=%d b_permille=%d vrr=%d",
             nl_en ? 1 : 0, active ? 1 : 0, nl_mode, nl_temp,
             (int)(mr * 1000.0 + 0.5), (int)(mg * 1000.0 + 0.5), (int)(mb * 1000.0 + 0.5),
             any_vrr ? 1 : 0);
    XChangeProperty(g_app.dpy, root, g_app.atom_night_light_state, g_app.atom_utf8, 8,
                    PropModeReplace, (const unsigned char *)nls, (int)strlen(nls));
    XFlush(g_app.dpy);
}

static bool is_internal_panel_x11(const char *name) {
    if (!name) return false;
    return strncasecmp(name, "eDP", 3) == 0 ||
           strncasecmp(name, "LVDS", 4) == 0 ||
           strncasecmp(name, "DSI", 3) == 0;
}

static void trigger_x11_screen_lock(void) {
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            execlp("dtaction", "dtaction", "LockDisplay", (char *)NULL);
            execl("/usr/dt/bin/dtaction", "dtaction", "LockDisplay", (char *)NULL);
            execlp("xset", "xset", "s", "activate", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        int st = 0;
        (void)waitpid(pid, &st, 0);
    }
}

static void handle_x11_lid_transition(bool closed) {
    if (!g_app.dpy || g_app.is_wayland_session || g_app.gauge_mode) return;
    ck_status_hw_poll(&g_app.model);
    g_app.x11_lid_closed = closed;

    bool on_battery = g_app.model.battery.present && !g_app.model.battery.ac_online;
    Window root = DefaultRootWindow(g_app.dpy);
    if (!g_app.atom_x11_topology) {
        g_app.atom_x11_topology = XInternAtom(g_app.dpy, "_DT_X11_OUTPUT_TOPOLOGY", False);
    }
    if (!g_app.atom_utf8) g_app.atom_utf8 = XInternAtom(g_app.dpy, "UTF8_STRING", False);

    if (!closed) {
        if (g_app.x11_clamshell_output[0]) {
            if (g_app.x11_clamshell_via_prop) {
                Atom actual = None; int fmt = 0; unsigned long nitems = 0, rem = 0;
                unsigned char *data = NULL;
                if (XGetWindowProperty(g_app.dpy, root, g_app.atom_x11_topology, 0, 256, False,
                                       AnyPropertyType, &actual, &fmt, &nitems, &rem, &data) == Success && data) {
                    char topo[512], out_topo[512] = {0};
                    size_t cp = nitems < sizeof(topo) - 1 ? (size_t)nitems : sizeof(topo) - 1;
                    memcpy(topo, data, cp); topo[cp] = '\0';
                    XFree(data);
                    char *sv = NULL;
                    bool first = true;
                    for (char *tok = strtok_r(topo, ",", &sv); tok; tok = strtok_r(NULL, ",", &sv)) {
                        char *col = strchr(tok, ':');
                        if (col) *col = '\0';
                        int st = col ? atoi(col + 1) : 1;
                        if (strcmp(tok, g_app.x11_clamshell_output) == 0) st = 1;
                        size_t cur = strlen(out_topo);
                        snprintf(out_topo + cur, sizeof(out_topo) - cur, "%s%s:%d",
                                 first ? "" : ",", tok, st);
                        first = false;
                    }
                    XChangeProperty(g_app.dpy, root, g_app.atom_x11_topology, g_app.atom_utf8, 8,
                                    PropModeReplace, (const unsigned char *)out_topo, (int)strlen(out_topo));
                }
            } else if (g_app.x11_clamshell_crtc != None && g_app.x11_clamshell_rrout != None) {
                XRRScreenResources *sr = XRRGetScreenResourcesCurrent(g_app.dpy, root);
                if (sr) {
                    RROutput outs[1] = { g_app.x11_clamshell_rrout };
                    XRRSetCrtcConfig(g_app.dpy, sr, g_app.x11_clamshell_crtc, CurrentTime,
                                     g_app.x11_clamshell_x, g_app.x11_clamshell_y,
                                     g_app.x11_clamshell_mode, g_app.x11_clamshell_rot, outs, 1);
                    XRRFreeScreenResources(sr);
                }
            }
            char msg[256];
            snprintf(msg, sizeof(msg),
                     "reason=lid-open action=restore-panel enabled_output=%s on_battery=%d",
                     g_app.x11_clamshell_output, on_battery ? 1 : 0);
            g_app.x11_clamshell_output[0] = '\0';
            g_app.x11_clamshell_via_prop = false;
            publish_x11_power_action(msg);
        }
        return;
    }

    /* Inspect X11 output topology (_DT_X11_OUTPUT_TOPOLOGY if set, else RandR CRTCs) */
    int enabled_cnt = 0;
    char prop_topo[512] = {0};
    char prop_internal[64] = {0};
    bool has_prop_topo = false;
    {
        Atom actual = None; int fmt = 0; unsigned long nitems = 0, rem = 0;
        unsigned char *data = NULL;
        if (XGetWindowProperty(g_app.dpy, root, g_app.atom_x11_topology, 0, 256, False,
                               AnyPropertyType, &actual, &fmt, &nitems, &rem, &data) == Success && data) {
            if (actual != None && nitems > 0) {
                size_t cp = nitems < sizeof(prop_topo) - 1 ? (size_t)nitems : sizeof(prop_topo) - 1;
                memcpy(prop_topo, data, cp); prop_topo[cp] = '\0';
                has_prop_topo = true;
            }
            XFree(data);
        }
    }

    RROutput rr_internal_out = None;
    RRCrtc   rr_internal_crtc = None;
    RRMode   rr_internal_mode = None;
    int      rr_internal_x = 0, rr_internal_y = 0;
    Rotation rr_internal_rot = RR_Rotate_0;
    char     rr_internal_name[64] = {0};

    if (has_prop_topo) {
        char copy[512];
        snprintf(copy, sizeof(copy), "%s", prop_topo);
        char *sv = NULL;
        char first_en[64] = {0};
        for (char *tok = strtok_r(copy, ",", &sv); tok; tok = strtok_r(NULL, ",", &sv)) {
            char *col = strchr(tok, ':');
            int st = col ? atoi(col + 1) : 1;
            if (col) *col = '\0';
            if (st > 0) {
                enabled_cnt++;
                if (!first_en[0]) snprintf(first_en, sizeof(first_en), "%s", tok);
                if (!prop_internal[0] && is_internal_panel_x11(tok)) {
                    snprintf(prop_internal, sizeof(prop_internal), "%s", tok);
                }
            }
        }
        if (!prop_internal[0]) snprintf(prop_internal, sizeof(prop_internal), "%s", first_en);
    } else {
        int ev_b = 0, er_b = 0;
        if (XRRQueryExtension(g_app.dpy, &ev_b, &er_b)) {
            XRRScreenResources *sr = XRRGetScreenResourcesCurrent(g_app.dpy, root);
            if (sr) {
                for (int o = 0; o < sr->noutput; ++o) {
                    XRROutputInfo *oi = XRRGetOutputInfo(g_app.dpy, sr, sr->outputs[o]);
                    if (!oi) continue;
                    if (oi->connection == RR_Connected && oi->crtc != None) {
                        XRRCrtcInfo *ci = XRRGetCrtcInfo(g_app.dpy, sr, oi->crtc);
                        if (ci && ci->mode != None) {
                            enabled_cnt++;
                            bool pick = (rr_internal_out == None) ||
                                        (!is_internal_panel_x11(rr_internal_name) && is_internal_panel_x11(oi->name));
                            if (pick) {
                                rr_internal_out = sr->outputs[o];
                                rr_internal_crtc = oi->crtc;
                                rr_internal_mode = ci->mode;
                                rr_internal_x = ci->x;
                                rr_internal_y = ci->y;
                                rr_internal_rot = ci->rotation;
                                snprintf(rr_internal_name, sizeof(rr_internal_name), "%s",
                                         oi->name ? oi->name : "OUT-0");
                            }
                        }
                        if (ci) XRRFreeCrtcInfo(ci);
                    }
                    XRRFreeOutputInfo(oi);
                }
                XRRFreeScreenResources(sr);
            }
        }
        if (enabled_cnt == 0) enabled_cnt = 1;
    }

    const char *lid_act = g_app.model.power_policy.lid_action;
    if (strcmp(lid_act, "nothing") == 0) {
        char msg[256];
        snprintf(msg, sizeof(msg), "reason=lid-close action=none outputs=%d on_battery=%d",
                 enabled_cnt, on_battery ? 1 : 0);
        publish_x11_power_action(msg);
        return;
    }
    if (strcmp(lid_act, "lock") == 0) {
        trigger_x11_screen_lock();
        char msg[256];
        snprintf(msg, sizeof(msg), "reason=lid-close action=lock outputs=%d on_battery=%d",
                 enabled_cnt, on_battery ? 1 : 0);
        publish_x11_power_action(msg);
        return;
    }
    if (strcmp(lid_act, "suspend") == 0) {
        bool ok = ck_status_power_invoke_suspend();
        char msg[256];
        snprintf(msg, sizeof(msg), "reason=lid-close action=suspend dbus=%d outputs=%d on_battery=%d",
                 ok ? 1 : 0, enabled_cnt, on_battery ? 1 : 0);
        publish_x11_power_action(msg);
        return;
    }

    /* Default: "docked-clamshell" */
    if (enabled_cnt >= 2) {
        if (has_prop_topo && prop_internal[0]) {
            char copy[512], out_topo[512] = {0};
            snprintf(copy, sizeof(copy), "%s", prop_topo);
            char *sv = NULL;
            bool first = true;
            for (char *tok = strtok_r(copy, ",", &sv); tok; tok = strtok_r(NULL, ",", &sv)) {
                char *col = strchr(tok, ':');
                int st = col ? atoi(col + 1) : 1;
                if (col) *col = '\0';
                if (strcmp(tok, prop_internal) == 0) st = 0;
                size_t cur = strlen(out_topo);
                snprintf(out_topo + cur, sizeof(out_topo) - cur, "%s%s:%d",
                         first ? "" : ",", tok, st);
                first = false;
            }
            XChangeProperty(g_app.dpy, root, g_app.atom_x11_topology, g_app.atom_utf8, 8,
                            PropModeReplace, (const unsigned char *)out_topo, (int)strlen(out_topo));
            snprintf(g_app.x11_clamshell_output, sizeof(g_app.x11_clamshell_output), "%s", prop_internal);
            g_app.x11_clamshell_via_prop = true;
        } else if (rr_internal_crtc != None) {
            XRRScreenResources *sr = XRRGetScreenResourcesCurrent(g_app.dpy, root);
            if (sr) {
                XRRSetCrtcConfig(g_app.dpy, sr, rr_internal_crtc, CurrentTime,
                                 0, 0, None, RR_Rotate_0, NULL, 0);
                XRRFreeScreenResources(sr);
            }
            snprintf(g_app.x11_clamshell_output, sizeof(g_app.x11_clamshell_output), "%s", rr_internal_name);
            g_app.x11_clamshell_via_prop = false;
            g_app.x11_clamshell_rrout = rr_internal_out;
            g_app.x11_clamshell_crtc = rr_internal_crtc;
            g_app.x11_clamshell_mode = rr_internal_mode;
            g_app.x11_clamshell_x = rr_internal_x;
            g_app.x11_clamshell_y = rr_internal_y;
            g_app.x11_clamshell_rot = rr_internal_rot;
        }
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "reason=lid-close action=clamshell disabled_output=%s outputs=%d on_battery=%d",
                 g_app.x11_clamshell_output, enabled_cnt, on_battery ? 1 : 0);
        publish_x11_power_action(msg);
        return;
    }

    if (on_battery) {
        bool ok = ck_status_power_invoke_suspend();
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "reason=lid-close action=suspend dbus=%d outputs=%d on_battery=1",
                 ok ? 1 : 0, enabled_cnt);
        publish_x11_power_action(msg);
    } else {
        trigger_x11_screen_lock();
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "reason=lid-close action=lock outputs=%d on_battery=0", enabled_cnt);
        publish_x11_power_action(msg);
    }
}

static void check_x11_idle_suspend(int override_idle_sec) {
    if (!g_app.dpy || g_app.is_wayland_session || g_app.gauge_mode) return;
    ck_status_power_load_policy(&g_app.model.power_policy);
    bool on_battery = g_app.model.battery.present && !g_app.model.battery.ac_online;
    int limit_sec = on_battery ? g_app.model.power_policy.bat_suspend_sec
                               : g_app.model.power_policy.ac_suspend_sec;
    if (limit_sec <= 0) return;

    int idle_sec = override_idle_sec;
    if (idle_sec < 0) {
        int ev_b = 0, er_b = 0;
        if (XScreenSaverQueryExtension(g_app.dpy, &ev_b, &er_b)) {
            XScreenSaverInfo *ssi = XScreenSaverAllocInfo();
            if (ssi) {
                if (XScreenSaverQueryInfo(g_app.dpy, DefaultRootWindow(g_app.dpy), ssi)) {
                    idle_sec = (int)(ssi->idle / 1000UL);
                }
                XFree(ssi);
            }
        }
    }
    if (idle_sec < 0) return;

    if (override_idle_sec < 0 && idle_sec < limit_sec) {
        g_app.x11_idle_suspend_fired = false;
        return;
    }

    if (idle_sec >= limit_sec && (!g_app.x11_idle_suspend_fired || override_idle_sec >= 0)) {
        g_app.x11_idle_suspend_fired = true;
        bool ok = ck_status_power_invoke_suspend();
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "reason=idle action=suspend dbus=%d idle_sec=%d limit_sec=%d on_battery=%d",
                 ok ? 1 : 0, idle_sec, limit_sec, on_battery ? 1 : 0);
        publish_x11_power_action(msg);
    }
}

static void pwr_profile_radio_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    XmToggleButtonCallbackStruct *cbs = (XmToggleButtonCallbackStruct *)call_data;
    if (cbs && !cbs->set) {
        XmToggleButtonSetState(w, True, False);
        return;
    }
    const char *prof = (const char *)client_data;
    if (!prof) return;
    ck_status_power_set_profile(&g_app.model, prof);
    ck_status_hw_poll(&g_app.model);
    refresh_all_ui();
}

static void pwr_ac_suspend_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    g_app.model.power_policy.ac_suspend_sec = (int)(intptr_t)client_data;
    ck_status_power_save_policy(&g_app.model.power_policy);
    notify_wayland_power_policy_reload();
    publish_status_state();
}

static void pwr_bat_suspend_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    g_app.model.power_policy.bat_suspend_sec = (int)(intptr_t)client_data;
    ck_status_power_save_policy(&g_app.model.power_policy);
    notify_wayland_power_policy_reload();
    publish_status_state();
}

static void pwr_lid_action_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)call_data;
    const char *act = (const char *)client_data;
    if (!act) return;
    snprintf(g_app.model.power_policy.lid_action,
             sizeof(g_app.model.power_policy.lid_action), "%s", act);
    ck_status_power_save_policy(&g_app.model.power_policy);
    notify_wayland_power_policy_reload();
    publish_status_state();
}

static void handle_status_ipc(const char *cmd) {
    if (!cmd || !cmd[0]) return;
    if (strncmp(cmd, "tab:", 4) == 0) {
        switch_to_tab(parse_tab_arg(cmd + 4));
        refresh_all_ui();
    } else if (strcmp(cmd, "poll") == 0) {
        ck_status_dbus_step();
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    } else if (strncmp(cmd, "wifi-select-connect:", 20) == 0) {
        int idx = atoi(cmd + 20);
        if (idx >= 0 && idx < g_app.model.net.ap_count) {
            g_app.selected_ap_idx = idx;
            connect_selected_wifi_cb(NULL, NULL, NULL);
        }
    } else if (strncmp(cmd, "wifi-dlg-submit-psk:", 20) == 0) {
        if (g_app.wifi_dlg_open) {
            masked_field_set_value(&g_app.wifi_psk_mf, cmd + 20);
            cb_wifi_dlg_connect(NULL, NULL, NULL);
        }
    } else if (strncmp(cmd, "wifi-dlg-submit-eap:", 20) == 0) {
        /* Format: eap:phase2:identity:password */
        if (g_app.wifi_dlg_open) {
            char buf[1025];
            snprintf(buf, sizeof(buf), "%s", cmd + 20);
            char *sv = NULL;
            char *eap = strtok_r(buf, ":", &sv);
            char *p2 = strtok_r(NULL, ":", &sv);
            char *id = strtok_r(NULL, ":", &sv);
            char *pw = strtok_r(NULL, "", &sv);
            if (eap && strcasecmp(eap, "ttls") == 0) cb_wifi_eap_radio(g_app.wifi_eap_ttls_tb, (XtPointer)1, NULL);
            else cb_wifi_eap_radio(g_app.wifi_eap_peap_tb, (XtPointer)0, NULL);
            if (p2 && strcasecmp(p2, "pap") == 0) cb_wifi_p2_radio(g_app.wifi_p2_pap_tb, (XtPointer)1, NULL);
            else cb_wifi_p2_radio(g_app.wifi_p2_mschap_tb, (XtPointer)0, NULL);
            if (id && g_app.wifi_ident_tf) XmTextFieldSetString(g_app.wifi_ident_tf, id);
            if (pw) masked_field_set_value(&g_app.wifi_eap_pass_mf, pw);
            cb_wifi_dlg_connect(NULL, NULL, NULL);
        }
    } else if (strncmp(cmd, "vpn-connect:", 12) == 0) {
        int idx = atoi(cmd + 12);
        if (idx >= 0 && idx < g_app.model.net.vpn_count) {
            g_app.selected_vpn_idx = idx;
            vpn_action_cb(NULL, (XtPointer)1, NULL);
        }
    } else if (strncmp(cmd, "vpn-disconnect:", 15) == 0) {
        int idx = atoi(cmd + 15);
        if (idx >= 0 && idx < g_app.model.net.vpn_count) {
            g_app.selected_vpn_idx = idx;
            vpn_action_cb(NULL, (XtPointer)0, NULL);
        }
    } else if (strncmp(cmd, "secret-submit:", 14) == 0) {
        if (g_app.secret_dlg_open) {
            masked_field_set_value(&g_app.secret_mf, cmd + 14);
            cb_secret_submit(NULL, NULL, NULL);
        }
    } else if (strcmp(cmd, "secret-cancel") == 0) {
        if (g_app.secret_dlg_open) cb_secret_cancel(NULL, NULL, NULL);
    } else if (strncmp(cmd, "bt-scan:", 8) == 0) {
        ck_status_bt_set_discovery(&g_app.model, atoi(cmd + 8) != 0);
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    } else if (strncmp(cmd, "bt-pair:", 8) == 0) {
        int idx = atoi(cmd + 8);
        if (idx >= 0 && idx < g_app.model.bt.device_count) {
            g_app.selected_bt_idx = idx;
            bt_pair_action_cb(NULL, NULL, NULL);
        }
    } else if (strncmp(cmd, "bt-trust:", 9) == 0) {
        int idx = atoi(cmd + 9);
        if (idx >= 0 && idx < g_app.model.bt.device_count) {
            g_app.selected_bt_idx = idx;
            bt_trust_toggle_cb(NULL, NULL, NULL);
        }
    } else if (strncmp(cmd, "bt-forget:", 10) == 0) {
        int idx = atoi(cmd + 10);
        if (idx >= 0 && idx < g_app.model.bt.device_count) {
            g_app.selected_bt_idx = idx;
            bt_forget_action_cb(NULL, NULL, NULL);
        }
    } else if (strncmp(cmd, "bt-agent-accept", 15) == 0) {
        if (g_app.bt_dlg_open) {
            if (cmd[15] == ':' && g_app.bt_dlg_pin_tf) {
                XmTextFieldSetString(g_app.bt_dlg_pin_tf, (char *)(cmd + 16));
            }
            cb_bt_agent_accept(NULL, NULL, NULL);
        }
    } else if (strcmp(cmd, "bt-agent-reject") == 0) {
        if (g_app.bt_dlg_open) cb_bt_agent_reject(NULL, NULL, NULL);
    } else if (strncmp(cmd, "mpris:", 6) == 0) {
        ck_status_mpris_action(&g_app.model.mpris, cmd + 6);
        usleep(50000);
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    } else if (strcmp(cmd, "toggle-media-popup") == 0) {
        toggle_media_popup_cb(NULL, NULL, NULL);
    } else if (strcmp(cmd, "show-media-popup") == 0) {
        show_media_popup();
    } else if (strcmp(cmd, "hide-media-popup") == 0) {
        hide_media_popup();
    } else if (strncmp(cmd, "invoke-notif-action:", 20) == 0) {
        char buf[192];
        snprintf(buf, sizeof(buf), "%.191s", cmd + 20);
        char *colon = strchr(buf, ':');
        if (colon && colon[1]) {
            *colon = '\0';
            uint32_t nid = (uint32_t)strtoul(buf, NULL, 10);
            const char *akey = colon + 1;
            if (nid > 0 && akey[0]) {
                if (g_app.toast_notif_id == nid) {
                    if (g_app.toast_timer) { XtRemoveTimeOut(g_app.toast_timer); g_app.toast_timer = 0; }
                    g_app.toast_notif_id = 0;
                    if (g_app.toast_shell) XtPopdown(g_app.toast_shell);
                }
                ck_status_dbus_invoke_action(&g_app.model, nid, akey);
                refresh_all_ui();
            }
        }
    } else if (strncmp(cmd, "set-power-profile:", 18) == 0) {
        ck_status_power_set_profile(&g_app.model, cmd + 18);
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    } else if (strncmp(cmd, "set-power-policy:", 17) == 0) {
        char buf[256];
        snprintf(buf, sizeof(buf), "%.255s", cmd + 17);
        char *sv = NULL;
        char *ac_s = strtok_r(buf, ":", &sv);
        char *bat_s = strtok_r(NULL, ":", &sv);
        char *lid_s = strtok_r(NULL, ":", &sv);
        if (ac_s) g_app.model.power_policy.ac_suspend_sec = atoi(ac_s);
        if (bat_s) g_app.model.power_policy.bat_suspend_sec = atoi(bat_s);
        if (lid_s && lid_s[0]) {
            snprintf(g_app.model.power_policy.lid_action,
                     sizeof(g_app.model.power_policy.lid_action), "%s", lid_s);
        }
        ck_status_power_save_policy(&g_app.model.power_policy);
        notify_wayland_power_policy_reload();
        ck_status_hw_poll(&g_app.model);
        refresh_all_ui();
    } else if (strncmp(cmd, "simulate-lid:", 13) == 0) {
        bool closed = (strcasecmp(cmd + 13, "closed") == 0 || strcmp(cmd + 13, "1") == 0);
        if (g_app.is_wayland_session) {
            if (!g_app.atom_wm_request) g_app.atom_wm_request = XInternAtom(g_app.dpy, "_DT_WM_REQUEST", False);
            if (!g_app.atom_utf8) g_app.atom_utf8 = XInternAtom(g_app.dpy, "UTF8_STRING", False);
            char req[64];
            snprintf(req, sizeof(req), "f.simulate_lid %s", closed ? "closed" : "open");
            XChangeProperty(g_app.dpy, DefaultRootWindow(g_app.dpy),
                            g_app.atom_wm_request, g_app.atom_utf8, 8, PropModeReplace,
                            (const unsigned char *)req, (int)strlen(req));
            XFlush(g_app.dpy);
        } else {
            handle_x11_lid_transition(closed);
        }
    } else if (strncmp(cmd, "check-idle-suspend:", 19) == 0) {
        int sec = atoi(cmd + 19);
        if (g_app.is_wayland_session) {
            if (!g_app.atom_wm_request) g_app.atom_wm_request = XInternAtom(g_app.dpy, "_DT_WM_REQUEST", False);
            if (!g_app.atom_utf8) g_app.atom_utf8 = XInternAtom(g_app.dpy, "UTF8_STRING", False);
            char req[64];
            snprintf(req, sizeof(req), "f.check_idle_suspend %d", sec);
            XChangeProperty(g_app.dpy, DefaultRootWindow(g_app.dpy),
                            g_app.atom_wm_request, g_app.atom_utf8, 8, PropModeReplace,
                            (const unsigned char *)req, (int)strlen(req));
            XFlush(g_app.dpy);
        } else {
            check_x11_idle_suspend(sec);
        }
    } else if (strcmp(cmd, "apply-x11-ergonomics") == 0) {
        apply_x11_display_ergonomics(true);
    }
}

static void status_prop_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)client_data; (void)cont;
    if (!ev || ev->type != PropertyNotify || !g_app.dpy) return;
    if (!g_app.atom_ipc) g_app.atom_ipc = XInternAtom(g_app.dpy, "_CK_STATUS_IPC", False);
    if (ev->xproperty.atom != g_app.atom_ipc || ev->xproperty.state != PropertyNewValue) return;

    Atom actual = None;
    int fmt = 0;
    unsigned long nitems = 0, rem = 0;
    unsigned char *data = NULL;
    if (XGetWindowProperty(g_app.dpy, XtWindow(w), g_app.atom_ipc, 0, 1024, True, AnyPropertyType,
                           &actual, &fmt, &nitems, &rem, &data) == Success && data) {
        if (nitems > 0) {
            char cmd[1025];
            size_t cp = nitems < sizeof(cmd) - 1 ? (size_t)nitems : sizeof(cmd) - 1;
            memcpy(cmd, data, cp);
            cmd[cp] = '\0';
            handle_status_ipc(cmd);
        }
        XFree(data);
    }
}

static void dbus_fd_input_cb(XtPointer client_data, int *source, XtInputId *id) {
    (void)client_data; (void)source; (void)id;
    ck_status_dbus_step();
}

static void periodic_timer_cb(XtPointer client_data, XtIntervalId *id) {
    (void)client_data; (void)id;
    ck_status_dbus_step();
    ck_status_hw_poll(&g_app.model);
    if (!g_app.gauge_mode && !g_app.is_wayland_session) {
        apply_x11_display_ergonomics(false);
        if (g_app.model.upower_lid_present) {
            if (!g_app.x11_lid_initialized) {
                g_app.x11_lid_initialized = true;
                g_app.x11_lid_closed = g_app.model.upower_lid_closed;
            } else if (g_app.model.upower_lid_closed != g_app.x11_lid_closed) {
                handle_x11_lid_transition(g_app.model.upower_lid_closed);
            }
        }
        check_x11_idle_suspend(-1);
    }
    refresh_all_ui();
    XtAppAddTimeOut(g_app.app_ctx, 3000UL, periodic_timer_cb, NULL);
}

/* -------------------------------------------------------------------------
 * Gauge Mode Input Handling
 * ------------------------------------------------------------------------- */
static void launch_status_tab(const char *tab) {
    if (fork() == 0) {
        execlp("ck-status", "ck-status", "--tab", tab, (char *)NULL);
        _exit(127);
    }
}

static void unpin_self_cb(Widget w, XtPointer client_data, XtPointer call_data) {
    (void)w; (void)client_data; (void)call_data;
    set_gauge_pinned_in_fp(false);
    XtAppSetExitFlag(g_app.app_ctx);
}

static void gauge_button_eh(Widget w, XtPointer client_data, XEvent *ev, Boolean *cont) {
    (void)client_data; (void)cont;
    if (!ev || ev->type != ButtonPress) return;
    if (ev->xbutton.button == Button2) {
        toggle_media_popup_cb(NULL, NULL, NULL);
        return;
    }
    if (ev->xbutton.button == Button3) {
        if (g_app.gauge_popup) {
            XmMenuPosition(g_app.gauge_popup, &ev->xbutton);
            XtManageChild(g_app.gauge_popup);
        }
        return;
    }
    if (ev->xbutton.button == Button1) {
        Dimension ww = 54, wh = 48;
        XtVaGetValues(w, XmNwidth, &ww, XmNheight, &wh, NULL);
        if (ev->xbutton.y >= (int)wh / 2) launch_status_tab("power");
        else if (ev->xbutton.x < (int)ww / 2) launch_status_tab("network");
        else if (ev->xbutton.x < ((int)ww * 3) / 4) launch_status_tab("bluetooth");
        else launch_status_tab("notifications");
    }
}

static void build_gauge_ui(void) {
    Widget form = XtVaCreateManagedWidget(
        "gaugeForm", xmFormWidgetClass, g_app.toplevel,
        XmNwidth, 74, XmNheight, 54, NULL
    );
    g_app.gauge_canvas = XtVaCreateManagedWidget(
        "gaugeCanvas", xmDrawingAreaWidgetClass, form,
        XmNtopAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNwidth, 74, XmNheight, 54, NULL
    );
    XtAddCallback(g_app.gauge_canvas, XmNexposeCallback, draw_gauge_cb, NULL);
    XtAddCallback(g_app.gauge_canvas, XmNresizeCallback, draw_gauge_cb, NULL);
    XtAddEventHandler(g_app.gauge_canvas, ButtonPressMask, False, gauge_button_eh, NULL);

    g_app.gauge_popup = XmCreatePopupMenu(g_app.gauge_canvas, "gaugePopup", NULL, 0);
    XmString xmp = XmStringCreateLocalized("Media Transport Popup");
    Widget bmp = XtVaCreateManagedWidget("gpMediaPopup", xmPushButtonGadgetClass, g_app.gauge_popup,
                                         XmNlabelString, xmp, NULL);
    XmStringFree(xmp);
    XtAddCallback(bmp, XmNactivateCallback, toggle_media_popup_cb, NULL);
    XtVaCreateManagedWidget("gpMediaSep", xmSeparatorGadgetClass, g_app.gauge_popup, NULL);
    struct { const char *lbl; const char *cmd; } items[] = {
        {"Open System Status", "ck-status --tab overview"},
        {"Notifications & Tray", "ck-status --tab notifications"},
        {"Power & Battery", "ck-status --tab power"},
        {"Network & Wi-Fi", "ck-status --tab network"},
        {"Bluetooth", "ck-status --tab bluetooth"},
        {"Audio Mixer", "ck-mixer"},
    };
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); ++i) {
        XmString xs = XmStringCreateLocalized((char *)items[i].lbl);
        Widget b = XtVaCreateManagedWidget("gpItem", xmPushButtonGadgetClass, g_app.gauge_popup, XmNlabelString, xs, NULL);
        XmStringFree(xs);
        XtAddCallback(b, XmNactivateCallback, spawn_cmd_cb, (XtPointer)items[i].cmd);
    }
    XtVaCreateManagedWidget("gpSep", xmSeparatorGadgetClass, g_app.gauge_popup, NULL);
    XmString xun = XmStringCreateLocalized("Remove Gauge from Main Panel");
    Widget bun = XtVaCreateManagedWidget("gpUnpin", xmPushButtonGadgetClass, g_app.gauge_popup, XmNlabelString, xun, NULL);
    XmStringFree(xun);
    XtAddCallback(bun, XmNactivateCallback, unpin_self_cb, NULL);
}

/* -------------------------------------------------------------------------
 * Build Full Motif Workstation & Laptop Status Console
 * ------------------------------------------------------------------------- */
static Widget add_menu_item(Widget menu, const char *label, XtCallbackProc cb, XtPointer data) {
    XmString xs = XmStringCreateLocalized((char *)label);
    Widget btn = XtVaCreateManagedWidget("menuBtn", xmPushButtonGadgetClass, menu, XmNlabelString, xs, NULL);
    XmStringFree(xs);
    if (cb) XtAddCallback(btn, XmNactivateCallback, cb, data);
    return btn;
}

static Widget make_push_btn(Widget parent, const char *name, const char *label, XtCallbackProc cb, XtPointer data) {
    XmString xs = XmStringCreateLocalized((char *)label);
    Widget b = XtVaCreateManagedWidget((char *)name, xmPushButtonWidgetClass, parent, XmNlabelString, xs, NULL);
    XmStringFree(xs);
    if (cb) XtAddCallback(b, XmNactivateCallback, cb, data);
    return b;
}

static void build_console_ui(void) {
    g_app.main_win = XtVaCreateManagedWidget("mainWin", xmMainWindowWidgetClass, g_app.toplevel, NULL);

    Widget mbar = XmCreateMenuBar(g_app.main_win, "menuBar", NULL, 0);
    XtManageChild(mbar);

    Widget file_pd = XmCreatePulldownMenu(mbar, "filePD", NULL, 0);
    XtVaCreateManagedWidget("File", xmCascadeButtonWidgetClass, mbar, XmNsubMenuId, file_pd, NULL);
    add_menu_item(file_pd, "Refresh Now", refresh_now_cb, NULL);
    add_menu_item(file_pd, "Send Test Notification", send_test_notif_cb, NULL);
    XtVaCreateManagedWidget("sep1", xmSeparatorGadgetClass, file_pd, NULL);
    add_menu_item(file_pd, "Hide to Background Service", hide_window_cb, NULL);
    add_menu_item(file_pd, "Exit", quit_app_cb, NULL);

    Widget panel_pd = XmCreatePulldownMenu(mbar, "panelPD", NULL, 0);
    XtVaCreateManagedWidget("Panel", xmCascadeButtonWidgetClass, mbar, XmNsubMenuId, panel_pd, NULL);
    add_menu_item(panel_pd, "Media Transport Popup", toggle_media_popup_cb, NULL);
    XtVaCreateManagedWidget("panelMediaSep", xmSeparatorGadgetClass, panel_pd, NULL);
    add_menu_item(panel_pd, "Clear Unread Switch Lamp", mark_read_cb, NULL);
    add_menu_item(panel_pd, "Audio Mixer (ck-mixer)", spawn_cmd_cb, (XtPointer)"ck-mixer");
    add_menu_item(panel_pd, "Microphone & Input Level (ck-mixer)", spawn_cmd_cb, (XtPointer)"ck-mixer --tab inputs");
    add_menu_item(panel_pd, "Display & Monitors (dtstyle)", spawn_cmd_cb, (XtPointer)"dtstyle");
    add_menu_item(panel_pd, "System Administration (ck-admin)", spawn_cmd_cb, (XtPointer)"ck-admin");

    Widget help_pd = XmCreatePulldownMenu(mbar, "helpPD", NULL, 0);
    Widget help_cas = XtVaCreateManagedWidget("Help", xmCascadeButtonWidgetClass, mbar, XmNsubMenuId, help_pd, NULL);
    XtVaSetValues(mbar, XmNmenuHelpWidget, help_cas, NULL);
    add_menu_item(help_pd, "About System Status...", about_cb, NULL);

    double sc = ck_dpi_get_widget_scale(g_app.toplevel);
    Dimension init_w = ck_dpi_scale_dim(780, sc);
    Dimension init_h = ck_dpi_scale_dim(540, sc);
    int max_w = DisplayWidth(g_app.dpy, g_app.screen_num) - 64;
    int max_h = DisplayHeight(g_app.dpy, g_app.screen_num) - 96;
    if (max_w > 400 && (int)init_w > max_w) init_w = (Dimension)max_w;
    if (max_h > 300 && (int)init_h > max_h) init_h = (Dimension)max_h;

    Widget work = XtVaCreateManagedWidget(
        "workForm", xmFormWidgetClass, g_app.main_win,
        XmNwidth, init_w,
        XmNheight, init_h,
        NULL
    );
    g_app.work_form = work;
    XtVaSetValues(g_app.main_win, XmNmenuBar, mbar, XmNworkWindow, work, NULL);

    Widget hdr_frame = XtVaCreateManagedWidget(
        "hdrFrame", xmFrameWidgetClass, work,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNtopOffset, ck_dpi_scale_px(8, sc),
        XmNleftOffset, ck_dpi_scale_px(10, sc),
        XmNrightOffset, ck_dpi_scale_px(10, sc),
        XmNshadowType, XmSHADOW_OUT,
        NULL
    );
    g_app.header_canvas = XtVaCreateManagedWidget("headerCanvas", xmDrawingAreaWidgetClass, hdr_frame,
                                                  XmNheight, ck_dpi_scale_dim(58, sc), NULL);
    XtAddCallback(g_app.header_canvas, XmNexposeCallback, draw_header_strip_cb, NULL);
    XtAddCallback(g_app.header_canvas, XmNresizeCallback, draw_header_strip_cb, NULL);
    XtAddEventHandler(g_app.header_canvas, ButtonPressMask, False, header_strip_click_eh, NULL);

    Widget tab_rc = XtVaCreateManagedWidget(
        "tabBar", xmRowColumnWidgetClass, work,
        XmNorientation, XmHORIZONTAL,
        XmNpacking, XmPACK_TIGHT,
        XmNspacing, ck_dpi_scale_dim(4, sc),
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, hdr_frame,
        XmNtopOffset, ck_dpi_scale_px(8, sc),
        XmNleftAttachment, XmATTACH_FORM,
        XmNleftOffset, ck_dpi_scale_px(10, sc),
        NULL
    );
    g_app.tab_rc = tab_rc;
    const char *tab_names[CK_TAB_COUNT] = {
        "Overview", "Notifications & Tray", "Power & Battery", "Network & Wi-Fi", "Bluetooth"
    };
    for (int i = 0; i < CK_TAB_COUNT; ++i) {
        XmString xs = XmStringCreateLocalized((char *)tab_names[i]);
        g_app.tab_buttons[i] = XtVaCreateManagedWidget(
            "tabToggle", xmToggleButtonWidgetClass, tab_rc,
            XmNlabelString, xs,
            XmNindicatorOn, False,
            XmNshadowThickness, 2,
            XmNmarginWidth, 8,
            XmNmarginHeight, 4,
            NULL
        );
        XmStringFree(xs);
        XtAddCallback(g_app.tab_buttons[i], XmNvalueChangedCallback, tab_btn_cb, (XtPointer)(intptr_t)i);
    }

    Widget page_frame = XtVaCreateManagedWidget(
        "pageFrame", xmFrameWidgetClass, work,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, tab_rc,
        XmNtopOffset, 6,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNbottomOffset, 10,
        XmNleftAttachment, XmATTACH_FORM,
        XmNleftOffset, 10,
        XmNrightAttachment, XmATTACH_FORM,
        XmNrightOffset, 10,
        XmNshadowType, XmSHADOW_ETCHED_IN,
        NULL
    );
    Widget deck = XtVaCreateManagedWidget("pageDeck", xmFormWidgetClass, page_frame, NULL);

    for (int i = 0; i < CK_TAB_COUNT; ++i) {
        g_app.tab_pages[i] = XtVaCreateWidget(
            "tabPage", xmFormWidgetClass, deck,
            XmNtopAttachment, XmATTACH_FORM,
            XmNbottomAttachment, XmATTACH_FORM,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            XmNmarginWidth, 12,
            XmNmarginHeight, 10,
            NULL
        );
    }

    /* --- Page 0: Overview + Media/Audio Quick Controls --- */
    Widget p0 = g_app.tab_pages[CK_TAB_OVERVIEW];
    g_app.ov_summary_lbl = XtVaCreateManagedWidget(
        "ovSummary", xmLabelWidgetClass, p0,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    Widget ov_sep_m = XtVaCreateManagedWidget(
        "ovSepM", xmSeparatorGadgetClass, p0,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.ov_summary_lbl, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );

    g_app.ov_media_lbl = XtVaCreateManagedWidget(
        "ovMediaLbl", xmLabelWidgetClass, p0,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, ov_sep_m, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    Widget media_rc = XtVaCreateManagedWidget(
        "ovMediaRow", xmRowColumnWidgetClass, p0,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_TIGHT, XmNspacing, 6,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.ov_media_lbl, XmNtopOffset, 6,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    g_app.ov_mpris_prev_btn = make_push_btn(media_rc, "mprisPrev", "|<< Prev", mpris_btn_cb, (XtPointer)"Previous");
    g_app.ov_mpris_play_btn = make_push_btn(media_rc, "mprisPlay", "Play / Pause", mpris_btn_cb, (XtPointer)"PlayPause");
    g_app.ov_mpris_next_btn = make_push_btn(media_rc, "mprisNext", "Next >>|", mpris_btn_cb, (XtPointer)"Next");
    make_push_btn(media_rc, "ovMixerBtn", "Audio & Mic Mixer...", spawn_cmd_cb, (XtPointer)"ck-mixer");

    Widget ov_sep = XtVaCreateManagedWidget(
        "ovSep", xmSeparatorGadgetClass, p0,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, media_rc, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        NULL
    );
    XmString x_pin = XmStringCreateLocalized("Pin Live 4-Quadrant Status Gauge in Main Front Panel (~/.dt/types)");
    g_app.ov_pin_toggle = XtVaCreateManagedWidget(
        "ovPin", xmToggleButtonWidgetClass, p0,
        XmNlabelString, x_pin,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, ov_sep, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    XmStringFree(x_pin);
    XtAddCallback(g_app.ov_pin_toggle, XmNvalueChangedCallback, toggle_pin_gauge_cb, NULL);

    XmString x_dnd = XmStringCreateLocalized("Do Not Disturb (suppress non-critical popup banners)");
    g_app.ov_dnd_toggle = XtVaCreateManagedWidget(
        "ovDnd", xmToggleButtonWidgetClass, p0,
        XmNlabelString, x_dnd,
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.ov_pin_toggle, XmNtopOffset, 4,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    XmStringFree(x_dnd);
    XtAddCallback(g_app.ov_dnd_toggle, XmNvalueChangedCallback, toggle_dnd_cb, NULL);

    Widget radio_row = XtVaCreateManagedWidget(
        "ovRadioRow", xmRowColumnWidgetClass, p0,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_TIGHT, XmNspacing, 12,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.ov_dnd_toggle, XmNtopOffset, 4,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    XmString x_wf = XmStringCreateLocalized("Enable Wi-Fi Radio");
    g_app.ov_wifi_toggle = XtVaCreateManagedWidget("ovWifi", xmToggleButtonWidgetClass, radio_row, XmNlabelString, x_wf, NULL);
    XmStringFree(x_wf);
    XtAddCallback(g_app.ov_wifi_toggle, XmNvalueChangedCallback, toggle_wifi_cb, NULL);

    XmString x_bt = XmStringCreateLocalized("Enable Bluetooth Adapter");
    g_app.ov_bt_toggle = XtVaCreateManagedWidget("ovBt", xmToggleButtonWidgetClass, radio_row, XmNlabelString, x_bt, NULL);
    XmStringFree(x_bt);
    XtAddCallback(g_app.ov_bt_toggle, XmNvalueChangedCallback, toggle_bt_cb, NULL);

    Widget ov_act_rc = XtVaCreateManagedWidget(
        "ovActRow", xmRowColumnWidgetClass, p0,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_TIGHT, XmNspacing, 8,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, radio_row, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        NULL
    );
    make_push_btn(ov_act_rc, "bSwUpd", "Software & Security Updates...", open_software_updates_cb, NULL);
    make_push_btn(ov_act_rc, "bQuickLaunch", "Quick Launch Apps (Super)...", open_quick_launch_cb, NULL);

    /* --- Page 1: Notifications & StatusNotifier Tray --- */
    Widget p1 = g_app.tab_pages[CK_TAB_NOTIFICATIONS];
    Widget sni_hdr = XtVaCreateManagedWidget("sniHdr", xmLabelWidgetClass, p1,
                                             XmNtopAttachment, XmATTACH_FORM,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             XmNalignment, XmALIGNMENT_BEGINNING, NULL);
    set_label_text(sni_hdr, "Active Background System Tray (StatusNotifierWatcher):");
    Widget sni_frame = XtVaCreateManagedWidget(
        "sniFrame", xmFrameWidgetClass, p1,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, sni_hdr, XmNtopOffset, 4,
        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
        XmNshadowType, XmSHADOW_IN, NULL
    );
    g_app.sni_strip_rc = XtVaCreateManagedWidget(
        "sniStrip", xmRowColumnWidgetClass, sni_frame,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_TIGHT,
        XmNspacing, 6, XmNmarginHeight, 6, XmNmarginWidth, 8, NULL
    );
    g_app.sni_empty_lbl = XtVaCreateManagedWidget("sniEmpty", xmLabelWidgetClass, g_app.sni_strip_rc, NULL);
    set_label_text(g_app.sni_empty_lbl, "(No background tray apps currently registered)");

    g_app.notif_count_lbl = XtVaCreateManagedWidget(
        "notifCnt", xmLabelWidgetClass, p1,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, sni_frame, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    Widget nbtn_rc = XtVaCreateManagedWidget(
        "nbtnRC", xmRowColumnWidgetClass, p1,
        XmNorientation, XmHORIZONTAL, XmNspacing, 6,
        XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, NULL
    );
    XmString x_nd = XmStringCreateLocalized("Do Not Disturb");
    g_app.notif_dnd_toggle = XtVaCreateManagedWidget("nDnd", xmToggleButtonWidgetClass, nbtn_rc, XmNlabelString, x_nd, NULL);
    XmStringFree(x_nd);
    XtAddCallback(g_app.notif_dnd_toggle, XmNvalueChangedCallback, toggle_dnd_cb, NULL);
    make_push_btn(nbtn_rc, "bMr", "Mark All Read", mark_read_cb, NULL);
    make_push_btn(nbtn_rc, "bCl", "Clear History", clear_notifs_cb, NULL);
    for (int i = 0; i < CK_STATUS_MAX_NOTIF_ACTIONS; ++i) {
        char aname[32];
        snprintf(aname, sizeof(aname), "nAct%d", i);
        g_app.notif_action_btns[i] = XtVaCreateWidget(
            aname, xmPushButtonWidgetClass, nbtn_rc, NULL);
        XtAddCallback(g_app.notif_action_btns[i], XmNactivateCallback,
                      notif_action_btn_cb, (XtPointer)(intptr_t)i);
    }

    g_app.notif_list = XmCreateScrolledList(p1, "notifList", NULL, 0);
    XtAddCallback(g_app.notif_list, XmNbrowseSelectionCallback, notif_select_cb, NULL);
    XtAddCallback(g_app.notif_list, XmNsingleSelectionCallback, notif_select_cb, NULL);
    XtVaSetValues(XtParent(g_app.notif_list),
                  XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.notif_count_lbl, XmNtopOffset, 4,
                  XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, nbtn_rc, XmNbottomOffset, 6,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    XtManageChild(g_app.notif_list);

    /* --- Page 2: Power & Battery --- */
    Widget p2 = g_app.tab_pages[CK_TAB_POWER];
    g_app.pwr_canvas = XtVaCreateManagedWidget(
        "pwrCanvas", xmDrawingAreaWidgetClass, p2,
        XmNtopAttachment, XmATTACH_FORM,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNheight, ck_dpi_scale_dim(60, sc), NULL
    );
    XtAddCallback(g_app.pwr_canvas, XmNexposeCallback, draw_power_gauge_cb, NULL);
    XtAddCallback(g_app.pwr_canvas, XmNresizeCallback, draw_power_gauge_cb, NULL);
    g_app.pwr_detail_lbl = XtVaCreateManagedWidget(
        "pwrDetail", xmLabelWidgetClass, p2,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.pwr_canvas, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM, XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );

    Widget pwr_pol_frame = XtVaCreateManagedWidget(
        "pwrPolicyFrame", xmFrameWidgetClass, p2,
        XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.pwr_detail_lbl, XmNtopOffset, 8,
        XmNleftAttachment, XmATTACH_FORM,
        XmNrightAttachment, XmATTACH_FORM,
        XmNbottomAttachment, XmATTACH_FORM,
        XmNshadowType, XmSHADOW_ETCHED_IN, NULL
    );
    XtVaCreateManagedWidget(
        "pwrPolicyTitle", xmLabelWidgetClass, pwr_pol_frame,
        XmNchildType, XmFRAME_TITLE_CHILD,
        XmNlabelString, XmStringCreateLocalized("Power Profile, Idle Auto-Suspend & Laptop Lid Policy"),
        NULL
    );
    Widget pwr_pol_rc = XtVaCreateManagedWidget(
        "pwrPolicyRC", xmRowColumnWidgetClass, pwr_pol_frame,
        XmNorientation, XmVERTICAL,
        XmNspacing, 6,
        XmNmarginWidth, 10,
        XmNmarginHeight, 8,
        NULL
    );

    /* Power Profile segmented/radio selector */
    Widget prof_row = XtVaCreateManagedWidget(
        "pwrProfRow", xmRowColumnWidgetClass, pwr_pol_rc,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_TIGHT, XmNspacing, 8, NULL
    );
    XtVaCreateManagedWidget(
        "pwrProfLbl", xmLabelWidgetClass, prof_row,
        XmNlabelString, XmStringCreateLocalized("Power Profile:   "), NULL
    );
    static const char *prof_labels[3] = {"Power Saver", "Balanced", "Performance"};
    static const char *prof_ids[3]    = {"power-saver", "balanced", "performance"};
    for (int i = 0; i < 3; ++i) {
        XmString xs = XmStringCreateLocalized((char *)prof_labels[i]);
        g_app.pwr_prof_btns[i] = XtVaCreateManagedWidget(
            "pwrProfBtn", xmToggleButtonWidgetClass, prof_row,
            XmNlabelString, xs,
            XmNindicatorType, XmONE_OF_MANY,
            NULL
        );
        XmStringFree(xs);
        XtAddCallback(g_app.pwr_prof_btns[i], XmNvalueChangedCallback,
                      pwr_profile_radio_cb, (XtPointer)prof_ids[i]);
    }

    /* Idle Auto-Suspend (AC + Battery) */
    Widget idle_row = XtVaCreateManagedWidget(
        "pwrIdleRow", xmRowColumnWidgetClass, pwr_pol_rc,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_TIGHT, XmNspacing, 12, NULL
    );
    Widget ac_pd = XmCreatePulldownMenu(idle_row, "pwrAcPD", NULL, 0);
    static const struct { const char *lbl; int sec; } ac_opts[4] = {
        {"Never", 0}, {"15 min", 900}, {"30 min", 1800}, {"60 min", 3600}
    };
    for (int i = 0; i < 4; ++i) {
        XmString xs = XmStringCreateLocalized((char *)ac_opts[i].lbl);
        g_app.pwr_ac_items[i] = XtVaCreateManagedWidget(
            "pwrAcItem", xmPushButtonWidgetClass, ac_pd,
            XmNlabelString, xs, XmNmarginHeight, 3, NULL
        );
        XmStringFree(xs);
        XtAddCallback(g_app.pwr_ac_items[i], XmNactivateCallback,
                      pwr_ac_suspend_cb, (XtPointer)(intptr_t)ac_opts[i].sec);
    }
    {
        Arg oa[4]; int on = 0;
        XmString xl = XmStringCreateLocalized("Auto-Suspend (AC):");
        XtSetArg(oa[on], XmNlabelString, xl); on++;
        XtSetArg(oa[on], XmNsubMenuId, ac_pd); on++;
        g_app.pwr_ac_opt = XmCreateOptionMenu(idle_row, "pwrAcOpt", oa, on);
        Widget ob = XmOptionButtonGadget(g_app.pwr_ac_opt);
        if (ob) XtVaSetValues(ob, XmNmarginHeight, 3, XmNmarginTop, 2, XmNmarginBottom, 2, NULL);
        XtManageChild(g_app.pwr_ac_opt);
        XmStringFree(xl);
    }

    Widget bat_pd = XmCreatePulldownMenu(idle_row, "pwrBatPD", NULL, 0);
    static const struct { const char *lbl; int sec; } bat_opts[5] = {
        {"Never", 0}, {"5 min", 300}, {"10 min", 600}, {"15 min", 900}, {"30 min", 1800}
    };
    for (int i = 0; i < 5; ++i) {
        XmString xs = XmStringCreateLocalized((char *)bat_opts[i].lbl);
        g_app.pwr_bat_items[i] = XtVaCreateManagedWidget(
            "pwrBatItem", xmPushButtonWidgetClass, bat_pd,
            XmNlabelString, xs, XmNmarginHeight, 3, NULL
        );
        XmStringFree(xs);
        XtAddCallback(g_app.pwr_bat_items[i], XmNactivateCallback,
                      pwr_bat_suspend_cb, (XtPointer)(intptr_t)bat_opts[i].sec);
    }
    {
        Arg oa[4]; int on = 0;
        XmString xl = XmStringCreateLocalized("On Battery:");
        XtSetArg(oa[on], XmNlabelString, xl); on++;
        XtSetArg(oa[on], XmNsubMenuId, bat_pd); on++;
        g_app.pwr_bat_opt = XmCreateOptionMenu(idle_row, "pwrBatOpt", oa, on);
        Widget ob = XmOptionButtonGadget(g_app.pwr_bat_opt);
        if (ob) XtVaSetValues(ob, XmNmarginHeight, 3, XmNmarginTop, 2, XmNmarginBottom, 2, NULL);
        XtManageChild(g_app.pwr_bat_opt);
        XmStringFree(xl);
    }

    /* Laptop Lid Close Action */
    Widget lid_row = XtVaCreateManagedWidget(
        "pwrLidRow", xmRowColumnWidgetClass, pwr_pol_rc,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_TIGHT, XmNspacing, 12, NULL
    );
    Widget lid_pd = XmCreatePulldownMenu(lid_row, "pwrLidPD", NULL, 0);
    static const struct { const char *lbl; const char *id; } lid_opts[4] = {
        {"Suspend on Battery / Clamshell when Docked", "docked-clamshell"},
        {"Always Suspend", "suspend"},
        {"Lock Screen Only", "lock"},
        {"Do Nothing", "nothing"},
    };
    for (int i = 0; i < 4; ++i) {
        XmString xs = XmStringCreateLocalized((char *)lid_opts[i].lbl);
        g_app.pwr_lid_items[i] = XtVaCreateManagedWidget(
            "pwrLidItem", xmPushButtonWidgetClass, lid_pd,
            XmNlabelString, xs, XmNmarginHeight, 3, NULL
        );
        XmStringFree(xs);
        XtAddCallback(g_app.pwr_lid_items[i], XmNactivateCallback,
                      pwr_lid_action_cb, (XtPointer)lid_opts[i].id);
    }
    {
        Arg oa[4]; int on = 0;
        XmString xl = XmStringCreateLocalized("Laptop Lid Close:");
        XtSetArg(oa[on], XmNlabelString, xl); on++;
        XtSetArg(oa[on], XmNsubMenuId, lid_pd); on++;
        g_app.pwr_lid_opt = XmCreateOptionMenu(lid_row, "pwrLidOpt", oa, on);
        Widget ob = XmOptionButtonGadget(g_app.pwr_lid_opt);
        if (ob) XtVaSetValues(ob, XmNmarginHeight, 3, XmNmarginTop, 2, XmNmarginBottom, 2, NULL);
        XtManageChild(g_app.pwr_lid_opt);
        XmStringFree(xl);
    }
    Widget admin_row = XtVaCreateManagedWidget(
        "pwrAdminRow", xmRowColumnWidgetClass, pwr_pol_rc,
        XmNorientation, XmHORIZONTAL, XmNpacking, XmPACK_TIGHT, XmNspacing, 8, NULL
    );
    make_push_btn(admin_row, "pwrAdminBtn", "System Admin (ck-admin)...",
                  spawn_cmd_cb, (XtPointer)"ck-admin --tab firmware");

    /* --- Page 3: Network, Wi-Fi Onboarding & VPN --- */
    Widget p3 = g_app.tab_pages[CK_TAB_NETWORK];
    g_app.net_detail_lbl = XtVaCreateManagedWidget(
        "netDetail", xmLabelWidgetClass, p3,
        XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM,
        XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );

    Widget vpn_bar = XtVaCreateManagedWidget(
        "vpnBar", xmRowColumnWidgetClass, p3,
        XmNorientation, XmHORIZONTAL, XmNspacing, 6,
        XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, NULL
    );
    make_push_btn(vpn_bar, "vpnConnBtn", "Connect VPN", vpn_action_cb, (XtPointer)1);
    make_push_btn(vpn_bar, "vpnDiscBtn", "Disconnect VPN", vpn_action_cb, (XtPointer)0);
    make_push_btn(vpn_bar, "bNmt", "Advanced Network Editor...", spawn_cmd_cb,
                  (XtPointer)"command -v nm-connection-editor >/dev/null 2>&1 && exec nm-connection-editor || exec dtterm -e nmtui");

    g_app.net_vpn_list = XmCreateScrolledList(p3, "netVpnList", NULL, 0);
    XtVaSetValues(XtParent(g_app.net_vpn_list),
                  XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, vpn_bar, XmNbottomOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                  XmNtopAttachment, XmATTACH_POSITION, XmNtopPosition, 70, NULL);
    XtAddCallback(g_app.net_vpn_list, XmNbrowseSelectionCallback, net_vpn_select_cb, NULL);
    XtManageChild(g_app.net_vpn_list);

    Widget vpn_hdr = XtVaCreateManagedWidget(
        "vpnHdr", xmLabelWidgetClass, p3,
        XmNlabelString, XmStringCreateLocalized("VPN & WireGuard Connections:"),
        XmNalignment, XmALIGNMENT_BEGINNING,
        XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, XtParent(g_app.net_vpn_list), XmNbottomOffset, 2,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );

    Widget net_bar = XtVaCreateManagedWidget(
        "netBar", xmRowColumnWidgetClass, p3,
        XmNorientation, XmHORIZONTAL, XmNspacing, 6,
        XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, vpn_hdr, XmNbottomOffset, 6,
        XmNleftAttachment, XmATTACH_FORM, NULL
    );
    XmString x_nwf = XmStringCreateLocalized("Wi-Fi Radio");
    g_app.net_wifi_toggle = XtVaCreateManagedWidget("nWf", xmToggleButtonWidgetClass, net_bar, XmNlabelString, x_nwf, NULL);
    XmStringFree(x_nwf);
    XtAddCallback(g_app.net_wifi_toggle, XmNvalueChangedCallback, toggle_wifi_cb, NULL);
    make_push_btn(net_bar, "wifiConnBtn", "Connect Wi-Fi...", connect_selected_wifi_cb, NULL);
    make_push_btn(net_bar, "wifiDiscBtn", "Disconnect Wi-Fi", disconnect_wifi_cb, NULL);
    make_push_btn(net_bar, "wifiHiddenBtn", "Hidden Wi-Fi...", hidden_wifi_cb, NULL);

    g_app.net_ap_list = XmCreateScrolledList(p3, "netApList", NULL, 0);
    XtVaSetValues(XtParent(g_app.net_ap_list),
                  XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.net_detail_lbl, XmNtopOffset, 6,
                  XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, net_bar, XmNbottomOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(g_app.net_ap_list, XmNbrowseSelectionCallback, net_ap_select_cb, NULL);
    XtAddCallback(g_app.net_ap_list, XmNdefaultActionCallback, connect_selected_wifi_cb, NULL);
    XtManageChild(g_app.net_ap_list);

    /* --- Page 4: Bluetooth Discovery & Pairing Agent --- */
    Widget p4 = g_app.tab_pages[CK_TAB_BLUETOOTH];
    g_app.bt_detail_lbl = XtVaCreateManagedWidget(
        "btDetail", xmLabelWidgetClass, p4,
        XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM,
        XmNalignment, XmALIGNMENT_BEGINNING, NULL
    );
    Widget bt_bar = XtVaCreateManagedWidget(
        "btBar", xmRowColumnWidgetClass, p4,
        XmNorientation, XmHORIZONTAL, XmNspacing, 6,
        XmNbottomAttachment, XmATTACH_FORM, XmNleftAttachment, XmATTACH_FORM, NULL
    );
    XmString x_btp = XmStringCreateLocalized("Powered");
    g_app.bt_power_toggle = XtVaCreateManagedWidget("btPwr", xmToggleButtonWidgetClass, bt_bar, XmNlabelString, x_btp, NULL);
    XmStringFree(x_btp);
    XtAddCallback(g_app.bt_power_toggle, XmNvalueChangedCallback, toggle_bt_cb, NULL);

    XmString x_bts = XmStringCreateLocalized("Scan Devices");
    g_app.bt_scan_toggle = XtVaCreateManagedWidget("btScan", xmToggleButtonWidgetClass, bt_bar, XmNlabelString, x_bts, NULL);
    XmStringFree(x_bts);
    XtAddCallback(g_app.bt_scan_toggle, XmNvalueChangedCallback, toggle_bt_scan_cb, NULL);

    make_push_btn(bt_bar, "btPair", "Pair", bt_pair_action_cb, NULL);
    make_push_btn(bt_bar, "btConn", "Connect", bt_connect_action_cb, (XtPointer)1);
    make_push_btn(bt_bar, "btDisc", "Disconnect", bt_connect_action_cb, (XtPointer)0);
    make_push_btn(bt_bar, "btTrust", "Trust / Untrust", bt_trust_toggle_cb, NULL);
    make_push_btn(bt_bar, "btForget", "Forget", bt_forget_action_cb, NULL);

    g_app.bt_dev_list = XmCreateScrolledList(p4, "btDevList", NULL, 0);
    XtVaSetValues(XtParent(g_app.bt_dev_list),
                  XmNtopAttachment, XmATTACH_WIDGET, XmNtopWidget, g_app.bt_detail_lbl, XmNtopOffset, 8,
                  XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, bt_bar, XmNbottomOffset, 6,
                  XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, NULL);
    XtAddCallback(g_app.bt_dev_list, XmNbrowseSelectionCallback, bt_select_cb, NULL);
    XtManageChild(g_app.bt_dev_list);

    switch_to_tab(g_app.current_tab);
}

static void apply_console_scale_metrics(double sc) {
    if (g_app.gauge_mode || !g_app.toplevel) return;
    if (!(sc == sc) || sc < 1.0 || sc > 4.0) sc = ck_dpi_get_widget_scale(g_app.toplevel);

    if (g_app.header_canvas) {
        XtVaSetValues(g_app.header_canvas, XmNheight, ck_dpi_scale_dim(58, sc), NULL);
    }
    if (g_app.pwr_canvas) {
        XtVaSetValues(g_app.pwr_canvas, XmNheight, ck_dpi_scale_dim(60, sc), NULL);
    }
    if (g_app.work_form) {
        int want_w = ck_dpi_scale_px(780, sc);
        int want_h = ck_dpi_scale_px(540, sc);
        if (g_app.tab_rc) {
            XtWidgetGeometry pref;
            memset(&pref, 0, sizeof(pref));
            (void)XtQueryGeometry(g_app.tab_rc, NULL, &pref);
            int tab_w = (int)pref.width + ck_dpi_scale_px(24, sc);
            if (tab_w > want_w) want_w = tab_w;
        }
        int max_w = DisplayWidth(g_app.dpy, g_app.screen_num) - 64;
        int max_h = DisplayHeight(g_app.dpy, g_app.screen_num) - 96;
        if (max_w > 400 && want_w > max_w) want_w = max_w;
        if (max_h > 300 && want_h > max_h) want_h = max_h;

        Dimension cur_w = 0, cur_h = 0;
        XtVaGetValues(g_app.work_form, XmNwidth, &cur_w, XmNheight, &cur_h, NULL);
        if ((int)cur_w < want_w || (int)cur_h < want_h) {
            Dimension nw = (Dimension)((int)cur_w < want_w ? want_w : (int)cur_w);
            Dimension nh = (Dimension)((int)cur_h < want_h ? want_h : (int)cur_h);
            XtVaSetValues(g_app.work_form, XmNwidth, nw, XmNheight, nh, NULL);
            if (XtIsRealized(g_app.toplevel)) {
                Dimension sh_w = 0, sh_h = 0, mb_h = 0;
                Widget mb = NULL;
                XtVaGetValues(g_app.toplevel, XmNwidth, &sh_w, XmNheight, &sh_h, NULL);
                if (g_app.main_win) {
                    XtVaGetValues(g_app.main_win, XmNmenuBar, &mb, NULL);
                    if (mb) XtVaGetValues(mb, XmNheight, &mb_h, NULL);
                }
                int want_sh_h = (int)nh + (int)mb_h + ck_dpi_scale_px(8, sc);
                if (max_h > 300 && want_sh_h > max_h) want_sh_h = max_h;
                if ((int)sh_w < (int)nw || (int)sh_h < want_sh_h) {
                    XtVaSetValues(g_app.toplevel,
                                  XmNwidth, (Dimension)((int)sh_w < (int)nw ? (int)nw : (int)sh_w),
                                  XmNheight, (Dimension)((int)sh_h < want_sh_h ? want_sh_h : (int)sh_h),
                                  NULL);
                }
            }
        }
    }
    if (g_app.header_canvas && XtIsRealized(g_app.header_canvas)) {
        draw_header_strip_cb(g_app.header_canvas, NULL, NULL);
    }
    if (g_app.pwr_canvas && XtIsRealized(g_app.pwr_canvas)) {
        draw_power_gauge_cb(g_app.pwr_canvas, NULL, NULL);
    }
}

static void status_scale_cb(Widget w, double old_scale, double new_scale, XtPointer closure) {
    (void)w; (void)closure;
    if (fabs(new_scale - old_scale) < 0.02) return;
    apply_console_scale_metrics(new_scale);
}

static CkStatusTab parse_tab_arg(const char *s) {
    if (!s) return CK_TAB_OVERVIEW;
    if (strcasecmp(s, "notifications") == 0 || strcasecmp(s, "tray") == 0 || strcasecmp(s, "notify") == 0)
        return CK_TAB_NOTIFICATIONS;
    if (strcasecmp(s, "power") == 0 || strcasecmp(s, "battery") == 0)
        return CK_TAB_POWER;
    if (strcasecmp(s, "network") == 0 || strcasecmp(s, "wifi") == 0)
        return CK_TAB_NETWORK;
    if (strcasecmp(s, "bluetooth") == 0 || strcasecmp(s, "bt") == 0)
        return CK_TAB_BLUETOOTH;
    return CK_TAB_OVERVIEW;
}

static bool bus_name_has_owner(const char *name) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *c = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (!c) {
        dbus_error_free(&err);
        return false;
    }
    dbus_bool_t owned = dbus_bus_name_has_owner(c, name, &err);
    dbus_error_free(&err);
    dbus_connection_unref(c);
    return owned != FALSE;
}

static int ignore_x11_error(Display *dpy, XErrorEvent *ev) {
    (void)dpy;
    (void)ev;
    return 0;
}

int main(int argc, char **argv) {
    signal(SIGCHLD, SIG_IGN);

    bool check_layout_only = false;
    bool start_media_popup = false;
    const char *req_tab_str = "overview";
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--gauge") == 0 || strcmp(argv[i], "--panel") == 0) {
            g_app.gauge_mode = true;
        } else if (strcmp(argv[i], "--media-popup") == 0) {
            start_media_popup = true;
        } else if (strcmp(argv[i], "--daemon") == 0) {
            g_app.daemon_hidden = true;
        } else if (strcmp(argv[i], "--standalone") == 0) {
            g_app.standalone = true;
        } else if (strcmp(argv[i], "--check-layout") == 0) {
            g_app.standalone = true;
            check_layout_only = true;
        } else if (strcmp(argv[i], "--pin-gauge") == 0) {
            set_gauge_pinned_in_fp(true);
            return 0;
        } else if (strcmp(argv[i], "--unpin-gauge") == 0) {
            set_gauge_pinned_in_fp(false);
            return 0;
        } else if (strcmp(argv[i], "--tab") == 0 && i + 1 < argc) {
            req_tab_str = argv[++i];
            g_app.current_tab = parse_tab_arg(req_tab_str);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Usage: ck-status [--tab overview|notifications|power|network|bluetooth] [--gauge] [--daemon] [--pin-gauge|--unpin-gauge]\n");
            return 0;
        }
    }

    if (!g_app.gauge_mode && !g_app.daemon_hidden && !g_app.standalone &&
        bus_name_has_owner("org.ckcore.Status")) {
        ck_status_dbus_raise_existing(req_tab_str);
        return 0;
    }

    const char *app_name = g_app.gauge_mode ? "ck-status-gauge" : "ck-status";
    const char *win_title = g_app.gauge_mode ? "System Status" : "System Status & Notifications";
    if (g_app.gauge_mode && argc > 0) {
        argv[0] = (char *)"ck-status-gauge";
    }

    XtSetLanguageProc(NULL, NULL, NULL);
    g_app.toplevel = XtVaOpenApplication(
        &g_app.app_ctx,
        "CkStatus",
        NULL, 0,
        &argc, argv,
        NULL,
        sessionShellWidgetClass,
        XmNtitle, win_title,
        XmNiconName, "Status",
        XmNmappedWhenManaged, (g_app.daemon_hidden || g_app.gauge_mode) ? False : True,
        NULL
    );

    g_app.dpy = XtDisplay(g_app.toplevel);
    XSetErrorHandler(ignore_x11_error);
    g_app.screen_num = DefaultScreen(g_app.dpy);
    g_app.visual = DefaultVisual(g_app.dpy, g_app.screen_num);
    g_app.cmap = DefaultColormap(g_app.dpy, g_app.screen_num);
    g_app.depth = DefaultDepth(g_app.dpy, g_app.screen_num);
    g_app.is_wayland_session = detect_wayland_session_root();

    ck_status_hw_poll(&g_app.model);
    if (!g_app.gauge_mode && !g_app.is_wayland_session) {
        g_app.x11_lid_initialized = g_app.model.upower_lid_present;
        g_app.x11_lid_closed = g_app.model.upower_lid_closed;
        apply_x11_display_ergonomics(true);
    }
    if (!g_app.gauge_mode) {
        ck_status_set_raise_callback(on_dbus_raise_tab);
        ck_status_dbus_set_agent_callbacks(
            on_nm_secret_prompt, on_nm_secret_cancel,
            on_bt_agent_prompt, on_bt_agent_cancel
        );
        ck_status_dbus_init(&g_app.model, on_dbus_toast, on_dbus_state_changed, NULL);
        build_console_ui();
        refresh_all_ui();
    } else {
        build_gauge_ui();
    }

    XtRealizeWidget(g_app.toplevel);
    if (!g_app.gauge_mode) {
        apply_console_scale_metrics(ck_dpi_get_widget_scale(g_app.toplevel));
        (void)ck_dpi_register_scale_change(g_app.toplevel, status_scale_cb, NULL);
    }
    refresh_theme_colors(g_app.toplevel);
    XtAddEventHandler(g_app.toplevel, PropertyChangeMask, False, status_prop_eh, NULL);

    XClassHint ch = {
        .res_name = (char *)app_name,
        .res_class = (char *)"CkStatus",
    };
    XSetClassHint(g_app.dpy, XtWindow(g_app.toplevel), &ch);
    XSync(g_app.dpy, False);
    if (g_app.gauge_mode) {
        XtMapWidget(g_app.toplevel);
        XFlush(g_app.dpy);
    }

    Atom wm_del = XInternAtom(g_app.dpy, "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(g_app.toplevel, wm_del,
                            g_app.gauge_mode ? quit_app_cb : hide_window_cb, NULL);

    int dbus_fd = ck_status_dbus_get_fd();
    if (dbus_fd >= 0) {
        XtAppAddInput(g_app.app_ctx, dbus_fd, (XtPointer)XtInputReadMask, dbus_fd_input_cb, NULL);
    }
    int sys_fd = ck_status_dbus_get_sys_fd();
    if (sys_fd >= 0) {
        XtAppAddInput(g_app.app_ctx, sys_fd, (XtPointer)XtInputReadMask, dbus_fd_input_cb, NULL);
    }

    refresh_all_ui();
    if (check_layout_only && !g_app.gauge_mode) {
        while (XtAppPending(g_app.app_ctx) & XtIMXEvent) {
            XtAppProcessEvent(g_app.app_ctx, XtIMXEvent);
        }
        switch_to_tab(CK_TAB_OVERVIEW);
        refresh_all_ui();
        XSync(g_app.dpy, False);

        if (g_app.work_form && g_app.tab_rc) {
            Dimension wf_w = 0, tr_w = 0;
            Position tr_x = 0;
            XtVaGetValues(g_app.work_form, XmNwidth, &wf_w, NULL);
            XtVaGetValues(g_app.tab_rc, XmNx, &tr_x, XmNwidth, &tr_w, NULL);
            if ((int)tr_x + (int)tr_w > (int)wf_w) {
                fprintf(stderr, "FAIL: tabBar clipped (%d+%u > workForm width %u)\n",
                        (int)tr_x, (unsigned)tr_w, (unsigned)wf_w);
                ck_status_dbus_shutdown(&g_app.model);
                return 1;
            }
        }
        if (g_app.header_canvas) {
            double sc = ck_dpi_get_widget_scale(g_app.toplevel);
            Dimension hc_h = 0;
            XtVaGetValues(g_app.header_canvas, XmNheight, &hc_h, NULL);
            Dimension want_hc = ck_dpi_scale_dim(58, sc);
            if (hc_h < want_hc) {
                fprintf(stderr, "FAIL: headerCanvas height %u < expected %u at scale %.2f\n",
                        (unsigned)hc_h, (unsigned)want_hc, sc);
                ck_status_dbus_shutdown(&g_app.model);
                return 1;
            }
        }
        Widget p0 = g_app.tab_pages[CK_TAB_OVERVIEW];
        Dimension p0_w = 0, p0_h = 0;
        WidgetList children = NULL;
        Cardinal num_children = 0;
        XtVaGetValues(p0,
                      XmNwidth, &p0_w,
                      XmNheight, &p0_h,
                      XmNchildren, &children,
                      XmNnumChildren, &num_children,
                      NULL);
        if (num_children < 9 || p0_w < 400 || p0_h < 300) {
            fprintf(stderr, "FAIL: Overview page unexpected bounds (%ux%u, children=%u)\n",
                    (unsigned)p0_w, (unsigned)p0_h, (unsigned)num_children);
            ck_status_dbus_shutdown(&g_app.model);
            return 1;
        }
        int prev_bottom = 0;
        for (Cardinal ci = 0; ci < num_children; ++ci) {
            if (!XtIsManaged(children[ci])) continue;
            Position cx = 0, cy = 0;
            Dimension cw = 0, ch_h = 0;
            XtVaGetValues(children[ci], XmNx, &cx, XmNy, &cy, XmNwidth, &cw, XmNheight, &ch_h, NULL);
            if ((int)cy < prev_bottom || cx < 0 || (int)cx + (int)cw > (int)p0_w ||
                (int)cy + (int)ch_h > (int)p0_h) {
                fprintf(stderr,
                        "FAIL: Overview child[%u] '%s' out of single-column bounds: %ux%u+%d+%d in %ux%u (prev_bottom=%d)\n",
                        (unsigned)ci, XtName(children[ci]), (unsigned)cw, (unsigned)ch_h,
                        (int)cx, (int)cy, (unsigned)p0_w, (unsigned)p0_h, prev_bottom);
                ck_status_dbus_shutdown(&g_app.model);
                return 1;
            }
            prev_bottom = (int)cy + (int)ch_h;
        }
        printf("PASS ck-status layout (%u Overview rows in %ux%u, bottom=%d)\n",
               (unsigned)num_children, (unsigned)p0_w, (unsigned)p0_h, prev_bottom);
        ck_status_dbus_shutdown(&g_app.model);
        return 0;
    }
    if (start_media_popup) {
        show_media_popup();
    }
    XtAppAddTimeOut(g_app.app_ctx, 3000UL, periodic_timer_cb, NULL);

    XtAppMainLoop(g_app.app_ctx);

    if (!g_app.gauge_mode) {
        ck_status_dbus_shutdown(&g_app.model);
    }
    return 0;
}
