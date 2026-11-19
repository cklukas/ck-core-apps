#include "ck-view.h"

#include <cairo/cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>
#include <webp/decode.h>
#include <webp/encode.h>

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

void ck_view_image_init(CkViewImage *img)
{
    if (!img) return;
    memset(img, 0, sizeof(*img));
}

void ck_view_image_free(CkViewImage *img)
{
    if (!img) return;
    free(img->rgba);
    img->rgba = NULL;
    img->width = 0;
    img->height = 0;
    img->format_name[0] = '\0';
}

int ck_view_image_clone(const CkViewImage *src, CkViewImage *dst)
{
    if (!src || !dst || !src->rgba || src->width <= 0 || src->height <= 0) return -1;
    size_t bytes = (size_t)src->width * (size_t)src->height * 4U;
    unsigned char *copy = (unsigned char *)malloc(bytes);
    if (!copy) return -1;
    memcpy(copy, src->rgba, bytes);
    ck_view_image_free(dst);
    dst->width = src->width;
    dst->height = src->height;
    dst->rgba = copy;
    snprintf(dst->format_name, sizeof(dst->format_name), "%s", src->format_name);
    return 0;
}

static const char *path_extension(const char *path)
{
    if (!path) return "";
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    const char *dot = strrchr(base, '.');
    return dot ? dot + 1 : "";
}

int ck_view_is_supported_path(const char *path)
{
    const char *ext = path_extension(path);
    if (!ext || !ext[0]) return 0;
    static const char *const exts[] = {
        "png", "jpg", "jpeg", "webp", "svg", "svgz",
        "xpm", "pm", "tif", "tiff", "bmp", "gif", "ico", NULL
    };
    for (int i = 0; exts[i] != NULL; ++i) {
        if (strcasecmp(ext, exts[i]) == 0) return 1;
    }
    return 0;
}

static int load_webp_direct(const char *path, CkViewImage *out_img,
                            char *err_buf, size_t err_len)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -1;
    }
    long sz = ftell(fp);
    if (sz <= 0 || sz > 256L * 1024L * 1024L) {
        fclose(fp);
        return -1;
    }
    rewind(fp);
    unsigned char *file_bytes = (unsigned char *)malloc((size_t)sz);
    if (!file_bytes) {
        fclose(fp);
        return -1;
    }
    if (fread(file_bytes, 1, (size_t)sz, fp) != (size_t)sz) {
        free(file_bytes);
        fclose(fp);
        return -1;
    }
    fclose(fp);

    int w = 0, h = 0;
    uint8_t *decoded = WebPDecodeRGBA(file_bytes, (size_t)sz, &w, &h);
    free(file_bytes);
    if (!decoded || w <= 0 || h <= 0) {
        if (decoded) WebPFree(decoded);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Invalid WebP image: %s", path);
        return -1;
    }

    size_t rgba_len = (size_t)w * (size_t)h * 4U;
    unsigned char *rgba = (unsigned char *)malloc(rgba_len);
    if (!rgba) {
        WebPFree(decoded);
        return -1;
    }
    memcpy(rgba, decoded, rgba_len);
    WebPFree(decoded);

    ck_view_image_free(out_img);
    out_img->width = w;
    out_img->height = h;
    out_img->rgba = rgba;
    snprintf(out_img->format_name, sizeof(out_img->format_name), "WEBP");
    return 0;
}

