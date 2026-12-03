#include "history_ui.h"

#include <Xm/Form.h>
#include <Xm/LabelG.h>
#include <Xm/List.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/SeparatoG.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>
#include <X11/Shell.h>
#include <X11/keysym.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <set>

#include <include/cef_navigation_entry.h>

extern "C" {
#include "../shared/config_utils.h"
}

#include "bookmark_manager.h"
#include "browser_ui_bridge.h"

namespace {

HistoryManager g_history;
bool g_history_loaded = false;

Widget g_history_dialog = NULL;
Widget g_history_search_field = NULL;
Widget g_history_list = NULL;
std::vector<HistoryEntry> g_history_displayed;

/* Autocomplete popup state */
Widget g_ac_shell = NULL;
Widget g_ac_list = NULL;
Widget g_ac_url_field = NULL;
bool g_ac_visible = false;
bool g_ac_suppress_change = false;
std::vector<std::string> g_ac_urls;

/* Nav history popup */
Widget g_nav_hist_menu = NULL;
std::vector<Widget> g_nav_hist_items;

static XmString make_xm(const std::string &s)
{
    return XmStringCreateLocalized(const_cast<char *>(s.c_str()));
}

static std::string to_lower_str(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back((char)std::tolower(c));
    return out;
}

static std::string format_timestamp(int64_t ts)
{
    if (ts <= 0) return "";
    time_t t = (time_t)ts;
    struct tm tmv;
    localtime_r(&t, &tmv);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmv);
    return std::string(buf);
}

static void refresh_history_list()
{
    if (!g_history_list || !XtIsWidget(g_history_list)) return;
    std::string query;
    if (g_history_search_field) {
        char *q = XmTextFieldGetString(g_history_search_field);
        if (q) {
            query = q;
            XtFree(q);
        }
    }
    g_history_displayed = g_history.search(query, 300);
    XmListDeleteAllItems(g_history_list);
    for (const auto &e : g_history_displayed) {
        std::string label = format_timestamp(e.timestamp);
        if (!label.empty()) label += "  |  ";
        std::string disp_url = ck_browser_format_url_for_display(e.url);
        if (!e.title.empty()) {
            label += e.title + "  —  " + disp_url;
        } else {
            label += disp_url;
        }
        XmString xm = make_xm(label);
        XmListAddItemUnselected(g_history_list, xm, 0);
        XmStringFree(xm);
    }
}

static const HistoryEntry *selected_history_entry()
{
    if (!g_history_list) return nullptr;
    int *pos = NULL;
    int count = 0;
    if (!XmListGetSelectedPos(g_history_list, &pos, &count) || count <= 0) {
        if (pos) XtFree((char *)pos);
        return nullptr;
    }
    int idx = pos[0] - 1;
    XtFree((char *)pos);
    if (idx < 0 || idx >= (int)g_history_displayed.size()) return nullptr;
    return &g_history_displayed[(size_t)idx];
}

static void on_hist_search_changed(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    refresh_history_list();
}

static void on_hist_open_current(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    const HistoryEntry *e = selected_history_entry();
    if (!e || e->url.empty()) return;
    BrowserTab *tab = get_selected_tab();
    if (!tab) {
        open_url_in_new_tab(e->url, true);
    } else {
        load_url_for_tab(tab, e->url);
    }
}

static void on_hist_open_new_tab(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    const HistoryEntry *e = selected_history_entry();
    if (!e || e->url.empty()) return;
    open_url_in_new_tab(e->url, true);
}

static void on_hist_delete(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    const HistoryEntry *e = selected_history_entry();
    if (!e || e->url.empty()) return;
    g_history.removeUrl(e->url);
    refresh_history_list();
}

static void on_hist_clear_all(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    g_history.clearAll();
    refresh_history_list();
}

static void on_hist_close(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    if (g_history_dialog) XtUnmanageChild(g_history_dialog);
}

static void on_hist_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    g_history_dialog = NULL;
    g_history_search_field = NULL;
    g_history_list = NULL;
}

