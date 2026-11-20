#ifndef CK_AUDIO_MPRIS_H
#define CK_AUDIO_MPRIS_H

#include "audio_engine.h"
#include "playlist.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    void (*on_play)(void *user);
    void (*on_pause)(void *user);
    void (*on_play_pause)(void *user);
    void (*on_stop)(void *user);
    void (*on_next)(void *user);
    void (*on_prev)(void *user);
    void (*on_seek_delta_us)(int64_t offset_us, void *user);
    void (*on_set_volume)(int vol_pct, void *user);
    void (*on_set_shuffle)(bool shuffle, void *user);
    void (*on_set_repeat)(CkRepeatMode mode, void *user);
    void (*on_raise)(void *user);
    void (*on_quit)(void *user);
} CkMprisCallbacks;

typedef struct CkAudioMpris CkAudioMpris;

CkAudioMpris *ck_audio_mpris_create(const CkMprisCallbacks *cbs, void *user);
void ck_audio_mpris_destroy(CkAudioMpris *mpris);

/* Update cached state exposed via MPRIS2 Properties & emit PropertiesChanged when needed */
void ck_audio_mpris_update(CkAudioMpris *mpris,
                           const CkAudioLiveState *state,
                           int volume_percent,
                           bool shuffle,
                           CkRepeatMode repeat_mode);

/* Non-blocking D-Bus dispatch (call from Xt timer) */
void ck_audio_mpris_poll(CkAudioMpris *mpris);

bool ck_audio_mpris_is_connected(const CkAudioMpris *mpris);

#endif /* CK_AUDIO_MPRIS_H */
