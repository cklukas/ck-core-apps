#ifndef CK_BROWSER_COOKIE_UTILS_H
#define CK_BROWSER_COOKIE_UTILS_H

#include <string>
#include <vector>

struct CookieEntrySummary {
    std::string domain;
    std::string name;
    std::string path;
    bool secure = false;
    bool httponly = false;
    bool has_expires = false;
};

struct CookieSiteGroup {
    std::string site;
    std::vector<CookieEntrySummary> cookies;
};

std::string ck_browser_normalize_cookie_domain(const std::string &domain);
std::vector<CookieSiteGroup> ck_browser_group_cookies_by_site(const std::vector<CookieEntrySummary> &cookies,
                                                              const std::string &filter_query);
std::string ck_browser_cookie_delete_url(const std::string &domain,
                                         const std::string &path,
                                         bool secure);
std::string ck_browser_format_cookie_detail(const CookieEntrySummary &cookie);

struct TabSwitcherItem {
    int index = 0;
    std::string title;
    std::string url;
    bool is_current = false;
};

std::vector<TabSwitcherItem> ck_browser_filter_tab_switcher_items(const std::vector<TabSwitcherItem> &items,
                                                                  const std::string &query);
std::string ck_browser_format_tab_switcher_row(const TabSwitcherItem &item);

#endif // CK_BROWSER_COOKIE_UTILS_H
