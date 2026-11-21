#include "x11_env.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

bool ck_browser_env_is_wayland(const char *wayland_display,
                               const char *xdg_session_type,
                               const char *ck_browser_xwayland)
{
    if (wayland_display && wayland_display[0] != '\0') {
        return true;
    }
    if (xdg_session_type && strcasecmp(xdg_session_type, "wayland") == 0) {
        return true;
    }
    if (ck_browser_xwayland && strcmp(ck_browser_xwayland, "1") == 0) {
        return true;
    }
    return false;
}

bool ck_browser_env_is_motif_wayland(const char *motif_wl_active)
{
    return motif_wl_active && strcmp(motif_wl_active, "1") == 0;
}

bool ck_browser_env_should_disable_gpu(const char *wlr_renderer,
                                       const char *dtwm_renderer,
                                       const char *libgl_always_software,
                                       const char *force_enable_gpu,
                                       const char *force_disable_gpu)
{
    if (force_enable_gpu && strcmp(force_enable_gpu, "1") == 0) {
        return false;
    }
    if (force_disable_gpu && force_disable_gpu[0] != '\0' &&
        strcmp(force_disable_gpu, "0") != 0) {
        return true;
    }
    if (wlr_renderer && strcasecmp(wlr_renderer, "pixman") == 0) {
        return true;
    }
    if (dtwm_renderer && strcasecmp(dtwm_renderer, "pixman") == 0) {
        return true;
    }
    if (libgl_always_software && strcmp(libgl_always_software, "1") == 0) {
        return true;
    }
    return false;
}

bool ck_browser_prepare_x11_environment(void)
{
    const char *wayland_display = getenv("WAYLAND_DISPLAY");
    const char *xdg_session_type = getenv("XDG_SESSION_TYPE");
    const char *ck_browser_xwayland = getenv("CK_BROWSER_XWAYLAND");

    bool under_wayland = ck_browser_env_is_wayland(wayland_display,
                                                   xdg_session_type,
                                                   ck_browser_xwayland);
    if (under_wayland) {
        /*
         * ck-browser embeds CEF inside an X11 Motif DrawingArea XID via
         * CefWindowInfo::SetAsChild(). Under Wayland sessions (such as
         * dtwm-wayland + Xwayland), Chromium's Ozone platform selection inspects
         * XDG_SESSION_TYPE and WAYLAND_DISPLAY early during CefInitialize() —
         * even when --ozone-platform=x11 is appended in
         * OnBeforeCommandLineProcessing() — and can select the Wayland Ozone
         * backend, returning a non-X11 AcceleratedWidget handle (0x1) that
         * immediately crashes XMoveResizeWindow() with BadWindow.
         *
         * Furthermore, Chromium's Linux GTK/Qt UI and input-method bridges
         * read GDK_BACKEND, GTK_IM_MODULE, QT_IM_MODULE, and QT_QPA_PLATFORM:
         * if GTK_IM_MODULE=wayland is inherited while GDK runs on X11, focusing
         * any web text input (e.g. Wikipedia's search box) calls
         * gdk_wayland_display_get_wl_display() on an X11 GdkDisplay and
         * immediately segfaults.
         *
         * Normalize all Wayland-specific session/toolkit variables to X11
         * before CEF initializes, while recording CK_BROWSER_XWAYLAND=1 for
         * child windows.
         */
        setenv("XDG_SESSION_TYPE", "x11", 1);
        unsetenv("WAYLAND_DISPLAY");
        setenv("GDK_BACKEND", "x11", 1);
        setenv("CK_BROWSER_XWAYLAND", "1", 1);
    }

    const char *gtk_im = getenv("GTK_IM_MODULE");
    if (gtk_im && strcasecmp(gtk_im, "wayland") == 0) {
        unsetenv("GTK_IM_MODULE");
    }
    const char *qt_im = getenv("QT_IM_MODULE");
    if (qt_im && strcasecmp(qt_im, "wayland") == 0) {
        unsetenv("QT_IM_MODULE");
    }
    const char *qt_qpa = getenv("QT_QPA_PLATFORM");
    if (qt_qpa && strcasecmp(qt_qpa, "wayland") == 0) {
        setenv("QT_QPA_PLATFORM", "xcb", 1);
    }
    return under_wayland;
}
