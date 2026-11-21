#include <cassert>
#include <cstdio>
#include <vector>

#include "../src/ck-browser/wayland_input.h"

using namespace ck_browser_wayland;

static void test_keysym_mapping()
{
    assert(keysym_to_windows_key_code('a') == 'A');
    assert(keysym_to_windows_key_code('z') == 'Z');
    assert(keysym_to_windows_key_code('G') == 'G');
    assert(keysym_to_windows_key_code('5') == '5');
    assert(keysym_to_windows_key_code(0xff08) == 0x08);  /* BackSpace */
    assert(keysym_to_windows_key_code(0xff09) == 0x09);  /* Tab */
    assert(keysym_to_windows_key_code(0xff0d) == 0x0D);  /* Return */
    assert(keysym_to_windows_key_code(0xff1b) == 0x1B);  /* Escape */
    assert(keysym_to_windows_key_code(0xff51) == 0x25);  /* Left */
    assert(keysym_to_windows_key_code(0xff52) == 0x26);  /* Up */
    assert(keysym_to_windows_key_code(0xff53) == 0x27);  /* Right */
    assert(keysym_to_windows_key_code(0xff54) == 0x28);  /* Down */
    assert(keysym_to_windows_key_code(0xffff) == 0x2E);  /* Delete */
    assert(keysym_to_windows_key_code(0xffbe) == 0x70);  /* F1 */
    assert(keysym_to_windows_key_code(0xffc9) == 0x7B);  /* F12 */
}

static void test_modifiers()
{
    assert(x11_state_to_cef_modifiers(0) == kModNone);
    uint32_t mods = x11_state_to_cef_modifiers((1u << 0) | (1u << 2) | (1u << 8));
    assert((mods & kModShift) != 0);
    assert((mods & kModControl) != 0);
    assert((mods & kModLeftMouse) != 0);
    assert((mods & kModAlt) == 0);
}

static void test_physical_dim_and_clamp()
{
    assert(physical_dimension(800, 1.0) == 800);
    assert(physical_dimension(800, 1.5) == 1200);
    assert(physical_dimension(801, 1.25) == 1002);
    assert(physical_dimension(0, 2.0) == 1);
    assert(physical_dimension(500, 0.0) == 500);

    PixelRect out;
    assert(clamp_rect({-10, 5, 50, 30}, 100, 100, &out));
    assert(out.x == 0 && out.y == 5 && out.width == 40 && out.height == 30);

    assert(!clamp_rect({120, 0, 10, 10}, 100, 100, &out));
    assert(!clamp_rect({0, 0, 0, 10}, 100, 100, &out));
}

static void test_blit_bgra_rect()
{
    std::vector<uint8_t> dst(4 * 4 * 4, 0);
    std::vector<uint8_t> src(2 * 2 * 4, 0);
    /* Fill src with distinct BGRA pixels */
    for (size_t i = 0; i < src.size(); i += 4) {
        src[i + 0] = 0x11;
        src[i + 1] = 0x22;
        src[i + 2] = 0x33;
        src[i + 3] = 0xFF;
    }
    blit_bgra_rect(dst.data(), 4, 4, 2, 1, src.data(), 2, 2, {0, 0, 2, 2});
    /* Pixel (2, 1) should be copied; (0, 0) should remain 0 */
    size_t idx = (1 * 4 + 2) * 4;
    assert(dst[idx + 0] == 0x11 && dst[idx + 1] == 0x22 &&
           dst[idx + 2] == 0x33 && dst[idx + 3] == 0xFF);
    assert(dst[0] == 0);

    /* Out-of-bounds blit clips safely without crashing */
    blit_bgra_rect(dst.data(), 4, 4, 3, 3, src.data(), 2, 2, {0, 0, 2, 2});
    size_t idx2 = (3 * 4 + 3) * 4;
    assert(dst[idx2 + 0] == 0x11 && dst[idx2 + 3] == 0xFF);
}

static void test_dmabuf_helpers()
{
    assert(cef_color_type_to_drm_format(0) == kDrmFormatABGR8888);
    assert(cef_color_type_to_drm_format(1) == kDrmFormatARGB8888);
    assert(cef_color_type_to_drm_format(99) == 0);

    uint32_t hi = 0, lo = 0;
    split_drm_modifier(0x0100000000000002ULL, &hi, &lo);
    assert(hi == 0x01000000u && lo == 0x00000002u);

    DmabufFrame f;
    f.width = 1920;
    f.height = 1080;
    f.drm_format = kDrmFormatARGB8888;
    f.modifier = 0;
    f.plane_count = 1;
    f.planes[0] = {5, 1920u * 4u, 0, 1920u * 1080u * 4u};
    assert(validate_dmabuf_frame(f));

    /* Reject bad fd, stride, plane_count, offset, format */
    DmabufFrame bad = f;
    bad.planes[0].fd = -1;
    assert(!validate_dmabuf_frame(bad));

    bad = f;
    bad.planes[0].stride = 0;
    assert(!validate_dmabuf_frame(bad));

    bad = f;
    bad.plane_count = 0;
    assert(!validate_dmabuf_frame(bad));

    bad = f;
    bad.plane_count = 5;
    assert(!validate_dmabuf_frame(bad));

    bad = f;
    bad.planes[0].offset = 0x100000000ULL;
    assert(!validate_dmabuf_frame(bad));

    bad = f;
    bad.drm_format = 0;
    assert(!validate_dmabuf_frame(bad));

    /* Multi-plane valid frame */
    f.plane_count = 2;
    f.planes[1] = {6, 1920u, 1024u, 1920u * 540u};
    assert(validate_dmabuf_frame(f));

    /* Dimension resolution with coded_size + visible_rect crop */
    int rw = 0, rh = 0;
    PixelRect src;
    assert(resolve_dmabuf_dimensions(1280, 720, {0, 0, 1244, 680}, 800, 600, &rw, &rh, &src));
    assert(rw == 1280 && rh == 720);
    assert(src.x == 0 && src.y == 0 && src.width == 1244 && src.height == 680);

    /* Fallback when coded_size and visible_rect are zero */
    assert(resolve_dmabuf_dimensions(0, 0, {0, 0, 0, 0}, 1024, 768, &rw, &rh, &src));
    assert(rw == 1024 && rh == 768 && src.width == 1024 && src.height == 768);
}

int main()
{
    test_keysym_mapping();
    test_modifiers();
    test_physical_dim_and_clamp();
    test_blit_bgra_rect();
    test_dmabuf_helpers();
    std::printf("ck_browser_wayland_input_test: all checks passed\n");
    return 0;
}
