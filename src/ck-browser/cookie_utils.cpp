#include "cookie_utils.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <sstream>

namespace {

std::string to_lower_ascii(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back((char)std::tolower(c));
    }
    return out;
}

std::vector<std::string> split_whitespace(const std::string &s)
{
    std::vector<std::string> tokens;
    std::istringstream iss(s);
    std::string tok;
    while (iss >> tok) {
        tokens.push_back(tok);
    }
    return tokens;
}

} // namespace

std::string ck_browser_normalize_cookie_domain(const std::string &domain)
{
    size_t start = 0;
    while (start < domain.size() && (domain[start] == '.' || std::isspace((unsigned char)domain[start]))) {
        ++start;
    }
    size_t end = domain.size();
    while (end > start && std::isspace((unsigned char)domain[end - 1])) {
        --end;
    }
    return to_lower_ascii(domain.substr(start, end - start));
}

std::vector<CookieSiteGroup> ck_browser_group_cookies_by_site(const std::vector<CookieEntrySummary> &cookies,
                                                              const std::string &filter_query)
{
    std::string q = to_lower_ascii(filter_query);
    std::vector<std::string> tokens = split_whitespace(q);

    std::map<std::string, std::vector<CookieEntrySummary>> grouped;
    for (const auto &c : cookies) {
        std::string site = ck_browser_normalize_cookie_domain(c.domain);
        if (site.empty()) {
            site = "(local)";
        }
        if (!tokens.empty()) {
            std::string hay = site + " " + to_lower_ascii(c.name) + " " + to_lower_ascii(c.path);
            bool all_match = true;
            for (const auto &tok : tokens) {
                if (hay.find(tok) == std::string::npos) {
                    all_match = false;
                    break;
                }
            }
            if (!all_match) {
                continue;
            }
        }
        grouped[site].push_back(c);
    }

    std::vector<CookieSiteGroup> result;
    result.reserve(grouped.size());
    for (auto &kv : grouped) {
        CookieSiteGroup group;
        group.site = kv.first;
        group.cookies = std::move(kv.second);
        std::sort(group.cookies.begin(), group.cookies.end(),
                  [](const CookieEntrySummary &a, const CookieEntrySummary &b) {
                      if (a.name != b.name) return a.name < b.name;
                      return a.path < b.path;
                  });
        result.push_back(std::move(group));
    }
    return result;
}

std::string ck_browser_cookie_delete_url(const std::string &domain,
                                         const std::string &path,
                                         bool secure)
{
    std::string host = ck_browser_normalize_cookie_domain(domain);
    if (host.empty()) {
        return std::string();
    }
    if (host.find(':') != std::string::npos && host.front() != '[') {
        host = "[" + host + "]";
    }
    std::string clean_path = path.empty() ? "/" : path;
    if (clean_path[0] != '/') {
        clean_path.insert(clean_path.begin(), '/');
    }
    return std::string(secure ? "https://" : "http://") + host + clean_path;
}

std::string ck_browser_format_cookie_detail(const CookieEntrySummary &cookie)
{
    std::string out = cookie.name.empty() ? "(unnamed)" : cookie.name;
    out += "  [";
    out += "path=" + (cookie.path.empty() ? "/" : cookie.path);
    if (cookie.secure) out += ", Secure";
    if (cookie.httponly) out += ", HttpOnly";
    out += cookie.has_expires ? ", Persistent" : ", Session";
    out += "]";
    return out;
}

std::vector<TabSwitcherItem> ck_browser_filter_tab_switcher_items(const std::vector<TabSwitcherItem> &items,
                                                                  const std::string &query)
{
    std::vector<std::string> tokens = split_whitespace(to_lower_ascii(query));
    if (tokens.empty()) {
        return items;
    }
    std::vector<TabSwitcherItem> out;
    for (const auto &item : items) {
        std::string hay = to_lower_ascii(item.title) + " " + to_lower_ascii(item.url);
        bool all_match = true;
        for (const auto &tok : tokens) {
            if (hay.find(tok) == std::string::npos) {
                all_match = false;
                break;
            }
        }
        if (all_match) {
            out.push_back(item);
        }
    }
    return out;
}

std::string ck_browser_format_tab_switcher_row(const TabSwitcherItem &item)
{
    std::string title = item.title.empty() ? "(Untitled)" : item.title;
    std::string row = item.is_current ? "* " : "  ";
    row += "[" + std::to_string(item.index + 1) + "] " + title;
    if (!item.url.empty()) {
        row += "  -  " + item.url;
    }
    return row;
}