static int load_svg_direct(const char *path, CkViewImage *out_img,
                           char *err_buf, size_t err_len)
{
    GError *gerr = NULL;
    RsvgHandle *handle = rsvg_handle_new_from_file(path, &gerr);
    if (!handle) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "SVG load failed: %s",
                     (gerr && gerr->message) ? gerr->message : "unknown error");
        }
        if (gerr) g_error_free(gerr);
        return -1;
    }

    gdouble gw = 0.0, gh = 0.0;
    if (!rsvg_handle_get_intrinsic_size_in_pixels(handle, &gw, &gh) || gw <= 0.0 || gh <= 0.0) {
        RsvgRectangle ink = {0}, logical = {0};
        if (rsvg_handle_get_geometry_for_element(handle, NULL, &ink, &logical, NULL) &&
            logical.width > 0.0 && logical.height > 0.0) {
            gw = logical.width;
            gh = logical.height;
        } else {
            gw = 512.0;
            gh = 512.0;
        }
    }

    int w = (int)ceil(gw);
    int h = (int)ceil(gh);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > 4096) {
        h = (int)((double)h * 4096.0 / (double)w);
        w = 4096;
    }
    if (h > 4096) {
        w = (int)((double)w * 4096.0 / (double)h);
        h = 4096;
    }

    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t *cr = cairo_create(surf);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);

    RsvgRectangle viewport = {0.0, 0.0, (double)w, (double)h};
    gboolean ok = rsvg_handle_render_document(handle, cr, &viewport, &gerr);
    cairo_destroy(cr);
    g_object_unref(handle);

    if (!ok) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "SVG render failed: %s",
                     (gerr && gerr->message) ? gerr->message : "unknown");
        }
        if (gerr) g_error_free(gerr);
        cairo_surface_destroy(surf);
        return -1;
    }

    cairo_surface_flush(surf);
    const unsigned char *src_data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    unsigned char *rgba = (unsigned char *)malloc((size_t)w * (size_t)h * 4U);
    if (!rgba) {
        cairo_surface_destroy(surf);
        return -1;
    }

    for (int y = 0; y < h; ++y) {
        const uint32_t *row = (const uint32_t *)(src_data + y * stride);
        unsigned char *dst = rgba + (size_t)y * (size_t)w * 4U;
        for (int x = 0; x < w; ++x) {
            uint32_t px = row[x];
            unsigned char a = (unsigned char)((px >> 24) & 0xffU);
            unsigned char r = (unsigned char)((px >> 16) & 0xffU);
            unsigned char g = (unsigned char)((px >> 8) & 0xffU);
            unsigned char b = (unsigned char)(px & 0xffU);
            if (a > 0 && a < 255) {
                int ur = (r * 255 + a / 2) / a;
                int ug = (g * 255 + a / 2) / a;
                int ub = (b * 255 + a / 2) / a;
                r = (unsigned char)(ur > 255 ? 255 : ur);
                g = (unsigned char)(ug > 255 ? 255 : ug);
                b = (unsigned char)(ub > 255 ? 255 : ub);
            }
            dst[x * 4 + 0] = r;
            dst[x * 4 + 1] = g;
            dst[x * 4 + 2] = b;
            dst[x * 4 + 3] = a;
        }
    }
    cairo_surface_destroy(surf);

    ck_view_image_free(out_img);
    out_img->width = w;
    out_img->height = h;
    out_img->rgba = rgba;
    snprintf(out_img->format_name, sizeof(out_img->format_name), "SVG");
    return 0;
}

