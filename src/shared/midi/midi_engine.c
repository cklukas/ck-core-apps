#define _POSIX_C_SOURCE 200809L

#include "midi_engine.h"
#include "soundfont_catalog.h"

#include <alsa/asoundlib.h>
#include <errno.h>
#include <fluidsynth.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

struct CkMidiEngine {
    pthread_mutex_t lock;
    pthread_cond_t reload_cv;
    pthread_t worker;
    pthread_t reload_worker;
    bool worker_running;
    bool reload_worker_running;
    bool quit_requested;
    bool reload_pending;
    bool resync_clock;
    uint64_t cfg_generation;

    CkMidiConfig cfg;

    /* Owned deep copy of loaded song */
    CkSmfSong song;
    bool has_song;
    size_t event_cursor;

    /* Active backend */
    bool using_alsa_seq;
    bool headless_audio;
    fluid_settings_t *fl_settings;
    fluid_synth_t *fl_synth;
    fluid_audio_driver_t *fl_adriver;
    int fl_sfont_id;
    char loaded_sf_path[1024];

    snd_seq_t *seq;
    int seq_src_port;
    int seq_dst_client;
    int seq_dst_port;

    /* Live transport & channel state */
    bool playing;
    bool paused;
    bool loop;
    uint64_t position_us;
    double current_bpm;
    uint8_t ch_prog[16];
    double ch_level[16];
    bool ch_muted[16];
    bool ch_solo[16];
    uint8_t active_vel[16][128];
    char backend_label[160];
    char last_error[160];
};

static uint64_t monotonic_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000L);
}

static void quiet_fluid_log(int level, const char *message, void *data)
{
    (void)level;
    (void)message;
    (void)data;
}

static void silence_fluidsynth_logs_once(void)
{
    static bool done = false;
    if (!done) {
        fluid_set_log_function(FLUID_WARN, quiet_fluid_log, NULL);
        fluid_set_log_function(FLUID_INFO, quiet_fluid_log, NULL);
        fluid_set_log_function(FLUID_DBG, quiet_fluid_log, NULL);
        done = true;
    }
}

int ck_midi_list_alsa_ports(CkAlsaMidiPort out_ports[], int max_ports)
{
    if (!out_ports || max_ports <= 0) return 0;
    snd_seq_t *seq = NULL;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_DUPLEX, SND_SEQ_NONBLOCK) < 0 || !seq) {
        return 0;
    }
    int self_client = snd_seq_client_id(seq);

    snd_seq_client_info_t *cinfo = NULL;
    snd_seq_port_info_t *pinfo = NULL;
    snd_seq_client_info_alloca(&cinfo);
    snd_seq_port_info_alloca(&pinfo);

    int count = 0;
    snd_seq_client_info_set_client(cinfo, -1);
    while (snd_seq_query_next_client(seq, cinfo) >= 0 && count < max_ports) {
        int client = snd_seq_client_info_get_client(cinfo);
        if (client == SND_SEQ_CLIENT_SYSTEM || client == self_client) continue;

        const char *cname = snd_seq_client_info_get_name(cinfo);
        if (!cname) cname = "";
        if (strcmp(cname, "CK Core MIDI") == 0) continue;

        snd_seq_port_info_set_client(pinfo, client);
        snd_seq_port_info_set_port(pinfo, -1);
        while (snd_seq_query_next_port(seq, pinfo) >= 0 && count < max_ports) {
            unsigned int cap = snd_seq_port_info_get_capability(pinfo);
            unsigned int req = SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE;
            if ((cap & req) != req) continue;
            if (cap & SND_SEQ_PORT_CAP_NO_EXPORT) continue;

            int port = snd_seq_port_info_get_port(pinfo);
            const char *pname = snd_seq_port_info_get_name(pinfo);
            if (!pname) pname = "";
            unsigned int ptype = snd_seq_port_info_get_type(pinfo);

            CkAlsaMidiPort *dst = &out_ports[count++];
            memset(dst, 0, sizeof(*dst));
            dst->client = client;
            dst->port = port;
            snprintf(dst->addr, sizeof(dst->addr), "%d:%d", client, port);
            snprintf(dst->client_name, sizeof(dst->client_name), "%s", cname);
            snprintf(dst->port_name, sizeof(dst->port_name), "%s", pname);
            dst->is_midi_through = (strncasecmp(cname, "Midi Through", 12) == 0);
            dst->is_ck_daemon = (strcmp(cname, "CK Core Synth") == 0);
            dst->is_hardware = ((ptype & SND_SEQ_PORT_TYPE_HARDWARE) != 0) && !dst->is_midi_through;

            if (strcmp(cname, pname) == 0 || pname[0] == '\0') {
                snprintf(dst->display_name, sizeof(dst->display_name), "%d:%d %s%s",
                         client, port, cname, dst->is_hardware ? " [HW]" : "");
            } else {
                snprintf(dst->display_name, sizeof(dst->display_name), "%d:%d %s - %s%s",
                         client, port, cname, pname, dst->is_hardware ? " [HW]" : "");
            }
        }
    }

    snd_seq_close(seq);
    return count;
}

static int select_alsa_port_index(const CkMidiConfig *cfg, const CkAlsaMidiPort ports[], int count)
{
    if (count <= 0) return -1;
    if (cfg->output_mode == CK_MIDI_OUT_AUTO) {
        for (int i = 0; i < count; ++i) {
            if (ports[i].is_hardware) return i;
        }
        return -1;
    }
    if (cfg->output_mode == CK_MIDI_OUT_ALSA_SEQ) {
        if (cfg->alsa_port[0]) {
            for (int i = 0; i < count; ++i) {
                if (strcmp(ports[i].addr, cfg->alsa_port) == 0) return i;
            }
        }
        if (cfg->alsa_port_name[0]) {
            for (int i = 0; i < count; ++i) {
                if (strcmp(ports[i].port_name, cfg->alsa_port_name) == 0 ||
                    strcmp(ports[i].client_name, cfg->alsa_port_name) == 0) {
                    return i;
                }
            }
        }
    }
    return -1;
}

void ck_midi_describe_resolved_output(const CkMidiConfig *cfg, char *buf, size_t len, bool *out_is_hw)
{
    if (!buf || len == 0) return;
    if (out_is_hw) *out_is_hw = false;

    CkAlsaMidiPort ports[CK_MAX_ALSA_MIDI_PORTS];
    int nports = ck_midi_list_alsa_ports(ports, CK_MAX_ALSA_MIDI_PORTS);
    int idx = select_alsa_port_index(cfg, ports, nports);

    if (idx >= 0) {
        if (out_is_hw) *out_is_hw = ports[idx].is_hardware;
        snprintf(buf, len, "%s %s", ports[idx].is_hardware ? "Hardware MIDI:" : "ALSA MIDI:",
                 ports[idx].display_name);
        return;
    }

    if (cfg->output_mode == CK_MIDI_OUT_ALSA_SEQ) {
        snprintf(buf, len, "ALSA Port %s (disconnected)",
                 cfg->alsa_port[0] ? cfg->alsa_port : "none");
        return;
    }

    char sf_path[1024];
    if (ck_soundfont_resolve_active_path(cfg, sf_path, sizeof(sf_path))) {
        const char *base = strrchr(sf_path, '/');
        base = base ? (base + 1) : sf_path;
        snprintf(buf, len, "FluidSynth (%s)", base);
    } else {
        snprintf(buf, len, "FluidSynth (No SoundFont installed)");
    }
}

static bool channel_is_audible(const CkMidiEngine *eng, int ch)
{
    if (ch < 0 || ch >= 16) return false;
    bool any_solo = false;
    for (int i = 0; i < 16; ++i) {
        if (eng->ch_solo[i]) {
            any_solo = true;
            break;
        }
    }
    if (any_solo) {
        return eng->ch_solo[ch] && !eng->ch_muted[ch];
    }
    return !eng->ch_muted[ch];
}

static void backend_all_notes_off_locked(CkMidiEngine *eng)
{
    memset(eng->active_vel, 0, sizeof(eng->active_vel));
    if (eng->using_alsa_seq && eng->seq) {
        for (int ch = 0; ch < 16; ++ch) {
            snd_seq_event_t ev;
            snd_seq_ev_clear(&ev);
            snd_seq_ev_set_source(&ev, eng->seq_src_port);
            snd_seq_ev_set_subs(&ev);
            snd_seq_ev_set_direct(&ev);
            snd_seq_ev_set_controller(&ev, ch, 123, 0);
            snd_seq_event_output(eng->seq, &ev);
            snd_seq_ev_set_controller(&ev, ch, 120, 0);
            snd_seq_event_output(eng->seq, &ev);
        }
        snd_seq_drain_output(eng->seq);
    } else if (eng->fl_synth) {
        fluid_synth_all_notes_off(eng->fl_synth, -1);
        fluid_synth_all_sounds_off(eng->fl_synth, -1);
    }
}

