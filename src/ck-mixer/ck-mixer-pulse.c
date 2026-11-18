/*
 * ck-mixer-pulse.c - PipeWire / PulseAudio (libpulse) backend for ck-mixer.
 */

#define _GNU_SOURCE
#include "ck-mixer-pulse.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <pulse/pulseaudio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PEAK_APP_ID "org.ckcore.ck-mixer-peak"

struct CkMixerPulse {
    pa_threaded_mainloop *ml;
    pa_context           *ctx;
    pa_stream            *peak_stream;
    char                  peak_target[128];
    char                  requested_peak_source[128];

    int                   wake_fds[2];
    bool                  include_monitors;

    pthread_mutex_t       state_mtx;
    bool                  wake_pending;
    CkPulseState          state;

    /* Staging buffers populated on the PA thread until eol > 0 */
    int                   stg_sink_count;
    CkPulseDevice         stg_sinks[CK_PULSE_MAX_DEVICES];
    bool                  querying_sinks;

    int                   stg_source_count;
    CkPulseDevice         stg_sources[CK_PULSE_MAX_DEVICES];
    bool                  querying_sources;

    int                   stg_sink_input_count;
    CkPulseStream         stg_sink_inputs[CK_PULSE_MAX_STREAMS];
    bool                  querying_sink_inputs;

    int                   stg_source_output_count;
    CkPulseStream         stg_source_outputs[CK_PULSE_MAX_STREAMS];
    bool                  querying_source_outputs;

    int                   stg_card_count;
    CkPulseCard           stg_cards[CK_PULSE_MAX_CARDS];
    bool                  querying_cards;

    int                   initial_pending;
};

static void copy_str(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    snprintf(dst, dst_sz, "%s", src ? src : "");
}

static int clamp_pct(int pct, int lo, int hi) {
    if (pct < lo) return lo;
    if (pct > hi) return hi;
    return pct;
}

static int cvol_to_pct(const pa_cvolume *cv) {
    if (!cv || cv->channels == 0) return 0;
    pa_volume_t avg = pa_cvolume_avg(cv);
    long pct = ((long)avg * 100L + (long)(PA_VOLUME_NORM / 2)) / (long)PA_VOLUME_NORM;
    return clamp_pct((int)pct, 0, 150);
}

static void pct_to_cvol(int pct, uint8_t channels, pa_cvolume *out_cv) {
    pct = clamp_pct(pct, 0, 150);
    if (channels == 0 || channels > PA_CHANNELS_MAX) channels = 2;
    pa_volume_t v = (pa_volume_t)(((uint64_t)pct * (uint64_t)PA_VOLUME_NORM + 50ULL) / 100ULL);
    pa_cvolume_set(out_cv, channels, v);
}

/* Must be called with state_mtx held */
static void notify_wakeup_locked(CkMixerPulse *p) {
    if (!p || p->wake_fds[1] < 0) return;
    if (p->wake_pending) return;
    p->wake_pending = true;
    char ch = 1;
    ssize_t wr = write(p->wake_fds[1], &ch, 1);
    (void)wr;
}

/* Must be called with state_mtx held */
static void update_default_flags_locked(CkMixerPulse *p) {
    for (int i = 0; i < p->state.sink_count; ++i) {
        p->state.sinks[i].is_default =
            (p->state.default_sink_name[0] != '\0' &&
             strcmp(p->state.sinks[i].name, p->state.default_sink_name) == 0);
    }
    for (int i = 0; i < p->state.source_count; ++i) {
        p->state.sources[i].is_default =
            (p->state.default_source_name[0] != '\0' &&
             strcmp(p->state.sources[i].name, p->state.default_source_name) == 0);
    }
}

static void ensure_peak_stream_on_pa_thread(CkMixerPulse *p);

static void peak_stream_read_cb(pa_stream *s, size_t length, void *userdata) {
    (void)length;
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p || !s) return;

    const void *data = NULL;
    size_t nbytes = 0;
    int latest_pct = -1;

    while (pa_stream_readable_size(s) > 0) {
        if (pa_stream_peek(s, &data, &nbytes) < 0) break;
        if (!data) {
            if (nbytes > 0) pa_stream_drop(s);
            latest_pct = 0;
            break;
        }
        if (nbytes >= sizeof(float)) {
            const float *samples = (const float *)data;
            size_t count = nbytes / sizeof(float);
            float max_v = 0.0f;
            for (size_t i = 0; i < count; ++i) {
                float v = fabsf(samples[i]);
                if (v > max_v) max_v = v;
            }
            if (max_v > 1.0f) max_v = 1.0f;
            latest_pct = (int)(max_v * 100.0f + 0.5f);
        }
        pa_stream_drop(s);
    }

    if (latest_pct >= 0) {
        pthread_mutex_lock(&p->state_mtx);
        /* Check if monitored source is muted */
        for (int i = 0; i < p->state.source_count; ++i) {
            if (strcmp(p->state.sources[i].name, p->state.peak_source_name) == 0 &&
                p->state.sources[i].muted) {
                latest_pct = 0;
                break;
            }
        }
        if (p->state.input_peak_pct != latest_pct) {
            p->state.input_peak_pct = latest_pct;
            notify_wakeup_locked(p);
        }
        pthread_mutex_unlock(&p->state_mtx);
    }
}

