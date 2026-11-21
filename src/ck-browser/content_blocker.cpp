#include "content_blocker.h"

#include <cctype>
#include <cstdlib>
#include <fstream>

static std::string to_lower_trim(const std::string &s)
{
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    std::string out;
    out.reserve(b - a + 1);
    for (size_t i = a; i <= b; ++i) {
        out.push_back((char)std::tolower((unsigned char)s[i]));
    }
    return out;
}

std::string ContentBlocker::defaultUserBlocklistPath()
{
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0] != '\0') {
        return std::string(xdg) + "/ck-core/ck-browser-blocklist.txt";
    }
    const char *home = getenv("HOME");
    if (home && home[0] != '\0') {
        return std::string(home) + "/.config/ck-core/ck-browser-blocklist.txt";
    }
    return "ck-browser-blocklist.txt";
}

std::string ContentBlocker::extractHost(const std::string &url)
{
    size_t scheme = url.find("://");
    if (scheme == std::string::npos) return "";
    size_t start = scheme + 3;
    size_t end = url.find_first_of("/?#:@", start);
    if (end != std::string::npos && url[end] == '@') {
        start = end + 1;
        end = url.find_first_of("/?:#", start);
    }
    std::string host = (end == std::string::npos) ? url.substr(start) : url.substr(start, end - start);
    return to_lower_trim(host);
}

static bool same_base_site(const std::string &a, const std::string &b)
{
    if (a.empty() || b.empty()) return false;
    if (a == b) return true;
    auto suffix_match = [](const std::string &longer, const std::string &shorter) {
        if (longer.size() <= shorter.size()) return false;
        size_t diff = longer.size() - shorter.size();
        return longer[diff - 1] == '.' && longer.compare(diff, shorter.size(), shorter) == 0;
    };
    return suffix_match(a, b) || suffix_match(b, a);
}

ContentBlocker::ContentBlocker()
{
    loadDefaults();
}

void ContentBlocker::loadDefaults()
{
    static const char *kDefaultDomains[] = {
        "doubleclick.net",
        "googlesyndication.com",
        "googleadservices.com",
        "googletagmanager.com",
        "google-analytics.com",
        "adservice.google.com",
        "pagead2.googlesyndication.com",
        "connect.facebook.net",
        "analytics.facebook.com",
        "ads.twitter.com",
        "analytics.twitter.com",
        "bat.bing.com",
        "scorecardresearch.com",
        "quantserve.com",
        "outbrain.com",
        "taboola.com",
        "criteo.com",
        "criteo.net",
        "adnxs.com",
        "rubiconproject.com",
        "pubmatic.com",
        "openx.net",
        "amazon-adsystem.com",
        "moatads.com",
        "hotjar.com",
        "mixpanel.com",
        "segment.io",
        "sentry.io",
        "chartbeat.com",
        "newrelic.com",
        "omtrdc.net",
        "demdex.net",
        "krxd.net",
    };
    for (const char *d : kDefaultDomains) {
        blocked_domains_.insert(d);
    }
}

void ContentBlocker::loadUserRules(const std::string &path)
{
    std::string file_path = path.empty() ? defaultUserBlocklistPath() : path;
    std::ifstream in(file_path);
    if (!in.is_open()) return;
    std::string line;
    while (std::getline(in, line)) {
        size_t hash = line.find('#');
        if (hash != std::string::npos) line = line.substr(0, hash);
        std::string dom = to_lower_trim(line);
        if (dom.empty()) continue;
        /* Support simple hosts-file lines like "0.0.0.0 tracker.example" */
        size_t sp = dom.find_last_of(" \t");
        if (sp != std::string::npos) {
            dom = dom.substr(sp + 1);
        }
        if (!dom.empty() && dom.find('.') != std::string::npos) {
            blocked_domains_.insert(dom);
        }
    }
}

bool ContentBlocker::matchesDomain(const std::string &host) const
{
    if (host.empty()) return false;
    if (blocked_domains_.count(host) > 0) return true;
    size_t dot = host.find('.');
    while (dot != std::string::npos && dot + 1 < host.size()) {
        std::string parent = host.substr(dot + 1);
        if (blocked_domains_.count(parent) > 0) return true;
        dot = host.find('.', dot + 1);
    }
    return false;
}

bool ContentBlocker::shouldBlock(const std::string &request_url,
                                 const std::string &page_url,
                                 bool is_navigation) const
{
    if (!enabled_ || is_navigation) return false;
    std::string req_host = extractHost(request_url);
    if (req_host.empty()) return false;
    std::string page_host = extractHost(page_url);
    if (!page_host.empty() && same_base_site(req_host, page_host)) {
        return false;
    }
    return matchesDomain(req_host);
}

ContentBlocker &ck_browser_content_blocker()
{
    static ContentBlocker blocker;
    return blocker;
}
