#include "browser_dialogs.h"

#include <X11/keysym.h>
#include <Xm/DialogS.h>
#include <Xm/FileSB.h>
#include <Xm/Form.h>
#include <Xm/LabelG.h>
#include <Xm/List.h>
#include <Xm/MessageB.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/SelectioB.h>
#include <Xm/SeparatoG.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>

#include <include/cef_cookie.h>
#include <include/cef_task.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <sys/wait.h>
#include <unistd.h>

extern "C" {
#include "../shared/config_utils.h"
}
#include "browser_ui_bridge.h"
#include "cookie_utils.h"
#include "download_utils.h"
#include "permission_store.h"
#include "tab_manager.h"

namespace {

Widget g_dialogs_toplevel = NULL;
Widget g_downloads_status_button = NULL;
Widget g_downloads_dialog = NULL;
Widget g_downloads_list = NULL;
Widget g_dl_pause_btn = NULL;
Widget g_dl_cancel_btn = NULL;
Widget g_dl_open_btn = NULL;
Widget g_dl_folder_btn = NULL;
Widget g_dl_clear_btn = NULL;
PermissionStore g_permission_store;
bool g_permission_store_loaded = false;

struct DownloadRecord {
    uint32_t id = 0;
    std::string filename;
    std::string full_path;
    std::string url;
    int64_t received_bytes = 0;
    int64_t total_bytes = 0;
    int percent = -1;
    bool in_progress = true;
    bool complete = false;
    bool canceled = false;
    bool paused = false;
    CefRefPtr<CefDownloadItemCallback> callback;
};

std::vector<DownloadRecord> g_downloads;

static XmString make_xm(const std::string &s)
{
    return XmStringCreateLocalized(const_cast<char *>(s.c_str()));
}

static void ensure_permissions_loaded()
{
    if (!g_permission_store_loaded) {
        g_permission_store.load();
        g_permission_store_loaded = true;
    }
}

static std::string get_configured_download_dir()
{
    char *cfg = config_read_string("ck-browser.conf", "download_dir", NULL);
    if (cfg && cfg[0] != '\0') {
        std::string res(cfg);
        free(cfg);
        return res;
    }
    if (cfg) free(cfg);
    return ck_browser_default_download_dir();
}

static void refresh_downloads_ui()
{
    int active = 0;
    int pct_sum = 0;
    int pct_count = 0;
    for (const auto &d : g_downloads) {
        if (d.in_progress && !d.complete && !d.canceled) {
            active++;
            int pct = ck_browser_compute_download_percent(d.received_bytes, d.total_bytes, d.percent);
            if (pct >= 0 && pct <= 100) {
                pct_sum += pct;
                pct_count++;
            }
        }
    }
    int avg_pct = (pct_count > 0) ? (pct_sum / pct_count) : -1;
    if (g_downloads_status_button) {
        std::string summary = ck_browser_format_download_summary(active, avg_pct, (int)g_downloads.size());
        XmString xm = make_xm(summary);
        XtVaSetValues(g_downloads_status_button, XmNlabelString, xm, NULL);
        XmStringFree(xm);
    }

    if (g_downloads_list && XtIsWidget(g_downloads_list)) {
        int *sel_pos = NULL;
        int sel_count = 0;
        int keep_pos = 0;
        if (XmListGetSelectedPos(g_downloads_list, &sel_pos, &sel_count) && sel_count > 0) {
            keep_pos = sel_pos[0];
        }
        if (sel_pos) XtFree((char *)sel_pos);

        XmListDeleteAllItems(g_downloads_list);
        if (g_downloads.empty()) {
            XmString placeholder = make_xm("No downloads yet.");
            XmListAddItemUnselected(g_downloads_list, placeholder, 0);
            XmStringFree(placeholder);
        } else {
            for (const auto &d : g_downloads) {
                std::string row = ck_browser_format_download_row(
                    d.filename,
                    d.received_bytes,
                    d.total_bytes,
                    d.percent,
                    d.complete,
                    d.canceled,
                    d.paused);
                XmString xm = make_xm(row);
                XmListAddItemUnselected(g_downloads_list, xm, 0);
                XmStringFree(xm);
            }
            if (keep_pos > 0 && keep_pos <= (int)g_downloads.size()) {
                XmListSelectPos(g_downloads_list, keep_pos, False);
            }
        }
        Boolean has_items = g_downloads.empty() ? False : True;
        if (g_dl_pause_btn) XtSetSensitive(g_dl_pause_btn, has_items);
        if (g_dl_cancel_btn) XtSetSensitive(g_dl_cancel_btn, has_items);
        if (g_dl_open_btn) XtSetSensitive(g_dl_open_btn, has_items);
        if (g_dl_folder_btn) XtSetSensitive(g_dl_folder_btn, has_items);
        if (g_dl_clear_btn) XtSetSensitive(g_dl_clear_btn, has_items);
    }
}

static DownloadRecord *selected_download_record()
{
    if (!g_downloads_list || g_downloads.empty()) return nullptr;
    int *pos = NULL;
    int count = 0;
    if (!XmListGetSelectedPos(g_downloads_list, &pos, &count) || count <= 0) {
        if (pos) XtFree((char *)pos);
        return nullptr;
    }
    int idx = pos[0] - 1;
    XtFree((char *)pos);
    if (idx < 0 || idx >= (int)g_downloads.size()) return nullptr;
    return &g_downloads[(size_t)idx];
}

static void on_dl_pause_resume(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    DownloadRecord *rec = selected_download_record();
    if (!rec || !rec->callback || rec->complete || rec->canceled) return;
    if (rec->paused) {
        rec->callback->Resume();
        rec->paused = false;
    } else {
        rec->callback->Pause();
        rec->paused = true;
    }
    refresh_downloads_ui();
}

static void on_dl_cancel(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    DownloadRecord *rec = selected_download_record();
    if (!rec || !rec->callback || rec->complete || rec->canceled) return;
    rec->callback->Cancel();
    rec->canceled = true;
    rec->in_progress = false;
    refresh_downloads_ui();
}

static void spawn_detached_open(const std::string &target, bool show_in_folder)
{
    if (target.empty()) return;
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        setsid();
        pid_t grand = fork();
        if (grand == 0) {
            if (show_in_folder) {
                execlp("dtfile", "dtfile", "-dir", target.c_str(), (char *)NULL);
                execl("/usr/dt/bin/dtfile", "dtfile", "-dir", target.c_str(), (char *)NULL);
            }
            execlp("xdg-open", "xdg-open", target.c_str(), (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
}

static void on_dl_open_file(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    DownloadRecord *rec = selected_download_record();
    if (!rec || rec->full_path.empty()) return;
    spawn_detached_open(rec->full_path, false);
}

static void on_dl_show_in_folder(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    DownloadRecord *rec = selected_download_record();
    std::string dir;
    if (rec && !rec->full_path.empty()) {
        size_t slash = rec->full_path.rfind('/');
        if (slash != std::string::npos && slash > 0) {
            dir = rec->full_path.substr(0, slash);
        } else if (slash == 0) {
            dir = "/";
        }
    }
    if (dir.empty()) {
        dir = get_configured_download_dir();
    }
    spawn_detached_open(dir, true);
}

static void on_dl_clear_completed(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    g_downloads.erase(
        std::remove_if(g_downloads.begin(), g_downloads.end(),
                       [](const DownloadRecord &r) { return r.complete || r.canceled || !r.in_progress; }),
        g_downloads.end());
    refresh_downloads_ui();
}

static void on_dl_close(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    if (g_downloads_dialog) {
        XtUnmanageChild(g_downloads_dialog);
    }
}

static void on_dl_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    g_downloads_dialog = NULL;
    g_downloads_list = NULL;
    g_dl_pause_btn = NULL;
    g_dl_cancel_btn = NULL;
    g_dl_open_btn = NULL;
    g_dl_folder_btn = NULL;
    g_dl_clear_btn = NULL;
}

/* Save-as prompt context for download_always_ask == 1 */
struct SaveDownloadCtx {
    CefRefPtr<CefBeforeDownloadCallback> callback;
    bool resolved = false;
};

static void on_save_download_ok(Widget w, XtPointer cd, XtPointer call)
{
    SaveDownloadCtx *ctx = (SaveDownloadCtx *)cd;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call;
    char *path = NULL;
    if (ctx && !ctx->resolved && cbs && cbs->value &&
        XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path && path[0]) {
        ctx->resolved = true;
        if (ctx->callback) {
            ctx->callback->Continue(path, false);
        }
    }
    if (path) XtFree(path);
    ck_browser_destroy_dialog_widget(w);
}

static void on_save_download_cancel(Widget w, XtPointer cd, XtPointer call)
{
    (void)call;
    SaveDownloadCtx *ctx = (SaveDownloadCtx *)cd;
    if (ctx && !ctx->resolved) {
        ctx->resolved = true;
    }
    ck_browser_destroy_dialog_widget(w);
}

static void on_save_download_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    delete (SaveDownloadCtx *)cd;
}

/* JS Dialog context */
struct JsDialogCtx {
    CefRefPtr<CefJSDialogCallback> callback;
    bool is_prompt = false;
    bool resolved = false;
};

static void on_js_dialog_ok(Widget w, XtPointer cd, XtPointer call)
{
    JsDialogCtx *ctx = (JsDialogCtx *)cd;
    if (ctx && !ctx->resolved) {
        ctx->resolved = true;
        std::string user_input;
        if (ctx->is_prompt && call) {
            XmSelectionBoxCallbackStruct *cbs = (XmSelectionBoxCallbackStruct *)call;
            char *txt = NULL;
            if (cbs->value && XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &txt) && txt) {
                user_input = txt;
                XtFree(txt);
            }
        }
        if (ctx->callback) {
            ctx->callback->Continue(true, user_input);
        }
    }
    ck_browser_destroy_dialog_widget(w);
}

static void on_js_dialog_cancel(Widget w, XtPointer cd, XtPointer call)
{
    (void)call;
    JsDialogCtx *ctx = (JsDialogCtx *)cd;
    if (ctx && !ctx->resolved) {
        ctx->resolved = true;
        if (ctx->callback) {
            ctx->callback->Continue(false, "");
        }
    }
    ck_browser_destroy_dialog_widget(w);
}

static void on_js_dialog_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    JsDialogCtx *ctx = (JsDialogCtx *)cd;
    if (ctx && !ctx->resolved && ctx->callback) {
        ctx->resolved = true;
        ctx->callback->Continue(false, "");
    }
    delete ctx;
}

