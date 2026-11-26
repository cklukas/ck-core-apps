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

#include "ck-browser/wayland_surface.h"
extern "C" {
#include "ck-view/ck-view-wayland.h"
int ck_wayland_dmabuf_server_run(const char *sock_name, const char *sync_dir, const char *state_file);
extern const int ck_motif_prefer_x11 = 0;
}

static int make_filled_memfd(int w, int h, uint32_t argb)
{
    size_t sz = (size_t)w * (size_t)h * 4u;
    int fd = memfd_create("ck-test-dmabuf-frame", MFD_CLOEXEC);
    assert(fd >= 0);
    assert(ftruncate(fd, (off_t)sz) == 0);
    void *mp = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(mp != MAP_FAILED);
    uint32_t *px = static_cast<uint32_t *>(mp);
    for (size_t i = 0; i < (size_t)w * (size_t)h; ++i) {
        px[i] = argb;
    }
    munmap(mp, sz);
    return fd;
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
    assert(WaylandBrowserSurface::is_display_wayland(dpy));
    assert(ck_view_wayland_is_active(dpy) == True);

    Widget shell = XtVaAppCreateShell("ck-wayland-dmabuf-test", "CkWaylandDmabufTest",
                                      applicationShellWidgetClass, dpy,
                                      XmNwidth, 320,
                                      XmNheight, 240,
                                      nullptr);
    Widget form = XmCreateForm(shell, const_cast<char *>("form"), nullptr, 0);
    XtManageChild(form);

    Widget browser_canvas = XtVaCreateManagedWidget(
        "browser_canvas", xmDrawingAreaWidgetClass, form,
        XmNleftAttachment, XmATTACH_FORM,
        XmNtopAttachment, XmATTACH_FORM,
        XmNwidth, 120,
        XmNheight, 100,
        nullptr);

    Widget view_canvas = XtVaCreateManagedWidget(
        "view_canvas", xmDrawingAreaWidgetClass, form,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, browser_canvas,
        XmNtopAttachment, XmATTACH_FORM,
        XmNwidth, 120,
        XmNheight, 100,
        nullptr);

    Widget shm_canvas = XtVaCreateManagedWidget(
        "shm_canvas", xmDrawingAreaWidgetClass, form,
        XmNleftAttachment, XmATTACH_FORM,
        XmNtopAttachment, XmATTACH_WIDGET,
        XmNtopWidget, browser_canvas,
        XmNwidth, 80,
        XmNheight, 80,
        nullptr);

    XtRealizeWidget(shell);
    XSync(dpy, False);
    while (XtAppPending(app) & XtIMXEvent) {
        XtAppProcessEvent(app, XtIMXEvent);
    }

    /* 1. Test ck-browser WaylandBrowserSurface zero-copy DMA-BUF view + popup */
    WaylandBrowserSurface bsurf;
    assert(bsurf.attach(browser_canvas));
    assert(bsurf.has_dmabuf());
    assert(bsurf.dmabuf_version() == 4);
    assert(bsurf.supports_dmabuf_format(ck_browser_wayland::kDrmFormatARGB8888, 0ULL));
    assert(bsurf.supports_dmabuf_format(ck_browser_wayland::kDrmFormatABGR8888, 0ULL));
    /* NV12 is intentionally absent from server default_feedback table */
    assert(!bsurf.supports_dmabuf_format(0x3231564eu, 0ULL));

    int green_fd = make_filled_memfd(64, 64, 0xFF22C55Eu);
    ck_browser_wayland::DmabufFrame vframe;
    vframe.width = 64;
    vframe.height = 64;
    vframe.drm_format = ck_browser_wayland::kDrmFormatARGB8888;
    vframe.modifier = 0ULL;
    vframe.plane_count = 1;
    vframe.planes[0].fd = green_fd;
    vframe.planes[0].stride = 64u * 4u;
    vframe.planes[0].offset = 0;
    vframe.planes[0].size = 64u * 64u * 4u;
    assert(bsurf.present_dmabuf_view(vframe));
    close(green_fd);
    assert(bsurf.dmabuf_frames_presented() == 1);
    assert(bsurf.shm_frames_presented() == 0);

    bsurf.set_popup_rect(8, 8, 32, 32);
    bsurf.set_popup_visible(true);
    int amber_fd = make_filled_memfd(32, 32, 0xFFF59E0Bu);
    ck_browser_wayland::DmabufFrame pframe;
    pframe.width = 32;
    pframe.height = 32;
    pframe.drm_format = ck_browser_wayland::kDrmFormatARGB8888;
    pframe.modifier = 0ULL;
    pframe.plane_count = 1;
    pframe.planes[0].fd = amber_fd;
    pframe.planes[0].stride = 32u * 4u;
    pframe.planes[0].offset = 0;
    pframe.planes[0].size = 32u * 32u * 4u;
    assert(bsurf.present_dmabuf_popup(pframe));
    close(amber_fd);
    assert(bsurf.dmabuf_frames_presented() == 2);
    assert(bsurf.shm_frames_presented() == 0);

    /* Unsupported modifier must cleanly return false on zero-copy import, while
     * linear mappable fallback presents via wl_shm without dropping the frame */
    int bad_fd = make_filled_memfd(32, 32, 0xFF112233u);
    ck_browser_wayland::DmabufFrame bad_frame = pframe;
    bad_frame.planes[0].fd = bad_fd;
    bad_frame.modifier = 0x0100000000000001ULL;
    assert(!bsurf.present_dmabuf_view(bad_frame));
    bad_frame.modifier = 0ULL;
    bad_frame.drm_format = 0x34325258u; /* XRGB8888 ( test shm fallback path ) */
    assert(bsurf.present_dmabuf_shm_fallback(false, bad_frame));
    close(bad_fd);
    assert(bsurf.dmabuf_frames_presented() == 2);
    assert(bsurf.shm_frames_presented() == 1);
    wayland_roundtrip_sync(dpy);

    /* 2. Test ck-view CkViewWaylandSurface persistent DMA-BUF slot + reuse */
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
    bsurf.destroy();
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

    assert(subsurf_created >= 4); /* browser view + browser popup + ck-view + ck-view shm */
    assert(vp_dst_calls >= 3);
    assert(fifo_objs >= 1);
    assert(fifo_set >= 1);
    assert(fifo_wait >= 1);
    assert(kv["commit_px0_0"] == "0xff22c55e");
    assert(kv["commit_px0_1"] == "0xfff59e0b");

    if (dmabuf_alloc_cap == 1) {
        /* 2 browser imports + 1 persistent ck-view slot reused across 2 commits! */
        assert(dmabuf_imports == 3);
        assert(dmabuf_commits == 4);
        assert(kv["commit_px0_2"] == "0xffef4444");
        assert(kv["commit_px0_3"] == "0xff3b82f6");
    } else {
        assert(dmabuf_imports == 2);
        assert(dmabuf_commits == 2);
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
