#include "wayland_input.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ck_browser_wayland {

/* Standard X11 keysym constants (kept header-independent for unit tests). */
namespace {
constexpr unsigned long kXK_BackSpace = 0xff08;
constexpr unsigned long kXK_Tab       = 0xff09;
constexpr unsigned long kXK_ISO_Left_Tab = 0xfe20;
constexpr unsigned long kXK_Return    = 0xff0d;
constexpr unsigned long kXK_Pause     = 0xff13;
constexpr unsigned long kXK_Escape    = 0xff1b;
constexpr unsigned long kXK_Home      = 0xff50;
constexpr unsigned long kXK_Left      = 0xff51;
constexpr unsigned long kXK_Up        = 0xff52;
constexpr unsigned long kXK_Right     = 0xff53;
constexpr unsigned long kXK_Down      = 0xff54;
constexpr unsigned long kXK_Page_Up   = 0xff55;
constexpr unsigned long kXK_Page_Down = 0xff56;
constexpr unsigned long kXK_End       = 0xff57;
constexpr unsigned long kXK_Insert    = 0xff63;
constexpr unsigned long kXK_Delete    = 0xffff;
constexpr unsigned long kXK_KP_Enter  = 0xff8d;
constexpr unsigned long kXK_KP_0      = 0xffb0;
constexpr unsigned long kXK_KP_9      = 0xffb9;
constexpr unsigned long kXK_F1        = 0xffbe;
constexpr unsigned long kXK_F12       = 0xffc9;
constexpr unsigned long kXK_Shift_L   = 0xffe1;
constexpr unsigned long kXK_Shift_R   = 0xffe2;
constexpr unsigned long kXK_Control_L = 0xffe3;
constexpr unsigned long kXK_Control_R = 0xffe4;
constexpr unsigned long kXK_Caps_Lock = 0xffe5;
constexpr unsigned long kXK_Alt_L     = 0xffe9;
constexpr unsigned long kXK_Alt_R     = 0xffea;
constexpr unsigned long kXK_Super_L   = 0xffeb;
constexpr unsigned long kXK_Super_R   = 0xffec;

/* Standard X11 modifier masks. */
constexpr unsigned int kXShiftMask   = 1u << 0;
constexpr unsigned int kXLockMask    = 1u << 1;
constexpr unsigned int kXControlMask = 1u << 2;
constexpr unsigned int kXMod1Mask    = 1u << 3;
constexpr unsigned int kXMod2Mask    = 1u << 4;
constexpr unsigned int kXMod4Mask    = 1u << 6;
constexpr unsigned int kXButton1Mask = 1u << 8;
constexpr unsigned int kXButton2Mask = 1u << 9;
constexpr unsigned int kXButton3Mask = 1u << 10;
}  // namespace

