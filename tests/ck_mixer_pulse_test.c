/*
 * ck_mixer_pulse_test.c - Unit & isolated PipeWire/PulseAudio backend tests
 *                         for ck-mixer-pulse (devices, default sink/source,
 *                         live microphone peak meter, and stream routing).
 */

#define _GNU_SOURCE
#include "../src/ck-mixer/ck-mixer-pulse.h"

#include <assert.h>
#include <math.h>
#include <pulse/simple.h>
#include <pulse/pulseaudio.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static bool prog_exists(const char *prog) {
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "command -v %s >/dev/null 2>&1", prog);
    return system(cmd) == 0;
}

int main(void) {
    /* 1. Offline / disabled PulseAudio fallback test (must never crash or block) */
    setenv("CK_MIXER_NO_PULSE", "1", 1);
    CkMixerPulse *off_p = ck_mixer_pulse_create(false);
    assert(off_p != NULL);
    assert(ck_mixer_pulse_get_wakeup_fd(off_p) >= 0);
    assert(!ck_mixer_pulse_wait_ready(off_p, 40));
    CkPulseState st = {0};
    ck_mixer_pulse_snapshot(off_p, &st);
    assert(st.connected == false);
    assert(st.sink_count == 0);
    assert(!ck_mixer_pulse_set_default_sink(off_p, "nonexistent"));
    ck_mixer_pulse_destroy(off_p);
    unsetenv("CK_MIXER_NO_PULSE");

    /* 2. Live isolated PipeWire + pipewire-pulse round-trip when tools & D-Bus exist */
    if (getenv("DBUS_SESSION_BUS_ADDRESS") &&
        prog_exists("pipewire") && prog_exists("pipewire-pulse") &&
        prog_exists("wireplumber") && prog_exists("pactl")) {
        const char *tmp_base = getenv("TMPDIR");
        if (!tmp_base || !tmp_base[0]) tmp_base = "/var/tmp";
        char tmpl[512];
        snprintf(tmpl, sizeof(tmpl), "%s/ck-mixer-pw-XXXXXX", tmp_base);
        char *rt_dir = mkdtemp(tmpl);
        assert(rt_dir != NULL);
        chmod(rt_dir, 0700);
        setenv("XDG_RUNTIME_DIR", rt_dir, 1);

        pid_t pw_pid = fork();
        if (pw_pid == 0) {
            execlp("pipewire", "pipewire", (char *)NULL);
            _exit(127);
        }
        usleep(250000);
        pid_t wp_pid = fork();
        if (wp_pid == 0) {
            execlp("wireplumber", "wireplumber", (char *)NULL);
            _exit(127);
        }
        pid_t pwp_pid = fork();
        if (pwp_pid == 0) {
            execlp("pipewire-pulse", "pipewire-pulse", (char *)NULL);
            _exit(127);
        }

        bool up = false;
        for (int i = 0; i < 40; ++i) {
            if (system("pactl info >/dev/null 2>&1") == 0) {
                up = true;
                break;
            }
            usleep(100000);
        }
        assert(up);

        assert(system("pactl load-module module-null-sink sink_name=desk_spk sink_properties=device.description=Desktop_Speakers >/dev/null") == 0);
        assert(system("pactl load-module module-null-sink sink_name=bt_a2dp sink_properties=device.description=Bluetooth_Headset >/dev/null") == 0);
        assert(system("pactl load-module module-null-sink sink_name=mic_backing sink_properties=device.description=Mic_Backing >/dev/null") == 0);
        assert(system("pactl load-module module-remap-source master=mic_backing.monitor source_name=virt_mic source_properties=device.description=USB_Studio_Mic >/dev/null") == 0);
        assert(system("pactl set-default-sink desk_spk") == 0);
        assert(system("pactl set-default-source virt_mic") == 0);

        /* Spawn a child feeding a 440Hz tone into desk_spk AND into mic_backing (routed to virt_mic) */
        pid_t gen_pid = fork();
        if (gen_pid == 0) {
            pa_sample_spec ss = {.format = PA_SAMPLE_FLOAT32NE, .rate = 8000, .channels = 2};
            pa_context *c = NULL;
            pa_mainloop *ml = pa_mainloop_new();
            c = pa_context_new(pa_mainloop_get_api(ml), "ToneApp");
            pa_context_connect(c, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL);
            while (pa_context_get_state(c) != PA_CONTEXT_READY) {
                int r = 0;
                pa_mainloop_iterate(ml, 1, &r);
            }
            pa_stream *ps_out = pa_stream_new(c, "MusicPlayback", &ss, NULL);
            pa_stream *ps_mic = pa_stream_new(c, "MicFeed", &ss, NULL);
            pa_stream_connect_playback(ps_out, "desk_spk", NULL, PA_STREAM_NOFLAGS, NULL, NULL);
            pa_stream_connect_playback(ps_mic, "mic_backing", NULL, PA_STREAM_NOFLAGS, NULL, NULL);

            float buf[512];
            for (int i = 0; i < 256; ++i) {
                float s = 0.65f * sinf((float)i * 0.35f);
                buf[i * 2] = s;
                buf[i * 2 + 1] = s;
            }
            for (int tick = 0; tick < 200; ++tick) {
                int r = 0;
                pa_mainloop_iterate(ml, 0, &r);
                if (pa_stream_get_state(ps_out) == PA_STREAM_READY && pa_stream_writable_size(ps_out) >= sizeof(buf)) {
                    pa_stream_write(ps_out, buf, sizeof(buf), NULL, 0, PA_SEEK_RELATIVE);
                }
                if (pa_stream_get_state(ps_mic) == PA_STREAM_READY && pa_stream_writable_size(ps_mic) >= sizeof(buf)) {
                    pa_stream_write(ps_mic, buf, sizeof(buf), NULL, 0, PA_SEEK_RELATIVE);
                }
                usleep(20000);
            }
            _exit(0);
        }

        usleep(250000);
        CkMixerPulse *mp = ck_mixer_pulse_create(false);
        assert(mp != NULL);
        assert(ck_mixer_pulse_wait_ready(mp, 2000));

        CkPulseState s = {0};
        for (int w = 0; w < 30; ++w) {
            usleep(60000);
            ck_mixer_pulse_snapshot(mp, &s);
            if (s.sink_count >= 2 && s.source_count >= 1 && s.sink_input_count >= 1 && s.input_peak_pct > 5) {
                break;
            }
        }
        assert(s.connected);
        assert(s.sink_count >= 2);
        assert(s.source_count >= 1);
        assert(s.sink_input_count >= 1);
        assert(s.input_peak_pct > 5);

        /* Switch default sink to bt_a2dp and adjust volume + mute */
        uint32_t bt_idx = 0;
        for (int i = 0; i < s.sink_count; ++i) {
            if (strcmp(s.sinks[i].name, "bt_a2dp") == 0) bt_idx = s.sinks[i].index;
        }
        assert(bt_idx > 0);
        assert(ck_mixer_pulse_set_default_sink(mp, "bt_a2dp"));
        assert(ck_mixer_pulse_set_sink_volume(mp, bt_idx, 2, 62));
        assert(ck_mixer_pulse_set_sink_mute(mp, bt_idx, true));

        /* Move ToneApp stream to bt_a2dp */
        uint32_t tone_stream_idx = s.sink_inputs[0].index;
        for (int i = 0; i < s.sink_input_count; ++i) {
            if (strcmp(s.sink_inputs[i].media_name, "MusicPlayback") == 0) {
                tone_stream_idx = s.sink_inputs[i].index;
                break;
            }
        }
        assert(ck_mixer_pulse_move_sink_input(mp, tone_stream_idx, bt_idx));
        assert(ck_mixer_pulse_set_sink_input_volume(mp, tone_stream_idx, 2, 45));

        bool verified = false;
        for (int w = 0; w < 25; ++w) {
            usleep(50000);
            ck_mixer_pulse_snapshot(mp, &s);
            bool def_ok = (strcmp(s.default_sink_name, "bt_a2dp") == 0);
            bool vol_ok = false, stream_ok = false;
            for (int i = 0; i < s.sink_count; ++i) {
                if (s.sinks[i].index == bt_idx && abs(s.sinks[i].volume_pct - 62) <= 2 && s.sinks[i].muted) {
                    vol_ok = true;
                }
            }
            for (int i = 0; i < s.sink_input_count; ++i) {
                if (s.sink_inputs[i].index == tone_stream_idx &&
                    s.sink_inputs[i].device_index == bt_idx &&
                    abs(s.sink_inputs[i].volume_pct - 45) <= 2) {
                    stream_ok = true;
                }
            }
            if (def_ok && vol_ok && stream_ok) {
                verified = true;
                break;
            }
        }
        assert(verified);

        ck_mixer_pulse_destroy(mp);
        kill(gen_pid, SIGTERM);
        kill(pwp_pid, SIGTERM);
        kill(wp_pid, SIGTERM);
        kill(pw_pid, SIGTERM);
        waitpid(gen_pid, NULL, 0);
        waitpid(pwp_pid, NULL, 0);
        waitpid(wp_pid, NULL, 0);
        waitpid(pw_pid, NULL, 0);

        char rm_cmd[600];
        snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf '%s'", rt_dir);
        assert(system(rm_cmd) == 0);
    }

    printf("ck-mixer-pulse unit & PipeWire tests passed\n");
    return 0;
}
