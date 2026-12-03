#include "history_manager.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sys/stat.h>

static void ensure_parent_dir(const std::string &path)
{
    size_t slash = path.rfind('/');
    if (slash == std::string::npos || slash == 0) return;
    std::string dir = path.substr(0, slash);
    size_t pos = 1;
    while ((pos = dir.find('/', pos)) != std::string::npos) {
        mkdir(dir.substr(0, pos).c_str(), 0755);
        pos++;
    }
    mkdir(dir.c_str(), 0755);
}

static std::string to_lower_ascii(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back((char)std::tolower(c));
    }
    return out;
}

static std::string sanitize_tsv(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\t' || c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

const std::vector<SearchEnginePreset> &ck_browser_search_engine_presets()
{
    static const std::vector<SearchEnginePreset> kPresets = {
        {"duckduckgo", "DuckDuckGo", "https://duckduckgo.com/?q=%s"},
        {"startpage", "Startpage", "https://www.startpage.com/do/search?q=%s"},
        {"wikipedia", "Wikipedia", "https://en.wikipedia.org/w/index.php?search=%s"},
        {"google", "Google", "https://www.google.com/search?q=%s"},
    };
    return kPresets;
}

const SearchEnginePreset *ck_browser_find_search_preset(const std::string &id)
{
    const auto &presets = ck_browser_search_engine_presets();
    for (const auto &p : presets) {
        if (id == p.id) return &p;
    }
    return nullptr;
}

bool ck_browser_input_is_url(const std::string &input)
{
    size_t first = input.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return false;
    size_t last = input.find_last_not_of(" \t\r\n");
    std::string s = input.substr(first, last - first + 1);
    if (s.empty()) return false;

    /* Any internal whitespace -> search query */
    for (unsigned char c : s) {
        if (std::isspace(c)) return false;
    }

    /* Explicit schemes */
    if (s.find("://") != std::string::npos ||
        s.rfind("about:", 0) == 0 ||
        s.rfind("view-source:", 0) == 0 ||
        s.rfind("data:", 0) == 0 ||
        s.rfind("chrome:", 0) == 0 ||
        s.rfind("file:", 0) == 0) {
        return true;
    }

    /* Local filesystem path */
    if (s[0] == '/') return true;

    /* localhost or localhost:port */
    std::string low = to_lower_ascii(s);
    if (low == "localhost" || low.rfind("localhost:", 0) == 0 || low.rfind("localhost/", 0) == 0) {
        return true;
    }

    /* IPv6 literal [::1] */
    if (s.front() == '[' && s.find(']') != std::string::npos) {
        return true;
    }

    /* host:port or domain.tld (must have a dot not at start/end and valid host chars before first '/') */
    size_t slash = s.find('/');
    std::string host = (slash == std::string::npos) ? s : s.substr(0, slash);
    size_t colon = host.find(':');
    if (colon != std::string::npos && colon > 0 && colon + 1 < host.size()) {
        bool all_digits = true;
        for (size_t i = colon + 1; i < host.size(); ++i) {
            if (!std::isdigit((unsigned char)host[i])) {
                all_digits = false;
                break;
            }
        }
        if (all_digits) return true;
    }

    size_t dot = host.find('.');
    if (dot != std::string::npos && dot > 0 && dot + 1 < host.size() && host.back() != '.') {
        return true;
    }
    return false;
}

static std::string url_encode_query(const std::string &query)
{
    std::string out;
    out.reserve(query.size() * 3);
    for (unsigned char c : query) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            char buf[4];
            snprintf(buf, sizeof(buf), "%%%02X", (unsigned int)c);
            out.append(buf);
        }
    }
    return out;
}

