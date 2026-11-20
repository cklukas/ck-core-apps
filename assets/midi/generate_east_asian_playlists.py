#!/usr/bin/env python3
"""
generate_east_asian_playlists.py — Generate 6 separate public-domain East Asian
classical MIDI demo playlists (3 Japan, 3 China — strictly grouped by composer /
tradition, never mixing composers) for CK Core Apps (ck-audio):

  Japan:
    1. japan-yatsuhashi-kengyo.m3u   (Yatsuhashi Kengyo, 1614-1685)
    2. japan-rentaro-taki.m3u        (Rentaro Taki, 1879-1903)
    3. japan-classical-tradition.m3u (Edo & Heian Classical Tradition)

  China:
    4. china-abing.m3u               (Abing / Hua Yanjun, 1893-1950)
    5. china-liu-tianhua.m3u         (Liu Tianhua, 1895-1932)
    6. china-classical-tradition.m3u (Tang / Ming / Qing Classical Tradition)

All underlying compositions are public domain worldwide. These clean-room
General MIDI encodings (using GM Koto, Shamisen, Shakuhachi, Taiko Drum,
Fiddle/Erhu, Flute/Dizi, and Harp) are dedicated to the public domain (CC0 1.0).
"""

import os
import struct

PPQ = 480


def vlq(val: int) -> bytes:
    if val < 0:
        val = 0
    out = [val & 0x7F]
    val >>= 7
    while val:
        out.append((val & 0x7F) | 0x80)
        val >>= 7
    out.reverse()
    return bytes(out)


def meta_event(meta_type: int, payload: bytes) -> bytes:
    return bytes([0xFF, meta_type]) + vlq(len(payload)) + payload


def tempo_event(bpm: float) -> bytes:
    us = int(round(60_000_000.0 / bpm))
    return meta_event(0x51, struct.pack(">I", us)[1:])


def timesig_event(num: int, den: int) -> bytes:
    den_pow = {1: 0, 2: 1, 4: 2, 8: 3, 16: 4}[den]
    return meta_event(0x58, bytes([num, den_pow, 24, 8]))


def text_event(meta_type: int, text: str) -> bytes:
    return meta_event(meta_type, text.encode("ascii", errors="replace"))


def build_track(events):
    events = sorted(events, key=lambda e: (e[0], e[1]))
    body = bytearray()
    last_tick = 0
    for tick, _, raw in events:
        dt = max(0, tick - last_tick)
        last_tick = tick
        body.extend(vlq(dt))
        body.extend(raw)
    body.extend(vlq(0))
    body.extend(b"\xFF\x2F\x00")
    return b"MTrk" + struct.pack(">I", len(body)) + bytes(body)


def write_smf(path: str, title: str, copyright_str: str, bpm: float,
              tracks_events, time_sig=(4, 4)):
    conductor = [
        (0, 0, text_event(0x03, title)),
        (0, 1, text_event(0x02, copyright_str)),
        (0, 2, timesig_event(time_sig[0], time_sig[1])),
        (0, 3, tempo_event(bpm)),
    ]
    all_tracks = [build_track(conductor)]
    for t_ev in tracks_events:
        all_tracks.append(build_track(t_ev))
    header = b"MThd" + struct.pack(">IHHH", 6, 1, len(all_tracks), PPQ)
    with open(path, "wb") as f:
        f.write(header)
        for trk in all_tracks:
            f.write(trk)


NOTE_MAP = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def n(name) -> int:
    if name in ("R", "-", None):
        return -1
    if isinstance(name, int):
        return name
    base = NOTE_MAP[name[0].upper()]
    idx = 1
    if len(name) > 1 and name[1] in ("#", "b"):
        base += 1 if name[1] == "#" else -1
        idx = 2
    octave = int(name[idx:])
    return (octave + 1) * 12 + base


def init_voice(ch: int, program: int, track_name: str, volume: int = 100,
               pan: int = 64, reverb: int = 56):
    return [
        (0, 0, text_event(0x03, track_name)),
        (0, 1, bytes([0xC0 | ch, program & 0x7F])),
        (0, 2, bytes([0xB0 | ch, 7, volume & 0x7F])),
        (0, 3, bytes([0xB0 | ch, 10, pan & 0x7F])),
        (0, 4, bytes([0xB0 | ch, 91, reverb & 0x7F])),
    ]


def add_note(ev, ch: int, pitch, start_beats: float, dur_beats: float,
             vel: int = 84, legato: float = 0.94):
    p = n(pitch)
    if p < 0:
        return
    t0 = int(round(start_beats * PPQ))
    t1 = max(t0 + 24, int(round((start_beats + dur_beats * legato) * PPQ)))
    ev.append((t0, 20, bytes([0x90 | ch, p & 0x7F, max(1, min(127, vel))])))
    ev.append((t1, 10, bytes([0x80 | ch, p & 0x7F, 0])))


def add_chord(ev, ch: int, pitches, start_beats: float, dur_beats: float,
              vel: int = 76, legato: float = 0.94, roll_beats: float = 0.0):
    for i, p in enumerate(pitches):
        add_note(ev, ch, p, start_beats + i * roll_beats,
                 max(0.1, dur_beats - i * roll_beats), vel=vel, legato=legato)


def add_seq(ev, ch: int, seq, start_beats: float = 0.0, vel: int = 84,
            legato: float = 0.93) -> float:
    t = start_beats
    for item in seq:
        if len(item) == 2:
            p, d = item
            v = vel
        else:
            p, d, v = item
        if isinstance(p, (list, tuple)):
            add_chord(ev, ch, p, t, d, vel=v, legato=legato)
        else:
            add_note(ev, ch, p, t, d, vel=v, legato=legato)
        t += d
    return t


def dur_sec(beats: float, bpm: float) -> int:
    return max(20, int(round(beats * (60.0 / bpm))))


def write_m3u(path: str, entries):
    with open(path, "w", encoding="utf-8") as f:
        f.write("#EXTM3U\n")
        for fn, title, dur in entries:
            f.write(f"#EXTINF:{dur},{title}\n")
            f.write(f"{fn}\n")