int ck_view_image_load(const char *path, CkViewImage *out_img,
                       char *err_buf, size_t err_len)
{
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (!path || !path[0] || !out_img) return -1;

    const char *ext = path_extension(path);
    if (strcasecmp(ext, "svg") == 0 || strcasecmp(ext, "svgz") == 0) {
        if (load_svg_direct(path, out_img, err_buf, err_len) == 0) {
            return 0;
        }
    }
    if (strcasecmp(ext, "webp") == 0) {
        if (load_webp_direct(path, out_img, err_buf, err_len) == 0) {
            return 0;
        }
    }

    GError *gerr = NULL;
    GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, &gerr);
    if (!pb) {
        /* Fallback to direct WebP even if extension wasn't .webp */
        if (load_webp_direct(path, out_img, NULL, 0) == 0) {
            if (gerr) g_error_free(gerr);
            return 0;
        }
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "%s",
                     (gerr && gerr->message) ? gerr->message : "Unable to decode image");
        }
        if (gerr) g_error_free(gerr);
        return -1;
    }

    GdkPixbuf *oriented = gdk_pixbuf_apply_embedded_orientation(pb);
    if (oriented) {
        g_object_unref(pb);
        pb = oriented;
    }

    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    int nchan = gdk_pixbuf_get_n_channels(pb);
    int has_alpha = gdk_pixbuf_get_has_alpha(pb) ? 1 : 0;
    int rowstride = gdk_pixbuf_get_rowstride(pb);
    const guchar *pixels = gdk_pixbuf_read_pixels(pb);

    if (w <= 0 || h <= 0 || !pixels || (nchan != 3 && nchan != 4)) {
        g_object_unref(pb);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Unsupported pixel layout");
        return -1;
    }

    unsigned char *rgba = (unsigned char *)malloc((size_t)w * (size_t)h * 4U);
    if (!rgba) {
        g_object_unref(pb);
        return -1;
    }

    for (int y = 0; y < h; ++y) {
        const guchar *src = pixels + y * rowstride;
        unsigned char *dst = rgba + (size_t)y * (size_t)w * 4U;
        for (int x = 0; x < w; ++x) {
            dst[x * 4 + 0] = src[x * nchan + 0];
            dst[x * 4 + 1] = src[x * nchan + 1];
            dst[x * 4 + 2] = src[x * nchan + 2];
            dst[x * 4 + 3] = (has_alpha && nchan == 4) ? src[x * 4 + 3] : 255;
        }
    }
    g_object_unref(pb);

    GdkPixbufFormat *fmt = gdk_pixbuf_get_file_info(path, NULL, NULL);
    const char *fmt_name = NULL;
    gchar *owned_name = NULL;
    if (fmt) {
        owned_name = gdk_pixbuf_format_get_name(fmt);
        fmt_name = owned_name;
    }
    if (!fmt_name || !fmt_name[0]) {
        fmt_name = ext[0] ? ext : "IMAGE";
    }

    ck_view_image_free(out_img);
    out_img->width = w;
    out_img->height = h;
    out_img->rgba = rgba;
    size_t i = 0;
    for (; fmt_name[i] && i + 1 < sizeof(out_img->format_name); ++i) {
        out_img->format_name[i] = (char)toupper((unsigned char)fmt_name[i]);
    }
    out_img->format_name[i] = '\0';
    if (owned_name) g_free(owned_name);
    return 0;
}

static GdkPixbuf *pixbuf_from_image(const CkViewImage *img, int drop_alpha)
{
    if (!img || !img->rgba || img->width <= 0 || img->height <= 0) return NULL;
    GdkPixbuf *pb = gdk_pixbuf_new(GDK_COLORSPACE_RGB, drop_alpha ? FALSE : TRUE,
                                   8, img->width, img->height);
    if (!pb) return NULL;
    int stride = gdk_pixbuf_get_rowstride(pb);
    guchar *pixels = gdk_pixbuf_get_pixels(pb);
    for (int y = 0; y < img->height; ++y) {
        const unsigned char *src = img->rgba + (size_t)y * (size_t)img->width * 4U;
        guchar *dst = pixels + y * stride;
        for (int x = 0; x < img->width; ++x) {
            if (drop_alpha) {
                unsigned char a = src[x * 4 + 3];
                /* Composite over white when saving to RGB-only formats like JPEG */
                dst[x * 3 + 0] = (guchar)((src[x * 4 + 0] * a + 255 * (255 - a)) / 255);
                dst[x * 3 + 1] = (guchar)((src[x * 4 + 1] * a + 255 * (255 - a)) / 255);
                dst[x * 3 + 2] = (guchar)((src[x * 4 + 2] * a + 255 * (255 - a)) / 255);
            } else {
                dst[x * 4 + 0] = src[x * 4 + 0];
                dst[x * 4 + 1] = src[x * 4 + 1];
                dst[x * 4 + 2] = src[x * 4 + 2];
                dst[x * 4 + 3] = src[x * 4 + 3];
            }
        }
    }
    return pb;
}