/* First-use Search Engine Prompt dialog */
struct SearchPromptCtx {
    Widget dialog = NULL;
    std::vector<Widget> engine_toggles;
    Widget custom_toggle = NULL;
    Widget custom_field = NULL;
    Widget disable_toggle = NULL;
    std::string query;
    std::function<void(const std::string &)> on_resolved;
    bool resolved = false;
};

static void on_search_prompt_ok(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    SearchPromptCtx *ctx = (SearchPromptCtx *)cd;
    if (!ctx) return;
    if (!ctx->resolved) {
        ctx->resolved = true;
        std::string resolved;
        if (ctx->disable_toggle && XmToggleButtonGetState(ctx->disable_toggle)) {
            config_write_string("ck-browser.conf", "search_engine_mode", "disabled");
            resolved = normalize_url(ctx->query.c_str());
        } else if (ctx->custom_toggle && XmToggleButtonGetState(ctx->custom_toggle)) {
            char *raw = ctx->custom_field ? XmTextFieldGetString(ctx->custom_field) : NULL;
            std::string tmpl = (raw && raw[0]) ? raw : "https://duckduckgo.com/?q=%s";
            if (raw) XtFree(raw);
            config_write_string("ck-browser.conf", "search_engine_mode", "enabled");
            config_write_string("ck-browser.conf", "search_engine_id", "custom");
            config_write_string("ck-browser.conf", "search_engine_url", tmpl.c_str());
            resolved = ck_browser_build_search_url(tmpl, ctx->query);
        } else {
            const auto &presets = ck_browser_search_engine_presets();
            size_t picked = 0;
            for (size_t i = 0; i < ctx->engine_toggles.size() && i < presets.size(); ++i) {
                if (XmToggleButtonGetState(ctx->engine_toggles[i])) {
                    picked = i;
                    break;
                }
            }
            config_write_string("ck-browser.conf", "search_engine_mode", "enabled");
            config_write_string("ck-browser.conf", "search_engine_id", presets[picked].id);
            resolved = ck_browser_build_search_url(presets[picked].url_template, ctx->query);
        }
        if (ctx->on_resolved && !resolved.empty()) {
            ctx->on_resolved(resolved);
        }
    }
    if (ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_search_prompt_cancel(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    SearchPromptCtx *ctx = (SearchPromptCtx *)cd;
    if (ctx && ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_search_prompt_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    delete (SearchPromptCtx *)cd;
}

static void show_first_use_search_prompt(Widget toplevel,
                                         const std::string &query,
                                         std::function<void(const std::string &)> on_resolved)
{
    if (!toplevel) {
        if (on_resolved) on_resolved(normalize_url(query.c_str()));
        return;
    }
    SearchPromptCtx *ctx = new SearchPromptCtx();
    ctx->query = query;
    ctx->on_resolved = std::move(on_resolved);

    Arg args[4];
    int n = 0;
    XmString title = make_xm("Choose Address Bar Search Engine");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNmarginWidth, 16); n++;
    XtSetArg(args[n], XmNmarginHeight, 12); n++;
    Widget form = XmCreateFormDialog(toplevel, const_cast<char *>("searchPromptDialog"), args, n);
    XmStringFree(title);
    ctx->dialog = form;
    XtAddCallback(form, XmNdestroyCallback, on_search_prompt_destroy, ctx);

    std::string intro = "\"" + query + "\" does not look like a URL.\n"
                        "Choose a search engine to use for address bar searches (changeable in Preferences):";
    XmString intro_xm = make_xm(intro);
    Widget hdr = XtVaCreateManagedWidget("searchPromptHeader", xmLabelGadgetClass, form,
                                         XmNlabelString, intro_xm,
                                         XmNalignment, XmALIGNMENT_BEGINNING,
                                         XmNtopAttachment, XmATTACH_FORM,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         NULL);
    XmStringFree(intro_xm);

    Widget radio = XmCreateRadioBox(form, const_cast<char *>("searchPromptRadio"), NULL, 0);
    XtVaSetValues(radio,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, hdr,
                  XmNtopOffset, 10,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(radio);

    const auto &presets = ck_browser_search_engine_presets();
    for (size_t i = 0; i < presets.size(); ++i) {
        std::string lbl = std::string(presets[i].name) + "  (" + presets[i].url_template + ")";
        XmString xm = make_xm(lbl);
        Widget t = XtVaCreateManagedWidget("searchEngineOpt", xmToggleButtonWidgetClass, radio,
                                           XmNlabelString, xm,
                                           XmNset, (i == 0) ? True : False,
                                           NULL);
        XmStringFree(xm);
        ctx->engine_toggles.push_back(t);
    }

    XmString cust_xm = make_xm("Custom search URL template (use %s for query):");
    ctx->custom_toggle = XtVaCreateManagedWidget("searchEngineCustom", xmToggleButtonWidgetClass, radio,
                                                 XmNlabelString, cust_xm,
                                                 XmNset, False,
                                                 NULL);
    XmStringFree(cust_xm);

    XmString dis_xm = make_xm("Disable auto-search (treat input as normal URL / host lookup)");
    ctx->disable_toggle = XtVaCreateManagedWidget("searchEngineDisable", xmToggleButtonWidgetClass, radio,
                                                  XmNlabelString, dis_xm,
                                                  XmNset, False,
                                                  NULL);
    XmStringFree(dis_xm);

    ctx->custom_field = XtVaCreateManagedWidget("searchEngineCustomField", xmTextFieldWidgetClass, form,
                                                XmNcolumns, 44,
                                                XmNvalue, "https://duckduckgo.com/?q=%s",
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, radio,
                                                XmNtopOffset, 6,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNleftOffset, 24,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                NULL);

    Widget btn_row = XmCreateRowColumn(form, const_cast<char *>("searchPromptBtns"), NULL, 0);
    XtVaSetValues(btn_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNspacing, 10,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, ctx->custom_field,
                  XmNtopOffset, 14,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(btn_row);

    XmString ok_xm = make_xm("OK");
    Widget ok_btn = XtVaCreateManagedWidget("searchPromptOk", xmPushButtonWidgetClass, btn_row,
                                            XmNlabelString, ok_xm, NULL);
    XmStringFree(ok_xm);
    XtAddCallback(ok_btn, XmNactivateCallback, on_search_prompt_ok, ctx);

    XmString cancel_xm = make_xm("Cancel");
    Widget cancel_btn = XtVaCreateManagedWidget("searchPromptCancel", xmPushButtonWidgetClass, btn_row,
                                                XmNlabelString, cancel_xm, NULL);
    XmStringFree(cancel_xm);
    XtAddCallback(cancel_btn, XmNactivateCallback, on_search_prompt_cancel, ctx);

    ck_browser_configure_dialog(form, ok_btn, cancel_btn);
    XtManageChild(form);
}

/* Autocomplete helpers */
static void collect_matching_bookmarks(BookmarkGroup *group,
                                       const std::string &needle,
                                       std::vector<std::pair<std::string, std::string>> &out,
                                       std::set<std::string> &seen,
                                       size_t limit)
{
    if (!group || out.size() >= limit) return;
    for (const auto &ep : group->entries) {
        if (!ep || ep->url.empty() || seen.count(ep->url)) continue;
        if (to_lower_str(ep->url).find(needle) != std::string::npos ||
            to_lower_str(ep->name).find(needle) != std::string::npos) {
            seen.insert(ep->url);
            std::string disp_url = ck_browser_format_url_for_display(ep->url);
            out.push_back({ep->name.empty() ? disp_url : ("[Bookmark] " + ep->name + " — " + disp_url), ep->url});
            if (out.size() >= limit) return;
        }
    }
    for (const auto &ch : group->children) {
        collect_matching_bookmarks(ch.get(), needle, out, seen, limit);
        if (out.size() >= limit) return;
    }
}

static void on_ac_item_chosen(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call;
    if (!cbs || cbs->item_position <= 0) return;
    size_t idx = (size_t)(cbs->item_position - 1);
    if (idx >= g_ac_urls.size()) return;
    std::string url = g_ac_urls[idx];
    ck_browser_hide_url_autocomplete();
    if (g_ac_url_field) {
        std::string disp = ck_browser_format_url_for_display(url);
        g_ac_suppress_change = true;
        XmTextFieldSetString(g_ac_url_field, const_cast<char *>(disp.c_str()));
        g_ac_suppress_change = false;
    }
    BrowserTab *tab = get_selected_tab();
    if (!tab) {
        open_url_in_new_tab(url, true);
    } else {
        load_url_for_tab(tab, url);
    }
}

static void on_url_ac_value_changed(Widget w, XtPointer cd, XtPointer call)
{
    (void)cd; (void)call;
    if (g_ac_suppress_change || !g_ac_shell || !g_ac_list || !XtIsRealized(w)) return;
    /* Only show autocomplete when user is actively typing in urlField */
    Widget toplevel = get_toplevel_widget();
    if (!toplevel || XmGetFocusWidget(toplevel) != w) {
        ck_browser_hide_url_autocomplete();
        return;
    }
    char *raw = XmTextFieldGetString(w);
    std::string text = raw ? raw : "";
    if (raw) XtFree(raw);
    if (text.size() < 2) {
        ck_browser_hide_url_autocomplete();
        return;
    }

    std::string needle = to_lower_str(text);
    std::vector<std::pair<std::string, std::string>> items;
    std::set<std::string> seen;
    collect_matching_bookmarks(get_bookmark_root(), needle, items, seen, 4);
    auto hist_hits = g_history.search(text, 8);
    for (const auto &h : hist_hits) {
        if (items.size() >= 8) break;
        if (seen.count(h.url)) continue;
        seen.insert(h.url);
        std::string disp_url = ck_browser_format_url_for_display(h.url);
        std::string lbl = h.title.empty() ? disp_url : (h.title + " — " + disp_url);
        items.push_back({lbl, h.url});
    }
    if (items.empty()) {
        ck_browser_hide_url_autocomplete();
        return;
    }

    g_ac_urls.clear();
    XmListDeleteAllItems(g_ac_list);
    for (const auto &it : items) {
        XmString xm = make_xm(it.first);
        XmListAddItemUnselected(g_ac_list, xm, 0);
        XmStringFree(xm);
        g_ac_urls.push_back(it.second);
    }
    XtVaSetValues(g_ac_list, XmNvisibleItemCount, (int)items.size(), NULL);

    Position rx = 0, ry = 0;
    Dimension fw = 400, fh = 28;
    XtTranslateCoords(w, 0, 0, &rx, &ry);
    XtVaGetValues(w, XmNwidth, &fw, XmNheight, &fh, NULL);
    XtVaSetValues(g_ac_shell,
                  XmNx, rx,
                  XmNy, (Position)(ry + fh),
                  XmNwidth, fw,
                  NULL);
    if (!g_ac_visible) {
        XtPopup(g_ac_shell, XtGrabNone);
        g_ac_visible = true;
    }
}

static void on_url_ac_key_press(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w; (void)cd;
    if (!event || event->type != KeyPress || !g_ac_visible) return;
    KeySym ks = XLookupKeysym(&event->xkey, 0);
    if (ks == XK_Escape) {
        ck_browser_hide_url_autocomplete();
        if (cont) *cont = False;
    } else if (ks == XK_Down && g_ac_list && !g_ac_urls.empty()) {
        int *pos = NULL;
        int cnt = 0;
        int cur = 0;
        if (XmListGetSelectedPos(g_ac_list, &pos, &cnt) && cnt > 0) cur = pos[0];
        if (pos) XtFree((char *)pos);
        int next = (cur < (int)g_ac_urls.size()) ? (cur + 1) : 1;
        XmListSelectPos(g_ac_list, next, False);
        if (cont) *cont = False;
    } else if (ks == XK_Up && g_ac_list && !g_ac_urls.empty()) {
        int *pos = NULL;
        int cnt = 0;
        int cur = 1;
        if (XmListGetSelectedPos(g_ac_list, &pos, &cnt) && cnt > 0) cur = pos[0];
        if (pos) XtFree((char *)pos);
        int prev = (cur > 1) ? (cur - 1) : (int)g_ac_urls.size();
        XmListSelectPos(g_ac_list, prev, False);
        if (cont) *cont = False;
    } else if ((ks == XK_Return || ks == XK_KP_Enter) && g_ac_list) {
        int *pos = NULL;
        int cnt = 0;
        if (XmListGetSelectedPos(g_ac_list, &pos, &cnt) && cnt > 0) {
            int idx = pos[0] - 1;
            XtFree((char *)pos);
            if (idx >= 0 && idx < (int)g_ac_urls.size()) {
                std::string url = g_ac_urls[(size_t)idx];
                std::string disp = ck_browser_format_url_for_display(url);
                ck_browser_hide_url_autocomplete();
                g_ac_suppress_change = true;
                XmTextFieldSetString(g_ac_url_field, const_cast<char *>(disp.c_str()));
                g_ac_suppress_change = false;
                BrowserTab *tab = get_selected_tab();
                if (!tab) open_url_in_new_tab(url, true);
                else load_url_for_tab(tab, url);
                if (cont) *cont = False;
                return;
            }
        } else if (pos) {
            XtFree((char *)pos);
        }
        ck_browser_hide_url_autocomplete();
    }
}

static void on_url_ac_losing_focus(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    ck_browser_hide_url_autocomplete();
}

/* Back/Forward session history visitor */
struct NavJumpItem {
    BrowserTab *tab = nullptr;
    std::string url;
};

static void on_nav_hist_item_activate(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    NavJumpItem *item = (NavJumpItem *)cd;
    if (item && item->tab && !item->url.empty()) {
        load_url_for_tab(item->tab, item->url);
    }
}

static void on_nav_hist_item_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    delete (NavJumpItem *)cd;
}

class NavHistoryVisitor : public CefNavigationEntryVisitor {
public:
    NavHistoryVisitor(Widget anchor, XButtonEvent bev, BrowserTab *tab, bool forward)
        : anchor_(anchor), bev_(bev), tab_(tab), forward_(forward) {}

    bool Visit(CefRefPtr<CefNavigationEntry> entry, bool current, int index, int total) override {
        if (entry) {
            entries_.push_back({entry->GetTitle().ToString(), entry->GetURL().ToString(), current});
        }
        if (index + 1 >= total) {
            showMenu();
        }
        return true;
    }

private:
    struct Item { std::string title; std::string url; bool current; };
    void showMenu() {
        if (!anchor_ || !tab_) return;
        int cur_idx = -1;
        for (size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i].current) { cur_idx = (int)i; break; }
        }
        if (cur_idx < 0) return;
        std::vector<Item> picked;
        if (!forward_) {
            for (int i = cur_idx - 1; i >= 0 && picked.size() < 12; --i) {
                picked.push_back(entries_[(size_t)i]);
            }
        } else {
            for (int i = cur_idx + 1; i < (int)entries_.size() && picked.size() < 12; ++i) {
                picked.push_back(entries_[(size_t)i]);
            }
        }
        if (picked.empty()) return;

        for (Widget w : g_nav_hist_items) {
            if (w) XtDestroyWidget(w);
        }
        g_nav_hist_items.clear();
        if (!g_nav_hist_menu) {
            g_nav_hist_menu = XmCreatePopupMenu(anchor_, const_cast<char *>("navHistPopup"), NULL, 0);
        }
        for (const auto &it : picked) {
            std::string lbl = it.title.empty() ? it.url : it.title;
            if (lbl.size() > 48) lbl = lbl.substr(0, 45) + "...";
            XmString xm = make_xm(lbl);
            Widget mi = XtVaCreateManagedWidget("navHistEntry", xmPushButtonWidgetClass, g_nav_hist_menu,
                                                XmNlabelString, xm, NULL);
            ck_browser_apply_unicode_font(mi);
            XmStringFree(xm);
            NavJumpItem *jump = new NavJumpItem{tab_, it.url};
            XtAddCallback(mi, XmNactivateCallback, on_nav_hist_item_activate, jump);
            XtAddCallback(mi, XmNdestroyCallback, on_nav_hist_item_destroy, jump);
            g_nav_hist_items.push_back(mi);
        }
        XmMenuPosition(g_nav_hist_menu, &bev_);
        XtManageChild(g_nav_hist_menu);
    }

    Widget anchor_;
    XButtonEvent bev_;
    BrowserTab *tab_;
    bool forward_;
    std::vector<Item> entries_;
    IMPLEMENT_REFCOUNTING(NavHistoryVisitor);
};

} // namespace

