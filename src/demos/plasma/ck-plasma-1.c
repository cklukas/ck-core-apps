/*
 * ck-plasma-1.c - Dual-runtime Motif plasma animation demo (Wayland & X11).
 *
 * On native Wayland (`XmWaylandIsActive(display)`):
 *   - Shares a refcounted `memfd` / POSIX shm ring (`MAP_SHARED`) across the
 *     forked CPU worker processes via `SCM_RIGHTS` so workers rasterize
 *     directly into `wl_shm_pool` buffer slots (`WL_SHM_FORMAT_XRGB8888`) with
 *     zero pipe/heap pixel copies.
 *   - Presents onto a desynchronized `<Xm/Wayland.h>` `wl_subsurface` with
 *     `wp_viewporter` native-DPI scaling (`dip * scale`) and `wp_fifo_v1`
 *     (`XmWaylandSetSurfaceFifo`) presentation barrier pacing.
 *   - Falls back cleanly to the X11 `Pixmap` path if subsurface setup fails.
 *
 * On X11 / XLibre / XWayland (`!XmWaylandIsActive(display)`):
 *   - Uses standard X11 `Pixmap` + `XPutImage` + `XCopyArea` presentation with
 *     zero Wayland assumptions.
 *
 * Both runtimes maintain `XmNiconPixmap` (`xdg-toplevel-icon-v1` on Wayland,
 * `WM_HINTS` `IconPixmapHint` on X11) and animate `CK_PLASMA_FRAME_ICON` while
 * minimized (`IconicState`).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <Xm/DrawingA.h>
#include <Xm/Protocols.h>
#include <Xm/Xm.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <Dt/Dt.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(CK_HAVE_WAYLAND_SUBSURFACE) && defined(__has_include)
#if __has_include(<Xm/Wayland.h>) && __has_include(<wayland-client.h>)
#include <Xm/Wayland.h>
#include <wayland-client.h>
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
#include "viewporter-client-protocol.h"
#endif
#define CK_PLASMA_ENABLE_WAYLAND 1
#endif
#endif

#include "../../shared/session_utils.h"
#include "plasma_renderer.h"

#define CK_PLASMA_TITLE              "Plasma Animation"
#define CK_PLASMA_MAX_FPS            30
#define CK_PLASMA_MAX_PENDING        3
#define CK_PLASMA_ICON_SIZE_FALLBACK 48
#define CK_PLASMA_SHM_SLOTS          6
#define CK_PLASMA_MAX_PHYS_DIM       4096

typedef enum {
    CK_PLASMA_FRAME_WINDOW = 0,
    CK_PLASMA_FRAME_ICON = 1
} CkPlasmaFrameType;

typedef struct {
    int generation;
    int frame_index;
    int width;
    int height;
    int type;
    int shm_pool_id;
    int shm_slot;
    size_t pool_bytes;
    size_t slot_offset;
} CkPlasmaTask;

typedef struct {
    int generation;
    int frame_index;
    int width;
    int height;
    int type;
    int shm_pool_id;
    int shm_slot;
    int data_size;
} CkPlasmaResultHeader;

typedef struct CkPlasmaApp CkPlasmaApp;

#ifdef CK_PLASMA_ENABLE_WAYLAND
typedef struct CkPlasmaShmPool CkPlasmaShmPool;

typedef struct {
    CkPlasmaShmPool *pool;
    struct wl_buffer *wl_buf;
    size_t offset;
    bool busy_worker;
    bool busy_queued;
    bool busy_compositor;
} CkPlasmaShmSlot;

struct CkPlasmaShmPool {
    CkPlasmaApp *owner;
    Display *dpy;
    int pool_id;
    int fd;
    unsigned char *map_base;
    size_t pool_bytes;
    size_t slot_bytes;
    int width;
    int height;
    int stride;
    int refs;
    bool retired;
    struct wl_shm_pool *wl_pool;
    CkPlasmaShmSlot slots[CK_PLASMA_SHM_SLOTS];
    CkPlasmaShmPool *next_retired;
};
#endif

typedef struct CkPlasmaFrame {
    int generation;
    int frame_index;
    int width;
    int height;
    int type;
    int shm_slot;
#ifdef CK_PLASMA_ENABLE_WAYLAND
    CkPlasmaShmPool *shm_pool;
#endif
    unsigned char *data;
    struct CkPlasmaFrame *next;
} CkPlasmaFrame;

typedef struct {
    pid_t pid;
    int sock_fd;
    int sent_pool_id;
    XtInputId input_id;
    bool has_input_id;
    bool busy;
} CkPlasmaWorker;

struct CkPlasmaApp {
    XtAppContext app_ctx;
    Widget toplevel;
    Widget drawing_area;
    Display *display;
    int screen;
    GC gc;

    Pixmap pixmap;
    int pixmap_w;
    int pixmap_h;

    Pixmap icon_pixmap;
    int icon_w;
    int icon_h;

    int target_w;
    int target_h;
    int render_w;
    int render_h;
    double render_scale;
    int iconified;
    int generation;

    int next_request_frame;
    int next_display_frame;
    int outstanding;
    int next_worker;

    int num_workers;
    CkPlasmaWorker *workers;
    CkPlasmaFrame *frames;
    int queued_frames;
    SessionData *session_data;
    char exec_path[PATH_MAX];

    bool wayland_runtime;
    bool wayland_subsurface_ok;
    bool wayland_fifo_ok;
    uint64_t presented_window_frames;
    uint64_t presented_shm_frames;
    uint64_t presented_icon_frames;
    int exit_after_frames;
    int test_resize_at_frame;
    const char *state_file_path;
    Atom state_atom;

#ifdef CK_PLASMA_ENABLE_WAYLAND
    struct wl_display *wl_dpy;
    struct wl_compositor *wl_comp;
    struct wl_subcompositor *wl_subcomp;
    struct wl_shm *wl_shm;
    struct wp_viewporter *wp_vp;

    struct wl_surface *parent_surf;
    struct wl_surface *wl_surf;
    struct wl_subsurface *wl_subsurf;
    struct wp_viewport *wl_viewport;
    bool parent_needs_commit;
    int sub_x;
    int sub_y;
    int sub_w;
    int sub_h;

    int next_pool_id;
    int fail_shm_after_pools;
    CkPlasmaShmPool *shm_pool;
    CkPlasmaShmPool *retired_pools;
#endif
};

static void ck_plasma_schedule_tasks(CkPlasmaApp *app);
static void ck_plasma_clear_frames(CkPlasmaApp *app);

static int read_full(int fd, void *buf, size_t len)
{
    unsigned char *dst = (unsigned char *)buf;
    size_t total = 0;
    while (total < len) {
        ssize_t got = read(fd, dst + total, len - total);
        if (got == 0) return 0;
        if (got < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        total += (size_t)got;
    }
    return 1;
}

static int write_full(int fd, const void *buf, size_t len)
{
    const unsigned char *src = (const unsigned char *)buf;
    size_t total = 0;
    while (total < len) {
        ssize_t sent = write(fd, src + total, len - total);
        if (sent < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        total += (size_t)sent;
    }
    return 1;
}

static int send_task_msg(int sock_fd, const CkPlasmaTask *task, int attach_fd)
{
    if (attach_fd < 0) {
        return write_full(sock_fd, task, sizeof(*task));
    }

    struct iovec iov;
    iov.iov_base = (void *)task;
    iov.iov_len = sizeof(*task);

    union {
        char buf[CMSG_SPACE(sizeof(int))];
        struct cmsghdr align;
    } ctrl;
    memset(&ctrl, 0, sizeof(ctrl));

    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctrl.buf;
    msg.msg_controllen = sizeof(ctrl.buf);

    struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cmsg), &attach_fd, sizeof(int));

    ssize_t sent;
    do {
        sent = sendmsg(sock_fd, &msg, 0);
    } while (sent < 0 && errno == EINTR);
    if (sent <= 0) return -1;

    if ((size_t)sent < sizeof(*task)) {
        return write_full(sock_fd,
                          (const unsigned char *)task + (size_t)sent,
                          sizeof(*task) - (size_t)sent);
    }
    return 1;
}

static int recv_task_msg(int sock_fd, CkPlasmaTask *task, int *out_fd)
{
    *out_fd = -1;

    struct iovec iov;
    iov.iov_base = task;
    iov.iov_len = sizeof(*task);

    union {
        char buf[CMSG_SPACE(sizeof(int))];
        struct cmsghdr align;
    } ctrl;
    memset(&ctrl, 0, sizeof(ctrl));

    struct msghdr msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = ctrl.buf;
    msg.msg_controllen = sizeof(ctrl.buf);

    ssize_t got;
    do {
#ifdef MSG_CMSG_CLOEXEC
        got = recvmsg(sock_fd, &msg, MSG_CMSG_CLOEXEC);
#else
        got = recvmsg(sock_fd, &msg, 0);
#endif
    } while (got < 0 && errno == EINTR);

    if (got == 0) return 0;
    if (got < 0) return -1;

    for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(&msg);
         cmsg != NULL;
         cmsg = CMSG_NXTHDR(&msg, cmsg)) {
        if (cmsg->cmsg_level == SOL_SOCKET &&
            cmsg->cmsg_type == SCM_RIGHTS &&
            cmsg->cmsg_len >= CMSG_LEN(sizeof(int))) {
            int fd = -1;
            memcpy(&fd, CMSG_DATA(cmsg), sizeof(int));
            if (fd >= 0) {
                int fl = fcntl(fd, F_GETFD);
                if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
                if (*out_fd >= 0) close(*out_fd);
                *out_fd = fd;
            }
        }
    }

    if ((size_t)got < sizeof(*task)) {
        int r = read_full(sock_fd,
                          (unsigned char *)task + (size_t)got,
                          sizeof(*task) - (size_t)got);
        if (r <= 0) {
            if (*out_fd >= 0) {
                close(*out_fd);
                *out_fd = -1;
            }
            return r;
        }
    }
    return 1;
}

static void worker_loop(int sock_fd)
{
    int cur_pool_id = 0;
    int cur_shm_fd = -1;
    unsigned char *cur_shm_map = NULL;
    size_t cur_shm_size = 0;

    unsigned char *scratch = NULL;
    size_t scratch_cap = 0;

    for (;;) {
        CkPlasmaTask task;
        int new_fd = -1;
        int status = recv_task_msg(sock_fd, &task, &new_fd);
        if (status <= 0) break;

        if (new_fd >= 0) {
            if (cur_shm_map) {
                munmap(cur_shm_map, cur_shm_size);
                cur_shm_map = NULL;
                cur_shm_size = 0;
            }
            if (cur_shm_fd >= 0) {
                close(cur_shm_fd);
            }
            cur_shm_fd = new_fd;
            cur_pool_id = 0;
            if (task.shm_pool_id > 0 && task.pool_bytes > 0) {
                void *mp = mmap(NULL, task.pool_bytes, PROT_READ | PROT_WRITE,
                                MAP_SHARED, cur_shm_fd, 0);
                if (mp != MAP_FAILED) {
                    cur_shm_map = (unsigned char *)mp;
                    cur_shm_size = task.pool_bytes;
                    cur_pool_id = task.shm_pool_id;
                } else {
                    close(cur_shm_fd);
                    cur_shm_fd = -1;
                }
            }
        }

        if (task.width <= 0 || task.height <= 0 ||
            task.width > CK_PLASMA_MAX_PHYS_DIM ||
            task.height > CK_PLASMA_MAX_PHYS_DIM) {
            continue;
        }

        size_t data_size = (size_t)task.width * (size_t)task.height * 4u;
        int sequence_id = task.frame_index / CK_PLASMA_RENDERER_TIME_STEPS;

        if (task.shm_pool_id > 0 &&
            task.shm_slot >= 0 &&
            task.shm_pool_id == cur_pool_id &&
            cur_shm_map != NULL &&
            task.slot_offset <= cur_shm_size &&
            data_size <= cur_shm_size - task.slot_offset) {
            /* Zero-copy direct render into shared wl_shm_pool slot */
            ck_plasma_render_frame(cur_shm_map + task.slot_offset,
                                   task.width, task.height,
                                   task.frame_index, sequence_id);

            CkPlasmaResultHeader header;
            memset(&header, 0, sizeof(header));
            header.generation = task.generation;
            header.frame_index = task.frame_index;
            header.width = task.width;
            header.height = task.height;
            header.type = task.type;
            header.shm_pool_id = task.shm_pool_id;
            header.shm_slot = task.shm_slot;
            header.data_size = 0;

            if (write_full(sock_fd, &header, sizeof(header)) <= 0) {
                break;
            }
            continue;
        }

        /* X11 / Icon / Fallback path: render into reusable worker buffer */
        if (data_size > scratch_cap) {
            unsigned char *nb = (unsigned char *)realloc(scratch, data_size);
            if (!nb) continue;
            scratch = nb;
            scratch_cap = data_size;
        }

        ck_plasma_render_frame(scratch, task.width, task.height,
                               task.frame_index, sequence_id);

        CkPlasmaResultHeader header;
        memset(&header, 0, sizeof(header));
        header.generation = task.generation;
        header.frame_index = task.frame_index;
        header.width = task.width;
        header.height = task.height;
        header.type = task.type;
        header.shm_pool_id = 0;
        header.shm_slot = -1;
        header.data_size = (int)data_size;

        if (write_full(sock_fd, &header, sizeof(header)) <= 0 ||
            write_full(sock_fd, scratch, data_size) <= 0) {
            break;
        }
    }

    if (cur_shm_map) munmap(cur_shm_map, cur_shm_size);
    if (cur_shm_fd >= 0) close(cur_shm_fd);
    free(scratch);
    _exit(0);
}