def make_aba_piece(out_dir, fn, title, copy_str, bpm, time_sig,
                   mel_cfg, acc_cfg, sec_a, sec_b, chords_a, chords_b,
                   bars_a, bars_b, bass_cfg=None, extra_cfg=None, style="koto"):
    """Full A - A' - B - A multi-section performance."""
    mel = init_voice(0, mel_cfg[0], mel_cfg[1], volume=mel_cfg[2], pan=54, reverb=58)
    acc = init_voice(1, acc_cfg[0], acc_cfg[1], volume=acc_cfg[2], pan=72, reverb=60)
    bass = init_voice(2, bass_cfg[0], bass_cfg[1], volume=bass_cfg[2], pan=64, reverb=50) if bass_cfg else None
    extra = init_voice(3, extra_cfg[0], extra_cfg[1], volume=extra_cfg[2], pan=44, reverb=62) if extra_cfg else None

    bar_beats = float(time_sig[0]) * (4.0 / float(time_sig[1]))
    t = 0.0

    def emit_section(seq, chords, nbars, vel_m, use_extra, oct_shift=0):
        nonlocal t
        shifted = [((n(p) + oct_shift) if (isinstance(p, str) and n(p) > 0) else p, d) for p, d in seq]
        add_seq(mel, 0, shifted, t, vel=vel_m, legato=0.94)
        if extra and use_extra:
            add_seq(extra, 3, [(p, d, max(54, vel_m - 12)) for p, d in seq], t, vel=max(54, vel_m - 12), legato=0.96)
        for b in range(nbars):
            bt = t + b * bar_beats
            bn, ch = chords[b % len(chords)]
            if bass:
                add_note(bass, 2, bn, bt, bar_beats * 0.92, vel=76)
            if style == "koto":
                add_chord(acc, 1, ch, bt, bar_beats * 0.9, vel=70, roll_beats=0.07)
                if bar_beats >= 3.0:
                    add_note(acc, 1, ch[-1], bt + bar_beats * 0.5, bar_beats * 0.45, vel=64)
            elif style == "arp":
                steps = max(4, int(round(bar_beats * 2)))
                sd = bar_beats / steps
                for k in range(steps):
                    add_note(acc, 1, ch[k % len(ch)], bt + k * sd, sd * 0.95, vel=64 + (k == 0) * 8)
            elif style == "taiko":
                add_note(acc, 1, ch[0], bt, 0.5, vel=78)
                add_note(acc, 1, ch[-1], bt + bar_beats * 0.5, 0.5, vel=66)
                if bar_beats >= 4.0:
                    add_note(acc, 1, ch[0], bt + bar_beats * 0.75, 0.4, vel=62)
            else:
                add_chord(acc, 1, ch, bt, bar_beats * 0.94, vel=68)
        t += nbars * bar_beats

    # Full A -> A' (layered) -> B (contrasting middle) -> A (reprise) -> Coda
    emit_section(sec_a, chords_a, bars_a, 84, False, 0)
    emit_section(sec_a, chords_a, bars_a, 92, True, 0)
    emit_section(sec_b, chords_b, bars_b, 96, True, 0)
    emit_section(sec_a, chords_a, bars_a, 88, True, 0)

    bn_f, ch_f = chords_a[-1]
    add_chord(acc, 1, ch_f, t, bar_beats * 1.5, vel=72, roll_beats=0.08)
    if bass:
        add_note(bass, 2, bn_f, t, bar_beats * 1.5, vel=76)
    t += bar_beats * 1.5

    tracks = [mel, acc]
    if bass:
        tracks.append(bass)
    if extra:
        tracks.append(extra)
    write_smf(os.path.join(out_dir, fn), title, copy_str, bpm, tracks, time_sig=time_sig)
    return fn, title, dur_sec(t, bpm)


