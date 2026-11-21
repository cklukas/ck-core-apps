#ifndef CK_BROWSER_X11_ENV_H
#define CK_BROWSER_X11_ENV_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool ck_browser_env_is_wayland(const char *wayland_display,
                               const char *xdg_session_type,
                               const char *ck_browser_xwayland);

bool ck_browser_prepare_x11_environment(void);

#ifdef __cplusplus
}
#endif

#endif /* CK_BROWSER_X11_ENV_H */
