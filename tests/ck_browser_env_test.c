#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ck-browser/x11_env.h"

static void reset_env(void)
{
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("XDG_SESSION_TYPE");
    unsetenv("CK_BROWSER_XWAYLAND");
    unsetenv("GDK_BACKEND");
    unsetenv("GTK_IM_MODULE");
    unsetenv("QT_IM_MODULE");
    unsetenv("QT_QPA_PLATFORM");
}

static void test_detection(void)
{
    assert(!ck_browser_env_is_wayland(NULL, NULL, NULL));
    assert(!ck_browser_env_is_wayland("", "x11", "0"));
    assert(ck_browser_env_is_wayland("wayland-0", NULL, NULL));
    assert(ck_browser_env_is_wayland(NULL, "wayland", NULL));
    assert(ck_browser_env_is_wayland(NULL, "Wayland", NULL));
    assert(ck_browser_env_is_wayland("wayland-0", "wayland", NULL));
    assert(ck_browser_env_is_wayland(NULL, "x11", "1"));
}

static void test_prepare_pure_x11(void)
{
    reset_env();
    setenv("XDG_SESSION_TYPE", "x11", 1);

    assert(!ck_browser_prepare_x11_environment());
    assert(getenv("WAYLAND_DISPLAY") == NULL);
    assert(strcmp(getenv("XDG_SESSION_TYPE"), "x11") == 0);
    assert(getenv("CK_BROWSER_XWAYLAND") == NULL);
}

static void test_prepare_wayland_full_session(void)
{
    reset_env();
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("GDK_BACKEND", "wayland", 1);
    setenv("GTK_IM_MODULE", "wayland", 1);
    setenv("QT_IM_MODULE", "wayland", 1);
    setenv("QT_QPA_PLATFORM", "wayland", 1);

    assert(ck_browser_prepare_x11_environment());
    assert(getenv("WAYLAND_DISPLAY") == NULL);
    assert(strcmp(getenv("XDG_SESSION_TYPE"), "x11") == 0);
    assert(strcmp(getenv("GDK_BACKEND"), "x11") == 0);
    assert(getenv("GTK_IM_MODULE") == NULL);
    assert(getenv("QT_IM_MODULE") == NULL);
    assert(strcmp(getenv("QT_QPA_PLATFORM"), "xcb") == 0);
    assert(strcmp(getenv("CK_BROWSER_XWAYLAND"), "1") == 0);

    /* Child ck-browser inheriting normalized env still recognizes XWayland. */
    assert(ck_browser_prepare_x11_environment());
    assert(getenv("WAYLAND_DISPLAY") == NULL);
    assert(strcmp(getenv("XDG_SESSION_TYPE"), "x11") == 0);
    assert(strcmp(getenv("GDK_BACKEND"), "x11") == 0);
    assert(strcmp(getenv("CK_BROWSER_XWAYLAND"), "1") == 0);
}

static void test_preserve_non_wayland_im(void)
{
    reset_env();
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
    setenv("GTK_IM_MODULE", "ibus", 1);
    setenv("QT_IM_MODULE", "fcitx", 1);

    assert(ck_browser_prepare_x11_environment());
    assert(strcmp(getenv("GTK_IM_MODULE"), "ibus") == 0);
    assert(strcmp(getenv("QT_IM_MODULE"), "fcitx") == 0);
}

static void test_prepare_xdg_session_type_only(void)
{
    reset_env();
    setenv("XDG_SESSION_TYPE", "wayland", 1);

    assert(ck_browser_prepare_x11_environment());
    assert(getenv("WAYLAND_DISPLAY") == NULL);
    assert(strcmp(getenv("XDG_SESSION_TYPE"), "x11") == 0);
    assert(strcmp(getenv("CK_BROWSER_XWAYLAND"), "1") == 0);
}

static void test_motif_wayland_and_gpu_detection(void)
{
    assert(!ck_browser_env_is_motif_wayland(NULL));
    assert(!ck_browser_env_is_motif_wayland(""));
    assert(!ck_browser_env_is_motif_wayland("0"));
    assert(ck_browser_env_is_motif_wayland("1"));

    /* Default (no software renderer hints): GPU enabled */
    assert(!ck_browser_env_should_disable_gpu(NULL, NULL, NULL, NULL, NULL));
    assert(!ck_browser_env_should_disable_gpu("gles2", "gpu", "0", NULL, NULL));
    assert(!ck_browser_env_should_disable_gpu("vulkan", "gpu", NULL, NULL, "0"));

    /* Software renderer hints disable GPU */
    assert(ck_browser_env_should_disable_gpu("pixman", NULL, NULL, NULL, NULL));
    assert(ck_browser_env_should_disable_gpu("PIXMAN", NULL, NULL, NULL, NULL));
    assert(ck_browser_env_should_disable_gpu(NULL, "pixman", NULL, NULL, NULL));
    assert(ck_browser_env_should_disable_gpu(NULL, NULL, "1", NULL, NULL));
    assert(ck_browser_env_should_disable_gpu(NULL, NULL, NULL, NULL, "1"));

    /* Explicit CK_BROWSER_ENABLE_GPU=1 overrides software hints */
    assert(!ck_browser_env_should_disable_gpu("pixman", "pixman", "1", "1", "1"));
}

int main(void)
{
    test_detection();
    test_prepare_pure_x11();
    test_prepare_wayland_full_session();
    test_preserve_non_wayland_im();
    test_prepare_xdg_session_type_only();
    test_motif_wayland_and_gpu_detection();
    printf("ck_browser_env_test: all checks passed\n");
    return 0;
}