int keysym_to_windows_key_code(unsigned long keysym)
{
    if (keysym >= 'a' && keysym <= 'z') {
        return static_cast<int>('A' + (keysym - 'a'));
    }
    if (keysym >= 'A' && keysym <= 'Z') {
        return static_cast<int>(keysym);
    }
    if (keysym >= '0' && keysym <= '9') {
        return static_cast<int>(keysym);
    }
    if (keysym >= kXK_F1 && keysym <= kXK_F12) {
        return 0x70 + static_cast<int>(keysym - kXK_F1);
    }
    if (keysym >= kXK_KP_0 && keysym <= kXK_KP_9) {
        return 0x60 + static_cast<int>(keysym - kXK_KP_0);
    }
    switch (keysym) {
        case kXK_BackSpace: return 0x08;  /* VK_BACK */
        case kXK_Tab:
        case kXK_ISO_Left_Tab: return 0x09;  /* VK_TAB */
        case kXK_Return:
        case kXK_KP_Enter:  return 0x0D;  /* VK_RETURN */
        case kXK_Shift_L:
        case kXK_Shift_R:   return 0x10;  /* VK_SHIFT */
        case kXK_Control_L:
        case kXK_Control_R: return 0x11;  /* VK_CONTROL */
        case kXK_Alt_L:
        case kXK_Alt_R:     return 0x12;  /* VK_MENU */
        case kXK_Pause:     return 0x13;  /* VK_PAUSE */
        case kXK_Caps_Lock: return 0x14;  /* VK_CAPITAL */
        case kXK_Escape:    return 0x1B;  /* VK_ESCAPE */
        case ' ':           return 0x20;  /* VK_SPACE */
        case kXK_Page_Up:   return 0x21;  /* VK_PRIOR */
        case kXK_Page_Down: return 0x22;  /* VK_NEXT */
        case kXK_End:       return 0x23;  /* VK_END */
        case kXK_Home:      return 0x24;  /* VK_HOME */
        case kXK_Left:      return 0x25;  /* VK_LEFT */
        case kXK_Up:        return 0x26;  /* VK_UP */
        case kXK_Right:     return 0x27;  /* VK_RIGHT */
        case kXK_Down:      return 0x28;  /* VK_DOWN */
        case kXK_Insert:    return 0x2D;  /* VK_INSERT */
        case kXK_Delete:    return 0x2E;  /* VK_DELETE */
        case kXK_Super_L:   return 0x5B;  /* VK_LWIN */
        case kXK_Super_R:   return 0x5C;  /* VK_RWIN */
        case ';': case ':': return 0xBA;  /* VK_OEM_1 */
        case '=': case '+': return 0xBB;  /* VK_OEM_PLUS */
        case ',': case '<': return 0xBC;  /* VK_OEM_COMMA */
        case '-': case '_': return 0xBD;  /* VK_OEM_MINUS */
        case '.': case '>': return 0xBE;  /* VK_OEM_PERIOD */
        case '/': case '?': return 0xBF;  /* VK_OEM_2 */
        case '`': case '~': return 0xC0;  /* VK_OEM_3 */
        case '[': case '{': return 0xDB;  /* VK_OEM_4 */
        case '\\': case '|': return 0xDC; /* VK_OEM_5 */
        case ']': case '}': return 0xDD;  /* VK_OEM_6 */
        case '\'': case '"': return 0xDE; /* VK_OEM_7 */
        default: return 0;
    }
}

uint32_t x11_state_to_cef_modifiers(unsigned int x11_state)
{
    uint32_t mods = kModNone;
    if (x11_state & kXShiftMask)   mods |= kModShift;
    if (x11_state & kXLockMask)    mods |= kModCapsLock;
    if (x11_state & kXControlMask) mods |= kModControl;
    if (x11_state & kXMod1Mask)    mods |= kModAlt;
    if (x11_state & kXMod2Mask)    mods |= kModNumLock;
    if (x11_state & kXMod4Mask)    mods |= kModCommand;
    if (x11_state & kXButton1Mask) mods |= kModLeftMouse;
    if (x11_state & kXButton2Mask) mods |= kModMiddleMouse;
    if (x11_state & kXButton3Mask) mods |= kModRightMouse;
    return mods;
}

int physical_dimension(int logical_size, double scale)
{
    if (logical_size <= 0) return 1;
    if (scale <= 0.0 || !std::isfinite(scale)) scale = 1.0;
    int px = static_cast<int>(std::ceil(static_cast<double>(logical_size) * scale));
    return px < 1 ? 1 : px;
}

bool clamp_rect(const PixelRect &in, int max_w, int max_h, PixelRect *out)
{
    if (!out || max_w <= 0 || max_h <= 0 || in.width <= 0 || in.height <= 0) {
        return false;
    }
    int x0 = std::max(0, in.x);
    int y0 = std::max(0, in.y);
    int x1 = std::min(max_w, in.x + in.width);
    int y1 = std::min(max_h, in.y + in.height);
    if (x1 <= x0 || y1 <= y0) {
        return false;
    }
    out->x = x0;
    out->y = y0;
    out->width = x1 - x0;
    out->height = y1 - y0;
    return true;
}

