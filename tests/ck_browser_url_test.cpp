#include <cassert>
#include <cstdio>
#include <string>

#include "../src/ck-browser/history_manager.h"
#include "../src/ck-browser/url_utils.h"

static void test_normalize_url()
{
    assert(normalize_url(nullptr) == "");
    assert(normalize_url("") == "");

    /* Bare domains and host:port get https:// */
    assert(normalize_url("example.com") == "https://example.com");
    assert(normalize_url("example.com/path?a=1") == "https://example.com/path?a=1");
    assert(normalize_url("localhost:8080/app") == "https://localhost:8080/app");

    /* Explicit authority schemes are preserved */
    assert(normalize_url("http://example.com") == "http://example.com");
    assert(normalize_url("https://example.com/test") == "https://example.com/test");
    assert(normalize_url("HTTPS://Example.COM/Path") == "HTTPS://Example.COM/Path");
    assert(normalize_url("ftp://files.example.org/pub/") == "ftp://files.example.org/pub/");

    /* Special non-authority schemes are preserved */
    assert(normalize_url("about:blank") == "about:blank");
    assert(normalize_url("ABOUT:blank") == "ABOUT:blank");
    assert(normalize_url("chrome://version") == "chrome://version");
    assert(normalize_url("devtools://devtools/bundled/inspector.html") ==
           "devtools://devtools/bundled/inspector.html");
    assert(normalize_url("data:text/html,<h1>Hi</h1>") == "data:text/html,<h1>Hi</h1>");
    assert(normalize_url("file:///etc/hosts") == "file:///etc/hosts");
    assert(normalize_url("view-source:https://example.org") == "view-source:https://example.org");
    assert(normalize_url("javascript:void(0)") == "javascript:void(0)");
    assert(normalize_url("mailto:user@example.org") == "mailto:user@example.org");
}

static void test_extract_host_from_url()
{
    assert(extract_host_from_url("") == "");
    assert(extract_host_from_url("example.com") == "");
    assert(extract_host_from_url("https://") == "");
    assert(extract_host_from_url("file:///tmp/test.html") == "");

    assert(extract_host_from_url("https://example.org/path") == "example.org");
    assert(extract_host_from_url("HTTP://Sub.Example.ORG.:8080/path?q=1#frag") == "sub.example.org");
    assert(extract_host_from_url("https://user@example.org/path") == "example.org");
    assert(extract_host_from_url("https://user:pass@Example.ORG:8443/secret") == "example.org");
    assert(extract_host_from_url("http://[::1]:8080/index.html") == "[::1]");
    assert(extract_host_from_url("http://user:pass@[2001:DB8::1]:443/") == "[2001:db8::1]");
}

static void test_percent_encode_path()
{
    assert(percent_encode_path("") == "");
    assert(percent_encode_path("/usr/share/doc/index.html") == "/usr/share/doc/index.html");
    assert(percent_encode_path("/tmp/my file #1?100%.html") ==
           "/tmp/my%20file%20%231%3F100%25.html");
    /* UTF-8 bytes are percent-encoded as uppercase hex */
    assert(percent_encode_path("/tmp/\xC3\xA9.html") == "/tmp/%C3%A9.html");
    /* Embedded NUL bytes must be percent-encoded rather than passed through */
    assert(percent_encode_path(std::string("/a\0b", 4)) == "/a%00b");
}

static void test_utf8_percent_decoding()
{
    /* Plain URLs and host-only URLs pass through unchanged */
    assert(ck_browser_format_url_for_display("") == "");
    assert(ck_browser_format_url_for_display("https://example.org/plain") ==
           "https://example.org/plain");
    assert(ck_browser_format_url_for_display("https://example.org") ==
           "https://example.org");

    /* 2-byte, 3-byte, and 4-byte valid UTF-8 sequences decode in path, query, and fragment */
    assert(ck_browser_format_url_for_display("https://example.org/%C3%A9?q=%E6%97%A5%E6%9C%AC#%F0%9F%98%80") ==
           "https://example.org/\xC3\xA9?q=\xE6\x97\xA5\xE6\x9C\xAC#\xF0\x9F\x98\x80");
    /* Lowercase hex digits decode identically */
    assert(ck_browser_format_url_for_display("https://example.org/%c3%a9") ==
           "https://example.org/\xC3\xA9");

    /* ASCII percent-escapes remain encoded to preserve URL syntax */
    assert(ck_browser_format_url_for_display("https://example.org/a%20b%2Fc?x=1%26y=2%3Fz%23w") ==
           "https://example.org/a%20b%2Fc?x=1%26y=2%3Fz%23w");

    /* Invalid UTF-8, truncated sequences, overlongs, surrogates, and out-of-range remain encoded */
    assert(ck_browser_format_url_for_display("https://example.org/%80/%FF/%C3/%E2%80/%F0%9F%98") ==
           "https://example.org/%80/%FF/%C3/%E2%80/%F0%9F%98");
    assert(ck_browser_format_url_for_display("https://example.org/%C0%AF/%E0%80%AF/%ED%A0%80/%F4%90%80%80") ==
           "https://example.org/%C0%AF/%E0%80%AF/%ED%A0%80/%F4%90%80%80");

    /* C1 controls (U+0085 = C2 85), zero-width/bidi/BOM controls remain encoded */
    assert(ck_browser_format_url_for_display("https://example.org/%C2%85/%E2%80%8B/%E2%80%AE/%E2%81%A6/%EF%BB%BF") ==
           "https://example.org/%C2%85/%E2%80%8B/%E2%80%AE/%E2%81%A6/%EF%BB%BF");

    /* Non-authority schemes remain untouched */
    assert(ck_browser_format_url_for_display("data:text/plain,%C3%A9") ==
           "data:text/plain,%C3%A9");
    assert(ck_browser_format_url_for_display("mailto:%C3%A9@example.org") ==
           "mailto:%C3%A9@example.org");
}

int main()
{
    test_normalize_url();
    test_extract_host_from_url();
    test_percent_encode_path();
    test_utf8_percent_decoding();
    printf("ck_browser_url_test: all checks passed\n");
    return 0;
}