static void teardown_peak_stream_on_pa_thread(CkMixerPulse *p) {
    if (!p || !p->peak_stream) return;
    pa_stream_set_read_callback(p->peak_stream, NULL, NULL);
    pa_stream_disconnect(p->peak_stream);
    pa_stream_unref(p->peak_stream);
    p->peak_stream = NULL;
    p->peak_target[0] = '\0';
}

static void ensure_peak_stream_on_pa_thread(CkMixerPulse *p) {
    if (!p || !p->ctx || pa_context_get_state(p->ctx) != PA_CONTEXT_READY) return;

    char target[128] = {0};
    pthread_mutex_lock(&p->state_mtx);
    if (p->requested_peak_source[0]) {
        copy_str(target, sizeof(target), p->requested_peak_source);
    } else if (p->state.default_source_name[0]) {
        /* Prefer default_source_name if it appears in our sources list or if sources list is empty */
        bool ok = false;
        for (int i = 0; i < p->state.source_count; ++i) {
            if (strcmp(p->state.sources[i].name, p->state.default_source_name) == 0) {
                ok = true;
                break;
            }
        }
        if (ok) {
            copy_str(target, sizeof(target), p->state.default_source_name);
        } else if (p->state.source_count > 0) {
            copy_str(target, sizeof(target), p->state.sources[0].name);
        }
    } else if (p->state.source_count > 0) {
        copy_str(target, sizeof(target), p->state.sources[0].name);
    }
    copy_str(p->state.peak_source_name, sizeof(p->state.peak_source_name), target);
    pthread_mutex_unlock(&p->state_mtx);

    if (target[0] == '\0') {
        teardown_peak_stream_on_pa_thread(p);
        pthread_mutex_lock(&p->state_mtx);
        p->state.input_peak_pct = 0;
        pthread_mutex_unlock(&p->state_mtx);
        return;
    }

    if (p->peak_stream && strcmp(p->peak_target, target) == 0) {
        pa_stream_state_t st = pa_stream_get_state(p->peak_stream);
        if (st == PA_STREAM_READY || st == PA_STREAM_CREATING) return;
    }

    teardown_peak_stream_on_pa_thread(p);

    static const pa_sample_spec ss = {
        .format = PA_SAMPLE_FLOAT32NE,
        .rate = 25,
        .channels = 1,
    };
    pa_buffer_attr attr;
    memset(&attr, 0xff, sizeof(attr));
    attr.fragsize = sizeof(float);
    attr.maxlength = (uint32_t)-1;

    pa_proplist *pl = pa_proplist_new();
    pa_proplist_sets(pl, PA_PROP_APPLICATION_ID, PEAK_APP_ID);
    pa_proplist_sets(pl, PA_PROP_APPLICATION_NAME, "CK Volume Control Peak Meter");
    pa_stream *s = pa_stream_new_with_proplist(p->ctx, "Mic Peak Meter", &ss, NULL, pl);
    pa_proplist_free(pl);
    if (!s) return;

    pa_stream_set_read_callback(s, peak_stream_read_cb, p);
    pa_stream_flags_t flags = (pa_stream_flags_t)(
        PA_STREAM_PEAK_DETECT |
        PA_STREAM_ADJUST_LATENCY |
        PA_STREAM_DONT_MOVE
    );
    if (pa_stream_connect_record(s, target, &attr, flags) < 0) {
        pa_stream_unref(s);
        return;
    }
    p->peak_stream = s;
    copy_str(p->peak_target, sizeof(p->peak_target), target);
}

static void mark_initial_step_done_on_pa_thread(CkMixerPulse *p) {
    if (p->initial_pending > 0) {
        p->initial_pending--;
        if (p->initial_pending == 0) {
            pthread_mutex_lock(&p->state_mtx);
            p->state.ready = true;
            notify_wakeup_locked(p);
            pthread_mutex_unlock(&p->state_mtx);
            pa_threaded_mainloop_signal(p->ml, 0);
        }
    }
}

