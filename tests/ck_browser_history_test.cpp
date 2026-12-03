#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

#include "../src/ck-browser/history_manager.h"

int main()
{
    /* URL vs search query classifier */
    assert(ck_browser_input_is_url("https://www.wikipedia.org"));
    assert(ck_browser_input_is_url("http://localhost:8080/test"));
    assert(ck_browser_input_is_url("localhost"));
    assert(ck_browser_input_is_url("example.com"));
    assert(ck_browser_input_is_url("docs.example.org/guide"));
    assert(ck_browser_input_is_url("127.0.0.1:3000"));
    assert(ck_browser_input_is_url("[::1]:8000"));
    assert(ck_browser_input_is_url("file:///tmp/index.html"));
    assert(ck_browser_input_is_url("view-source:https://example.org"));
    assert(ck_browser_input_is_url("/usr/share/doc/index.html"));

    assert(!ck_browser_input_is_url(""));
    assert(!ck_browser_input_is_url("   "));
    assert(!ck_browser_input_is_url("motif programming guide"));
    assert(!ck_browser_input_is_url("wikipedia"));
    assert(!ck_browser_input_is_url("what is cde desktop?"));

    /* Search URL builder & presets */
    assert(ck_browser_find_search_preset("duckduckgo") != nullptr);
    assert(ck_browser_find_search_preset("startpage") != nullptr);
    assert(ck_browser_find_search_preset("wikipedia") != nullptr);
    assert(ck_browser_find_search_preset("google") != nullptr);
    assert(ck_browser_find_search_preset("nonexistent") == nullptr);

    assert(ck_browser_build_search_url("https://duckduckgo.com/?q=%s", "hello world & more") ==
           "https://duckduckgo.com/?q=hello+world+%26+more");

    /* Readable UTF-8 URL display decoding */
    assert(ck_browser_format_url_for_display(
               "https://ru.wikipedia.org/wiki/%D0%97%D0%B0%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F_%D1%81%D1%82%D1%80%D0%B0%D0%BD%D0%B8%D1%86%D0%B0") ==
           "https://ru.wikipedia.org/wiki/\xD0\x97\xD0\xB0\xD0\xB3\xD0\xBB\xD0\xB0\xD0\xB2\xD0\xBD\xD0\xB0\xD1\x8F_\xD1\x81\xD1\x82\xD1\x80\xD0\xB0\xD0\xBD\xD0\xB8\xD1\x86\xD0\xB0");
    /* CJK 3-byte UTF-8 and query param with preserved ASCII %20 / %26 */
    assert(ck_browser_format_url_for_display(
               "https://ja.wikipedia.org/wiki/%E6%97%A5%E6%9C%AC?q=a%20b%26c") ==
           "https://ja.wikipedia.org/wiki/\xE6\x97\xA5\xE6\x9C\xAC?q=a%20b%26c");
    /* Invalid UTF-8 bytes and truncated sequences remain percent-encoded */
    assert(ck_browser_format_url_for_display("https://example.org/%FF%FE/%D0") ==
           "https://example.org/%FF%FE/%D0");
    /* Bidi override (U+202E = E2 80 AE) remains percent-encoded */
    assert(ck_browser_format_url_for_display("https://example.org/%E2%80%AEtest") ==
           "https://example.org/%E2%80%AEtest");
    /* Non-authority schemes (data:) and plain URLs remain untouched */
    assert(ck_browser_format_url_for_display("data:text/plain,%D0%97") ==
           "data:text/plain,%D0%97");
    assert(ck_browser_format_url_for_display("https://example.org/plain") ==
           "https://example.org/plain");
    /* 4-byte UTF-8 emoji, file:// UTF-8 paths, overlong/surrogate/out-of-range rejection */
    assert(ck_browser_format_url_for_display("https://example.org/%F0%9F%98%80") ==
           "https://example.org/\xF0\x9F\x98\x80");
    assert(ck_browser_format_url_for_display("file:///tmp/%D0%BF%D1%80%D0%B8%D0%B2%D0%B5%D1%82.html") ==
           "file:///tmp/\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82.html");
    assert(ck_browser_format_url_for_display("https://example.org/%C0%AF/%E0%80%AF/%ED%A0%80/%F4%90%80%80") ==
           "https://example.org/%C0%AF/%E0%80%AF/%ED%A0%80/%F4%90%80%80");

    /* History persistence, dedup, cap, search, remove, clear */
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = ".";
    std::string path = std::string(tmp_base) + "/ck-browser-hist-test-" + std::to_string((long)getpid()) + ".tsv";
    unlink(path.c_str());

    {
        HistoryManager hm(path, 3);
        hm.load();
        assert(hm.count() == 0);

        hm.recordVisit("https://a.example", "Alpha", 100);
        hm.recordVisit("https://b.example", "Beta", 200);
        hm.recordVisit("https://c.example", "Gamma", 300);
        assert(hm.count() == 3);
        assert(hm.entries()[0].url == "https://c.example");

        /* Dedup moves existing URL to top */
        hm.recordVisit("https://a.example", "Alpha Updated", 400);
        assert(hm.count() == 3);
        assert(hm.entries()[0].url == "https://a.example");
        assert(hm.entries()[0].title == "Alpha Updated");

        /* Cap evicts oldest */
        hm.recordVisit("https://d.example", "Delta", 500);
        assert(hm.count() == 3);
        assert(hm.entries()[2].url == "https://c.example");
    }

    {
        HistoryManager reloaded(path, 10);
        reloaded.load();
        assert(reloaded.count() == 3);
        auto hits = reloaded.search("alpha", 10);
        assert(hits.size() == 1);
        assert(hits[0].url == "https://a.example");

        assert(reloaded.removeUrl("https://a.example"));
        assert(reloaded.count() == 2);

        reloaded.clearAll();
        assert(reloaded.count() == 0);
    }

    unlink(path.c_str());
    printf("ck_browser_history_test: all checks passed\n");
    return 0;
}