static void backend_channel_notes_off_locked(CkMidiEngine *eng, int ch)
{
    if (ch < 0 || ch >= 16) return;
    memset(eng->active_vel[ch], 0, sizeof(eng->active_vel[ch]));
    if (eng->using_alsa_seq && eng->seq) {
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_seq_ev_set_source(&ev, eng->seq_src_port);
        snd_seq_ev_set_subs(&ev);
        snd_seq_ev_set_direct(&ev);
        snd_seq_ev_set_controller(&ev, ch, 123, 0);
        snd_seq_event_output_direct(eng->seq, &ev);
    } else if (eng->fl_synth) {
        fluid_synth_all_notes_off(eng->fl_synth, ch);
    }
}

static void backend_send_gm_reset_locked(CkMidiEngine *eng)
{
    static const uint8_t gm_on[] = { 0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 };
    if (eng->using_alsa_seq && eng->seq) {
        snd_seq_event_t ev;
        snd_seq_ev_clear(&ev);
        snd_seq_ev_set_source(&ev, eng->seq_src_port);
        snd_seq_ev_set_subs(&ev);
        snd_seq_ev_set_direct(&ev);
        snd_seq_ev_set_sysex(&ev, sizeof(gm_on), (void *)gm_on);
        snd_seq_event_output_direct(eng->seq, &ev);
    } else if (eng->fl_synth) {
        fluid_synth_system_reset(eng->fl_synth);
    }
}

typedef struct {
    bool ok;
    bool using_alsa_seq;
    bool headless_audio;
    bool wants_audio_driver;
    fluid_settings_t *fl_settings;
    fluid_synth_t *fl_synth;
    fluid_audio_driver_t *fl_adriver;
    int fl_sfont_id;
    char loaded_sf_path[1024];
    snd_seq_t *seq;
    int seq_src_port;
    int seq_dst_client;
    int seq_dst_port;
    char backend_label[160];
    char last_error[160];
} PreparedBackend;

static fluid_audio_driver_t *open_fluid_audio_driver_for_synth(fluid_settings_t *settings,
                                                               fluid_synth_t *synth)
{
    fluid_audio_driver_t *adriver = NULL;
    static const char *const preferred_drivers[] = { "pulseaudio", "pipewire", "alsa" };
    for (size_t di = 0; di < sizeof(preferred_drivers) / sizeof(preferred_drivers[0]) && !adriver; ++di) {
        if (fluid_settings_setstr(settings, "audio.driver", preferred_drivers[di]) == FLUID_OK) {
            adriver = new_fluid_audio_driver(settings, synth);
        }
    }
    if (!adriver) {
        adriver = new_fluid_audio_driver(settings, synth);
    }
    return adriver;
}

static void destroy_prepared_backend(PreparedBackend *p)
{
    if (!p) return;
    if (p->seq) {
        if (p->seq_src_port >= 0 && p->seq_dst_client >= 0) {
            snd_seq_disconnect_to(p->seq, p->seq_src_port, p->seq_dst_client, p->seq_dst_port);
        }
        snd_seq_close(p->seq);
        p->seq = NULL;
    }
    if (p->fl_adriver) {
        delete_fluid_audio_driver(p->fl_adriver);
        p->fl_adriver = NULL;
    }
    if (p->fl_synth) {
        delete_fluid_synth(p->fl_synth);
        p->fl_synth = NULL;
    }
    if (p->fl_settings) {
        delete_fluid_settings(p->fl_settings);
        p->fl_settings = NULL;
    }
    p->fl_sfont_id = -1;
}

static bool prepare_backend_unlocked(const CkMidiConfig *cfg, PreparedBackend *out)
{
    memset(out, 0, sizeof(*out));
    out->seq_src_port = -1;
    out->seq_dst_client = -1;
    out->seq_dst_port = -1;
    out->fl_sfont_id = -1;

    CkAlsaMidiPort ports[CK_MAX_ALSA_MIDI_PORTS];
    int nports = ck_midi_list_alsa_ports(ports, CK_MAX_ALSA_MIDI_PORTS);
    int idx = select_alsa_port_index(cfg, ports, nports);

    if (idx >= 0) {
        snd_seq_t *seq = NULL;
        if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_OUTPUT, 0) >= 0 && seq) {
            snd_seq_set_client_name(seq, "CK Core MIDI");
            int sport = snd_seq_create_simple_port(seq, "Output",
                                                   SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                                                   SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
            if (sport >= 0 &&
                snd_seq_connect_to(seq, sport, ports[idx].client, ports[idx].port) >= 0) {
                out->seq = seq;
                out->seq_src_port = sport;
                out->seq_dst_client = ports[idx].client;
                out->seq_dst_port = ports[idx].port;
                out->using_alsa_seq = true;
                snprintf(out->backend_label, sizeof(out->backend_label), "%s: %d:%d %s",
                         ports[idx].is_hardware ? "HW" : "ALSA",
                         ports[idx].client, ports[idx].port, ports[idx].client_name);
                out->ok = true;
                return true;
            }
            snd_seq_close(seq);
        }
        if (cfg->output_mode == CK_MIDI_OUT_ALSA_SEQ) {
            snprintf(out->last_error, sizeof(out->last_error),
                     "Failed to connect to ALSA MIDI port %s", ports[idx].addr);
            snprintf(out->backend_label, sizeof(out->backend_label), "ALSA Error");
            return false;
        }
    } else if (cfg->output_mode == CK_MIDI_OUT_ALSA_SEQ) {
        snprintf(out->last_error, sizeof(out->last_error),
                 "ALSA MIDI port %s is not connected",
                 cfg->alsa_port[0] ? cfg->alsa_port : "(none)");
        snprintf(out->backend_label, sizeof(out->backend_label), "Port Disconnected");
        return false;
    }

    /* Set up FluidSynth software wavetable backend */
    silence_fluidsynth_logs_once();
    char sf_path[1024];
    if (!ck_soundfont_resolve_active_path(cfg, sf_path, sizeof(sf_path))) {
        snprintf(out->last_error, sizeof(out->last_error),
                 "No General MIDI SoundFont (.sf2/.sf3) found - open Sound & MIDI to download one");
        snprintf(out->backend_label, sizeof(out->backend_label), "No SoundFont");
        return false;
    }

    fluid_settings_t *settings = new_fluid_settings();
    if (!settings) {
        snprintf(out->last_error, sizeof(out->last_error), "Failed to allocate FluidSynth settings");
        return false;
    }

    double gain = (double)cfg->gain_percent / 100.0;
    if (gain < 0.1) gain = 0.1;
    if (gain > 2.0) gain = 2.0;

    fluid_settings_setnum(settings, "synth.gain", gain);
    fluid_settings_setnum(settings, "synth.sample-rate", 48000.0);
    fluid_settings_setint(settings, "synth.polyphony", 256);
    fluid_settings_setint(settings, "audio.period-size", 2048);
    fluid_settings_setint(settings, "audio.periods", 4);
    fluid_settings_setint(settings, "synth.reverb.active", cfg->reverb ? 1 : 0);
    fluid_settings_setint(settings, "synth.chorus.active", cfg->chorus ? 1 : 0);

    fluid_synth_t *synth = new_fluid_synth(settings);
    if (!synth) {
        delete_fluid_settings(settings);
        snprintf(out->last_error, sizeof(out->last_error), "Failed to initialize FluidSynth engine");
        return false;
    }

    int sf_id = fluid_synth_sfload(synth, sf_path, 1);
    if (sf_id == FLUID_FAILED) {
        delete_fluid_synth(synth);
        delete_fluid_settings(settings);
        snprintf(out->last_error, sizeof(out->last_error), "Failed to load SoundFont: %.120s", sf_path);
        return false;
    }

    out->wants_audio_driver = (getenv("CK_MIDI_FORCE_HEADLESS") == NULL);
    fluid_audio_driver_t *adriver = NULL;
    if (out->wants_audio_driver) {
        adriver = open_fluid_audio_driver_for_synth(settings, synth);
    }

    out->fl_settings = settings;
    out->fl_synth = synth;
    out->fl_adriver = adriver;
    out->fl_sfont_id = sf_id;
    out->headless_audio = (adriver == NULL);
    snprintf(out->loaded_sf_path, sizeof(out->loaded_sf_path), "%s", sf_path);

    const char *base = strrchr(sf_path, '/');
    base = base ? (base + 1) : sf_path;
    if (out->headless_audio) {
        snprintf(out->backend_label, sizeof(out->backend_label), "FluidSynth (Headless, %.120s)", base);
    } else {
        snprintf(out->backend_label, sizeof(out->backend_label), "FluidSynth (%.120s)", base);
    }
    out->ok = true;
    return true;
}