static void server_info_cb(pa_context *c, const pa_server_info *i, void *userdata) {
    (void)c;
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p) return;
    if (i) {
        pthread_mutex_lock(&p->state_mtx);
        copy_str(p->state.server_name, sizeof(p->state.server_name), i->server_name);
        copy_str(p->state.server_version, sizeof(p->state.server_version), i->server_version);
        copy_str(p->state.default_sink_name, sizeof(p->state.default_sink_name), i->default_sink_name);
        copy_str(p->state.default_source_name, sizeof(p->state.default_source_name), i->default_source_name);
        update_default_flags_locked(p);
        p->state.topology_gen++;
        notify_wakeup_locked(p);
        pthread_mutex_unlock(&p->state_mtx);
        ensure_peak_stream_on_pa_thread(p);
    }
    mark_initial_step_done_on_pa_thread(p);
}

static void sink_info_cb(pa_context *c, const pa_sink_info *i, int eol, void *userdata) {
    (void)c;
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p) return;

    if (eol > 0 || eol < 0) {
        p->querying_sinks = false;
        if (eol > 0) {
            pthread_mutex_lock(&p->state_mtx);
            p->state.sink_count = p->stg_sink_count;
            memcpy(p->state.sinks, p->stg_sinks, sizeof(p->stg_sinks));
            update_default_flags_locked(p);
            p->state.topology_gen++;
            notify_wakeup_locked(p);
            pthread_mutex_unlock(&p->state_mtx);
        }
        mark_initial_step_done_on_pa_thread(p);
        return;
    }

    if (!i || p->stg_sink_count >= CK_PULSE_MAX_DEVICES) return;
    CkPulseDevice *d = &p->stg_sinks[p->stg_sink_count++];
    memset(d, 0, sizeof(*d));
    d->index = i->index;
    copy_str(d->name, sizeof(d->name), i->name);
    copy_str(d->description, sizeof(d->description),
             (i->description && i->description[0]) ? i->description : i->name);
    d->volume_pct = cvol_to_pct(&i->volume);
    d->channels = i->volume.channels ? i->volume.channels : 2;
    d->muted = (i->mute != 0);
    const char *bus = i->proplist ? pa_proplist_gets(i->proplist, "device.bus") : NULL;
    d->is_bluetooth = (bus && strcmp(bus, "bluetooth") == 0) ||
                      strncmp(d->name, "bluez_", 6) == 0;
    if (i->active_port && i->active_port->name) {
        copy_str(d->active_port, sizeof(d->active_port), i->active_port->name);
    }
    if (i->ports && i->n_ports > 0) {
        for (uint32_t k = 0; k < i->n_ports && d->port_count < CK_PULSE_MAX_PORTS; ++k) {
            if (!i->ports[k]) continue;
            CkPulsePort *pt = &d->ports[d->port_count++];
            copy_str(pt->name, sizeof(pt->name), i->ports[k]->name);
            copy_str(pt->description, sizeof(pt->description),
                     i->ports[k]->description ? i->ports[k]->description : i->ports[k]->name);
            pt->available = i->ports[k]->available;
        }
    }
}

static void source_info_cb(pa_context *c, const pa_source_info *i, int eol, void *userdata) {
    (void)c;
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p) return;

    if (eol > 0 || eol < 0) {
        p->querying_sources = false;
        if (eol > 0) {
            pthread_mutex_lock(&p->state_mtx);
            p->state.source_count = p->stg_source_count;
            memcpy(p->state.sources, p->stg_sources, sizeof(p->stg_sources));
            update_default_flags_locked(p);
            p->state.topology_gen++;
            notify_wakeup_locked(p);
            pthread_mutex_unlock(&p->state_mtx);
            ensure_peak_stream_on_pa_thread(p);
        }
        mark_initial_step_done_on_pa_thread(p);
        return;
    }

    if (!i || p->stg_source_count >= CK_PULSE_MAX_DEVICES) return;
    bool is_mon = (i->monitor_of_sink != PA_INVALID_INDEX);
    if (is_mon && !p->include_monitors) return;

    CkPulseDevice *d = &p->stg_sources[p->stg_source_count++];
    memset(d, 0, sizeof(*d));
    d->index = i->index;
    copy_str(d->name, sizeof(d->name), i->name);
    copy_str(d->description, sizeof(d->description),
             (i->description && i->description[0]) ? i->description : i->name);
    d->volume_pct = cvol_to_pct(&i->volume);
    d->channels = i->volume.channels ? i->volume.channels : 1;
    d->muted = (i->mute != 0);
    d->is_monitor = is_mon;
    const char *bus = i->proplist ? pa_proplist_gets(i->proplist, "device.bus") : NULL;
    d->is_bluetooth = (bus && strcmp(bus, "bluetooth") == 0) ||
                      strncmp(d->name, "bluez_", 6) == 0;
    if (i->active_port && i->active_port->name) {
        copy_str(d->active_port, sizeof(d->active_port), i->active_port->name);
    }
    if (i->ports && i->n_ports > 0) {
        for (uint32_t k = 0; k < i->n_ports && d->port_count < CK_PULSE_MAX_PORTS; ++k) {
            if (!i->ports[k]) continue;
            CkPulsePort *pt = &d->ports[d->port_count++];
            copy_str(pt->name, sizeof(pt->name), i->ports[k]->name);
            copy_str(pt->description, sizeof(pt->description),
                     i->ports[k]->description ? i->ports[k]->description : i->ports[k]->name);
            pt->available = i->ports[k]->available;
        }
    }
}

