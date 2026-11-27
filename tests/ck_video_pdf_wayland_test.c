#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <Xm/DrawingA.h>
#include <Xm/Form.h>
#include <Xm/Wayland.h>
#include <Xm/Xm.h>
#include <cairo/cairo.h>
#include <cairo/cairo-pdf.h>
#include <wayland-client.h>

#include <assert.h>
#include <fcntl.h>
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "ck-pdf/ck-pdf.h"
#include "ck-pdf/ck-pdf-wayland.h"
#include "ck-video/ck-video-wayland.h"
#include "ck-video/plasma_video_gen.h"

extern int ck_wayland_dmabuf_server_run(const char *sock_name, const char *sync_dir, const char *state_file);
const int ck_motif_prefer_x11 = 0;

static int make_planar_memfd(size_t total_bytes, uint32_t header_word)
{
    int fd = memfd_create("ck-test-video-planes", MFD_CLOEXEC);
    assert(fd >= 0);
    assert(ftruncate(fd, (off_t)total_bytes) == 0);
    void *mp = mmap(NULL, total_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    assert(mp != MAP_FAILED);
    memset(mp, 0x80, total_bytes);
    memcpy(mp, &header_word, sizeof(header_word));
    munmap(mp, total_bytes);
    return fd;
}

static void generate_test_pdf(const char *path)
{
    cairo_surface_t *surf = cairo_pdf_surface_create(path, 595.0, 842.0);
    assert(cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS);
    cairo_t *cr = cairo_create(surf);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 22.0);
    cairo_set_source_rgb(cr, 0.08, 0.22, 0.52);
    cairo_move_to(cr, 50.0, 90.0);
    cairo_show_text(cr, "HiDPI Native Wayland Subsurface Tile Test");
    cairo_set_font_size(cr, 14.0);
    cairo_set_source_rgb(cr, 0.0, 0.0, 0.0);
    for (int i = 0; i < 18; ++i) {
        char line[96];
        snprintf(line, sizeof(line), "Vector paragraph line %02d rendered at physical 2x/4x DPI.", i + 1);
        cairo_move_to(cr, 50.0, 140.0 + (double)i * 36.0);
        cairo_show_text(cr, line);
    }
    cairo_show_page(cr);
    cairo_destroy(cr);
    cairo_surface_finish(surf);
    cairo_surface_destroy(surf);
}

static void on_wl_sync_done(void *data, struct wl_callback *cb, uint32_t serial)
{
    (void)serial;
    atomic_int *done = (atomic_int *)data;
    if (cb) wl_callback_destroy(cb);
    if (done) atomic_store_explicit(done, 1, memory_order_release);
}

static void wayland_roundtrip_sync(Display *dpy)
{
    struct wl_display *wl_dpy = NULL;
    if (!XmWaylandGetDisplayHandles(dpy, &wl_dpy, NULL, NULL, NULL, NULL) || !wl_dpy) return;
    atomic_int done = 0;
    static const struct wl_callback_listener kSync = { on_wl_sync_done };
    XmWaylandLock(dpy);
    struct wl_callback *cb = wl_display_sync(wl_dpy);
    if (cb) {
        wl_callback_add_listener(cb, &kSync, &done);
        wl_display_flush(wl_dpy);
    }
    XmWaylandUnlock(dpy);
    if (!cb) return;
    for (int i = 0; i < 400 && atomic_load_explicit(&done, memory_order_acquire) == 0; ++i) {
        usleep(5000);
    }
    assert(atomic_load_explicit(&done, memory_order_acquire) == 1);
}

static int lookup_kv_int(const char *state_file, const char *key)
{
    FILE *f = fopen(state_file, "r");
    assert(f != NULL);
    char line[256];
    size_t klen = strlen(key);
    int val = -1;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, key, klen) == 0 && line[klen] == '=') {
            val = (int)strtol(line + klen + 1, NULL, 0);
            break;
        }
    }
    fclose(f);
    return val;
}

