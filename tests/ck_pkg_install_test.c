/*
 * ck_pkg_install_test.c - Unit tests for ck-pkg-install multi-distro backend
 */

#define _GNU_SOURCE
#include "../src/ck-pkg-install/ck-pkg-backend.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void test_name_validation(void) {
    assert(ck_pkg_name_is_valid("firefox"));
    assert(ck_pkg_name_is_valid("chromium-browser"));
    assert(ck_pkg_name_is_valid("g++14"));
    assert(ck_pkg_name_is_valid("libstdc++6_14.2.0-1"));
    assert(!ck_pkg_name_is_valid(""));
    assert(!ck_pkg_name_is_valid(NULL));
    assert(!ck_pkg_name_is_valid("-y"));
    assert(!ck_pkg_name_is_valid("--allow-unauthenticated"));
    assert(!ck_pkg_name_is_valid("firefox;rm -rf /"));
    assert(!ck_pkg_name_is_valid("firefox thunderbird"));
    assert(!ck_pkg_name_is_valid("../etc/passwd"));
}

static void test_candidate_parsing_and_mock_lookup(void) {
    char names[CK_PKG_MAX_CANDIDATES][CK_PKG_MAX_NAME];
    int n = ck_pkg_parse_candidates("chromium, chromium-browser, -bad, firefox", names);
    assert(n == 3);
    assert(strcmp(names[0], "chromium") == 0);
    assert(strcmp(names[1], "chromium-browser") == 0);
    assert(strcmp(names[2], "firefox") == 0);

    char tmpl[] = "/tmp/ck-pkg-test-XXXXXX";
    const char *base_tmp = getenv("TMPDIR");
    char dyn_tmpl[PATH_MAX];
    if (base_tmp && base_tmp[0]) {
        snprintf(dyn_tmpl, sizeof(dyn_tmpl), "%s/ck-pkg-test-XXXXXX", base_tmp);
    } else {
        snprintf(dyn_tmpl, sizeof(dyn_tmpl), "%s", tmpl);
    }
    char *dir = mkdtemp(dyn_tmpl);
    assert(dir != NULL);

    char mock_file[PATH_MAX];
    snprintf(mock_file, sizeof(mock_file), "%s/chromium-browser", dir);
    FILE *fp = fopen(mock_file, "w");
    assert(fp != NULL);
    fprintf(fp, "Version: 2:1snap1-0ubuntu4\nSummary: Chromium web browser\nInstalled: 0\n");
    fclose(fp);

    setenv("CK_PKG_MOCK_DIR", dir, 1);
    setenv("CK_PKG_BACKEND", "apt", 1);

    CkPkgBackend be = ck_pkg_detect_backend();
    assert(be == CK_PKG_BACKEND_APT);

    CkPkgInfo info;
    assert(ck_pkg_resolve_candidates(be, "chromium,chromium-browser", &info));
    assert(info.available);
    assert(!info.installed);
    assert(strcmp(info.matched_pkg, "chromium-browser") == 0);
    assert(strcmp(info.version, "2:1snap1-0ubuntu4") == 0);
    assert(strcmp(info.summary, "Chromium web browser") == 0);

    CkPkgInfo missing;
    assert(!ck_pkg_resolve_candidates(be, "skype,nxclient", &missing));
    assert(!missing.available);

    unlink(mock_file);
    rmdir(dir);
    unsetenv("CK_PKG_MOCK_DIR");
    unsetenv("CK_PKG_BACKEND");
}

static void test_install_argv_builders(void) {
    unsetenv("CK_PKG_MOCK_DIR");
    char storage[CK_PKG_MAX_ARGS][256];
    char *argv_out[CK_PKG_MAX_ARGS + 1];

    int n_apt = ck_pkg_build_install_argv(CK_PKG_BACKEND_APT, "firefox", false, storage, argv_out);
    assert(n_apt == 6);
    assert(strcmp(argv_out[0], "pkexec") == 0);
    assert(strcmp(argv_out[1], "/bin/sh") == 0);
    assert(strcmp(argv_out[5], "firefox") == 0);
    assert(argv_out[6] == NULL);

    int n_dnf = ck_pkg_build_install_argv(CK_PKG_BACKEND_DNF, "gimp", false, storage, argv_out);
    assert(n_dnf == 6);
    assert(strcmp(argv_out[0], "pkexec") == 0);
    assert(strcmp(argv_out[1], "dnf") == 0);
    assert(strcmp(argv_out[4], "--") == 0);
    assert(strcmp(argv_out[5], "gimp") == 0);

    int n_pkg_root = ck_pkg_build_install_argv(CK_PKG_BACKEND_PKG, "thunderbird", true, storage, argv_out);
    assert(n_pkg_root == 5);
    assert(strcmp(argv_out[0], "pkg") == 0);
    assert(strcmp(argv_out[1], "install") == 0);
    assert(strcmp(argv_out[4], "thunderbird") == 0);

    assert(ck_pkg_build_install_argv(CK_PKG_BACKEND_APT, "--evil", false, storage, argv_out) == 0);
}

int main(void) {
    test_name_validation();
    test_candidate_parsing_and_mock_lookup();
    test_install_argv_builders();
    printf("ck-pkg-install unit tests passed.\n");
    return 0;
}