#ifdef CK_PLASMA_ENABLE_WAYLAND
static int ck_plasma_create_shm_fd(size_t size)
{
    int fd = -1;
#if defined(__linux__)
    fd = memfd_create("ck-plasma-shm", MFD_CLOEXEC);
#elif defined(SHM_ANON)
    fd = shm_open(SHM_ANON, O_RDWR | O_CREAT, 0600);
    if (fd >= 0) {
        int fl = fcntl(fd, F_GETFD);
        if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    }
#endif
    if (fd < 0) {
        char name[64];
        snprintf(name, sizeof(name), "/ck-plasma-%d-%u",
                 (int)getpid(), (unsigned int)rand());
        fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            shm_unlink(name);
            int fl = fcntl(fd, F_GETFD);
            if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
        }
    }
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static CkPlasmaShmPool *ck_plasma_find_pool_locked(CkPlasmaApp *app, int pool_id)
{
    if (!app || pool_id <= 0) return NULL;
    if (app->shm_pool && app->shm_pool->pool_id == pool_id) {
        return app->shm_pool;
    }
    for (CkPlasmaShmPool *p = app->retired_pools; p != NULL; p = p->next_retired) {
        if (p->pool_id == pool_id) return p;
    }
    return NULL;
}

static void ck_plasma_shm_pool_unref(CkPlasmaShmPool *pool)
{
    if (!pool) return;
    Display *dpy = pool->dpy;
    if (dpy) XmWaylandLock(dpy);

    pool->refs--;
    if (pool->refs > 0) {
        if (dpy) XmWaylandUnlock(dpy);
        return;
    }

    if (pool->owner) {
        CkPlasmaShmPool **pp = &pool->owner->retired_pools;
        while (*pp) {
            if (*pp == pool) {
                *pp = pool->next_retired;
                break;
            }
            pp = &(*pp)->next_retired;
        }
        pool->owner = NULL;
    }

    for (int i = 0; i < CK_PLASMA_SHM_SLOTS; ++i) {
        if (pool->slots[i].wl_buf) {
            wl_buffer_destroy(pool->slots[i].wl_buf);
            pool->slots[i].wl_buf = NULL;
        }
    }
    if (pool->wl_pool) {
        wl_shm_pool_destroy(pool->wl_pool);
        pool->wl_pool = NULL;
    }
    if (dpy) XmWaylandUnlock(dpy);

    if (pool->map_base) {
        munmap(pool->map_base, pool->pool_bytes);
        pool->map_base = NULL;
    }
    if (pool->fd >= 0) {
        close(pool->fd);
        pool->fd = -1;
    }
    free(pool);
}

