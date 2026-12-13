#ifndef CK_BROWSER_URL_UTILS_H
#define CK_BROWSER_URL_UTILS_H

#include <string>

std::string normalize_url(const char *input);
std::string extract_host_from_url(const std::string &url);
std::string percent_encode_path(const std::string &path);

#endif // CK_BROWSER_URL_UTILS_H
