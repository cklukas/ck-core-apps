#ifndef CK_BROWSER_ERROR_PAGES_H
#define CK_BROWSER_ERROR_PAGES_H

#include <string>

std::string ck_browser_escape_html_text(const std::string &in);
std::string ck_browser_error_description(int error_code, const std::string &error_text);
std::string ck_browser_build_error_page_html(int error_code,
                                             const std::string &error_text,
                                             const std::string &failed_url);
std::string ck_browser_error_page_data_url(int error_code,
                                           const std::string &error_text,
                                           const std::string &failed_url);

#endif // CK_BROWSER_ERROR_PAGES_H
