#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#include "../src/ck-browser/cookie_utils.h"

int main()
{
    /* Domain normalization */
    assert(ck_browser_normalize_cookie_domain(".Example.COM") == "example.com");
    assert(ck_browser_normalize_cookie_domain("  ..sub.domain.org ") == "sub.domain.org");
    assert(ck_browser_normalize_cookie_domain("") == "");

    /* Cookie grouping, sorting, and filtering */
    std::vector<CookieEntrySummary> cookies = {
        {".example.com", "session_id", "/", true, true, false},
        {"example.com", "prefs", "/app", false, false, true},
        {".github.com", "_gh_sess", "/", true, true, false},
        {"", "local_tok", "", false, false, false},
    };

    auto all_groups = ck_browser_group_cookies_by_site(cookies, "");
    assert(all_groups.size() == 3);
    assert(all_groups[0].site == "(local)");
    assert(all_groups[1].site == "example.com");
    assert(all_groups[1].cookies.size() == 2);
    assert(all_groups[1].cookies[0].name == "prefs");
    assert(all_groups[1].cookies[1].name == "session_id");
    assert(all_groups[2].site == "github.com");

    auto filtered = ck_browser_group_cookies_by_site(cookies, "EXAMPLE sess");
    assert(filtered.size() == 1);
    assert(filtered[0].site == "example.com");
    assert(filtered[0].cookies.size() == 1);
    assert(filtered[0].cookies[0].name == "session_id");

    auto no_match = ck_browser_group_cookies_by_site(cookies, "nonexistent");
    assert(no_match.empty());

    /* Delete URL construction */
    assert(ck_browser_cookie_delete_url(".example.com", "/auth", true) == "https://example.com/auth");
    assert(ck_browser_cookie_delete_url("example.com", "", false) == "http://example.com/");
    assert(ck_browser_cookie_delete_url("example.com", "sub", false) == "http://example.com/sub");
    assert(ck_browser_cookie_delete_url("::1", "/", false) == "http://[::1]/");
    assert(ck_browser_cookie_delete_url("[::1]", "/api", true) == "https://[::1]/api");
    assert(ck_browser_cookie_delete_url("", "/", true).empty());

    /* Cookie detail formatting */
    std::string detail = ck_browser_format_cookie_detail(cookies[0]);
    assert(detail == "session_id  [path=/, Secure, HttpOnly, Session]");
    std::string detail2 = ck_browser_format_cookie_detail(cookies[1]);
    assert(detail2 == "prefs  [path=/app, Persistent]");

    /* Quick Tab Switcher filtering & formatting */
    std::vector<TabSwitcherItem> tabs = {
        {0, "Example Domain", "https://example.com/", true},
        {1, "CK Core Apps Docs", "https://ck-core.org/docs", false},
        {2, "GitHub Pull Requests", "https://github.com/pulls", false},
    };
    auto all_tabs = ck_browser_filter_tab_switcher_items(tabs, "");
    assert(all_tabs.size() == 3);

    auto docs_tabs = ck_browser_filter_tab_switcher_items(tabs, "core docs");
    assert(docs_tabs.size() == 1);
    assert(docs_tabs[0].index == 1);

    auto url_tabs = ck_browser_filter_tab_switcher_items(tabs, "GITHUB.COM");
    assert(url_tabs.size() == 1);
    assert(url_tabs[0].index == 2);

    assert(ck_browser_format_tab_switcher_row(tabs[0]) == "* [1] Example Domain  -  https://example.com/");
    assert(ck_browser_format_tab_switcher_row(tabs[1]) == "  [2] CK Core Apps Docs  -  https://ck-core.org/docs");

    printf("ck_browser_cookie_test: all checks passed\n");
    return 0;
}
