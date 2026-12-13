#include "preferences_dialog.h"

#include <Xm/FileSB.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/LabelG.h>
#include <Xm/MessageB.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/SeparatoG.h>
#include <Xm/TabStack.h>
#include <Xm/Text.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sstream>
#include <vector>

#include <include/cef_cookie.h>
#include <include/cef_navigation_entry.h>
#include <include/cef_ssl_status.h>
#include <include/cef_x509_certificate.h>

extern "C" {
#include "../shared/config_utils.h"
}

#include "browser_app.h"
#include "browser_dialogs.h"
#include "browser_ui_bridge.h"
#include "content_blocker.h"
#include "download_utils.h"
#include "history_manager.h"
#include "history_ui.h"
#include "zoom_store.h"

namespace {

static XmString make_xm(const std::string &s)
{
    return XmStringCreateLocalized(const_cast<char *>(s.c_str()));
}

struct PrefsCtx {
    Widget dialog = NULL;
    PreferencesCallbacks cbs;

    /* General */
    Widget home_field = NULL;
    Widget show_bm_toggle = NULL;
    Widget show_status_toggle = NULL;

    /* Search */
    Widget mode_ask = NULL;
    Widget mode_enabled = NULL;
    Widget mode_disabled = NULL;
    std::vector<Widget> engine_toggles;
    Widget engine_custom = NULL;
    Widget engine_custom_field = NULL;

    /* Downloads */
    Widget dl_dir_field = NULL;
    Widget dl_ask_toggle = NULL;

    /* Privacy & Network */
    Widget blocker_toggle = NULL;
    Widget popup_toggle = NULL;
    Widget proxy_system = NULL;
    Widget proxy_direct = NULL;
    Widget proxy_manual = NULL;
    Widget proxy_server_field = NULL;
    Widget ua_field = NULL;
};

Widget g_prefs_dialog = NULL;

static void on_prefs_use_current(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    PrefsCtx *ctx = (PrefsCtx *)cd;
    if (!ctx || !ctx->home_field || !ctx->cbs.get_current_page_url) return;
    std::string url = ctx->cbs.get_current_page_url();
    if (!url.empty()) {
        XmTextFieldSetString(ctx->home_field, const_cast<char *>(url.c_str()));
    }
}

static void on_prefs_dl_browse_ok(Widget w, XtPointer cd, XtPointer call)
{
    PrefsCtx *ctx = (PrefsCtx *)cd;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call;
    char *dir = NULL;
    if (ctx && ctx->dl_dir_field && cbs && cbs->value &&
        XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &dir) && dir && dir[0]) {
        XmTextFieldSetString(ctx->dl_dir_field, dir);
    }
    if (dir) XtFree(dir);
    ck_browser_destroy_dialog_widget(w);
}

static void on_prefs_dl_browse(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    PrefsCtx *ctx = (PrefsCtx *)cd;
    if (!ctx || !ctx->dialog) return;
    Widget dlg = XmCreateFileSelectionDialog(ctx->dialog, const_cast<char *>("prefsDlDirDialog"), NULL, 0);
    XmString title = make_xm("Select Download Directory");
    XtVaSetValues(dlg,
                  XmNdialogTitle, title,
                  XmNfileTypeMask, XmFILE_DIRECTORY,
                  NULL);
    XmStringFree(title);
    XtAddCallback(dlg, XmNokCallback, on_prefs_dl_browse_ok, ctx);
    XtAddCallback(dlg, XmNcancelCallback, ck_browser_destroy_dialog_cb, dlg);
    ck_browser_configure_dialog(dlg,
                                XmFileSelectionBoxGetChild(dlg, XmDIALOG_OK_BUTTON),
                                XmFileSelectionBoxGetChild(dlg, XmDIALOG_CANCEL_BUTTON));
    XtManageChild(dlg);
}

static void on_prefs_clear_history(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    ck_browser_history().clearAll();
    set_status_label_text("Browsing history cleared");
}

static void on_prefs_clear_perms(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    ck_browser_clear_saved_permissions();
    set_status_label_text("Saved site permissions cleared");
}

static void on_prefs_clear_cookies(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    CefRefPtr<CefCookieManager> mgr = CefCookieManager::GetGlobalManager(nullptr);
    if (mgr) {
        mgr->DeleteCookies("", "", nullptr);
        set_status_label_text("All cookies cleared");
    }
}

