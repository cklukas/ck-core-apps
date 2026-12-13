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

int ck_browser_compute_download_percent(int64_t received_bytes, int64_t total_bytes, int reported_percent)
{
    if (reported_percent >= 0 && reported_percent <= 100) {
        return reported_percent;
    }
    if (total_bytes > 0 && received_bytes >= 0) {
        if (received_bytes >= total_bytes) {
            return 100;
        }
        return (int)((received_bytes * 100LL) / total_bytes);
    }
    return -1;
}

std::string ck_browser_format_progress_bar(int percent, int width)
{
    if (width < 4) {
        width = 4;
    }
    if (percent < 0) {
        std::string bar((size_t)width, ' ');
        int mid = width / 2;
        if (mid >= 1 && mid + 1 < width) {
            bar[(size_t)(mid - 1)] = '.';
            bar[(size_t)mid] = '.';
            bar[(size_t)(mid + 1)] = '.';
        }
        return "[" + bar + "]  --%";
    }
    if (percent > 100) {
        percent = 100;
    }
    int filled = (percent * width + 50) / 100;
    if (filled < 0) filled = 0;
    if (filled > width) filled = width;
    std::string bar((size_t)filled, '#');
    bar.append((size_t)(width - filled), '-');
    char pct_buf[16];
    snprintf(pct_buf, sizeof(pct_buf), " %3d%%", percent);
    return "[" + bar + "]" + pct_buf;
}

std::string ck_browser_format_download_row(const std::string &filename,
                                           int64_t received_bytes,
                                           int64_t total_bytes,
                                           int reported_percent,
                                           bool complete,
                                           bool canceled,
                                           bool paused)
{
    std::string size_str = ck_browser_format_bytes(received_bytes);
    if (total_bytes > 0 && !complete) {
        size_str += " / " + ck_browser_format_bytes(total_bytes);
    }
    if (canceled) {
        return filename + "  [Canceled]  (" + size_str + ")";
    }
    int pct = complete ? 100 : ck_browser_compute_download_percent(received_bytes, total_bytes, reported_percent);
    std::string progress = ck_browser_format_progress_bar(pct, 10);
    std::string state_suffix;
    if (complete) {
        state_suffix = " Completed";
    } else if (paused) {
        state_suffix = " Paused";
    }
    return filename + "  " + progress + state_suffix + "  (" + size_str + ")";
}