# ============================================================================
# JAPAN 1: YATSUHASHI KENGYO (1614-1685)
# ============================================================================
def build_japan_kengyo(out_dir: str):
    cp = "Public Domain (Yatsuhashi Kengyo, 1614-1685 / CC0 MIDI encoding)"
    entries = [
        make_aba_piece(
            out_dir, "japan-kengyo-rokudan-no-shirabe.mid",
            "Yatsuhashi Kengyo - Rokudan no Shirabe (Six Variations for Koto)", cp,
            84.0, (4, 4), (107, "Solo Koto", 106), (107, "Koto Resonance", 84),
            [("D5", 1.0), ("A4", 0.5), ("Bb4", 0.5), ("D5", 1.0), ("E5", 1.0),
             ("F5", 0.5), ("E5", 0.5), ("D5", 1.0), ("A4", 2.0),
             ("Bb4", 0.5), ("A4", 0.5), ("G4", 0.5), ("F4", 0.5), ("E4", 1.0), ("D4", 1.0),
             ("A4", 0.5), ("Bb4", 0.5), ("D5", 1.0), ("A4", 2.0)],
            [("F5", 0.5), ("E5", 0.5), ("D5", 0.5), ("Bb4", 0.5), ("A4", 1.0), ("D5", 1.0),
             ("G5", 0.5), ("F5", 0.5), ("E5", 0.5), ("D5", 0.5), ("A4", 2.0),
             ("Bb4", 1.0), ("D5", 0.5), ("E5", 0.5), ("F5", 1.0), ("E5", 1.0),
             ("D5", 1.5), ("A4", 0.5), ("D5", 2.0)],
            [("D3", ["D3", "A3", "D4"]), ("A2", ["A3", "Bb3", "E4"]),
             ("G2", ["G3", "D4", "F4"]), ("D3", ["D3", "A3", "D4"])],
            [("Bb2", ["Bb3", "D4", "F4"]), ("G2", ["G3", "D4", "G4"]),
             ("A2", ["A3", "E4", "A4"]), ("D3", ["D3", "A3", "D4"])],
            4, 4, extra_cfg=(77, "Shakuhachi", 76), style="koto"),

        make_aba_piece(
            out_dir, "japan-kengyo-midare.mid",
            "Yatsuhashi Kengyo - Midare (Rinzetsu for Koto)", cp,
            78.0, (4, 4), (107, "Solo Koto", 106), (107, "Koto Bass", 86),
            [("A4", 1.5), ("Bb4", 0.5), ("D5", 1.0), ("A4", 1.0),
             ("E5", 1.0), ("F5", 0.5), ("E5", 0.5), ("D5", 2.0),
             ("Bb4", 1.0), ("A4", 1.0), ("F4", 1.0), ("E4", 1.0),
             ("D4", 2.0), ("A4", 2.0)],
            [("D5", 0.5), ("E5", 0.5), ("F5", 1.0), ("A5", 1.0), ("F5", 1.0),
             ("E5", 0.5), ("D5", 0.5), ("Bb4", 1.0), ("A4", 2.0),
             ("F5", 1.0), ("E5", 0.5), ("D5", 0.5), ("Bb4", 1.0), ("A4", 1.0),
             ("D5", 3.0), ("R", 1.0)],
            [("D2", ["D3", "A3", "D4"]), ("A2", ["A3", "E4", "F4"]),
             ("Bb1", ["Bb2", "F3", "Bb3"]), ("D2", ["D3", "A3", "D4"])],
            [("F2", ["F3", "A3", "D4"]), ("A2", ["A3", "D4", "E4"]),
             ("Bb1", ["Bb2", "F3", "A3"]), ("D2", ["D3", "A3", "D4"])],
            4, 4, style="koto"),

        make_aba_piece(
            out_dir, "japan-kengyo-hachidan-no-shirabe.mid",
            "Yatsuhashi Kengyo - Hachidan no Shirabe (Eight Variations)", cp,
            90.0, (4, 4), (107, "Solo Koto", 106), (107, "Koto Duet", 86),
            [("E5", 0.5), ("F5", 0.5), ("A5", 1.0), ("F5", 0.5), ("E5", 0.5), ("B4", 1.0),
             ("C5", 0.5), ("B4", 0.5), ("A4", 1.0), ("E4", 2.0),
             ("A4", 0.5), ("B4", 0.5), ("C5", 1.0), ("E5", 1.0), ("F5", 1.0),
             ("E5", 2.0), ("A4", 2.0)],
            [("A5", 1.0), ("F5", 0.5), ("E5", 0.5), ("C5", 1.0), ("B4", 1.0),
             ("A4", 0.5), ("B4", 0.5), ("C5", 1.0), ("E5", 2.0),
             ("F5", 0.5), ("E5", 0.5), ("C5", 0.5), ("B4", 0.5), ("A4", 1.0), ("E4", 1.0),
             ("A4", 3.0), ("R", 1.0)],
            [("A2", ["A3", "E4", "A4"]), ("E2", ["E3", "B3", "E4"]),
             ("F2", ["F3", "C4", "F4"]), ("A2", ["A3", "E4", "A4"])],
            [("F2", ["F3", "C4", "A4"]), ("E2", ["E3", "B3", "E4"]),
             ("C2", ["C3", "E3", "A3"]), ("A2", ["A3", "E4", "A4"])],
            4, 4, extra_cfg=(77, "Shakuhachi", 74), style="koto"),
    ]
    write_m3u(os.path.join(out_dir, "japan-yatsuhashi-kengyo.m3u"), entries)
    return entries