static void sink_input_info_cb(pa_context *c, const pa_sink_input_info *i, int eol, void *userdata) {
    (void)c;
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p) return;

    if (eol > 0 || eol < 0) {
        p->querying_sink_inputs = false;
        if (eol > 0) {
            pthread_mutex_lock(&p->state_mtx);
            p->state.sink_input_count = p->stg_sink_input_count;
            memcpy(p->state.sink_inputs, p->stg_sink_inputs, sizeof(p->stg_sink_inputs));
            p->state.topology_gen++;
            notify_wakeup_locked(p);
            pthread_mutex_unlock(&p->state_mtx);
        }
        mark_initial_step_done_on_pa_thread(p);
        return;
    }

    if (!i || p->stg_sink_input_count >= CK_PULSE_MAX_STREAMS) return;
    CkPulseStream *st = &p->stg_sink_inputs[p->stg_sink_input_count++];
    memset(st, 0, sizeof(*st));
    st->index = i->index;
    st->device_index = i->sink;
    const char *app = i->proplist ? pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME) : NULL;
    const char *bin = i->proplist ? pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_PROCESS_BINARY) : NULL;
    copy_str(st->app_name, sizeof(st->app_name),
             (app && app[0]) ? app : ((bin && bin[0]) ? bin : (i->name ? i->name : "Application")));
    copy_str(st->media_name, sizeof(st->media_name), i->name ? i->name : "Audio Stream");
    st->volume_pct = cvol_to_pct(&i->volume);
    st->channels = i->volume.channels ? i->volume.channels : 2;
    st->muted = (i->mute != 0);
    st->corked = (i->corked != 0);
}

static void source_output_info_cb(pa_context *c, const pa_source_output_info *i, int eol, void *userdata) {
    (void)c;
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p) return;

    if (eol > 0 || eol < 0) {
        p->querying_source_outputs = false;
        if (eol > 0) {
            pthread_mutex_lock(&p->state_mtx);
            p->state.source_output_count = p->stg_source_output_count;
            memcpy(p->state.source_outputs, p->stg_source_outputs, sizeof(p->stg_source_outputs));
            p->state.topology_gen++;
            notify_wakeup_locked(p);
            pthread_mutex_unlock(&p->state_mtx);
        }
        mark_initial_step_done_on_pa_thread(p);
        return;
    }

    if (!i || p->stg_source_output_count >= CK_PULSE_MAX_STREAMS) return;
    const char *app_id = i->proplist ? pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_ID) : NULL;
    if (app_id && (strcmp(app_id, PEAK_APP_ID) == 0 ||
                   strcmp(app_id, "org.PulseAudio.pavucontrol") == 0)) {
        return;
    }

    CkPulseStream *st = &p->stg_source_outputs[p->stg_source_output_count++];
    memset(st, 0, sizeof(*st));
    st->index = i->index;
    st->device_index = i->source;
    const char *app = i->proplist ? pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME) : NULL;
    const char *bin = i->proplist ? pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_PROCESS_BINARY) : NULL;
    copy_str(st->app_name, sizeof(st->app_name),
             (app && app[0]) ? app : ((bin && bin[0]) ? bin : (i->name ? i->name : "Recorder")));
    copy_str(st->media_name, sizeof(st->media_name), i->name ? i->name : "Capture Stream");
    st->volume_pct = cvol_to_pct(&i->volume);
    st->channels = i->volume.channels ? i->volume.channels : 1;
    st->muted = (i->mute != 0);
    st->corked = (i->corked != 0);
}