/* File chooser context */
struct FileDialogCtx {
    CefRefPtr<CefFileDialogCallback> callback;
    bool resolved = false;
};

static void on_file_dialog_ok(Widget w, XtPointer cd, XtPointer call)
{
    FileDialogCtx *ctx = (FileDialogCtx *)cd;
    XmFileSelectionBoxCallbackStruct *cbs = (XmFileSelectionBoxCallbackStruct *)call;
    char *path = NULL;
    if (ctx && !ctx->resolved && cbs && cbs->value &&
        XmStringGetLtoR(cbs->value, XmFONTLIST_DEFAULT_TAG, &path) && path && path[0]) {
        ctx->resolved = true;
        std::vector<CefString> files;
        files.push_back(CefString(path));
        if (ctx->callback) {
            ctx->callback->Continue(files);
        }
    }
    if (path) XtFree(path);
    ck_browser_destroy_dialog_widget(w);
}

static void on_file_dialog_cancel(Widget w, XtPointer cd, XtPointer call)
{
    (void)call;
    FileDialogCtx *ctx = (FileDialogCtx *)cd;
    if (ctx && !ctx->resolved) {
        ctx->resolved = true;
        if (ctx->callback) ctx->callback->Cancel();
    }
    ck_browser_destroy_dialog_widget(w);
}

static void on_file_dialog_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    FileDialogCtx *ctx = (FileDialogCtx *)cd;
    if (ctx && !ctx->resolved && ctx->callback) {
        ctx->resolved = true;
        ctx->callback->Cancel();
    }
    delete ctx;
}

/* HTTP Auth dialog context */
struct AuthDialogCtx {
    Widget dialog = NULL;
    Widget user_field = NULL;
    Widget pass_field = NULL;
    std::string password_real;
    CefRefPtr<CefAuthCallback> callback;
    bool resolved = false;
};

static void on_auth_pass_modify(Widget w, XtPointer cd, XtPointer call)
{
    (void)w;
    AuthDialogCtx *ctx = (AuthDialogCtx *)cd;
    XmTextVerifyCallbackStruct *cbs = (XmTextVerifyCallbackStruct *)call;
    if (!ctx || !cbs) return;
    if (cbs->startPos < cbs->endPos) {
        size_t start = (size_t)cbs->startPos;
        size_t len = (size_t)(cbs->endPos - cbs->startPos);
        if (start <= ctx->password_real.size()) {
            ctx->password_real.erase(start, std::min(len, ctx->password_real.size() - start));
        }
    }
    if (cbs->text && cbs->text->length > 0 && cbs->text->ptr) {
        size_t start = std::min((size_t)cbs->startPos, ctx->password_real.size());
        ctx->password_real.insert(start, cbs->text->ptr, (size_t)cbs->text->length);
        for (int i = 0; i < cbs->text->length; ++i) {
            cbs->text->ptr[i] = '*';
        }
    }
}