static void on_plasma_wl_buffer_release(void *data, struct wl_buffer *wl_buf)
{
    (void)wl_buf;
    CkPlasmaShmSlot *slot = (CkPlasmaShmSlot *)data;
    if (!slot || !slot->pool) return;
    /* Invoked on wayland_server_thread with recursive srv->lock held */
    if (slot->busy_compositor) {
        slot->busy_compositor = false;
        ck_plasma_shm_pool_unref(slot->pool);
    }
}

static const struct wl_buffer_listener kPlasmaBufListener = {
    .release = on_plasma_wl_buffer_release
};

static bool ck_plasma_wayland_init(CkPlasmaApp *app)
{
    if (!app || !app->display || !app->drawing_area) return false;
    if (!XmWaylandIsActive(app->display)) return false;

    app->wayland_runtime = true;
    if (!XmWaylandGetDisplayHandles(app->display,
                                    &app->wl_dpy,
                                    &app->wl_comp,
                                    &app->wl_subcomp,
                                    &app->wl_shm,
                                    &app->wp_vp)) {
        return false;
    }
    if (!app->wl_dpy || !app->wl_comp || !app->wl_subcomp || !app->wl_shm) {
        return false;
    }

    struct wl_surface *top_surf = NULL;
    int sx = 0, sy = 0, sw = 0, sh = 0;
    double scale = 1.0;
    if (!XmWaylandGetWidgetSurface(app->drawing_area, &top_surf,
                                   &sx, &sy, &sw, &sh, &scale) || !top_surf) {
        return false;
    }

    XmWaylandLock(app->display);
    app->wl_surf = wl_compositor_create_surface(app->wl_comp);
    if (!app->wl_surf) {
        XmWaylandUnlock(app->display);
        return false;
    }

    app->wl_subsurf = wl_subcompositor_get_subsurface(app->wl_subcomp,
                                                      app->wl_surf,
                                                      top_surf);
    if (!app->wl_subsurf) {
        wl_surface_destroy(app->wl_surf);
        app->wl_surf = NULL;
        XmWaylandUnlock(app->display);
        return false;
    }

    app->parent_surf = top_surf;
    wl_subsurface_set_desync(app->wl_subsurf);
    wl_subsurface_place_above(app->wl_subsurf, top_surf);
    wl_subsurface_set_position(app->wl_subsurf, sx, sy);

    struct wl_region *empty_reg = wl_compositor_create_region(app->wl_comp);
    if (empty_reg) {
        wl_surface_set_input_region(app->wl_surf, empty_reg);
        wl_region_destroy(empty_reg);
    }

#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (app->wp_vp) {
        app->wl_viewport = wp_viewporter_get_viewport(app->wp_vp, app->wl_surf);
        if (app->wl_viewport && sw > 0 && sh > 0) {
            wp_viewport_set_destination(app->wl_viewport, sw, sh);
        }
    }
#endif

    app->sub_x = sx;
    app->sub_y = sy;
    app->sub_w = sw > 0 ? sw : app->target_w;
    app->sub_h = sh > 0 ? sh : app->target_h;
    app->parent_needs_commit = true;
    app->wayland_subsurface_ok = true;

    if (scale < 1.0) scale = 1.0;
    if (scale > 4.0) scale = 4.0;
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    app->render_scale = app->wl_viewport ? scale : 1.0;
#else
    app->render_scale = 1.0;
#endif
    app->render_w = (int)lround((double)app->sub_w * app->render_scale);
    app->render_h = (int)lround((double)app->sub_h * app->render_scale);
    if (app->render_w < 1) app->render_w = 1;
    if (app->render_h < 1) app->render_h = 1;
    if (app->render_w > CK_PLASMA_MAX_PHYS_DIM) app->render_w = CK_PLASMA_MAX_PHYS_DIM;
    if (app->render_h > CK_PLASMA_MAX_PHYS_DIM) app->render_h = CK_PLASMA_MAX_PHYS_DIM;

    wl_display_flush(app->wl_dpy);
    XmWaylandUnlock(app->display);
    return true;
}

static void ck_plasma_wayland_sync_geometry(CkPlasmaApp *app)
{
    if (!app || !app->wayland_subsurface_ok || !app->drawing_area) return;

    struct wl_surface *top_surf = NULL;
    int sx = 0, sy = 0, sw = 0, sh = 0;
    double scale = 1.0;
    if (!XmWaylandGetWidgetSurface(app->drawing_area, &top_surf,
                                   &sx, &sy, &sw, &sh, &scale) || !top_surf) {
        return;
    }

    if (sw <= 0) sw = app->target_w;
    if (sh <= 0) sh = app->target_h;
    if (scale < 1.0) scale = 1.0;
    if (scale > 4.0) scale = 4.0;
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    double eff_scale = app->wl_viewport ? scale : 1.0;
#else
    double eff_scale = 1.0;
#endif

    int phys_w = (int)lround((double)sw * eff_scale);
    int phys_h = (int)lround((double)sh * eff_scale);
    if (phys_w < 1) phys_w = 1;
    if (phys_h < 1) phys_h = 1;
    if (phys_w > CK_PLASMA_MAX_PHYS_DIM) phys_w = CK_PLASMA_MAX_PHYS_DIM;
    if (phys_h > CK_PLASMA_MAX_PHYS_DIM) phys_h = CK_PLASMA_MAX_PHYS_DIM;

    if (sx != app->sub_x || sy != app->sub_y || sw != app->sub_w || sh != app->sub_h) {
        XmWaylandLock(app->display);
        if (sx != app->sub_x || sy != app->sub_y) {
            wl_subsurface_set_position(app->wl_subsurf, sx, sy);
            app->parent_needs_commit = true;
        }
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
        if (app->wl_viewport && sw > 0 && sh > 0) {
            wp_viewport_set_destination(app->wl_viewport, sw, sh);
        }
#endif
        app->sub_x = sx;
        app->sub_y = sy;
        app->sub_w = sw;
        app->sub_h = sh;
        XmWaylandUnlock(app->display);
    }

    app->target_w = sw;
    app->target_h = sh;
    if (phys_w != app->render_w || phys_h != app->render_h ||
        fabs(eff_scale - app->render_scale) > 0.01) {
        app->render_w = phys_w;
        app->render_h = phys_h;
        app->render_scale = eff_scale;
        if (!app->iconified) {
            app->generation++;
            app->next_request_frame = 0;
            app->next_display_frame = 0;
            ck_plasma_clear_frames(app);
        }
    }
}