# ============================================================================
# JAPAN 2: RENTARO TAKI (1879-1903)
# ============================================================================
def build_japan_taki(out_dir: str):
    cp = "Public Domain (Rentaro Taki, 1879-1903 / CC0 MIDI encoding)"
    entries = [
        make_aba_piece(
            out_dir, "japan-taki-kojo-no-tsuki.mid",
            "Rentaro Taki - Kojo no Tsuki (Moon over the Ruined Castle, 1901)", cp,
            70.0, (4, 4), (77, "Shakuhachi", 104), (107, "Koto", 86),
            [("A4", 0.5), ("A4", 0.5), ("D5", 1.0), ("E5", 0.5), ("F5", 0.5), ("E5", 1.0),
             ("D5", 1.0), ("Bb4", 0.5), ("Bb4", 0.5), ("A4", 2.0),
             ("A4", 0.5), ("A4", 0.5), ("Bb4", 1.0), ("D5", 0.5), ("E5", 0.5), ("F5", 1.0),
             ("E5", 1.0), ("D5", 0.5), ("C#5", 0.5), ("D5", 2.0)],
            [("F5", 1.0), ("G5", 0.5), ("A5", 0.5), ("G5", 1.0), ("F5", 1.0),
             ("E5", 1.0), ("D5", 0.5), ("E5", 0.5), ("A4", 2.0),
             ("Bb4", 1.0), ("D5", 0.5), ("F5", 0.5), ("E5", 1.0), ("C#5", 1.0),
             ("D5", 3.0), ("R", 1.0)],
            [("D2", ["D3", "A3", "D4"]), ("Bb1", ["Bb2", "F3", "Bb3"]),
             ("G2", ["G3", "Bb3", "D4"]), ("A2", ["A3", "C#4", "E4"])],
            [("F2", ["F3", "A3", "C4"]), ("A2", ["A3", "C#4", "E4"]),
             ("G2", ["G3", "Bb3", "D4"]), ("D2", ["D3", "A3", "D4"])],
            4, 4, bass_cfg=(48, "Strings", 76), style="koto"),

        make_aba_piece(
            out_dir, "japan-taki-hana.mid",
            "Rentaro Taki - Hana (Cherry Blossoms on the Sumida River, 1900)", cp,
            102.0, (4, 4), (73, "Flute", 102), (107, "Koto", 86),
            [("G4", 0.5), ("A4", 0.5), ("B4", 0.5), ("D5", 0.5), ("E5", 1.0), ("D5", 1.0),
             ("B4", 0.5), ("A4", 0.5), ("G4", 0.5), ("E4", 0.5), ("G4", 2.0),
             ("A4", 0.5), ("B4", 0.5), ("D5", 0.5), ("E5", 0.5), ("G5", 1.0), ("E5", 1.0),
             ("D5", 0.5), ("B4", 0.5), ("A4", 0.5), ("G4", 0.5), ("G4", 2.0)],
            [("E5", 1.0), ("G5", 0.5), ("A5", 0.5), ("G5", 1.0), ("E5", 1.0),
             ("D5", 1.0), ("B4", 0.5), ("A4", 0.5), ("G4", 2.0),
             ("C5", 0.5), ("D5", 0.5), ("E5", 1.0), ("D5", 0.5), ("B4", 0.5), ("A4", 1.0),
             ("G4", 3.0), ("R", 1.0)],
            [("G2", ["G3", "B3", "D4"]), ("E2", ["E3", "G3", "B3"]),
             ("C2", ["C3", "E3", "G3"]), ("G2", ["G3", "B3", "D4"])],
            [("C2", ["C3", "E3", "G3"]), ("G2", ["G3", "B3", "D4"]),
             ("D2", ["D3", "F#3", "A3"]), ("G2", ["G3", "B3", "D4"])],
            4, 4, bass_cfg=(46, "Harp", 82), style="arp"),

        make_aba_piece(
            out_dir, "japan-taki-hakone-hachiri.mid",
            "Rentaro Taki - Hakone Hachi-ri (Eight Ri of Hakone, 1901)", cp,
            114.0, (4, 4), (73, "Flute & Winds", 102), (0, "Piano", 86),
            [("C5", 1.0), ("E5", 0.5), ("G5", 0.5), ("A5", 1.0), ("G5", 1.0),
             ("E5", 0.5), ("D5", 0.5), ("C5", 0.5), ("D5", 0.5), ("E5", 2.0),
             ("G5", 1.0), ("A5", 0.5), ("C6", 0.5), ("A5", 1.0), ("G5", 1.0),
             ("E5", 0.5), ("D5", 0.5), ("C5", 1.0), ("C5", 2.0)],
            [("A5", 1.0), ("G5", 1.0), ("E5", 1.0), ("G5", 1.0),
             ("A5", 0.5), ("C6", 0.5), ("A5", 1.0), ("G5", 2.0),
             ("E5", 1.0), ("D5", 0.5), ("C5", 0.5), ("D5", 1.0), ("E5", 1.0),
             ("C5", 3.0), ("R", 1.0)],
            [("C2", ["C3", "E3", "G3"]), ("G2", ["G3", "B3", "D4"]),
             ("F2", ["F3", "A3", "C4"]), ("C2", ["C3", "E3", "G3"])],
            [("F2", ["F3", "A3", "C4"]), ("C2", ["C3", "E3", "G3"]),
             ("G2", ["G3", "B3", "D4"]), ("C2", ["C3", "E3", "G3"])],
            4, 4, bass_cfg=(43, "Basses", 84), style="arp"),

        make_aba_piece(
            out_dir, "japan-taki-minuet-b-minor.mid",
            "Rentaro Taki - Minuet in B Minor (Piano, 1900)", cp,
            96.0, (3, 4), (0, "Piano RH", 102), (0, "Piano LH", 84),
            [("F#4", 1.0), ("B4", 1.0), ("D5", 1.0), ("C#5", 1.5), ("B4", 0.5), ("A#4", 1.0),
             ("B4", 1.0), ("F#4", 1.0), ("D4", 1.0), ("F#4", 3.0)],
            [("D5", 1.0), ("E5", 1.0), ("F#5", 1.0), ("E5", 1.0), ("D5", 1.0), ("C#5", 1.0),
             ("B4", 1.0), ("C#5", 1.0), ("A#4", 1.0), ("B4", 3.0)],
            [("B1", ["B2", "D3", "F#3"]), ("F#2", ["F#3", "A#3", "C#4"]),
             ("G2", ["G3", "B3", "D4"]), ("B1", ["B2", "D3", "F#3"])],
            [("D2", ["D3", "F#3", "A3"]), ("E2", ["E3", "G3", "B3"]),
             ("F#2", ["F#3", "A#3", "C#4"]), ("B1", ["B2", "D3", "F#3"])],
            4, 4, style="arp"),
    ]
    write_m3u(os.path.join(out_dir, "japan-rentaro-taki.m3u"), entries)
    return entries