static void card_info_cb(pa_context *c, const pa_card_info *i, int eol, void *userdata) {
    (void)c;
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p) return;

    if (eol > 0 || eol < 0) {
        p->querying_cards = false;
        if (eol > 0) {
            pthread_mutex_lock(&p->state_mtx);
            p->state.card_count = p->stg_card_count;
            memcpy(p->state.cards, p->stg_cards, sizeof(p->stg_cards));
            p->state.topology_gen++;
            notify_wakeup_locked(p);
            pthread_mutex_unlock(&p->state_mtx);
        }
        mark_initial_step_done_on_pa_thread(p);
        return;
    }

    if (!i || p->stg_card_count >= CK_PULSE_MAX_CARDS) return;
    CkPulseCard *cd = &p->stg_cards[p->stg_card_count++];
    memset(cd, 0, sizeof(*cd));
    cd->index = i->index;
    copy_str(cd->name, sizeof(cd->name), i->name);

    const char *desc = i->proplist ? pa_proplist_gets(i->proplist, PA_PROP_DEVICE_DESCRIPTION) : NULL;
    const char *alsa_nm = i->proplist ? pa_proplist_gets(i->proplist, "alsa.card_name") : NULL;
    copy_str(cd->description, sizeof(cd->description),
             (desc && desc[0]) ? desc : ((alsa_nm && alsa_nm[0]) ? alsa_nm : i->name));
    const char *bus = i->proplist ? pa_proplist_gets(i->proplist, "device.bus") : NULL;
    cd->is_bluetooth = (bus && strcmp(bus, "bluetooth") == 0) ||
                       strncmp(cd->name, "bluez_card.", 11) == 0;

    if (i->active_profile2 && i->active_profile2->name) {
        copy_str(cd->active_profile, sizeof(cd->active_profile), i->active_profile2->name);
    }
    if (i->profiles2 && i->n_profiles > 0) {
        for (uint32_t k = 0; k < i->n_profiles && cd->profile_count < CK_PULSE_MAX_PROFILES; ++k) {
            const pa_card_profile_info2 *pr = i->profiles2[k];
            if (!pr || !pr->name) continue;
            CkPulseProfile *dst = &cd->profiles[cd->profile_count++];
            copy_str(dst->name, sizeof(dst->name), pr->name);
            copy_str(dst->description, sizeof(dst->description),
                     (pr->description && pr->description[0]) ? pr->description : pr->name);
            dst->n_sinks = pr->n_sinks;
            dst->n_sources = pr->n_sources;
            dst->priority = pr->priority;
            dst->available = (pr->available != 0);
        }
    }
}

static void request_sinks_on_pa_thread(CkMixerPulse *p) {
    if (!p->ctx || p->querying_sinks) return;
    p->querying_sinks = true;
    p->stg_sink_count = 0;
    pa_operation *op = pa_context_get_sink_info_list(p->ctx, sink_info_cb, p);
    if (op) pa_operation_unref(op);
    else p->querying_sinks = false;
}

static void request_sources_on_pa_thread(CkMixerPulse *p) {
    if (!p->ctx || p->querying_sources) return;
    p->querying_sources = true;
    p->stg_source_count = 0;
    pa_operation *op = pa_context_get_source_info_list(p->ctx, source_info_cb, p);
    if (op) pa_operation_unref(op);
    else p->querying_sources = false;
}

static void request_sink_inputs_on_pa_thread(CkMixerPulse *p) {
    if (!p->ctx || p->querying_sink_inputs) return;
    p->querying_sink_inputs = true;
    p->stg_sink_input_count = 0;
    pa_operation *op = pa_context_get_sink_input_info_list(p->ctx, sink_input_info_cb, p);
    if (op) pa_operation_unref(op);
    else p->querying_sink_inputs = false;
}

static void request_source_outputs_on_pa_thread(CkMixerPulse *p) {
    if (!p->ctx || p->querying_source_outputs) return;
    p->querying_source_outputs = true;
    p->stg_source_output_count = 0;
    pa_operation *op = pa_context_get_source_output_info_list(p->ctx, source_output_info_cb, p);
    if (op) pa_operation_unref(op);
    else p->querying_source_outputs = false;
}

static void request_cards_on_pa_thread(CkMixerPulse *p) {
    if (!p->ctx || p->querying_cards) return;
    p->querying_cards = true;
    p->stg_card_count = 0;
    pa_operation *op = pa_context_get_card_info_list(p->ctx, card_info_cb, p);
    if (op) pa_operation_unref(op);
    else p->querying_cards = false;
}

