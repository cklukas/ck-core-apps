#include "error_pages.h"

#include <cstdio>
#include <sstream>

std::string ck_browser_escape_html_text(const std::string &in)
{
    std::string out;
    out.reserve(in.size() + 16);
    for (char c : in) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string ck_browser_error_description(int error_code, const std::string &error_text)
{
    /* Standard Chromium net error codes */
    switch (error_code) {
        case -105: return "The server's DNS address could not be resolved. Check the spelling of the address or your network connection.";
        case -106: return "Your computer appears to be offline. Check your network connection and try again.";
        case -102: return "The server actively refused the connection.";
        case -118: return "The connection timed out before the server responded.";
        case -101: return "The connection was unexpectedly reset by the remote host.";
        case -200:
        case -201:
        case -202:
        case -207:
            return "The site's TLS/SSL security certificate could not be verified.";
        case -6:
            return "The requested local file could not be found.";
        default:
            if (!error_text.empty()) {
                return "The page could not be loaded (" + error_text + ").";
            }
            return "The page could not be loaded due to a network error.";
    }
}

std::string ck_browser_build_error_page_html(int error_code,
                                             const std::string &error_text,
                                             const std::string &failed_url)
{
    std::string esc_url = ck_browser_escape_html_text(failed_url);
    std::string esc_err = ck_browser_escape_html_text(error_text.empty() ? "ERR_FAILED" : error_text);
    std::string esc_desc = ck_browser_escape_html_text(ck_browser_error_description(error_code, error_text));

    std::ostringstream html;
    html << "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
         << "<title>Unable to load page</title>"
         << "<style>"
         << "body{font-family:sans-serif;background:#d6cfc7;color:#1e1e1e;margin:0;padding:48px 24px;}"
         << ".card{max-width:620px;margin:0 auto;background:#ebe6df;border:2px solid #7d756d;"
         << "box-shadow:inset 1px 1px 0 #fff,3px 3px 0 rgba(0,0,0,.18);padding:24px 28px;}"
         << "h1{margin:0 0 10px 0;font-size:20px;color:#2b3a4a;}"
         << ".url{font-family:monospace;background:#fff;border:1px solid #999;padding:6px 8px;"
         << "word-break:break-all;margin:10px 0 14px 0;font-size:13px;}"
         << "p{line-height:1.5;margin:0 0 14px 0;font-size:14px;}"
         << ".code{font-family:monospace;color:#5a544d;font-size:12px;margin-bottom:18px;}"
         << "a.btn{display:inline-block;background:#4b7a8c;color:#fff;text-decoration:none;"
         << "padding:8px 18px;border:2px outset #6d9eb0;font-weight:bold;font-size:13px;}"
         << "a.btn:hover{background:#3d6878;}"
         << "</style></head><body><div class=\"card\">"
         << "<h1>This page cannot be reached</h1>"
         << "<div class=\"url\">" << esc_url << "</div>"
         << "<p>" << esc_desc << "</p>"
         << "<div class=\"code\">Error: " << esc_err << " (" << error_code << ")</div>"
         << "<a class=\"btn\" href=\"" << esc_url << "\">Try Again</a>"
         << "</div></body></html>";
    return html.str();
}

static std::string percent_encode_data_uri(const std::string &in)
{
    std::string out;
    out.reserve(in.size() * 2);
    for (unsigned char c : in) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            char buf[4];
            snprintf(buf, sizeof(buf), "%%%02X", (unsigned int)c);
            out.append(buf);
        }
    }
    return out;
}

std::string ck_browser_error_page_data_url(int error_code,
                                           const std::string &error_text,
                                           const std::string &failed_url)
{
    return "data:text/html;charset=utf-8," +
           percent_encode_data_uri(ck_browser_build_error_page_html(error_code, error_text, failed_url));
}
