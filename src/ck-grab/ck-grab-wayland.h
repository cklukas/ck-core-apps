#ifndef CK_GRAB_WAYLAND_H
#define CK_GRAB_WAYLAND_H

#include <X11/Xlib.h>
#include <stddef.h>

/*
 * Captures a screenshot via Wayland zwlr_screencopy_manager_v1 when
 * WAYLAND_DISPLAY is active.
 *
 * target_window: 0 = Full Screen, 1 = Active Window (_DT_ACTIVE_WINDOW_BOX / XWayland focus)
 * include_frame: 1 = include server-side CDE bevel frame when target_window == 1
 * include_cursor: 1 = ask compositor to composite pointer cursor into frame
 *
 * Returns 1 on success (*out_image owned by caller, free via XDestroyImage),
 * or 0 when Wayland screencopy is unavailable so caller can fall back to X11.
 */
int ck_grab_capture_wayland(Display *dpy,
                            int target_window,
                            int include_frame,
                            int include_cursor,
                            XImage **out_image,
                            int *out_w,
                            int *out_h);

/*
 * Presents an interactive fullscreen zwlr_layer_shell_v1 LAYER_OVERLAY
 * crosshair rectangle selector over the frozen screenshot.
 *
 * Returns 1 on completed selection (*out_x..*out_h in logical surface coords,
 * *out_surf_w and *out_surf_h set to the overlay logical dimensions),
 * 0 when zwlr_layer_shell_v1 is unavailable, or -1 when cancelled by user.
 */
int ck_grab_select_region_wayland(Display *dpy,
                                  const XImage *frozen_img,
                                  int *out_x,
                                  int *out_y,
                                  int *out_w,
                                  int *out_h,
                                  int *out_surf_w,
                                  int *out_surf_h);

/*
 * Publishes image/png bytes onto the Wayland clipboard (zwlr_data_control_v1
 * or wl_data_device_v1) via a self-terminating background owner process.
 * Returns 1 on success, 0 when Wayland clipboard is unavailable.
 */
int ck_grab_copy_png_wayland(const unsigned char *png_data, size_t png_len);

/*
 * Reads image/png bytes from the Wayland clipboard (zwlr_data_control_v1).
 * Returns 1 on success (*out_data owned by caller, free()), 0 otherwise.
 */
int ck_grab_paste_png_wayland(unsigned char **out_data, size_t *out_len);

#endif /* CK_GRAB_WAYLAND_H */
