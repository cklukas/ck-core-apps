#ifndef CK_BROWSER_X11_ENV_H
#define CK_BROWSER_X11_ENV_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool ck_browser_env_is_wayland(const char *wayland_display,
                               const char *xdg_session_type,
                               const char *ck_browser_xwayland);

bool ck_browser_env_is_motif_wayland(const char *motif_wl_active);

bool ck_browser_env_should_disable_gpu(const char *wlr_renderer,
                                       const char *dtwm_renderer,
                                       const char *libgl_always_software,
                                       const char *force_enable_gpu,
                                       const char *force_disable_gpu);

bool ck_browser_prepare_x11_environment(void);

#ifdef __cplusplus
}
#endif

#endif /* CK_BROWSER_X11_ENV_H */
