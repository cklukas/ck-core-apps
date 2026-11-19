#ifndef CK_VIEW_H
#define CK_VIEW_H

#include <stddef.h>

typedef struct {
    int width;
    int height;
    unsigned char *rgba; /* width * height * 4 (RGBA8888, unpremultiplied) */
    char format_name[32];
} CkViewImage;

void ck_view_image_init(CkViewImage *img);
void ck_view_image_free(CkViewImage *img);
int ck_view_image_clone(const CkViewImage *src, CkViewImage *dst);

int ck_view_is_supported_path(const char *path);

int ck_view_image_load(const char *path, CkViewImage *out_img,
                       char *err_buf, size_t err_len);

int ck_view_image_save(const CkViewImage *img, const char *path,
                       const char *format_hint,
                       char *err_buf, size_t err_len);

int ck_view_image_encode_png_bytes(const CkViewImage *img,
                                   unsigned char **out_bytes,
                                   size_t *out_len);

int ck_view_image_rotate_90(CkViewImage *img, int clockwise);
int ck_view_image_crop(CkViewImage *img, int x, int y, int w, int h);

int ck_view_image_write_xpm(const CkViewImage *img, const char *path,
                            int max_dim, char *err_buf, size_t err_len);

int ck_view_scan_folder_images(const char *file_path,
                               char ***out_paths,
                               int *out_count,
                               int *out_current_index);
void ck_view_free_folder_images(char **paths, int count);

#endif /* CK_VIEW_H */