static CkPlasmaShmPool *ck_plasma_ensure_shm_pool(CkPlasmaApp *app, int width, int height)
{
    if (!app || !app->wayland_subsurface_ok || width <= 0 || height <= 0) return NULL;
    XmWaylandLock(app->display);
    if (app->shm_pool &&
        app->shm_pool->width == width &&
        app->shm_pool->height == height &&
        !app->shm_pool->retired) {
        CkPlasmaShmPool *cur = app->shm_pool;
        XmWaylandUnlock(app->display);
        return cur;
    }
    if (app->fail_shm_after_pools >= 0 &&
        app->next_pool_id >= app->fail_shm_after_pools) {
        XmWaylandUnlock(app->display);
        return NULL;
    }
    XmWaylandUnlock(app->display);

    size_t stride = (size_t)width * 4u;
    size_t slot_bytes = (stride * (size_t)height + 4095u) & ~4095u;
    size_t pool_bytes = slot_bytes * CK_PLASMA_SHM_SLOTS;
    if (pool_bytes == 0 || pool_bytes > (size_t)INT_MAX) {
        return NULL;
    }

    int fd = ck_plasma_create_shm_fd(pool_bytes);
    if (fd < 0) return NULL;

    void *mp = mmap(NULL, pool_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mp == MAP_FAILED) {
        close(fd);
        return NULL;
    }

    CkPlasmaShmPool *pool = (CkPlasmaShmPool *)calloc(1, sizeof(CkPlasmaShmPool));
    if (!pool) {
        munmap(mp, pool_bytes);
        close(fd);
        return NULL;
    }

    pool->owner = app;
    pool->dpy = app->display;
    pool->pool_id = ++app->next_pool_id;
    pool->fd = fd;
    pool->map_base = (unsigned char *)mp;
    pool->pool_bytes = pool_bytes;
    pool->slot_bytes = slot_bytes;
    pool->width = width;
    pool->height = height;
    pool->stride = (int)stride;
    pool->refs = 1;

    XmWaylandLock(app->display);
    pool->wl_pool = wl_shm_create_pool(app->wl_shm, fd, (int32_t)pool_bytes);
    if (!pool->wl_pool) {
        XmWaylandUnlock(app->display);
        munmap(mp, pool_bytes);
        close(fd);
        free(pool);
        return NULL;
    }

    bool ok = true;
    for (int i = 0; i < CK_PLASMA_SHM_SLOTS; ++i) {
        pool->slots[i].pool = pool;
        pool->slots[i].offset = (size_t)i * slot_bytes;
        pool->slots[i].wl_buf = wl_shm_pool_create_buffer(
            pool->wl_pool,
            (int32_t)pool->slots[i].offset,
            width,
            height,
            (int32_t)stride,
            WL_SHM_FORMAT_XRGB8888);
        if (!pool->slots[i].wl_buf) {
            ok = false;
            break;
        }
        wl_buffer_add_listener(pool->slots[i].wl_buf, &kPlasmaBufListener, &pool->slots[i]);
    }
    if (!ok) {
        XmWaylandUnlock(app->display);
        ck_plasma_shm_pool_unref(pool);
        return NULL;
    }

    if (app->shm_pool) {
        CkPlasmaShmPool *old = app->shm_pool;
        old->retired = true;
        old->next_retired = app->retired_pools;
        app->retired_pools = old;
        app->shm_pool = NULL;
        ck_plasma_shm_pool_unref(old);
    }
    app->shm_pool = pool;
    XmWaylandUnlock(app->display);
    return pool;
}

static int ck_plasma_acquire_shm_slot(CkPlasmaShmPool *pool)
{
    if (!pool || !pool->dpy) return -1;
    XmWaylandLock(pool->dpy);
    if (pool->retired) {
        XmWaylandUnlock(pool->dpy);
        return -1;
    }
    for (int i = 0; i < CK_PLASMA_SHM_SLOTS; ++i) {
        CkPlasmaShmSlot *s = &pool->slots[i];
        if (!s->busy_worker && !s->busy_queued && !s->busy_compositor) {
            s->busy_worker = true;
            pool->refs++;
            XmWaylandUnlock(pool->dpy);
            return i;
        }
    }
    XmWaylandUnlock(pool->dpy);
    return -1;
}

static void ck_plasma_wayland_present_slot(CkPlasmaApp *app, CkPlasmaShmPool *pool, int slot_idx)
{
    if (!app || !pool || slot_idx < 0 || slot_idx >= CK_PLASMA_SHM_SLOTS) return;
    CkPlasmaShmSlot *slot = &pool->slots[slot_idx];
    if (!app->wayland_subsurface_ok || !app->wl_surf || !slot->wl_buf) {
        if (pool->dpy) XmWaylandLock(pool->dpy);
        if (slot->busy_queued) {
            slot->busy_queued = false;
            ck_plasma_shm_pool_unref(pool);
        }
        if (pool->dpy) XmWaylandUnlock(pool->dpy);
        return;
    }

    XmWaylandLock(app->display);
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (app->wl_viewport && app->sub_w > 0 && app->sub_h > 0) {
        wp_viewport_set_destination(app->wl_viewport, app->sub_w, app->sub_h);
    }
#endif
    if (XmWaylandSetSurfaceFifo(app->display, app->wl_surf, True, True)) {
        app->wayland_fifo_ok = true;
    }

    if (slot->busy_compositor) {
        if (slot->busy_queued) {
            slot->busy_queued = false;
            ck_plasma_shm_pool_unref(pool);
        }
    } else {
        slot->busy_compositor = true;
        if (slot->busy_queued) {
            slot->busy_queued = false;
        } else {
            pool->refs++;
        }
    }

    struct wl_region *opaque = wl_compositor_create_region(app->wl_comp);
    if (opaque) {
        wl_region_add(opaque, 0, 0, app->sub_w > 0 ? app->sub_w : pool->width,
                      app->sub_h > 0 ? app->sub_h : pool->height);
        wl_surface_set_opaque_region(app->wl_surf, opaque);
        wl_region_destroy(opaque);
    }

    wl_surface_attach(app->wl_surf, slot->wl_buf, 0, 0);
    wl_surface_damage_buffer(app->wl_surf, 0, 0, pool->width, pool->height);
    wl_surface_commit(app->wl_surf);

    if (app->parent_needs_commit && app->parent_surf) {
        wl_surface_commit(app->parent_surf);
        app->parent_needs_commit = false;
    }
    wl_display_flush(app->wl_dpy);
    XmWaylandUnlock(app->display);

    app->presented_window_frames++;
    app->presented_shm_frames++;
}

static void ck_plasma_wayland_hide_subsurface(CkPlasmaApp *app)
{
    if (!app || !app->wayland_subsurface_ok || !app->wl_surf) return;
    XmWaylandLock(app->display);
    wl_surface_attach(app->wl_surf, NULL, 0, 0);
    wl_surface_commit(app->wl_surf);
    if (app->parent_surf) {
        wl_surface_commit(app->parent_surf);
    }
    app->parent_needs_commit = true;
    wl_display_flush(app->wl_dpy);
    XmWaylandUnlock(app->display);
}

static void ck_plasma_wayland_cleanup(CkPlasmaApp *app)
{
    if (!app || !app->wayland_subsurface_ok) return;
    XmWaylandLock(app->display);
    if (app->wl_surf) {
        XmWaylandReleaseSurfaceExtensions(app->display, app->wl_surf);
    }
#ifdef CK_HAVE_WAYLAND_VIEWPORTER
    if (app->wl_viewport) {
        wp_viewport_destroy(app->wl_viewport);
        app->wl_viewport = NULL;
    }
#endif
    if (app->wl_subsurf) {
        wl_subsurface_destroy(app->wl_subsurf);
        app->wl_subsurf = NULL;
    }
    if (app->wl_surf) {
        wl_surface_destroy(app->wl_surf);
        app->wl_surf = NULL;
    }
    if (app->parent_surf) {
        wl_surface_commit(app->parent_surf);
        app->parent_surf = NULL;
    }
    wl_display_flush(app->wl_dpy);

    if (app->shm_pool) {
        CkPlasmaShmPool *old = app->shm_pool;
        old->retired = true;
        old->owner = NULL;
        app->shm_pool = NULL;
        /* Drop active pool ref; any residual busy refs will free on release */
        ck_plasma_shm_pool_unref(old);
    }
    for (CkPlasmaShmPool *p = app->retired_pools; p != NULL; p = p->next_retired) {
        p->owner = NULL;
    }
    app->retired_pools = NULL;
    app->wayland_subsurface_ok = false;
    XmWaylandUnlock(app->display);
}
#endif /* CK_PLASMA_ENABLE_WAYLAND */

