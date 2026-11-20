/*
 * ck_audio_test.c — Headless unit & integration tests for ck-audio:
 *   - 10-track public-domain J.S. Bach Masterworks MIDI playlist & SMF parsing
 *   - .m3u / .m3u8 and .pls playlist save/load round-trips
 *   - Shuffle history, repeat modes (Off/All/One), move, remove, sort, filter
 *   - 10-band peaking biquad Graphic EQ + Preamp + Volume + Stereo Balance DSP
 *   - 16-band logarithmic Spectrum Analyzer & 72-sample Oscilloscope
 *   - Seamless equal-power crossfading (Off, Short 1.5s, Standard 4.0s)
 *   - Dynamic CDE desktop icon layout metrics across 32x32..96x96
 *   - Headless CkAudioEngine playback, seek, and crossfade transition
 */

#define _POSIX_C_SOURCE 200809L

#include "../src/ck-audio/audio_dsp.h"
#include "../src/ck-audio/audio_engine.h"
#include "../src/ck-audio/audio_icon_layout.h"
#include "../src/ck-audio/audio_mpris.h"
#include "../src/ck-audio/playlist.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void test_bach_demo_playlist(void)
{
    CkAudioPlaylist pl;
    ck_playlist_init(&pl);

    assert(ck_playlist_load_file(&pl, "assets/midi/bach-masterworks.m3u", true));
    assert(pl.count == 10);

    uint64_t total_us = ck_playlist_total_duration_us(&pl);
    assert(total_us > 600000000ULL); /* > 10 minutes total classical repertoire */

    for (size_t i = 0; i < pl.count; ++i) {
        assert(pl.items[i].is_midi);
        assert(pl.items[i].duration_us > 10000000ULL);
        assert(pl.items[i].title[0] != '\0');
        assert(strcmp(pl.items[i].format_badge, "MIDI") == 0);
    }

    /* Filter search (Jump to Track) */
    int matches[16];
    size_t n_inv = ck_playlist_filter_indices(&pl, "invention", matches, 16);
    assert(n_inv == 3);
    size_t n_toc = ck_playlist_filter_indices(&pl, "toccata", matches, 16);
    assert(n_toc == 1);
    assert(matches[0] == 9);

    ck_playlist_free(&pl);
    printf("  [OK] test_bach_demo_playlist (10 public-domain Bach MIDI tracks)\n");

    /* Verify Smetana Masterworks demo playlist (7 tracks, incl. Die Moldau tempo shifts) */
    ck_playlist_init(&pl);
    assert(ck_playlist_load_file(&pl, "assets/midi/smetana-masterworks.m3u", true));
    assert(pl.count == 7);
    for (size_t i = 0; i < pl.count; ++i) {
        assert(pl.items[i].is_midi);
        assert(pl.items[i].duration_us > 15000000ULL);
        CkSmfSong s;
        char err[128] = {0};
        assert(ck_smf_parse_file(pl.items[i].path, &s, err, sizeof(err)));
        assert(s.event_count > 100);
        if (i == 0) {
            int tempo_changes = 0;
            for (size_t e = 0; e < s.event_count; ++e) {
                if (s.events[e].type == CK_MIDI_EV_TEMPO) tempo_changes++;
            }
            assert(tempo_changes >= 6); /* Die Moldau river tempo shifts */
        }
        ck_smf_free(&s);
    }
    ck_playlist_free(&pl);
    printf("  [OK] test_smetana_demo_playlist (7 public-domain Smetana MIDI tracks + Die Moldau tempo shifts)\n");

    /* Verify Mozart Masterworks demo playlist (9 tracks, incl. full-length Mutopia PD scores) */
    ck_playlist_init(&pl);
    assert(ck_playlist_load_file(&pl, "assets/midi/mozart-masterworks.m3u", true));
    assert(pl.count == 9);
    for (size_t i = 0; i < pl.count; ++i) {
        assert(pl.items[i].is_midi);
        assert(pl.items[i].duration_us > 15000000ULL);
        CkSmfSong s;
        char err[128] = {0};
        assert(ck_smf_parse_file(pl.items[i].path, &s, err, sizeof(err)));
        assert(s.event_count > 100);
        ck_smf_free(&s);
    }
    ck_playlist_free(&pl);
    printf("  [OK] test_mozart_demo_playlist (9 public-domain Mozart MIDI tracks)\n");

    /* Verify all 6 separate Japan & China composer/tradition playlists (no mixed composers) */
    const struct { const char *m3u; size_t expected; } ea_lists[6] = {
        { "assets/midi/japan-yatsuhashi-kengyo.m3u",   3 },
        { "assets/midi/japan-rentaro-taki.m3u",        4 },
        { "assets/midi/japan-classical-tradition.m3u", 4 },
        { "assets/midi/china-abing.m3u",               4 },
        { "assets/midi/china-liu-tianhua.m3u",         4 },
        { "assets/midi/china-classical-tradition.m3u", 4 }
    };
    for (int p = 0; p < 6; ++p) {
        ck_playlist_init(&pl);
        assert(ck_playlist_load_file(&pl, ea_lists[p].m3u, true));
        assert(pl.count == ea_lists[p].expected);
        for (size_t i = 0; i < pl.count; ++i) {
            assert(pl.items[i].is_midi);
            assert(pl.items[i].duration_us > 15000000ULL);
            CkSmfSong s;
            char err[128] = {0};
            assert(ck_smf_parse_file(pl.items[i].path, &s, err, sizeof(err)));
            assert(s.event_count > 100);
            ck_smf_free(&s);
        }
        ck_playlist_free(&pl);
    }
    printf("  [OK] test_east_asian_demo_playlists (6 separate Japan & China composer/tradition playlists)\n");
}

