#ifndef CK_BROWSER_BROWSER_DIALOGS_H
#define CK_BROWSER_BROWSER_DIALOGS_H

#include <Xm/Xm.h>
#include <cstdint>
#include <string>
#include <vector>

#include <include/cef_auth_callback.h>
#include <include/cef_dialog_handler.h>
#include <include/cef_download_handler.h>
#include <include/cef_jsdialog_handler.h>
#include <include/cef_permission_handler.h>

void ck_browser_dialogs_init(Widget toplevel);
void ck_browser_dialogs_register_downloads_button(Widget button);
void ck_browser_show_downloads_dialog();
void ck_browser_show_cookie_inspector_dialog(Widget parent_override = NULL);
void ck_browser_show_tab_switcher_dialog(Widget parent_override = NULL);
void ck_browser_clear_saved_permissions();

bool ck_browser_handle_before_download(CefRefPtr<CefDownloadItem> item,
                                       const CefString &suggested_name,
                                       CefRefPtr<CefBeforeDownloadCallback> callback);
void ck_browser_handle_download_updated(CefRefPtr<CefDownloadItem> item,
                                        CefRefPtr<CefDownloadItemCallback> callback);

bool ck_browser_handle_js_dialog(const std::string &origin_url,
                                 CefJSDialogHandler::JSDialogType dialog_type,
                                 const std::string &message_text,
                                 const std::string &default_prompt_text,
                                 CefRefPtr<CefJSDialogCallback> callback);
bool ck_browser_handle_before_unload_dialog(const std::string &message_text,
                                            bool is_reload,
                                            CefRefPtr<CefJSDialogCallback> callback);

bool ck_browser_handle_file_dialog(CefDialogHandler::FileDialogMode mode,
                                   const std::string &title,
                                   const std::string &default_file_path,
                                   CefRefPtr<CefFileDialogCallback> callback);

bool ck_browser_handle_auth_credentials(const std::string &host,
                                        int port,
                                        const std::string &realm,
                                        CefRefPtr<CefAuthCallback> callback);

bool ck_browser_handle_permission_prompt(const std::string &origin,
                                         uint32_t requested_permissions,
                                         CefRefPtr<CefPermissionPromptCallback> callback);

bool ck_browser_handle_certificate_error(int cert_error,
                                         const std::string &request_url,
                                         CefRefPtr<CefCallback> callback);

#endif // CK_BROWSER_BROWSER_DIALOGS_H
