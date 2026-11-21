#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

#include "../src/ck-browser/permission_store.h"

int main()
{
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = ".";
    std::string path = std::string(tmp_base) + "/ck-browser-perm-test-" + std::to_string((long)getpid()) + ".tsv";
    unlink(path.c_str());

    {
        PermissionStore store(path);
        store.load();
        assert(store.count() == 0);
        assert(store.lookup("https://example.org", "Notifications") == PermissionDecision::Ask);

        store.remember("https://example.org", "Notifications", true);
        store.remember("https://example.org", "Geolocation", false);
        assert(store.count() == 2);
        assert(store.lookup("https://example.org", "Notifications") == PermissionDecision::Allow);
        assert(store.lookup("https://example.org", "Geolocation") == PermissionDecision::Deny);
    }

    {
        PermissionStore reloaded(path);
        reloaded.load();
        assert(reloaded.count() == 2);
        assert(reloaded.lookup("https://example.org", "Notifications") == PermissionDecision::Allow);
        assert(reloaded.lookup("https://example.org", "Geolocation") == PermissionDecision::Deny);

        /* Override existing decision */
        reloaded.remember("https://example.org", "Geolocation", true);
        assert(reloaded.lookup("https://example.org", "Geolocation") == PermissionDecision::Allow);

        reloaded.clearAll();
        assert(reloaded.count() == 0);
    }

    {
        PermissionStore empty(path);
        empty.load();
        assert(empty.count() == 0);
    }

    assert(ck_browser_permission_mask_label(1u << 15) == "Notifications");
    assert(ck_browser_permission_mask_label((1u << 1) | (1u << 12)) == "Camera, Microphone");

    unlink(path.c_str());
    printf("ck_browser_permission_test: all checks passed\n");
    return 0;
}