std::string ck_browser_build_search_url(const std::string &url_template, const std::string &query)
{
    std::string encoded = url_encode_query(query);
    std::string tmpl = url_template.empty() ? "https://duckduckgo.com/?q=%s" : url_template;
    size_t pos = tmpl.find("%s");
    if (pos == std::string::npos) {
        return tmpl + encoded;
    }
    return tmpl.substr(0, pos) + encoded + tmpl.substr(pos + 2);
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool decode_pct_byte(const std::string &s, size_t pos, unsigned char *out_byte)
{
    if (pos + 2 >= s.size() || s[pos] != '%') return false;
    int hi = hex_val(s[pos + 1]);
    int lo = hex_val(s[pos + 2]);
    if (hi < 0 || lo < 0) return false;
    *out_byte = (unsigned char)((hi << 4) | lo);
    return true;
}

std::string ck_browser_format_url_for_display(const std::string &url)
{
    if (url.empty() || url.find('%') == std::string::npos) return url;

    size_t scheme_sep = url.find("://");
    if (scheme_sep == std::string::npos) return url;
    size_t start = url.find_first_of("/?#", scheme_sep + 3);
    if (start == std::string::npos) return url;

    std::string out;
    out.reserve(url.size());
    out.append(url, 0, start);

    size_t i = start;
    while (i < url.size()) {
        unsigned char b0 = 0;
        if (url[i] != '%' || !decode_pct_byte(url, i, &b0)) {
            out.push_back(url[i++]);
            continue;
        }
        /* Keep ASCII percent-escapes encoded so URL syntax stays unambiguous. */
        if (b0 < 0x80) {
            out.append(url, i, 3);
            i += 3;
            continue;
        }

        int seq_len = 0;
        uint32_t cp = 0;
        uint32_t min_cp = 0;
        if ((b0 & 0xE0) == 0xC0) {
            seq_len = 2;
            cp = b0 & 0x1F;
            min_cp = 0x80;
        } else if ((b0 & 0xF0) == 0xE0) {
            seq_len = 3;
            cp = b0 & 0x0F;
            min_cp = 0x800;
        } else if ((b0 & 0xF8) == 0xF0) {
            seq_len = 4;
            cp = b0 & 0x07;
            min_cp = 0x10000;
        } else {
            out.append(url, i, 3);
            i += 3;
            continue;
        }

        unsigned char bytes[4] = {b0, 0, 0, 0};
        bool valid = true;
        for (int k = 1; k < seq_len; ++k) {
            unsigned char bk = 0;
            if (!decode_pct_byte(url, i + (size_t)k * 3, &bk) || (bk & 0xC0) != 0x80) {
                valid = false;
                break;
            }
            bytes[k] = bk;
            cp = (cp << 6) | (bk & 0x3F);
        }

        if (valid) {
            if (cp < min_cp || cp > 0x10FFFF ||
                (cp >= 0xD800 && cp <= 0xDFFF) ||
                (cp >= 0x0080 && cp <= 0x009F) ||
                (cp >= 0x200B && cp <= 0x200F) ||
                (cp >= 0x202A && cp <= 0x202E) ||
                (cp >= 0x2066 && cp <= 0x2069) ||
                cp == 0xFEFF) {
                valid = false;
            }
        }

        if (valid) {
            for (int k = 0; k < seq_len; ++k) {
                out.push_back((char)bytes[k]);
            }
            i += (size_t)seq_len * 3;
        } else {
            out.append(url, i, 3);
            i += 3;
        }
    }
    return out;
}

std::string HistoryManager::defaultStoragePath()
{
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0] != '\0') {
        return std::string(xdg) + "/ck-core/ck-browser-history.tsv";
    }
    const char *home = getenv("HOME");
    if (home && home[0] != '\0') {
        return std::string(home) + "/.local/share/ck-core/ck-browser-history.tsv";
    }
    return "ck-browser-history.tsv";
}

HistoryManager::HistoryManager(const std::string &storage_path, size_t max_entries)
    : storage_path_(storage_path.empty() ? defaultStoragePath() : storage_path),
      max_entries_(max_entries > 0 ? max_entries : 1)
{
}

void HistoryManager::load()
{
    entries_.clear();
    std::ifstream in(storage_path_);
    if (!in.is_open()) return;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        HistoryEntry e;
        e.timestamp = std::strtoll(line.substr(0, t1).c_str(), nullptr, 10);
        e.url = line.substr(t1 + 1, t2 - t1 - 1);
        e.title = line.substr(t2 + 1);
        if (!e.url.empty()) {
            entries_.push_back(std::move(e));
        }
    }
    if (entries_.size() > max_entries_) {
        entries_.resize(max_entries_);
    }
}

bool HistoryManager::save() const
{
    ensure_parent_dir(storage_path_);
    std::ofstream out(storage_path_, std::ios::trunc);
    if (!out.is_open()) return false;
    for (const auto &e : entries_) {
        out << e.timestamp << '\t'
            << sanitize_tsv(e.url) << '\t'
            << sanitize_tsv(e.title) << '\n';
    }
    return out.good();
}

void HistoryManager::recordVisit(const std::string &url, const std::string &title, int64_t timestamp)
{
    if (url.empty()) return;
    if (url.rfind("about:", 0) == 0 || url.rfind("devtools:", 0) == 0) return;
    int64_t ts = (timestamp > 0) ? timestamp : (int64_t)std::time(nullptr);

    /* Deduplicate most recent occurrence of the same URL so history stays tidy */
    std::string kept_title = title;
    for (auto it = entries_.begin(); it != entries_.end(); ++it) {
        if (it->url == url) {
            if (kept_title.empty()) kept_title = it->title;
            entries_.erase(it);
            break;
        }
    }
    entries_.insert(entries_.begin(), HistoryEntry{ts, url, kept_title});
    if (entries_.size() > max_entries_) {
        entries_.resize(max_entries_);
    }
    save();
}

std::vector<HistoryEntry> HistoryManager::search(const std::string &query, size_t limit) const
{
    std::vector<HistoryEntry> result;
    std::string needle = to_lower_ascii(query);
    for (const auto &e : entries_) {
        if (needle.empty() ||
            to_lower_ascii(e.url).find(needle) != std::string::npos ||
            to_lower_ascii(e.title).find(needle) != std::string::npos) {
            result.push_back(e);
            if (result.size() >= limit) break;
        }
    }
    return result;
}

bool HistoryManager::removeUrl(const std::string &url)
{
    size_t before = entries_.size();
    entries_.erase(
        std::remove_if(entries_.begin(), entries_.end(),
                       [&](const HistoryEntry &e) { return e.url == url; }),
        entries_.end());
    if (entries_.size() != before) {
        save();
        return true;
    }
    return false;
}

void HistoryManager::clearAll()
{
    entries_.clear();
    save();
}
