/*
 * ck_midi_test.c — Headless unit tests for SHA-256, MIDI config persistence,
 *                  Standard MIDI File (SMF 0/1 & RIFF RMID) parsing,
 *                  SoundFont catalog discovery/validation, dynamic icon
 *                  layout metrics across 32x32..96x96, and headless engine.
 */

#define _GNU_SOURCE
#include "../src/shared/midi/midi_config.h"
#include "../src/shared/midi/midi_engine.h"
#include "../src/shared/midi/midi_icon_layout.h"
#include "../src/shared/midi/sha256.h"
#include "../src/shared/midi/smf_parser.h"
#include "../src/shared/midi/soundfont_catalog.h"

#include <assert.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void test_sha256(const char *work_dir)
{
    CkSha256Ctx ctx;
    uint8_t digest[32];
    char hex[65];

    /* Empty string vector */
    ck_sha256_init(&ctx);
    ck_sha256_final(&ctx, digest);
    ck_sha256_to_hex(digest, hex);
    assert(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);

    /* "abc" vector */
    ck_sha256_init(&ctx);
    ck_sha256_update(&ctx, "abc", 3);
    ck_sha256_final(&ctx, digest);
    ck_sha256_to_hex(digest, hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    /* Multi-block file check */
    char fpath[512];
    snprintf(fpath, sizeof(fpath), "%s/sha_test.bin", work_dir);
    FILE *fp = fopen(fpath, "wb");
    assert(fp != NULL);
    for (int i = 0; i < 1000; ++i) {
        fwrite("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1, 56, fp);
    }
    fclose(fp);
    assert(ck_sha256_file_hex(fpath, hex));
    assert(strlen(hex) == 64);
    unlink(fpath);
}

static void test_midi_config_roundtrip(const char *work_dir)
{
    char cfg_path[512];
    snprintf(cfg_path, sizeof(cfg_path), "%s/sub/midi.conf", work_dir);

    CkMidiConfig wcfg;
    ck_midi_config_init_defaults(&wcfg);
    assert(wcfg.output_mode == CK_MIDI_OUT_AUTO);
    assert(wcfg.gain_percent == 60);
    assert(wcfg.reverb == true);
    assert(wcfg.chorus == true);
    assert(wcfg.virtual_port == false);

    wcfg.output_mode = CK_MIDI_OUT_ALSA_SEQ;
    snprintf(wcfg.alsa_port, sizeof(wcfg.alsa_port), "24:0");
    snprintf(wcfg.alsa_port_name, sizeof(wcfg.alsa_port_name), "UM-ONE MIDI 1");
    snprintf(wcfg.soundfont, sizeof(wcfg.soundfont), "/opt/sf/test.sf2");
    wcfg.gain_percent = 115;
    wcfg.reverb = false;
    wcfg.chorus = true;
    wcfg.virtual_port = true;

    assert(ck_midi_config_save_to_path(&wcfg, cfg_path));

    CkMidiConfig rcfg;
    assert(ck_midi_config_load_from_path(&rcfg, cfg_path));
    assert(rcfg.output_mode == CK_MIDI_OUT_ALSA_SEQ);
    assert(strcmp(rcfg.alsa_port, "24:0") == 0);
    assert(strcmp(rcfg.alsa_port_name, "UM-ONE MIDI 1") == 0);
    assert(strcmp(rcfg.soundfont, "/opt/sf/test.sf2") == 0);
    assert(rcfg.gain_percent == 115);
    assert(rcfg.reverb == false);
    assert(rcfg.chorus == true);
    assert(rcfg.virtual_port == true);
}

static void test_smf_and_rmid_parser(void)
{
    /* 1. Built-in test song */
    CkSmfSong test_song;
    assert(ck_smf_build_test_song(&test_song));
    assert(test_song.event_count > 20);
    assert(test_song.duration_us > 3000000ULL);
    assert(fabs(test_song.initial_bpm - 125.0) < 0.01);
    ck_smf_free(&test_song);

    /* 2. Bundled demo MIDI files */
    char err[256] = {0};
    CkSmfSong canyon;
    assert(ck_smf_parse_file("assets/midi/canyon-horizon.mid", &canyon, err, sizeof(err)));
    assert(canyon.format == 1);
    assert(canyon.track_count == 5);
    assert(fabs(canyon.initial_bpm - 128.0) < 0.1);
    assert(strcmp(canyon.title, "Canyon Horizon (CK Core GM Demo)") == 0);
    assert(canyon.duration_us > 10000000ULL);
    for (size_t i = 1; i < canyon.event_count; ++i) {
        assert(canyon.events[i].time_us >= canyon.events[i - 1].time_us);
    }
    ck_smf_free(&canyon);

    CkSmfSong bach;
    assert(ck_smf_parse_file("assets/midi/bach-prelude-c.mid", &bach, err, sizeof(err)));
    assert(bach.format == 1);
    assert(fabs(bach.initial_bpm - 96.0) < 0.1);
    assert(bach.duration_us > 10000000ULL);
    ck_smf_free(&bach);

    /* 3. Synthetic Format-0 SMF wrapped inside a Windows 95 RIFF RMID container */
    static const uint8_t raw_smf0[] = {
        'M','T','h','d', 0,0,0,6,  0,0,  0,1,  0,96,
        'M','T','r','k', 0,0,0,19,
        0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20, /* 500,000 us/qn = 120 BPM */
        0x00, 0x90, 0x3C, 0x64,                   /* Note On C4 at tick 0 */
        0x60, 0x80, 0x3C, 0x00,                   /* Note Off C4 at tick 96 (0.5s) */
        0x00, 0xFF, 0x2F, 0x00                    /* End of track */
    };
    uint8_t rmid[128];
    uint32_t data_len = (uint32_t)sizeof(raw_smf0);
    uint32_t riff_len = 4u + 8u + data_len;
    memcpy(rmid, "RIFF", 4);
    rmid[4] = (uint8_t)(riff_len & 0xFFu);
    rmid[5] = (uint8_t)((riff_len >> 8) & 0xFFu);
    rmid[6] = 0; rmid[7] = 0;
    memcpy(rmid + 8, "RMIDdata", 8);
    rmid[16] = (uint8_t)(data_len & 0xFFu);
    rmid[17] = 0; rmid[18] = 0; rmid[19] = 0;
    memcpy(rmid + 20, raw_smf0, sizeof(raw_smf0));
    rmid[20 + sizeof(raw_smf0)] = 0; /* odd-length RIFF pad byte */

    CkSmfSong rmid_song;
    assert(ck_smf_parse_memory(rmid, 20 + sizeof(raw_smf0) + 1, "test.rmi", &rmid_song, err, sizeof(err)));
    assert(rmid_song.format == 0);
    assert(rmid_song.duration_us == 500000ULL);
    assert(strcmp(rmid_song.title, "test.rmi") == 0);
    ck_smf_free(&rmid_song);

    /* 4. Reject malformed / truncated inputs */
    CkSmfSong bad;
    const uint8_t junk[24] = "NOT_A_MIDI_FILE_1234567";
    assert(!ck_smf_parse_memory(junk, sizeof(junk), "bad.mid", &bad, err, sizeof(err)));
    assert(!ck_smf_parse_memory(raw_smf0, 18, "trunc.mid", &bad, err, sizeof(err)));

    /* GM patch table sanity */
    assert(strcmp(ck_smf_gm_program_name(0, false), "Acoustic Grand Piano") == 0);
    assert(strcmp(ck_smf_gm_program_name(0, true), "Standard Drum Kit") == 0);
}

static void test_soundfont_catalog_and_icon_layout(const char *work_dir)
{
    char bundled_dir[512], user_dir[512], xdg_cfg[512];
    snprintf(bundled_dir, sizeof(bundled_dir), "%s/bundled_sf", work_dir);
    snprintf(user_dir, sizeof(user_dir), "%s/user_sf", work_dir);
    snprintf(xdg_cfg, sizeof(xdg_cfg), "%s/xdg_cfg", work_dir);
    mkdir(bundled_dir, 0700);
    mkdir(user_dir, 0700);
    mkdir(xdg_cfg, 0700);

    /* Valid RIFF....sfbk stub vs invalid file */
    char fake_sf[600], bad_sf[600];
    snprintf(fake_sf, sizeof(fake_sf), "%s/TimGM6mb.sf2", bundled_dir);
    snprintf(bad_sf, sizeof(bad_sf), "%s/not_a_sf.sf2", bundled_dir);

    FILE *fp = fopen(fake_sf, "wb");
    assert(fp != NULL);
    const uint8_t sfbk_hdr[16] = { 'R','I','F','F', 8,0,0,0, 's','f','b','k', 'L','I','S','T' };
    fwrite(sfbk_hdr, 1, sizeof(sfbk_hdr), fp);
    fclose(fp);

    fp = fopen(bad_sf, "wb");
    assert(fp != NULL);
    fwrite("plain text file", 1, 15, fp);
    fclose(fp);

    assert(ck_soundfont_validate_file(fake_sf));
    assert(!ck_soundfont_validate_file(bad_sf));

    setenv("CK_SOUNDFONT_BUNDLED_DIR", bundled_dir, 1);
    setenv("CK_SOUNDFONT_USER_DIR", user_dir, 1);
    setenv("CK_SOUNDFONT_SYSTEM_DIR", "", 1);
    setenv("XDG_CONFIG_HOME", xdg_cfg, 1);

    CkSoundFontList list;
    ck_soundfont_catalog_scan(&list);
    int remote_total = 0;
    const CkSoundFontRemoteSpec *rspecs = ck_soundfont_remote_specs(&remote_total);
    /* TimGM6mb.sf2 is bundled + (remote_total - 1) remaining online entries; bad_sf rejected */
    assert(list.count == remote_total);
    assert(list.items[0].status == CK_SF_BUNDLED);
    assert(strcmp(list.items[0].filename, "TimGM6mb.sf2") == 0);
    for (int i = 0; i < remote_total; ++i) {
        assert(strcmp(list.items[i].id, rspecs[i].id) == 0);
        assert(list.items[i].remote_index == i);
    }

    /* Verify list order stays strictly invariant when an online entry (e.g. MuseScore_General.sf3)
     * is downloaded into user_dir or removed again, and non-catalog system files sort stably. */
    char sys_dir[512];
    snprintf(sys_dir, sizeof(sys_dir), "%s/sys_sf", work_dir);
    mkdir(sys_dir, 0700);
    char sys_b[600], sys_a[600], dl_ms[600];
    snprintf(sys_b, sizeof(sys_b), "%s/zeta-bank.sf2", sys_dir);
    snprintf(sys_a, sizeof(sys_a), "%s/alpha-bank.sf2", sys_dir);
    snprintf(dl_ms, sizeof(dl_ms), "%s/MuseScore_General.sf3", user_dir);

    fp = fopen(sys_b, "wb"); assert(fp != NULL); fwrite(sfbk_hdr, 1, sizeof(sfbk_hdr), fp); fclose(fp);
    fp = fopen(sys_a, "wb"); assert(fp != NULL); fwrite(sfbk_hdr, 1, sizeof(sfbk_hdr), fp); fclose(fp);
    setenv("CK_SOUNDFONT_SYSTEM_DIR", sys_dir, 1);

    CkSoundFontList before_dl;
    ck_soundfont_catalog_scan(&before_dl);
    assert(before_dl.count == remote_total + 2);
    assert(before_dl.items[2].status == CK_SF_AVAILABLE_ONLINE);
    assert(strcmp(before_dl.items[2].filename, "MuseScore_General.sf3") == 0);
    assert(strcmp(before_dl.items[remote_total].filename, "alpha-bank.sf2") == 0);
    assert(strcmp(before_dl.items[remote_total + 1].filename, "zeta-bank.sf2") == 0);

    /* Simulate completed download of MuseScore_General.sf3: must remain at exact same index! */
    fp = fopen(dl_ms, "wb"); assert(fp != NULL); fwrite(sfbk_hdr, 1, sizeof(sfbk_hdr), fp); fclose(fp);
    CkSoundFontList after_dl;
    ck_soundfont_catalog_scan(&after_dl);
    assert(after_dl.count == before_dl.count);
    for (int i = 0; i < after_dl.count; ++i) {
        assert(strcmp(after_dl.items[i].id, before_dl.items[i].id) == 0);
        assert(strcmp(after_dl.items[i].filename, before_dl.items[i].filename) == 0);
    }
    assert(after_dl.items[2].status == CK_SF_DOWNLOADED);

    /* Simulate removal: must return to CK_SF_AVAILABLE_ONLINE at the exact same index! */
    assert(ck_soundfont_remove_entry(&after_dl.items[2]));
    CkSoundFontList after_rm;
    ck_soundfont_catalog_scan(&after_rm);
    assert(after_rm.count == before_dl.count);
    for (int i = 0; i < after_rm.count; ++i) {
        assert(strcmp(after_rm.items[i].id, before_dl.items[i].id) == 0);
    }
    assert(after_rm.items[2].status == CK_SF_AVAILABLE_ONLINE);
    setenv("CK_SOUNDFONT_SYSTEM_DIR", "", 1);

    CkMidiConfig cfg;
    ck_midi_config_init_defaults(&cfg);
    char resolved[1024];
    assert(ck_soundfont_resolve_active_path(&cfg, resolved, sizeof(resolved)));
    assert(strstr(resolved, "TimGM6mb.sf2") != NULL);

    unsetenv("CK_SOUNDFONT_BUNDLED_DIR");
    unsetenv("CK_SOUNDFONT_USER_DIR");
    unsetenv("CK_SOUNDFONT_SYSTEM_DIR");

    /* Dynamic icon layout checks across all 4 CDE icon geometries */
    const int sizes[4] = { 32, 48, 64, 96 };
    const int expected_bars[4] = { 4, 6, 8, 8 };
    for (int i = 0; i < 4; ++i) {
        CkMidiIconLayout lay;
        ck_midi_compute_icon_layout(sizes[i], sizes[i], &lay);
        assert(lay.bar_count == expected_bars[i]);
        assert(lay.header_y >= lay.margin);
        assert(lay.bars_top > lay.header_y + lay.header_h);
        assert(lay.bars_top + lay.bars_height <= sizes[i] - lay.margin);
        int total_bw = lay.bar_count * lay.bar_width + (lay.bar_count - 1) * lay.bar_gap;
        assert(total_bw <= sizes[i] - 2 * lay.margin);
    }

    unsigned char levels[16] = { 127, 0, 0, 0, 64, 0, 0, 0, 0, 100, 0, 0, 0, 0, 0, 32 };
    int folded[8] = {0};
    ck_midi_fold_channel_bars(levels, 4, folded);
    assert(folded[0] == 100);
    assert(folded[1] >= 50 && folded[1] <= 51);
    assert(folded[2] >= 78 && folded[2] <= 79);
    assert(folded[3] >= 25 && folded[3] <= 26);

    /* System bell / MIDI pitch & tone synthesis check */
    assert(ck_midi_hz_to_note(440) == 69); /* A4 */
    assert(ck_midi_hz_to_note(262) == 60); /* C4 */
    assert(ck_midi_hz_to_note(880) == 81); /* A5 */
    int16_t bell_pcm[44100 * 2];
    size_t bframes = ck_midi_synthesize_bell_pcm(75, 440, 100, 44100, bell_pcm, 44100);
    assert(bframes == 4410);
    int64_t energy = 0;
    for (size_t i = 0; i < bframes * 2; ++i) {
        energy += (int64_t)bell_pcm[i] * (int64_t)bell_pcm[i];
    }
    assert(energy > 1000000LL);

    /* Headless engine lifecycle + realtime SoundFont hot-swap check */
    setenv("CK_MIDI_FORCE_HEADLESS", "1", 1);
    ck_midi_config_init_defaults(&cfg);
    CkMidiEngine *eng = ck_midi_engine_create(&cfg);
    assert(eng != NULL);
    CkSmfSong tsong;
    assert(ck_smf_build_test_song(&tsong));
    assert(ck_midi_engine_load_song(eng, &tsong));
    ck_midi_engine_set_channel_mute(eng, 2, true);
    ck_midi_engine_set_channel_solo(eng, 0, true);
    ck_midi_engine_seek_us(eng, 500000ULL);
    CkMidiLiveState st;
    ck_midi_engine_get_state(eng, &st);
    assert(st.position_us == 500000ULL);
    assert(st.channel_muted[2] == true);
    assert(st.channel_solo[0] == true);

    char bundled_real[PATH_MAX];
    if (realpath("third_party/soundfonts/TimGM6mb.sf2", bundled_real) != NULL) {
        char alt_sf[600];
        snprintf(alt_sf, sizeof(alt_sf), "%s/AltBank.sf2", work_dir);
        assert(symlink(bundled_real, alt_sf) == 0);

        /* 1. Stopped reload updates resolved output immediately */
        CkMidiConfig alt_cfg = cfg;
        snprintf(alt_cfg.soundfont, sizeof(alt_cfg.soundfont), "%s", alt_sf);
        assert(ck_midi_engine_reload_config(eng, &alt_cfg));
        ck_midi_engine_get_state(eng, &st);
        assert(strcmp(st.backend_label, "FluidSynth (AltBank.sf2)") == 0);

        /* Reset to default TimGM6mb.sf2, start loop playback, and hot-swap mid-playback */
        assert(ck_midi_engine_reload_config(eng, &cfg));
        ck_midi_engine_set_channel_solo(eng, 0, false);
        ck_midi_engine_set_loop(eng, true);
        assert(ck_midi_engine_play(eng));
        ck_midi_engine_get_state(eng, &st);
        assert(st.playing == true);
        assert(strstr(st.backend_label, "TimGM6mb.sf2") != NULL);

        /* Fast-path synth parameter update (gain/reverb/chorus) */
        CkMidiConfig gain_cfg = cfg;
        gain_cfg.gain_percent = 95;
        gain_cfg.reverb = false;
        assert(ck_midi_engine_reload_config(eng, &gain_cfg));
        ck_midi_engine_get_state(eng, &st);
        assert(st.playing == true);
        assert(strstr(st.backend_label, "TimGM6mb.sf2") != NULL);

        /* Full SoundFont hot-swap during active loop playback */
        assert(ck_midi_engine_reload_config(eng, &alt_cfg));
        bool swapped = false;
        for (int attempt = 0; attempt < 150; ++attempt) {
            usleep(10000); /* 10 ms */
            ck_midi_engine_get_state(eng, &st);
            assert(st.playing == true);
            if (strcmp(st.backend_label, "FluidSynth (Headless, AltBank.sf2)") == 0) {
                swapped = true;
                break;
            }
        }
        assert(swapped);
        assert(st.position_us > 500000ULL);
        unlink(alt_sf);
    }

    ck_midi_engine_stop(eng);
    ck_midi_engine_destroy(eng);
    ck_smf_free(&tsong);
    unsetenv("CK_MIDI_FORCE_HEADLESS");
}

int main(void)
{
    const char *tmp_base = getenv("TMPDIR");
    if (!tmp_base || !tmp_base[0]) tmp_base = "/var/tmp";
    char tmpl[512];
    snprintf(tmpl, sizeof(tmpl), "%s/ck-midi-test-XXXXXX", tmp_base);
    char *work = mkdtemp(tmpl);
    assert(work != NULL);

    test_sha256(work);
    test_midi_config_roundtrip(work);
    test_smf_and_rmid_parser();
    test_soundfont_catalog_and_icon_layout(work);

    char cleanup_cmd[600];
    snprintf(cleanup_cmd, sizeof(cleanup_cmd), "rm -rf '%s'", work);
    int rc = system(cleanup_cmd);
    (void)rc;

    printf("ck-midi-test: all assertions passed.\n");
    return 0;
}