static void test_playlist_roundtrip_and_navigation(const char *work_dir)
{
    CkAudioPlaylist pl;
    ck_playlist_init(&pl);
    assert(ck_playlist_load_file(&pl, "assets/midi/bach-masterworks.m3u", true));
    assert(pl.count == 10);

    /* Save and reload .m3u */
    char m3u_out[512];
    snprintf(m3u_out, sizeof(m3u_out), "%s/test.m3u", work_dir);
    assert(ck_playlist_save_file(&pl, m3u_out));

    CkAudioPlaylist pl2;
    ck_playlist_init(&pl2);
    assert(ck_playlist_load_file(&pl2, m3u_out, true));
    assert(pl2.count == 10);
    assert(strcmp(pl2.items[0].title, pl.items[0].title) == 0);

    /* Save and reload .pls */
    char pls_out[512];
    snprintf(pls_out, sizeof(pls_out), "%s/test.pls", work_dir);
    assert(ck_playlist_save_file(&pl, pls_out));

    CkAudioPlaylist pl3;
    ck_playlist_init(&pl3);
    assert(ck_playlist_load_file(&pl3, pls_out, true));
    assert(pl3.count == 10);
    assert(strcmp(pl3.items[9].title, pl.items[9].title) == 0);

    /* Repeat One vs Repeat All vs Repeat Off */
    ck_playlist_select(&pl, 9, false);
    pl.repeat_mode = CK_REPEAT_OFF;
    assert(ck_playlist_next(&pl, false) == -1);
    pl.repeat_mode = CK_REPEAT_ALL;
    assert(ck_playlist_next(&pl, false) == 0);
    pl.repeat_mode = CK_REPEAT_ONE;
    assert(ck_playlist_next(&pl, false) == 0);
    assert(ck_playlist_next(&pl, true) == 1); /* manual skip advances even in Repeat One */

    /* Shuffle + Prev history */
    pl.shuffle = true;
    int start_idx = pl.current_index;
    int s1 = ck_playlist_next(&pl, true);
    assert(s1 != start_idx);
    int back = ck_playlist_prev(&pl);
    assert(back == start_idx);

    /* Move & Sort */
    pl.shuffle = false;
    char first_path[PATH_MAX];
    snprintf(first_path, sizeof(first_path), "%s", pl.items[0].path);
    assert(ck_playlist_move(&pl, 0, 1) == 1);
    assert(strcmp(pl.items[1].path, first_path) == 0);
    ck_playlist_sort(&pl, CK_SORT_DURATION);
    for (size_t i = 1; i < pl.count; ++i) {
        assert(pl.items[i].duration_us >= pl.items[i - 1].duration_us);
    }

    ck_playlist_free(&pl);
    ck_playlist_free(&pl2);
    ck_playlist_free(&pl3);
    unlink(m3u_out);
    unlink(pls_out);
    printf("  [OK] test_playlist_roundtrip_and_navigation\n");
}

