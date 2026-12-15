#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <Xm/DrawingA.h>
#include <Xm/Form.h>
#include <Xm/Wayland.h>
#include <Xm/Xm.h>
#include <cairo/cairo.h>
#include <wayland-client.h>

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern "C" {
#include "ck-view/ck-view-wayland.h"
int ck_wayland_dmabuf_server_run(const char *sock_name, const char *sync_dir, const char *state_file);
extern const int ck_motif_prefer_x11 = 0;
}

struct ColorSpec {
    double r;
    double g;
    double b;
};

static void cairo_fill_solid(cairo_t *cr, int phys_w, int phys_h, void *ud)
{
    (void)phys_w;
    (void)phys_h;
    const ColorSpec *cs = static_cast<const ColorSpec *>(ud);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, cs->r, cs->g, cs->b, 1.0);
    cairo_paint(cr);
}

static std::map<std::string, std::string> parse_kv(const char *path)
{
    std::map<std::string, std::string> out;
    FILE *f = fopen(path, "r");
    if (!f) return out;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        out[line] = eq + 1;
    }
    fclose(f);
    return out;
}

static void on_wl_sync_done(void *data, struct wl_callback *cb, uint32_t serial)
{
    (void)serial;
    auto *done = static_cast<std::atomic<int> *>(data);
    if (cb) wl_callback_destroy(cb);
    if (done) done->store(1, std::memory_order_release);
}

static void wayland_roundtrip_sync(Display *dpy)
{
    struct wl_display *wl_dpy = nullptr;
    struct wl_compositor *wl_comp = nullptr;
    struct wl_subcompositor *wl_sub = nullptr;
    struct wl_shm *wl_shm = nullptr;
    struct wp_viewporter *wp_vp = nullptr;
    if (!XmWaylandGetDisplayHandles(dpy, &wl_dpy, &wl_comp, &wl_sub, &wl_shm, &wp_vp) || !wl_dpy) {
        return;
    }
    std::atomic<int> done{0};
    static const struct wl_callback_listener kSyncListener = { on_wl_sync_done };
    XmWaylandLock(dpy);
    struct wl_callback *cb = wl_display_sync(wl_dpy);
    if (cb) {
        wl_callback_add_listener(cb, &kSyncListener, &done);
        wl_display_flush(wl_dpy);
    }
    XmWaylandUnlock(dpy);
    if (!cb) return;
    for (int i = 0; i < 400 && done.load(std::memory_order_acquire) == 0; ++i) {
        usleep(5000);
    }
    assert(done.load(std::memory_order_acquire) == 1);
}

