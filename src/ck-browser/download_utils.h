#ifndef CK_BROWSER_DOWNLOAD_UTILS_H
#define CK_BROWSER_DOWNLOAD_UTILS_H

#include <cstdint>
#include <string>

std::string ck_browser_sanitize_filename(const std::string &suggested);
std::string ck_browser_unique_download_path(const std::string &dir, const std::string &filename);
std::string ck_browser_default_download_dir();
std::string ck_browser_format_bytes(int64_t bytes);
std::string ck_browser_format_download_summary(int active_count, int avg_percent, int total_count);

#endif // CK_BROWSER_DOWNLOAD_UTILS_H