static void on_prefs_manage_cookies(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    ck_browser_show_cookie_inspector_dialog();
}

static void on_prefs_clear_zoom(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    ck_browser_zoom_store().clearAll();
    set_status_label_text("Per-site zoom levels cleared");
}

static void on_prefs_apply_and_close(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    PrefsCtx *ctx = (PrefsCtx *)cd;
    if (!ctx) return;

    /* General */
    if (ctx->home_field && ctx->cbs.set_homepage) {
        char *h = XmTextFieldGetString(ctx->home_field);
        if (h) {
            ctx->cbs.set_homepage(h);
            XtFree(h);
        }
    }
    if (ctx->show_bm_toggle && ctx->cbs.set_show_bookmarks_bar) {
        ctx->cbs.set_show_bookmarks_bar(XmToggleButtonGetState(ctx->show_bm_toggle) != False);
    }
    if (ctx->show_status_toggle && ctx->cbs.set_show_status_bar) {
        ctx->cbs.set_show_status_bar(XmToggleButtonGetState(ctx->show_status_toggle) != False);
    }

    /* Search */
    if (ctx->mode_disabled && XmToggleButtonGetState(ctx->mode_disabled)) {
        config_write_string("ck-browser.conf", "search_engine_mode", "disabled");
    } else if (ctx->mode_enabled && XmToggleButtonGetState(ctx->mode_enabled)) {
        config_write_string("ck-browser.conf", "search_engine_mode", "enabled");
    } else {
        config_write_string("ck-browser.conf", "search_engine_mode", "ask");
    }

    if (ctx->engine_custom && XmToggleButtonGetState(ctx->engine_custom)) {
        config_write_string("ck-browser.conf", "search_engine_id", "custom");
        if (ctx->engine_custom_field) {
            char *u = XmTextFieldGetString(ctx->engine_custom_field);
            if (u && u[0]) {
                config_write_string("ck-browser.conf", "search_engine_url", u);
            }
            if (u) XtFree(u);
        }
    } else {
        const auto &presets = ck_browser_search_engine_presets();
        for (size_t i = 0; i < ctx->engine_toggles.size() && i < presets.size(); ++i) {
            if (XmToggleButtonGetState(ctx->engine_toggles[i])) {
                config_write_string("ck-browser.conf", "search_engine_id", presets[i].id);
                break;
            }
        }
    }

    /* Downloads */
    if (ctx->dl_dir_field) {
        char *d = XmTextFieldGetString(ctx->dl_dir_field);
        if (d && d[0]) {
            config_write_string("ck-browser.conf", "download_dir", d);
        }
        if (d) XtFree(d);
    }
    if (ctx->dl_ask_toggle) {
        config_write_int_map("ck-browser.conf", "download_always_ask",
                             XmToggleButtonGetState(ctx->dl_ask_toggle) ? 1 : 0);
    }

    /* Privacy & Network */
    if (ctx->blocker_toggle) {
        config_write_int_map("ck-browser.conf", "content_blocker_enabled",
                             XmToggleButtonGetState(ctx->blocker_toggle) ? 1 : 0);
    }
    if (ctx->popup_toggle) {
        config_write_int_map("ck-browser.conf", "popup_blocker_enabled",
                             XmToggleButtonGetState(ctx->popup_toggle) ? 1 : 0);
    }
    if (ctx->proxy_direct && XmToggleButtonGetState(ctx->proxy_direct)) {
        config_write_string("ck-browser.conf", "proxy_mode", "direct");
    } else if (ctx->proxy_manual && XmToggleButtonGetState(ctx->proxy_manual)) {
        config_write_string("ck-browser.conf", "proxy_mode", "manual");
    } else {
        config_write_string("ck-browser.conf", "proxy_mode", "system");
    }
    if (ctx->proxy_server_field) {
        char *ps = XmTextFieldGetString(ctx->proxy_server_field);
        if (ps) {
            config_write_string("ck-browser.conf", "proxy_server", ps);
            XtFree(ps);
        }
    }
    if (ctx->ua_field) {
        char *ua = XmTextFieldGetString(ctx->ua_field);
        if (ua) {
            config_write_string("ck-browser.conf", "custom_user_agent", ua);
            XtFree(ua);
        }
    }
    BrowserApp::instance().reload_privacy_settings();

    set_status_label_text("Preferences saved");
    if (ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_prefs_cancel(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    PrefsCtx *ctx = (PrefsCtx *)cd;
    if (ctx && ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_prefs_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    g_prefs_dialog = NULL;
    delete (PrefsCtx *)cd;
}

static std::string format_cef_basetime(const CefBaseTime &bt)
{
    if (bt.val == 0) return "(unknown)";
    CefTime ct;
    if (!cef_time_from_basetime(bt, &ct)) return "(unknown)";
    char buf[64];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d UTC",
             ct.year, ct.month, ct.day_of_month, ct.hour, ct.minute);
    return std::string(buf);
}

static std::string format_sha256_hex(CefRefPtr<CefBinaryValue> bin)
{
    if (!bin || !bin->IsValid() || bin->GetSize() == 0) return "(none)";
    std::vector<unsigned char> data(bin->GetSize());
    bin->GetData(data.data(), data.size(), 0);
    std::ostringstream oss;
    for (size_t i = 0; i < data.size(); ++i) {
        char buf[4];
        snprintf(buf, sizeof(buf), "%s%02X", (i > 0) ? ":" : "", (unsigned int)data[i]);
        oss << buf;
    }
    return oss.str();
}

} // namespace

void ck_browser_show_preferences_dialog(Widget toplevel, const PreferencesCallbacks &callbacks)
{
    if (!toplevel) return;
    if (g_prefs_dialog && XtIsWidget(g_prefs_dialog)) {
        XtManageChild(g_prefs_dialog);
        return;
    }

    PrefsCtx *ctx = new PrefsCtx();
    ctx->cbs = callbacks;

    Arg args[4];
    int n = 0;
    XmString title = make_xm("Browser Preferences");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNwidth, 580); n++;
    XtSetArg(args[n], XmNheight, 440); n++;
    Widget form = XmCreateFormDialog(toplevel, const_cast<char *>("browserPrefsDialog"), args, n);
    XmStringFree(title);
    ctx->dialog = form;
    g_prefs_dialog = form;
    XtAddCallback(form, XmNdestroyCallback, on_prefs_destroy, ctx);

    Widget btn_row = XmCreateRowColumn(form, const_cast<char *>("prefsButtons"), NULL, 0);
    XtVaSetValues(btn_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNspacing, 10,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNbottomOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 12,
                  NULL);
    XtManageChild(btn_row);

    XmString ok_xm = make_xm("Save");
    Widget ok_btn = XtVaCreateManagedWidget("prefsSaveBtn", xmPushButtonWidgetClass, btn_row,
                                            XmNlabelString, ok_xm,
                                            XmNmarginWidth, 14,
                                            XmNmarginHeight, 4,
                                            NULL);
    XmStringFree(ok_xm);
    XtAddCallback(ok_btn, XmNactivateCallback, on_prefs_apply_and_close, ctx);

    XmString cancel_xm = make_xm("Cancel");
    Widget cancel_btn = XtVaCreateManagedWidget("prefsCancelBtn", xmPushButtonWidgetClass, btn_row,
                                                XmNlabelString, cancel_xm,
                                                XmNmarginWidth, 14,
                                                XmNmarginHeight, 4,
                                                NULL);
    XmStringFree(cancel_xm);
    XtAddCallback(cancel_btn, XmNactivateCallback, on_prefs_cancel, ctx);

    Widget tabs = XmCreateTabStack(form, const_cast<char *>("prefsTabs"), NULL, 0);
    XtVaSetValues(tabs,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNtopOffset, 10,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, btn_row,
                  XmNbottomOffset, 10,
                  NULL);
    XtManageChild(tabs);

    auto make_page = [&](const char *name, const char *tab_label) -> Widget {
        Widget page = XmCreateForm(tabs, const_cast<char *>(name), NULL, 0);
        XmString tl = make_xm(tab_label);
        XtVaSetValues(page,
                      XmNtabLabelString, tl,
                      XmNmarginWidth, 12,
                      XmNmarginHeight, 12,
                      NULL);
        XmStringFree(tl);
        XtManageChild(page);
        return page;
    };

    /* --- Tab 1: General --- */
    Widget gen_page = make_page("prefsGeneral", "General");
    std::string home_val = callbacks.get_homepage ? callbacks.get_homepage() : "https://www.wikipedia.org";
    XmString h_xm = make_xm("Homepage URL:");
    Widget h_lbl = XtVaCreateManagedWidget("prefsHomeLbl", xmLabelGadgetClass, gen_page,
                                           XmNlabelString, h_xm,
                                           XmNtopAttachment, XmATTACH_FORM,
                                           XmNleftAttachment, XmATTACH_FORM,
                                           NULL);
    XmStringFree(h_xm);

    ctx->home_field = XtVaCreateManagedWidget("prefsHomeField", xmTextFieldWidgetClass, gen_page,
                                              XmNcolumns, 42,
                                              XmNvalue, home_val.c_str(),
                                              XmNtopAttachment, XmATTACH_WIDGET,
                                              XmNtopWidget, h_lbl,
                                              XmNtopOffset, 6,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              NULL);

    XmString cur_xm = make_xm("Use Current Page");
    Widget cur_btn = XtVaCreateManagedWidget("prefsUseCurrentBtn", xmPushButtonWidgetClass, gen_page,
                                             XmNlabelString, cur_xm,
                                             XmNtopAttachment, XmATTACH_WIDGET,
                                             XmNtopWidget, ctx->home_field,
                                             XmNtopOffset, 6,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             NULL);
    XmStringFree(cur_xm);
    XtAddCallback(cur_btn, XmNactivateCallback, on_prefs_use_current, ctx);

    bool show_bm = callbacks.get_show_bookmarks_bar ? callbacks.get_show_bookmarks_bar() : true;
    XmString bm_xm = make_xm("Show Bookmarks Bar");
    ctx->show_bm_toggle = XtVaCreateManagedWidget("prefsShowBm", xmToggleButtonWidgetClass, gen_page,
                                                  XmNlabelString, bm_xm,
                                                  XmNset, show_bm ? True : False,
                                                  XmNtopAttachment, XmATTACH_WIDGET,
                                                  XmNtopWidget, cur_btn,
                                                  XmNtopOffset, 14,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  NULL);
    XmStringFree(bm_xm);

    bool show_st = callbacks.get_show_status_bar ? callbacks.get_show_status_bar() : true;
    XmString st_xm = make_xm("Show Status Bar");
    ctx->show_status_toggle = XtVaCreateManagedWidget("prefsShowStatus", xmToggleButtonWidgetClass, gen_page,
                                                      XmNlabelString, st_xm,
                                                      XmNset, show_st ? True : False,
                                                      XmNtopAttachment, XmATTACH_WIDGET,
                                                      XmNtopWidget, ctx->show_bm_toggle,
                                                      XmNtopOffset, 6,
                                                      XmNleftAttachment, XmATTACH_FORM,
                                                      NULL);
    XmStringFree(st_xm);

    /* --- Tab 2: Search --- */
    Widget search_page = make_page("prefsSearch", "Search");
    char *mode_raw = config_read_string("ck-browser.conf", "search_engine_mode", "ask");
    std::string mode = mode_raw ? mode_raw : "ask";
    if (mode_raw) free(mode_raw);
    char *id_raw = config_read_string("ck-browser.conf", "search_engine_id", "duckduckgo");
    std::string eng_id = id_raw ? id_raw : "duckduckgo";
    if (id_raw) free(id_raw);
    char *custom_raw = config_read_string("ck-browser.conf", "search_engine_url", "https://duckduckgo.com/?q=%s");
    std::string custom_url = custom_raw ? custom_raw : "https://duckduckgo.com/?q=%s";
    if (custom_raw) free(custom_raw);

    XmString sm_xm = make_xm("Address bar non-URL behavior:");
    Widget sm_lbl = XtVaCreateManagedWidget("prefsSearchModeLbl", xmLabelGadgetClass, search_page,
                                            XmNlabelString, sm_xm,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            NULL);
    XmStringFree(sm_xm);

    Widget mode_radio = XmCreateRadioBox(search_page, const_cast<char *>("prefsSearchModeRadio"), NULL, 0);
    XtVaSetValues(mode_radio,
                  XmNorientation, XmHORIZONTAL,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, sm_lbl,
                  XmNtopOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(mode_radio);

    auto add_radio = [&](Widget parent, const char *name, const char *lbl, bool set) -> Widget {
        XmString xm = make_xm(lbl);
        Widget t = XtVaCreateManagedWidget(name, xmToggleButtonWidgetClass, parent,
                                           XmNlabelString, xm,
                                           XmNset, set ? True : False,
                                           NULL);
        XmStringFree(xm);
        return t;
    };
    ctx->mode_ask = add_radio(mode_radio, "modeAsk", "Ask on first use", mode == "ask");
    ctx->mode_enabled = add_radio(mode_radio, "modeEnabled", "Auto-search", mode == "enabled");
    ctx->mode_disabled = add_radio(mode_radio, "modeDisabled", "Disabled (URL only)", mode == "disabled");

    XmString se_xm = make_xm("Search engine:");
    Widget se_lbl = XtVaCreateManagedWidget("prefsEngineLbl", xmLabelGadgetClass, search_page,
                                            XmNlabelString, se_xm,
                                            XmNtopAttachment, XmATTACH_WIDGET,
                                            XmNtopWidget, mode_radio,
                                            XmNtopOffset, 12,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            NULL);
    XmStringFree(se_xm);

    Widget eng_radio = XmCreateRadioBox(search_page, const_cast<char *>("prefsEngineRadio"), NULL, 0);
    XtVaSetValues(eng_radio,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, se_lbl,
                  XmNtopOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(eng_radio);

    const auto &presets = ck_browser_search_engine_presets();
    for (const auto &p : presets) {
        std::string lbl = std::string(p.name) + "  (" + p.url_template + ")";
        ctx->engine_toggles.push_back(add_radio(eng_radio, "prefsEngOpt", lbl.c_str(), eng_id == p.id));
    }
    ctx->engine_custom = add_radio(eng_radio, "prefsEngCustom", "Custom URL template (%s):", eng_id == "custom");

    ctx->engine_custom_field = XtVaCreateManagedWidget("prefsEngCustomField", xmTextFieldWidgetClass, search_page,
                                                       XmNcolumns, 42,
                                                       XmNvalue, custom_url.c_str(),
                                                       XmNtopAttachment, XmATTACH_WIDGET,
                                                       XmNtopWidget, eng_radio,
                                                       XmNtopOffset, 6,
                                                       XmNleftAttachment, XmATTACH_FORM,
                                                       XmNleftOffset, 20,
                                                       XmNrightAttachment, XmATTACH_FORM,
                                                       NULL);

    /* --- Tab 3: Downloads --- */
    Widget dl_page = make_page("prefsDownloads", "Downloads");
    char *dl_raw = config_read_string("ck-browser.conf", "download_dir", NULL);
    std::string dl_dir = (dl_raw && dl_raw[0]) ? std::string(dl_raw) : ck_browser_default_download_dir();
    if (dl_raw) free(dl_raw);
    bool dl_ask = config_read_int_map("ck-browser.conf", "download_always_ask", 0) != 0;

    XmString dl_xm = make_xm("Default download directory:");
    Widget dl_lbl = XtVaCreateManagedWidget("prefsDlLbl", xmLabelGadgetClass, dl_page,
                                            XmNlabelString, dl_xm,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            NULL);
    XmStringFree(dl_xm);

    XmString br_xm = make_xm("Browse...");
    Widget br_btn = XtVaCreateManagedWidget("prefsDlBrowseBtn", xmPushButtonWidgetClass, dl_page,
                                            XmNlabelString, br_xm,
                                            XmNtopAttachment, XmATTACH_WIDGET,
                                            XmNtopWidget, dl_lbl,
                                            XmNtopOffset, 6,
                                            XmNrightAttachment, XmATTACH_FORM,
                                            NULL);
    XmStringFree(br_xm);
    XtAddCallback(br_btn, XmNactivateCallback, on_prefs_dl_browse, ctx);

    ctx->dl_dir_field = XtVaCreateManagedWidget("prefsDlDirField", xmTextFieldWidgetClass, dl_page,
                                                XmNcolumns, 34,
                                                XmNvalue, dl_dir.c_str(),
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, dl_lbl,
                                                XmNtopOffset, 6,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_WIDGET,
                                                XmNrightWidget, br_btn,
                                                XmNrightOffset, 8,
                                                NULL);

    XmString ask_xm = make_xm("Always ask where to save each file");
    ctx->dl_ask_toggle = XtVaCreateManagedWidget("prefsDlAskToggle", xmToggleButtonWidgetClass, dl_page,
                                                 XmNlabelString, ask_xm,
                                                 XmNset, dl_ask ? True : False,
                                                 XmNtopAttachment, XmATTACH_WIDGET,
                                                 XmNtopWidget, ctx->dl_dir_field,
                                                 XmNtopOffset, 12,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 NULL);
    XmStringFree(ask_xm);

    /* --- Tab 4: Privacy --- */
    Widget priv_page = make_page("prefsPrivacy", "Privacy");
    bool blocker_on = config_read_int_map("ck-browser.conf", "content_blocker_enabled", 0) != 0;
    bool popup_on = config_read_int_map("ck-browser.conf", "popup_blocker_enabled", 1) != 0;

    XmString blk_xm = make_xm("Block ads & trackers (uses built-in + ck-browser-blocklist.txt)");
    ctx->blocker_toggle = XtVaCreateManagedWidget("prefsBlockerToggle", xmToggleButtonWidgetClass, priv_page,
                                                  XmNlabelString, blk_xm,
                                                  XmNset, blocker_on ? True : False,
                                                  XmNtopAttachment, XmATTACH_FORM,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  NULL);
    XmStringFree(blk_xm);

    XmString pop_xm = make_xm("Block unsolicited popups");
    ctx->popup_toggle = XtVaCreateManagedWidget("prefsPopupToggle", xmToggleButtonWidgetClass, priv_page,
                                                XmNlabelString, pop_xm,
                                                XmNset, popup_on ? True : False,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, ctx->blocker_toggle,
                                                XmNtopOffset, 6,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                NULL);
    XmStringFree(pop_xm);

    Widget priv_col = XmCreateRowColumn(priv_page, const_cast<char *>("prefsPrivCol"), NULL, 0);
    XtVaSetValues(priv_col,
                  XmNorientation, XmVERTICAL,
                  XmNspacing, 8,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, ctx->popup_toggle,
                  XmNtopOffset, 14,
                  XmNleftAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(priv_col);

    auto add_priv_btn = [&](const char *name, const char *lbl, XtCallbackProc cb) {
        XmString xm = make_xm(lbl);
        Widget b = XtVaCreateManagedWidget(name, xmPushButtonWidgetClass, priv_col,
                                           XmNlabelString, xm,
                                           XmNmarginWidth, 12,
                                           XmNmarginHeight, 5,
                                           NULL);
        XmStringFree(xm);
        XtAddCallback(b, XmNactivateCallback, cb, NULL);
    };
    add_priv_btn("privClearHistory", "Clear Browsing History", on_prefs_clear_history);
    add_priv_btn("privClearPerms", "Clear Saved Site Permissions", on_prefs_clear_perms);
    add_priv_btn("privManageCookies", "Manage Cookies & Site Data...", on_prefs_manage_cookies);
    add_priv_btn("privClearCookies", "Clear All Cookies", on_prefs_clear_cookies);
    add_priv_btn("privClearZoom", "Clear Per-Site Zoom Levels", on_prefs_clear_zoom);

    /* --- Tab 5: Network --- */
    Widget net_page = make_page("prefsNetwork", "Network");
    char *pmode_raw = config_read_string("ck-browser.conf", "proxy_mode", "system");
    std::string pmode = pmode_raw ? pmode_raw : "system";
    if (pmode_raw) free(pmode_raw);
    char *pserv_raw = config_read_string("ck-browser.conf", "proxy_server", "");
    std::string pserv = pserv_raw ? pserv_raw : "";
    if (pserv_raw) free(pserv_raw);
    char *ua_raw = config_read_string("ck-browser.conf", "custom_user_agent", "");
    std::string ua_val = ua_raw ? ua_raw : "";
    if (ua_raw) free(ua_raw);

    XmString pm_xm = make_xm("Proxy mode (takes effect on next restart):");
    Widget pm_lbl = XtVaCreateManagedWidget("prefsProxyLbl", xmLabelGadgetClass, net_page,
                                            XmNlabelString, pm_xm,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            NULL);
    XmStringFree(pm_xm);

    Widget proxy_radio = XmCreateRadioBox(net_page, const_cast<char *>("prefsProxyRadio"), NULL, 0);
    XtVaSetValues(proxy_radio,
                  XmNorientation, XmHORIZONTAL,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, pm_lbl,
                  XmNtopOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(proxy_radio);
    ctx->proxy_system = add_radio(proxy_radio, "proxySys", "System", pmode == "system");
    ctx->proxy_direct = add_radio(proxy_radio, "proxyDir", "Direct (No Proxy)", pmode == "direct");
    ctx->proxy_manual = add_radio(proxy_radio, "proxyMan", "Manual", pmode == "manual");

    XmString ps_xm = make_xm("Manual proxy server (e.g. http://127.0.0.1:8080 or socks5://127.0.0.1:1080):");
    Widget ps_lbl = XtVaCreateManagedWidget("prefsProxyServLbl", xmLabelGadgetClass, net_page,
                                            XmNlabelString, ps_xm,
                                            XmNtopAttachment, XmATTACH_WIDGET,
                                            XmNtopWidget, proxy_radio,
                                            XmNtopOffset, 10,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            NULL);
    XmStringFree(ps_xm);

    ctx->proxy_server_field = XtVaCreateManagedWidget("prefsProxyServField", xmTextFieldWidgetClass, net_page,
                                                      XmNcolumns, 42,
                                                      XmNvalue, pserv.c_str(),
                                                      XmNtopAttachment, XmATTACH_WIDGET,
                                                      XmNtopWidget, ps_lbl,
                                                      XmNtopOffset, 4,
                                                      XmNleftAttachment, XmATTACH_FORM,
                                                      XmNrightAttachment, XmATTACH_FORM,
                                                      NULL);

    XmString ua_xm = make_xm("Custom User-Agent (leave blank for default):");
    Widget ua_lbl = XtVaCreateManagedWidget("prefsUaLbl", xmLabelGadgetClass, net_page,
                                            XmNlabelString, ua_xm,
                                            XmNtopAttachment, XmATTACH_WIDGET,
                                            XmNtopWidget, ctx->proxy_server_field,
                                            XmNtopOffset, 14,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            NULL);
    XmStringFree(ua_xm);

    ctx->ua_field = XtVaCreateManagedWidget("prefsUaField", xmTextFieldWidgetClass, net_page,
                                            XmNcolumns, 42,
                                            XmNvalue, ua_val.c_str(),
                                            XmNtopAttachment, XmATTACH_WIDGET,
                                            XmNtopWidget, ua_lbl,
                                            XmNtopOffset, 4,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_FORM,
                                            NULL);

    ck_browser_configure_dialog(form, ok_btn, cancel_btn);
    XtManageChild(form);
}

static Widget g_ssl_cert_dialog = NULL;
static Widget g_ssl_cert_text = NULL;

static void on_ssl_cert_close(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    Widget form = (Widget)cd;
    g_ssl_cert_dialog = NULL;
    g_ssl_cert_text = NULL;
    if (form) {
        Widget shell = XtParent(form);
        XtDestroyWidget(shell ? shell : form);
    }
}

static void on_ssl_cert_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    g_ssl_cert_dialog = NULL;
    g_ssl_cert_text = NULL;
}

void ck_browser_show_ssl_certificate_dialog(Widget toplevel, BrowserTab *tab)
{
    if (!toplevel || !tab) return;
    std::ostringstream info;
    std::string url = tab->current_url.empty() ? tab->pending_url : tab->current_url;
    info << "Address: " << (url.empty() ? "(none)" : url) << "\n";
    info << "Status: " << (tab->security_status.empty() ? "Security: None" : tab->security_status) << "\n";

    if (tab->browser && tab->browser->GetHost()) {
        CefRefPtr<CefNavigationEntry> entry = tab->browser->GetHost()->GetVisibleNavigationEntry();
        if (entry) {
            CefRefPtr<CefSSLStatus> ssl = entry->GetSSLStatus();
            if (ssl && ssl->IsSecureConnection()) {
                CefRefPtr<CefX509Certificate> cert = ssl->GetX509Certificate();
                if (cert) {
                    CefRefPtr<CefX509CertPrincipal> subj = cert->GetSubject();
                    CefRefPtr<CefX509CertPrincipal> iss = cert->GetIssuer();
                    info << "\nCertificate Details:\n";
                    if (subj) {
                        info << "  Subject CN: " << subj->GetCommonName().ToString() << "\n";
                        if (!subj->GetDisplayName().empty()) {
                            info << "  Subject: " << subj->GetDisplayName().ToString() << "\n";
                        }
                    }
                    if (iss) {
                        info << "  Issuer CN: " << iss->GetCommonName().ToString() << "\n";
                        if (!iss->GetDisplayName().empty()) {
                            info << "  Issuer: " << iss->GetDisplayName().ToString() << "\n";
                        }
                    }
                    info << "  Valid From: " << format_cef_basetime(cert->GetValidStart()) << "\n";
                    info << "  Valid Until: " << format_cef_basetime(cert->GetValidExpiry()) << "\n";
                    CefRefPtr<CefBinaryValue> serial = cert->GetSerialNumber();
                    if (serial && serial->GetSize() > 0 && serial->GetSize() <= 64) {
                        info << "  Serial Number: " << format_sha256_hex(serial) << "\n";
                    }
                    CefRefPtr<CefBinaryValue> der = cert->GetDEREncoded();
                    if (der && der->GetSize() > 0) {
                        info << "  DER Size: " << der->GetSize() << " bytes\n";
                    }
                    info << "  Issuer Chain: " << cert->GetIssuerChainSize() << " certificate(s)\n";
                }
            }
        }
    }

    std::string text = info.str();
    if (g_ssl_cert_dialog && g_ssl_cert_text) {
        XmTextSetString(g_ssl_cert_text, const_cast<char *>(text.c_str()));
        XtManageChild(g_ssl_cert_dialog);
        Widget shell = XtParent(g_ssl_cert_dialog);
        if (shell && XtWindow(shell)) {
            XRaiseWindow(XtDisplay(shell), XtWindow(shell));
        }
        return;
    }

    Arg args[6];
    int n = 0;
    XmString title = make_xm("Connection & Certificate Details");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNautoUnmanage, False); n++;
    XtSetArg(args[n], XmNwidth, 580); n++;
    XtSetArg(args[n], XmNheight, 360); n++;
    Widget form = XmCreateFormDialog(toplevel, const_cast<char *>("sslCertDialog"), args, n);
    XmStringFree(title);
    g_ssl_cert_dialog = form;
    XtAddCallback(form, XmNdestroyCallback, on_ssl_cert_destroy, NULL);

    XmString close_xm = make_xm("Close");
    Widget close_btn = XtVaCreateManagedWidget("sslCertCloseBtn",
                                               xmPushButtonWidgetClass, form,
                                               XmNlabelString, close_xm,
                                               XmNmarginWidth, 16,
                                               XmNmarginHeight, 4,
                                               XmNbottomAttachment, XmATTACH_FORM,
                                               XmNbottomOffset, 10,
                                               XmNrightAttachment, XmATTACH_FORM,
                                               XmNrightOffset, 10,
                                               NULL);
    XmStringFree(close_xm);
    XtAddCallback(close_btn, XmNactivateCallback, on_ssl_cert_close, form);

    Arg targs[8];
    int tn = 0;
    XtSetArg(targs[tn], XmNeditMode, XmMULTI_LINE_EDIT); tn++;
    XtSetArg(targs[tn], XmNeditable, False); tn++;
    XtSetArg(targs[tn], XmNcursorPositionVisible, False); tn++;
    XtSetArg(targs[tn], XmNwordWrap, True); tn++;
    XtSetArg(targs[tn], XmNscrollHorizontal, False); tn++;
    XtSetArg(targs[tn], XmNvalue, const_cast<char *>(text.c_str())); tn++;
    Widget txt = XmCreateScrolledText(form, const_cast<char *>("sslCertText"), targs, tn);
    ck_browser_apply_unicode_font(txt);
    XtManageChild(txt);
    g_ssl_cert_text = txt;

    Widget sw = XtParent(txt);
    XtVaSetValues(sw,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNtopOffset, 10,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, close_btn,
                  XmNbottomOffset, 10,
                  NULL);

    ck_browser_configure_dialog(form, close_btn, close_btn);
    XtManageChild(form);
}