static void detach_backend_locked(CkMidiEngine *eng, PreparedBackend *old_out)
{
    backend_all_notes_off_locked(eng);
    if (old_out) {
        memset(old_out, 0, sizeof(*old_out));
        old_out->seq = eng->seq;
        old_out->seq_src_port = eng->seq_src_port;
        old_out->seq_dst_client = eng->seq_dst_client;
        old_out->seq_dst_port = eng->seq_dst_port;
        old_out->fl_adriver = eng->fl_adriver;
        old_out->fl_synth = eng->fl_synth;
        old_out->fl_settings = eng->fl_settings;
        old_out->fl_sfont_id = eng->fl_sfont_id;
    }
    eng->seq = NULL;
    eng->seq_src_port = -1;
    eng->seq_dst_client = -1;
    eng->seq_dst_port = -1;
    eng->using_alsa_seq = false;
    eng->fl_adriver = NULL;
    eng->fl_synth = NULL;
    eng->fl_settings = NULL;
    eng->fl_sfont_id = -1;
    eng->headless_audio = false;
    eng->loaded_sf_path[0] = '\0';
}

static void teardown_backend_locked(CkMidiEngine *eng)
{
    PreparedBackend old_b;
    detach_backend_locked(eng, &old_b);
    destroy_prepared_backend(&old_b);
}

static void install_prepared_backend_locked(CkMidiEngine *eng, PreparedBackend *p)
{
    eng->using_alsa_seq = p->using_alsa_seq;
    eng->headless_audio = p->headless_audio;
    eng->fl_settings = p->fl_settings;
    eng->fl_synth = p->fl_synth;
    eng->fl_adriver = p->fl_adriver;
    eng->fl_sfont_id = p->fl_sfont_id;
    snprintf(eng->loaded_sf_path, sizeof(eng->loaded_sf_path), "%s", p->loaded_sf_path);
    eng->seq = p->seq;
    eng->seq_src_port = p->seq_src_port;
    eng->seq_dst_client = p->seq_dst_client;
    eng->seq_dst_port = p->seq_dst_port;
    snprintf(eng->backend_label, sizeof(eng->backend_label), "%s", p->backend_label);
    eng->last_error[0] = '\0';

    /* Ownership transferred to eng */
    memset(p, 0, sizeof(*p));
    p->seq_src_port = -1;
    p->seq_dst_client = -1;
    p->seq_dst_port = -1;
    p->fl_sfont_id = -1;
}

static bool setup_backend_locked(CkMidiEngine *eng)
{
    teardown_backend_locked(eng);
    eng->last_error[0] = '\0';

    PreparedBackend prep;
    if (!prepare_backend_unlocked(&eng->cfg, &prep)) {
        snprintf(eng->last_error, sizeof(eng->last_error), "%s", prep.last_error);
        snprintf(eng->backend_label, sizeof(eng->backend_label), "%s", prep.backend_label);
        destroy_prepared_backend(&prep);
        return false;
    }
    install_prepared_backend_locked(eng, &prep);
    backend_send_gm_reset_locked(eng);
    return true;
}

static void dispatch_event_locked(CkMidiEngine *eng, const CkMidiEvent *ev, bool skip_notes)
{
    uint8_t ch = ev->channel & 0x0Fu;

    if (ev->type == CK_MIDI_EV_TEMPO && ev->aux > 0) {
        eng->current_bpm = 60000000.0 / (double)ev->aux;
        return;
    }
    if (ev->type == CK_MIDI_EV_PROGRAM_CHANGE) {
        eng->ch_prog[ch] = ev->data1 & 0x7Fu;
    }

    if (skip_notes && (ev->type == CK_MIDI_EV_NOTE_ON || ev->type == CK_MIDI_EV_NOTE_OFF ||
                       ev->type == CK_MIDI_EV_POLY_PRESSURE || ev->type == CK_MIDI_EV_CHANNEL_PRESSURE)) {
        return;
    }

    if (ev->type == CK_MIDI_EV_NOTE_OFF) {
        eng->active_vel[ch][ev->data1 & 0x7Fu] = 0;
    } else if (ev->type == CK_MIDI_EV_NOTE_ON) {
        if (ev->data2 > 0) {
            if (!channel_is_audible(eng, ch)) {
                eng->active_vel[ch][ev->data1 & 0x7Fu] = 0;
                return;
            }
            eng->active_vel[ch][ev->data1 & 0x7Fu] = ev->data2 & 0x7Fu;
            if ((double)ev->data2 > eng->ch_level[ch]) {
                eng->ch_level[ch] = (double)ev->data2;
            }
        } else {
            eng->active_vel[ch][ev->data1 & 0x7Fu] = 0;
        }
    } else if (ev->type == CK_MIDI_EV_CONTROL_CHANGE &&
               (ev->data1 == 120 || ev->data1 == 123)) {
        memset(eng->active_vel[ch], 0, sizeof(eng->active_vel[ch]));
    }

    if (eng->using_alsa_seq && eng->seq) {
        snd_seq_event_t sev;
        snd_seq_ev_clear(&sev);
        snd_seq_ev_set_source(&sev, eng->seq_src_port);
        snd_seq_ev_set_subs(&sev);
        snd_seq_ev_set_direct(&sev);

        switch ((CkMidiEventType)ev->type) {
            case CK_MIDI_EV_NOTE_OFF:
                snd_seq_ev_set_noteoff(&sev, ch, ev->data1, ev->data2);
                break;
            case CK_MIDI_EV_NOTE_ON:
                snd_seq_ev_set_noteon(&sev, ch, ev->data1, ev->data2);
                break;
            case CK_MIDI_EV_POLY_PRESSURE:
                snd_seq_ev_set_keypress(&sev, ch, ev->data1, ev->data2);
                break;
            case CK_MIDI_EV_CONTROL_CHANGE:
                snd_seq_ev_set_controller(&sev, ch, ev->data1, ev->data2);
                break;
            case CK_MIDI_EV_PROGRAM_CHANGE:
                snd_seq_ev_set_pgmchange(&sev, ch, ev->data1);
                break;
            case CK_MIDI_EV_CHANNEL_PRESSURE:
                snd_seq_ev_set_chanpress(&sev, ch, ev->data1);
                break;
            case CK_MIDI_EV_PITCH_BEND: {
                int bend = ((int)ev->data2 << 7) | (int)ev->data1;
                snd_seq_ev_set_pitchbend(&sev, ch, bend - 8192);
                break;
            }
            case CK_MIDI_EV_SYSEX:
                if (eng->song.sysex_pool && ev->aux + ev->sysex_len <= eng->song.sysex_len) {
                    snd_seq_ev_set_sysex(&sev, ev->sysex_len, eng->song.sysex_pool + ev->aux);
                } else {
                    return;
                }
                break;
            default:
                return;
        }
        snd_seq_event_output_direct(eng->seq, &sev);
    } else if (eng->fl_synth) {
        switch ((CkMidiEventType)ev->type) {
            case CK_MIDI_EV_NOTE_OFF:
                fluid_synth_noteoff(eng->fl_synth, ch, ev->data1);
                break;
            case CK_MIDI_EV_NOTE_ON:
                fluid_synth_noteon(eng->fl_synth, ch, ev->data1, ev->data2);
                break;
            case CK_MIDI_EV_POLY_PRESSURE:
                fluid_synth_key_pressure(eng->fl_synth, ch, ev->data1, ev->data2);
                break;
            case CK_MIDI_EV_CONTROL_CHANGE:
                fluid_synth_cc(eng->fl_synth, ch, ev->data1, ev->data2);
                break;
            case CK_MIDI_EV_PROGRAM_CHANGE:
                fluid_synth_program_change(eng->fl_synth, ch, ev->data1);
                break;
            case CK_MIDI_EV_CHANNEL_PRESSURE:
                fluid_synth_channel_pressure(eng->fl_synth, ch, ev->data1);
                break;
            case CK_MIDI_EV_PITCH_BEND: {
                int bend = ((int)ev->data2 << 7) | (int)ev->data1;
                fluid_synth_pitch_bend(eng->fl_synth, ch, bend);
                break;
            }
            case CK_MIDI_EV_SYSEX:
                if (eng->song.sysex_pool && ev->aux + ev->sysex_len <= eng->song.sysex_len &&
                    ev->sysex_len >= 2) {
                    const uint8_t *p = eng->song.sysex_pool + ev->aux;
                    size_t slen = ev->sysex_len;
                    if (p[0] == 0xF0u) { p++; slen--; }
                    if (slen > 0 && p[slen - 1] == 0xF7u) { slen--; }
                    if (slen > 0) {
                        fluid_synth_sysex(eng->fl_synth, (const char *)p, (int)slen,
                                          NULL, NULL, NULL, 0);
                    }
                }
                break;
            default:
                break;
        }
    }
}

