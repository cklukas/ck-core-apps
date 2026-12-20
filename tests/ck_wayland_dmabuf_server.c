#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server.h>

#include "xdg-shell-server-protocol.h"
#include "linux-dmabuf-v1-server-protocol.h"
#include "viewporter-server-protocol.h"
#include "fifo-v1-server-protocol.h"
#ifdef CK_HAVE_TEST_COLOR_MGMT
#include "color-management-v1-server-protocol.h"
#endif

typedef struct DmabufSrv DmabufSrv;

typedef struct {
    int fd;
    uint32_t offset;
    uint32_t stride;
    int32_t w;
    int32_t h;
    uint32_t fmt;
    uint32_t plane_count;
} DmabufBufState;

typedef struct {
    DmabufSrv *srv;
    struct wl_resource *xdg_surf;
    struct wl_resource *xdg_top;
    struct wl_resource *attached_buf;
    bool configured;
    bool has_fifo;
    int32_t vp_dst_w;
    int32_t vp_dst_h;
} TestSurfState;

struct DmabufSrv {
    struct wl_display *dpy;
    const char *sync_dir;
    const char *state_file;
    int subsurf_created;
    int dmabuf_imports;
    int dmabuf_multiplane_imports;
    int dmabuf_commits;
    int shm_commits;
    uint32_t last_dmabuf_fmt;
    uint32_t last_plane_count;
    uint32_t last_p1_offset;
    uint32_t last_p1_stride;
    uint32_t import_px0[16];
    uint32_t commit_px0[16];
    int vp_dst_calls;
    int fifo_objs;
    int fifo_set_calls;
    int fifo_wait_calls;
    int cm_created_descs;
    int cm_surf_sets;
    int cm_surf_unsets;
    uint32_t cm_last_tf;
    uint32_t cm_last_primaries;
    uint32_t cm_last_min_lum;
    uint32_t cm_last_max_lum;
    uint32_t cm_last_max_cll;
    uint32_t cm_last_max_fall;
    int32_t cm_last_rx;
    uint32_t cm_next_id;
};

static void noop_destroy(struct wl_client *c, struct wl_resource *r)
{
    (void)c;
    wl_resource_destroy(r);
}

static void write_state(DmabufSrv *srv)
{
    if (!srv || !srv->state_file) return;
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp", srv->state_file);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "subsurf_created=%d\n", srv->subsurf_created);
    fprintf(f, "dmabuf_imports=%d\n", srv->dmabuf_imports);
    fprintf(f, "dmabuf_multiplane_imports=%d\n", srv->dmabuf_multiplane_imports);
    fprintf(f, "dmabuf_commits=%d\n", srv->dmabuf_commits);
    fprintf(f, "shm_commits=%d\n", srv->shm_commits);
    fprintf(f, "last_dmabuf_fmt=0x%08x\n", srv->last_dmabuf_fmt);
    fprintf(f, "last_plane_count=%u\n", srv->last_plane_count);
    fprintf(f, "last_p1_offset=%u\n", srv->last_p1_offset);
    fprintf(f, "last_p1_stride=%u\n", srv->last_p1_stride);
    fprintf(f, "vp_dst_calls=%d\n", srv->vp_dst_calls);
    fprintf(f, "fifo_objs=%d\n", srv->fifo_objs);
    fprintf(f, "fifo_set_calls=%d\n", srv->fifo_set_calls);
    fprintf(f, "fifo_wait_calls=%d\n", srv->fifo_wait_calls);
    fprintf(f, "cm_created_descs=%d\n", srv->cm_created_descs);
    fprintf(f, "cm_surf_sets=%d\n", srv->cm_surf_sets);
    fprintf(f, "cm_surf_unsets=%d\n", srv->cm_surf_unsets);
    fprintf(f, "cm_last_tf=%u\n", srv->cm_last_tf);
    fprintf(f, "cm_last_primaries=%u\n", srv->cm_last_primaries);
    fprintf(f, "cm_last_min_lum=%u\n", srv->cm_last_min_lum);
    fprintf(f, "cm_last_max_lum=%u\n", srv->cm_last_max_lum);
    fprintf(f, "cm_last_max_cll=%u\n", srv->cm_last_max_cll);
    fprintf(f, "cm_last_max_fall=%u\n", srv->cm_last_max_fall);
    fprintf(f, "cm_last_rx=%d\n", srv->cm_last_rx);
    int ni = srv->dmabuf_imports < 16 ? srv->dmabuf_imports : 16;
    for (int i = 0; i < ni; ++i) {
        fprintf(f, "import_px0_%d=0x%08x\n", i, srv->import_px0[i]);
    }
    int nc = srv->dmabuf_commits < 16 ? srv->dmabuf_commits : 16;
    for (int i = 0; i < nc; ++i) {
        fprintf(f, "commit_px0_%d=0x%08x\n", i, srv->commit_px0[i]);
    }
    fclose(f);
    rename(tmp, srv->state_file);
}