static int run_client(const char *run_dir)
{
    XtToolkitInitialize();
    XtAppContext app = XtCreateApplicationContext();
    int argc = 1;
    char prog[] = "ck-video-pdf-wayland-test";
    char *argv[] = { prog, NULL };
    Display *dpy = XtOpenDisplay(app, NULL, "ck-video-pdf-wayland-test", "CkVideoPdfWaylandTest",
                                 NULL, 0, &argc, argv);
    assert(dpy != NULL);
    assert(ck_video_wayland_is_active(dpy) == True);
    assert(ck_pdf_wayland_is_active(dpy) == True);

    Widget shell = XtVaAppCreateShell("ck-video-pdf-wayland-test", "CkVideoPdfWaylandTest",
                                      applicationShellWidgetClass, dpy,
                                      XmNwidth, 460, XmNheight, 260, NULL);
    Widget form = XmCreateForm(shell, "form", NULL, 0);
    XtManageChild(form);

    Widget video_canvas = XtVaCreateManagedWidget(
        "video_canvas", xmDrawingAreaWidgetClass, form,
        XmNleftAttachment, XmATTACH_FORM,
        XmNtopAttachment, XmATTACH_FORM,
        XmNwidth, 220, XmNheight, 140, NULL);

    Widget pdf_canvas = XtVaCreateManagedWidget(
        "pdf_canvas", xmDrawingAreaWidgetClass, form,
        XmNleftAttachment, XmATTACH_WIDGET,
        XmNleftWidget, video_canvas,
        XmNtopAttachment, XmATTACH_FORM,
        XmNwidth, 220, XmNheight, 200, NULL);

    XtRealizeWidget(shell);
    XSync(dpy, False);
    while (XtAppPending(app) & XtIMXEvent) {
        XtAppProcessEvent(app, XtIMXEvent);
    }

    /* 1. Test ck-video zero-copy 2-plane P010 HDR10 (BT.2020 PQ + ST 2086 + MaxCLL/MaxFALL) + subtitle */
    CkVideoWaylandPresenter *vpres = ck_video_wayland_create();
    assert(vpres != NULL);

    const int vw = 128, vh = 72;
    size_t y_bytes = (size_t)(vw * 2) * (size_t)vh;
    size_t uv_bytes = (size_t)(vw * 2) * (size_t)(vh / 2);
    int p010_fd = make_planar_memfd(y_bytes + uv_bytes, 0x30313050u);

    CkVideoDmabufFrame dmf;
    memset(&dmf, 0, sizeof(dmf));
    dmf.width = vw;
    dmf.height = vh;
    dmf.drm_format = 0x30313050u; /* P010 */
    dmf.plane_count = 2;
    dmf.planes[0].fd = p010_fd;
    dmf.planes[0].offset = 0;
    dmf.planes[0].stride = (uint32_t)(vw * 2);
    dmf.planes[0].modifier = 0ULL;
    dmf.planes[1].fd = p010_fd;
    dmf.planes[1].offset = (uint32_t)y_bytes;
    dmf.planes[1].stride = (uint32_t)(vw * 2);
    dmf.planes[1].modifier = 0ULL;
    dmf.hdr.is_hdr = true;
    dmf.hdr.transfer_function = CK_VIDEO_COLOR_TF_ST2084_PQ;
    dmf.hdr.primaries = CK_VIDEO_COLOR_PRI_BT2020;
    dmf.hdr.has_mastering_display_primaries = true;
    dmf.hdr.display_primaries_rx = 708000;
    dmf.hdr.display_primaries_ry = 292000;
    dmf.hdr.display_primaries_gx = 170000;
    dmf.hdr.display_primaries_gy = 797000;
    dmf.hdr.display_primaries_bx = 131000;
    dmf.hdr.display_primaries_by = 46000;
    dmf.hdr.white_point_x = 312700;
    dmf.hdr.white_point_y = 329000;
    dmf.hdr.has_mastering_luminance = true;
    dmf.hdr.min_luminance_10000 = 50;
    dmf.hdr.max_luminance = 1000;
    dmf.hdr.max_cll = 1000;
    dmf.hdr.max_fall = 400;

    CkVideoRect dst = { 10, 8, 200, 112 };
    assert(ck_video_wayland_present_dmabuf(vpres, video_canvas, &dst, &dmf, "HDR10 Zero-Copy Subtitle") == True);

    /* Unsupported explicit tiled modifier must be rejected even when DRM_FORMAT_MOD_INVALID is advertised */
    CkVideoDmabufFrame bad_mod = dmf;
    bad_mod.planes[0].modifier = 0x0700000000000004ULL;
    bad_mod.planes[1].modifier = 0x0700000000000004ULL;
    assert(ck_video_wayland_present_dmabuf(vpres, video_canvas, &dst, &bad_mod, NULL) == False);

    /* Mismatched per-plane modifiers must also be rejected cleanly */
    CkVideoDmabufFrame mismatch_mod = dmf;
    mismatch_mod.planes[0].modifier = 0ULL;
    mismatch_mod.planes[1].modifier = 0x0700000000000004ULL;
    assert(ck_video_wayland_present_dmabuf(vpres, video_canvas, &dst, &mismatch_mod, NULL) == False);

    close(p010_fd);
    wayland_roundtrip_sync(dpy);
    /* Second roundtrip ensures async wp_image_description_v1.ready -> set_image_description completes */
    wayland_roundtrip_sync(dpy);

    assert(ck_video_wayland_presenter_kind(vpres) == CK_VIDEO_PRESENTER_WAYLAND_DMABUF);
    assert(ck_video_wayland_dmabuf_frames(vpres) == 1);
    assert(ck_video_wayland_hdr_frames(vpres) == 1);
    assert(fabs(ck_video_wayland_scale(vpres) - 2.0) < 0.01);

    /* Unmap must clear subtitle + video subsurfaces and unset HDR image description */
    ck_video_wayland_unmap(vpres);
    wayland_roundtrip_sync(dpy);

    /* Software engine playback fallback must present crisp 2x HiDPI wl_shm frames */
    setenv("CK_VIDEO_FORCE_HEADLESS", "1", 1);
    char mp4_path[512], err[256] = {0};
    snprintf(mp4_path, sizeof(mp4_path), "%s/mini_demo.mp4", run_dir);
    assert(ck_plasma_encode_demo_mp4(160, 90, "WlTest", mp4_path, NULL, NULL, err, sizeof(err)));
    CkVideoEngine *eng = ck_video_engine_create();
    assert(eng != NULL);
    assert(ck_video_engine_open(eng, mp4_path, false, err, sizeof(err)));
    CkVideoLiveState lst = {0};
    for (int i = 0; i < 60 && lst.frame_seq == 0; ++i) {
        ck_video_engine_tick(eng, &lst);
        usleep(10000);
    }
    assert(lst.frame_seq > 0);
    assert(ck_video_wayland_present_engine(vpres, video_canvas, eng, &dst, NULL) == True);
    wayland_roundtrip_sync(dpy);
    assert(ck_video_wayland_presenter_kind(vpres) == CK_VIDEO_PRESENTER_WAYLAND_SHM);
    assert(ck_video_wayland_shm_frames(vpres) == 1);
    ck_video_engine_destroy(eng);
    unlink(mp4_path);

    /* 2. Test ck-pdf crisp native-DPI (2.0x output scale) 512x512 subsurface tile rendering + LRU cache */
    char pdf_path[512];
    snprintf(pdf_path, sizeof(pdf_path), "%s/tile_test.pdf", run_dir);
    generate_test_pdf(pdf_path);

    CkPdfDoc *doc = NULL;
    assert(ck_pdf_doc_open(pdf_path, NULL, &doc, err, sizeof(err)) == 0 && doc != NULL);
    double pt_w = 0.0, pt_h = 0.0;
    assert(ck_pdf_doc_get_page_size(doc, 0, &pt_w, &pt_h) == 0);

    CkPdfWaylandSurface *psurf = ck_pdf_wayland_surface_create();
    assert(psurf != NULL);

    CkPdfWaylandScene sc;
    memset(&sc, 0, sizeof(sc));
    sc.doc = doc;
    sc.page_index = 0;
    sc.page_pt_w = pt_w;
    sc.page_pt_h = pt_h;
    sc.zoom = 1.0; /* 1.0 logical * 2.0 output scale => 2.0x physical rasterization! */
    sc.scroll_x = 0;
    sc.scroll_y = 0;

    assert(ck_pdf_wayland_present(psurf, pdf_canvas, 220, 200, &sc) == True);
    wayland_roundtrip_sync(dpy);
    assert(fabs(ck_pdf_wayland_scale(psurf) - 2.0) < 0.01);
    uint64_t misses_initial = ck_pdf_wayland_tile_misses(psurf);
    assert(misses_initial >= 1);

    /* Smooth scroll within the already-cached 512x512 physical tile band -> 100% cache hits! */
    sc.scroll_y = 24;
    assert(ck_pdf_wayland_present(psurf, pdf_canvas, 220, 200, &sc) == True);
    sc.scroll_y = 48;
    assert(ck_pdf_wayland_present(psurf, pdf_canvas, 220, 200, &sc) == True);
    wayland_roundtrip_sync(dpy);
    assert(ck_pdf_wayland_tile_hits(psurf) >= 2);
    assert(ck_pdf_wayland_tile_misses(psurf) == misses_initial);

    /* Zoom to 2.0x logical (4.0x physical DPI) -> rasterizes crisp 4.0x tiles on demand */
    sc.zoom = 2.0;
    sc.scroll_y = 0;
    assert(ck_pdf_wayland_present(psurf, pdf_canvas, 220, 200, &sc) == True);
    wayland_roundtrip_sync(dpy);
    assert(ck_pdf_wayland_tile_misses(psurf) > misses_initial);

    ck_pdf_wayland_surface_destroy(psurf);
    ck_pdf_doc_close(doc);
    unlink(pdf_path);
    ck_video_wayland_destroy(vpres);
    wayland_roundtrip_sync(dpy);
    XSync(dpy, False);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "--client-mode") == 0) {
        return run_client(argv[2]);
    }

    const char *base_tmp = getenv("TMPDIR");
    if (!base_tmp || !base_tmp[0]) base_tmp = "/var/tmp";

    char run_dir[512];
    snprintf(run_dir, sizeof(run_dir), "%s/ck-vid-pdf-wl-XXXXXX", base_tmp);
    assert(mkdtemp(run_dir) != NULL);
    chmod(run_dir, 0700);

    char state_file[1024], ready_file[1024], stop_file[1024];
    snprintf(state_file, sizeof(state_file), "%s/server_state.txt", run_dir);
    snprintf(ready_file, sizeof(ready_file), "%s/srv.ready", run_dir);
    snprintf(stop_file, sizeof(stop_file), "%s/srv.stop", run_dir);

    const char *sock_name = "wayland-ck-vid-pdf-test";
    setenv("XDG_RUNTIME_DIR", run_dir, 1);
    setenv("CK_WL_SRV_SCALE", "2", 1);
    setenv("CK_WL_SRV_VIDEO_FORMATS", "1", 1);

    pid_t srv_pid = fork();
    assert(srv_pid >= 0);
    if (srv_pid == 0) {
        _exit(ck_wayland_dmabuf_server_run(sock_name, run_dir, state_file));
    }

    for (int i = 0; i < 400 && access(ready_file, F_OK) != 0; ++i) {
        usleep(5000);
    }
    assert(access(ready_file, F_OK) == 0);

    pid_t cli_pid = fork();
    assert(cli_pid >= 0);
    if (cli_pid == 0) {
        setenv("XDG_RUNTIME_DIR", run_dir, 1);
        setenv("WAYLAND_DISPLAY", sock_name, 1);
        setenv("CK_MOTIF_BACKEND", "wayland", 1);
        unsetenv("DISPLAY");
        char *cargv[] = { argv[0], "--client-mode", run_dir, NULL };
        execv(argv[0], cargv);
        _exit(127);
    }

    int cli_status = 0;
    assert(waitpid(cli_pid, &cli_status, 0) == cli_pid);

    /* 3a. Standalone dual-runtime ck-plasma-1 against 2x HiDPI Wayland server with live pool rotation */
    char plasma_bin[1024];
    char plasma_state_ok[1024];
    char plasma_state_fb[1024];
    snprintf(plasma_state_ok, sizeof(plasma_state_ok), "%s/plasma_ok.json", run_dir);
    snprintf(plasma_state_fb, sizeof(plasma_state_fb), "%s/plasma_fb.json", run_dir);
    {
        const char *slash = strrchr(argv[0], '/');
        if (slash) {
            int dlen = (int)(slash - argv[0]);
            snprintf(plasma_bin, sizeof(plasma_bin), "%.*s/bin/ck-plasma-1", dlen, argv[0]);
        } else {
            snprintf(plasma_bin, sizeof(plasma_bin), "build/bin/ck-plasma-1");
        }
    }
    assert(access(plasma_bin, X_OK) == 0);
    pid_t plasma_pid = fork();
    assert(plasma_pid >= 0);
    if (plasma_pid == 0) {
        setenv("XDG_RUNTIME_DIR", run_dir, 1);
        setenv("WAYLAND_DISPLAY", sock_name, 1);
        setenv("CK_MOTIF_BACKEND", "wayland", 1);
        setenv("CK_PLASMA_TEST_RESIZE_AT_FRAME", "2", 1);
        setenv("CK_PLASMA_EXIT_AFTER_FRAMES", "6", 1);
        setenv("CK_PLASMA_STATE_FILE", plasma_state_ok, 1);
        unsetenv("DISPLAY");
        char *pargv[] = { plasma_bin, NULL };
        execv(plasma_bin, pargv);
        _exit(127);
    }
    int plasma_status = 0;
    assert(waitpid(plasma_pid, &plasma_status, 0) == plasma_pid);
    assert(WIFEXITED(plasma_status) && WEXITSTATUS(plasma_status) == 0);
    {
        FILE *pf = fopen(plasma_state_ok, "r");
        assert(pf != NULL);
        char pjson[512] = {0};
        size_t nr = fread(pjson, 1, sizeof(pjson) - 1, pf);
        fclose(pf);
        assert(nr > 0);
        assert(strstr(pjson, "\"presenter\":\"wayland-subsurface-shm\"") != NULL);
        assert(strstr(pjson, "\"shm_zero_copy\":1") != NULL);
        assert(strstr(pjson, "\"phys_w\":800,\"phys_h\":600") != NULL);
    }

    /* 3b. Verify live Wayland-to-X11 Pixmap fallback when resize shm pool allocation fails */
    pid_t plasma_fb_pid = fork();
    assert(plasma_fb_pid >= 0);
    if (plasma_fb_pid == 0) {
        setenv("XDG_RUNTIME_DIR", run_dir, 1);
        setenv("WAYLAND_DISPLAY", sock_name, 1);
        setenv("CK_MOTIF_BACKEND", "wayland", 1);
        setenv("CK_PLASMA_TEST_RESIZE_AT_FRAME", "2", 1);
        setenv("CK_PLASMA_FAIL_SHM_AFTER_POOLS", "1", 1);
        setenv("CK_PLASMA_EXIT_AFTER_FRAMES", "6", 1);
        setenv("CK_PLASMA_STATE_FILE", plasma_state_fb, 1);
        unsetenv("DISPLAY");
        char *pargv[] = { plasma_bin, NULL };
        execv(plasma_bin, pargv);
        _exit(127);
    }
    int plasma_fb_status = 0;
    assert(waitpid(plasma_fb_pid, &plasma_fb_status, 0) == plasma_fb_pid);
    assert(WIFEXITED(plasma_fb_status) && WEXITSTATUS(plasma_fb_status) == 0);
    {
        FILE *pf = fopen(plasma_state_fb, "r");
        assert(pf != NULL);
        char pjson[512] = {0};
        size_t nr = fread(pjson, 1, sizeof(pjson) - 1, pf);
        fclose(pf);
        assert(nr > 0);
        assert(strstr(pjson, "\"presenter\":\"x11\"") != NULL);
        assert(strstr(pjson, "\"wayland_runtime\":1") != NULL);
        assert(strstr(pjson, "\"shm_zero_copy\":0") != NULL);
        assert(strstr(pjson, "\"window_frames\":5") != NULL);
    }

    FILE *sf = fopen(stop_file, "w");
    if (sf) { fprintf(sf, "1\n"); fclose(sf); }
    int srv_status = 0;
    assert(waitpid(srv_pid, &srv_status, 0) == srv_pid);

    assert(WIFEXITED(cli_status) && WEXITSTATUS(cli_status) == 0);
    assert(WIFEXITED(srv_status) && WEXITSTATUS(srv_status) == 0);

    int subsurf_created = lookup_kv_int(state_file, "subsurf_created");
    int multiplane_imports = lookup_kv_int(state_file, "dmabuf_multiplane_imports");
    int p1_stride = lookup_kv_int(state_file, "last_p1_stride");
    int fifo_set = lookup_kv_int(state_file, "fifo_set_calls");
    int fifo_wait = lookup_kv_int(state_file, "fifo_wait_calls");
    int vp_dst = lookup_kv_int(state_file, "vp_dst_calls");
    int shm_commits = lookup_kv_int(state_file, "shm_commits");

    assert(subsurf_created >= 4); /* video + subtitle + pdf + ck-plasma-1 */
    assert(multiplane_imports == 1);
    assert(p1_stride == 256);
    assert(fifo_set >= 9);
    assert(fifo_wait >= 9);
    assert(vp_dst >= 6);
    assert(shm_commits >= 6);