int ck_view_image_save(const CkViewImage *img, const char *path,
                       const char *format_hint,
                       char *err_buf, size_t err_len)
{
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (!img || !img->rgba || img->width <= 0 || img->height <= 0 || !path || !path[0]) {
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Invalid image or destination path");
        return -1;
    }

    const char *ext = (format_hint && format_hint[0]) ? format_hint : path_extension(path);
    if (!ext || !ext[0]) ext = "png";

    if (strcasecmp(ext, "xpm") == 0 || strcasecmp(ext, "pm") == 0) {
        return ck_view_image_write_xpm(img, path, 0, err_buf, err_len);
    }

    if (strcasecmp(ext, "webp") == 0) {
        uint8_t *encoded = NULL;
        size_t sz = WebPEncodeRGBA(img->rgba, img->width, img->height,
                                   img->width * 4, 92.0f, &encoded);
        if (sz == 0 || !encoded) {
            if (err_buf && err_len > 0) snprintf(err_buf, err_len, "WebP encode failed");
            return -1;
        }
        FILE *fp = fopen(path, "wb");
        if (!fp) {
            WebPFree(encoded);
            if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Cannot write %s: %s", path, strerror(errno));
            return -1;
        }
        size_t wr = fwrite(encoded, 1, sz, fp);
        fclose(fp);
        WebPFree(encoded);
        return wr == sz ? 0 : -1;
    }

    const char *gdk_fmt = "png";
    int drop_alpha = 0;
    if (strcasecmp(ext, "jpg") == 0 || strcasecmp(ext, "jpeg") == 0) {
        gdk_fmt = "jpeg";
        drop_alpha = 1;
    } else if (strcasecmp(ext, "tif") == 0 || strcasecmp(ext, "tiff") == 0) {
        gdk_fmt = "tiff";
    } else if (strcasecmp(ext, "bmp") == 0) {
        gdk_fmt = "bmp";
        drop_alpha = 1;
    }

    GdkPixbuf *pb = pixbuf_from_image(img, drop_alpha);
    if (!pb) return -1;

    GError *gerr = NULL;
    gboolean ok = FALSE;
    if (strcmp(gdk_fmt, "jpeg") == 0) {
        ok = gdk_pixbuf_save(pb, path, "jpeg", &gerr, "quality", "92", NULL);
    } else {
        ok = gdk_pixbuf_save(pb, path, gdk_fmt, &gerr, NULL);
    }
    g_object_unref(pb);

    if (!ok) {
        if (err_buf && err_len > 0) {
            snprintf(err_buf, err_len, "Save failed: %s",
                     (gerr && gerr->message) ? gerr->message : "unknown error");
        }
        if (gerr) g_error_free(gerr);
        return -1;
    }
    return 0;
}

int ck_view_image_encode_png_bytes(const CkViewImage *img,
                                   unsigned char **out_bytes,
                                   size_t *out_len)
{
    if (!img || !out_bytes || !out_len) return -1;
    GdkPixbuf *pb = pixbuf_from_image(img, 0);
    if (!pb) return -1;
    gchar *buf = NULL;
    gsize sz = 0;
    GError *gerr = NULL;
    gboolean ok = gdk_pixbuf_save_to_buffer(pb, &buf, &sz, "png", &gerr, NULL);
    g_object_unref(pb);
    if (!ok || !buf || sz == 0) {
        if (gerr) g_error_free(gerr);
        if (buf) g_free(buf);
        return -1;
    }
    unsigned char *copy = (unsigned char *)malloc(sz);
    if (!copy) {
        g_free(buf);
        return -1;
    }
    memcpy(copy, buf, sz);
    g_free(buf);
    *out_bytes = copy;
    *out_len = (size_t)sz;
    return 0;
}