# ============================================================================
# JAPAN 3: EDO & HEIAN CLASSICAL TRADITION
# ============================================================================
def build_japan_tradition(out_dir: str):
    cp = "Public Domain (Japanese Classical Tradition / CC0 MIDI encoding)"
    entries = [
        make_aba_piece(
            out_dir, "japan-traditional-sakura-sakura.mid",
            "Japanese Edo Tradition - Sakura Sakura (Cherry Blossoms)", cp,
            74.0, (4, 4), (107, "Koto", 106), (107, "Koto Harmony", 84),
            [("A4", 1.0), ("A4", 1.0), ("B4", 2.0), ("A4", 1.0), ("A4", 1.0), ("B4", 2.0),
             ("A4", 1.0), ("B4", 1.0), ("C5", 1.0), ("B4", 1.0), ("A4", 1.0), ("B4", 0.5), ("A4", 0.5), ("F4", 2.0)],
            [("E4", 1.0), ("C4", 1.0), ("E4", 1.0), ("F4", 1.0), ("E4", 1.0), ("E4", 0.5), ("C4", 0.5), ("B3", 2.0),
             ("A4", 1.0), ("B4", 1.0), ("C5", 1.0), ("B4", 1.0), ("A4", 1.0), ("F4", 1.0), ("E4", 2.0)],
            [("E2", ["E3", "A3", "B3"]), ("E2", ["E3", "A3", "B3"]),
             ("F2", ["F3", "A3", "C4"]), ("E2", ["E3", "A3", "B3"])],
            [("C2", ["C3", "E3", "A3"]), ("B1", ["B2", "E3", "F3"]),
             ("A2", ["A3", "C4", "E4"]), ("E2", ["E3", "A3", "B3"])],
            4, 4, extra_cfg=(77, "Shakuhachi", 80), style="koto"),

        make_aba_piece(
            out_dir, "japan-gagaku-etenraku.mid",
            "Japanese Heian Gagaku - Etenraku (Imperial Court Music)", cp,
            66.0, (4, 4), (77, "Shakuhachi / Ryuteki", 102), (116, "Taiko Drum", 84),
            [("E5", 2.0), ("F#5", 1.0), ("E5", 1.0), ("B4", 2.0), ("A4", 2.0),
             ("B4", 1.0), ("D5", 1.0), ("E5", 2.0), ("F#5", 1.0), ("E5", 1.0), ("B4", 2.0)],
            [("A5", 2.0), ("F#5", 1.0), ("E5", 1.0), ("D5", 2.0), ("B4", 2.0),
             ("A4", 1.0), ("B4", 1.0), ("D5", 2.0), ("E5", 3.0), ("R", 1.0)],
            [("E2", ["E2", "B2"]), ("B2", ["B2", "E3"]),
             ("E2", ["E2", "B2"]), ("A2", ["A2", "E3"])],
            [("A2", ["A2", "E3"]), ("D2", ["D2", "A2"]),
             ("B2", ["B2", "F#3"]), ("E2", ["E2", "B2"])],
            4, 4, bass_cfg=(107, "Gakuso Koto", 88), extra_cfg=(19, "Sho Drone", 64), style="taiko"),

        make_aba_piece(
            out_dir, "japan-traditional-kuroda-bushi.mid",
            "Japanese Edo Tradition - Kuroda Bushi (Samurai Ballad)", cp,
            84.0, (4, 4), (106, "Shamisen", 104), (116, "Taiko Drum", 80),
            [("E4", 1.0), ("A4", 1.0), ("B4", 1.0), ("C5", 1.0), ("B4", 1.0), ("A4", 1.0), ("E4", 2.0),
             ("A4", 1.0), ("B4", 1.0), ("E5", 1.5), ("D5", 0.5), ("C5", 1.0), ("B4", 1.0), ("A4", 2.0)],
            [("E5", 1.5), ("D5", 0.5), ("C5", 1.0), ("B4", 1.0), ("A4", 1.0), ("C5", 1.0), ("B4", 2.0),
             ("A4", 1.0), ("E4", 1.0), ("B4", 1.0), ("C5", 1.0), ("A4", 3.0), ("R", 1.0)],
            [("A2", ["A2", "E3"]), ("E2", ["E2", "B2"]),
             ("A2", ["A2", "E3"]), ("E2", ["E2", "A2"])],
            [("C2", ["C3", "G3"]), ("E2", ["E2", "B2"]),
             ("A2", ["A2", "E3"]), ("A2", ["A2", "E3"])],
            4, 4, extra_cfg=(77, "Shakuhachi", 84), style="taiko"),

        make_aba_piece(
            out_dir, "japan-traditional-komoriuta.mid",
            "Japanese Edo Tradition - Edo Komoriuta (Lullaby)", cp,
            68.0, (4, 4), (77, "Shakuhachi", 98), (107, "Koto", 84),
            [("E5", 1.0), ("E5", 1.0), ("F5", 1.0), ("E5", 1.0), ("C5", 2.0), ("B4", 2.0),
             ("A4", 1.0), ("B4", 1.0), ("C5", 1.0), ("B4", 1.0), ("A4", 3.0), ("R", 1.0)],
            [("C5", 1.0), ("E5", 1.0), ("F5", 1.0), ("E5", 1.0), ("C5", 1.0), ("B4", 1.0), ("A4", 2.0),
             ("E4", 1.0), ("A4", 1.0), ("B4", 1.0), ("C5", 1.0), ("A4", 3.0), ("R", 1.0)],
            [("A2", ["A3", "E4", "A4"]), ("F2", ["F3", "C4", "E4"]),
             ("E2", ["E3", "B3", "E4"]), ("A2", ["A3", "E4", "A4"])],
            [("F2", ["F3", "C4", "F4"]), ("E2", ["E3", "B3", "E4"]),
             ("A2", ["A3", "E4", "A4"]), ("A2", ["A3", "E4", "A4"])],
            4, 4, style="koto"),
    ]
    write_m3u(os.path.join(out_dir, "japan-classical-tradition.m3u"), entries)
    return entries