static void replay_controllers_to_us_locked(CkMidiEngine *eng, uint64_t target_us)
{
    backend_all_notes_off_locked(eng);
    eng->current_bpm = eng->has_song ? eng->song.initial_bpm : 120.0;
    for (int ch = 0; ch < 16; ++ch) {
        eng->ch_prog[ch] = eng->has_song ? eng->song.initial_programs[ch] : 0;
        eng->ch_level[ch] = 0.0;
    }

    size_t idx = 0;
    while (idx < eng->song.event_count && eng->song.events[idx].time_us < target_us) {
        dispatch_event_locked(eng, &eng->song.events[idx], true);
        idx++;
    }
    eng->event_cursor = idx;
    eng->position_us = target_us;
}

static void retrigger_held_notes_locked(CkMidiEngine *eng, const uint8_t held[16][128])
{
    for (int ch = 0; ch < 16; ++ch) {
        if (!channel_is_audible(eng, ch)) continue;
        for (int note = 0; note < 128; ++note) {
            uint8_t vel = held[ch][note];
            if (vel == 0) continue;
            eng->active_vel[ch][note] = vel;
            if ((double)vel > eng->ch_level[ch]) {
                eng->ch_level[ch] = (double)vel;
            }
            if (eng->using_alsa_seq && eng->seq) {
                snd_seq_event_t sev;
                snd_seq_ev_clear(&sev);
                snd_seq_ev_set_source(&sev, eng->seq_src_port);
                snd_seq_ev_set_subs(&sev);
                snd_seq_ev_set_direct(&sev);
                snd_seq_ev_set_noteon(&sev, ch, (unsigned char)note, vel);
                snd_seq_event_output_direct(eng->seq, &sev);
            } else if (eng->fl_synth) {
                fluid_synth_noteon(eng->fl_synth, ch, note, vel);
            }
        }
    }
}

static void *reload_worker_fn(void *arg)
{
    CkMidiEngine *eng = (CkMidiEngine *)arg;

    pthread_mutex_lock(&eng->lock);
    while (!eng->quit_requested) {
        while (!eng->quit_requested && !eng->reload_pending) {
            pthread_cond_wait(&eng->reload_cv, &eng->lock);
        }
        if (eng->quit_requested) break;

        uint64_t my_gen = eng->cfg_generation;
        CkMidiConfig snap_cfg = eng->cfg;
        bool snap_playing = eng->playing;
        eng->reload_pending = false;
        pthread_mutex_unlock(&eng->lock);

        if (!snap_playing) {
            pthread_mutex_lock(&eng->lock);
            continue;
        }

        /* Prepare the new FluidSynth / ALSA backend completely outside eng->lock
         * so ongoing loop playback and UI rendering never stall while decoding SF3/SF2. */
        PreparedBackend prep;
        prepare_backend_unlocked(&snap_cfg, &prep);

        PreparedBackend old_b = {0};
        old_b.seq_src_port = -1;
        old_b.seq_dst_client = -1;
        old_b.seq_dst_port = -1;
        old_b.fl_sfont_id = -1;

        pthread_mutex_lock(&eng->lock);
        if (eng->quit_requested || my_gen != eng->cfg_generation || !eng->playing) {
            pthread_mutex_unlock(&eng->lock);
            destroy_prepared_backend(&prep);
            pthread_mutex_lock(&eng->lock);
            if (!eng->playing && !eng->reload_pending && my_gen == eng->cfg_generation) {
                bool is_hw = false;
                ck_midi_describe_resolved_output(&eng->cfg, eng->backend_label,
                                                 sizeof(eng->backend_label), &is_hw);
            }
            continue;
        }

        uint8_t held[16][128];
        memcpy(held, eng->active_vel, sizeof(held));
        uint64_t saved_pos = eng->position_us;
        bool was_paused = eng->paused;
        bool retry_exclusive_audio = (prep.ok && !prep.using_alsa_seq &&
                                      prep.wants_audio_driver && prep.fl_adriver == NULL);

        detach_backend_locked(eng, &old_b);

        if (retry_exclusive_audio) {
            pthread_mutex_unlock(&eng->lock);
            destroy_prepared_backend(&old_b);
            prep.fl_adriver = open_fluid_audio_driver_for_synth(prep.fl_settings, prep.fl_synth);
            prep.headless_audio = (prep.fl_adriver == NULL);
            if (!prep.headless_audio) {
                const char *base = strrchr(prep.loaded_sf_path, '/');
                base = base ? (base + 1) : prep.loaded_sf_path;
                snprintf(prep.backend_label, sizeof(prep.backend_label), "FluidSynth (%.120s)", base);
            }
            pthread_mutex_lock(&eng->lock);
            if (eng->quit_requested || my_gen != eng->cfg_generation || !eng->playing) {
                pthread_mutex_unlock(&eng->lock);
                destroy_prepared_backend(&prep);
                pthread_mutex_lock(&eng->lock);
                continue;
            }
        }

        if (prep.ok) {
            install_prepared_backend_locked(eng, &prep);
            if (eng->has_song) {
                backend_send_gm_reset_locked(eng);
                replay_controllers_to_us_locked(eng, saved_pos);
                if (!was_paused) {
                    retrigger_held_notes_locked(eng, held);
                }
            }
            eng->resync_clock = true;
        } else {
            snprintf(eng->last_error, sizeof(eng->last_error), "%s", prep.last_error);
            snprintf(eng->backend_label, sizeof(eng->backend_label), "%s", prep.backend_label);
            eng->playing = false;
            eng->paused = false;
        }
        pthread_mutex_unlock(&eng->lock);

        destroy_prepared_backend(&old_b);
        destroy_prepared_backend(&prep);
        pthread_mutex_lock(&eng->lock);
    }
    pthread_mutex_unlock(&eng->lock);
    return NULL;
}

static void *playback_worker_fn(void *arg)
{
    CkMidiEngine *eng = (CkMidiEngine *)arg;
    uint64_t last_tick_us = monotonic_us();
    int16_t discard_pcm[512 * 2];

    for (;;) {
        struct timespec req = { .tv_sec = 0, .tv_nsec = 2000000L }; /* 2 ms */
        nanosleep(&req, NULL);

        pthread_mutex_lock(&eng->lock);
        if (eng->quit_requested) {
            pthread_mutex_unlock(&eng->lock);
            break;
        }

        uint64_t now_us = monotonic_us();
        uint64_t dt_us = 0;
        if (eng->resync_clock) {
            eng->resync_clock = false;
            last_tick_us = now_us;
        } else {
            dt_us = (now_us >= last_tick_us) ? (now_us - last_tick_us) : 0;
            if (dt_us > 100000ULL) dt_us = 100000ULL;
            last_tick_us = now_us;
        }

        /* Decay channel meter peaks smoothly (~240 velocity units/sec) */
        double decay = (double)dt_us * 0.00024;
        for (int ch = 0; ch < 16; ++ch) {
            if (eng->ch_level[ch] > decay) {
                eng->ch_level[ch] -= decay;
            } else {
                eng->ch_level[ch] = 0.0;
            }
        }

        if (eng->playing && !eng->paused && eng->has_song) {
            eng->position_us += dt_us;
            while (eng->event_cursor < eng->song.event_count &&
                   eng->song.events[eng->event_cursor].time_us <= eng->position_us) {
                dispatch_event_locked(eng, &eng->song.events[eng->event_cursor], false);
                eng->event_cursor++;
            }

            if (eng->headless_audio && eng->fl_synth) {
                int frames = (int)((dt_us * 44100ULL) / 1000000ULL);
                while (frames > 0) {
                    int chunk = frames > 512 ? 512 : frames;
                    fluid_synth_write_s16(eng->fl_synth, chunk,
                                          discard_pcm, 0, 2, discard_pcm, 1, 2);
                    frames -= chunk;
                }
            }

            if (eng->position_us >= eng->song.duration_us &&
                eng->event_cursor >= eng->song.event_count) {
                if (eng->loop && eng->song.duration_us > 0) {
                    backend_send_gm_reset_locked(eng);
                    replay_controllers_to_us_locked(eng, 0);
                } else {
                    backend_all_notes_off_locked(eng);
                    eng->playing = false;
                    eng->paused = false;
                    eng->position_us = 0;
                    eng->event_cursor = 0;
                    for (int ch = 0; ch < 16; ++ch) eng->ch_level[ch] = 0.0;
                }
            }
        }
        pthread_mutex_unlock(&eng->lock);
    }
    return NULL;
}