static void ck_plasma_publish_state(CkPlasmaApp *app)
{
    if (!app || !app->display || !app->toplevel || !XtIsRealized(app->toplevel)) return;
    Window win = XtWindow(app->toplevel);
    if (!win) return;
    if (app->state_atom == None) {
        app->state_atom = XInternAtom(app->display, "_CK_PLASMA_STATE", False);
    }
    if (app->state_atom == None) return;

    const char *presenter = app->wayland_subsurface_ok ? "wayland-subsurface-shm" : "x11";
    int phys_w = app->wayland_subsurface_ok ? app->render_w : app->pixmap_w;
    int phys_h = app->wayland_subsurface_ok ? app->render_h : app->pixmap_h;
    double scale = app->wayland_subsurface_ok ? app->render_scale : 1.0;

    char buf[320];
    int len = snprintf(
        buf, sizeof(buf),
        "{\"presenter\":\"%s\",\"wayland_runtime\":%d,\"shm_zero_copy\":%d,"
        "\"fifo\":%d,\"window_frames\":%llu,\"shm_frames\":%llu,\"icon_frames\":%llu,"
        "\"dip_w\":%d,\"dip_h\":%d,\"phys_w\":%d,\"phys_h\":%d,\"scale\":%.2f}",
        presenter,
        app->wayland_runtime ? 1 : 0,
        (app->wayland_subsurface_ok && app->presented_shm_frames > 0) ? 1 : 0,
        app->wayland_fifo_ok ? 1 : 0,
        (unsigned long long)app->presented_window_frames,
        (unsigned long long)app->presented_shm_frames,
        (unsigned long long)app->presented_icon_frames,
        app->target_w, app->target_h,
        phys_w, phys_h, scale);
    if (len > 0) {
        XChangeProperty(app->display, win, app->state_atom, XA_STRING, 8,
                        PropModeReplace, (const unsigned char *)buf, len);
        XFlush(app->display);
        if (app->state_file_path && app->state_file_path[0]) {
            FILE *sf = fopen(app->state_file_path, "w");
            if (sf) {
                fprintf(sf, "%s\n", buf);
                fclose(sf);
            }
        }
    }
}

static int ck_plasma_window_is_iconified(const CkPlasmaApp *app)
{
    if (!app || !app->toplevel || !XtIsRealized(app->toplevel)) return 0;
    Display *display = XtDisplay(app->toplevel);
    if (!display) return 0;
    Window window = XtWindow(app->toplevel);
    if (!window) return 0;

    Atom prop = XInternAtom(display, "WM_STATE", True);
    if (prop == None) return 0;

    Atom actual;
    int format;
    unsigned long nitems;
    unsigned long bytes_after;
    unsigned char *data = NULL;

    int status = XGetWindowProperty(display, window, prop, 0, 2, False,
                                    AnyPropertyType, &actual,
                                    &format, &nitems, &bytes_after, &data);
    if (status != Success || !data) return 0;

    long state = -1;
    if (nitems >= 1 && format == 32) {
        long *longs = (long *)data;
        state = longs[0];
    }
    XFree(data);
    return (state == IconicState);
}

static void ck_plasma_update_wm_icon_pixmap(CkPlasmaApp *app)
{
    if (!app || !app->display || !app->toplevel || !XtIsRealized(app->toplevel)) return;
    Window window = XtWindow(app->toplevel);
    if (!window) return;

    XWMHints *hints = XGetWMHints(app->display, window);
    XWMHints local;
    if (hints) {
        local = *hints;
        XFree(hints);
    } else {
        memset(&local, 0, sizeof(local));
    }
    local.flags |= IconPixmapHint;
    local.icon_pixmap = app->icon_pixmap;
    XSetWMHints(app->display, window, &local);
}

static void ck_plasma_apply_icon_buffer(CkPlasmaApp *app, unsigned char *buf, int w, int h)
{
    if (!app || !buf || w <= 0 || h <= 0) {
        free(buf);
        return;
    }
    Pixmap old_icon = app->icon_pixmap;
    Pixmap icon_pix = XCreatePixmap(app->display,
                                    RootWindow(app->display, app->screen),
                                    (unsigned int)w,
                                    (unsigned int)h,
                                    DefaultDepth(app->display, app->screen));
    if (icon_pix != None) {
        XImage *image = XCreateImage(app->display,
                                     DefaultVisual(app->display, app->screen),
                                     DefaultDepth(app->display, app->screen),
                                     ZPixmap, 0,
                                     (char *)buf,
                                     (unsigned int)w,
                                     (unsigned int)h,
                                     32, 0);
        if (image) {
            XPutImage(app->display, icon_pix, app->gc, image, 0, 0, 0, 0,
                      (unsigned int)w, (unsigned int)h);
            XDestroyImage(image);
            app->icon_pixmap = icon_pix;
            XtVaSetValues(app->toplevel, XmNiconPixmap, app->icon_pixmap, NULL);
            ck_plasma_update_wm_icon_pixmap(app);
            if (old_icon != None) {
                XFreePixmap(app->display, old_icon);
            }
            app->presented_icon_frames++;
            return;
        }
        XFreePixmap(app->display, icon_pix);
    }
    free(buf);
}

static void ck_plasma_present_pixmap(CkPlasmaApp *app)
{
    if (!app || !app->display || !app->drawing_area || !XtIsRealized(app->drawing_area)) return;
    if (app->wayland_subsurface_ok) return;
    if (app->pixmap == None || app->pixmap_w <= 0 || app->pixmap_h <= 0) return;
    Window win = XtWindow(app->drawing_area);
    if (!win) return;

    XCopyArea(app->display, app->pixmap, win, app->gc,
              0, 0, (unsigned int)app->pixmap_w, (unsigned int)app->pixmap_h, 0, 0);
}

static void ck_plasma_release_frame(CkPlasmaFrame *frame)
{
    if (!frame) return;
#ifdef CK_PLASMA_ENABLE_WAYLAND
    if (frame->shm_pool && frame->shm_slot >= 0 && frame->shm_slot < CK_PLASMA_SHM_SLOTS) {
        Display *dpy = frame->shm_pool->dpy;
        if (dpy) XmWaylandLock(dpy);
        CkPlasmaShmSlot *s = &frame->shm_pool->slots[frame->shm_slot];
        if (s->busy_queued) {
            s->busy_queued = false;
            ck_plasma_shm_pool_unref(frame->shm_pool);
        }
        if (dpy) XmWaylandUnlock(dpy);
    }
#endif
    free(frame->data);
    free(frame);
}

static void ck_plasma_store_frame_sorted(CkPlasmaApp *app, CkPlasmaFrame *frame)
{
    if (!app || !frame) return;
    CkPlasmaFrame **cursor = &app->frames;
    while (*cursor && (*cursor)->frame_index < frame->frame_index) {
        cursor = &(*cursor)->next;
    }
    frame->next = *cursor;
    *cursor = frame;
    app->queued_frames++;
}

static CkPlasmaFrame *ck_plasma_pop_oldest_frame(CkPlasmaApp *app)
{
    if (!app || !app->frames) return NULL;
    CkPlasmaFrame *out = app->frames;
    app->frames = out->next;
    out->next = NULL;
    if (app->queued_frames > 0) {
        app->queued_frames--;
    }
    return out;
}

static void ck_plasma_clear_frames(CkPlasmaApp *app)
{
    if (!app) return;
    CkPlasmaFrame *frame = app->frames;
    while (frame) {
        CkPlasmaFrame *next = frame->next;
        ck_plasma_release_frame(frame);
        frame = next;
    }
    app->frames = NULL;
    app->queued_frames = 0;
}

