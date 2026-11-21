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