CkMidiEngine *ck_midi_engine_create(const CkMidiConfig *cfg)
{
    CkMidiEngine *eng = calloc(1, sizeof(*eng));
    if (!eng) return NULL;
    pthread_mutex_init(&eng->lock, NULL);
    pthread_cond_init(&eng->reload_cv, NULL);
    eng->seq_src_port = -1;
    eng->seq_dst_client = -1;
    eng->seq_dst_port = -1;
    eng->fl_sfont_id = -1;
    eng->current_bpm = 120.0;

    if (cfg) {
        eng->cfg = *cfg;
    } else {
        ck_midi_config_load(&eng->cfg);
    }

    /* Pre-populate initial backend label without opening audio device until play */
    bool is_hw = false;
    ck_midi_describe_resolved_output(&eng->cfg, eng->backend_label, sizeof(eng->backend_label), &is_hw);

    if (pthread_create(&eng->worker, NULL, playback_worker_fn, eng) == 0) {
        eng->worker_running = true;
    }
    if (pthread_create(&eng->reload_worker, NULL, reload_worker_fn, eng) == 0) {
        eng->reload_worker_running = true;
    }
    return eng;
}

void ck_midi_engine_destroy(CkMidiEngine *eng)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->quit_requested = true;
    eng->reload_pending = false;
    pthread_cond_broadcast(&eng->reload_cv);
    pthread_mutex_unlock(&eng->lock);

    if (eng->worker_running) {
        pthread_join(eng->worker, NULL);
        eng->worker_running = false;
    }
    if (eng->reload_worker_running) {
        pthread_join(eng->reload_worker, NULL);
        eng->reload_worker_running = false;
    }

    pthread_mutex_lock(&eng->lock);
    teardown_backend_locked(eng);
    ck_smf_free(&eng->song);
    pthread_mutex_unlock(&eng->lock);
    pthread_cond_destroy(&eng->reload_cv);
    pthread_mutex_destroy(&eng->lock);
    free(eng);
}

static bool clone_song(const CkSmfSong *src, CkSmfSong *dst)
{
    memset(dst, 0, sizeof(*dst));
    if (!src) return false;
    *dst = *src;
    dst->events = NULL;
    dst->sysex_pool = NULL;
    dst->texts = NULL;
    dst->event_cap = src->event_count;
    dst->sysex_cap = src->sysex_len;
    dst->text_cap = src->text_count;

    if (src->event_count > 0) {
        dst->events = malloc(src->event_count * sizeof(CkMidiEvent));
        if (!dst->events) return false;
        memcpy(dst->events, src->events, src->event_count * sizeof(CkMidiEvent));
    }
    if (src->sysex_len > 0) {
        dst->sysex_pool = malloc(src->sysex_len);
        if (!dst->sysex_pool) {
            ck_smf_free(dst);
            return false;
        }
        memcpy(dst->sysex_pool, src->sysex_pool, src->sysex_len);
    }
    if (src->text_count > 0) {
        dst->texts = malloc(src->text_count * sizeof(CkMidiTextEvent));
        if (!dst->texts) {
            ck_smf_free(dst);
            return false;
        }
        memcpy(dst->texts, src->texts, src->text_count * sizeof(CkMidiTextEvent));
    }
    return true;
}

bool ck_midi_engine_load_song(CkMidiEngine *eng, const CkSmfSong *song)
{
    if (!eng || !song) return false;
    CkSmfSong copy;
    if (!clone_song(song, &copy)) return false;

    pthread_mutex_lock(&eng->lock);
    backend_all_notes_off_locked(eng);
    ck_smf_free(&eng->song);
    eng->song = copy;
    eng->has_song = true;
    eng->playing = false;
    eng->paused = false;
    eng->position_us = 0;
    eng->event_cursor = 0;
    eng->current_bpm = copy.initial_bpm > 0.0 ? copy.initial_bpm : 120.0;
    for (int ch = 0; ch < 16; ++ch) {
        eng->ch_prog[ch] = copy.initial_programs[ch];
        eng->ch_level[ch] = 0.0;
    }
    pthread_mutex_unlock(&eng->lock);
    return true;
}

bool ck_midi_engine_reload_config(CkMidiEngine *eng, const CkMidiConfig *cfg)
{
    if (!eng) return false;

    PreparedBackend old_idle = {0};
    old_idle.seq_src_port = -1;
    old_idle.seq_dst_client = -1;
    old_idle.seq_dst_port = -1;
    old_idle.fl_sfont_id = -1;

    pthread_mutex_lock(&eng->lock);
    if (cfg) {
        eng->cfg = *cfg;
    } else {
        ck_midi_config_load(&eng->cfg);
    }

    if (!eng->playing) {
        /* Player is stopped: release any idle backend and update resolved output label immediately */
        eng->cfg_generation++;
        eng->reload_pending = false;
        detach_backend_locked(eng, &old_idle);
        eng->last_error[0] = '\0';
        bool is_hw = false;
        ck_midi_describe_resolved_output(&eng->cfg, eng->backend_label,
                                         sizeof(eng->backend_label), &is_hw);
        pthread_mutex_unlock(&eng->lock);
        destroy_prepared_backend(&old_idle);
        return true;
    }

    /* Fast path during active FluidSynth playback: if only gain / reverb / chorus changed
     * and the resolved SoundFont & FluidSynth mode are identical, apply in-place in < 0.1 ms. */
    if (eng->fl_synth != NULL && !eng->using_alsa_seq && !eng->reload_pending &&
        eng->cfg.output_mode != CK_MIDI_OUT_ALSA_SEQ) {
        CkAlsaMidiPort ports[CK_MAX_ALSA_MIDI_PORTS];
        int nports = ck_midi_list_alsa_ports(ports, CK_MAX_ALSA_MIDI_PORTS);
        int idx = select_alsa_port_index(&eng->cfg, ports, nports);
        char new_sf[1024] = {0};
        if (idx < 0 && ck_soundfont_resolve_active_path(&eng->cfg, new_sf, sizeof(new_sf)) &&
            strcmp(new_sf, eng->loaded_sf_path) == 0) {
            double gain = (double)eng->cfg.gain_percent / 100.0;
            if (gain < 0.1) gain = 0.1;
            if (gain > 2.0) gain = 2.0;
            if (eng->fl_settings) {
                fluid_settings_setnum(eng->fl_settings, "synth.gain", gain);
                fluid_settings_setint(eng->fl_settings, "synth.reverb.active", eng->cfg.reverb ? 1 : 0);
                fluid_settings_setint(eng->fl_settings, "synth.chorus.active", eng->cfg.chorus ? 1 : 0);
            }
            fluid_synth_set_gain(eng->fl_synth, (float)gain);
            fluid_synth_reverb_on(eng->fl_synth, -1, eng->cfg.reverb ? 1 : 0);
            fluid_synth_chorus_on(eng->fl_synth, -1, eng->cfg.chorus ? 1 : 0);
            pthread_mutex_unlock(&eng->lock);
            return true;
        }
    }

    /* Live hot-swap during active playback: prepare the new SoundFont / ALSA backend
     * asynchronously in reload_worker_fn while current music keeps playing uninterrupted. */
    eng->cfg_generation++;
    eng->reload_pending = true;
    eng->last_error[0] = '\0';

    char target_desc[160];
    bool is_hw = false;
    ck_midi_describe_resolved_output(&eng->cfg, target_desc, sizeof(target_desc), &is_hw);
    if (!is_hw && strncmp(target_desc, "FluidSynth (", 12) == 0) {
        char sf_path[1024];
        if (ck_soundfont_resolve_active_path(&eng->cfg, sf_path, sizeof(sf_path))) {
            const char *base = strrchr(sf_path, '/');
            base = base ? (base + 1) : sf_path;
            snprintf(eng->backend_label, sizeof(eng->backend_label), "Loading %.120s...", base);
        } else {
            snprintf(eng->backend_label, sizeof(eng->backend_label), "%s", target_desc);
        }
    } else {
        snprintf(eng->backend_label, sizeof(eng->backend_label), "%s", target_desc);
    }

    if (eng->reload_worker_running) {
        pthread_cond_signal(&eng->reload_cv);
        pthread_mutex_unlock(&eng->lock);
        return true;
    }

    /* Fallback if background worker thread could not be created */
    eng->reload_pending = false;
    uint8_t held[16][128];
    memcpy(held, eng->active_vel, sizeof(held));
    uint64_t saved_pos = eng->position_us;
    bool was_paused = eng->paused;
    bool ok = setup_backend_locked(eng);
    if (ok && eng->has_song) {
        backend_send_gm_reset_locked(eng);
        replay_controllers_to_us_locked(eng, saved_pos);
        if (!was_paused) {
            retrigger_held_notes_locked(eng, held);
        }
        eng->resync_clock = true;
    }
    pthread_mutex_unlock(&eng->lock);
    return ok;
}