static int run_client_mode(const char *run_dir, const char *sock_name)
{
    XtToolkitInitialize();
    XtAppContext app = XtCreateApplicationContext();
    int argc = 1;
    char prog[] = "ck-wayland-dmabuf-test";
    char *argv[] = { prog, nullptr };
    Display *dpy = XtOpenDisplay(app, nullptr, "ck-wayland-dmabuf-test", "CkWaylandDmabufTest",
                                 nullptr, 0, &argc, argv);
    assert(dpy != nullptr);
    assert(ck_view_wayland_is_active(dpy) == True);

    Widget shell = XtVaAppCreateShell("ck-wayland-dmabuf-test", "CkWaylandDmabufTest",
                                      applicationShellWidgetClass, dpy,
                                      XmNwidth, 320,
                                      XmNheight, 240,
                                      nullptr);
    Widget form = XmCreateForm(shell, const_cast<char *>("form"), nullptr, 0);
    XtManageChild(form);

    Widget view_canvas = XtVaCreateManagedWidget(
        "view_canvas", xmDrawingAreaWidgetClass, form,
        XmNleftAttachment, XmATTACH_FORM,
        XmNtopAttachment, XmATTACH_FORM,
        XmNwidth, 120,
        XmNheight, 100,
        nullptr);

    Widget shm_canvas = XtVaCreateManagedWidget(
        "shm_canvas", xmDrawingAreaWidgetClass, form,
        XmNleftAttachment, XmATTACH_FORM,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, view_canvas,
        XmNwidth, 80,
        XmNheight, 80,
        nullptr);

    XtRealizeWidget(shell);
    XSync(dpy, False);
    while (XtAppPending(app) & XtIMXEvent) {
        XtAppProcessEvent(app, XtIMXEvent);
    }

    /* Test ck-view CkViewWaylandSurface persistent DMA-BUF slot + reuse */
    uint32_t probe_stride = 0;
    int has_alloc = ck_view_wayland_probe_dmabuf_allocator(64, 64, &probe_stride);
    CkViewWaylandSurface *vsurf = ck_view_wayland_surface_create();
    assert(vsurf != nullptr);

    ColorSpec red = { (double)0xEF / 255.0, (double)0x44 / 255.0, (double)0x44 / 255.0 };
    ColorSpec blue = { (double)0x3B / 255.0, (double)0x82 / 255.0, (double)0xF6 / 255.0 };
    assert(ck_view_wayland_present(vsurf, view_canvas, 64, 64, cairo_fill_solid, &red) == True);
    wayland_roundtrip_sync(dpy);
    assert(ck_view_wayland_present(vsurf, view_canvas, 64, 64, cairo_fill_solid, &blue) == True);
    wayland_roundtrip_sync(dpy);

    if (has_alloc == 1) {
        assert(ck_view_wayland_presenter_kind(vsurf) == CK_VIEW_PRESENTER_WAYLAND_DMABUF);
        assert(ck_view_wayland_dmabuf_frames(vsurf) == 2);
        assert(ck_view_wayland_shm_frames(vsurf) == 0);
    } else {
        assert(ck_view_wayland_presenter_kind(vsurf) == CK_VIEW_PRESENTER_WAYLAND_SHM);
        assert(ck_view_wayland_shm_frames(vsurf) == 2);
    }

    /* 3. Explicit CK_VIEW_DISABLE_DMABUF=1 must force wayland-shm fallback */
    setenv("CK_VIEW_DISABLE_DMABUF", "1", 1);
    CkViewWaylandSurface *shm_surf = ck_view_wayland_surface_create();
    assert(shm_surf != nullptr);
    assert(ck_view_wayland_present(shm_surf, shm_canvas, 48, 48, cairo_fill_solid, &red) == True);
    wayland_roundtrip_sync(dpy);
    assert(ck_view_wayland_presenter_kind(shm_surf) == CK_VIEW_PRESENTER_WAYLAND_SHM);
    assert(ck_view_wayland_shm_frames(shm_surf) == 1);
    assert(ck_view_wayland_dmabuf_frames(shm_surf) == 0);

    ck_view_wayland_surface_destroy(shm_surf);
    ck_view_wayland_surface_destroy(vsurf);
    wayland_roundtrip_sync(dpy);
    XSync(dpy, False);
    (void)sock_name;

    char alloc_file[1024];
    snprintf(alloc_file, sizeof(alloc_file), "%s/has_alloc.txt", run_dir);
    FILE *af = fopen(alloc_file, "w");
    if (af) { fprintf(af, "%d\n", has_alloc); fclose(af); }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 4 && strcmp(argv[1], "--client-mode") == 0) {
        return run_client_mode(argv[2], argv[3]);
    }

    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !base_tmp[0]) base_tmp = "/var/tmp";

    char run_dir[512];
    snprintf(run_dir, sizeof(run_dir), "%s/ck-wl-dmabuf-XXXXXX", base_tmp);
    assert(mkdtemp(run_dir) != nullptr);
    chmod(run_dir, 0700);

    char state_file[1024];
    snprintf(state_file, sizeof(state_file), "%s/server_state.txt", run_dir);
    char ready_file[1024];
    snprintf(ready_file, sizeof(ready_file), "%s/srv.ready", run_dir);
    char stop_file[1024];
    snprintf(stop_file, sizeof(stop_file), "%s/srv.stop", run_dir);

    const char *sock_name = "wayland-ck-dmabuf-test";
    setenv("XDG_RUNTIME_DIR", run_dir, 1);

    pid_t srv_pid = fork();
    assert(srv_pid >= 0);
    if (srv_pid == 0) {
        int rc = ck_wayland_dmabuf_server_run(sock_name, run_dir, state_file);
        _exit(rc);
    }

    for (int i = 0; i < 400; ++i) {
        if (access(ready_file, F_OK) == 0) break;
        usleep(5000);
    }
    assert(access(ready_file, F_OK) == 0);

    int dmabuf_alloc_cap = 0;
    pid_t cli_pid = fork();
    assert(cli_pid >= 0);
    if (cli_pid == 0) {
        setenv("XDG_RUNTIME_DIR", run_dir, 1);
        setenv("WAYLAND_DISPLAY", sock_name, 1);
        setenv("CK_MOTIF_BACKEND", "wayland", 1);
        setenv("CK_VIEW_ALLOW_UDMABUF", "1", 1);
        unsetenv("DISPLAY");
        char *cargv[] = {
            argv[0],
            const_cast<char *>("--client-mode"),
            run_dir,
            const_cast<char *>(sock_name),
            nullptr
        };
        execv(argv[0], cargv);
        _exit(127);
    }

    int cli_status = 0;
    assert(waitpid(cli_pid, &cli_status, 0) == cli_pid);

    FILE *sf = fopen(stop_file, "w");
    if (sf) { fprintf(sf, "1\n"); fclose(sf); }
    int srv_status = 0;
    assert(waitpid(srv_pid, &srv_status, 0) == srv_pid);

    assert(WIFEXITED(cli_status) && WEXITSTATUS(cli_status) == 0);
    assert(WIFEXITED(srv_status) && WEXITSTATUS(srv_status) == 0);

    char alloc_file[1024];
    snprintf(alloc_file, sizeof(alloc_file), "%s/has_alloc.txt", run_dir);
    FILE *af = fopen(alloc_file, "r");
    if (af) {
        if (fscanf(af, "%d", &dmabuf_alloc_cap) != 1) dmabuf_alloc_cap = 0;
        fclose(af);
    }

    auto kv = parse_kv(state_file);
    int subsurf_created = atoi(kv["subsurf_created"].c_str());
    int dmabuf_imports = atoi(kv["dmabuf_imports"].c_str());
    int dmabuf_commits = atoi(kv["dmabuf_commits"].c_str());
    int vp_dst_calls = atoi(kv["vp_dst_calls"].c_str());
    int fifo_objs = atoi(kv["fifo_objs"].c_str());
    int fifo_set = atoi(kv["fifo_set_calls"].c_str());
    int fifo_wait = atoi(kv["fifo_wait_calls"].c_str());

    assert(subsurf_created >= 2); /* ck-view + ck-view shm */
    assert(vp_dst_calls >= 2);
    (void)fifo_objs;
    (void)fifo_set;
    (void)fifo_wait;

    if (dmabuf_alloc_cap == 1) {
        /* 1 persistent ck-view slot reused across 2 commits! */
        assert(dmabuf_imports == 1);
        assert(dmabuf_commits == 2);
        assert(kv["commit_px0_0"] == "0xffef4444");
        assert(kv["commit_px0_1"] == "0xff3b82f6");
    } else {
        assert(dmabuf_imports == 0);
        assert(dmabuf_commits == 0);
    }

    /* Clean up scratch runtime dir */
    unlink(state_file);
    unlink(ready_file);
    unlink(stop_file);
    unlink(alloc_file);
    rmdir(run_dir);

    printf("ck_wayland_dmabuf_test: PASS (imports=%d, commits=%d, dmabuf_alloc=%d, fifo=%d/%d)\n",
           dmabuf_imports, dmabuf_commits, dmabuf_alloc_cap, fifo_set, fifo_wait);
    return 0;
}