HistoryManager &ck_browser_history()
{
    if (!g_history_loaded) {
        g_history.load();
        g_history_loaded = true;
    }
    return g_history;
}

void ck_browser_history_init()
{
    (void)ck_browser_history();
}

void ck_browser_record_history_visit(const std::string &url, const std::string &title)
{
    ck_browser_history().recordVisit(url, title);
}

void ck_browser_show_history_dialog(Widget toplevel)
{
    if (!toplevel) return;
    ck_browser_history_init();
    if (g_history_dialog && XtIsWidget(g_history_dialog)) {
        refresh_history_list();
        XtManageChild(g_history_dialog);
        return;
    }

    Arg args[4];
    int n = 0;
    XmString title = make_xm("Browsing History");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNwidth, 680); n++;
    XtSetArg(args[n], XmNheight, 420); n++;
    Widget form = XmCreateFormDialog(toplevel, const_cast<char *>("historyDialog"), args, n);
    XmStringFree(title);
    XtAddCallback(form, XmNdestroyCallback, on_hist_destroy, NULL);

    XmString filter_xm = make_xm("Filter:");
    Widget filter_lbl = XtVaCreateManagedWidget("histFilterLabel", xmLabelGadgetClass, form,
                                                XmNlabelString, filter_xm,
                                                XmNtopAttachment, XmATTACH_FORM,
                                                XmNtopOffset, 12,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNleftOffset, 10,
                                                NULL);
    XmStringFree(filter_xm);

    Widget search_field = XtVaCreateManagedWidget("histFilterField", xmTextFieldWidgetClass, form,
                                                  XmNcolumns, 40,
                                                  XmNtopAttachment, XmATTACH_FORM,
                                                  XmNtopOffset, 8,
                                                  XmNleftAttachment, XmATTACH_WIDGET,
                                                  XmNleftWidget, filter_lbl,
                                                  XmNleftOffset, 8,
                                                  XmNrightAttachment, XmATTACH_FORM,
                                                  XmNrightOffset, 10,
                                                  NULL);
    ck_browser_apply_unicode_font(search_field);
    XtAddCallback(search_field, XmNvalueChangedCallback, on_hist_search_changed, NULL);

    Widget btn_row = XmCreateRowColumn(form, const_cast<char *>("histButtons"), NULL, 0);
    XtVaSetValues(btn_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 8,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNbottomOffset, 10,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  NULL);
    XtManageChild(btn_row);

    auto add_btn = [&](const char *name, const char *label, XtCallbackProc cb) -> Widget {
        XmString xm = make_xm(label);
        Widget b = XtVaCreateManagedWidget(name, xmPushButtonWidgetClass, btn_row,
                                           XmNlabelString, xm,
                                           XmNmarginWidth, 10,
                                           XmNmarginHeight, 4,
                                           NULL);
        XmStringFree(xm);
        XtAddCallback(b, XmNactivateCallback, cb, NULL);
        return b;
    };
    Widget open_btn = add_btn("histOpenBtn", "Open", on_hist_open_current);
    add_btn("histOpenTabBtn", "Open in New Tab", on_hist_open_new_tab);
    add_btn("histDelBtn", "Delete", on_hist_delete);
    add_btn("histClearBtn", "Clear History", on_hist_clear_all);
    Widget close_btn = add_btn("histCloseBtn", "Close", on_hist_close);

    Arg largs[4];
    int ln = 0;
    XtSetArg(largs[ln], XmNselectionPolicy, XmSINGLE_SELECT); ln++;
    XtSetArg(largs[ln], XmNvisibleItemCount, 14); ln++;
    Widget list = XmCreateScrolledList(form, const_cast<char *>("historyList"), largs, ln);
    ck_browser_apply_unicode_font(list);
    XtManageChild(list);
    XtAddCallback(list, XmNdefaultActionCallback, on_hist_open_current, NULL);
    Widget sw = XtParent(list);
    XtVaSetValues(sw,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, search_field,
                  XmNtopOffset, 8,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, btn_row,
                  XmNbottomOffset, 10,
                  NULL);

    g_history_dialog = form;
    g_history_search_field = search_field;
    g_history_list = list;
    refresh_history_list();
    ck_browser_configure_dialog(form, open_btn, close_btn);
    XtManageChild(form);
}

