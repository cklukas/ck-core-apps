#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

#include "../src/ck-browser/error_pages.h"
#include "../src/ck-browser/zoom_store.h"

int main()
{
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = ".";
    std::string path = std::string(tmp_base) + "/ck-browser-zoom-test-" + std::to_string((long)getpid()) + ".tsv";
    unlink(path.c_str());

    {
        ZoomStore zs(path);
        zs.load();
        assert(zs.count() == 0);
        double lvl = 0.0;
        assert(!zs.getZoom("example.org", &lvl));

        zs.setZoom("Example.ORG", 1.25);
        zs.setZoom("docs.example.org", -0.5);
        assert(zs.count() == 2);
        assert(zs.getZoom("example.org", &lvl) && std::fabs(lvl - 1.25) < 0.001);
        assert(zs.getZoom("DOCS.EXAMPLE.ORG", &lvl) && std::fabs(lvl + 0.5) < 0.001);
    }

    {
        ZoomStore reloaded(path);
        reloaded.load();
        assert(reloaded.count() == 2);
        double lvl = 0.0;
        assert(reloaded.getZoom("example.org", &lvl) && std::fabs(lvl - 1.25) < 0.001);

        /* Resetting to 0.0 prunes the entry */
        reloaded.setZoom("example.org", 0.0);
        assert(reloaded.count() == 1);
        assert(!reloaded.getZoom("example.org", &lvl));

        reloaded.clearAll();
        assert(reloaded.count() == 0);
    }

    /* Error page HTML escaping & structure */
    std::string html = ck_browser_build_error_page_html(-105, "ERR_NAME_NOT_RESOLVED", "https://bad.<script>/?a=1&b=2");
    assert(html.find("&lt;script&gt;") != std::string::npos);
    assert(html.find("<script>") == std::string::npos);
    assert(html.find("Try Again") != std::string::npos);
    assert(html.find("DNS") != std::string::npos);

    std::string data_url = ck_browser_error_page_data_url(-106, "ERR_INTERNET_DISCONNECTED", "https://example.org");
    assert(data_url.rfind("data:text/html;charset=utf-8,", 0) == 0);

    unlink(path.c_str());
    printf("ck_browser_zoom_test: all checks passed\n");
    return 0;
}
