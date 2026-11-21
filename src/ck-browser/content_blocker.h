#ifndef CK_BROWSER_CONTENT_BLOCKER_H
#define CK_BROWSER_CONTENT_BLOCKER_H

#include <cstddef>
#include <string>
#include <unordered_set>

class ContentBlocker {
public:
    ContentBlocker();

    static std::string defaultUserBlocklistPath();
    static std::string extractHost(const std::string &url);

    void loadDefaults();
    void loadUserRules(const std::string &path = "");

    bool isEnabled() const { return enabled_; }
    void setEnabled(bool enabled) { enabled_ = enabled; }

    /* Returns true if request_url should be blocked. Never blocks main-frame navigations
     * or same-host/first-party requests. */
    bool shouldBlock(const std::string &request_url,
                     const std::string &page_url,
                     bool is_navigation) const;

    size_t ruleCount() const { return blocked_domains_.size(); }

private:
    bool matchesDomain(const std::string &host) const;

    bool enabled_ = false;
    std::unordered_set<std::string> blocked_domains_;
};

ContentBlocker &ck_browser_content_blocker();

#endif // CK_BROWSER_CONTENT_BLOCKER_H
