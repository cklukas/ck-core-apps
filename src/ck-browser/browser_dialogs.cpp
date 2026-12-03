#include "browser_dialogs.h"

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

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sys/wait.h>
#include <unistd.h>

extern "C" {
#include "../shared/config_utils.h"
}
#include "browser_ui_bridge.h"
#include "download_utils.h"
#include "permission_store.h"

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
            if (d.percent >= 0 && d.percent <= 100) {
                pct_sum += d.percent;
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
                std::string state;
                if (d.complete) {
                    state = "Completed";
                } else if (d.canceled) {
                    state = "Canceled";
                } else if (d.paused) {
                    state = "Paused";
                } else if (d.percent >= 0) {
                    state = std::to_string(d.percent) + "%";
                } else {
                    state = "Downloading";
                }
                std::string size_str = ck_browser_format_bytes(d.received_bytes);
                if (d.total_bytes > 0) {
                    size_str += " / " + ck_browser_format_bytes(d.total_bytes);
                }
                std::string row = d.filename + "  [" + state + " - " + size_str + "]";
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
