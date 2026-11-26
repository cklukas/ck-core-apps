#include "../src/ck-view/ck-view.h"
#include "../src/ck-view/ck-view-wayland.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void make_test_image(CkViewImage *img, int w, int h)
{
    ck_view_image_init(img);
    img->width = w;
    img->height = h;
    img->rgba = (unsigned char *)calloc((size_t)w * (size_t)h * 4U, 1);
    assert(img->rgba != NULL);
    snprintf(img->format_name, sizeof(img->format_name), "RAW");

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            unsigned char *px = img->rgba + ((size_t)y * (size_t)w + (size_t)x) * 4U;
            if (x < w / 2 && y < h / 2) {
                /* Top-left: pure red */
                px[0] = 255; px[1] = 0; px[2] = 0; px[3] = 255;
            } else if (x >= w / 2 && y < h / 2) {
                /* Top-right: pure green */
                px[0] = 0; px[1] = 255; px[2] = 0; px[3] = 255;
            } else if (x < w / 2 && y >= h / 2) {
                /* Bottom-left: pure blue */
                px[0] = 0; px[1] = 0; px[2] = 255; px[3] = 255;
            } else {
                /* Bottom-right: white */
                px[0] = 255; px[1] = 255; px[2] = 255; px[3] = 255;
            }
        }
    }
}