static double measure_sine_rms(CkAudioDsp *dsp, double freq_hz)
{
    int16_t buf[512 * 2];
    double sr = 48000.0;
    double sum_sq = 0.0;
    size_t total = 0;
    for (int blk = 0; blk < 6; ++blk) {
        for (int i = 0; i < 512; ++i) {
            double t = (double)(blk * 512 + i) / sr;
            int16_t s = (int16_t)(sin(2.0 * M_PI * freq_hz * t) * 12000.0);
            buf[i * 2] = s;
            buf[i * 2 + 1] = s;
        }
        ck_audio_dsp_process_s16(dsp, buf, 512);
        if (blk >= 2) {
            for (int i = 0; i < 512; ++i) {
                double v = (double)buf[i * 2] / 32768.0;
                sum_sq += v * v;
                total++;
            }
        }
    }
    return sqrt(sum_sq / (double)total);
}

static void test_dsp_eq_balance_and_vis(void)
{
    CkAudioDsp dsp;
    ck_audio_dsp_init(&dsp, 48000);
    ck_audio_dsp_set_volume(&dsp, 100);
    ck_audio_dsp_set_balance(&dsp, 0);

    /* Flat unity pass-through */
    double rms_flat = measure_sine_rms(&dsp, 1000.0);
    assert(rms_flat > 0.20 && rms_flat < 0.35);

    /* +12 dB boost on 1 kHz band (index 4) */
    ck_audio_dsp_reset_state(&dsp);
    ck_audio_dsp_set_eq_enabled(&dsp, true);
    ck_audio_dsp_set_band(&dsp, 4, 12.0);
    double rms_boost = measure_sine_rms(&dsp, 1000.0);
    assert(rms_boost > rms_flat * 2.2);

    /* -12 dB cut on 1 kHz band */
    ck_audio_dsp_reset_state(&dsp);
    ck_audio_dsp_set_band(&dsp, 4, -12.0);
    double rms_cut = measure_sine_rms(&dsp, 1000.0);
    assert(rms_cut < rms_flat * 0.45);

    /* Visualizer spectrum & oscilloscope populated */
    CkAudioVisFrame vis;
    ck_audio_dsp_get_vis(&dsp, &vis);
    int max_spec = 0;
    for (int b = 0; b < CK_AUDIO_SPECTRUM_BANDS; ++b) {
        if (vis.spectrum[b] > max_spec) max_spec = vis.spectrum[b];
    }
    assert(max_spec > 20);

    /* Balance hard right silences left channel */
    ck_audio_dsp_reset_state(&dsp);
    ck_audio_dsp_set_eq_enabled(&dsp, false);
    ck_audio_dsp_set_balance(&dsp, 100);
    int16_t bal_buf[64 * 2];
    for (int i = 0; i < 64; ++i) {
        bal_buf[i * 2] = 10000;
        bal_buf[i * 2 + 1] = 10000;
    }
    ck_audio_dsp_process_s16(&dsp, bal_buf, 64);
    assert(bal_buf[0] == 0);
    assert(bal_buf[1] > 9000);

    /* Presets sanity */
    assert(ck_audio_eq_preset_count() >= 10);
    ck_audio_dsp_apply_preset(&dsp, 1); /* Classical */

    printf("  [OK] test_dsp_eq_balance_and_vis\n");
}

static void test_icon_layout(void)
{
    const int sizes[4] = { 32, 48, 64, 96 };
    for (int i = 0; i < 4; ++i) {
        CkAudioIconLayout lay;
        ck_audio_compute_icon_layout(sizes[i], sizes[i], &lay);
        assert(lay.width == sizes[i] && lay.height == sizes[i]);
        assert(lay.bar_count >= 6 && lay.bar_count <= 8);
        assert(lay.bars_top + lay.bars_height <= sizes[i]);
        assert(lay.digit_scale >= 1);
    }

    uint8_t spec[16] = { 10, 20, 30, 40, 50, 60, 70, 80, 90, 80, 70, 60, 50, 40, 30, 20 };
    uint8_t peaks[16] = { 15, 25, 35, 45, 55, 65, 75, 85, 95, 85, 75, 65, 55, 45, 35, 25 };
    int ob[8] = {0}, op[8] = {0};
    ck_audio_fold_spectrum_bars(spec, peaks, 8, ob, op);
    assert(ob[0] == 20 && ob[4] == 90 && op[4] == 95);
    printf("  [OK] test_icon_layout (32x32..96x96)\n");
}

