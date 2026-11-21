#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

#include "../src/ck-browser/content_blocker.h"

int main()
{
    ContentBlocker blocker;
    /* Default is OFF */
    assert(!blocker.isEnabled());
    assert(blocker.ruleCount() > 10);
    assert(!blocker.shouldBlock("https://ads.doubleclick.net/ad.js", "https://example.org", false));

    blocker.setEnabled(true);
    /* Subdomain matching */
    assert(blocker.shouldBlock("https://ads.doubleclick.net/ad.js", "https://example.org", false));
    assert(blocker.shouldBlock("https://www.google-analytics.com/analytics.js", "https://example.org", false));
    /* Normal third-party CDN is allowed */
    assert(!blocker.shouldBlock("https://upload.wikimedia.org/logo.png", "https://www.wikipedia.org", false));
    /* Main-frame navigation is never blocked */
    assert(!blocker.shouldBlock("https://doubleclick.net/", "https://example.org", true));
    /* First-party same-site is never blocked */
    assert(!blocker.shouldBlock("https://sub.doubleclick.net/app.js", "https://doubleclick.net/home", false));

    /* User blocklist file */
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = ".";
    std::string path = std::string(tmp_base) + "/ck-browser-blocklist-" + std::to_string((long)getpid()) + ".txt";
    {
        std::ofstream out(path);
        out << "# comment\n";
        out << "custom-tracker.test\n";
        out << "0.0.0.0 hosts-tracker.test # inline comment\n";
    }
    blocker.loadUserRules(path);
    assert(blocker.shouldBlock("https://pixel.custom-tracker.test/p.gif", "https://news.example", false));
    assert(blocker.shouldBlock("https://hosts-tracker.test/t.js", "https://news.example", false));

    unlink(path.c_str());
    printf("ck_browser_blocker_test: all checks passed\n");
    return 0;
}