#ifdef CK_HAVE_TEST_COLOR_MGMT
    int cm_created = lookup_kv_int(state_file, "cm_created_descs");
    int cm_sets = lookup_kv_int(state_file, "cm_surf_sets");
    int cm_unsets = lookup_kv_int(state_file, "cm_surf_unsets");
    int cm_cll = lookup_kv_int(state_file, "cm_last_max_cll");
    int cm_fall = lookup_kv_int(state_file, "cm_last_max_fall");
    int cm_max_lum = lookup_kv_int(state_file, "cm_last_max_lum");
    int cm_min_lum = lookup_kv_int(state_file, "cm_last_min_lum");
    int cm_rx = lookup_kv_int(state_file, "cm_last_rx");
    assert(cm_created >= 1);
    assert(cm_sets >= 1);
    assert(cm_unsets >= 1);
    assert(cm_cll == 1000 && cm_fall == 400);
    assert(cm_max_lum == 1000 && cm_min_lum == 50);
    assert(cm_rx == 708000);
#endif

    unlink(state_file);
    unlink(ready_file);
    unlink(stop_file);
    rmdir(run_dir);

    printf("ck_video_pdf_wayland_test: PASS (multiplane=%d, fifo=%d/%d, vp=%d, hdr10=verified)\n",
           multiplane_imports, fifo_set, fifo_wait, vp_dst);
    return 0;
}
