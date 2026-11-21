#ifndef CK_BROWSER_WAYLAND_INPUT_H
#define CK_BROWSER_WAYLAND_INPUT_H

#include <cstdint>
#include <cstddef>

namespace ck_browser_wayland {

/* CEF-compatible event flag bits (matching cef_event_flags_t). */
constexpr uint32_t kModNone            = 0;
constexpr uint32_t kModCapsLock        = 1u << 0;
constexpr uint32_t kModShift           = 1u << 1;
constexpr uint32_t kModControl         = 1u << 2;
constexpr uint32_t kModAlt             = 1u << 3;
constexpr uint32_t kModLeftMouse       = 1u << 4;
constexpr uint32_t kModMiddleMouse     = 1u << 5;
constexpr uint32_t kModRightMouse      = 1u << 6;
constexpr uint32_t kModCommand         = 1u << 7;
constexpr uint32_t kModNumLock         = 1u << 8;

struct PixelRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
};

/* DRM fourcc constants (matching drm_fourcc.h) for zwp_linux_dmabuf_v1. */
constexpr uint32_t kDrmFormatARGB8888 = 0x34325241u; /* 'A','R','2','4' (BGRA8888 in memory) */
constexpr uint32_t kDrmFormatABGR8888 = 0x34324241u; /* 'A','B','2','4' (RGBA8888 in memory) */
constexpr uint64_t kDrmFormatModInvalid = 0x00ffffffffffffffULL;
constexpr int kMaxDmabufPlanes = 4;

struct DmabufPlane {
    int fd = -1;
    uint32_t stride = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
};

struct DmabufFrame {
    int width = 0;
    int height = 0;
    PixelRect src_rect;
    uint32_t drm_format = 0;
    uint64_t modifier = 0;
    int plane_count = 0;
    DmabufPlane planes[kMaxDmabufPlanes];
};

/*
 * Map CEF cef_color_type_t (0 = RGBA_8888, 1 = BGRA_8888) to DRM fourcc.
 * Returns 0 if unsupported.
 */
uint32_t cef_color_type_to_drm_format(int cef_color_type);

/* Split a 64-bit DRM format modifier into high/low 32-bit words for Wayland. */
void split_drm_modifier(uint64_t modifier, uint32_t *hi_out, uint32_t *lo_out);

/* Validate DMA-BUF frame metadata before issuing Wayland protocol requests. */
bool validate_dmabuf_frame(const DmabufFrame &frame);

/*
 * Resolve DMA-BUF buffer dimensions and optional wp_viewport source crop rect
 * from CEF coded_size / visible_rect with fallback to widget physical size.
 */
bool resolve_dmabuf_dimensions(int coded_w,
                               int coded_h,
                               const PixelRect &visible_rect,
                               int fallback_w,
                               int fallback_h,
                               int *out_w,
                               int *out_h,
                               PixelRect *out_src_rect);

/*
 * Convert an X11 KeySym (unsigned long) to a Chromium/Windows virtual key code
 * (VKEY_*) used by CefKeyEvent::windows_key_code.
 */
int keysym_to_windows_key_code(unsigned long keysym);

/*
 * Convert X11 event state mask (ShiftMask, ControlMask, etc.) to CEF
 * cef_event_flags_t modifier bitmask.
 */
uint32_t x11_state_to_cef_modifiers(unsigned int x11_state);

/*
 * Compute physical buffer dimension for a logical widget dimension and
 * Wayland output/fractional scale factor (clamped to >= 1).
 */
int physical_dimension(int logical_size, double scale);

/*
 * Clamp a dirty/source rectangle to fit within [0, max_w) x [0, max_h).
 * Returns false if the resulting rectangle is empty.
 */
bool clamp_rect(const PixelRect &in, int max_w, int max_h, PixelRect *out);

/*
 * Copy a rectangle from src (src_w x src_h, 4 bytes/pixel BGRA) into dst
 * (dst_w x dst_h, 4 bytes/pixel ARGB8888 little-endian) at (dst_x, dst_y).
 * Clamps safely against both source and destination bounds.
 */
void blit_bgra_rect(uint8_t *dst,
                    int dst_w,
                    int dst_h,
                    int dst_x,
                    int dst_y,
                    const uint8_t *src,
                    int src_w,
                    int src_h,
                    const PixelRect &src_rect);

}  // namespace ck_browser_wayland

#endif /* CK_BROWSER_WAYLAND_INPUT_H */