void ck_browser_resolve_or_prompt_omnibox(Widget toplevel,
                                          const std::string &typed,
                                          std::function<void(const std::string &resolved_url)> on_resolved)
{
    if (!on_resolved) return;
    if (ck_browser_input_is_url(typed)) {
        on_resolved(normalize_url(typed.c_str()));
        return;
    }

    char *mode_raw = config_read_string("ck-browser.conf", "search_engine_mode", "ask");
    std::string mode = mode_raw ? mode_raw : "ask";
    if (mode_raw) free(mode_raw);

    if (mode == "disabled") {
        on_resolved(normalize_url(typed.c_str()));
        return;
    }
    if (mode == "enabled") {
        char *id_raw = config_read_string("ck-browser.conf", "search_engine_id", "duckduckgo");
        std::string id = id_raw ? id_raw : "duckduckgo";
        if (id_raw) free(id_raw);
        std::string tmpl;
        if (id == "custom") {
            char *u_raw = config_read_string("ck-browser.conf", "search_engine_url", "https://duckduckgo.com/?q=%s");
            tmpl = u_raw ? u_raw : "https://duckduckgo.com/?q=%s";
            if (u_raw) free(u_raw);
        } else {
            const SearchEnginePreset *p = ck_browser_find_search_preset(id);
            tmpl = p ? p->url_template : "https://duckduckgo.com/?q=%s";
        }
        on_resolved(ck_browser_build_search_url(tmpl, typed));
        return;
    }

    /* First time non-URL input is entered: prompt user with engine list + disable option */
    show_first_use_search_prompt(toplevel, typed, std::move(on_resolved));
}

