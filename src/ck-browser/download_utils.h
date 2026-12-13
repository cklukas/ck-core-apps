#ifndef CK_BROWSER_DOWNLOAD_UTILS_H
#define CK_BROWSER_DOWNLOAD_UTILS_H

#include <cstdint>
#include <string>

std::string ck_browser_sanitize_filename(const std::string &suggested);
std::string ck_browser_unique_download_path(const std::string &dir, const std::string &filename);
std::string ck_browser_default_download_dir();
std::string ck_browser_format_bytes(int64_t bytes);
std::string ck_browser_format_download_summary(int active_count, int avg_percent, int total_count);
int ck_browser_compute_download_percent(int64_t received_bytes, int64_t total_bytes, int reported_percent);
std::string ck_browser_format_progress_bar(int percent, int width = 10);
std::string ck_browser_format_download_row(const std::string &filename,
                                           int64_t received_bytes,
                                           int64_t total_bytes,
                                           int reported_percent,
                                           bool complete,
                                           bool canceled,
                                           bool paused);

#endif // CK_BROWSER_DOWNLOAD_UTILS_H