static uint32_t read_dmabuf_px0(const DmabufBufState *bs)
{
    if (!bs || bs->fd < 0 || bs->w <= 0 || bs->h <= 0 || bs->stride == 0) return 0;
    size_t len = (size_t)bs->offset + (size_t)bs->stride * (size_t)bs->h;
    void *mp = mmap(NULL, len, PROT_READ, MAP_SHARED, bs->fd, 0);
    if (mp == MAP_FAILED) {
        mp = mmap(NULL, len, PROT_READ, MAP_PRIVATE, bs->fd, 0);
    }
    if (mp == MAP_FAILED) return 0;
    uint32_t px = 0;
    memcpy(&px, (const uint8_t *)mp + bs->offset, sizeof(px));
    munmap(mp, len);
    return px;
}

static const struct wl_buffer_interface g_dmabuf_wlbuf_impl = {
    .destroy = noop_destroy,
};

static void free_dmabuf_buf(struct wl_resource *r)
{
    DmabufBufState *bs = wl_resource_get_user_data(r);
    if (bs) {
        if (bs->fd >= 0) close(bs->fd);
        free(bs);
    }
}

/* Surface & compositor */
static void free_surf(struct wl_resource *r)
{
    free(wl_resource_get_user_data(r));
}

static void surf_attach(struct wl_client *c, struct wl_resource *r,
                        struct wl_resource *b, int32_t x, int32_t y)
{
    (void)c; (void)x; (void)y;
    TestSurfState *ss = wl_resource_get_user_data(r);
    if (ss) ss->attached_buf = b;
}

static void surf_damage(struct wl_client *c, struct wl_resource *r,
                        int32_t x, int32_t y, int32_t w, int32_t h)
{
    (void)c; (void)r; (void)x; (void)y; (void)w; (void)h;
}

static void surf_frame(struct wl_client *c, struct wl_resource *r, uint32_t cb_id)
{
    (void)r;
    struct wl_resource *cb = wl_resource_create(c, &wl_callback_interface, 1, cb_id);
    wl_callback_send_done(cb, 100);
    wl_resource_destroy(cb);
}

static void surf_region(struct wl_client *c, struct wl_resource *r, struct wl_resource *reg)
{
    (void)c; (void)r; (void)reg;
}

static void surf_int(struct wl_client *c, struct wl_resource *r, int32_t v)
{
    (void)c; (void)r; (void)v;
}

static void surf_offset(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y)
{
    (void)c; (void)r; (void)x; (void)y;
}

static void surf_commit(struct wl_client *c, struct wl_resource *r)
{
    (void)c;
    TestSurfState *ss = wl_resource_get_user_data(r);
    if (!ss || !ss->srv) return;
    DmabufSrv *srv = ss->srv;

    if (ss->xdg_surf && !ss->configured) {
        ss->configured = true;
        if (ss->xdg_top) {
            struct wl_array states;
            wl_array_init(&states);
            xdg_toplevel_send_configure(ss->xdg_top, 320, 240, &states);
            wl_array_release(&states);
        }
        xdg_surface_send_configure(ss->xdg_surf, 1);
    }

    if (ss->attached_buf) {
        struct wl_resource *b = ss->attached_buf;
        ss->attached_buf = NULL;
        if (wl_resource_instance_of(b, &wl_buffer_interface, &g_dmabuf_wlbuf_impl)) {
            DmabufBufState *bs = wl_resource_get_user_data(b);
            uint32_t px = read_dmabuf_px0(bs);
            if (srv->dmabuf_commits < 16) {
                srv->commit_px0[srv->dmabuf_commits] = px;
            }
            srv->dmabuf_commits++;
            write_state(srv);
        } else {
            srv->shm_commits++;
            write_state(srv);
        }
        wl_buffer_send_release(b);
    }
}

static const struct wl_surface_interface g_surf_impl = {
    .destroy = noop_destroy,
    .attach = surf_attach,
    .damage = surf_damage,
    .frame = surf_frame,
    .set_opaque_region = surf_region,
    .set_input_region = surf_region,
    .commit = surf_commit,
    .set_buffer_transform = surf_int,
    .set_buffer_scale = surf_int,
    .damage_buffer = surf_damage,
    .offset = surf_offset,
};

static void reg_op(struct wl_client *c, struct wl_resource *r,
                   int32_t x, int32_t y, int32_t w, int32_t h)
{
    (void)c; (void)r; (void)x; (void)y; (void)w; (void)h;
}

static const struct wl_region_interface g_reg_impl = {
    .destroy = noop_destroy, .add = reg_op, .subtract = reg_op
};