# ============================================================================
# CHINA 1: ABING / HUA YANJUN (1893-1950)
# ============================================================================
def build_china_abing(out_dir: str):
    cp = "Public Domain (Abing / Hua Yanjun, 1893-1950 / CC0 MIDI encoding)"
    entries = [
        make_aba_piece(
            out_dir, "china-abing-erquan-yingyue.mid",
            "Abing (Hua Yanjun) - Erquan Yingyue (Moon Reflected on Second Spring)", cp,
            62.0, (4, 4), (110, "Solo Erhu", 106), (107, "Guzheng", 82),
            [("D4", 1.0), ("E4", 0.5), ("G4", 0.5), ("A4", 1.5), ("G4", 0.5), ("E4", 1.0), ("D4", 0.5), ("C4", 0.5), ("D4", 2.0),
             ("A4", 1.0), ("C5", 0.5), ("D5", 0.5), ("E5", 1.5), ("D5", 0.5), ("C5", 1.0), ("A4", 0.5), ("G4", 0.5), ("A4", 2.0)],
            [("E5", 1.0), ("G5", 0.5), ("A5", 0.5), ("G5", 1.0), ("E5", 1.0), ("D5", 1.0), ("C5", 0.5), ("A4", 0.5), ("G4", 2.0),
             ("A4", 1.0), ("G4", 0.5), ("E4", 0.5), ("D4", 1.0), ("C4", 1.0), ("D4", 3.0), ("R", 1.0)],
            [("D2", ["D3", "A3", "D4"]), ("G2", ["G3", "D4", "G4"]),
             ("A2", ["A3", "E4", "A4"]), ("D2", ["D3", "A3", "D4"])],
            [("G2", ["G3", "D4", "G4"]), ("C2", ["C3", "G3", "C4"]),
             ("A2", ["A3", "E4", "A4"]), ("D2", ["D3", "A3", "D4"])],
            4, 4, bass_cfg=(48, "Low Strings", 76), style="koto"),

        make_aba_piece(
            out_dir, "china-abing-ting-song.mid",
            "Abing (Hua Yanjun) - Ting Song (Listening to the Pines)", cp,
            88.0, (4, 4), (110, "Solo Erhu", 106), (107, "Pipa / Guzheng", 86),
            [("G4", 0.5), ("A4", 0.5), ("C5", 1.0), ("D5", 1.0), ("E5", 1.0),
             ("D5", 0.5), ("C5", 0.5), ("A4", 1.0), ("G4", 2.0),
             ("C5", 0.5), ("D5", 0.5), ("E5", 1.0), ("G5", 1.0), ("E5", 1.0),
             ("D5", 0.5), ("C5", 0.5), ("A4", 1.0), ("G4", 2.0)],
            [("G5", 1.0), ("A5", 0.5), ("G5", 0.5), ("E5", 1.0), ("D5", 1.0),
             ("C5", 0.5), ("D5", 0.5), ("E5", 1.0), ("D5", 2.0),
             ("A4", 0.5), ("C5", 0.5), ("D5", 1.0), ("E5", 1.0), ("D5", 1.0),
             ("C5", 2.0), ("G4", 2.0)],
            [("G2", ["G3", "D4", "G4"]), ("C2", ["C3", "G3", "C4"]),
             ("A2", ["A3", "E4", "A4"]), ("G2", ["G3", "D4", "G4"])],
            [("C2", ["C3", "G3", "C4"]), ("D2", ["D3", "A3", "D4"]),
             ("A2", ["A3", "E4", "A4"]), ("G2", ["G3", "D4", "G4"])],
            4, 4, bass_cfg=(48, "Strings", 78), style="arp"),

        make_aba_piece(
            out_dir, "china-abing-han-chun-feng-qu.mid",
            "Abing (Hua Yanjun) - Han Chun Feng Qu (Cold Spring Wind)", cp,
            72.0, (4, 4), (110, "Solo Erhu", 104), (46, "Harp / Yangqin", 80),
            [("A4", 1.0), ("G4", 0.5), ("E4", 0.5), ("D4", 1.5), ("E4", 0.5), ("G4", 2.0), ("A4", 2.0),
             ("C5", 1.0), ("A4", 0.5), ("G4", 0.5), ("E4", 1.0), ("D4", 1.0), ("E4", 3.0), ("R", 1.0)],
            [("D5", 1.0), ("C5", 0.5), ("A4", 0.5), ("G4", 1.0), ("A4", 1.0), ("E4", 2.0), ("G4", 2.0),
             ("A4", 1.0), ("G4", 0.5), ("E4", 0.5), ("D4", 1.0), ("E4", 1.0), ("A4", 3.0), ("R", 1.0)],
            [("A2", ["A3", "E4", "A4"]), ("D2", ["D3", "A3", "D4"]),
             ("C2", ["C3", "G3", "C4"]), ("E2", ["E3", "A3", "B3"])],
            [("D2", ["D3", "A3", "D4"]), ("G2", ["G3", "D4", "G4"]),
             ("E2", ["E3", "B3", "E4"]), ("A2", ["A3", "E4", "A4"])],
            4, 4, style="koto"),

        make_aba_piece(
            out_dir, "china-abing-da-lang-tao-sha.mid",
            "Abing (Hua Yanjun) - Da Lang Tao Sha (Waves Washing the Sand)", cp,
            96.0, (4, 4), (107, "Solo Pipa / Plucked", 106), (46, "Plucked Harmony", 84),
            [("E5", 0.5), ("D5", 0.5), ("C5", 0.5), ("A4", 0.5), ("G4", 1.0), ("A4", 1.0),
             ("C5", 0.5), ("D5", 0.5), ("E5", 1.0), ("G5", 2.0),
             ("A5", 0.5), ("G5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 1.0), ("D5", 1.0),
             ("E5", 2.0), ("A4", 2.0)],
            [("G5", 0.5), ("A5", 0.5), ("C6", 1.0), ("A5", 0.5), ("G5", 0.5), ("E5", 1.0),
             ("D5", 0.5), ("E5", 0.5), ("G5", 1.0), ("E5", 2.0),
             ("C5", 0.5), ("D5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 1.0), ("A4", 1.0),
             ("A4", 3.0), ("R", 1.0)],
            [("A2", ["A3", "E4", "A4"]), ("C2", ["C3", "G3", "C4"]),
             ("G2", ["G3", "D4", "G4"]), ("A2", ["A3", "E4", "A4"])],
            [("C2", ["C3", "G3", "C4"]), ("G2", ["G3", "D4", "G4"]),
             ("E2", ["E3", "A3", "E4"]), ("A2", ["A3", "E4", "A4"])],
            4, 4, style="arp"),
    ]
    write_m3u(os.path.join(out_dir, "china-abing.m3u"), entries)
    return entries


# ============================================================================
# CHINA 2: LIU TIANHUA (1895-1932)
# ============================================================================
def build_china_liu_tianhua(out_dir: str):
    cp = "Public Domain (Liu Tianhua, 1895-1932 / CC0 MIDI encoding)"
    entries = [
        make_aba_piece(
            out_dir, "china-liu-tianhua-liang-xiao.mid",
            "Liu Tianhua - Liang Xiao (A Beautiful Evening, 1928)", cp,
            90.0, (4, 4), (110, "Solo Erhu", 104), (107, "Guzheng", 86),
            [("G4", 0.5), ("A4", 0.5), ("C5", 1.0), ("D5", 0.5), ("E5", 0.5), ("G5", 1.0),
             ("E5", 0.5), ("D5", 0.5), ("C5", 1.0), ("A4", 2.0),
             ("C5", 0.5), ("D5", 0.5), ("E5", 1.0), ("G5", 0.5), ("A5", 0.5), ("G5", 1.0),
             ("E5", 0.5), ("D5", 0.5), ("C5", 1.0), ("G4", 2.0)],
            [("A5", 1.0), ("G5", 0.5), ("E5", 0.5), ("D5", 1.0), ("E5", 1.0),
             ("G5", 0.5), ("E5", 0.5), ("D5", 1.0), ("C5", 2.0),
             ("D5", 0.5), ("E5", 0.5), ("G5", 1.0), ("E5", 0.5), ("D5", 0.5), ("A4", 1.0),
             ("C5", 3.0), ("R", 1.0)],
            [("C2", ["C3", "G3", "C4"]), ("A2", ["A3", "E4", "A4"]),
             ("G2", ["G3", "D4", "G4"]), ("C2", ["C3", "G3", "C4"])],
            [("F2", ["F3", "C4", "A4"]), ("C2", ["C3", "G3", "C4"]),
             ("G2", ["G3", "D4", "G4"]), ("C2", ["C3", "G3", "C4"])],
            4, 4, extra_cfg=(73, "Dizi Flute", 78), style="arp"),

        make_aba_piece(
            out_dir, "china-liu-tianhua-kong-shan-niao-yu.mid",
            "Liu Tianhua - Kong Shan Niao Yu (Birds Singing in Empty Mountain, 1928)", cp,
            108.0, (4, 4), (110, "Solo Erhu", 104), (73, "Dizi Echoes", 84),
            [("D5", 0.5), ("E5", 0.5), ("A5", 1.0), ("G5", 0.5), ("E5", 0.5), ("D5", 1.0),
             ("B4", 0.5), ("D5", 0.5), ("E5", 1.0), ("A4", 2.0),
             ("E5", 0.25), ("G5", 0.25), ("A5", 0.5), ("B5", 0.5), ("A5", 0.5), ("G5", 1.0), ("E5", 1.0),
             ("D5", 2.0), ("A4", 2.0)],
            [("A5", 0.25), ("B5", 0.25), ("D6", 0.5), ("B5", 0.5), ("A5", 0.5), ("G5", 1.0), ("E5", 1.0),
             ("D5", 0.5), ("E5", 0.5), ("G5", 1.0), ("A5", 2.0),
             ("G5", 0.5), ("E5", 0.5), ("D5", 0.5), ("B4", 0.5), ("A4", 1.0), ("D5", 1.0),
             ("D5", 3.0), ("R", 1.0)],
            [("D2", ["D3", "A3", "D4"]), ("A2", ["A3", "E4", "A4"]),
             ("G2", ["G3", "D4", "G4"]), ("D2", ["D3", "A3", "D4"])],
            [("G2", ["G3", "B3", "D4"]), ("D2", ["D3", "A3", "D4"]),
             ("A2", ["A3", "E4", "A4"]), ("D2", ["D3", "A3", "D4"])],
            4, 4, bass_cfg=(107, "Guzheng", 82), style="koto"),

        make_aba_piece(
            out_dir, "china-liu-tianhua-bing-zhong-yin.mid",
            "Liu Tianhua - Bing Zhong Yin (Chant in Sickness, 1918)", cp,
            66.0, (4, 4), (110, "Solo Erhu", 104), (48, "Strings", 78),
            [("E4", 1.5), ("G4", 0.5), ("A4", 1.0), ("G4", 1.0), ("E4", 1.5), ("D4", 0.5), ("C4", 2.0),
             ("D4", 1.0), ("E4", 0.5), ("G4", 0.5), ("A4", 1.0), ("G4", 1.0), ("E4", 3.0), ("R", 1.0)],
            [("A4", 1.5), ("C5", 0.5), ("D5", 1.0), ("C5", 1.0), ("A4", 1.5), ("G4", 0.5), ("E4", 2.0),
             ("G4", 1.0), ("E4", 0.5), ("D4", 0.5), ("C4", 1.0), ("D4", 1.0), ("E4", 3.0), ("R", 1.0)],
            [("E2", ["E3", "A3", "B3"]), ("C2", ["C3", "G3", "C4"]),
             ("D2", ["D3", "A3", "D4"]), ("E2", ["E3", "B3", "E4"])],
            [("A2", ["A3", "C4", "E4"]), ("G2", ["G3", "D4", "G4"]),
             ("C2", ["C3", "G3", "C4"]), ("E2", ["E3", "B3", "E4"])],
            4, 4, style="koto"),

        make_aba_piece(
            out_dir, "china-liu-tianhua-guang-ming-xing.mid",
            "Liu Tianhua - Guang Ming Xing (March Toward Brightness, 1931)", cp,
            116.0, (4, 4), (110, "Erhu Ensemble", 106), (107, "Yangqin / Plucked", 88),
            [("C5", 1.0), ("G4", 0.5), ("C5", 0.5), ("E5", 1.0), ("G5", 1.0),
             ("A5", 0.5), ("G5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 2.0),
             ("D5", 1.0), ("E5", 0.5), ("G5", 0.5), ("A5", 1.0), ("C6", 1.0),
             ("G5", 1.5), ("E5", 0.5), ("C5", 2.0)],
            [("G5", 1.0), ("A5", 1.0), ("C6", 1.0), ("A5", 1.0),
             ("G5", 0.5), ("E5", 0.5), ("D5", 0.5), ("E5", 0.5), ("G5", 2.0),
             ("E5", 1.0), ("D5", 0.5), ("C5", 0.5), ("D5", 1.0), ("E5", 1.0),
             ("C5", 3.0), ("R", 1.0)],
            [("C2", ["C3", "E3", "G3"]), ("A2", ["A3", "C4", "E4"]),
             ("G2", ["G3", "B3", "D4"]), ("C2", ["C3", "E3", "G3"])],
            [("F2", ["F3", "A3", "C4"]), ("G2", ["G3", "B3", "D4"]),
             ("A2", ["A3", "C4", "E4"]), ("C2", ["C3", "E3", "G3"])],
            4, 4, extra_cfg=(73, "Dizi Flute", 84), style="arp"),
    ]
    write_m3u(os.path.join(out_dir, "china-liu-tianhua.m3u"), entries)
    return entries


# ============================================================================
# CHINA 3: TANG / MING / QING CLASSICAL TRADITION
# ============================================================================
def build_china_tradition(out_dir: str):
    cp = "Public Domain (Chinese Classical Tradition / CC0 MIDI encoding)"
    entries = [
        make_aba_piece(
            out_dir, "china-classical-moonlit-river-spring.mid",
            "Chinese Classical - Chun Jiang Hua Yue Ye (Moonlit River in Spring)", cp,
            72.0, (4, 4), (107, "Guzheng / Pipa", 104), (46, "Flowing Harp", 84),
            [("E5", 1.0), ("D5", 0.5), ("C5", 0.5), ("A4", 1.0), ("G4", 1.0),
             ("A4", 0.5), ("C5", 0.5), ("D5", 1.0), ("E5", 2.0),
             ("G5", 1.0), ("E5", 0.5), ("D5", 0.5), ("C5", 1.0), ("D5", 1.0),
             ("E5", 0.5), ("D5", 0.5), ("C5", 1.0), ("A4", 2.0)],
            [("A5", 1.0), ("G5", 0.5), ("E5", 0.5), ("D5", 1.0), ("E5", 1.0),
             ("G5", 0.5), ("A5", 0.5), ("G5", 1.0), ("E5", 2.0),
             ("D5", 1.0), ("C5", 0.5), ("A4", 0.5), ("G4", 1.0), ("A4", 1.0),
             ("A4", 3.0), ("R", 1.0)],
            [("A2", ["A3", "C4", "E4"]), ("C2", ["C3", "E3", "G3"]),
             ("G2", ["G3", "C4", "D4"]), ("A2", ["A3", "C4", "E4"])],
            [("D2", ["D3", "G3", "A3"]), ("C2", ["C3", "E3", "G3"]),
             ("G2", ["G3", "D4", "G4"]), ("A2", ["A3", "C4", "E4"])],
            4, 4, extra_cfg=(73, "Dizi Flute", 82), style="arp"),

        make_aba_piece(
            out_dir, "china-qing-mo-li-hua.mid",
            "Chinese Qing Tradition - Mo Li Hua (Jasmine Flower)", cp,
            86.0, (4, 4), (73, "Dizi Flute", 104), (107, "Guzheng", 88),
            [("E5", 1.0), ("E5", 0.5), ("G5", 0.5), ("A5", 0.5), ("C6", 0.5), ("C6", 0.5), ("A5", 0.5),
             ("G5", 1.0), ("G5", 0.5), ("A5", 0.5), ("G5", 2.0),
             ("E5", 1.0), ("E5", 0.5), ("G5", 0.5), ("A5", 0.5), ("C6", 0.5), ("C6", 0.5), ("A5", 0.5),
             ("G5", 1.0), ("G5", 0.5), ("A5", 0.5), ("G5", 2.0)],
            [("G5", 1.0), ("G5", 1.0), ("G5", 1.0), ("E5", 0.5), ("G5", 0.5),
             ("A5", 1.0), ("A5", 1.0), ("G5", 2.0),
             ("E5", 1.0), ("D5", 0.5), ("E5", 0.5), ("G5", 1.0), ("E5", 0.5), ("D5", 0.5),
             ("C5", 1.0), ("D5", 0.5), ("E5", 0.5), ("C5", 2.0)],
            [("C2", ["C3", "E3", "G3"]), ("G2", ["G3", "C4", "D4"]),
             ("A2", ["A3", "C4", "E4"]), ("G2", ["G3", "C4", "D4"])],
            [("G2", ["G3", "C4", "D4"]), ("A2", ["A3", "C4", "E4"]),
             ("G2", ["G3", "D4", "G4"]), ("C2", ["C3", "E3", "G3"])],
            4, 4, bass_cfg=(46, "Harp", 80), style="arp"),

        make_aba_piece(
            out_dir, "china-ancient-gao-shan-liu-shui.mid",
            "Chinese Ancient Classic - Gao Shan Liu Shui (High Mountains & Flowing Water)", cp,
            80.0, (4, 4), (107, "Solo Guzheng", 106), (46, "Flowing Water Harp", 84),
            [("D5", 1.5), ("E5", 0.5), ("G5", 1.0), ("A5", 1.0),
             ("B5", 0.5), ("A5", 0.5), ("G5", 0.5), ("E5", 0.5), ("D5", 2.0),
             ("G5", 0.5), ("A5", 0.5), ("B5", 0.5), ("D6", 0.5), ("B5", 0.5), ("A5", 0.5), ("G5", 1.0),
             ("E5", 1.0), ("D5", 0.5), ("B4", 0.5), ("D5", 2.0)],
            [("A5", 1.0), ("B5", 0.5), ("D6", 0.5), ("E6", 1.0), ("D6", 1.0),
             ("B5", 0.5), ("A5", 0.5), ("G5", 1.0), ("E5", 2.0),
             ("G5", 0.5), ("A5", 0.5), ("B5", 1.0), ("A5", 0.5), ("G5", 0.5), ("E5", 1.0),
             ("D5", 3.0), ("R", 1.0)],
            [("D2", ["D3", "G3", "A3"]), ("G2", ["G3", "B3", "D4"]),
             ("E2", ["E3", "G3", "B3"]), ("D2", ["D3", "G3", "A3"])],
            [("A2", ["A3", "D4", "E4"]), ("G2", ["G3", "B3", "D4"]),
             ("E2", ["E3", "G3", "B3"]), ("D2", ["D3", "G3", "A3"])],
            4, 4, style="koto"),

        make_aba_piece(
            out_dir, "china-traditional-fishermens-song.mid",
            "Chinese Traditional - Yu Zhou Chang Wan (Fishermen's Song at Dusk)", cp,
            76.0, (4, 4), (107, "Guzheng", 106), (46, "Harp", 82),
            [("A5", 1.0), ("G5", 0.5), ("E5", 0.5), ("D5", 1.0), ("E5", 1.0),
             ("G5", 1.0), ("E5", 0.5), ("D5", 0.5), ("C5", 2.0),
             ("D5", 0.5), ("E5", 0.5), ("G5", 1.0), ("A5", 0.5), ("C6", 0.5), ("A5", 1.0),
             ("G5", 1.0), ("E5", 1.0), ("D5", 2.0)],
            [("C6", 0.5), ("A5", 0.5), ("G5", 0.5), ("E5", 0.5), ("D5", 1.0), ("E5", 1.0),
             ("G5", 0.5), ("A5", 0.5), ("G5", 1.0), ("E5", 2.0),
             ("D5", 0.5), ("E5", 0.5), ("G5", 1.0), ("E5", 0.5), ("D5", 0.5), ("C5", 1.0),
             ("D5", 3.0), ("R", 1.0)],
            [("D2", ["D3", "G3", "A3"]), ("C2", ["C3", "E3", "G3"]),
             ("A2", ["A3", "C4", "E4"]), ("D2", ["D3", "G3", "A3"])],
            [("C2", ["C3", "G3", "C4"]), ("G2", ["G3", "D4", "G4"]),
             ("A2", ["A3", "E4", "A4"]), ("D2", ["D3", "G3", "A3"])],
            4, 4, extra_cfg=(110, "Erhu", 76), style="koto"),
    ]
    write_m3u(os.path.join(out_dir, "china-classical-tradition.m3u"), entries)
    return entries


def main():
    out_dir = os.path.dirname(os.path.abspath(__file__))
    j1 = build_japan_kengyo(out_dir)
    j2 = build_japan_taki(out_dir)
    j3 = build_japan_tradition(out_dir)
    c1 = build_china_abing(out_dir)
    c2 = build_china_liu_tianhua(out_dir)
    c3 = build_china_tradition(out_dir)
    print(f"Generated 6 East Asian playlists: Kengyo({len(j1)}), Taki({len(j2)}), JP-Trad({len(j3)}), Abing({len(c1)}), LiuTianhua({len(c2)}), CN-Trad({len(c3)})")


if __name__ == "__main__":
    main()