static void on_auth_ok(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    AuthDialogCtx *ctx = (AuthDialogCtx *)cd;
    if (!ctx) return;
    if (!ctx->resolved) {
        ctx->resolved = true;
        char *u = ctx->user_field ? XmTextFieldGetString(ctx->user_field) : NULL;
        std::string user = u ? u : "";
        if (u) XtFree(u);
        if (ctx->callback) {
            ctx->callback->Continue(user, ctx->password_real);
        }
    }
    if (ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_auth_cancel(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    AuthDialogCtx *ctx = (AuthDialogCtx *)cd;
    if (!ctx) return;
    if (!ctx->resolved) {
        ctx->resolved = true;
        if (ctx->callback) ctx->callback->Cancel();
    }
    if (ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_auth_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    AuthDialogCtx *ctx = (AuthDialogCtx *)cd;
    if (ctx && !ctx->resolved && ctx->callback) {
        ctx->resolved = true;
        ctx->callback->Cancel();
    }
    delete ctx;
}

/* Site Permission dialog context */
struct PermDialogCtx {
    Widget dialog = NULL;
    Widget remember_toggle = NULL;
    std::string origin;
    std::string perm_label;
    CefRefPtr<CefPermissionPromptCallback> callback;
    bool resolved = false;
};

static void resolve_perm_dialog(PermDialogCtx *ctx, bool allow)
{
    if (!ctx || ctx->resolved) return;
    ctx->resolved = true;
    if (ctx->remember_toggle && XmToggleButtonGetState(ctx->remember_toggle)) {
        ensure_permissions_loaded();
        g_permission_store.remember(ctx->origin, ctx->perm_label, allow);
    }
    if (ctx->callback) {
        ctx->callback->Continue(allow ? CEF_PERMISSION_RESULT_ACCEPT : CEF_PERMISSION_RESULT_DENY);
    }
    if (ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_perm_allow(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    resolve_perm_dialog((PermDialogCtx *)cd, true);
}

static void on_perm_deny(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    resolve_perm_dialog((PermDialogCtx *)cd, false);
}

static void on_perm_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    PermDialogCtx *ctx = (PermDialogCtx *)cd;
    if (ctx && !ctx->resolved && ctx->callback) {
        ctx->resolved = true;
        ctx->callback->Continue(CEF_PERMISSION_RESULT_DISMISS);
    }
    delete ctx;
}

} // namespace

void ck_browser_dialogs_init(Widget toplevel)
{
    g_dialogs_toplevel = toplevel;
    ensure_permissions_loaded();
}

void ck_browser_dialogs_register_downloads_button(Widget button)
{
    g_downloads_status_button = button;
    refresh_downloads_ui();
}

void ck_browser_clear_saved_permissions()
{
    ensure_permissions_loaded();
    g_permission_store.clearAll();
}

void ck_browser_show_downloads_dialog()
{
    if (!g_dialogs_toplevel) return;
    if (g_downloads_dialog && XtIsWidget(g_downloads_dialog)) {
        refresh_downloads_ui();
        XtManageChild(g_downloads_dialog);
        return;
    }

    Arg args[4];
    int n = 0;
    XmString title = make_xm("Downloads");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNwidth, 780); n++;
    XtSetArg(args[n], XmNheight, 380); n++;
    Widget form = XmCreateFormDialog(g_dialogs_toplevel, const_cast<char *>("downloadsDialog"), args, n);
    XmStringFree(title);
    XtAddCallback(form, XmNdestroyCallback, on_dl_destroy, NULL);

    Widget btn_row = XmCreateRowColumn(form, const_cast<char *>("downloadsButtons"), NULL, 0);
    XtVaSetValues(btn_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 6,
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
                                           XmNmarginWidth, 8,
                                           XmNmarginHeight, 4,
                                           NULL);
        XmStringFree(xm);
        XtAddCallback(b, XmNactivateCallback, cb, NULL);
        return b;
    };
    g_dl_pause_btn = add_btn("dlPauseBtn", "Pause / Resume", on_dl_pause_resume);
    g_dl_cancel_btn = add_btn("dlCancelBtn", "Cancel", on_dl_cancel);
    g_dl_open_btn = add_btn("dlOpenBtn", "Open File", on_dl_open_file);
    g_dl_folder_btn = add_btn("dlFolderBtn", "Show in Folder", on_dl_show_in_folder);
    g_dl_clear_btn = add_btn("dlClearBtn", "Clear Completed", on_dl_clear_completed);
    Widget close_btn = add_btn("dlCloseBtn", "Close", on_dl_close);

    Arg largs[4];
    int ln = 0;
    XtSetArg(largs[ln], XmNselectionPolicy, XmSINGLE_SELECT); ln++;
    XtSetArg(largs[ln], XmNvisibleItemCount, 12); ln++;
    Widget list = XmCreateScrolledList(form, const_cast<char *>("downloadsList"), largs, ln);
    ck_browser_apply_unicode_font(list);
    XtManageChild(list);
    Widget sw = XtParent(list);
    XtVaSetValues(sw,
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

    g_downloads_dialog = form;
    g_downloads_list = list;
    refresh_downloads_ui();
    ck_browser_configure_dialog(form, g_dl_open_btn, close_btn);
    XtManageChild(form);
}

bool ck_browser_handle_before_download(CefRefPtr<CefDownloadItem> item,
                                       const CefString &suggested_name,
                                       CefRefPtr<CefBeforeDownloadCallback> callback)
{
    if (!item || !callback) return false;
    std::string safe = ck_browser_sanitize_filename(suggested_name.ToString());
    std::string dir = get_configured_download_dir();
    std::string target = ck_browser_unique_download_path(dir, safe);

    bool always_ask = config_read_int_map("ck-browser.conf", "download_always_ask", 0) != 0;
    if (always_ask && g_dialogs_toplevel) {
        SaveDownloadCtx *ctx = new SaveDownloadCtx();
        ctx->callback = callback;
        Widget dlg = XmCreateFileSelectionDialog(g_dialogs_toplevel, const_cast<char *>("saveDownloadDialog"), NULL, 0);
        XmString title = make_xm("Save Download As");
        XmString dir_xm = make_xm(dir);
        XmString val_xm = make_xm(target);
        XtVaSetValues(dlg,
                      XmNdialogTitle, title,
                      XmNdirectory, dir_xm,
                      XmNdirSpec, val_xm,
                      NULL);
        XmStringFree(title);
        XmStringFree(dir_xm);
        XmStringFree(val_xm);
        XtAddCallback(dlg, XmNokCallback, on_save_download_ok, ctx);
        XtAddCallback(dlg, XmNcancelCallback, on_save_download_cancel, ctx);
        XtAddCallback(dlg, XmNdestroyCallback, on_save_download_destroy, ctx);
        ck_browser_configure_dialog(dlg,
                                    XmFileSelectionBoxGetChild(dlg, XmDIALOG_OK_BUTTON),
                                    XmFileSelectionBoxGetChild(dlg, XmDIALOG_CANCEL_BUTTON));
        XtManageChild(dlg);
        return true;
    }

    callback->Continue(target, false);
    set_status_label_text(("Downloading " + safe + " to " + dir).c_str());
    return true;
}

void ck_browser_handle_download_updated(CefRefPtr<CefDownloadItem> item,
                                        CefRefPtr<CefDownloadItemCallback> callback)
{
    if (!item) return;
    uint32_t id = item->GetId();
    DownloadRecord *rec = nullptr;
    for (auto &d : g_downloads) {
        if (d.id == id) {
            rec = &d;
            break;
        }
    }
    if (!rec) {
        g_downloads.push_back(DownloadRecord{});
        rec = &g_downloads.back();
        rec->id = id;
    }
    std::string full = item->GetFullPath().ToString();
    if (!full.empty()) {
        rec->full_path = full;
        rec->filename = ck_browser_sanitize_filename(full);
    } else if (rec->filename.empty()) {
        rec->filename = ck_browser_sanitize_filename(item->GetSuggestedFileName().ToString());
    }
    rec->url = item->GetURL().ToString();
    rec->received_bytes = item->GetReceivedBytes();
    rec->total_bytes = item->GetTotalBytes();
    rec->percent = item->GetPercentComplete();
    rec->in_progress = item->IsInProgress();
    rec->complete = item->IsComplete();
    rec->canceled = item->IsCanceled();
    rec->callback = callback;
    if (rec->complete) {
        set_status_label_text(("Downloaded: " + rec->filename).c_str());
    }
    refresh_downloads_ui();
}

bool ck_browser_handle_js_dialog(const std::string &origin_url,
                                 CefJSDialogHandler::JSDialogType dialog_type,
                                 const std::string &message_text,
                                 const std::string &default_prompt_text,
                                 CefRefPtr<CefJSDialogCallback> callback)
{
    if (!g_dialogs_toplevel || !callback) return false;
    JsDialogCtx *ctx = new JsDialogCtx();
    ctx->callback = callback;
    ctx->is_prompt = (dialog_type == JSDIALOGTYPE_PROMPT);

    std::string title_str = origin_url.empty() ? "Page Message" : ("Page Message — " + origin_url);
    XmString title = make_xm(title_str);
    XmString msg = make_xm(message_text);

    Widget dlg = NULL;
    if (dialog_type == JSDIALOGTYPE_PROMPT) {
        dlg = XmCreatePromptDialog(g_dialogs_toplevel, const_cast<char *>("jsPromptDialog"), NULL, 0);
        XmString def = make_xm(default_prompt_text);
        XtVaSetValues(dlg,
                      XmNdialogTitle, title,
                      XmNselectionLabelString, msg,
                      XmNtextString, def,
                      NULL);
        XmStringFree(def);
    } else if (dialog_type == JSDIALOGTYPE_CONFIRM) {
        dlg = XmCreateQuestionDialog(g_dialogs_toplevel, const_cast<char *>("jsConfirmDialog"), NULL, 0);
        XtVaSetValues(dlg, XmNdialogTitle, title, XmNmessageString, msg, NULL);
    } else {
        dlg = XmCreateInformationDialog(g_dialogs_toplevel, const_cast<char *>("jsAlertDialog"), NULL, 0);
        XtVaSetValues(dlg, XmNdialogTitle, title, XmNmessageString, msg, NULL);
        Widget cancel_b = XmMessageBoxGetChild(dlg, XmDIALOG_CANCEL_BUTTON);
        if (cancel_b) XtUnmanageChild(cancel_b);
    }
    XmStringFree(title);
    XmStringFree(msg);

    XtAddCallback(dlg, XmNokCallback, on_js_dialog_ok, ctx);
    XtAddCallback(dlg, XmNcancelCallback, on_js_dialog_cancel, ctx);
    XtAddCallback(dlg, XmNdestroyCallback, on_js_dialog_destroy, ctx);
    if (dialog_type == JSDIALOGTYPE_PROMPT) {
        ck_browser_configure_dialog(dlg,
                                    XmSelectionBoxGetChild(dlg, XmDIALOG_OK_BUTTON),
                                    XmSelectionBoxGetChild(dlg, XmDIALOG_CANCEL_BUTTON));
    } else if (dialog_type == JSDIALOGTYPE_CONFIRM) {
        ck_browser_configure_dialog(dlg,
                                    XmMessageBoxGetChild(dlg, XmDIALOG_OK_BUTTON),
                                    XmMessageBoxGetChild(dlg, XmDIALOG_CANCEL_BUTTON));
    } else {
        Widget ok_b = XmMessageBoxGetChild(dlg, XmDIALOG_OK_BUTTON);
        ck_browser_configure_dialog(dlg, ok_b, ok_b);
    }
    XtManageChild(dlg);
    return true;
}

bool ck_browser_handle_before_unload_dialog(const std::string &message_text,
                                            bool is_reload,
                                            CefRefPtr<CefJSDialogCallback> callback)
{
    if (!g_dialogs_toplevel || !callback) return false;
    std::string text = message_text.empty()
                           ? (is_reload ? "Reload this page? Changes you made may not be saved."
                                        : "Leave this page? Changes you made may not be saved.")
                           : message_text;
    return ck_browser_handle_js_dialog("Confirm Navigation", JSDIALOGTYPE_CONFIRM, text, "", callback);
}

bool ck_browser_handle_file_dialog(CefDialogHandler::FileDialogMode mode,
                                   const std::string &title,
                                   const std::string &default_file_path,
                                   CefRefPtr<CefFileDialogCallback> callback)
{
    if (!g_dialogs_toplevel || !callback) return false;
    FileDialogCtx *ctx = new FileDialogCtx();
    ctx->callback = callback;

    Widget dlg = XmCreateFileSelectionDialog(g_dialogs_toplevel, const_cast<char *>("cefFileDialog"), NULL, 0);
    std::string dlg_title = title.empty()
                                ? ((mode == FILE_DIALOG_SAVE) ? "Save File" : "Select File")
                                : title;
    XmString title_xm = make_xm(dlg_title);
    XtVaSetValues(dlg, XmNdialogTitle, title_xm, NULL);
    XmStringFree(title_xm);
    if (!default_file_path.empty()) {
        XmString def_xm = make_xm(default_file_path);
        XtVaSetValues(dlg, XmNdirSpec, def_xm, NULL);
        XmStringFree(def_xm);
    }
    if (mode == FILE_DIALOG_OPEN_FOLDER) {
        XtVaSetValues(dlg, XmNfileTypeMask, XmFILE_DIRECTORY, NULL);
    }
    XtAddCallback(dlg, XmNokCallback, on_file_dialog_ok, ctx);
    XtAddCallback(dlg, XmNcancelCallback, on_file_dialog_cancel, ctx);
    XtAddCallback(dlg, XmNdestroyCallback, on_file_dialog_destroy, ctx);
    ck_browser_configure_dialog(dlg,
                                XmFileSelectionBoxGetChild(dlg, XmDIALOG_OK_BUTTON),
                                XmFileSelectionBoxGetChild(dlg, XmDIALOG_CANCEL_BUTTON));
    XtManageChild(dlg);
    return true;
}

bool ck_browser_handle_auth_credentials(const std::string &host,
                                        int port,
                                        const std::string &realm,
                                        CefRefPtr<CefAuthCallback> callback)
{
    if (!g_dialogs_toplevel || !callback) return false;
    AuthDialogCtx *ctx = new AuthDialogCtx();
    ctx->callback = callback;

    Arg args[4];
    int n = 0;
    XmString title = make_xm("Authentication Required");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNmarginWidth, 14); n++;
    XtSetArg(args[n], XmNmarginHeight, 12); n++;
    Widget form = XmCreateFormDialog(g_dialogs_toplevel, const_cast<char *>("httpAuthDialog"), args, n);
    XmStringFree(title);
    ctx->dialog = form;
    XtAddCallback(form, XmNdestroyCallback, on_auth_destroy, ctx);

    std::string prompt = "Sign in to " + host + (port > 0 ? (":" + std::to_string(port)) : "");
    if (!realm.empty()) prompt += " (" + realm + ")";
    XmString prompt_xm = make_xm(prompt);
    Widget hdr = XtVaCreateManagedWidget("authHeader", xmLabelGadgetClass, form,
                                         XmNlabelString, prompt_xm,
                                         XmNtopAttachment, XmATTACH_FORM,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         NULL);
    XmStringFree(prompt_xm);

    XmString u_xm = make_xm("Username:");
    Widget u_lbl = XtVaCreateManagedWidget("authUserLabel", xmLabelGadgetClass, form,
                                           XmNlabelString, u_xm,
                                           XmNtopAttachment, XmATTACH_WIDGET,
                                           XmNtopWidget, hdr,
                                           XmNtopOffset, 12,
                                           XmNleftAttachment, XmATTACH_FORM,
                                           NULL);
    XmStringFree(u_xm);

    ctx->user_field = XtVaCreateManagedWidget("authUserField", xmTextFieldWidgetClass, form,
                                              XmNcolumns, 28,
                                              XmNtopAttachment, XmATTACH_WIDGET,
                                              XmNtopWidget, hdr,
                                              XmNtopOffset, 8,
                                              XmNleftAttachment, XmATTACH_WIDGET,
                                              XmNleftWidget, u_lbl,
                                              XmNleftOffset, 8,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              NULL);

    XmString p_xm = make_xm("Password:");
    Widget p_lbl = XtVaCreateManagedWidget("authPassLabel", xmLabelGadgetClass, form,
                                           XmNlabelString, p_xm,
                                           XmNtopAttachment, XmATTACH_WIDGET,
                                           XmNtopWidget, ctx->user_field,
                                           XmNtopOffset, 12,
                                           XmNleftAttachment, XmATTACH_FORM,
                                           NULL);
    XmStringFree(p_xm);

    ctx->pass_field = XtVaCreateManagedWidget("authPassField", xmTextFieldWidgetClass, form,
                                              XmNcolumns, 28,
                                              XmNtopAttachment, XmATTACH_WIDGET,
                                              XmNtopWidget, ctx->user_field,
                                              XmNtopOffset, 8,
                                              XmNleftAttachment, XmATTACH_WIDGET,
                                              XmNleftWidget, p_lbl,
                                              XmNleftOffset, 8,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              NULL);
    XtAddCallback(ctx->pass_field, XmNmodifyVerifyCallback, on_auth_pass_modify, ctx);
    XtAddCallback(ctx->pass_field, XmNactivateCallback, on_auth_ok, ctx);

    Widget row = XmCreateRowColumn(form, const_cast<char *>("authButtons"), NULL, 0);
    XtVaSetValues(row,
                  XmNorientation, XmHORIZONTAL,
                  XmNspacing, 10,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, ctx->pass_field,
                  XmNtopOffset, 14,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(row);

    XmString ok_xm = make_xm("Sign In");
    Widget ok_btn = XtVaCreateManagedWidget("authOk", xmPushButtonWidgetClass, row,
                                            XmNlabelString, ok_xm, NULL);
    XmStringFree(ok_xm);
    XtAddCallback(ok_btn, XmNactivateCallback, on_auth_ok, ctx);

    XmString cancel_xm = make_xm("Cancel");
    Widget cancel_btn = XtVaCreateManagedWidget("authCancel", xmPushButtonWidgetClass, row,
                                                XmNlabelString, cancel_xm, NULL);
    XmStringFree(cancel_xm);
    XtAddCallback(cancel_btn, XmNactivateCallback, on_auth_cancel, ctx);

    ck_browser_configure_dialog(form, ok_btn, cancel_btn);
    XtManageChild(form);
    return true;
}

bool ck_browser_handle_permission_prompt(const std::string &origin,
                                         uint32_t requested_permissions,
                                         CefRefPtr<CefPermissionPromptCallback> callback)
{
    if (!callback) return false;
    std::string label = ck_browser_permission_mask_label(requested_permissions);
    ensure_permissions_loaded();
    PermissionDecision saved = g_permission_store.lookup(origin, label);
    if (saved == PermissionDecision::Allow) {
        callback->Continue(CEF_PERMISSION_RESULT_ACCEPT);
        return true;
    }
    if (saved == PermissionDecision::Deny) {
        callback->Continue(CEF_PERMISSION_RESULT_DENY);
        return true;
    }
    if (!g_dialogs_toplevel) return false;

    PermDialogCtx *ctx = new PermDialogCtx();
    ctx->origin = origin;
    ctx->perm_label = label;
    ctx->callback = callback;

    Arg args[4];
    int n = 0;
    XmString title = make_xm("Site Permission Request");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNmarginWidth, 14); n++;
    XtSetArg(args[n], XmNmarginHeight, 12); n++;
    Widget form = XmCreateFormDialog(g_dialogs_toplevel, const_cast<char *>("permPromptDialog"), args, n);
    XmStringFree(title);
    ctx->dialog = form;
    XtAddCallback(form, XmNdestroyCallback, on_perm_destroy, ctx);

    std::string msg = origin + " wants to access: " + label;
    XmString msg_xm = make_xm(msg);
    Widget lbl = XtVaCreateManagedWidget("permMsg", xmLabelGadgetClass, form,
                                         XmNlabelString, msg_xm,
                                         XmNtopAttachment, XmATTACH_FORM,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         NULL);
    XmStringFree(msg_xm);

    XmString rem_xm = make_xm("Remember this decision for this site");
    ctx->remember_toggle = XtVaCreateManagedWidget("permRemember", xmToggleButtonWidgetClass, form,
                                                   XmNlabelString, rem_xm,
                                                   XmNset, False,
                                                   XmNtopAttachment, XmATTACH_WIDGET,
                                                   XmNtopWidget, lbl,
                                                   XmNtopOffset, 10,
                                                   XmNleftAttachment, XmATTACH_FORM,
                                                   NULL);
    XmStringFree(rem_xm);

    Widget row = XmCreateRowColumn(form, const_cast<char *>("permButtons"), NULL, 0);
    XtVaSetValues(row,
                  XmNorientation, XmHORIZONTAL,
                  XmNspacing, 10,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, ctx->remember_toggle,
                  XmNtopOffset, 14,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(row);

    XmString allow_xm = make_xm("Allow");
    Widget allow_btn = XtVaCreateManagedWidget("permAllow", xmPushButtonWidgetClass, row,
                                               XmNlabelString, allow_xm, NULL);
    XmStringFree(allow_xm);
    XtAddCallback(allow_btn, XmNactivateCallback, on_perm_allow, ctx);

    XmString deny_xm = make_xm("Deny");
    Widget deny_btn = XtVaCreateManagedWidget("permDeny", xmPushButtonWidgetClass, row,
                                              XmNlabelString, deny_xm, NULL);
    XmStringFree(deny_xm);
    XtAddCallback(deny_btn, XmNactivateCallback, on_perm_deny, ctx);

    ck_browser_configure_dialog(form, allow_btn, deny_btn);
    XtManageChild(form);
    return true;
}

namespace {
std::set<std::string> g_session_cert_overrides;

struct CertErrorCtx {
    Widget dialog = NULL;
    std::string host;
    CefRefPtr<CefCallback> callback;
    bool resolved = false;
};

static void on_cert_proceed(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    CertErrorCtx *ctx = (CertErrorCtx *)cd;
    if (ctx && !ctx->resolved) {
        ctx->resolved = true;
        if (!ctx->host.empty()) {
            g_session_cert_overrides.insert(ctx->host);
        }
        if (ctx->callback) ctx->callback->Continue();
    }
    if (ctx && ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_cert_goback(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    CertErrorCtx *ctx = (CertErrorCtx *)cd;
    if (ctx && !ctx->resolved) {
        ctx->resolved = true;
        if (ctx->callback) ctx->callback->Cancel();
    }
    if (ctx && ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
}

static void on_cert_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    CertErrorCtx *ctx = (CertErrorCtx *)cd;
    if (ctx && !ctx->resolved && ctx->callback) {
        ctx->resolved = true;
        ctx->callback->Cancel();
    }
    delete ctx;
}
} // namespace

bool ck_browser_handle_certificate_error(int cert_error,
                                         const std::string &request_url,
                                         CefRefPtr<CefCallback> callback)
{
    if (!callback) return false;
    std::string host = extract_host_from_url(request_url);
    if (!host.empty() && g_session_cert_overrides.count(host) > 0) {
        callback->Continue();
        return true;
    }
    if (!g_dialogs_toplevel) return false;

    CertErrorCtx *ctx = new CertErrorCtx();
    ctx->host = host;
    ctx->callback = callback;

    Widget dlg = XmCreateWarningDialog(g_dialogs_toplevel, const_cast<char *>("certErrorDialog"), NULL, 0);
    ctx->dialog = dlg;

    std::string msg = "Your connection to " + (host.empty() ? request_url : host) + " is not private.\n\n"
                      "Certificate error code: " + std::to_string(cert_error) + "\n"
                      "Proceeding will allow this certificate for the current session only.";
    XmString title = make_xm("Security Warning — Invalid Certificate");
    XmString msg_xm = make_xm(msg);
    XmString safe_xm = make_xm("Go Back (Safe)");
    XmString unsafe_xm = make_xm("Proceed Anyway (Unsafe)");
    XtVaSetValues(dlg,
                  XmNdialogTitle, title,
                  XmNmessageString, msg_xm,
                  XmNokLabelString, safe_xm,
                  XmNcancelLabelString, unsafe_xm,
                  XmNdefaultButtonType, XmDIALOG_OK_BUTTON,
                  NULL);
    XmStringFree(title);
    XmStringFree(msg_xm);
    XmStringFree(safe_xm);
    XmStringFree(unsafe_xm);

    Widget help_b = XmMessageBoxGetChild(dlg, XmDIALOG_HELP_BUTTON);
    if (help_b) XtUnmanageChild(help_b);

    XtAddCallback(dlg, XmNokCallback, on_cert_goback, ctx);
    XtAddCallback(dlg, XmNcancelCallback, on_cert_proceed, ctx);
    XtAddCallback(dlg, XmNdestroyCallback, on_cert_destroy, ctx);
    Widget safe_btn = XmMessageBoxGetChild(dlg, XmDIALOG_OK_BUTTON);
    ck_browser_configure_dialog(dlg, safe_btn, safe_btn);
    XtManageChild(dlg);
    return true;
}

/* =========================================================================
 * Per-Site Cookie & Storage Inspector
 * ========================================================================= */
namespace {

struct CookieInspectorState {
    Widget dialog = NULL;
    Widget filter_field = NULL;
    Widget summary_label = NULL;
    Widget site_list = NULL;
    Widget detail_list = NULL;
    Widget delete_site_btn = NULL;
    Widget clear_all_btn = NULL;
    std::vector<CookieEntrySummary> all_cookies;
    std::vector<CookieSiteGroup> filtered_groups;
    std::string selected_site;
    uint64_t generation = 0;
};

CookieInspectorState g_cookie_inspector;

static void refresh_cookie_inspector_details()
{
    if (!g_cookie_inspector.detail_list || !XtIsWidget(g_cookie_inspector.detail_list)) return;
    XmListDeleteAllItems(g_cookie_inspector.detail_list);

    const CookieSiteGroup *selected = nullptr;
    for (const auto &g : g_cookie_inspector.filtered_groups) {
        if (g.site == g_cookie_inspector.selected_site) {
            selected = &g;
            break;
        }
    }
    if (!selected) {
        XmString hint = make_xm("Select a site above to inspect its cookies.");
        XmListAddItemUnselected(g_cookie_inspector.detail_list, hint, 0);
        XmStringFree(hint);
        if (g_cookie_inspector.delete_site_btn) {
            XtSetSensitive(g_cookie_inspector.delete_site_btn, False);
        }
        return;
    }

    for (const auto &c : selected->cookies) {
        XmString xm = make_xm(ck_browser_format_cookie_detail(c));
        XmListAddItemUnselected(g_cookie_inspector.detail_list, xm, 0);
        XmStringFree(xm);
    }
    if (g_cookie_inspector.delete_site_btn) {
        XtSetSensitive(g_cookie_inspector.delete_site_btn, True);
    }
}

static void refresh_cookie_inspector_lists()
{
    if (!g_cookie_inspector.dialog || !g_cookie_inspector.site_list) return;
    std::string query;
    if (g_cookie_inspector.filter_field) {
        char *raw = XmTextFieldGetString(g_cookie_inspector.filter_field);
        if (raw) {
            query = raw;
            XtFree(raw);
        }
    }
    g_cookie_inspector.filtered_groups =
        ck_browser_group_cookies_by_site(g_cookie_inspector.all_cookies, query);

    XmListDeleteAllItems(g_cookie_inspector.site_list);
    if (g_cookie_inspector.summary_label) {
        std::string summary = std::to_string(g_cookie_inspector.filtered_groups.size()) +
                              " site(s), " + std::to_string(g_cookie_inspector.all_cookies.size()) +
                              " total cookie(s)";
        XmString xm = make_xm(summary);
        XtVaSetValues(g_cookie_inspector.summary_label, XmNlabelString, xm, NULL);
        XmStringFree(xm);
    }

    int select_pos = 0;
    if (g_cookie_inspector.filtered_groups.empty()) {
        XmString empty_xm = make_xm(query.empty() ? "No cookies stored." : "No matching sites.");
        XmListAddItemUnselected(g_cookie_inspector.site_list, empty_xm, 0);
        XmStringFree(empty_xm);
        g_cookie_inspector.selected_site.clear();
    } else {
        for (size_t i = 0; i < g_cookie_inspector.filtered_groups.size(); ++i) {
            const auto &g = g_cookie_inspector.filtered_groups[i];
            std::string row = g.site + "  (" + std::to_string(g.cookies.size()) +
                              (g.cookies.size() == 1 ? " cookie)" : " cookies)");
            XmString xm = make_xm(row);
            XmListAddItemUnselected(g_cookie_inspector.site_list, xm, 0);
            XmStringFree(xm);
            if (!g_cookie_inspector.selected_site.empty() && g.site == g_cookie_inspector.selected_site) {
                select_pos = (int)i + 1;
            }
        }
        if (select_pos == 0) {
            select_pos = 1;
            g_cookie_inspector.selected_site = g_cookie_inspector.filtered_groups[0].site;
        }
        XmListSelectPos(g_cookie_inspector.site_list, select_pos, False);
    }
    if (g_cookie_inspector.clear_all_btn) {
        XtSetSensitive(g_cookie_inspector.clear_all_btn,
                       g_cookie_inspector.all_cookies.empty() ? False : True);
    }
    refresh_cookie_inspector_details();
}

class CookieUiApplyTask : public CefTask {
public:
    CookieUiApplyTask(uint64_t gen, std::vector<CookieEntrySummary> cookies)
        : generation_(gen), cookies_(std::move(cookies)) {}

    void Execute() override
    {
        if (!g_cookie_inspector.dialog || g_cookie_inspector.generation != generation_) {
            return;
        }
        g_cookie_inspector.all_cookies = std::move(cookies_);
        refresh_cookie_inspector_lists();
    }

private:
    uint64_t generation_;
    std::vector<CookieEntrySummary> cookies_;
    IMPLEMENT_REFCOUNTING(CookieUiApplyTask);
};

class CookieCollectorVisitor : public CefCookieVisitor {
public:
    explicit CookieCollectorVisitor(uint64_t gen) : generation_(gen) {}

    ~CookieCollectorVisitor() override
    {
        if (!dispatched_ && !canceled_) {
            dispatch();
        }
    }

    void cancel() { canceled_ = true; }

    bool Visit(const CefCookie &cookie,
               int count,
               int total,
               bool &deleteCookie) override
    {
        (void)deleteCookie;
        CookieEntrySummary entry;
        entry.domain = CefString(&cookie.domain).ToString();
        entry.name = CefString(&cookie.name).ToString();
        entry.path = CefString(&cookie.path).ToString();
        entry.secure = (cookie.secure != 0);
        entry.httponly = (cookie.httponly != 0);
        entry.has_expires = (cookie.has_expires != 0);
        collected_.push_back(std::move(entry));
        if (total <= 0 || count + 1 >= total) {
            dispatch();
        }
        return true;
    }

private:
    void dispatch()
    {
        if (dispatched_) return;
        dispatched_ = true;
        CefPostTask(TID_UI, new CookieUiApplyTask(generation_, std::move(collected_)));
    }

    uint64_t generation_;
    std::vector<CookieEntrySummary> collected_;
    bool dispatched_ = false;
    bool canceled_ = false;
    IMPLEMENT_REFCOUNTING(CookieCollectorVisitor);
};

static void request_cookie_inspector_reload();

class CookieReloadTask : public CefTask {
public:
    explicit CookieReloadTask(uint64_t gen) : generation_(gen) {}
    void Execute() override
    {
        if (g_cookie_inspector.dialog && g_cookie_inspector.generation == generation_) {
            request_cookie_inspector_reload();
        }
    }
private:
    uint64_t generation_;
    IMPLEMENT_REFCOUNTING(CookieReloadTask);
};

class CookieDeleteDoneCallback : public CefDeleteCookiesCallback {
public:
    explicit CookieDeleteDoneCallback(uint64_t gen) : generation_(gen) {}
    void OnComplete(int num_deleted) override
    {
        (void)num_deleted;
        CefPostTask(TID_UI, new CookieReloadTask(generation_));
    }
private:
    uint64_t generation_;
    IMPLEMENT_REFCOUNTING(CookieDeleteDoneCallback);
};

static void request_cookie_inspector_reload()
{
    if (!g_cookie_inspector.dialog) return;
    ++g_cookie_inspector.generation;
    uint64_t gen = g_cookie_inspector.generation;
    CefRefPtr<CefCookieManager> mgr = CefCookieManager::GetGlobalManager(nullptr);
    if (!mgr) {
        g_cookie_inspector.all_cookies.clear();
        refresh_cookie_inspector_lists();
        return;
    }
    if (g_cookie_inspector.summary_label) {
        XmString loading = make_xm("Loading cookies...");
        XtVaSetValues(g_cookie_inspector.summary_label, XmNlabelString, loading, NULL);
        XmStringFree(loading);
    }
    CefRefPtr<CookieCollectorVisitor> visitor = new CookieCollectorVisitor(gen);
    if (!mgr->VisitAllCookies(visitor)) {
        visitor->cancel();
        g_cookie_inspector.all_cookies.clear();
        refresh_cookie_inspector_lists();
    }
}

static void on_cookie_filter_changed(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    refresh_cookie_inspector_lists();
}

static void on_cookie_site_selected(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd;
    XmListCallbackStruct *cbs = (XmListCallbackStruct *)call;
    if (!cbs || cbs->item_position <= 0 ||
        cbs->item_position > (int)g_cookie_inspector.filtered_groups.size()) {
        return;
    }
    g_cookie_inspector.selected_site =
        g_cookie_inspector.filtered_groups[(size_t)(cbs->item_position - 1)].site;
    refresh_cookie_inspector_details();
}

static void on_cookie_delete_site(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    if (g_cookie_inspector.selected_site.empty()) return;
    CefRefPtr<CefCookieManager> mgr = CefCookieManager::GetGlobalManager(nullptr);
    if (!mgr) return;

    const CookieSiteGroup *target = nullptr;
    for (const auto &g : g_cookie_inspector.filtered_groups) {
        if (g.site == g_cookie_inspector.selected_site) {
            target = &g;
            break;
        }
    }
    if (!target) return;

    uint64_t gen = g_cookie_inspector.generation;
    std::string site_name = target->site;
    std::vector<std::pair<std::string, std::string>> deletions;
    deletions.reserve(target->cookies.size());
    for (const auto &c : target->cookies) {
        std::string url = ck_browser_cookie_delete_url(c.domain, c.path, c.secure);
        if (!url.empty()) {
            deletions.emplace_back(std::move(url), c.name);
        }
    }
    bool reload_scheduled = false;
    for (size_t i = 0; i < deletions.size(); ++i) {
        bool is_last = (i + 1 == deletions.size());
        CefRefPtr<CefDeleteCookiesCallback> cb =
            is_last ? new CookieDeleteDoneCallback(gen) : nullptr;
        if (mgr->DeleteCookies(deletions[i].first, deletions[i].second, cb) && is_last) {
            reload_scheduled = true;
        }
    }
    if (!reload_scheduled) {
        request_cookie_inspector_reload();
    }
    set_status_label_text((std::string("Deleted cookies for ") + site_name).c_str());
}

static void on_cookie_clear_all(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    CefRefPtr<CefCookieManager> mgr = CefCookieManager::GetGlobalManager(nullptr);
    if (!mgr) return;
    uint64_t gen = g_cookie_inspector.generation;
    mgr->DeleteCookies("", "", new CookieDeleteDoneCallback(gen));
    set_status_label_text("All cookies cleared");
}

static void on_cookie_refresh(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    request_cookie_inspector_reload();
}

static void on_cookie_close(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    if (g_cookie_inspector.dialog) {
        XtUnmanageChild(g_cookie_inspector.dialog);
    }
}

static void on_cookie_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)cd; (void)call;
    g_cookie_inspector.dialog = NULL;
    g_cookie_inspector.filter_field = NULL;
    g_cookie_inspector.summary_label = NULL;
    g_cookie_inspector.site_list = NULL;
    g_cookie_inspector.detail_list = NULL;
    g_cookie_inspector.delete_site_btn = NULL;
    g_cookie_inspector.clear_all_btn = NULL;
    g_cookie_inspector.all_cookies.clear();
    g_cookie_inspector.filtered_groups.clear();
    g_cookie_inspector.selected_site.clear();
    ++g_cookie_inspector.generation;
}

/* =========================================================================
 * Quick Tab Switcher (Ctrl+Shift+A)
 * ========================================================================= */
struct TabSwitcherContext {
    Widget dialog = NULL;
    Widget filter_field = NULL;
    Widget list = NULL;
    std::vector<TabSwitcherItem> all_items;
    std::vector<TabSwitcherItem> visible_items;
    std::vector<BrowserTab *> all_tabs;
};

static Widget g_tab_switcher_dialog = NULL;

static void tab_switcher_rebuild_list(TabSwitcherContext *ctx)
{
    if (!ctx || !ctx->list) return;
    std::string query;
    if (ctx->filter_field) {
        char *raw = XmTextFieldGetString(ctx->filter_field);
        if (raw) {
            query = raw;
            XtFree(raw);
        }
    }
    ctx->visible_items = ck_browser_filter_tab_switcher_items(ctx->all_items, query);
    XmListDeleteAllItems(ctx->list);
    if (ctx->visible_items.empty()) {
        XmString none_xm = make_xm("No matching open tabs.");
        XmListAddItemUnselected(ctx->list, none_xm, 0);
        XmStringFree(none_xm);
        return;
    }
    for (const auto &item : ctx->visible_items) {
        XmString xm = make_xm(ck_browser_format_tab_switcher_row(item));
        XmListAddItemUnselected(ctx->list, xm, 0);
        XmStringFree(xm);
    }
    XmListSelectPos(ctx->list, 1, False);
}

static void tab_switcher_activate_selected(TabSwitcherContext *ctx)
{
    if (!ctx || !ctx->list || ctx->visible_items.empty()) {
        if (ctx && ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
        return;
    }
    int *pos = NULL;
    int count = 0;
    int sel_idx = 0;
    if (XmListGetSelectedPos(ctx->list, &pos, &count) && count > 0) {
        sel_idx = pos[0] - 1;
    }
    if (pos) XtFree((char *)pos);
    if (sel_idx < 0 || sel_idx >= (int)ctx->visible_items.size()) {
        sel_idx = 0;
    }
    int tab_index = ctx->visible_items[(size_t)sel_idx].index;
    BrowserTab *target_tab = nullptr;
    if (tab_index >= 0 && tab_index < (int)ctx->all_tabs.size()) {
        target_tab = ctx->all_tabs[(size_t)tab_index];
    }
    Widget dlg = ctx->dialog;
    if (dlg) {
        ck_browser_destroy_dialog_widget(dlg);
    }
    if (target_tab) {
        /* Verify tab is still alive in TabManager before selecting. */
        const auto &tabs = TabManager::instance().tabs();
        for (const auto &t : tabs) {
            if (t.get() == target_tab) {
                select_tab_page(target_tab);
                set_current_tab(target_tab);
                break;
            }
        }
    }
}

static void on_tab_switcher_filter_changed(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    tab_switcher_rebuild_list((TabSwitcherContext *)cd);
}

static void on_tab_switcher_activate(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    tab_switcher_activate_selected((TabSwitcherContext *)cd);
}

static void on_tab_switcher_cancel(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    TabSwitcherContext *ctx = (TabSwitcherContext *)cd;
    if (ctx && ctx->dialog) {
        ck_browser_destroy_dialog_widget(ctx->dialog);
    }
}

static void on_tab_switcher_key_press(Widget w, XtPointer cd, XEvent *event, Boolean *cont)
{
    (void)w;
    TabSwitcherContext *ctx = (TabSwitcherContext *)cd;
    if (!ctx || !event || event->type != KeyPress) return;
    KeySym ks = XLookupKeysym(&event->xkey, 0);
    if (ks == XK_Escape) {
        if (ctx->dialog) ck_browser_destroy_dialog_widget(ctx->dialog);
        if (cont) *cont = False;
        return;
    }
    if (ks == XK_Return || ks == XK_KP_Enter) {
        tab_switcher_activate_selected(ctx);
        if (cont) *cont = False;
        return;
    }
    if ((ks == XK_Down || ks == XK_Up) && ctx->list && !ctx->visible_items.empty()) {
        int *pos = NULL;
        int count = 0;
        int cur = 1;
        if (XmListGetSelectedPos(ctx->list, &pos, &count) && count > 0) {
            cur = pos[0];
        }
        if (pos) XtFree((char *)pos);
        int total = (int)ctx->visible_items.size();
        int next = (ks == XK_Down) ? (cur < total ? cur + 1 : 1) : (cur > 1 ? cur - 1 : total);
        XmListSelectPos(ctx->list, next, False);
        XmListSetPos(ctx->list, next);
        if (cont) *cont = False;
    }
}

static void on_tab_switcher_destroy(Widget w, XtPointer cd, XtPointer call)
{
    (void)w; (void)call;
    TabSwitcherContext *ctx = (TabSwitcherContext *)cd;
    if (ctx && g_tab_switcher_dialog == ctx->dialog) {
        g_tab_switcher_dialog = NULL;
    }
    delete ctx;
}

} // namespace

void ck_browser_show_cookie_inspector_dialog(Widget parent_override)
{
    Widget parent = parent_override ? parent_override : (g_dialogs_toplevel ? g_dialogs_toplevel : get_toplevel_widget());
    if (!parent) return;

    if (g_cookie_inspector.dialog && XtIsWidget(g_cookie_inspector.dialog)) {
        XtManageChild(g_cookie_inspector.dialog);
        Widget shell = XtParent(g_cookie_inspector.dialog);
        if (shell && XtWindow(shell)) {
            XRaiseWindow(XtDisplay(shell), XtWindow(shell));
        }
        request_cookie_inspector_reload();
        return;
    }

    Arg args[6];
    int n = 0;
    XmString title = make_xm("Cookies & Site Data Inspector");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNautoUnmanage, False); n++;
    XtSetArg(args[n], XmNwidth, 640); n++;
    XtSetArg(args[n], XmNheight, 460); n++;
    Widget form = XmCreateFormDialog(parent, const_cast<char *>("cookieInspectorDialog"), args, n);
    XmStringFree(title);
    g_cookie_inspector.dialog = form;
    XtAddCallback(form, XmNdestroyCallback, on_cookie_destroy, NULL);

    XmString filter_lbl_xm = make_xm("Filter:");
    Widget filter_lbl = XtVaCreateManagedWidget("cookieFilterLbl", xmLabelGadgetClass, form,
                                                XmNlabelString, filter_lbl_xm,
                                                XmNtopAttachment, XmATTACH_FORM,
                                                XmNtopOffset, 12,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNleftOffset, 10,
                                                NULL);
    XmStringFree(filter_lbl_xm);

    XmString refresh_xm = make_xm("Refresh");
    Widget refresh_btn = XtVaCreateManagedWidget("cookieRefreshBtn", xmPushButtonWidgetClass, form,
                                                 XmNlabelString, refresh_xm,
                                                 XmNmarginWidth, 10,
                                                 XmNmarginHeight, 3,
                                                 XmNtopAttachment, XmATTACH_FORM,
                                                 XmNtopOffset, 8,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 XmNrightOffset, 10,
                                                 NULL);
    XmStringFree(refresh_xm);
    XtAddCallback(refresh_btn, XmNactivateCallback, on_cookie_refresh, NULL);

    g_cookie_inspector.filter_field = XtVaCreateManagedWidget("cookieFilterField", xmTextFieldWidgetClass, form,
                                                              XmNcolumns, 32,
                                                              XmNtopAttachment, XmATTACH_FORM,
                                                              XmNtopOffset, 8,
                                                              XmNleftAttachment, XmATTACH_WIDGET,
                                                              XmNleftWidget, filter_lbl,
                                                              XmNleftOffset, 8,
                                                              XmNrightAttachment, XmATTACH_WIDGET,
                                                              XmNrightWidget, refresh_btn,
                                                              XmNrightOffset, 8,
                                                              NULL);
    ck_browser_apply_unicode_font(g_cookie_inspector.filter_field);
    XtAddCallback(g_cookie_inspector.filter_field, XmNvalueChangedCallback, on_cookie_filter_changed, NULL);

    XmString sum_xm = make_xm("Loading cookies...");
    g_cookie_inspector.summary_label = XtVaCreateManagedWidget("cookieSummaryLbl", xmLabelGadgetClass, form,
                                                               XmNlabelString, sum_xm,
                                                               XmNalignment, XmALIGNMENT_BEGINNING,
                                                               XmNtopAttachment, XmATTACH_WIDGET,
                                                               XmNtopWidget, g_cookie_inspector.filter_field,
                                                               XmNtopOffset, 6,
                                                               XmNleftAttachment, XmATTACH_FORM,
                                                               XmNleftOffset, 10,
                                                               XmNrightAttachment, XmATTACH_FORM,
                                                               XmNrightOffset, 10,
                                                               NULL);
    XmStringFree(sum_xm);

    Widget btn_row = XmCreateRowColumn(form, const_cast<char *>("cookieBtnRow"), NULL, 0);
    XtVaSetValues(btn_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNspacing, 8,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNbottomOffset, 10,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  NULL);
    XtManageChild(btn_row);

    auto add_btn = [&](const char *name, const char *lbl, XtCallbackProc cb) -> Widget {
        XmString xm = make_xm(lbl);
        Widget b = XtVaCreateManagedWidget(name, xmPushButtonWidgetClass, btn_row,
                                           XmNlabelString, xm,
                                           XmNmarginWidth, 10,
                                           XmNmarginHeight, 4,
                                           NULL);
        XmStringFree(xm);
        XtAddCallback(b, XmNactivateCallback, cb, NULL);
        return b;
    };
    g_cookie_inspector.delete_site_btn = add_btn("cookieDeleteSiteBtn", "Delete Site Cookies", on_cookie_delete_site);
    g_cookie_inspector.clear_all_btn = add_btn("cookieClearAllBtn", "Clear All Cookies", on_cookie_clear_all);
    Widget close_btn = add_btn("cookieCloseBtn", "Close", on_cookie_close);

    Arg largs[6];
    int ln = 0;
    XtSetArg(largs[ln], XmNselectionPolicy, XmBROWSE_SELECT); ln++;
    XtSetArg(largs[ln], XmNvisibleItemCount, 8); ln++;
    g_cookie_inspector.site_list = XmCreateScrolledList(form, const_cast<char *>("cookieSiteList"), largs, ln);
    ck_browser_apply_unicode_font(g_cookie_inspector.site_list);
    XtAddCallback(g_cookie_inspector.site_list, XmNbrowseSelectionCallback, on_cookie_site_selected, NULL);
    XtVaSetValues(XtParent(g_cookie_inspector.site_list),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, g_cookie_inspector.summary_label,
                  XmNtopOffset, 6,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_POSITION,
                  XmNbottomPosition, 54,
                  NULL);
    XtManageChild(g_cookie_inspector.site_list);

    XmString det_lbl_xm = make_xm("Cookies for selected site:");
    Widget det_lbl = XtVaCreateManagedWidget("cookieDetailLbl", xmLabelGadgetClass, form,
                                             XmNlabelString, det_lbl_xm,
                                             XmNalignment, XmALIGNMENT_BEGINNING,
                                             XmNtopAttachment, XmATTACH_WIDGET,
                                             XmNtopWidget, XtParent(g_cookie_inspector.site_list),
                                             XmNtopOffset, 8,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             XmNleftOffset, 10,
                                             NULL);
    XmStringFree(det_lbl_xm);

    Arg dargs[4];
    int dn = 0;
    XtSetArg(dargs[dn], XmNselectionPolicy, XmBROWSE_SELECT); dn++;
    XtSetArg(dargs[dn], XmNvisibleItemCount, 6); dn++;
    g_cookie_inspector.detail_list = XmCreateScrolledList(form, const_cast<char *>("cookieDetailList"), dargs, dn);
    ck_browser_apply_unicode_font(g_cookie_inspector.detail_list);
    XtVaSetValues(XtParent(g_cookie_inspector.detail_list),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, det_lbl,
                  XmNtopOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, btn_row,
                  XmNbottomOffset, 10,
                  NULL);
    XtManageChild(g_cookie_inspector.detail_list);

    ck_browser_configure_dialog(form, close_btn, close_btn, on_cookie_close, NULL);
    XtManageChild(form);
    request_cookie_inspector_reload();
}

void ck_browser_show_tab_switcher_dialog(Widget parent_override)
{
    Widget parent = parent_override ? parent_override : (g_dialogs_toplevel ? g_dialogs_toplevel : get_toplevel_widget());
    if (!parent) return;

    if (g_tab_switcher_dialog && XtIsWidget(g_tab_switcher_dialog)) {
        ck_browser_destroy_dialog_widget(g_tab_switcher_dialog);
        g_tab_switcher_dialog = NULL;
    }

    TabSwitcherContext *ctx = new TabSwitcherContext();
    const auto &tabs = TabManager::instance().tabs();
    BrowserTab *current = get_selected_tab();
    for (size_t i = 0; i < tabs.size(); ++i) {
        BrowserTab *tab = tabs[i].get();
        if (!tab) continue;
        TabSwitcherItem item;
        item.index = (int)ctx->all_tabs.size();
        item.title = !tab->title_full.empty() ? tab->title_full : (!tab->base_title.empty() ? tab->base_title : "New Tab");
        const char *u = display_url_for_tab(tab);
        item.url = u ? u : "";
        item.is_current = (tab == current);
        ctx->all_items.push_back(std::move(item));
        ctx->all_tabs.push_back(tab);
    }

    Arg args[6];
    int n = 0;
    XmString title = make_xm("Switch Tab (Ctrl+Shift+A)");
    XtSetArg(args[n], XmNdialogTitle, title); n++;
    XtSetArg(args[n], XmNautoUnmanage, False); n++;
    XtSetArg(args[n], XmNwidth, 580); n++;
    XtSetArg(args[n], XmNheight, 360); n++;
    Widget form = XmCreateFormDialog(parent, const_cast<char *>("tabSwitcherDialog"), args, n);
    XmStringFree(title);
    ctx->dialog = form;
    g_tab_switcher_dialog = form;
    XtAddCallback(form, XmNdestroyCallback, on_tab_switcher_destroy, ctx);

    XmString hint_xm = make_xm("Type to filter open tabs (Up/Down to select, Enter to switch, Esc to close):");
    Widget hint_lbl = XtVaCreateManagedWidget("tabSwitcherHint", xmLabelGadgetClass, form,
                                              XmNlabelString, hint_xm,
                                              XmNalignment, XmALIGNMENT_BEGINNING,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNtopOffset, 10,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNleftOffset, 10,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              XmNrightOffset, 10,
                                              NULL);
    XmStringFree(hint_xm);

    ctx->filter_field = XtVaCreateManagedWidget("tabSwitcherFilter", xmTextFieldWidgetClass, form,
                                                XmNcolumns, 44,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, hint_lbl,
                                                XmNtopOffset, 6,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNleftOffset, 10,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                XmNrightOffset, 10,
                                                NULL);
    ck_browser_apply_unicode_font(ctx->filter_field);
    XtAddCallback(ctx->filter_field, XmNvalueChangedCallback, on_tab_switcher_filter_changed, ctx);

    Widget btn_row = XmCreateRowColumn(form, const_cast<char *>("tabSwitcherBtns"), NULL, 0);
    XtVaSetValues(btn_row,
                  XmNorientation, XmHORIZONTAL,
                  XmNspacing, 8,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNbottomOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  NULL);
    XtManageChild(btn_row);

    XmString ok_xm = make_xm("Switch");
    Widget ok_btn = XtVaCreateManagedWidget("tabSwitcherOk", xmPushButtonWidgetClass, btn_row,
                                            XmNlabelString, ok_xm,
                                            XmNmarginWidth, 14,
                                            XmNmarginHeight, 4,
                                            NULL);
    XmStringFree(ok_xm);
    XtAddCallback(ok_btn, XmNactivateCallback, on_tab_switcher_activate, ctx);

    XmString cancel_xm = make_xm("Cancel");
    Widget cancel_btn = XtVaCreateManagedWidget("tabSwitcherCancel", xmPushButtonWidgetClass, btn_row,
                                                XmNlabelString, cancel_xm,
                                                XmNmarginWidth, 14,
                                                XmNmarginHeight, 4,
                                                NULL);
    XmStringFree(cancel_xm);
    XtAddCallback(cancel_btn, XmNactivateCallback, on_tab_switcher_cancel, ctx);

    Arg largs[4];
    int ln = 0;
    XtSetArg(largs[ln], XmNselectionPolicy, XmBROWSE_SELECT); ln++;
    XtSetArg(largs[ln], XmNvisibleItemCount, 10); ln++;
    ctx->list = XmCreateScrolledList(form, const_cast<char *>("tabSwitcherList"), largs, ln);
    ck_browser_apply_unicode_font(ctx->list);
    XtAddCallback(ctx->list, XmNdefaultActionCallback, on_tab_switcher_activate, ctx);
    XtVaSetValues(XtParent(ctx->list),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, ctx->filter_field,
                  XmNtopOffset, 8,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNleftOffset, 10,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNrightOffset, 10,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, btn_row,
                  XmNbottomOffset, 10,
                  NULL);
    XtManageChild(ctx->list);

    tab_switcher_rebuild_list(ctx);
    ck_browser_configure_dialog(form, ok_btn, cancel_btn, on_tab_switcher_cancel, ctx);
    /*
     * Install key handler at XtListHead after ck_browser_configure_dialog so
     * Up/Down/Return/Escape are intercepted before Motif's default TextField
     * traversal/activate translations and cannot double-fire or use-after-free.
     */
    XtInsertEventHandler(ctx->filter_field, KeyPressMask, False, on_tab_switcher_key_press, ctx, XtListHead);
    XtInsertEventHandler(ctx->list, KeyPressMask, False, on_tab_switcher_key_press, ctx, XtListHead);
    XtManageChild(form);
    XmProcessTraversal(ctx->filter_field, XmTRAVERSE_CURRENT);
}
