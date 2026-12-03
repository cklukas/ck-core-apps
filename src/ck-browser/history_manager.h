#ifndef CK_BROWSER_HISTORY_MANAGER_H
#define CK_BROWSER_HISTORY_MANAGER_H

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

struct HistoryEntry {
    int64_t timestamp = 0;
    std::string url;
    std::string title;
};

struct SearchEnginePreset {
    const char *id;
    const char *name;
    const char *url_template; /* contains %s */
};

const std::vector<SearchEnginePreset> &ck_browser_search_engine_presets();
const SearchEnginePreset *ck_browser_find_search_preset(const std::string &id);

/* Returns true if input looks like a URL/host/IP/file path rather than a search query. */
bool ck_browser_input_is_url(const std::string &input);

/* URL-encodes query and substitutes %s in url_template. */
std::string ck_browser_build_search_url(const std::string &url_template, const std::string &query);

/* Decodes valid non-ASCII UTF-8 percent-encoded sequences in path/query/fragment for readable display. */
std::string ck_browser_format_url_for_display(const std::string &url);

class HistoryManager {
public:
    explicit HistoryManager(const std::string &storage_path = "", size_t max_entries = 5000);

    static std::string defaultStoragePath();

    void load();
    bool save() const;

    void recordVisit(const std::string &url, const std::string &title, int64_t timestamp = 0);
    std::vector<HistoryEntry> search(const std::string &query, size_t limit = 50) const;
    bool removeUrl(const std::string &url);
    void clearAll();
    size_t count() const { return entries_.size(); }
    const std::vector<HistoryEntry> &entries() const { return entries_; }

private:
    std::string storage_path_;
    size_t max_entries_ = 5000;
    std::vector<HistoryEntry> entries_; /* newest first */
};

#endif // CK_BROWSER_HISTORY_MANAGER_H
