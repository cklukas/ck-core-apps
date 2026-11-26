#ifndef CK_GRAB_RECORD_H
#define CK_GRAB_RECORD_H

#include <X11/Xlib.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct CkGrabEncoder CkGrabEncoder;

typedef int (*CkGrabFrameGrabberFn)(void *userdata,
                                    XImage **out_image,
                                    int *out_x,
                                    int *out_y,
                                    int *out_w,
                                    int *out_h);

typedef struct {
    const char *out_path;
    int fps;               /* 1..60, default 25 */
    int duration_sec;      /* <= 0 means record until SIGINT/SIGTERM */
    uint32_t pipewire_node;/* 0 = use compositor/X11 frame grabber */
    int crop_enabled;
    int crop_x;
    int crop_y;
    int crop_w;
    int crop_h;
} CkGrabRecordOptions;

/* Returns 1 when built with MP4/WebM encoding support (libavformat/libavcodec). */
int ck_grab_record_is_supported(void);

/* Returns 1 when built with PipeWire stream capture support (libpipewire-0.3). */
int ck_grab_record_has_pipewire(void);

/* Path to active recording PID file ($XDG_RUNTIME_DIR/ck-grab.rec.pid or ~/.cache/ck-grab.rec.pid). */
void ck_grab_record_pid_path(char *buf, size_t buf_sz);

/* Signals an active background ck-grab recorder via SIGINT and waits up to 5s for trailer flush. */
int ck_grab_stop_active_recording(void);

/* Convert an arbitrary 24/32-bit XImage (with optional sub-rect crop) into tightly packed BGRA8888. */
int ck_grab_ximage_to_bgra(const XImage *img,
                           int rx,
                           int ry,
                           int rw,
                           int rh,
                           uint8_t *dst_bgra,
                           int dst_stride);

/* Low-level MP4 / WebM encoder API (also exercised directly by ck_grab_test). */
CkGrabEncoder *ck_grab_encoder_open(const char *out_path, int width, int height, int fps);
int ck_grab_encoder_write_bgra(CkGrabEncoder *enc,
                               const uint8_t *bgra,
                               int stride,
                               int src_w,
                               int src_h);
int ck_grab_encoder_close(CkGrabEncoder *enc, uint64_t *out_frames);

/* Blocking CLI recording loop (handles PID file, SIGINT/SIGTERM, PipeWire or frame callback). */
int ck_grab_run_recording(const CkGrabRecordOptions *opts,
                          CkGrabFrameGrabberFn grab_fn,
                          void *grab_userdata);

#endif /* CK_GRAB_RECORD_H */