static void test_headless_engine_and_crossfade(void)
{
    assert(ck_audio_crossfade_ms(CK_CROSSFADE_OFF) == 0);
    assert(ck_audio_crossfade_ms(CK_CROSSFADE_SHORT) == 1500);
    assert(ck_audio_crossfade_ms(CK_CROSSFADE_STANDARD) == 4000);
    assert(ck_audio_crossfade_ms(CK_CROSSFADE_ADAPTIVE) == 1500);

    /* Verify adaptive MIDI->MIDI handover planner on real Bach MIDI files */
    CkSmfSong s_prelude, s_minuet, s_air, s_toccata;
    char perr[128] = {0};
    assert(ck_smf_parse_file("assets/midi/bach-prelude-c.mid", &s_prelude, perr, sizeof(perr)));
    assert(ck_smf_parse_file("assets/midi/bach-minuet-g-bwv-anh114.mid", &s_minuet, perr, sizeof(perr)));
    assert(ck_smf_parse_file("assets/midi/bach-air-on-the-g-string-bwv1068.mid", &s_air, perr, sizeof(perr)));
    assert(ck_smf_parse_file("assets/midi/bach-toccata-dm-bwv565.mid", &s_toccata, perr, sizeof(perr)));

    CkAdaptiveMidiXfadePlan plan_slow, plan_fast;
    assert(ck_audio_plan_adaptive_midi_xfade(&s_air, s_air.duration_us > 2000000ULL ? s_air.duration_us - 2000000ULL : 0,
                                             s_air.initial_bpm, &s_prelude, &plan_slow));
    assert(ck_audio_plan_adaptive_midi_xfade(&s_toccata, s_toccata.duration_us / 2,
                                             150.0, &s_minuet, &plan_fast));
    assert(plan_slow.overlap_ms >= 1100 && plan_slow.overlap_ms <= 3600);
    assert(plan_fast.overlap_ms >= 700 && plan_fast.overlap_ms <= 1800);
    assert(plan_fast.sync_beats <= plan_slow.sync_beats);
    assert(plan_slow.in_ramp_ms >= 80 && plan_slow.in_ramp_ms <= 320);
    assert(plan_fast.in_ramp_ms >= 80 && plan_fast.in_ramp_ms <= 320);

    ck_smf_free(&s_prelude);
    ck_smf_free(&s_minuet);
    ck_smf_free(&s_air);
    ck_smf_free(&s_toccata);

    CkMidiConfig mcfg;
    ck_midi_config_init_defaults(&mcfg);
    CkAudioEngine *eng = ck_audio_engine_create(&mcfg, true);
    assert(eng != NULL);
    assert(ck_audio_engine_get_crossfade(eng) == CK_CROSSFADE_ADAPTIVE);

    assert(ck_audio_engine_load(eng, "assets/midi/bach-prelude-c.mid"));
    assert(ck_audio_engine_play(eng));

    struct timespec nap = { 0, 120000000L }; /* 120 ms */
    nanosleep(&nap, NULL);

    CkAudioLiveState st;
    ck_audio_engine_get_state(eng, &st);
    assert(st.has_track && st.playing && st.is_midi);
    assert(st.position_us > 0);

    /* Adaptive MIDI->MIDI beat+note-synced crossfade (default mode) */
    assert(ck_audio_engine_crossfade_to(eng, "assets/midi/bach-minuet-g-bwv-anh114.mid"));
    nanosleep(&nap, NULL);

    ck_audio_engine_get_state(eng, &st);
    assert(st.has_track && st.playing && st.is_midi);
    assert(st.title[0] != '\0');
    assert(st.xfade_active);
    assert(st.xfade_adaptive_midi);

    ck_audio_engine_seek_us(eng, 15000000ULL);
    ck_audio_engine_get_state(eng, &st);
    assert(!st.xfade_active);
    assert(!st.xfade_adaptive_midi);
    assert(st.position_us >= 15000000ULL);

    ck_audio_engine_stop(eng);
    ck_audio_engine_destroy(eng);
    printf("  [OK] test_headless_engine_and_crossfade (adaptive MIDI beat-sync + short audio)\n");
}