void ck_browser_attach_url_autocomplete(Widget toplevel, Widget url_field)
{
    if (!toplevel || !url_field) return;
    g_ac_url_field = url_field;
    if (!g_ac_shell) {
        g_ac_shell = XtVaCreatePopupShell("urlAutocompleteShell",
                                          overrideShellWidgetClass,
                                          toplevel,
                                          XmNallowShellResize, True,
                                          NULL);
        g_ac_list = XtVaCreateManagedWidget("urlAutocompleteList",
                                            xmListWidgetClass,
                                            g_ac_shell,
                                            XmNselectionPolicy, XmSINGLE_SELECT,
                                            XmNvisibleItemCount, 6,
                                            NULL);
        ck_browser_apply_unicode_font(g_ac_list);
        XtAddCallback(g_ac_list, XmNsingleSelectionCallback, on_ac_item_chosen, NULL);
        XtAddCallback(g_ac_list, XmNdefaultActionCallback, on_ac_item_chosen, NULL);
    }
    XtAddCallback(url_field, XmNvalueChangedCallback, on_url_ac_value_changed, NULL);
    XtAddCallback(url_field, XmNlosingFocusCallback, on_url_ac_losing_focus, NULL);
    XtAddEventHandler(url_field, KeyPressMask, False, on_url_ac_key_press, NULL);
}

void ck_browser_hide_url_autocomplete()
{
    if (g_ac_shell && g_ac_visible) {
        XtPopdown(g_ac_shell);
        g_ac_visible = false;
    }
}

void ck_browser_show_nav_history_menu(Widget anchor_button,
                                      XButtonEvent *bev,
                                      BrowserTab *tab,
                                      bool forward)
{
    if (!anchor_button || !bev || !tab || !tab->browser || !tab->browser->GetHost()) return;
    tab->browser->GetHost()->GetNavigationEntries(new NavHistoryVisitor(anchor_button, *bev, tab, forward), false);
}
