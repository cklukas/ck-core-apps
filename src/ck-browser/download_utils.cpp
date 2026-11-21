#include "download_utils.h"

#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>

std::string ck_browser_sanitize_filename(const std::string &suggested)
{
    /* Strip any directory components first */
    size_t slash = suggested.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? suggested : suggested.substr(slash + 1);

    std::string out;
    out.reserve(base.size());
    for (unsigned char c : base) {
        if (c < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == ':') {
            out.push_back('_');
        } else {
            out.push_back((char)c);
        }
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) {
        out.erase(out.begin());
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    if (out.empty() || out == "." || out == "..") {
        return "download";
    }
    return out;
}

static bool path_exists(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

std::string ck_browser_unique_download_path(const std::string &dir, const std::string &filename)
{
    std::string safe_name = ck_browser_sanitize_filename(filename);
    std::string clean_dir = dir;
    while (clean_dir.size() > 1 && clean_dir.back() == '/') {
        clean_dir.pop_back();
    }
    if (clean_dir.empty()) {
        clean_dir = ".";
    }

    std::string candidate = clean_dir + "/" + safe_name;
    if (!path_exists(candidate)) {
        return candidate;
    }

    size_t dot = safe_name.rfind('.');
    std::string stem = (dot == std::string::npos || dot == 0) ? safe_name : safe_name.substr(0, dot);
    std::string ext = (dot == std::string::npos || dot == 0) ? std::string() : safe_name.substr(dot);

    for (int i = 1; i <= 9999; ++i) {
        char buf[32];
        snprintf(buf, sizeof(buf), " (%d)", i);
        candidate = clean_dir + "/" + stem + buf + ext;
        if (!path_exists(candidate)) {
            return candidate;
        }
    }
    return clean_dir + "/" + stem + "_new" + ext;
}

std::string ck_browser_default_download_dir()
{
    const char *home = getenv("HOME");
    if (home && home[0] != '\0') {
        std::string downloads = std::string(home) + "/Downloads";
        struct stat st;
        if (stat(downloads.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
            return downloads;
        }
        if (mkdir(downloads.c_str(), 0755) == 0) {
            return downloads;
        }
        return std::string(home);
    }
    return ".";
}

std::string ck_browser_format_bytes(int64_t bytes)
{
    if (bytes < 0) bytes = 0;
    char buf[64];
    if (bytes < 1024) {
        snprintf(buf, sizeof(buf), "%lld B", (long long)bytes);
    } else if (bytes < 1024 * 1024) {
        snprintf(buf, sizeof(buf), "%.1f KB", (double)bytes / 1024.0);
    } else if (bytes < 1024LL * 1024LL * 1024LL) {
        snprintf(buf, sizeof(buf), "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    } else {
        snprintf(buf, sizeof(buf), "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    }
    return std::string(buf);
}

std::string ck_browser_format_download_summary(int active_count, int avg_percent, int total_count)
{
    char buf[64];
    if (active_count > 0) {
        if (avg_percent >= 0 && avg_percent <= 100) {
            snprintf(buf, sizeof(buf), "Downloads: %d (%d%%)", active_count, avg_percent);
        } else {
            snprintf(buf, sizeof(buf), "Downloads: %d active", active_count);
        }
        return std::string(buf);
    }
    if (total_count > 0) {
        snprintf(buf, sizeof(buf), "Downloads (%d)", total_count);
        return std::string(buf);
    }
    return "Downloads";
}