static void request_all_on_pa_thread(CkMixerPulse *p, bool initial) {
    if (!p->ctx || pa_context_get_state(p->ctx) != PA_CONTEXT_READY) return;
    if (initial) p->initial_pending = 6;
    pa_operation *op = pa_context_get_server_info(p->ctx, server_info_cb, p);
    if (op) pa_operation_unref(op);
    request_sinks_on_pa_thread(p);
    request_sources_on_pa_thread(p);
    request_sink_inputs_on_pa_thread(p);
    request_source_outputs_on_pa_thread(p);
    request_cards_on_pa_thread(p);
}

static void subscribe_cb(pa_context *c, pa_subscription_event_type_t t, uint32_t idx, void *userdata) {
    (void)idx;
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p || !c) return;

    switch (t & PA_SUBSCRIPTION_EVENT_FACILITY_MASK) {
        case PA_SUBSCRIPTION_EVENT_SERVER: {
            pa_operation *op = pa_context_get_server_info(c, server_info_cb, p);
            if (op) pa_operation_unref(op);
            break;
        }
        case PA_SUBSCRIPTION_EVENT_SINK:
            request_sinks_on_pa_thread(p);
            break;
        case PA_SUBSCRIPTION_EVENT_SOURCE:
            request_sources_on_pa_thread(p);
            break;
        case PA_SUBSCRIPTION_EVENT_SINK_INPUT:
            request_sink_inputs_on_pa_thread(p);
            break;
        case PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT:
            request_source_outputs_on_pa_thread(p);
            break;
        case PA_SUBSCRIPTION_EVENT_CARD:
            request_cards_on_pa_thread(p);
            request_sinks_on_pa_thread(p);
            request_sources_on_pa_thread(p);
            break;
        default:
            break;
    }
}

static void context_state_cb(pa_context *c, void *userdata) {
    CkMixerPulse *p = (CkMixerPulse *)userdata;
    if (!p || !c) return;

    pa_context_state_t st = pa_context_get_state(c);
    if (st == PA_CONTEXT_READY) {
        pthread_mutex_lock(&p->state_mtx);
        p->state.connected = true;
        pthread_mutex_unlock(&p->state_mtx);

        pa_context_set_subscribe_callback(c, subscribe_cb, p);
        pa_subscription_mask_t mask = (pa_subscription_mask_t)(
            PA_SUBSCRIPTION_MASK_SINK |
            PA_SUBSCRIPTION_MASK_SOURCE |
            PA_SUBSCRIPTION_MASK_SINK_INPUT |
            PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT |
            PA_SUBSCRIPTION_MASK_CARD |
            PA_SUBSCRIPTION_MASK_SERVER
        );
        pa_operation *op = pa_context_subscribe(c, mask, NULL, NULL);
        if (op) pa_operation_unref(op);

        request_all_on_pa_thread(p, true);
        pa_threaded_mainloop_signal(p->ml, 0);
    } else if (st == PA_CONTEXT_FAILED || st == PA_CONTEXT_TERMINATED) {
        teardown_peak_stream_on_pa_thread(p);
        pthread_mutex_lock(&p->state_mtx);
        p->state.connected = false;
        p->state.ready = false;
        notify_wakeup_locked(p);
        pthread_mutex_unlock(&p->state_mtx);
        pa_threaded_mainloop_signal(p->ml, 0);
    }
}