int ck_view_image_rotate_90(CkViewImage *img, int clockwise)
{
    if (!img || !img->rgba || img->width <= 0 || img->height <= 0) return -1;
    int old_w = img->width;
    int old_h = img->height;
    int new_w = old_h;
    int new_h = old_w;

    unsigned char *rot = (unsigned char *)malloc((size_t)new_w * (size_t)new_h * 4U);
    if (!rot) return -1;

    for (int y = 0; y < old_h; ++y) {
        for (int x = 0; x < old_w; ++x) {
            int nx, ny;
            if (clockwise) {
                nx = old_h - 1 - y;
                ny = x;
            } else {
                nx = y;
                ny = old_w - 1 - x;
            }
            const unsigned char *src = img->rgba + ((size_t)y * (size_t)old_w + (size_t)x) * 4U;
            unsigned char *dst = rot + ((size_t)ny * (size_t)new_w + (size_t)nx) * 4U;
            memcpy(dst, src, 4U);
        }
    }

    free(img->rgba);
    img->rgba = rot;
    img->width = new_w;
    img->height = new_h;
    return 0;
}

int ck_view_image_crop(CkViewImage *img, int x, int y, int w, int h)
{
    if (!img || !img->rgba || img->width <= 0 || img->height <= 0) return -1;
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > img->width) w = img->width - x;
    if (y + h > img->height) h = img->height - y;
    if (w <= 0 || h <= 0) return -1;

    unsigned char *cropped = (unsigned char *)malloc((size_t)w * (size_t)h * 4U);
    if (!cropped) return -1;

    for (int row = 0; row < h; ++row) {
        const unsigned char *src = img->rgba + ((size_t)(y + row) * (size_t)img->width + (size_t)x) * 4U;
        unsigned char *dst = cropped + (size_t)row * (size_t)w * 4U;
        memcpy(dst, src, (size_t)w * 4U);
    }

    free(img->rgba);
    img->rgba = cropped;
    img->width = w;
    img->height = h;
    return 0;
}