static void ck_plasma_consume_frame(CkPlasmaApp *app, CkPlasmaFrame *frame)
{
    if (!app || !frame) return;

    if (frame->type == CK_PLASMA_FRAME_ICON) {
        unsigned char *buf = frame->data;
        frame->data = NULL;
        ck_plasma_apply_icon_buffer(app, buf, frame->width, frame->height);
        ck_plasma_release_frame(frame);
    } else {
#ifdef CK_PLASMA_ENABLE_WAYLAND
        if (frame->shm_pool && frame->shm_slot >= 0) {
            ck_plasma_wayland_present_slot(app, frame->shm_pool, frame->shm_slot);
            frame->shm_pool = NULL;
            frame->shm_slot = -1;
            ck_plasma_release_frame(frame);
            goto post_present;
        }
#endif
        if (app->pixmap != None) {
            XFreePixmap(app->display, app->pixmap);
            app->pixmap = None;
        }
        app->pixmap_w = frame->width;
        app->pixmap_h = frame->height;
        Pixmap pix = XCreatePixmap(app->display,
                                   RootWindow(app->display, app->screen),
                                   (unsigned int)frame->width,
                                   (unsigned int)frame->height,
                                   DefaultDepth(app->display, app->screen));
        if (pix != None) {
            unsigned char *buf = frame->data;
            frame->data = NULL;
            XImage *image = XCreateImage(app->display,
                                         DefaultVisual(app->display, app->screen),
                                         DefaultDepth(app->display, app->screen),
                                         ZPixmap, 0,
                                         (char *)buf,
                                         (unsigned int)frame->width,
                                         (unsigned int)frame->height,
                                         32, 0);
            if (image) {
                XPutImage(app->display, pix, app->gc, image, 0, 0, 0, 0,
                          (unsigned int)frame->width,
                          (unsigned int)frame->height);
                XDestroyImage(image);
                app->pixmap = pix;
                ck_plasma_present_pixmap(app);
                app->presented_window_frames++;
            } else {
                XFreePixmap(app->display, pix);
                free(buf);
            }
        }
        ck_plasma_release_frame(frame);
    }

#ifdef CK_PLASMA_ENABLE_WAYLAND
post_present:
#endif
    {
        uint64_t total_frames = app->presented_window_frames + app->presented_icon_frames;
        if (app->test_resize_at_frame > 0 &&
            total_frames == (uint64_t)app->test_resize_at_frame &&
            app->drawing_area) {
            app->test_resize_at_frame = 0;
            XtVaSetValues(app->toplevel, XmNwidth, 400, XmNheight, 300, NULL);
            XtVaSetValues(app->drawing_area, XmNwidth, 400, XmNheight, 300, NULL);
            XSync(app->display, False);
        }
        if (app->presented_window_frames == 1 || app->presented_icon_frames == 1 ||
            (total_frames % 5) == 0) {
            ck_plasma_publish_state(app);
        }
        if (app->exit_after_frames > 0 &&
            total_frames >= (uint64_t)app->exit_after_frames) {
            ck_plasma_publish_state(app);
            XSync(app->display, False);
            if (app->app_ctx) {
                XtAppSetExitFlag(app->app_ctx);
            }
        }
    }
}

static void ck_plasma_worker_input(XtPointer client_data, int *source, XtInputId *id)
{
    (void)id;
    CkPlasmaApp *app = (CkPlasmaApp *)client_data;
    if (!app) return;

    CkPlasmaResultHeader header;
    int status = read_full(*source, &header, sizeof(header));
    if (status <= 0) return;

    for (int i = 0; i < app->num_workers; ++i) {
        if (app->workers[i].sock_fd == *source) {
            app->workers[i].busy = false;
            break;
        }
    }
    if (app->outstanding > 0) {
        app->outstanding--;
    }

#ifdef CK_PLASMA_ENABLE_WAYLAND
    if (header.shm_pool_id > 0 && header.shm_slot >= 0 && header.shm_slot < CK_PLASMA_SHM_SLOTS) {
        XmWaylandLock(app->display);
        CkPlasmaShmPool *pool = ck_plasma_find_pool_locked(app, header.shm_pool_id);
        if (!pool) {
            XmWaylandUnlock(app->display);
            ck_plasma_schedule_tasks(app);
            return;
        }
        CkPlasmaShmSlot *slot = &pool->slots[header.shm_slot];
        slot->busy_worker = false;
        if (header.generation != app->generation || pool->retired) {
            ck_plasma_shm_pool_unref(pool);
            XmWaylandUnlock(app->display);
            ck_plasma_schedule_tasks(app);
            return;
        }
        CkPlasmaFrame *frame = (CkPlasmaFrame *)calloc(1, sizeof(CkPlasmaFrame));
        if (!frame) {
            ck_plasma_shm_pool_unref(pool);
            XmWaylandUnlock(app->display);
            return;
        }
        slot->busy_queued = true;
        XmWaylandUnlock(app->display);

        frame->generation = header.generation;
        frame->frame_index = header.frame_index;
        frame->width = header.width;
        frame->height = header.height;
        frame->type = header.type;
        frame->shm_pool = pool;
        frame->shm_slot = header.shm_slot;
        ck_plasma_store_frame_sorted(app, frame);
        ck_plasma_schedule_tasks(app);
        return;
    }
#endif

    size_t expected_size = (size_t)header.width * (size_t)header.height * 4u;
    if (header.data_size <= 0 || (size_t)header.data_size != expected_size) {
        return;
    }

    unsigned char *data = (unsigned char *)malloc((size_t)header.data_size);
    if (!data) return;

    if (read_full(*source, data, (size_t)header.data_size) <= 0) {
        free(data);
        return;
    }

    if (header.generation != app->generation) {
        free(data);
        ck_plasma_schedule_tasks(app);
        return;
    }

    CkPlasmaFrame *frame = (CkPlasmaFrame *)calloc(1, sizeof(CkPlasmaFrame));
    if (!frame) {
        free(data);
        return;
    }
    frame->generation = header.generation;
    frame->frame_index = header.frame_index;
    frame->width = header.width;
    frame->height = header.height;
    frame->type = header.type;
    frame->shm_slot = -1;
    frame->data = data;
    ck_plasma_store_frame_sorted(app, frame);
    ck_plasma_schedule_tasks(app);
}

static void ck_plasma_schedule_tasks(CkPlasmaApp *app)
{
    if (!app || app->num_workers <= 0) return;

    int req_w = app->iconified ? app->icon_w : (app->wayland_subsurface_ok ? app->render_w : app->target_w);
    int req_h = app->iconified ? app->icon_h : (app->wayland_subsurface_ok ? app->render_h : app->target_h);
    if (req_w <= 0 || req_h <= 0) return;

    int max_outstanding = CK_PLASMA_MAX_FPS;
    if (max_outstanding <= 0) max_outstanding = 1;
    if (app->num_workers > 0 && max_outstanding > app->num_workers) {
        max_outstanding = app->num_workers;
    }
    int max_pending = CK_PLASMA_MAX_PENDING;
    if (max_pending <= 0) max_pending = 1;

    while (app->outstanding < max_outstanding &&
           app->outstanding + app->queued_frames < max_pending) {
        CkPlasmaWorker *worker = NULL;
        int chosen_idx = -1;
        for (int off = 0; off < app->num_workers; ++off) {
            int idx = (app->next_worker + off) % app->num_workers;
            if (!app->workers[idx].busy && app->workers[idx].sock_fd >= 0) {
                worker = &app->workers[idx];
                chosen_idx = idx;
                break;
            }
        }
        if (!worker) break;

        CkPlasmaTask task;
        memset(&task, 0, sizeof(task));
        task.generation = app->generation;
        task.frame_index = app->next_request_frame;
        task.width = req_w;
        task.height = req_h;
        task.type = app->iconified ? CK_PLASMA_FRAME_ICON : CK_PLASMA_FRAME_WINDOW;
        task.shm_pool_id = 0;
        task.shm_slot = -1;

        int attach_fd = -1;

#ifdef CK_PLASMA_ENABLE_WAYLAND
        CkPlasmaShmPool *pool = NULL;
        int slot_idx = -1;
        if (!app->iconified && app->wayland_subsurface_ok) {
            pool = ck_plasma_ensure_shm_pool(app, req_w, req_h);
            if (pool) {
                slot_idx = ck_plasma_acquire_shm_slot(pool);
                if (slot_idx < 0) {
                    /* All zero-copy shm slots are currently in use; wait for next release/frame */
                    break;
                }
                task.shm_pool_id = pool->pool_id;
                task.shm_slot = slot_idx;
                task.pool_bytes = pool->pool_bytes;
                task.slot_offset = pool->slots[slot_idx].offset;
                if (worker->sent_pool_id != pool->pool_id) {
                    attach_fd = pool->fd;
                }
            } else {
                /* Pool allocation failed (e.g. /dev/shm or VM quota): unmap the Wayland
                 * subsurface so it does not occlude drawing_area and fall back cleanly
                 * to the X11 Pixmap presenter at logical DIP dimensions. */
                ck_plasma_wayland_cleanup(app);
                app->render_scale = 1.0;
                app->render_w = app->target_w;
                app->render_h = app->target_h;
                req_w = app->target_w;
                req_h = app->target_h;
                if (req_w <= 0 || req_h <= 0) break;
                app->generation++;
                app->next_request_frame = 0;
                app->next_display_frame = 0;
                ck_plasma_clear_frames(app);
                task.generation = app->generation;
                task.frame_index = 0;
                task.width = req_w;
                task.height = req_h;
            }
        }
#endif

        if (send_task_msg(worker->sock_fd, &task, attach_fd) <= 0) {
#ifdef CK_PLASMA_ENABLE_WAYLAND
            if (pool && slot_idx >= 0) {
                if (pool->dpy) XmWaylandLock(pool->dpy);
                pool->slots[slot_idx].busy_worker = false;
                ck_plasma_shm_pool_unref(pool);
                if (pool->dpy) XmWaylandUnlock(pool->dpy);
            }
#endif
            return;
        }
        worker->busy = true;
        if (attach_fd >= 0) {
            worker->sent_pool_id = task.shm_pool_id;
        }
        app->outstanding++;
        app->next_request_frame++;
        app->next_worker = (chosen_idx + 1) % app->num_workers;
    }
}