CkMixerPulse *ck_mixer_pulse_create(bool include_monitor_sources) {
    CkMixerPulse *p = (CkMixerPulse *)calloc(1, sizeof(*p));
    if (!p) return NULL;

    p->wake_fds[0] = -1;
    p->wake_fds[1] = -1;
    p->include_monitors = include_monitor_sources;
    pthread_mutex_init(&p->state_mtx, NULL);

    if (pipe2(p->wake_fds, O_NONBLOCK | O_CLOEXEC) != 0) {
        pthread_mutex_destroy(&p->state_mtx);
        free(p);
        return NULL;
    }

    const char *disable_pa = getenv("CK_MIXER_NO_PULSE");
    if (disable_pa && strcmp(disable_pa, "1") == 0) {
        return p;
    }

    p->ml = pa_threaded_mainloop_new();
    if (!p->ml) return p;

    pa_mainloop_api *api = pa_threaded_mainloop_get_api(p->ml);
    pa_proplist *pl = pa_proplist_new();
    pa_proplist_sets(pl, PA_PROP_APPLICATION_NAME, "CK Volume Control");
    pa_proplist_sets(pl, PA_PROP_APPLICATION_ID, "org.ckcore.ck-mixer");
    pa_proplist_sets(pl, PA_PROP_APPLICATION_ICON_NAME, "multimedia-volume-control");
    p->ctx = pa_context_new_with_proplist(api, "CK Volume Control", pl);
    pa_proplist_free(pl);

    if (!p->ctx) {
        pa_threaded_mainloop_free(p->ml);
        p->ml = NULL;
        return p;
    }

    pa_context_set_state_callback(p->ctx, context_state_cb, p);
    if (pa_context_connect(p->ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0) {
        pa_context_unref(p->ctx);
        p->ctx = NULL;
        pa_threaded_mainloop_free(p->ml);
        p->ml = NULL;
        return p;
    }

    if (pa_threaded_mainloop_start(p->ml) < 0) {
        pa_context_disconnect(p->ctx);
        pa_context_unref(p->ctx);
        p->ctx = NULL;
        pa_threaded_mainloop_free(p->ml);
        p->ml = NULL;
    }
    return p;
}

void ck_mixer_pulse_destroy(CkMixerPulse *p) {
    if (!p) return;
    if (p->ml) {
        pa_threaded_mainloop_lock(p->ml);
        teardown_peak_stream_on_pa_thread(p);
        if (p->ctx) {
            pa_context_set_subscribe_callback(p->ctx, NULL, NULL);
            pa_context_set_state_callback(p->ctx, NULL, NULL);
            pa_context_disconnect(p->ctx);
            pa_context_unref(p->ctx);
            p->ctx = NULL;
        }
        pa_threaded_mainloop_unlock(p->ml);
        pa_threaded_mainloop_stop(p->ml);
        pa_threaded_mainloop_free(p->ml);
        p->ml = NULL;
    }
    if (p->wake_fds[0] >= 0) close(p->wake_fds[0]);
    if (p->wake_fds[1] >= 0) close(p->wake_fds[1]);
    pthread_mutex_destroy(&p->state_mtx);
    free(p);
}

int ck_mixer_pulse_get_wakeup_fd(const CkMixerPulse *p) {
    return p ? p->wake_fds[0] : -1;
}

void ck_mixer_pulse_snapshot(CkMixerPulse *p, CkPulseState *out_state) {
    if (!out_state) return;
    memset(out_state, 0, sizeof(*out_state));
    if (!p) return;

    char drain[64];
    while (p->wake_fds[0] >= 0 && read(p->wake_fds[0], drain, sizeof(drain)) > 0) {
        /* drain coalesced wakeup bytes */
    }

    pthread_mutex_lock(&p->state_mtx);
    p->wake_pending = false;
    *out_state = p->state;
    pthread_mutex_unlock(&p->state_mtx);
}

bool ck_mixer_pulse_wait_ready(CkMixerPulse *p, int timeout_ms) {
    if (!p || !p->ml || !p->ctx) return false;
    int step_ms = 20;
    int waited = 0;
    while (waited < timeout_ms) {
        bool rdy = false;
        bool dead = false;
        pthread_mutex_lock(&p->state_mtx);
        rdy = p->state.ready;
        pthread_mutex_unlock(&p->state_mtx);
        if (rdy) return true;

        pa_threaded_mainloop_lock(p->ml);
        pa_context_state_t st = p->ctx ? pa_context_get_state(p->ctx) : PA_CONTEXT_FAILED;
        dead = (st == PA_CONTEXT_FAILED || st == PA_CONTEXT_TERMINATED);
        pa_threaded_mainloop_unlock(p->ml);
        if (dead) return false;

        struct pollfd pfd = {.fd = p->wake_fds[0], .events = POLLIN};
        (void)poll(&pfd, 1, step_ms);
        waited += step_ms;
    }
    pthread_mutex_lock(&p->state_mtx);
    bool ok = p->state.connected;
    pthread_mutex_unlock(&p->state_mtx);
    return ok;
}

void ck_mixer_pulse_set_include_monitors(CkMixerPulse *p, bool include_monitors) {
    if (!p || !p->ml) return;
    pa_threaded_mainloop_lock(p->ml);
    p->include_monitors = include_monitors;
    request_sources_on_pa_thread(p);
    pa_threaded_mainloop_unlock(p->ml);
}

void ck_mixer_pulse_set_peak_source(CkMixerPulse *p, const char *source_name) {
    if (!p || !p->ml) return;
    pa_threaded_mainloop_lock(p->ml);
    pthread_mutex_lock(&p->state_mtx);
    copy_str(p->requested_peak_source, sizeof(p->requested_peak_source), source_name);
    pthread_mutex_unlock(&p->state_mtx);
    ensure_peak_stream_on_pa_thread(p);
    pa_threaded_mainloop_unlock(p->ml);
}

void ck_mixer_pulse_refresh(CkMixerPulse *p) {
    if (!p || !p->ml) return;
    pa_threaded_mainloop_lock(p->ml);
    request_all_on_pa_thread(p, false);
    pa_threaded_mainloop_unlock(p->ml);
}

static bool dispatch_op(CkMixerPulse *p, pa_operation *op) {
    if (!op) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    pa_operation_unref(op);
    pa_threaded_mainloop_unlock(p->ml);
    return true;
}

bool ck_mixer_pulse_set_default_sink(CkMixerPulse *p, const char *sink_name) {
    if (!p || !p->ml || !p->ctx || !sink_name || !sink_name[0]) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_default_sink(p->ctx, sink_name, NULL, NULL));
}

