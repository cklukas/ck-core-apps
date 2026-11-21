#ifndef CK_BROWSER_PREFERENCES_DIALOG_H
#define CK_BROWSER_PREFERENCES_DIALOG_H

#include <Xm/Xm.h>
#include <functional>
#include <string>

#include "browser_tab.h"

struct PreferencesCallbacks {
    std::function<std::string()> get_homepage;
    std::function<std::string()> get_current_page_url;
    std::function<void(const std::string &)> set_homepage;
    std::function<bool()> get_show_bookmarks_bar;
    std::function<void(bool)> set_show_bookmarks_bar;
    std::function<bool()> get_show_status_bar;
    std::function<void(bool)> set_show_status_bar;
};

void ck_browser_show_preferences_dialog(Widget toplevel, const PreferencesCallbacks &callbacks);
void ck_browser_show_ssl_certificate_dialog(Widget toplevel, BrowserTab *tab);

#endif // CK_BROWSER_PREFERENCES_DIALOG_H