static void comp_create_surface(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    DmabufSrv *srv = wl_resource_get_user_data(r);
    TestSurfState *ss = calloc(1, sizeof(*ss));
    ss->srv = srv;
    struct wl_resource *sr = wl_resource_create(c, &wl_surface_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(sr, &g_surf_impl, ss, free_surf);
}

static void comp_create_region(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    struct wl_resource *rr = wl_resource_create(c, &wl_region_interface, 1, id);
    wl_resource_set_implementation(rr, &g_reg_impl, wl_resource_get_user_data(r), NULL);
}

static const struct wl_compositor_interface g_comp_impl = {
    .create_surface = comp_create_surface,
    .create_region = comp_create_region,
};

static void bind_comp(struct wl_client *c, void *d, uint32_t ver, uint32_t id)
{
    struct wl_resource *r = wl_resource_create(c, &wl_compositor_interface, ver < 4 ? (int)ver : 4, id);
    wl_resource_set_implementation(r, &g_comp_impl, d, NULL);
}

/* wl_subcompositor */
static void subsurf_pos(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y) { (void)c; (void)r; (void)x; (void)y; }
static void subsurf_place(struct wl_client *c, struct wl_resource *r, struct wl_resource *sib) { (void)c; (void)r; (void)sib; }
static void subsurf_void(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static const struct wl_subsurface_interface g_subsurf_impl = {
    .destroy = noop_destroy,
    .set_position = subsurf_pos,
    .place_above = subsurf_place,
    .place_below = subsurf_place,
    .set_sync = subsurf_void,
    .set_desync = subsurf_void,
};
static void subcomp_get_subsurface(struct wl_client *c, struct wl_resource *r, uint32_t id,
                                   struct wl_resource *surf, struct wl_resource *parent)
{
    (void)surf; (void)parent;
    DmabufSrv *srv = wl_resource_get_user_data(r);
    struct wl_resource *sr = wl_resource_create(c, &wl_subsurface_interface, 1, id);
    wl_resource_set_implementation(sr, &g_subsurf_impl, srv, NULL);
    if (srv) {
        srv->subsurf_created++;
        write_state(srv);
    }
}
static const struct wl_subcompositor_interface g_subcomp_impl = {
    .destroy = noop_destroy,
    .get_subsurface = subcomp_get_subsurface,
};
static void bind_subcomp(struct wl_client *c, void *d, uint32_t ver, uint32_t id)
{
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &wl_subcompositor_interface, 1, id);
    wl_resource_set_implementation(r, &g_subcomp_impl, d, NULL);
}

/* wl_output */
static const struct wl_output_interface g_out_impl = { .release = noop_destroy };
static void bind_out(struct wl_client *c, void *d, uint32_t ver, uint32_t id)
{
    uint32_t v = ver < 4 ? ver : 4;
    const char *sc_env = getenv("CK_WL_SRV_SCALE");
    int out_scale = (sc_env && atoi(sc_env) >= 1) ? atoi(sc_env) : 1;
    struct wl_resource *r = wl_resource_create(c, &wl_output_interface, (int)v, id);
    wl_resource_set_implementation(r, &g_out_impl, d, NULL);
    wl_output_send_geometry(r, 0, 0, 508, 285, WL_OUTPUT_SUBPIXEL_UNKNOWN, "CK", "OUT-1", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, 1280 * out_scale, 800 * out_scale, 60000);
    if (v >= 2) wl_output_send_scale(r, out_scale);
    if (v >= 4) wl_output_send_name(r, "OUT-1");
    if (v >= 2) wl_output_send_done(r);
}

/* xdg_wm_base */
static void top_str(struct wl_client *c, struct wl_resource *r, const char *s) { (void)c; (void)r; (void)s; }
static void top_parent(struct wl_client *c, struct wl_resource *r, struct wl_resource *p) { (void)c; (void)r; (void)p; }
static void top_sz(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c; (void)r; (void)w; (void)h; }
static void top_void(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void top_fs(struct wl_client *c, struct wl_resource *r, struct wl_resource *o) { (void)c; (void)r; (void)o; }
static void top_seat_u32(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t u) { (void)c; (void)r; (void)s; (void)u; }
static void top_resize(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t u, uint32_t e) { (void)c; (void)r; (void)s; (void)u; (void)e; }
static void top_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *s, uint32_t u, int32_t x, int32_t y) { (void)c; (void)r; (void)s; (void)u; (void)x; (void)y; }
static const struct xdg_toplevel_interface g_xdg_top_impl = {
    .destroy = noop_destroy, .set_parent = top_parent, .set_title = top_str, .set_app_id = top_str,
    .show_window_menu = top_menu, .move = top_seat_u32, .resize = top_resize,
    .set_max_size = top_sz, .set_min_size = top_sz, .set_maximized = top_void,
    .unset_maximized = top_void, .set_fullscreen = top_fs, .unset_fullscreen = top_void, .set_minimized = top_void,
};
static void xs_get_toplevel(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    TestSurfState *ss = wl_resource_get_user_data(r);
    struct wl_resource *tr = wl_resource_create(c, &xdg_toplevel_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(tr, &g_xdg_top_impl, ss, NULL);
    if (ss) ss->xdg_top = tr;
}
static void xs_get_popup(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *p, struct wl_resource *pos)
{
    (void)c; (void)r; (void)id; (void)p; (void)pos;
}
static void xs_ack(struct wl_client *c, struct wl_resource *r, uint32_t s) { (void)c; (void)r; (void)s; }
static void xs_geom(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; (void)r; (void)x; (void)y; (void)w; (void)h; }
static const struct xdg_surface_interface g_xdg_surf_impl = {
    .destroy = noop_destroy, .get_toplevel = xs_get_toplevel, .get_popup = xs_get_popup,
    .set_window_geometry = xs_geom, .ack_configure = xs_ack,
};
static void wm_create_pos(struct wl_client *c, struct wl_resource *r, uint32_t id) { (void)c; (void)r; (void)id; }
static void wm_get_xdg_surf(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *sr)
{
    TestSurfState *ss = wl_resource_get_user_data(sr);
    struct wl_resource *xr = wl_resource_create(c, &xdg_surface_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(xr, &g_xdg_surf_impl, ss, NULL);
    if (ss) ss->xdg_surf = xr;
}
static void wm_pong(struct wl_client *c, struct wl_resource *r, uint32_t s) { (void)c; (void)r; (void)s; }
static const struct xdg_wm_base_interface g_wm_impl = {
    .destroy = noop_destroy, .create_positioner = wm_create_pos, .get_xdg_surface = wm_get_xdg_surf, .pong = wm_pong
};
static void bind_wm(struct wl_client *c, void *d, uint32_t ver, uint32_t id)
{
    struct wl_resource *r = wl_resource_create(c, &xdg_wm_base_interface, ver < 5 ? (int)ver : 5, id);
    wl_resource_set_implementation(r, &g_wm_impl, d, NULL);
}

/* wp_viewporter */
static void vp_set_src(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w, wl_fixed_t h)
{
    (void)c; (void)r; (void)x; (void)y; (void)w; (void)h;
}
static void vp_set_dst(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
    (void)c;
    TestSurfState *ss = wl_resource_get_user_data(r);
    if (ss && ss->srv) {
        ss->vp_dst_w = w;
        ss->vp_dst_h = h;
        ss->srv->vp_dst_calls++;
        write_state(ss->srv);
    }
}
static const struct wp_viewport_interface g_vp_impl = {
    .destroy = noop_destroy, .set_source = vp_set_src, .set_destination = vp_set_dst,
};
static void vpm_get_vp(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf)
{
    (void)r;
    TestSurfState *ss = surf ? wl_resource_get_user_data(surf) : NULL;
    struct wl_resource *vr = wl_resource_create(c, &wp_viewport_interface, 1, id);
    wl_resource_set_implementation(vr, &g_vp_impl, ss, NULL);
}
static const struct wp_viewporter_interface g_vpm_impl = {
    .destroy = noop_destroy, .get_viewport = vpm_get_vp,
};
static void bind_vpm(struct wl_client *c, void *d, uint32_t ver, uint32_t id)
{
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &wp_viewporter_interface, 1, id);
    wl_resource_set_implementation(r, &g_vpm_impl, d, NULL);
}

/* wp_fifo_manager_v1 */
static void fifo_destroy(struct wl_client *c, struct wl_resource *r)
{
    (void)c;
    TestSurfState *ss = wl_resource_get_user_data(r);
    if (ss) ss->has_fifo = false;
    wl_resource_destroy(r);
}
static void fifo_set_barrier(struct wl_client *c, struct wl_resource *r)
{
    (void)c;
    TestSurfState *ss = wl_resource_get_user_data(r);
    if (ss && ss->srv) { ss->srv->fifo_set_calls++; write_state(ss->srv); }
}
static void fifo_wait_barrier(struct wl_client *c, struct wl_resource *r)
{
    (void)c;
    TestSurfState *ss = wl_resource_get_user_data(r);
    if (ss && ss->srv) { ss->srv->fifo_wait_calls++; write_state(ss->srv); }
}
static const struct wp_fifo_v1_interface g_fifo_impl = {
    .set_barrier = fifo_set_barrier, .wait_barrier = fifo_wait_barrier, .destroy = fifo_destroy,
};
static void fifo_mgr_get(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf)
{
    (void)r;
    TestSurfState *ss = surf ? wl_resource_get_user_data(surf) : NULL;
    struct wl_resource *fr = wl_resource_create(c, &wp_fifo_v1_interface, 1, id);
    wl_resource_set_implementation(fr, &g_fifo_impl, ss, NULL);
    if (ss) {
        ss->has_fifo = true;
        if (ss->srv) { ss->srv->fifo_objs++; write_state(ss->srv); }
    }
}
static const struct wp_fifo_manager_v1_interface g_fifo_mgr_impl = {
    .destroy = noop_destroy, .get_fifo = fifo_mgr_get,
};
static void bind_fifo(struct wl_client *c, void *d, uint32_t ver, uint32_t id)
{
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &wp_fifo_manager_v1_interface, 1, id);
    wl_resource_set_implementation(r, &g_fifo_mgr_impl, d, NULL);
}

/* zwp_linux_dmabuf_v1 v4 */
typedef struct {
    DmabufSrv *srv;
    int fd;
    uint32_t offset;
    uint32_t stride;
    uint32_t plane_count;
    uint32_t p1_offset;
    uint32_t p1_stride;
    bool has_plane0;
} ParamsState;

static void free_params(struct wl_resource *r)
{
    ParamsState *ps = wl_resource_get_user_data(r);
    if (ps) {
        if (ps->fd >= 0) close(ps->fd);
        free(ps);
    }
}
static void dbp_add(struct wl_client *c, struct wl_resource *r, int32_t fd,
                    uint32_t plane_idx, uint32_t offset, uint32_t stride,
                    uint32_t mod_hi, uint32_t mod_lo)
{
    (void)c; (void)mod_hi; (void)mod_lo;
    ParamsState *ps = wl_resource_get_user_data(r);
    if (!ps) {
        if (fd >= 0) close(fd);
        return;
    }
    if (plane_idx + 1 > ps->plane_count) {
        ps->plane_count = plane_idx + 1;
    }
    if (plane_idx == 1) {
        ps->p1_offset = offset;
        ps->p1_stride = stride;
    }
    if (plane_idx != 0) {
        if (fd >= 0) close(fd);
        return;
    }
    if (ps->fd >= 0) close(ps->fd);
    ps->fd = fd;
    ps->offset = offset;
    ps->stride = stride;
    ps->has_plane0 = true;
}
static void dbp_create(struct wl_client *c, struct wl_resource *r,
                       int32_t w, int32_t h, uint32_t fmt, uint32_t flags)
{
    (void)c; (void)r; (void)w; (void)h; (void)fmt; (void)flags;
}
static void dbp_create_immed(struct wl_client *c, struct wl_resource *r, uint32_t buf_id,
                             int32_t w, int32_t h, uint32_t fmt, uint32_t flags)
{
    (void)flags;
    ParamsState *ps = wl_resource_get_user_data(r);
    DmabufBufState *bs = calloc(1, sizeof(*bs));
    bs->fd = -1;
    if (ps && ps->has_plane0 && ps->fd >= 0 && w > 0 && h > 0) {
        bs->fd = ps->fd;
        ps->fd = -1;
        bs->offset = ps->offset;
        bs->stride = ps->stride;
        bs->w = w;
        bs->h = h;
        bs->fmt = fmt;
        bs->plane_count = ps->plane_count;
        uint32_t px = read_dmabuf_px0(bs);
        if (ps->srv) {
            if (ps->srv->dmabuf_imports < 16) {
                ps->srv->import_px0[ps->srv->dmabuf_imports] = px;
            }
            ps->srv->dmabuf_imports++;
            if (ps->plane_count >= 2) {
                ps->srv->dmabuf_multiplane_imports++;
                ps->srv->last_p1_offset = ps->p1_offset;
                ps->srv->last_p1_stride = ps->p1_stride;
            }
            ps->srv->last_dmabuf_fmt = fmt;
            ps->srv->last_plane_count = ps->plane_count;
            write_state(ps->srv);
        }
    }
    struct wl_resource *br = wl_resource_create(c, &wl_buffer_interface, 1, buf_id);
    wl_resource_set_implementation(br, &g_dmabuf_wlbuf_impl, bs, free_dmabuf_buf);
}
static const struct zwp_linux_buffer_params_v1_interface g_dbp_impl = {
    .destroy = noop_destroy, .add = dbp_add, .create = dbp_create, .create_immed = dbp_create_immed,
};
static const struct zwp_linux_dmabuf_feedback_v1_interface g_dbfb_impl = {
    .destroy = noop_destroy,
};
static void send_dmabuf_feedback(struct wl_resource *fbr)
{
    const char *vid_env = getenv("CK_WL_SRV_VIDEO_FORMATS");
    bool want_vid = (vid_env && strcmp(vid_env, "1") == 0);
    struct {
        uint32_t format;
        uint32_t pad;
        uint64_t modifier;
    } table[5] = {
        { 0x34325241u /* ARGB8888 */, 0u, 0ULL /* LINEAR */ },
        { 0x34324241u /* ABGR8888 */, 0u, 0ULL /* LINEAR */ },
        { 0x3231564eu /* NV12 */,     0u, 0ULL /* LINEAR */ },
        { 0x30313050u /* P010 */,     0u, 0ULL /* LINEAR */ },
        { 0x30313050u /* P010 */,     0u, 0x00ffffffffffffffULL /* DRM_FORMAT_MOD_INVALID */ },
    };
    size_t n_entries = want_vid ? 5u : 2u;
    size_t tbl_bytes = n_entries * sizeof(table[0]);
    int fd = memfd_create("ck-dmabuf-test-table", MFD_CLOEXEC);
    if (fd < 0) return;
    if (ftruncate(fd, (off_t)tbl_bytes) == 0) {
        void *mp = mmap(NULL, tbl_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (mp != MAP_FAILED) {
            memcpy(mp, table, tbl_bytes);
            munmap(mp, tbl_bytes);
        }
        zwp_linux_dmabuf_feedback_v1_send_format_table(fbr, fd, (uint32_t)tbl_bytes);
    }
    close(fd);
    struct wl_array dev_arr;
    wl_array_init(&dev_arr);
    uint64_t *dev_p = wl_array_add(&dev_arr, sizeof(uint64_t));
    *dev_p = 0x0800e200ULL;
    zwp_linux_dmabuf_feedback_v1_send_main_device(fbr, &dev_arr);
    zwp_linux_dmabuf_feedback_v1_send_tranche_target_device(fbr, &dev_arr);
    wl_array_release(&dev_arr);

    struct wl_array idx_arr;
    wl_array_init(&idx_arr);
    uint16_t *idxs = wl_array_add(&idx_arr, n_entries * sizeof(uint16_t));
    for (size_t i = 0; i < n_entries; ++i) {
        idxs[i] = (uint16_t)i;
    }
    zwp_linux_dmabuf_feedback_v1_send_tranche_formats(fbr, &idx_arr);
    wl_array_release(&idx_arr);

    zwp_linux_dmabuf_feedback_v1_send_tranche_flags(fbr, 0);
    zwp_linux_dmabuf_feedback_v1_send_tranche_done(fbr);
    zwp_linux_dmabuf_feedback_v1_send_done(fbr);
}
static void dmabuf_create_params(struct wl_client *c, struct wl_resource *r, uint32_t params_id)
{
    DmabufSrv *srv = wl_resource_get_user_data(r);
    ParamsState *ps = calloc(1, sizeof(*ps));
    ps->srv = srv;
    ps->fd = -1;
    struct wl_resource *pr = wl_resource_create(
        c, &zwp_linux_buffer_params_v1_interface, wl_resource_get_version(r), params_id);
    wl_resource_set_implementation(pr, &g_dbp_impl, ps, free_params);
}
static void dmabuf_get_default_fb(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    struct wl_resource *fbr = wl_resource_create(
        c, &zwp_linux_dmabuf_feedback_v1_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(fbr, &g_dbfb_impl, wl_resource_get_user_data(r), NULL);
    send_dmabuf_feedback(fbr);
}
static void dmabuf_get_surf_fb(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf)
{
    (void)surf;
    dmabuf_get_default_fb(c, r, id);
}
static const struct zwp_linux_dmabuf_v1_interface g_dmabuf_impl = {
    .destroy = noop_destroy,
    .create_params = dmabuf_create_params,
    .get_default_feedback = dmabuf_get_default_fb,
    .get_surface_feedback = dmabuf_get_surf_fb,
};
static void bind_dmabuf(struct wl_client *c, void *d, uint32_t ver, uint32_t id)
{
    uint32_t v = ver < 4 ? ver : 4;
    struct wl_resource *r = wl_resource_create(c, &zwp_linux_dmabuf_v1_interface, (int)v, id);
    wl_resource_set_implementation(r, &g_dmabuf_impl, d, NULL);
}

#ifdef CK_HAVE_TEST_COLOR_MGMT
typedef struct {
    DmabufSrv *srv;
    uint32_t tf;
    uint32_t primaries;
    uint32_t min_lum;
    uint32_t max_lum;
    uint32_t max_cll;
    uint32_t max_fall;
    int32_t rx;
} CmDescData;

static void free_cm_desc(struct wl_resource *r)
{
    free(wl_resource_get_user_data(r));
}

static void cm_desc_get_info(struct wl_client *c, struct wl_resource *r, uint32_t info_id)
{
    (void)c; (void)r; (void)info_id;
}
static const struct wp_image_description_v1_interface g_cm_desc_impl = {
    .destroy = noop_destroy,
    .get_information = cm_desc_get_info,
};

static void cm_params_create(struct wl_client *c, struct wl_resource *r, uint32_t desc_id)
{
    CmDescData *p = wl_resource_get_user_data(r);
    CmDescData *copy = calloc(1, sizeof(*copy));
    if (p && copy) *copy = *p;
    struct wl_resource *dr = wl_resource_create(
        c, &wp_image_description_v1_interface, wl_resource_get_version(r), desc_id);
    wl_resource_set_implementation(dr, &g_cm_desc_impl, copy, free_cm_desc);
    if (p && p->srv) {
        p->srv->cm_created_descs++;
        p->srv->cm_last_tf = p->tf;
        p->srv->cm_last_primaries = p->primaries;
        p->srv->cm_last_min_lum = p->min_lum;
        p->srv->cm_last_max_lum = p->max_lum;
        p->srv->cm_last_max_cll = p->max_cll;
        p->srv->cm_last_max_fall = p->max_fall;
        p->srv->cm_last_rx = p->rx;
        write_state(p->srv);
        wp_image_description_v1_send_ready(dr, ++p->srv->cm_next_id);
    } else {
        wp_image_description_v1_send_ready(dr, 1);
    }
    wl_resource_destroy(r);
}
static void cm_params_tf_named(struct wl_client *c, struct wl_resource *r, uint32_t tf)
{
    (void)c;
    CmDescData *p = wl_resource_get_user_data(r);
    if (p) p->tf = tf;
}
static void cm_params_tf_power(struct wl_client *c, struct wl_resource *r, uint32_t eexp)
{
    (void)c; (void)r; (void)eexp;
}
static void cm_params_prim_named(struct wl_client *c, struct wl_resource *r, uint32_t prim)
{
    (void)c;
    CmDescData *p = wl_resource_get_user_data(r);
    if (p) p->primaries = prim;
}
static void cm_params_prim(struct wl_client *c, struct wl_resource *r,
                           int32_t rx, int32_t ry, int32_t gx, int32_t gy,
                           int32_t bx, int32_t by, int32_t wx, int32_t wy)
{
    (void)c; (void)r; (void)rx; (void)ry; (void)gx; (void)gy; (void)bx; (void)by; (void)wx; (void)wy;
}
static void cm_params_lums(struct wl_client *c, struct wl_resource *r,
                           uint32_t min_l, uint32_t max_l, uint32_t ref_l)
{
    (void)c; (void)r; (void)min_l; (void)max_l; (void)ref_l;
}
static void cm_params_mdm_prim(struct wl_client *c, struct wl_resource *r,
                               int32_t rx, int32_t ry, int32_t gx, int32_t gy,
                               int32_t bx, int32_t by, int32_t wx, int32_t wy)
{
    (void)c; (void)ry; (void)gx; (void)gy; (void)bx; (void)by; (void)wx; (void)wy;
    CmDescData *p = wl_resource_get_user_data(r);
    if (p) p->rx = rx;
}
static void cm_params_mdm_lum(struct wl_client *c, struct wl_resource *r,
                              uint32_t min_l, uint32_t max_l)
{
    (void)c;
    CmDescData *p = wl_resource_get_user_data(r);
    if (p) { p->min_lum = min_l; p->max_lum = max_l; }
}
static void cm_params_max_cll(struct wl_client *c, struct wl_resource *r, uint32_t cll)
{
    (void)c;
    CmDescData *p = wl_resource_get_user_data(r);
    if (p) p->max_cll = cll;
}
static void cm_params_max_fall(struct wl_client *c, struct wl_resource *r, uint32_t fall)
{
    (void)c;
    CmDescData *p = wl_resource_get_user_data(r);
    if (p) p->max_fall = fall;
}
static const struct wp_image_description_creator_params_v1_interface g_cm_params_impl = {
    .create = cm_params_create,
    .set_tf_named = cm_params_tf_named,
    .set_tf_power = cm_params_tf_power,
    .set_primaries_named = cm_params_prim_named,
    .set_primaries = cm_params_prim,
    .set_luminances = cm_params_lums,
    .set_mastering_display_primaries = cm_params_mdm_prim,
    .set_mastering_luminance = cm_params_mdm_lum,
    .set_max_cll = cm_params_max_cll,
    .set_max_fall = cm_params_max_fall,
};

static void cm_surf_set_desc(struct wl_client *c, struct wl_resource *r,
                             struct wl_resource *desc_r, uint32_t intent)
{
    (void)c; (void)intent;
    DmabufSrv *srv = wl_resource_get_user_data(r);
    CmDescData *d = desc_r ? wl_resource_get_user_data(desc_r) : NULL;
    if (srv) {
        srv->cm_surf_sets++;
        if (d) {
            srv->cm_last_tf = d->tf;
            srv->cm_last_primaries = d->primaries;
            srv->cm_last_min_lum = d->min_lum;
            srv->cm_last_max_lum = d->max_lum;
            srv->cm_last_max_cll = d->max_cll;
            srv->cm_last_max_fall = d->max_fall;
            srv->cm_last_rx = d->rx;
        }
        write_state(srv);
    }
}
static void cm_surf_unset_desc(struct wl_client *c, struct wl_resource *r)
{
    (void)c;
    DmabufSrv *srv = wl_resource_get_user_data(r);
    if (srv) {
        srv->cm_surf_unsets++;
        write_state(srv);
    }
}
static const struct wp_color_management_surface_v1_interface g_cm_surf_impl = {
    .destroy = noop_destroy,
    .set_image_description = cm_surf_set_desc,
    .unset_image_description = cm_surf_unset_desc,
};

static void cm_get_output(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *out)
{
    (void)c; (void)r; (void)id; (void)out;
}
static void cm_get_surface(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf)
{
    (void)surf;
    DmabufSrv *srv = wl_resource_get_user_data(r);
    struct wl_resource *sr = wl_resource_create(
        c, &wp_color_management_surface_v1_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(sr, &g_cm_surf_impl, srv, NULL);
}
static void cm_get_surf_fb(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surf)
{
    (void)c; (void)r; (void)id; (void)surf;
}
static void cm_create_icc(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    (void)c; (void)r; (void)id;
}
static void cm_create_param(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    DmabufSrv *srv = wl_resource_get_user_data(r);
    CmDescData *p = calloc(1, sizeof(*p));
    if (p) p->srv = srv;
    struct wl_resource *pr = wl_resource_create(
        c, &wp_image_description_creator_params_v1_interface, wl_resource_get_version(r), id);
    wl_resource_set_implementation(pr, &g_cm_params_impl, p, free_cm_desc);
}
static void cm_create_scrgb(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    (void)c; (void)r; (void)id;
}
#ifdef WP_COLOR_MANAGER_V1_GET_IMAGE_DESCRIPTION_SINCE_VERSION
static void cm_get_desc(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *ref)
{
    (void)c; (void)r; (void)id; (void)ref;
}
#endif
static const struct wp_color_manager_v1_interface g_cm_mgr_impl = {
    .destroy = noop_destroy,
    .get_output = cm_get_output,
    .get_surface = cm_get_surface,
    .get_surface_feedback = cm_get_surf_fb,
    .create_icc_creator = cm_create_icc,
    .create_parametric_creator = cm_create_param,
    .create_windows_scrgb = cm_create_scrgb,
#ifdef WP_COLOR_MANAGER_V1_GET_IMAGE_DESCRIPTION_SINCE_VERSION
    .get_image_description = cm_get_desc,
#endif
};
static void bind_cm(struct wl_client *c, void *d, uint32_t ver, uint32_t id)
{
    (void)ver;
    struct wl_resource *r = wl_resource_create(c, &wp_color_manager_v1_interface, 1, id);
    wl_resource_set_implementation(r, &g_cm_mgr_impl, d, NULL);
    wp_color_manager_v1_send_supported_intent(r, WP_COLOR_MANAGER_V1_RENDER_INTENT_PERCEPTUAL);
    wp_color_manager_v1_send_supported_feature(r, WP_COLOR_MANAGER_V1_FEATURE_PARAMETRIC);
    wp_color_manager_v1_send_supported_feature(r, WP_COLOR_MANAGER_V1_FEATURE_SET_MASTERING_DISPLAY_PRIMARIES);
    wp_color_manager_v1_send_supported_tf_named(r, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_SRGB);
    wp_color_manager_v1_send_supported_tf_named(r, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_BT1886);
    wp_color_manager_v1_send_supported_tf_named(r, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_ST2084_PQ);
    wp_color_manager_v1_send_supported_tf_named(r, WP_COLOR_MANAGER_V1_TRANSFER_FUNCTION_HLG);
    wp_color_manager_v1_send_supported_primaries_named(r, WP_COLOR_MANAGER_V1_PRIMARIES_SRGB);
    wp_color_manager_v1_send_supported_primaries_named(r, WP_COLOR_MANAGER_V1_PRIMARIES_DISPLAY_P3);
    wp_color_manager_v1_send_supported_primaries_named(r, WP_COLOR_MANAGER_V1_PRIMARIES_BT2020);
    wp_color_manager_v1_send_done(r);
}
#endif /* CK_HAVE_TEST_COLOR_MGMT */

int ck_wayland_dmabuf_server_run(const char *sock_name, const char *sync_dir, const char *state_file)
{
    DmabufSrv srv;
    memset(&srv, 0, sizeof(srv));
    srv.sync_dir = sync_dir;
    srv.state_file = state_file;
    srv.dpy = wl_display_create();
    if (!srv.dpy) return 1;
    if (wl_display_add_socket(srv.dpy, sock_name) != 0) {
        wl_display_destroy(srv.dpy);
        return 1;
    }

    wl_global_create(srv.dpy, &wl_compositor_interface, 4, &srv, bind_comp);
    wl_global_create(srv.dpy, &wl_subcompositor_interface, 1, &srv, bind_subcomp);
    wl_display_init_shm(srv.dpy);
    wl_global_create(srv.dpy, &wl_output_interface, 4, &srv, bind_out);
    wl_global_create(srv.dpy, &xdg_wm_base_interface, 5, &srv, bind_wm);
    wl_global_create(srv.dpy, &wp_viewporter_interface, 1, &srv, bind_vpm);
    wl_global_create(srv.dpy, &wp_fifo_manager_v1_interface, 1, &srv, bind_fifo);
    wl_global_create(srv.dpy, &zwp_linux_dmabuf_v1_interface, 4, &srv, bind_dmabuf);
#ifdef CK_HAVE_TEST_COLOR_MGMT
    wl_global_create(srv.dpy, &wp_color_manager_v1_interface, 1, &srv, bind_cm);
#endif

    char ready_path[512];
    snprintf(ready_path, sizeof(ready_path), "%s/srv.ready", sync_dir);
    FILE *rf = fopen(ready_path, "w");
    if (rf) { fprintf(rf, "1\n"); fclose(rf); }

    char stop_path[512];
    snprintf(stop_path, sizeof(stop_path), "%s/srv.stop", sync_dir);

    struct wl_event_loop *loop = wl_display_get_event_loop(srv.dpy);
    for (int iter = 0; iter < 5000; ++iter) {
        wl_display_flush_clients(srv.dpy);
        wl_event_loop_dispatch(loop, 5);
        wl_display_flush_clients(srv.dpy);
        if (access(stop_path, F_OK) == 0) {
            for (int d = 0; d < 10; ++d) {
                wl_event_loop_dispatch(loop, 2);
                wl_display_flush_clients(srv.dpy);
            }
            break;
        }
    }
    write_state(&srv);
    wl_display_destroy(srv.dpy);
    return 0;
}