bool ck_mixer_pulse_set_sink_volume(CkMixerPulse *p, uint32_t sink_idx, uint8_t channels, int pct) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_cvolume cv;
    pct_to_cvol(pct, channels, &cv);
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_sink_volume_by_index(p->ctx, sink_idx, &cv, NULL, NULL));
}

bool ck_mixer_pulse_set_sink_mute(CkMixerPulse *p, uint32_t sink_idx, bool muted) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_sink_mute_by_index(p->ctx, sink_idx, muted ? 1 : 0, NULL, NULL));
}

bool ck_mixer_pulse_set_sink_port(CkMixerPulse *p, uint32_t sink_idx, const char *port_name) {
    if (!p || !p->ml || !p->ctx || !port_name || !port_name[0]) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_sink_port_by_index(p->ctx, sink_idx, port_name, NULL, NULL));
}

bool ck_mixer_pulse_set_default_source(CkMixerPulse *p, const char *source_name) {
    if (!p || !p->ml || !p->ctx || !source_name || !source_name[0]) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_default_source(p->ctx, source_name, NULL, NULL));
}

bool ck_mixer_pulse_set_source_volume(CkMixerPulse *p, uint32_t source_idx, uint8_t channels, int pct) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_cvolume cv;
    pct_to_cvol(pct, channels, &cv);
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_source_volume_by_index(p->ctx, source_idx, &cv, NULL, NULL));
}

bool ck_mixer_pulse_set_source_mute(CkMixerPulse *p, uint32_t source_idx, bool muted) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_source_mute_by_index(p->ctx, source_idx, muted ? 1 : 0, NULL, NULL));
}

bool ck_mixer_pulse_set_source_port(CkMixerPulse *p, uint32_t source_idx, const char *port_name) {
    if (!p || !p->ml || !p->ctx || !port_name || !port_name[0]) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_source_port_by_index(p->ctx, source_idx, port_name, NULL, NULL));
}

bool ck_mixer_pulse_set_sink_input_volume(CkMixerPulse *p, uint32_t idx, uint8_t channels, int pct) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_cvolume cv;
    pct_to_cvol(pct, channels, &cv);
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_sink_input_volume(p->ctx, idx, &cv, NULL, NULL));
}

bool ck_mixer_pulse_set_sink_input_mute(CkMixerPulse *p, uint32_t idx, bool muted) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_sink_input_mute(p->ctx, idx, muted ? 1 : 0, NULL, NULL));
}

bool ck_mixer_pulse_move_sink_input(CkMixerPulse *p, uint32_t idx, uint32_t target_sink_idx) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_move_sink_input_by_index(p->ctx, idx, target_sink_idx, NULL, NULL));
}

bool ck_mixer_pulse_set_source_output_volume(CkMixerPulse *p, uint32_t idx, uint8_t channels, int pct) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_cvolume cv;
    pct_to_cvol(pct, channels, &cv);
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_source_output_volume(p->ctx, idx, &cv, NULL, NULL));
}

bool ck_mixer_pulse_set_source_output_mute(CkMixerPulse *p, uint32_t idx, bool muted) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_source_output_mute(p->ctx, idx, muted ? 1 : 0, NULL, NULL));
}

bool ck_mixer_pulse_move_source_output(CkMixerPulse *p, uint32_t idx, uint32_t target_source_idx) {
    if (!p || !p->ml || !p->ctx) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_move_source_output_by_index(p->ctx, idx, target_source_idx, NULL, NULL));
}

bool ck_mixer_pulse_set_card_profile(CkMixerPulse *p, uint32_t card_idx, const char *profile_name) {
    if (!p || !p->ml || !p->ctx || !profile_name || !profile_name[0]) return false;
    pa_threaded_mainloop_lock(p->ml);
    if (pa_context_get_state(p->ctx) != PA_CONTEXT_READY) {
        pa_threaded_mainloop_unlock(p->ml);
        return false;
    }
    return dispatch_op(p, pa_context_set_card_profile_by_index(p->ctx, card_idx, profile_name, NULL, NULL));
}
