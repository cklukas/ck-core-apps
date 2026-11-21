#ifndef CK_BROWSER_HISTORY_UI_H
#define CK_BROWSER_HISTORY_UI_H

#include <Xm/Xm.h>
#include <functional>
#include <string>

#include "browser_tab.h"
#include "history_manager.h"

HistoryManager &ck_browser_history();
void ck_browser_history_init();
void ck_browser_record_history_visit(const std::string &url, const std::string &title);
void ck_browser_show_history_dialog(Widget toplevel);

void ck_browser_resolve_or_prompt_omnibox(Widget toplevel,
                                          const std::string &typed,
                                          std::function<void(const std::string &resolved_url)> on_resolved);

void ck_browser_attach_url_autocomplete(Widget toplevel, Widget url_field);
void ck_browser_hide_url_autocomplete();

void ck_browser_show_nav_history_menu(Widget anchor_button,
                                      XButtonEvent *bev,
                                      BrowserTab *tab,
                                      bool forward);

#endif // CK_BROWSER_HISTORY_UI_H