bool ck_midi_engine_play(CkMidiEngine *eng)
{
    if (!eng) return false;
    pthread_mutex_lock(&eng->lock);
    if (!eng->has_song) {
        pthread_mutex_unlock(&eng->lock);
        return false;
    }
    if (eng->fl_synth == NULL && eng->seq == NULL) {
        if (!setup_backend_locked(eng)) {
            pthread_mutex_unlock(&eng->lock);
            return false;
        }
    }
    if (eng->paused) {
        eng->paused = false;
        eng->playing = true;
        eng->resync_clock = true;
    } else if (!eng->playing) {
        backend_send_gm_reset_locked(eng);
        replay_controllers_to_us_locked(eng, eng->position_us);
        eng->playing = true;
        eng->resync_clock = true;
    }
    pthread_mutex_unlock(&eng->lock);
    return true;
}

void ck_midi_engine_pause(CkMidiEngine *eng, bool pause_on)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (eng->playing) {
        eng->paused = pause_on;
        if (pause_on) {
            backend_all_notes_off_locked(eng);
            for (int ch = 0; ch < 16; ++ch) eng->ch_level[ch] = 0.0;
        } else {
            eng->resync_clock = true;
        }
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_midi_engine_stop(CkMidiEngine *eng)
{
    if (!eng) return;
    PreparedBackend stale_b = {0};
    stale_b.seq_src_port = -1;
    stale_b.seq_dst_client = -1;
    stale_b.seq_dst_port = -1;
    stale_b.fl_sfont_id = -1;

    pthread_mutex_lock(&eng->lock);
    bool had_pending = eng->reload_pending;
    if (had_pending) {
        eng->cfg_generation++;
        eng->reload_pending = false;
        detach_backend_locked(eng, &stale_b);
        bool is_hw = false;
        ck_midi_describe_resolved_output(&eng->cfg, eng->backend_label,
                                         sizeof(eng->backend_label), &is_hw);
    } else {
        backend_all_notes_off_locked(eng);
    }
    eng->playing = false;
    eng->paused = false;
    eng->position_us = 0;
    eng->event_cursor = 0;
    if (eng->has_song) {
        eng->current_bpm = eng->song.initial_bpm;
        for (int ch = 0; ch < 16; ++ch) {
            eng->ch_prog[ch] = eng->song.initial_programs[ch];
            eng->ch_level[ch] = 0.0;
        }
    }
    pthread_mutex_unlock(&eng->lock);
    if (had_pending) {
        destroy_prepared_backend(&stale_b);
    }
}

void ck_midi_engine_seek_us(CkMidiEngine *eng, uint64_t target_us)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    if (eng->has_song) {
        if (target_us > eng->song.duration_us) {
            target_us = eng->song.duration_us;
        }
        replay_controllers_to_us_locked(eng, target_us);
        eng->resync_clock = true;
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_midi_engine_set_loop(CkMidiEngine *eng, bool loop_on)
{
    if (!eng) return;
    pthread_mutex_lock(&eng->lock);
    eng->loop = loop_on;
    pthread_mutex_unlock(&eng->lock);
}

void ck_midi_engine_set_channel_mute(CkMidiEngine *eng, int ch, bool muted)
{
    if (!eng || ch < 0 || ch >= 16) return;
    pthread_mutex_lock(&eng->lock);
    eng->ch_muted[ch] = muted;
    if (!channel_is_audible(eng, ch)) {
        backend_channel_notes_off_locked(eng, ch);
        eng->ch_level[ch] = 0.0;
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_midi_engine_set_channel_solo(CkMidiEngine *eng, int ch, bool solo)
{
    if (!eng || ch < 0 || ch >= 16) return;
    pthread_mutex_lock(&eng->lock);
    eng->ch_solo[ch] = solo;
    for (int i = 0; i < 16; ++i) {
        if (!channel_is_audible(eng, i)) {
            backend_channel_notes_off_locked(eng, i);
            eng->ch_level[i] = 0.0;
        }
    }
    pthread_mutex_unlock(&eng->lock);
}

void ck_midi_engine_get_state(CkMidiEngine *eng, CkMidiLiveState *out_state)
{
    if (!out_state) return;
    memset(out_state, 0, sizeof(*out_state));
    if (!eng) return;

    pthread_mutex_lock(&eng->lock);
    out_state->playing = eng->playing;
    out_state->paused = eng->paused;
    out_state->loop = eng->loop;
    out_state->position_us = eng->position_us;
    out_state->duration_us = eng->has_song ? eng->song.duration_us : 0;
    out_state->current_bpm = eng->current_bpm;
    out_state->using_hardware = eng->using_alsa_seq;
    out_state->headless_audio = eng->headless_audio;
    snprintf(out_state->backend_label, sizeof(out_state->backend_label), "%s", eng->backend_label);
    snprintf(out_state->last_error, sizeof(out_state->last_error), "%s", eng->last_error);

    for (int ch = 0; ch < 16; ++ch) {
        out_state->channel_program[ch] = eng->ch_prog[ch];
        int lvl = (int)(eng->ch_level[ch] + 0.5);
        if (lvl < 0) lvl = 0;
        if (lvl > 127) lvl = 127;
        out_state->channel_level[ch] = (uint8_t)lvl;
        out_state->channel_muted[ch] = eng->ch_muted[ch];
        out_state->channel_solo[ch] = eng->ch_solo[ch];
    }
    pthread_mutex_unlock(&eng->lock);
}

/* ---------- Virtual MIDI Synth Daemon ("CK Core Synth") ---------- */

static volatile sig_atomic_t g_daemon_stop = 0;
static volatile sig_atomic_t g_daemon_reload = 0;

static void daemon_sig_handler(int sig)
{
    if (sig == SIGHUP) {
        g_daemon_reload = 1;
    } else {
        g_daemon_stop = 1;
    }
}

static void get_daemon_pidfile(char *buf, size_t len)
{
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    if (xdg && xdg[0]) {
        snprintf(buf, len, "%s/ck-midi-daemon.pid", xdg);
        return;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) home = ".";
    char dir[960];
    snprintf(dir, sizeof(dir), "%.900s/.cache", home);
    mkdir(dir, 0700);
    snprintf(dir, sizeof(dir), "%.900s/.cache/ck-core", home);
    mkdir(dir, 0700);
    snprintf(buf, len, "%.*s/ck-midi-daemon.pid", (int)(len > 24 ? len - 24 : 0), dir);
}

bool ck_midi_daemon_is_running(int *out_pid)
{
    if (out_pid) *out_pid = 0;
    char pidfile[1024];
    get_daemon_pidfile(pidfile, sizeof(pidfile));
    FILE *fp = fopen(pidfile, "r");
    if (!fp) return false;
    int pid = 0;
    int scanned = fscanf(fp, "%d", &pid);
    fclose(fp);
    if (scanned != 1 || pid <= 1) return false;
    if (kill((pid_t)pid, 0) != 0) {
        unlink(pidfile);
        return false;
    }
    if (out_pid) *out_pid = pid;
    return true;
}

void ck_midi_daemon_signal_reload(void)
{
    int pid = 0;
    if (ck_midi_daemon_is_running(&pid) && pid > 1) {
        kill((pid_t)pid, SIGHUP);
    }
}

bool ck_midi_daemon_set_enabled(bool enable, const char *ck_midi_bin_hint)
{
    int pid = 0;
    bool running = ck_midi_daemon_is_running(&pid);
    if (!enable) {
        if (running && pid > 1) {
            kill((pid_t)pid, SIGTERM);
        }
        return true;
    }
    if (running) {
        kill((pid_t)pid, SIGHUP);
        return true;
    }

    char bin_path[PATH_MAX];
    if (ck_midi_bin_hint && ck_midi_bin_hint[0] && access(ck_midi_bin_hint, X_OK) == 0) {
        snprintf(bin_path, sizeof(bin_path), "%s", ck_midi_bin_hint);
    } else {
        char self_exe[PATH_MAX];
        ssize_t n = readlink("/proc/self/exe", self_exe, sizeof(self_exe) - 1);
        if (n > 0) {
            self_exe[n] = '\0';
            char *slash = strrchr(self_exe, '/');
            if (slash) {
                *slash = '\0';
                snprintf(bin_path, sizeof(bin_path), "%.*s/ck-midi",
                         (int)(sizeof(bin_path) - 10), self_exe);
                if (access(bin_path, X_OK) != 0) {
                    snprintf(bin_path, sizeof(bin_path), "ck-midi");
                }
            } else {
                snprintf(bin_path, sizeof(bin_path), "ck-midi");
            }
        } else {
            snprintf(bin_path, sizeof(bin_path), "ck-midi");
        }
    }

    pid_t child = fork();
    if (child < 0) return false;
    if (child == 0) {
        setsid();
        char *argv[] = { bin_path, "--daemon", NULL };
        execvp(argv[0], argv);
        _exit(127);
    }
    return true;
}

int ck_midi_run_virtual_daemon(void)
{
    int existing = 0;
    if (ck_midi_daemon_is_running(&existing)) {
        return 0; /* Already running */
    }

    silence_fluidsynth_logs_once();

    snd_seq_t *seq = NULL;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK) < 0 || !seq) {
        fprintf(stderr, "ck-midi --daemon: unable to open ALSA Sequencer\n");
        return 1;
    }
    snd_seq_set_client_name(seq, "CK Core Synth");
    int in_port = snd_seq_create_simple_port(
        seq, "General MIDI Synth",
        SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
        SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_MIDI_GM | SND_SEQ_PORT_TYPE_SYNTHESIZER);
    if (in_port < 0) {
        snd_seq_close(seq);
        return 1;
    }

    CkMidiConfig cfg;
    ck_midi_config_load(&cfg);
    char sf_path[1024];
    if (!ck_soundfont_resolve_active_path(&cfg, sf_path, sizeof(sf_path))) {
        fprintf(stderr, "ck-midi --daemon: no SoundFont installed\n");
        snd_seq_close(seq);
        return 1;
    }

    fluid_settings_t *settings = new_fluid_settings();
    fluid_settings_setnum(settings, "synth.gain", (double)cfg.gain_percent / 100.0);
    fluid_settings_setnum(settings, "synth.sample-rate", 48000.0);
    fluid_settings_setint(settings, "synth.polyphony", 256);
    fluid_settings_setint(settings, "audio.period-size", 2048);
    fluid_settings_setint(settings, "audio.periods", 4);
    fluid_settings_setint(settings, "synth.reverb.active", cfg.reverb ? 1 : 0);
    fluid_settings_setint(settings, "synth.chorus.active", cfg.chorus ? 1 : 0);
    fluid_settings_setstr(settings, "audio.driver", "pulseaudio");

    fluid_synth_t *synth = new_fluid_synth(settings);
    int sf_id = fluid_synth_sfload(synth, sf_path, 1);
    if (sf_id == FLUID_FAILED) {
        delete_fluid_synth(synth);
        delete_fluid_settings(settings);
        snd_seq_close(seq);
        return 1;
    }
    fluid_audio_driver_t *adriver = new_fluid_audio_driver(settings, synth);

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = daemon_sig_handler;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);

    char pidfile[1024];
    get_daemon_pidfile(pidfile, sizeof(pidfile));
    FILE *pf = fopen(pidfile, "w");
    if (pf) {
        fprintf(pf, "%d\n", (int)getpid());
        fclose(pf);
    }

    int npfds = snd_seq_poll_descriptors_count(seq, POLLIN);
    struct pollfd *pfds = calloc((size_t)(npfds > 0 ? npfds : 1), sizeof(struct pollfd));
    snd_seq_poll_descriptors(seq, pfds, (unsigned int)npfds, POLLIN);

    while (!g_daemon_stop) {
        if (g_daemon_reload) {
            g_daemon_reload = 0;
            ck_midi_config_load(&cfg);
            if (!cfg.virtual_port) break;
            fluid_settings_setnum(settings, "synth.gain", (double)cfg.gain_percent / 100.0);
            fluid_synth_reverb_on(synth, -1, cfg.reverb ? 1 : 0);
            fluid_synth_chorus_on(synth, -1, cfg.chorus ? 1 : 0);
            char new_sf[1024];
            if (ck_soundfont_resolve_active_path(&cfg, new_sf, sizeof(new_sf)) &&
                strcmp(new_sf, sf_path) != 0) {
                int new_id = fluid_synth_sfload(synth, new_sf, 1);
                if (new_id != FLUID_FAILED) {
                    fluid_synth_sfunload(synth, sf_id, 1);
                    sf_id = new_id;
                    snprintf(sf_path, sizeof(sf_path), "%s", new_sf);
                }
            }
        }

        int pr = poll(pfds, (nfds_t)npfds, 250);
        if (pr <= 0) continue;

        snd_seq_event_t *ev = NULL;
        while (snd_seq_event_input(seq, &ev) >= 0 && ev != NULL) {
            switch (ev->type) {
                case SND_SEQ_EVENT_NOTEON:
                    if (ev->data.note.velocity == 0)
                        fluid_synth_noteoff(synth, ev->data.note.channel, ev->data.note.note);
                    else
                        fluid_synth_noteon(synth, ev->data.note.channel, ev->data.note.note, ev->data.note.velocity);
                    break;
                case SND_SEQ_EVENT_NOTEOFF:
                    fluid_synth_noteoff(synth, ev->data.note.channel, ev->data.note.note);
                    break;
                case SND_SEQ_EVENT_CONTROLLER:
                    fluid_synth_cc(synth, ev->data.control.channel, ev->data.control.param, ev->data.control.value);
                    break;
                case SND_SEQ_EVENT_PGMCHANGE:
                    fluid_synth_program_change(synth, ev->data.control.channel, ev->data.control.value);
                    break;
                case SND_SEQ_EVENT_PITCHBEND:
                    fluid_synth_pitch_bend(synth, ev->data.control.channel, ev->data.control.value + 8192);
                    break;
                case SND_SEQ_EVENT_CHANPRESS:
                    fluid_synth_channel_pressure(synth, ev->data.control.channel, ev->data.control.value);
                    break;
                case SND_SEQ_EVENT_KEYPRESS:
                    fluid_synth_key_pressure(synth, ev->data.note.channel, ev->data.note.note, ev->data.note.velocity);
                    break;
                case SND_SEQ_EVENT_SYSEX:
                    if (ev->data.ext.ptr && ev->data.ext.len >= 2) {
                        const uint8_t *p = (const uint8_t *)ev->data.ext.ptr;
                        size_t slen = ev->data.ext.len;
                        if (p[0] == 0xF0u) { p++; slen--; }
                        if (slen > 0 && p[slen - 1] == 0xF7u) { slen--; }
                        if (slen > 0)
                            fluid_synth_sysex(synth, (const char *)p, (int)slen, NULL, NULL, NULL, 0);
                    }
                    break;
                case SND_SEQ_EVENT_RESET:
                    fluid_synth_system_reset(synth);
                    break;
                default:
                    break;
            }
        }
    }

    free(pfds);
    unlink(pidfile);
    if (adriver) delete_fluid_audio_driver(adriver);
    delete_fluid_synth(synth);
    delete_fluid_settings(settings);
    snd_seq_close(seq);
    return 0;
}

/* ---------- System Bell / MIDI Chime Synthesis ---------- */

int ck_midi_hz_to_note(int pitch_hz)
{
    if (pitch_hz < 32) pitch_hz = 32;
    if (pitch_hz > 12000) pitch_hz = 12000;
    double semis = 69.0 + 12.0 * log2((double)pitch_hz / 440.0);
    int note = (int)lround(semis);
    if (note < 24) note = 24;
    if (note > 108) note = 108;
    return note;
}

size_t ck_midi_synthesize_bell_pcm(int volume_pct, int pitch_hz, int duration_ms,
                                   int sample_rate, int16_t *out_stereo_pcm, size_t max_frames)
{
    if (!out_stereo_pcm || max_frames == 0 || volume_pct <= 0 || sample_rate <= 0)
        return 0;
    if (volume_pct > 100) volume_pct = 100;
    if (pitch_hz < 50) pitch_hz = 50;
    if (pitch_hz > 9000) pitch_hz = 9000;
    if (duration_ms < 30) duration_ms = 30;
    if (duration_ms > 2000) duration_ms = 2000;

    size_t frames = (size_t)((int64_t)sample_rate * duration_ms / 1000);
    if (frames > max_frames) frames = max_frames;
    if (frames == 0) return 0;

    size_t attack_frames = (size_t)(sample_rate * 6 / 1000);
    size_t release_frames = (size_t)(sample_rate * 16 / 1000);
    if (attack_frames + release_frames > frames) {
        attack_frames = frames / 4;
        release_frames = frames / 2;
    }

    const double two_pi = 6.28318530717958647692;
    const double w = two_pi * (double)pitch_hz / (double)sample_rate;
    const double peak = 24000.0 * ((double)volume_pct / 100.0);

    for (size_t i = 0; i < frames; ++i) {
        double env = 1.0;
        if (attack_frames > 0 && i < attack_frames) {
            env = 0.5 * (1.0 - cos(3.14159265358979323846 * (double)i / (double)attack_frames));
        } else if (release_frames > 0 && i + release_frames >= frames) {
            size_t rem = frames - 1 - i;
            env = 0.5 * (1.0 - cos(3.14159265358979323846 * (double)rem / (double)release_frames));
        }
        double sig = 0.88 * sin(w * (double)i) + 0.12 * sin(3.0 * w * (double)i);
        double val = peak * env * sig;
        if (val > 32767.0) val = 32767.0;
        if (val < -32768.0) val = -32768.0;
        int16_t s = (int16_t)lrint(val);
        out_stereo_pcm[i * 2] = s;
        out_stereo_pcm[i * 2 + 1] = s;
    }
    return frames;
}

bool ck_midi_play_alsa_seq_bell(const CkMidiConfig *cfg, int gm_program,
                                int note, int velocity, int duration_ms)
{
    if (!cfg || velocity <= 0) return false;
    CkAlsaMidiPort ports[CK_MAX_ALSA_MIDI_PORTS];
    int nports = ck_midi_list_alsa_ports(ports, CK_MAX_ALSA_MIDI_PORTS);
    int idx = select_alsa_port_index(cfg, ports, nports);

    /* Also use the running "CK Core Synth" virtual daemon if active in Auto/FluidSynth mode */
    if (idx < 0 && cfg->output_mode != CK_MIDI_OUT_ALSA_SEQ) {
        for (int i = 0; i < nports; ++i) {
            if (strcmp(ports[i].client_name, "CK Core Synth") == 0) {
                idx = i;
                break;
            }
        }
    }
    if (idx < 0) return false;

    snd_seq_t *seq = NULL;
    if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_OUTPUT, 0) < 0 || !seq)
        return false;
    snd_seq_set_client_name(seq, "CK System Bell");
    int sport = snd_seq_create_simple_port(seq, "Bell",
                                           SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ,
                                           SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
    if (sport < 0 || snd_seq_connect_to(seq, sport, ports[idx].client, ports[idx].port) < 0) {
        snd_seq_close(seq);
        return false;
    }

    if (gm_program < 0) gm_program = 0;
    if (gm_program > 127) gm_program = 127;
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    if (velocity > 127) velocity = 127;
    if (duration_ms < 40) duration_ms = 40;
    if (duration_ms > 2000) duration_ms = 2000;

    snd_seq_event_t ev;
    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_source(&ev, sport);
    snd_seq_ev_set_subs(&ev);
    snd_seq_ev_set_direct(&ev);
    snd_seq_ev_set_pgmchange(&ev, 0, gm_program);
    snd_seq_event_output_direct(seq, &ev);

    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_source(&ev, sport);
    snd_seq_ev_set_subs(&ev);
    snd_seq_ev_set_direct(&ev);
    snd_seq_ev_set_noteon(&ev, 0, note, velocity);
    snd_seq_event_output_direct(seq, &ev);
    snd_seq_drain_output(seq);

    struct timespec ts = {
        .tv_sec = duration_ms / 1000,
        .tv_nsec = (long)(duration_ms % 1000) * 1000000L,
    };
    nanosleep(&ts, NULL);

    snd_seq_ev_clear(&ev);
    snd_seq_ev_set_source(&ev, sport);
    snd_seq_ev_set_subs(&ev);
    snd_seq_ev_set_direct(&ev);
    snd_seq_ev_set_noteoff(&ev, 0, note, 0);
    snd_seq_event_output_direct(seq, &ev);
    snd_seq_drain_output(seq);

    /* Allow natural reverb/decay before disconnecting when using CK Core Synth */
    struct timespec tail_ts = { .tv_sec = 0, .tv_nsec = 60000000L };
    nanosleep(&tail_ts, NULL);

    snd_seq_disconnect_to(seq, sport, ports[idx].client, ports[idx].port);
    snd_seq_close(seq);
    return true;
}