static void ck_plasma_timer_cb(XtPointer client_data, XtIntervalId *id)
{
    (void)id;
    CkPlasmaApp *app = (CkPlasmaApp *)client_data;
    if (!app) return;

    int now_iconified = ck_plasma_window_is_iconified(app);
    if (now_iconified != app->iconified) {
        app->iconified = now_iconified;
        app->generation++;
        app->next_request_frame = 0;
        app->next_display_frame = 0;
        ck_plasma_clear_frames(app);
        if (app->iconified) {
#ifdef CK_PLASMA_ENABLE_WAYLAND
            ck_plasma_wayland_hide_subsurface(app);
#endif
            app->target_w = app->icon_w;
            app->target_h = app->icon_h;
        }
    }

    if (app->iconified) {
        app->target_w = app->icon_w;
        app->target_h = app->icon_h;
    } else if (app->wayland_subsurface_ok) {
#ifdef CK_PLASMA_ENABLE_WAYLAND
        ck_plasma_wayland_sync_geometry(app);
#endif
    } else if (app->drawing_area) {
        Dimension width = 0;
        Dimension height = 0;
        XtVaGetValues(app->drawing_area, XmNwidth, &width, XmNheight, &height, NULL);
        int new_w = (int)width;
        int new_h = (int)height;
        if (new_w > 0 && new_h > 0 &&
            (new_w != app->target_w || new_h != app->target_h)) {
            app->target_w = new_w;
            app->target_h = new_h;
            app->render_w = new_w;
            app->render_h = new_h;
            app->generation++;
            app->next_request_frame = 0;
            app->next_display_frame = 0;
            ck_plasma_clear_frames(app);
        }
    }

    CkPlasmaFrame *frame = app->frames;
    if (frame) {
        if (frame->frame_index > app->next_display_frame) {
            app->next_display_frame = frame->frame_index;
        }
        frame = ck_plasma_pop_oldest_frame(app);
        if (frame) {
            ck_plasma_consume_frame(app, frame);
            app->next_display_frame++;
        }
    }

    if (app->app_ctx && !XtAppGetExitFlag(app->app_ctx)) {
        ck_plasma_schedule_tasks(app);
        XtAppAddTimeOut(app->app_ctx, 1000 / CK_PLASMA_MAX_FPS, ck_plasma_timer_cb, app);
    }
}

static void ck_plasma_expose_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    CkPlasmaApp *app = (CkPlasmaApp *)client_data;
    ck_plasma_present_pixmap(app);
}

static void ck_plasma_resize_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    CkPlasmaApp *app = (CkPlasmaApp *)client_data;
    if (!app || !w) return;

#ifdef CK_PLASMA_ENABLE_WAYLAND
    if (app->wayland_subsurface_ok) {
        ck_plasma_wayland_sync_geometry(app);
        return;
    }
#endif

    Dimension width = 0;
    Dimension height = 0;
    XtVaGetValues(w, XmNwidth, &width, XmNheight, &height, NULL);

    int new_w = (int)width;
    int new_h = (int)height;
    if (new_w <= 0 || new_h <= 0) return;

    if (new_w != app->target_w || new_h != app->target_h) {
        app->target_w = new_w;
        app->target_h = new_h;
        app->render_w = new_w;
        app->render_h = new_h;
        if (!app->iconified) {
            app->generation++;
            app->next_request_frame = 0;
            app->next_display_frame = 0;
            ck_plasma_clear_frames(app);
        }
    }
}

static void ck_plasma_wm_delete_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)w;
    (void)call_data;
    CkPlasmaApp *app = (CkPlasmaApp *)client_data;
    if (!app) return;
    if (app->app_ctx) {
        XtAppSetExitFlag(app->app_ctx);
    }
}

static void ck_plasma_session_save_cb(Widget w, XtPointer client_data, XtPointer call_data)
{
    (void)call_data;
    CkPlasmaApp *app = (CkPlasmaApp *)client_data;
    if (!app || !app->session_data) return;
    session_capture_geometry(w, app->session_data, "x", "y", "w", "h");
    const char *exec_path = app->exec_path[0] ? app->exec_path : NULL;
    session_save(w, app->session_data, exec_path);
}

static int ck_plasma_spawn_workers(CkPlasmaApp *app)
{
    int workers = (int)sysconf(_SC_NPROCESSORS_ONLN);
    if (workers <= 0) workers = 1;
    if (workers > 8) workers = 8;

    app->workers = (CkPlasmaWorker *)calloc((size_t)workers, sizeof(CkPlasmaWorker));
    if (!app->workers) return 0;
    for (int i = 0; i < workers; ++i) {
        app->workers[i].sock_fd = -1;
        app->workers[i].pid = -1;
    }

    app->num_workers = workers;

    for (int i = 0; i < workers; ++i) {
        int sv[2];
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) return 0;

        int fl = fcntl(sv[0], F_GETFD);
        if (fl >= 0) (void)fcntl(sv[0], F_SETFD, fl | FD_CLOEXEC);

        pid_t pid = fork();
        if (pid < 0) {
            close(sv[0]);
            close(sv[1]);
            return 0;
        }
        if (pid == 0) {
            close(sv[0]);
            for (int j = 0; j < i; ++j) {
                if (app->workers[j].sock_fd >= 0) {
                    close(app->workers[j].sock_fd);
                }
            }
            worker_loop(sv[1]);
        }

        close(sv[1]);
        app->workers[i].pid = pid;
        app->workers[i].sock_fd = sv[0];
        app->workers[i].sent_pool_id = 0;
        app->workers[i].input_id = XtAppAddInput(app->app_ctx, sv[0],
                                                 (XtPointer)XtInputReadMask,
                                                 ck_plasma_worker_input, app);
        app->workers[i].has_input_id = true;
    }
    return 1;
}

static void ck_plasma_shutdown(CkPlasmaApp *app)
{
    if (!app) return;
    for (int i = 0; i < app->num_workers; ++i) {
        if (app->workers[i].has_input_id) {
            XtRemoveInput(app->workers[i].input_id);
            app->workers[i].has_input_id = false;
        }
        if (app->workers[i].sock_fd >= 0) {
            close(app->workers[i].sock_fd);
            app->workers[i].sock_fd = -1;
        }
        if (app->workers[i].pid > 0) {
            (void)waitpid(app->workers[i].pid, NULL, 0);
            app->workers[i].pid = -1;
        }
    }
    free(app->workers);
    app->workers = NULL;
    app->num_workers = 0;

    ck_plasma_clear_frames(app);

#ifdef CK_PLASMA_ENABLE_WAYLAND
    ck_plasma_wayland_cleanup(app);
#endif

    if (app->pixmap != None && app->display) {
        XFreePixmap(app->display, app->pixmap);
        app->pixmap = None;
    }
    if (app->icon_pixmap != None && app->display) {
        XFreePixmap(app->display, app->icon_pixmap);
        app->icon_pixmap = None;
    }
    if (app->session_data) {
        session_data_free(app->session_data);
        app->session_data = NULL;
    }
}