int ck_view_image_write_xpm(const CkViewImage *img, const char *path,
                            int max_dim, char *err_buf, size_t err_len)
{
    if (err_buf && err_len > 0) err_buf[0] = '\0';
    if (!img || !img->rgba || img->width <= 0 || img->height <= 0 || !path || !path[0]) {
        return -1;
    }

    int out_w = img->width;
    int out_h = img->height;
    if (max_dim > 0 && (out_w > max_dim || out_h > max_dim)) {
        if (out_w >= out_h) {
            out_h = (int)((double)out_h * (double)max_dim / (double)out_w);
            out_w = max_dim;
        } else {
            out_w = (int)((double)out_w * (double)max_dim / (double)out_h);
            out_h = max_dim;
        }
        if (out_w < 1) out_w = 1;
        if (out_h < 1) out_h = 1;
    }

    GdkPixbuf *src_pb = pixbuf_from_image(img, 1);
    if (!src_pb) return -1;
    GdkPixbuf *scaled_pb = src_pb;
    if (out_w != img->width || out_h != img->height) {
        scaled_pb = gdk_pixbuf_scale_simple(src_pb, out_w, out_h, GDK_INTERP_BILINEAR);
        g_object_unref(src_pb);
        if (!scaled_pb) return -1;
    }

    /* 6x6x6 RGB web-safe 216-color palette (2-char XPM3 symbols) */
    static const char sym_chars[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789@#";
    FILE *fp = fopen(path, "w");
    if (!fp) {
        g_object_unref(scaled_pb);
        if (err_buf && err_len > 0) snprintf(err_buf, err_len, "Cannot write %s: %s", path, strerror(errno));
        return -1;
    }

    fprintf(fp, "/* XPM */\nstatic char *ck_view_xpm[] = {\n");
    fprintf(fp, "\"%d %d 216 2\",\n", out_w, out_h);

    for (int idx = 0; idx < 216; ++idx) {
        int r6 = idx / 36;
        int g6 = (idx / 6) % 6;
        int b6 = idx % 6;
        int r = r6 * 51;
        int g = g6 * 51;
        int b = b6 * 51;
        char c0 = sym_chars[(idx / 64) % 64];
        char c1 = sym_chars[idx % 64];
        fprintf(fp, "\"%c%c c #%02X%02X%02X\",\n", c0, c1, r, g, b);
    }

    int stride = gdk_pixbuf_get_rowstride(scaled_pb);
    const guchar *pixels = gdk_pixbuf_read_pixels(scaled_pb);
    char *row_buf = (char *)malloc((size_t)out_w * 2U + 8U);
    if (!row_buf) {
        fclose(fp);
        g_object_unref(scaled_pb);
        return -1;
    }

    for (int y = 0; y < out_h; ++y) {
        const guchar *src = pixels + y * stride;
        for (int x = 0; x < out_w; ++x) {
            int r6 = (src[x * 3 + 0] + 25) / 51;
            int g6 = (src[x * 3 + 1] + 25) / 51;
            int b6 = (src[x * 3 + 2] + 25) / 51;
            if (r6 > 5) r6 = 5;
            if (g6 > 5) g6 = 5;
            if (b6 > 5) b6 = 5;
            int idx = r6 * 36 + g6 * 6 + b6;
            row_buf[x * 2 + 0] = sym_chars[(idx / 64) % 64];
            row_buf[x * 2 + 1] = sym_chars[idx % 64];
        }
        row_buf[out_w * 2] = '\0';
        fprintf(fp, "\"%s\"%s\n", row_buf, (y + 1 < out_h) ? "," : "};");
    }

    free(row_buf);
    fclose(fp);
    g_object_unref(scaled_pb);
    return 0;
}

static int compare_path_strings(const void *a, const void *b)
{
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcasecmp(sa, sb);
}

int ck_view_scan_folder_images(const char *file_path,
                               char ***out_paths,
                               int *out_count,
                               int *out_current_index)
{
    if (!file_path || !file_path[0] || !out_paths || !out_count) return -1;
    *out_paths = NULL;
    *out_count = 0;
    if (out_current_index) *out_current_index = -1;

    char resolved_target[PATH_MAX];
    if (!realpath(file_path, resolved_target)) {
        snprintf(resolved_target, sizeof(resolved_target), "%s", file_path);
    }

    char dir_path[PATH_MAX];
    snprintf(dir_path, sizeof(dir_path), "%s", resolved_target);
    char *slash = strrchr(dir_path, '/');
    if (slash) {
        if (slash == dir_path) {
            dir_path[1] = '\0';
        } else {
            *slash = '\0';
        }
    } else {
        snprintf(dir_path, sizeof(dir_path), ".");
    }

    DIR *dp = opendir(dir_path);
    if (!dp) return -1;

    char **list = NULL;
    int count = 0;
    int cap = 0;

    struct dirent *ent = NULL;
    while ((ent = readdir(dp)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (!ck_view_is_supported_path(ent->d_name)) continue;

        char full[PATH_MAX + 512];
        if (strcmp(dir_path, "/") == 0) {
            snprintf(full, sizeof(full), "/%s", ent->d_name);
        } else {
            snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name);
        }

        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;

        if (count >= cap) {
            int ncap = cap ? cap * 2 : 32;
            char **resized = (char **)realloc(list, sizeof(char *) * (size_t)ncap);
            if (!resized) break;
            list = resized;
            cap = ncap;
        }
        list[count++] = strdup(full);
    }
    closedir(dp);

    if (count > 1) {
        qsort(list, (size_t)count, sizeof(char *), compare_path_strings);
    }

    int cur_idx = -1;
    for (int i = 0; i < count; ++i) {
        if (strcmp(list[i], resolved_target) == 0) {
            cur_idx = i;
            break;
        }
    }

    *out_paths = list;
    *out_count = count;
    if (out_current_index) *out_current_index = cur_idx;
    return 0;
}

void ck_view_free_folder_images(char **paths, int count)
{
    if (!paths) return;
    for (int i = 0; i < count; ++i) {
        free(paths[i]);
    }
    free(paths);
}