int main(void)
{
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0]) tmp = "/var/tmp";
    char dir[512];
    snprintf(dir, sizeof(dir), "%s/ck-view-test-%d", tmp, (int)getpid());
    assert(mkdir(dir, 0755) == 0);

    CkViewImage base;
    make_test_image(&base, 24, 16);

    char p_png[600], p_jpg[600], p_webp[600], p_tiff[600], p_xpm[600], p_svg[600];
    snprintf(p_png, sizeof(p_png), "%s/a_sample.png", dir);
    snprintf(p_jpg, sizeof(p_jpg), "%s/b_sample.jpg", dir);
    snprintf(p_webp, sizeof(p_webp), "%s/c_sample.webp", dir);
    snprintf(p_tiff, sizeof(p_tiff), "%s/d_sample.tiff", dir);
    snprintf(p_xpm, sizeof(p_xpm), "%s/e_backdrop.pm", dir);
    snprintf(p_svg, sizeof(p_svg), "%s/f_vector.svg", dir);

    char err[256];
    assert(ck_view_image_save(&base, p_png, NULL, err, sizeof(err)) == 0);
    assert(ck_view_image_save(&base, p_jpg, NULL, err, sizeof(err)) == 0);
    assert(ck_view_image_save(&base, p_webp, NULL, err, sizeof(err)) == 0);
    assert(ck_view_image_save(&base, p_tiff, NULL, err, sizeof(err)) == 0);
    assert(ck_view_image_write_xpm(&base, p_xpm, 64, err, sizeof(err)) == 0);

    FILE *svg_fp = fopen(p_svg, "w");
    assert(svg_fp != NULL);
    fprintf(svg_fp,
            "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"32\" height=\"20\">"
            "<rect width=\"32\" height=\"20\" fill=\"#00aa55\"/>"
            "</svg>\n");
    fclose(svg_fp);

    /* Reload every format */
    const char *const paths[] = {p_png, p_jpg, p_webp, p_tiff, p_xpm};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        CkViewImage img;
        ck_view_image_init(&img);
        assert(ck_view_image_load(paths[i], &img, err, sizeof(err)) == 0);
        assert(img.width == 24 && img.height == 16);
        assert(img.rgba != NULL);
        /* Top-left pixel stays predominantly red */
        assert(img.rgba[0] > 200 && img.rgba[1] < 40 && img.rgba[2] < 40);
        ck_view_image_free(&img);
    }

    CkViewImage svg_img;
    ck_view_image_init(&svg_img);
    assert(ck_view_image_load(p_svg, &svg_img, err, sizeof(err)) == 0);
    assert(svg_img.width == 32 && svg_img.height == 20);
    assert(strcmp(svg_img.format_name, "SVG") == 0);
    ck_view_image_free(&svg_img);

    /* Rotate 90 CW: 24x16 -> 16x24; old top-left (red) moves to top-right */
    CkViewImage rot;
    ck_view_image_init(&rot);
    assert(ck_view_image_clone(&base, &rot) == 0);
    assert(ck_view_image_rotate_90(&rot, 1) == 0);
    assert(rot.width == 16 && rot.height == 24);
    unsigned char *tr = rot.rgba + (size_t)(rot.width - 1) * 4U;
    assert(tr[0] == 255 && tr[1] == 0 && tr[2] == 0);
    assert(ck_view_image_rotate_90(&rot, 0) == 0);
    assert(rot.width == 24 && rot.height == 16);
    assert(rot.rgba[0] == 255 && rot.rgba[1] == 0 && rot.rgba[2] == 0);

    /* Crop bottom-right quadrant (white) */
    assert(ck_view_image_crop(&rot, 12, 8, 12, 8) == 0);
    assert(rot.width == 12 && rot.height == 8);
    assert(rot.rgba[0] == 255 && rot.rgba[1] == 255 && rot.rgba[2] == 255);
    ck_view_image_free(&rot);

    /* Encode PNG clipboard bytes */
    unsigned char *png_bytes = NULL;
    size_t png_len = 0;
    assert(ck_view_image_encode_png_bytes(&base, &png_bytes, &png_len) == 0);
    assert(png_bytes != NULL && png_len > 32);
    assert(png_bytes[0] == 0x89 && png_bytes[1] == 'P' && png_bytes[2] == 'N' && png_bytes[3] == 'G');
    free(png_bytes);

    /* Folder scan */
    char **folder_list = NULL;
    int folder_count = 0;
    int folder_idx = -1;
    assert(ck_view_scan_folder_images(p_webp, &folder_list, &folder_count, &folder_idx) == 0);
    assert(folder_count == 6);
    assert(folder_idx == 2); /* a_sample.png, b_sample.jpg, c_sample.webp */
    ck_view_free_folder_images(folder_list, folder_count);

    ck_view_image_free(&base);
    unlink(p_png);
    unlink(p_jpg);
    unlink(p_webp);
    unlink(p_tiff);
    unlink(p_xpm);
    unlink(p_svg);
    rmdir(dir);

    /* Wayland presenter & DMA-BUF allocator boundary checks */
    assert(strcmp(ck_view_presenter_kind_name(CK_VIEW_PRESENTER_X11), "x11") == 0);
    assert(strcmp(ck_view_presenter_kind_name(CK_VIEW_PRESENTER_WAYLAND_SHM), "wayland-shm") == 0);
    assert(strcmp(ck_view_presenter_kind_name(CK_VIEW_PRESENTER_WAYLAND_DMABUF), "wayland-dmabuf") == 0);
    assert(ck_view_wayland_is_active(NULL) == False);

    CkViewWaylandSurface *ws = ck_view_wayland_surface_create();
    assert(ws != NULL);
    assert(ck_view_wayland_presenter_kind(ws) == CK_VIEW_PRESENTER_X11);
    assert(ck_view_wayland_dmabuf_frames(ws) == 0);
    assert(ck_view_wayland_shm_frames(ws) == 0);
    assert(ck_view_wayland_present(ws, NULL, 64, 64, NULL, NULL) == False);
    ck_view_wayland_surface_destroy(ws);
    ck_view_wayland_surface_destroy(NULL);

    uint32_t probe_stride = 0;
    assert(ck_view_wayland_probe_dmabuf_allocator(0, 64, &probe_stride) == -1);
    assert(ck_view_wayland_probe_dmabuf_allocator(64, -4, &probe_stride) == -1);
    int probe_rc = ck_view_wayland_probe_dmabuf_allocator(64, 64, &probe_stride);
    assert(probe_rc == 0 || probe_rc == 1);
    if (probe_rc == 1) {
        assert(probe_stride >= 64u * 4u);
    }

    printf("ck_view_test: all checks passed (dmabuf_alloc=%d, stride=%u)!\n",
           probe_rc, probe_stride);
    return 0;
}