static void ck_plasma_init_exec_path(CkPlasmaApp *app, const char *argv0)
{
    if (!app) return;

    ssize_t len = readlink("/proc/self/exe", app->exec_path, sizeof(app->exec_path) - 1);
    if (len > 0) {
        if (len >= (ssize_t)sizeof(app->exec_path)) {
            len = (ssize_t)sizeof(app->exec_path) - 1;
        }
        app->exec_path[len] = '\0';
        return;
    }

    if (!argv0 || !argv0[0]) {
        app->exec_path[0] = '\0';
        return;
    }

    if (argv0[0] == '/') {
        snprintf(app->exec_path, sizeof(app->exec_path), "%s", argv0);
        return;
    }

    if (strchr(argv0, '/')) {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd))) {
            int n = snprintf(app->exec_path, sizeof(app->exec_path), "%s/%s", cwd, argv0);
            if (n > 0 && (size_t)n < sizeof(app->exec_path)) {
                return;
            }
        }
    }

    snprintf(app->exec_path, sizeof(app->exec_path), "%s", argv0);
}

int main(int argc, char **argv)
{
    CkPlasmaApp app;
    memset(&app, 0, sizeof(app));
    char *session_id = session_parse_argument(&argc, argv);
    app.session_data = session_data_create(session_id);
    free(session_id);
    ck_plasma_init_exec_path(&app, argv[0]);
    app.icon_w = CK_PLASMA_ICON_SIZE_FALLBACK;
    app.icon_h = CK_PLASMA_ICON_SIZE_FALLBACK;
    app.render_scale = 1.0;
    app.generation = 1;

    const char *exit_env = getenv("CK_PLASMA_EXIT_AFTER_FRAMES");
    if (exit_env && exit_env[0]) {
        long v = strtol(exit_env, NULL, 10);
        if (v > 0 && v < INT_MAX) app.exit_after_frames = (int)v;
    }
    const char *resize_env = getenv("CK_PLASMA_TEST_RESIZE_AT_FRAME");
    if (resize_env && resize_env[0]) {
        long v = strtol(resize_env, NULL, 10);
        if (v > 0 && v < INT_MAX) app.test_resize_at_frame = (int)v;
    }
    app.state_file_path = getenv("CK_PLASMA_STATE_FILE");
#ifdef CK_PLASMA_ENABLE_WAYLAND
    app.fail_shm_after_pools = -1;
    const char *fail_shm_env = getenv("CK_PLASMA_FAIL_SHM_AFTER_POOLS");
    if (fail_shm_env && fail_shm_env[0]) {
        char *endp = NULL;
        long v = strtol(fail_shm_env, &endp, 10);
        if (endp != fail_shm_env && v >= 0 && v < INT_MAX) {
            app.fail_shm_after_pools = (int)v;
        }
    }
#endif

    app.toplevel = XtAppInitialize(&app.app_ctx, "CkPlasma",
                                   NULL, 0, &argc, argv, NULL, NULL, 0);
    if (!app.toplevel) {
        fprintf(stderr, "ck-plasma-1: XtAppInitialize failed\n");
        return 1;
    }

    {
        Display *display = XtDisplay(app.toplevel);
        XIconSize *sizes = NULL;
        int count = 0;
        int best_w = 0;
        int best_h = 0;
        if (XGetIconSizes(display,
                          RootWindow(display, DefaultScreen(display)),
                          &sizes, &count) && sizes && count > 0) {
            for (int i = 0; i < count; ++i) {
                int w = sizes[i].max_width > 0
                            ? sizes[i].max_width : sizes[i].min_width;
                int h = sizes[i].max_height > 0
                            ? sizes[i].max_height : sizes[i].min_height;
                if (w > best_w) best_w = w;
                if (h > best_h) best_h = h;
            }
            if (best_w > 0) app.icon_w = best_w;
            if (best_h > 0) app.icon_h = best_h;
        }
        if (sizes) XFree(sizes);
    }

    DtInitialize(XtDisplay(app.toplevel), app.toplevel, "CkPlasma", "CkPlasma");

    XtVaSetValues(app.toplevel,
                  XmNtitle, CK_PLASMA_TITLE,
                  XmNiconName, CK_PLASMA_TITLE,
                  XmNwidth, 640,
                  XmNheight, 480,
                  NULL);

    app.drawing_area = XmCreateDrawingArea(app.toplevel, "drawing", NULL, 0);
    XtVaSetValues(app.drawing_area,
                  XmNwidth, 640,
                  XmNheight, 480,
                  NULL);
    XtAddCallback(app.drawing_area, XmNexposeCallback, ck_plasma_expose_cb, &app);
    XtAddCallback(app.drawing_area, XmNresizeCallback, ck_plasma_resize_cb, &app);
    XtManageChild(app.drawing_area);

    if (app.session_data && session_load(app.toplevel, app.session_data)) {
        session_apply_geometry(app.toplevel, app.session_data, "x", "y", "w", "h");
    }

    Atom wm_delete = XmInternAtom(XtDisplay(app.toplevel), "WM_DELETE_WINDOW", False);
    XmAddWMProtocolCallback(app.toplevel, wm_delete, ck_plasma_wm_delete_cb, &app);
    XmActivateWMProtocol(app.toplevel, wm_delete);

    Atom wm_save = XmInternAtom(XtDisplay(app.toplevel), "WM_SAVE_YOURSELF", False);
    XmAddWMProtocolCallback(app.toplevel, wm_save, ck_plasma_session_save_cb, &app);
    XmActivateWMProtocol(app.toplevel, wm_save);

    XtRealizeWidget(app.toplevel);

    app.display = XtDisplay(app.toplevel);
    app.screen = DefaultScreen(app.display);
    app.gc = XCreateGC(app.display, RootWindow(app.display, app.screen), 0, NULL);

    Dimension w = 0;
    Dimension h = 0;
    XtVaGetValues(app.drawing_area, XmNwidth, &w, XmNheight, &h, NULL);
    app.target_w = (int)w > 0 ? (int)w : 640;
    app.target_h = (int)h > 0 ? (int)h : 480;
    app.render_w = app.target_w;
    app.render_h = app.target_h;

    /* Seed initial XmNiconPixmap -> xdg-toplevel-icon-v1 / WM_HINTS icon */
    {
        size_t icon_bytes = (size_t)app.icon_w * (size_t)app.icon_h * 4u;
        unsigned char *init_icon = (unsigned char *)malloc(icon_bytes);
        if (init_icon) {
            ck_plasma_render_frame(init_icon, app.icon_w, app.icon_h, 0, 0);
            ck_plasma_apply_icon_buffer(&app, init_icon, app.icon_w, app.icon_h);
        }
    }

    const char *force_x11 = getenv("CK_PLASMA_FORCE_X11");
#ifdef CK_PLASMA_ENABLE_WAYLAND
    if (!force_x11 || !force_x11[0] || strcmp(force_x11, "0") == 0) {
        (void)ck_plasma_wayland_init(&app);
    }
#else
    (void)force_x11;
#endif

    if (!ck_plasma_spawn_workers(&app)) {
        fprintf(stderr, "ck-plasma-1: failed to spawn workers\n");
        ck_plasma_shutdown(&app);
        if (app.gc && app.display) XFreeGC(app.display, app.gc);
        return 1;
    }

    ck_plasma_publish_state(&app);
    ck_plasma_schedule_tasks(&app);
    XtAppAddTimeOut(app.app_ctx, 1000 / CK_PLASMA_MAX_FPS, ck_plasma_timer_cb, &app);

    XtAppMainLoop(app.app_ctx);

    ck_plasma_shutdown(&app);
    if (app.gc && app.display) {
        XFreeGC(app.display, app.gc);
    }
    return 0;
}