size_t ck_midi_render_fluidsynth_bell_pcm(const CkMidiConfig *cfg, int gm_program,
                                          int note, int velocity, int duration_ms,
                                          int sample_rate, int16_t *out_stereo_pcm, size_t max_frames)
{
    if (!cfg || !out_stereo_pcm || max_frames == 0 || velocity <= 0 || sample_rate <= 0)
        return 0;

    silence_fluidsynth_logs_once();
    char sf_path[1024];
    if (!ck_soundfont_resolve_active_path(cfg, sf_path, sizeof(sf_path)))
        return 0;

    fluid_settings_t *settings = new_fluid_settings();
    if (!settings) return 0;

    double gain = (double)cfg->gain_percent / 100.0;
    if (gain < 0.2) gain = 0.2;
    if (gain > 2.0) gain = 2.0;
    fluid_settings_setnum(settings, "synth.gain", gain);
    fluid_settings_setnum(settings, "synth.sample-rate", (double)sample_rate);
    fluid_settings_setint(settings, "synth.polyphony", 32);
    fluid_settings_setint(settings, "synth.reverb.active", cfg->reverb ? 1 : 0);
    fluid_settings_setint(settings, "synth.chorus.active", 0);

    fluid_synth_t *synth = new_fluid_synth(settings);
    if (!synth) {
        delete_fluid_settings(settings);
        return 0;
    }
    if (fluid_synth_sfload(synth, sf_path, 1) == FLUID_FAILED) {
        delete_fluid_synth(synth);
        delete_fluid_settings(settings);
        return 0;
    }

    if (gm_program < 0) gm_program = 0;
    if (gm_program > 127) gm_program = 127;
    if (note < 0) note = 0;
    if (note > 127) note = 127;
    if (velocity > 127) velocity = 127;
    if (duration_ms < 40) duration_ms = 40;
    if (duration_ms > 2000) duration_ms = 2000;

    size_t on_frames = (size_t)((int64_t)sample_rate * duration_ms / 1000);
    size_t tail_frames = (size_t)(sample_rate * 220 / 1000);
    if (on_frames > max_frames) {
        on_frames = max_frames;
        tail_frames = 0;
    } else if (on_frames + tail_frames > max_frames) {
        tail_frames = max_frames - on_frames;
    }

    fluid_synth_program_change(synth, 0, gm_program);
    fluid_synth_noteon(synth, 0, note, velocity);
    if (on_frames > 0) {
        fluid_synth_write_s16(synth, (int)on_frames,
                              out_stereo_pcm, 0, 2,
                              out_stereo_pcm, 1, 2);
    }
    fluid_synth_noteoff(synth, 0, note);
    if (tail_frames > 0) {
        int16_t *tail_dst = out_stereo_pcm + on_frames * 2;
        fluid_synth_write_s16(synth, (int)tail_frames,
                              tail_dst, 0, 2,
                              tail_dst, 1, 2);
        /* Smooth 15ms fade-out at end of tail so bell decay never clicks */
        size_t fade = (size_t)(sample_rate * 15 / 1000);
        if (fade > tail_frames) fade = tail_frames;
        for (size_t i = 0; i < fade; ++i) {
            double g = (double)i / (double)fade;
            size_t idx = (tail_frames - 1 - i) * 2;
            tail_dst[idx] = (int16_t)lrint((double)tail_dst[idx] * g);
            tail_dst[idx + 1] = (int16_t)lrint((double)tail_dst[idx + 1] * g);
        }
    }

    delete_fluid_synth(synth);
    delete_fluid_settings(settings);
    return on_frames + tail_frames;
}