static void test_radio_presets_replaygain_and_mpris(const char *work_dir)
{
    /* Curated independent radio stations */
    int nr = ck_audio_radio_station_count();
    assert(nr >= 10);
    for (int i = 0; i < nr; ++i) {
        const CkRadioStation *rs = ck_audio_radio_station_get(i);
        assert(rs && rs->name && rs->name[0]);
        assert(ck_audio_is_url(rs->url));
    }

    /* Multi-select playlist removal */
    CkAudioPlaylist pl;
    ck_playlist_init(&pl);
    assert(ck_playlist_load_file(&pl, "assets/midi/bach-masterworks.m3u", true));
    assert(pl.count == 10);
    int rem_idx[3] = { 1, 5, 8 };
    assert(ck_playlist_remove_many(&pl, rem_idx, 3) == 3);
    assert(pl.count == 7);
    ck_playlist_free(&pl);

    /* Custom EQ presets round-trip */
    char eq_file[512];
    snprintf(eq_file, sizeof(eq_file), "%s/custom.eq", work_dir);
    CkAudioCustomEqPreset wlist[2];
    memset(wlist, 0, sizeof(wlist));
    snprintf(wlist[0].name, sizeof(wlist[0].name), "Studio Warm");
    wlist[0].preamp_db = 1.5;
    wlist[0].band_db[0] = 3.0;
    wlist[0].band_db[9] = -2.0;
    snprintf(wlist[1].name, sizeof(wlist[1].name), "Late Night");
    wlist[1].preamp_db = -2.0;
    wlist[1].band_db[4] = 2.5;
    assert(ck_audio_custom_eq_save(eq_file, wlist, 2));

    CkAudioCustomEqPreset rlist[4];
    int nload = ck_audio_custom_eq_load(eq_file, rlist, 4);
    assert(nload == 2);
    assert(strcmp(rlist[0].name, "Studio Warm") == 0);
    assert(fabs(rlist[0].preamp_db - 1.5) < 0.05);
    assert(fabs(rlist[0].band_db[0] - 3.0) < 0.05);
    unlink(eq_file);

    /* Analytical EQ curve & ReplayGain attenuation + 10-band live energy */
    CkAudioDsp dsp;
    ck_audio_dsp_init(&dsp, 48000);
    ck_audio_dsp_set_volume(&dsp, 100);
    ck_audio_dsp_set_eq_enabled(&dsp, true);
    ck_audio_dsp_set_band(&dsp, 4, 9.0); /* 1 kHz +9 dB */
    assert(ck_audio_dsp_eval_eq_db(&dsp, 1000.0) > 8.0);
    assert(fabs(ck_audio_dsp_eval_eq_db(&dsp, 60.0)) < 1.5);

    ck_audio_dsp_reset_state(&dsp);
    ck_audio_dsp_set_eq_enabled(&dsp, false);
    double rms_0 = measure_sine_rms(&dsp, 1000.0);
    CkAudioVisFrame vis;
    ck_audio_dsp_get_vis(&dsp, &vis);
    assert(vis.eq_levels[4] > 20); /* 1 kHz live EQ band meter active */

    ck_audio_dsp_reset_state(&dsp);
    ck_audio_dsp_set_replaygain(&dsp, true, -6.02);
    double rms_rg = measure_sine_rms(&dsp, 1000.0);
    assert(rms_rg < rms_0 * 0.55 && rms_rg > rms_0 * 0.45);

    /* MPRIS2 lifecycle (tolerates headless no-session-bus gracefully) */
    CkMprisCallbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    CkAudioMpris *m = ck_audio_mpris_create(&cbs, NULL);
    assert(m != NULL);
    CkAudioLiveState st;
    memset(&st, 0, sizeof(st));
    snprintf(st.title, sizeof(st.title), "MPRIS Test");
    ck_audio_mpris_update(m, &st, 80, false, CK_REPEAT_ALL);
    ck_audio_mpris_poll(m);
    ck_audio_mpris_destroy(m);

    printf("  [OK] test_radio_presets_replaygain_and_mpris\n");
}

int main(void)
{
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = ".";
    char work_dir[512];
    snprintf(work_dir, sizeof(work_dir), "%s/ck-audio-test-%ld", tmp_base, (long)getpid());
    mkdir(work_dir, 0700);

    printf("Running ck-audio unit & integration tests...\n");
    test_bach_demo_playlist();
    test_playlist_roundtrip_and_navigation(work_dir);
    test_dsp_eq_balance_and_vis();
    test_icon_layout();
    test_headless_engine_and_crossfade();
    test_radio_presets_replaygain_and_mpris(work_dir);

    rmdir(work_dir);
    printf("All ck-audio tests PASSED.\n");
    return 0;
}