void blit_bgra_rect(uint8_t *dst,
                    int dst_w,
                    int dst_h,
                    int dst_x,
                    int dst_y,
                    const uint8_t *src,
                    int src_w,
                    int src_h,
                    const PixelRect &src_rect)
{
    if (!dst || !src || dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0) {
        return;
    }
    PixelRect sr;
    if (!clamp_rect(src_rect, src_w, src_h, &sr)) {
        return;
    }
    int dx0 = dst_x + (sr.x - src_rect.x);
    int dy0 = dst_y + (sr.y - src_rect.y);
    int sx0 = sr.x;
    int sy0 = sr.y;
    int copy_w = sr.width;
    int copy_h = sr.height;

    if (dx0 < 0) {
        sx0 -= dx0;
        copy_w += dx0;
        dx0 = 0;
    }
    if (dy0 < 0) {
        sy0 -= dy0;
        copy_h += dy0;
        dy0 = 0;
    }
    if (dx0 + copy_w > dst_w) {
        copy_w = dst_w - dx0;
    }
    if (dy0 + copy_h > dst_h) {
        copy_h = dst_h - dy0;
    }
    if (copy_w <= 0 || copy_h <= 0) {
        return;
    }

    const size_t row_bytes = static_cast<size_t>(copy_w) * 4u;
    const size_t dst_stride = static_cast<size_t>(dst_w) * 4u;
    const size_t src_stride = static_cast<size_t>(src_w) * 4u;
    for (int row = 0; row < copy_h; ++row) {
        uint8_t *d = dst + static_cast<size_t>(dy0 + row) * dst_stride +
                     static_cast<size_t>(dx0) * 4u;
        const uint8_t *s = src + static_cast<size_t>(sy0 + row) * src_stride +
                           static_cast<size_t>(sx0) * 4u;
        std::memcpy(d, s, row_bytes);
    }
}

uint32_t cef_color_type_to_drm_format(int cef_color_type)
{
    /* Matches cef_color_type_t: 0 = CEF_COLOR_TYPE_RGBA_8888, 1 = CEF_COLOR_TYPE_BGRA_8888 */
    if (cef_color_type == 0) return kDrmFormatABGR8888;
    if (cef_color_type == 1) return kDrmFormatARGB8888;
    return 0;
}

void split_drm_modifier(uint64_t modifier, uint32_t *hi_out, uint32_t *lo_out)
{
    if (hi_out) *hi_out = static_cast<uint32_t>(modifier >> 32);
    if (lo_out) *lo_out = static_cast<uint32_t>(modifier & 0xffffffffu);
}

bool validate_dmabuf_frame(const DmabufFrame &frame)
{
    if (frame.width <= 0 || frame.height <= 0) return false;
    if (frame.drm_format == 0) return false;
    if (frame.plane_count <= 0 || frame.plane_count > kMaxDmabufPlanes) return false;
    for (int i = 0; i < frame.plane_count; ++i) {
        if (frame.planes[i].fd < 0) return false;
        if (frame.planes[i].stride == 0) return false;
        if (frame.planes[i].offset > 0xffffffffULL) return false;
    }
    return true;
}

bool resolve_dmabuf_dimensions(int coded_w,
                               int coded_h,
                               const PixelRect &visible_rect,
                               int fallback_w,
                               int fallback_h,
                               int *out_w,
                               int *out_h,
                               PixelRect *out_src_rect)
{
    int w = coded_w;
    int h = coded_h;
    if (w <= 0 || h <= 0) {
        w = visible_rect.width;
        h = visible_rect.height;
    }
    if (w <= 0 || h <= 0) {
        w = fallback_w;
        h = fallback_h;
    }
    if (w <= 0 || h <= 0) return false;

    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    if (out_src_rect) {
        PixelRect clamped;
        if (visible_rect.width > 0 && visible_rect.height > 0 &&
            clamp_rect(visible_rect, w, h, &clamped)) {
            *out_src_rect = clamped;
        } else {
            *out_src_rect = {0, 0, w, h};
        }
    }
    return true;
}

}  // namespace ck_browser_wayland
