#include "url_utils.h"

#include <cctype>
#include <cstdio>
#include <cstring>

std::string normalize_url(const char *input)
{
    if (!input || input[0] == '\0') return std::string();
    std::string normalized(input);
    size_t colon = normalized.find(':');
    bool has_scheme = false;
    if (colon != std::string::npos && colon > 0) {
        std::string prefix = normalized.substr(0, colon);
        std::string lower;
        lower.reserve(prefix.size());
        for (char c : prefix) {
            if (c >= 'A' && c <= 'Z') lower.push_back((char)(c - 'A' + 'a'));
            else lower.push_back(c);
        }
        if (lower == "about" || lower == "chrome" || lower == "chrome-devtools" ||
            lower == "devtools" || lower == "data" || lower == "file" ||
            lower == "view-source" || lower == "javascript" || lower == "mailto") {
            has_scheme = true;
        } else if (normalized.size() >= colon + 3 && normalized[colon + 1] == '/' &&
                   normalized[colon + 2] == '/') {
            has_scheme = true;
        }
    }
    if (!has_scheme) {
        normalized.insert(0, "https://");
    }
    return normalized;
}

std::string extract_host_from_url(const std::string &url)
{
    size_t scheme = url.find("://");
    if (scheme == std::string::npos) return std::string();
    size_t start = scheme + 3;
    if (start >= url.size()) return std::string();
    size_t auth_end = start;
    while (auth_end < url.size()) {
        char ch = url[auth_end];
        if (ch == '/' || ch == '?' || ch == '#') break;
        auth_end++;
    }
    if (start >= auth_end) return std::string();
    std::string authority = url.substr(start, auth_end - start);
    size_t at_pos = authority.rfind('@');
    if (at_pos != std::string::npos) {
        authority.erase(0, at_pos + 1);
    }
    if (authority.empty()) return std::string();
    std::string host;
    if (authority[0] == '[') {
        size_t close_bracket = authority.find(']');
        if (close_bracket != std::string::npos) {
            host = authority.substr(0, close_bracket + 1);
        } else {
            host = authority;
        }
    } else {
        size_t colon = authority.find(':');
        host = (colon != std::string::npos) ? authority.substr(0, colon) : authority;
    }
    while (!host.empty() && host.back() == '.') {
        host.pop_back();
    }
    for (char &c : host) {
        c = (char)std::tolower((unsigned char)c);
    }
    return host;
}

std::string percent_encode_path(const std::string &path)
{
    static const char *safe_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.~/";
    std::string encoded;
    encoded.reserve(path.size());
    for (unsigned char ch : path) {
        if (ch != 0 && std::strchr(safe_chars, (char)ch)) {
            encoded.push_back((char)ch);
        } else {
            char buf[4];
            snprintf(buf, sizeof(buf), "%%%02X", ch);
            encoded += buf;
        }
    }
    return encoded;
}
