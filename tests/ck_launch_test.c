/*
 * ck_launch_test.c - Unit tests for ck-launch XDG .desktop parser, precedence,
 *                    Exec field-code expansion, fuzzy ranker, and math evaluator.
 */

#define _GNU_SOURCE
#include "../src/ck-launch/ck-launch-index.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_file_str(const char *path, const char *body) {
    FILE *fp = fopen(path, "w");
    assert(fp != NULL);
    fputs(body, fp);
    fclose(fp);
}

int main(void) {
    /* 1. Inline calculator evaluation */
    double val = 0.0;
    char fmt[64];

    assert(ck_launch_eval_math("2 + 3 * 4", &val, fmt, sizeof(fmt)));
    assert(strcmp(fmt, "14") == 0);

    assert(ck_launch_eval_math("(1920 / 1280) * 100", &val, fmt, sizeof(fmt)));
    assert(strcmp(fmt, "150") == 0);

    assert(ck_launch_eval_math("2^10 + 0x10", &val, fmt, sizeof(fmt)));
    assert(strcmp(fmt, "1040") == 0);

    assert(ck_launch_eval_math("= sqrt(144)", &val, fmt, sizeof(fmt)));
    assert(strcmp(fmt, "12") == 0);

    /* Bare numbers without '=' or operators must not hijack app queries */
    assert(!ck_launch_eval_math("2048", &val, fmt, sizeof(fmt)));
    assert(ck_launch_eval_math("= 2048", &val, fmt, sizeof(fmt)) && strcmp(fmt, "2048") == 0);
    assert(!ck_launch_eval_math("dtfile", &val, fmt, sizeof(fmt)));
    assert(!ck_launch_eval_math("10 / 0", &val, fmt, sizeof(fmt)));

    /* 2. XDG Exec= field-code expansion */
    char cmd[512];
    ck_launch_expand_exec("papers %U", "Papers", "org.gnome.Papers", "/usr/share/applications/papers.desktop", NULL, cmd, sizeof(cmd));
    assert(strcmp(cmd, "papers") == 0);

    ck_launch_expand_exec("loupe %f", "Loupe", "loupe", "/usr/share/applications/loupe.desktop", "/tmp/my photo's.png", cmd, sizeof(cmd));
    assert(strcmp(cmd, "loupe '/tmp/my photo'\\''s.png'") == 0);

    /* 3. Synthetic XDG_DATA_HOME + XDG_DATA_DIRS scanning, override precedence & NoDisplay */
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = "/var/tmp";
    char tmpl[512];
    snprintf(tmpl, sizeof(tmpl), "%s/ck-launch-test-XXXXXX", tmp_base);
    char *work = mkdtemp(tmpl);
    assert(work != NULL);

    char user_share[640], sys_share[640], user_apps[700], sys_apps[700];
    snprintf(user_share, sizeof(user_share), "%s/user_share", work);
    snprintf(sys_share, sizeof(sys_share), "%s/sys_share", work);
    snprintf(user_apps, sizeof(user_apps), "%s/applications", user_share);
    snprintf(sys_apps, sizeof(sys_apps), "%s/applications", sys_share);
    mkdir(user_share, 0755);
    mkdir(sys_share, 0755);
    mkdir(user_apps, 0755);
    mkdir(sys_apps, 0755);

    char p1[768], p2[768], p3[768];
    snprintf(p1, sizeof(p1), "%s/nebula-editor.desktop", sys_apps);
    write_file_str(p1,
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=Nebula Vector Studio\n"
        "GenericName=Vector Graphics Editor\n"
        "Keywords=svg;illustration;draw;\n"
        "Categories=Graphics;2DGraphics;\n"
        "Exec=/bin/echo system-nebula %F\n"
    );

    /* User override of same Desktop File ID must win over system entry */
    snprintf(p2, sizeof(p2), "%s/nebula-editor.desktop", user_apps);
    write_file_str(p2,
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=Nebula Vector Pro (User)\n"
        "GenericName=Vector Graphics Editor\n"
        "Keywords=svg;illustration;\n"
        "Categories=Graphics;\n"
        "Exec=/bin/echo user-nebula %U\n"
    );

    /* NoDisplay=true must be excluded */
    snprintf(p3, sizeof(p3), "%s/hidden-helper.desktop", sys_apps);
    write_file_str(p3,
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=Internal Helper\n"
        "NoDisplay=true\n"
        "Exec=/bin/true\n"
    );

    setenv("XDG_DATA_HOME", user_share, 1);
    setenv("XDG_DATA_DIRS", sys_share, 1);

    CkLaunchCatalog cat;
    ck_launch_catalog_load(&cat);

    CkLaunchMatch matches[32];
    int nm = ck_launch_query(&cat, NULL, 0, "nebula svg", matches, 32);
    assert(nm >= 1);
    assert(strcmp(matches[0].item.id, "nebula-editor.desktop") == 0);
    assert(strcmp(matches[0].item.title, "Nebula Vector Pro (User)") == 0);
    assert(strcmp(matches[0].item.exec_cmd, "/bin/echo user-nebula") == 0);

    int nh = ck_launch_query(&cat, NULL, 0, "Internal Helper", matches, 32);
    assert(nh == 0);

    /* Open-window items rank alongside apps and match by fuzzy query */
    CkLaunchItem fake_win;
    memset(&fake_win, 0, sizeof(fake_win));
    fake_win.kind = CK_ITEM_WINDOW;
    strcpy(fake_win.id, "wl.0.dtterm");
    strcpy(fake_win.title, "Build Log - lima-cde");
    strcpy(fake_win.subtitle, "Open Window (Dtterm)");
    strcpy(fake_win.keywords, "window switch dtterm");

    nm = ck_launch_query(&cat, &fake_win, 1, "build lima", matches, 32);
    assert(nm == 1);
    assert(matches[0].item.kind == CK_ITEM_WINDOW);

    char rm_cmd[1024];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", work);
    assert(system(rm_cmd) == 0);

    printf("ck-launch index, XDG precedence, fuzzy search & math tests passed\n");
    return 0;
}
