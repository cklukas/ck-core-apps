#!/usr/bin/env python3
"""
generate_bach_playlist.py — Generate Public-Domain J.S. Bach Masterworks
Standard MIDI Files (SMF Format 1) and bach-masterworks.m3u for CK Core Apps.

All compositions are public-domain works of Johann Sebastian Bach (1685-1750)
(plus Christian Petzold's Minuets in G Major / G Minor from the 1725 Notebook
for Anna Magdalena Bach, BWV Anh. 114-115). These clean-room MIDI encodings
are dedicated to the public domain (CC0 1.0).
"""

import os
import struct
import sys

PPQ = 480  # Ticks per quarter note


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


def text_event(meta_type: int, text: str) -> bytes:
    return meta_event(meta_type, text.encode("ascii", errors="replace"))


def build_track(events):
    """events: list of (tick, order_priority, raw_bytes)."""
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


def write_smf(path: str, title: str, bpm: float, tracks_events, time_sig=(4, 4)):
    """Write SMF Format 1 file with conductor track 0 + musical tracks."""
    num, den = time_sig
    den_pow = {1: 0, 2: 1, 4: 2, 8: 3, 16: 4}[den]
    conductor = [
        (0, 0, text_event(0x03, title)),
        (0, 1, text_event(0x02, "Public Domain (J.S. Bach / CC0 MIDI encoding)")),
        (0, 2, meta_event(0x58, bytes([num, den_pow, 24, 8]))),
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


# Note name -> MIDI pitch helper (e.g. "C4" -> 60, "F#5" -> 78, "Bb3" -> 58)
NOTE_MAP = {"C": 0, "D": 2, "E": 4, "F": 5, "G": 7, "A": 9, "B": 11}


def n(name: str) -> int:
    if name in ("R", "-", None):
        return -1
    base = NOTE_MAP[name[0].upper()]
    idx = 1
    if len(name) > 1 and name[1] in ("#", "b"):
        base += 1 if name[1] == "#" else -1
        idx = 2
    octave = int(name[idx:])
    return (octave + 1) * 12 + base


def init_voice(ch: int, program: int, track_name: str, volume: int = 100, pan: int = 64):
    return [
        (0, 0, text_event(0x03, track_name)),
        (0, 1, bytes([0xC0 | ch, program & 0x7F])),
        (0, 2, bytes([0xB0 | ch, 7, volume & 0x7F])),
        (0, 3, bytes([0xB0 | ch, 10, pan & 0x7F])),
        (0, 4, bytes([0xB0 | ch, 91, 40])),  # gentle hall reverb
    ]


def add_note(ev, ch: int, start_ticks: int, dur_ticks: int, pitch: int, vel: int = 84, gate: float = 0.92):
    if pitch < 0:
        return
    play_dur = max(20, int(dur_ticks * gate))
    ev.append((start_ticks, 10, bytes([0x90 | ch, pitch & 0x7F, max(1, min(127, vel))])))
    ev.append((start_ticks + play_dur, 5, bytes([0x80 | ch, pitch & 0x7F, 0])))


def add_seq(ev, ch: int, start_tick: int, items, vel: int = 84, gate: float = 0.90):
    """items: list of (pitch_or_name_or_tuple, beats)."""
    t = start_tick
    for item, beats in items:
        dur = int(round(beats * PPQ))
        if isinstance(item, (list, tuple)):
            for p in item:
                pitch = n(p) if isinstance(p, str) else p
                add_note(ev, ch, t, dur, pitch, vel, gate)
        elif item is not None:
            pitch = n(item) if isinstance(item, str) else item
            add_note(ev, ch, t, dur, pitch, vel, gate)
        t += dur
    return t


# ---------------------------------------------------------------------------
# 1. Minuet in G Major, BWV Anh. 114 (Complete A-A-B-B binary form)
# ---------------------------------------------------------------------------
def gen_minuet_g(path: str):
    rh = init_voice(0, 6, "Harpsichord RH", volume=104, pan=56)
    lh = init_voice(1, 6, "Harpsichord LH", volume=92, pan=72)

    a_rh = [
        ("D5", 1), ("G4", 0.5), ("A4", 0.5), ("B4", 0.5), ("C5", 0.5),
        ("D5", 1), ("G4", 1), ("G4", 1),
        ("E5", 1), ("C5", 0.5), ("D5", 0.5), ("E5", 0.5), ("F#5", 0.5),
        ("G5", 1), ("G4", 1), ("G4", 1),
        ("C5", 1), ("D5", 0.5), ("C5", 0.5), ("B4", 0.5), ("A4", 0.5),
        ("B4", 1), ("C5", 0.5), ("B4", 0.5), ("A4", 0.5), ("G4", 0.5),
        ("F#4", 1), ("G4", 0.5), ("A4", 0.5), ("B4", 0.5), ("G4", 0.5),
        ("A4", 3),
        ("D5", 1), ("G4", 0.5), ("A4", 0.5), ("B4", 0.5), ("C5", 0.5),
        ("D5", 1), ("G4", 1), ("G4", 1),
        ("E5", 1), ("C5", 0.5), ("D5", 0.5), ("E5", 0.5), ("F#5", 0.5),
        ("G5", 1), ("G4", 1), ("G4", 1),
        ("C5", 1), ("D5", 0.5), ("C5", 0.5), ("B4", 0.5), ("A4", 0.5),
        ("B4", 1), ("C5", 0.5), ("B4", 0.5), ("A4", 0.5), ("G4", 0.5),
        ("A4", 1), ("B4", 0.5), ("A4", 0.5), ("G4", 0.5), ("F#4", 0.5),
        ("G4", 3),
    ]
    a_lh = [
        (("G3", "B3"), 2), ("A3", 1),
        ("B3", 3),
        ("C4", 3),
        ("B3", 3),
        ("A3", 3),
        ("G3", 3),
        ("D3", 1), ("B3", 1), ("G3", 1),
        ("D3", 1), ("D4", 0.5), ("C4", 0.5), ("B3", 0.5), ("A3", 0.5),
        ("B3", 2), ("A3", 1),
        ("G3", 1), ("B3", 1), ("G3", 1),
        ("C4", 3),
        ("B3", 1), ("C4", 0.5), ("B3", 0.5), ("A3", 0.5), ("G3", 0.5),
        ("A3", 2), ("F#3", 1),
        ("G3", 2), ("B3", 1),
        ("C4", 1), ("D4", 1), ("D3", 1),
        ("G3", 2), ("G2", 1),
    ]
    b_rh = [
        ("B5", 1), ("G5", 0.5), ("A5", 0.5), ("B5", 0.5), ("G5", 0.5),
        ("A5", 1), ("D5", 0.5), ("E5", 0.5), ("F#5", 0.5), ("D5", 0.5),
        ("G5", 1), ("E5", 0.5), ("F#5", 0.5), ("G5", 0.5), ("D5", 0.5),
        ("C#5", 1), ("B4", 0.5), ("C#5", 0.5), ("A4", 1),
        ("A4", 0.5), ("B4", 0.5), ("C#5", 0.5), ("D5", 0.5), ("E5", 0.5), ("F#5", 0.5),
        ("G5", 1), ("F#5", 1), ("E5", 1),
        ("F#5", 1), ("A4", 1), ("C#5", 1),
        ("D5", 3),
        ("D5", 1), ("G4", 0.5), ("F#4", 0.5), ("G4", 1),
        ("E5", 1), ("G4", 0.5), ("F#4", 0.5), ("G4", 1),
        ("D5", 1), ("C5", 1), ("B4", 1),
        ("A4", 0.5), ("G4", 0.5), ("F#4", 0.5), ("G4", 0.5), ("A4", 1),
        ("D4", 0.5), ("E4", 0.5), ("F#4", 0.5), ("G4", 0.5), ("A4", 0.5), ("B4", 0.5),
        ("C5", 1), ("B4", 1), ("A4", 1),
        ("B4", 0.5), ("D5", 0.5), ("G4", 1), ("F#4", 1),
        ("G4", 3),
    ]
    b_lh = [
        ("G3", 3),
        ("F#3", 3),
        ("E3", 1), ("G3", 1), ("E3", 1),
        ("A3", 2), ("A2", 1),
        ("A3", 3),
        ("B3", 1), ("D4", 1), ("C#4", 1),
        ("D4", 1), ("F#3", 1), ("A3", 1),
        ("D4", 1), ("D3", 1), ("C3", 1),
        ("B2", 2), ("B3", 1),
        ("C4", 2), ("C3", 1),
        ("B2", 1), ("A2", 1), ("G2", 1),
        ("D3", 2), ("R", 1),
        ("D3", 2), ("F#3", 1),
        ("E3", 1), ("G3", 1), ("F#3", 1),
        ("G3", 1), ("B2", 1), ("D3", 1),
        ("G3", 2), ("G2", 1),
    ]

    t = 0
    for sec_rh, sec_lh in [(a_rh, a_lh), (a_rh, a_lh), (b_rh, b_lh), (b_rh, b_lh)]:
        t1 = add_seq(rh, 0, t, sec_rh, vel=86, gate=0.88)
        t2 = add_seq(lh, 1, t, sec_lh, vel=74, gate=0.90)
        t = max(t1, t2)

    write_smf(path, "J.S. Bach - Minuet in G Major, BWV Anh. 114", 118.0, [rh, lh], (3, 4))


# ---------------------------------------------------------------------------
# 2. Minuet in G Minor, BWV Anh. 115 (Complete A-A-B-B binary form)
# ---------------------------------------------------------------------------
def gen_minuet_gm(path: str):
    rh = init_voice(0, 6, "Harpsichord RH", volume=102, pan=56)
    lh = init_voice(1, 6, "Harpsichord LH", volume=90, pan=72)

    a_rh = [
        ("B4", 0.5), ("A4", 0.5), ("Bb4", 1), ("G4", 1),
        ("A4", 1), ("D4", 1), ("F#4", 1),
        ("G4", 1), ("A4", 0.5), ("Bb4", 0.5), ("C5", 0.5), ("A4", 0.5),
        ("Bb4", 2), ("A4", 1),
        ("D5", 1), ("C5", 0.5), ("Bb4", 0.5), ("A4", 0.5), ("G4", 0.5),
        ("F#4", 1), ("G4", 0.5), ("A4", 0.5), ("D4", 1),
        ("G4", 0.5), ("A4", 0.5), ("Bb4", 0.5), ("G4", 0.5), ("A4", 0.5), ("F#4", 0.5),
        ("G4", 3),
        ("Bb4", 1), ("C5", 0.5), ("D5", 0.5), ("Eb5", 0.5), ("C5", 0.5),
        ("D5", 1), ("F5", 1), ("Bb4", 1),
        ("A4", 1), ("Bb4", 0.5), ("C5", 0.5), ("D5", 0.5), ("Bb4", 0.5),
        ("C5", 2), ("F4", 1),
        ("D5", 0.5), ("C5", 0.5), ("Bb4", 0.5), ("A4", 0.5), ("G4", 0.5), ("F4", 0.5),
        ("Eb5", 1), ("D5", 1), ("C5", 1),
        ("D5", 1), ("C5", 1), ("A4", 1),
        ("Bb4", 3),
    ]
    a_lh = [
        ("G3", 2), ("G3", 1),
        ("F#3", 2), ("D3", 1),
        ("Eb3", 2), ("C3", 1),
        ("D3", 2), ("D2", 1),
        ("Bb2", 2), ("C3", 1),
        ("D3", 2), ("F#3", 1),
        ("G3", 1), ("C3", 1), ("D3", 1),
        ("G2", 2), ("G3", 1),
        ("G3", 2), ("F3", 1),
        ("Bb2", 2), ("D3", 1),
        ("C3", 2), ("Bb2", 1),
        ("F3", 2), ("A3", 1),
        ("Bb3", 2), ("D3", 1),
        ("C3", 1), ("D3", 1), ("Eb3", 1),
        ("F3", 2), ("F2", 1),
        ("Bb2", 3),
    ]
    b_rh = [
        ("F5", 1), ("D5", 0.5), ("Eb5", 0.5), ("F5", 0.5), ("D5", 0.5),
        ("Eb5", 1), ("C5", 0.5), ("D5", 0.5), ("Eb5", 0.5), ("C5", 0.5),
        ("D5", 1), ("Bb4", 0.5), ("C5", 0.5), ("D5", 0.5), ("Bb4", 0.5),
        ("C5", 2), ("A4", 1),
        ("Bb4", 1), ("A4", 0.5), ("G4", 0.5), ("F#4", 0.5), ("G4", 0.5),
        ("A4", 1), ("D4", 1), ("F#4", 1),
        ("G4", 1), ("A4", 0.5), ("Bb4", 0.5), ("C5", 0.5), ("A4", 0.5),
        ("D5", 3),
        ("D5", 1), ("C5", 0.5), ("Bb4", 0.5), ("A4", 0.5), ("G4", 0.5),
        ("C5", 1), ("Bb4", 0.5), ("A4", 0.5), ("G4", 0.5), ("F#4", 0.5),
        ("Bb4", 1), ("A4", 0.5), ("G4", 0.5), ("F#4", 0.5), ("G4", 0.5),
        ("A4", 2), ("D4", 1),
        ("G4", 0.5), ("A4", 0.5), ("Bb4", 0.5), ("C5", 0.5), ("D5", 0.5), ("Bb4", 0.5),
        ("Eb5", 1), ("C5", 1), ("A4", 1),
        ("Bb4", 1), ("A4", 1), ("F#4", 1),
        ("G4", 3),
    ]
    b_lh = [
        ("Bb3", 3),
        ("A3", 3),
        ("G3", 3),
        ("F3", 2), ("F#3", 1),
        ("G3", 2), ("Eb3", 1),
        ("D3", 2), ("C3", 1),
        ("Bb2", 2), ("A2", 1),
        ("D3", 2), ("F#3", 1),
        ("G3", 2), ("B2", 1),
        ("C3", 2), ("A2", 1),
        ("G2", 2), ("Bb2", 1),
        ("D3", 2), ("C3", 1),
        ("Bb2", 2), ("G2", 1),
        ("C3", 1), ("Eb3", 1), ("C3", 1),
        ("D3", 2), ("D2", 1),
        ("G2", 3),
    ]

    t = 0
    for sec_rh, sec_lh in [(a_rh, a_lh), (a_rh, a_lh), (b_rh, b_lh), (b_rh, b_lh)]:
        t1 = add_seq(rh, 0, t, sec_rh, vel=84, gate=0.88)
        t2 = add_seq(lh, 1, t, sec_lh, vel=72, gate=0.90)
        t = max(t1, t2)

    write_smf(path, "J.S. Bach - Minuet in G Minor, BWV Anh. 115", 112.0, [rh, lh], (3, 4))


# ---------------------------------------------------------------------------
# 3. Two-Part Invention No. 1 in C Major, BWV 772
# ---------------------------------------------------------------------------
def gen_invention_1(path: str):
    rh = init_voice(0, 0, "Keyboard RH", volume=102, pan=54)
    lh = init_voice(1, 0, "Keyboard LH", volume=92, pan=74)

    # Opening subject & imitative sequences across C -> G -> Dm -> Am -> F -> C
    def motif_up(root_midi):
        # 16th-note subject: R, 0, +2, +4, +5, +2, +4, 0, +7(8th), +12(8th), +11(8th), +12(8th)
        scale_c = [0, 2, 4, 5, 7, 9, 11, 12, 14, 16]
        return [
            (None, 0.25),
            (root_midi + scale_c[0], 0.25), (root_midi + scale_c[1], 0.25),
            (root_midi + scale_c[2], 0.25), (root_midi + scale_c[3], 0.25),
            (root_midi + scale_c[1], 0.25), (root_midi + scale_c[2], 0.25),
            (root_midi + scale_c[0], 0.25),
            (root_midi + scale_c[4], 0.5), (root_midi + scale_c[7], 0.5),
            (root_midi + scale_c[6], 0.5), (root_midi + scale_c[7], 0.5),
        ]

    def motif_inv(top_midi):
        return [
            (None, 0.25),
            (top_midi, 0.25), (top_midi - 2, 0.25), (top_midi - 4, 0.25),
            (top_midi - 5, 0.25), (top_midi - 2, 0.25), (top_midi - 4, 0.25),
            (top_midi, 0.25),
            (top_midi - 7, 0.5), (top_midi - 12, 0.5),
            (top_midi - 10, 0.5), (top_midi - 12, 0.5),
        ]

    # Build a rich 22-bar contrapuntal realization of BWV 772
    rh_seq = []
    lh_seq = []

    # Bars 1-2: Exposition in C and G
    rh_seq += motif_up(n("C4")) + motif_up(n("G4"))
    lh_seq += [(None, 2.0)] + motif_up(n("C3")) + [("G3", 0.5), ("B3", 0.5), ("A3", 0.5), ("G3", 0.5)]

    # Bars 3-6: Sequential modulation to G major
    rh_seq += [
        ("D5", 0.25), ("C5", 0.25), ("B4", 0.25), ("A4", 0.25),
        ("G4", 0.25), ("A4", 0.25), ("B4", 0.25), ("G4", 0.25),
        ("C5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 0.5),
        ("B4", 0.25), ("A4", 0.25), ("G4", 0.25), ("F#4", 0.25),
        ("E4", 0.25), ("F#4", 0.25), ("G4", 0.25), ("E4", 0.25),
        ("A4", 0.5), ("C5", 0.5), ("B4", 0.5), ("A4", 0.5),
        ("G4", 0.5), ("B4", 0.5), ("D5", 0.5), ("G5", 0.5),
        ("F#5", 0.5), ("A5", 0.5), ("D5", 0.5), ("C5", 0.5),
        ("B4", 0.5), ("D5", 0.5), ("G4", 1.0),
        ("A4", 0.5), ("F#4", 0.5), ("G4", 1.0),
    ]
    lh_seq += [
        ("F#3", 0.5), ("A3", 0.5), ("D3", 0.5), ("F#3", 0.5),
        ("E3", 0.5), ("G3", 0.5), ("C3", 0.5), ("E3", 0.5),
        ("D3", 0.5), ("F#3", 0.5), ("B2", 0.5), ("D3", 0.5),
        ("C3", 0.5), ("E3", 0.5), ("A2", 0.5), ("C3", 0.5),
        ("B2", 0.25), ("C3", 0.25), ("D3", 0.25), ("E3", 0.25),
        ("D3", 0.25), ("E3", 0.25), ("F#3", 0.25), ("D3", 0.25),
        ("G3", 0.5), ("B3", 0.5), ("D4", 0.5), ("C4", 0.5),
        ("B3", 0.5), ("G3", 0.5), ("D3", 1.0),
        ("G2", 2.0),
    ]

    # Bars 7-14: Inverted subject development in G, Dm, Am
    for top_note, bass_note in [("G5", "G3"), ("D5", "D3"), ("A5", "A3"), ("E5", "E3")]:
        rh_seq += motif_inv(n(top_note))
        lh_seq += [(None, 0.5), (bass_note, 0.5), (n(bass_note) + 7, 0.5), (n(bass_note) + 4, 0.5),
                   (n(bass_note) + 5, 0.5), (n(bass_note) + 2, 0.5), (n(bass_note), 1.0)]

    # Bars 15-22: Return to F -> C major & final cadence
    rh_seq += motif_up(n("F4")) + motif_up(n("C5"))
    lh_seq += motif_up(n("F3")) + motif_up(n("C3"))

    rh_seq += [
        ("D5", 0.25), ("C5", 0.25), ("B4", 0.25), ("A4", 0.25),
        ("G4", 0.25), ("F4", 0.25), ("E4", 0.25), ("D4", 0.25),
        ("E4", 0.5), ("G4", 0.5), ("C5", 0.5), ("B4", 0.5),
        ("A4", 0.5), ("F4", 0.5), ("D4", 0.5), ("G4", 0.5),
        ("E4", 0.5), ("C4", 0.5), ("F4", 0.5), ("D4", 0.5),
        ("B4", 0.5), ("D5", 0.5), ("G4", 0.5), ("B4", 0.5),
        (("C5", "E5", "G5"), 4.0),
    ]
    lh_seq += [
        ("B2", 0.5), ("D3", 0.5), ("G3", 0.5), ("F3", 0.5),
        ("E3", 0.5), ("C3", 0.5), ("A2", 0.5), ("C3", 0.5),
        ("F3", 0.5), ("D3", 0.5), ("B2", 0.5), ("G2", 0.5),
        ("C3", 0.5), ("A2", 0.5), ("F2", 0.5), ("G2", 0.5),
        ("G3", 0.5), ("F3", 0.5), ("E3", 0.5), ("D3", 0.5),
        (("C2", "C3"), 4.0),
    ]

    # Play twice through with expressive phrasing (~1:25)
    t = 0
    for vel_shift in (0, -4):
        t1 = add_seq(rh, 0, t, rh_seq, vel=86 + vel_shift, gate=0.86)
        t2 = add_seq(lh, 1, t, lh_seq, vel=76 + vel_shift, gate=0.88)
        t = max(t1, t2)

    write_smf(path, "J.S. Bach - Invention No. 1 in C Major, BWV 772", 96.0, [rh, lh], (4, 4))


# ---------------------------------------------------------------------------
# 4. Two-Part Invention No. 8 in F Major, BWV 779
# ---------------------------------------------------------------------------
def gen_invention_8(path: str):
    rh = init_voice(0, 6, "Harpsichord RH", volume=102, pan=54)
    lh = init_voice(1, 6, "Harpsichord LH", volume=92, pan=74)

    def f_arpeg(root):
        return [
            (None, 0.5), (root, 0.5), (root + 4, 0.5), (root, 0.5), (root + 7, 0.5), (root, 0.5),
            (root + 12, 0.25), (root + 11, 0.25), (root + 12, 0.25), (root + 11, 0.25),
            (root + 12, 0.25), (root + 9, 0.25), (root + 10, 0.25), (root + 7, 0.25),
            (root + 9, 0.25), (root + 5, 0.25), (root + 7, 0.25), (root + 4, 0.25),
        ]

    rh_seq = []
    lh_seq = [(None, 3.0)]  # 1-bar canon delay in 3/4

    roots_rh = [n("F4"), n("C5"), n("G4"), n("D5"), n("Bb4"), n("F4"), n("C5"), n("F4")]
    roots_lh = [n("F3"), n("C4"), n("G3"), n("D4"), n("Bb3"), n("F3"), n("C4")]

    for r in roots_rh:
        rh_seq += f_arpeg(r)
    for r in roots_lh:
        lh_seq += f_arpeg(r)

    # Closing cadence in F major
    rh_seq += [
        ("A5", 0.5), ("G5", 0.5), ("F5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 0.5),
        ("Bb4", 0.5), ("A4", 0.5), ("G4", 0.5), ("F4", 0.5), ("E4", 0.5), ("G4", 0.5),
        (("F4", "A4", "C5", "F5"), 3.0),
    ]
    lh_seq += [
        ("F3", 0.5), ("A3", 0.5), ("C4", 0.5), ("Bb3", 0.5), ("A3", 0.5), ("G3", 0.5),
        ("G3", 0.5), ("F3", 0.5), ("E3", 0.5), ("D3", 0.5), ("C3", 1.0),
        ("C3", 1.5), ("C2", 1.5),
        (("F2", "F3"), 3.0),
    ]

    t = 0
    for _ in range(2):
        t1 = add_seq(rh, 0, t, rh_seq, vel=86, gate=0.84)
        t2 = add_seq(lh, 1, t, lh_seq, vel=76, gate=0.86)
        t = max(t1, t2)

    write_smf(path, "J.S. Bach - Invention No. 8 in F Major, BWV 779", 126.0, [rh, lh], (3, 4))


# ---------------------------------------------------------------------------
# 5. Two-Part Invention No. 13 in A Minor, BWV 784
# ---------------------------------------------------------------------------
def gen_invention_13(path: str):
    rh = init_voice(0, 6, "Harpsichord RH", volume=100, pan=54)
    lh = init_voice(1, 6, "Harpsichord LH", volume=92, pan=74)

    def broken_triad(p1, p2, p3, top):
        return [
            (None, 0.25), (p1, 0.25), (p2, 0.25), (p3, 0.25),
            (top, 0.25), (p3, 0.25), (p2, 0.25), (p3, 0.25),
            (p1 + 12, 0.25), (p3, 0.25), (p2, 0.25), (p1, 0.25),
            (p2, 0.25), (p3, 0.25), (top, 0.25), (p3, 0.25),
        ]

    chords = [
        ("A4", "C5", "E5", "A5", "A2", "A3"),
        ("G#4", "B4", "E5", "G#5", "E2", "E3"),
        ("A4", "C5", "E5", "A5", "A2", "C3"),
        ("D4", "F4", "A4", "D5", "D3", "F3"),
        ("G4", "B4", "D5", "G5", "G2", "B2"),
        ("C4", "E4", "G4", "C5", "C3", "E3"),
        ("F4", "A4", "C5", "F5", "F2", "A2"),
        ("B4", "D5", "F5", "B5", "B2", "D3"),
        ("E4", "G#4", "B4", "E5", "E2", "G#2"),
        ("A4", "C5", "E5", "A5", "A2", "E3"),
        ("D4", "F4", "A4", "D5", "D2", "A2"),
        ("E4", "G#4", "B4", "E5", "E2", "E3"),
    ]

    rh_seq = []
    lh_seq = []
    for p1, p2, p3, top, b1, b2 in chords:
        rh_seq += broken_triad(n(p1), n(p2), n(p3), n(top))
        lh_seq += [
            (b1, 0.5), (b2, 0.5), (n(b1) + 7, 0.5), (b2, 0.5),
            (n(b1) + 12, 0.5), (n(b1) + 7, 0.5), (b2, 0.5), (b1, 0.5),
        ]

    rh_seq += [
        ("A5", 0.5), ("E5", 0.5), ("C5", 0.5), ("A4", 0.5),
        ("F4", 0.5), ("D4", 0.5), ("E4", 0.5), ("G#4", 0.5),
        (("A4", "C5", "E5", "A5"), 4.0),
    ]
    lh_seq += [
        ("C3", 0.5), ("A2", 0.5), ("E3", 0.5), ("C3", 0.5),
        ("D3", 0.5), ("F3", 0.5), ("E3", 0.5), ("E2", 0.5),
        (("A2", "A3"), 4.0),
    ]

    t = 0
    for _ in range(2):
        t1 = add_seq(rh, 0, t, rh_seq, vel=84, gate=0.85)
        t2 = add_seq(lh, 1, t, lh_seq, vel=76, gate=0.88)
        t = max(t1, t2)

    write_smf(path, "J.S. Bach - Invention No. 13 in A Minor, BWV 784", 98.0, [rh, lh], (4, 4))


# ---------------------------------------------------------------------------
# 6. Bourree in E Minor, BWV 996 (Lute Suite in E Minor — Complete A-A-B-B)
# ---------------------------------------------------------------------------
def gen_bourree_em(path: str):
    gtr_hi = init_voice(0, 24, "Lute Treble", volume=104, pan=56)
    gtr_lo = init_voice(1, 24, "Lute Bass", volume=96, pan=72)

    a_hi = [
        ("E4", 0.5), ("F#4", 0.5),
        ("G4", 1), ("F#4", 0.5), ("E4", 0.5), ("D#4", 1), ("E4", 0.5), ("F#4", 0.5),
        ("B3", 1), ("C#4", 0.5), ("D#4", 0.5), ("E4", 1), ("D4", 0.5), ("C4", 0.5),
        ("B3", 1), ("A3", 0.5), ("G3", 0.5), ("F#3", 1), ("G3", 0.5), ("A3", 0.5),
        ("B3", 1), ("A3", 0.5), ("G3", 0.5), ("F#3", 1), ("B4", 0.5), ("C5", 0.5),
        ("D5", 1), ("C5", 0.5), ("B4", 0.5), ("A4", 1), ("B4", 0.5), ("C5", 0.5),
        ("B4", 1), ("A4", 0.5), ("G4", 0.5), ("F#4", 1), ("G4", 0.5), ("A4", 0.5),
        ("G4", 1), ("F#4", 0.5), ("E4", 0.5), ("D4", 1), ("F#4", 1),
        ("G4", 3),
    ]
    a_lo = [
        (None, 1.0),
        ("E3", 1), ("D#3", 1), ("B2", 1), ("A2", 1),
        ("G2", 1), ("F#2", 1), ("E2", 1), ("F#2", 1),
        ("G2", 1), ("A2", 1), ("B2", 1), ("C3", 1),
        ("D3", 1), ("C3", 1), ("B2", 1), ("G3", 1),
        ("F#3", 1), ("E3", 1), ("D3", 1), ("C3", 1),
        ("B2", 1), ("C3", 1), ("D3", 1), ("D2", 1),
        ("G2", 1), ("A2", 1), ("B2", 1), ("D3", 1),
        ("G2", 3),
    ]
    b_hi = [
        ("B4", 0.5), ("A4", 0.5),
        ("G4", 1), ("F#4", 0.5), ("E4", 0.5), ("D4", 1), ("E4", 0.5), ("F#4", 0.5),
        ("G4", 1), ("A4", 0.5), ("B4", 0.5), ("C5", 1), ("B4", 0.5), ("A4", 0.5),
        ("G4", 1), ("F#4", 0.5), ("E4", 0.5), ("D#4", 1), ("E4", 0.5), ("F#4", 0.5),
        ("B3", 2), ("R", 1), ("E4", 0.5), ("F#4", 0.5),
        ("G4", 1), ("A4", 0.5), ("B4", 0.5), ("C5", 1), ("A4", 0.5), ("F#4", 0.5),
        ("B4", 1), ("G4", 0.5), ("E4", 0.5), ("A4", 1), ("F#4", 0.5), ("D#4", 0.5),
        ("G4", 1), ("E4", 0.5), ("C4", 0.5), ("F#4", 1), ("D#4", 1),
        ("E4", 3),
    ]
    b_lo = [
        (None, 1.0),
        ("E3", 1), ("D3", 1), ("C3", 1), ("B2", 1),
        ("A2", 1), ("G2", 1), ("F#2", 1), ("E2", 1),
        ("B2", 1), ("C3", 1), ("B2", 1), ("A2", 1),
        ("G2", 1), ("F#2", 1), ("E2", 1), ("E3", 1),
        ("E3", 1), ("D3", 1), ("C3", 1), ("A2", 1),
        ("G2", 1), ("E2", 1), ("F#2", 1), ("B2", 1),
        ("C3", 1), ("A2", 1), ("B2", 1), ("B1", 1),
        ("E2", 3),
    ]

    t = 0
    for s_hi, s_lo in [(a_hi, a_lo), (a_hi, a_lo), (b_hi, b_lo), (b_hi, b_lo)]:
        t1 = add_seq(gtr_hi, 0, t, s_hi, vel=88, gate=0.88)
        t2 = add_seq(gtr_lo, 1, t, s_lo, vel=78, gate=0.92)
        t = max(t1, t2)

    write_smf(path, "J.S. Bach - Bourree in E Minor, BWV 996", 132.0, [gtr_hi, gtr_lo], (4, 4))


# ---------------------------------------------------------------------------
# 7. Air on the G String (Orchestral Suite No. 3 in D Major, BWV 1068)
# ---------------------------------------------------------------------------
def gen_air_bwv1068(path: str):
    v1 = init_voice(0, 48, "Violins I", volume=104, pan=44)
    v2 = init_voice(1, 48, "Violins II & Viola", volume=84, pan=68)
    bass = init_voice(2, 43, "Continuo Bass", volume=90, pan=84)

    a_v1 = [
        ("F#5", 4.0),
        ("F#5", 1.0), ("G5", 0.5), ("F#5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C#5", 0.5), ("B4", 0.5),
        ("B4", 1.5), ("A4", 0.5), ("G4", 1.0), ("F#4", 1.0),
        ("E4", 1.0), ("A4", 1.0), ("C#5", 1.0), ("E5", 1.0),
        ("G5", 2.0), ("F#5", 1.0), ("E5", 1.0),
        ("D5", 1.5), ("E5", 0.5), ("C#5", 1.0), ("B4", 1.0),
        ("A4", 4.0),
    ]
    a_v2 = [
        ("D4", 2.0), ("D4", 2.0),
        ("C#4", 2.0), ("D4", 2.0),
        ("G4", 2.0), ("F#4", 2.0),
        ("E4", 2.0), ("G4", 2.0),
        ("B4", 2.0), ("A4", 2.0),
        ("A4", 2.0), ("G#4", 2.0),
        ("A4", 4.0),
    ]
    a_bass = [
        ("D3", 1), ("D2", 1), ("C#3", 1), ("C#2", 1),
        ("B2", 1), ("B1", 1), ("A2", 1), ("A1", 1),
        ("G2", 1), ("G1", 1), ("F#2", 1), ("F#1", 1),
        ("E2", 1), ("E1", 1), ("A2", 1), ("G2", 1),
        ("F#2", 1), ("G2", 1), ("A2", 1), ("B2", 1),
        ("C#3", 1), ("D3", 1), ("E3", 1), ("E2", 1),
        ("A2", 2), ("A1", 2),
    ]

    b_v1 = [
        ("A5", 2.0), ("G5", 1.0), ("F#5", 1.0),
        ("E5", 1.5), ("F#5", 0.5), ("G5", 1.0), ("E5", 1.0),
        ("F#5", 2.0), ("D5", 1.0), ("B4", 1.0),
        ("C#5", 1.5), ("D5", 0.5), ("E5", 1.0), ("A4", 1.0),
        ("D5", 2.0), ("E5", 1.0), ("F#5", 1.0),
        ("G5", 1.5), ("F#5", 0.5), ("E5", 1.0), ("D5", 1.0),
        ("E5", 1.5), ("F#5", 0.5), ("E5", 1.0), ("C#5", 1.0),
        ("D5", 4.0),
    ]
    b_v2 = [
        ("E4", 2.0), ("A4", 2.0),
        ("A4", 2.0), ("G4", 2.0),
        ("A4", 2.0), ("F#4", 2.0),
        ("E4", 2.0), ("G4", 2.0),
        ("F#4", 2.0), ("A4", 2.0),
        ("B4", 2.0), ("G4", 2.0),
        ("A4", 2.0), ("G4", 2.0),
        ("F#4", 4.0),
    ]
    b_bass = [
        ("A2", 1), ("A1", 1), ("G2", 1), ("F#2", 1),
        ("E2", 1), ("D2", 1), ("C#2", 1), ("A1", 1),
        ("D2", 1), ("D3", 1), ("C#3", 1), ("B2", 1),
        ("A2", 1), ("G2", 1), ("F#2", 1), ("E2", 1),
        ("D2", 1), ("E2", 1), ("F#2", 1), ("D2", 1),
        ("G2", 1), ("A2", 1), ("B2", 1), ("G2", 1),
        ("A2", 1), ("B2", 1), ("A2", 1), ("A1", 1),
        ("D2", 4),
    ]

    t = 0
    for sv1, sv2, sb in [(a_v1, a_v2, a_bass), (a_v1, a_v2, a_bass), (b_v1, b_v2, b_bass), (b_v1, b_v2, b_bass)]:
        t1 = add_seq(v1, 0, t, sv1, vel=82, gate=0.97)
        t2 = add_seq(v2, 1, t, sv2, vel=68, gate=0.97)
        t3 = add_seq(bass, 2, t, sb, vel=76, gate=0.92)
        t = max(t1, t2, t3)

    write_smf(path, "J.S. Bach - Air on the G String, BWV 1068", 60.0, [v1, v2, bass], (4, 4))


# ---------------------------------------------------------------------------
# 8. Jesu, Joy of Man's Desiring, BWV 147 (Flowing 9/8 triplets + Chorale)
# ---------------------------------------------------------------------------
def gen_jesu_joy(path: str):
    oboe = init_voice(0, 68, "Oboe / Triplet Melody", volume=96, pan=48)
    chorale = init_voice(1, 19, "Church Organ Chorale", volume=92, pan=64)
    bass = init_voice(2, 48, "String Continuo", volume=86, pan=80)

    # 9/8 written in 3/4 with triplets (each triplet 8th = 1/3 beat)
    T = 1.0 / 3.0

    # Iconic G-major flowing triplet ostinato bars (each bar = 9 triplet 8ths = 3.0 beats)
    bar_G = [("G4", T), ("A4", T), ("B4", T), ("D5", T), ("C5", T), ("C5", T), ("E5", T), ("D5", T), ("D5", T)]
    bar_G2 = [("G5", T), ("F#5", T), ("G5", T), ("D5", T), ("B4", T), ("G4", T), ("A4", T), ("B4", T), ("C5", T)]
    bar_D = [("D5", T), ("E5", T), ("F#5", T), ("G5", T), ("D5", T), ("C5", T), ("B4", T), ("A4", T), ("G4", T)]
    bar_C = [("A4", T), ("B4", T), ("C5", T), ("D5", T), ("C5", T), ("B4", T), ("A4", T), ("G4", T), ("F#4", T)]
    bar_Em = [("G4", T), ("B4", T), ("D5", T), ("G5", T), ("D5", T), ("B4", T), ("G4", T), ("A4", T), ("B4", T)]
    bar_D7 = [("C5", T), ("A4", T), ("F#4", T), ("D4", T), ("F#4", T), ("A4", T), ("C5", T), ("B4", T), ("A4", T)]
    bar_G_cad = [("B4", T), ("G4", T), ("D4", T), ("G4", T), ("B4", T), ("D5", T), ("G5", T), ("D5", T), ("B4", T)]

    prog = [
        (bar_G, "G4", "G2"),
        (bar_G2, "B4", "G2"),
        (bar_D, "A4", "D3"),
        (bar_C, "G4", "C3"),
        (bar_G, "B4", "G2"),
        (bar_Em, "D5", "E3"),
        (bar_D7, "C5", "D3"),
        (bar_G_cad, "B4", "G2"),
    ]

    chorale_phrases = [
        [("R", 3.0), ("R", 3.0), ("B4", 2.0), ("C5", 1.0), ("D5", 2.0), ("C5", 1.0),
         ("B4", 2.0), ("A4", 1.0), ("B4", 2.0), ("G4", 1.0), ("A4", 3.0), ("G4", 3.0)],
        [("B4", 2.0), ("C5", 1.0), ("D5", 2.0), ("E5", 1.0), ("D5", 2.0), ("C5", 1.0),
         ("B4", 2.0), ("A4", 1.0), ("G4", 2.0), ("A4", 1.0), ("B4", 2.0), ("A4", 1.0),
         ("A4", 3.0), ("G4", 3.0)],
    ]

    t = 0
    for section in range(4):
        ch_line = chorale_phrases[section % len(chorale_phrases)]
        o_seq = []
        b_seq = []
        for bar_notes, _, b_root in prog:
            o_seq += bar_notes
            b_seq += [(b_root, 1.0), (n(b_root) + 7, 1.0), (n(b_root) + 12, 1.0)]
        t1 = add_seq(oboe, 0, t, o_seq, vel=82, gate=0.92)
        t2 = add_seq(chorale, 1, t, ch_line, vel=76, gate=0.96)
        t3 = add_seq(bass, 2, t, b_seq, vel=74, gate=0.92)
        t = max(t1, t2, t3)

    # Final G major resolution
    add_seq(oboe, 0, t, [("G5", 3.0)], vel=84, gate=0.98)
    add_seq(chorale, 1, t, [(("G4", "B4", "D5"), 3.0)], vel=80, gate=0.98)
    add_seq(bass, 2, t, [(("G2", "G3"), 3.0)], vel=78, gate=0.98)

    write_smf(path, "J.S. Bach - Jesu, Joy of Man's Desiring, BWV 147", 74.0, [oboe, chorale, bass], (3, 4))


# ---------------------------------------------------------------------------
# 9. Badinerie (Orchestral Suite No. 2 in B Minor, BWV 1067)
# ---------------------------------------------------------------------------
def gen_badinerie(path: str):
    flute = init_voice(0, 73, "Solo Flute", volume=106, pan=50)
    strings = init_voice(1, 48, "Strings Accompaniment", volume=84, pan=74)

    a_flute = [
        ("B5", 0.5), ("D6", 0.25), ("B5", 0.25),
        ("F#5", 0.5), ("B5", 0.25), ("F#5", 0.25), ("D5", 0.5), ("F#5", 0.25), ("D5", 0.25),
        ("B4", 1.0), ("F#4", 0.25), ("B4", 0.25), ("D5", 0.25), ("B4", 0.25),
        ("C#5", 0.25), ("B4", 0.25), ("C#5", 0.25), ("B4", 0.25), ("A#4", 0.25), ("C#5", 0.25), ("F#5", 0.25), ("C#5", 0.25),
        ("D5", 0.5), ("B4", 0.5), ("B5", 0.5), ("D6", 0.25), ("B5", 0.25),
        ("F#5", 0.5), ("B5", 0.25), ("F#5", 0.25), ("D5", 0.5), ("F#5", 0.25), ("D5", 0.25),
        ("B4", 0.5), ("G5", 0.5), ("F#5", 0.5), ("E5", 0.5),
        ("D5", 0.25), ("E5", 0.25), ("F#5", 0.25), ("G5", 0.25), ("F#5", 0.25), ("E5", 0.25), ("D5", 0.25), ("C#5", 0.25),
        ("F#5", 1.0),
    ]
    a_str = [
        (None, 1.0),
        ("B2", 0.5), ("B3", 0.5), ("D3", 0.5), ("F#3", 0.5),
        ("B3", 0.5), ("F#3", 0.5), ("D3", 0.5), ("B2", 0.5),
        ("F#2", 0.5), ("F#3", 0.5), ("E3", 0.5), ("F#3", 0.5),
        ("B2", 0.5), ("D3", 0.5), ("B3", 0.5), ("B2", 0.5),
        ("B2", 0.5), ("B3", 0.5), ("D3", 0.5), ("F#3", 0.5),
        ("G2", 0.5), ("G3", 0.5), ("A2", 0.5), ("A3", 0.5),
        ("B2", 0.5), ("E3", 0.5), ("F#3", 0.5), ("F#2", 0.5),
        ("F#2", 1.0),
    ]

    b_flute = [
        ("F#5", 0.5), ("A5", 0.25), ("F#5", 0.25),
        ("D5", 0.5), ("F#5", 0.25), ("D5", 0.25), ("A4", 0.5), ("D5", 0.25), ("A4", 0.25),
        ("F#4", 0.5), ("D5", 0.5), ("E5", 0.5), ("F#5", 0.5),
        ("G5", 0.25), ("F#5", 0.25), ("E5", 0.25), ("D5", 0.25), ("C#5", 0.25), ("B4", 0.25), ("A#4", 0.25), ("C#5", 0.25),
        ("F#5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C#5", 0.5),
        ("B5", 0.5), ("D6", 0.25), ("B5", 0.25), ("G5", 0.5), ("B5", 0.25), ("G5", 0.25),
        ("E5", 0.5), ("G5", 0.25), ("E5", 0.25), ("C#5", 0.5), ("F#5", 0.5),
        ("D5", 0.25), ("C#5", 0.25), ("B4", 0.25), ("A#4", 0.25), ("B4", 0.25), ("D5", 0.25), ("C#5", 0.25), ("A#4", 0.25),
        ("B4", 1.0),
    ]
    b_str = [
        (None, 1.0),
        ("D3", 0.5), ("D4", 0.5), ("F#3", 0.5), ("A3", 0.5),
        ("D3", 0.5), ("F#3", 0.5), ("G3", 0.5), ("F#3", 0.5),
        ("E3", 0.5), ("G3", 0.5), ("F#3", 0.5), ("F#2", 0.5),
        ("D3", 0.5), ("C#3", 0.5), ("B2", 0.5), ("A#2", 0.5),
        ("B2", 0.5), ("B3", 0.5), ("E3", 0.5), ("E2", 0.5),
        ("G2", 0.5), ("E2", 0.5), ("F#2", 0.5), ("F#3", 0.5),
        ("G3", 0.5), ("E3", 0.5), ("F#3", 0.5), ("F#2", 0.5),
        ("B2", 1.0),
    ]

    t = 0
    for sf, ss in [(a_flute, a_str), (a_flute, a_str), (b_flute, b_str), (b_flute, b_str)]:
        t1 = add_seq(flute, 0, t, sf, vel=90, gate=0.82)
        t2 = add_seq(strings, 1, t, ss, vel=76, gate=0.80)
        t = max(t1, t2)

    write_smf(path, "J.S. Bach - Badinerie (Suite No. 2), BWV 1067", 122.0, [flute, strings], (2, 4))


# ---------------------------------------------------------------------------
# 10. Toccata and Fugue in D Minor, BWV 565 (Pipe Organ)
# ---------------------------------------------------------------------------
def gen_toccata_dm(path: str):
    man_hi = init_voice(0, 19, "Pipe Organ Manual I", volume=106, pan=56)
    man_lo = init_voice(1, 19, "Pipe Organ Manual II", volume=96, pan=72)
    pedal = init_voice(2, 19, "Pipe Organ Pedal", volume=104, pan=64)

    # Iconic opening mordent phrases in octaves + diminished 7th arpeggio + fugal theme
    hi_seq = [
        # Phrase 1: A5-G5-A5 (mordent) -> G5-F5-E5-D5-C#5-D5
        ("A5", 0.25), ("G5", 0.25), ("A5", 1.5),
        ("G5", 0.25), ("F5", 0.25), ("E5", 0.25), ("D5", 0.25), ("C#5", 0.5), ("D5", 2.0),
        (None, 0.5),
        # Phrase 2: octave lower
        ("A4", 0.25), ("G4", 0.25), ("A4", 1.5),
        ("G4", 0.25), ("F4", 0.25), ("E4", 0.25), ("D4", 0.25), ("C#4", 0.5), ("D4", 2.0),
        (None, 0.5),
        # Dramatic C#dim7 arpeggio rising over D pedal
        ("C#4", 0.25), ("E4", 0.25), ("G4", 0.25), ("Bb4", 0.25),
        ("C#5", 0.25), ("E5", 0.25), ("G5", 0.25), ("Bb5", 0.25),
        (("C#5", "E5", "G5", "Bb5"), 2.0),
        (("D5", "F5", "A5", "D6"), 3.0),
    ]
    lo_seq = [
        ("A4", 0.25), ("G4", 0.25), ("A4", 1.5),
        ("G4", 0.25), ("F4", 0.25), ("E4", 0.25), ("D4", 0.25), ("C#4", 0.5), ("D4", 2.0),
        (None, 0.5),
        ("A3", 0.25), ("G3", 0.25), ("A3", 1.5),
        ("G3", 0.25), ("F3", 0.25), ("E3", 0.25), ("D3", 0.25), ("C#3", 0.5), ("D3", 2.0),
        (None, 0.5),
        (None, 2.0),
        (("G3", "Bb3", "C#4", "E4"), 2.0),
        (("F3", "A3", "D4"), 3.0),
    ]
    ped_seq = [
        (None, 12.0),
        (("D2", "D3"), 7.0),
    ]

    # Fugal subject in D minor & A minor (16th-note pedal-point pattern)
    def fugue_subj(pivot, mel_notes):
        out = []
        for m in mel_notes:
            out.append((m, 0.25))
            out.append((pivot, 0.25))
        return out

    subj_dm = fugue_subj("A4", ["G4", "Bb4", "A4", "G4", "F4", "E4", "D4", "E4", "F4", "G4", "A4", "F4", "G4", "E4", "F4", "D4"])
    subj_am = fugue_subj("E5", ["D5", "F5", "E5", "D5", "C5", "B4", "A4", "B4", "C5", "D5", "E5", "C5", "D5", "B4", "C5", "A4"])
    subj_gm = fugue_subj("D5", ["C5", "Eb5", "D5", "C5", "Bb4", "A4", "G4", "A4", "Bb4", "C5", "D5", "Bb4", "C5", "A4", "Bb4", "G4"])

    hi_seq += subj_dm + subj_am + subj_gm + subj_dm
    lo_seq += [(None, 8.0)] + fugue_subj("A3", ["G3", "Bb3", "A3", "G3", "F3", "E3", "D3", "E3", "F3", "G3", "A3", "F3", "G3", "E3", "F3", "D3"])
    lo_seq += fugue_subj("D4", ["C4", "Eb4", "D4", "C4", "Bb3", "A3", "G3", "A3", "Bb3", "C4", "D4", "Bb3", "C4", "A3", "Bb3", "G3"])
    lo_seq += [("D4", 1.0), ("F4", 1.0), ("A4", 1.0), ("G4", 1.0), ("F4", 1.0), ("E4", 1.0), ("D4", 1.0), ("C#4", 1.0)]

    ped_seq += [
        (None, 8.0),
        ("A2", 2.0), ("G2", 2.0), ("F2", 2.0), ("E2", 2.0),
        ("G2", 2.0), ("F2", 2.0), ("Eb2", 2.0), ("D2", 2.0),
        ("Bb2", 2.0), ("G2", 2.0), ("A2", 2.0), ("A1", 2.0),
    ]

    # Grand D-minor Plagal / Picardy-style Pipe Organ Finale
    hi_seq += [
        (("D5", "F5", "A5"), 2.0),
        (("G5", "Bb5", "D6"), 2.0),
        (("E5", "G5", "C#6"), 2.0),
        (("F5", "A5", "D6"), 2.0),
        (("G5", "Bb5", "D6"), 2.0),
        (("A5", "C#6", "E6"), 2.0),
        (("D5", "F5", "A5", "D6"), 6.0),
    ]
    lo_seq += [
        (("F3", "A3", "D4"), 2.0),
        (("G3", "Bb3", "D4"), 2.0),
        (("G3", "A3", "C#4"), 2.0),
        (("F3", "A3", "D4"), 2.0),
        (("G3", "Bb3", "D4"), 2.0),
        (("E3", "A3", "C#4"), 2.0),
        (("D3", "F3", "A3", "D4"), 6.0),
    ]
    ped_seq += [
        ("D2", 2.0), ("G2", 2.0), ("A2", 2.0), ("D2", 2.0),
        ("G1", 2.0), ("A1", 2.0), (("D2", "D3"), 6.0),
    ]

    add_seq(man_hi, 0, 0, hi_seq, vel=94, gate=0.95)
    add_seq(man_lo, 1, 0, lo_seq, vel=84, gate=0.95)
    add_seq(pedal, 2, 0, ped_seq, vel=92, gate=0.96)

    write_smf(path, "J.S. Bach - Toccata and Fugue in D Minor, BWV 565", 84.0, [man_hi, man_lo, pedal], (4, 4))


def main():
    out_dir = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    os.makedirs(out_dir, exist_ok=True)

    generators = [
        ("bach-minuet-g-bwv-anh114.mid", "J.S. Bach - Minuet in G Major, BWV Anh. 114", gen_minuet_g),
        ("bach-minuet-gm-bwv-anh115.mid", "J.S. Bach - Minuet in G Minor, BWV Anh. 115", gen_minuet_gm),
        ("bach-invention-1-c-bwv772.mid", "J.S. Bach - Invention No. 1 in C Major, BWV 772", gen_invention_1),
        ("bach-invention-8-f-bwv779.mid", "J.S. Bach - Invention No. 8 in F Major, BWV 779", gen_invention_8),
        ("bach-invention-13-am-bwv784.mid", "J.S. Bach - Invention No. 13 in A Minor, BWV 784", gen_invention_13),
        ("bach-bourree-em-bwv996.mid", "J.S. Bach - Bourree in E Minor, BWV 996", gen_bourree_em),
        ("bach-air-on-the-g-string-bwv1068.mid", "J.S. Bach - Air on the G String, BWV 1068", gen_air_bwv1068),
        ("bach-jesu-joy-bwv147.mid", "J.S. Bach - Jesu, Joy of Man's Desiring, BWV 147", gen_jesu_joy),
        ("bach-toccata-dm-bwv565.mid", "J.S. Bach - Toccata and Fugue in D Minor, BWV 565", gen_toccata_dm),
    ]

    for fname, _, fn in generators:
        fpath = os.path.join(out_dir, fname)
        fn(fpath)
        print(f"Generated {fpath} ({os.path.getsize(fpath)} bytes)")

    # Write Extended M3U playlist with all 10 public-domain J.S. Bach works
    playlist_entries = [
        ("bach-prelude-c.mid", "J.S. Bach - Prelude No. 1 in C Major, BWV 846", -1),
        ("bach-minuet-g-bwv-anh114.mid", "J.S. Bach - Minuet in G Major, BWV Anh. 114", -1),
        ("bach-minuet-gm-bwv-anh115.mid", "J.S. Bach - Minuet in G Minor, BWV Anh. 115", -1),
        ("bach-invention-1-c-bwv772.mid", "J.S. Bach - Invention No. 1 in C Major, BWV 772", -1),
        ("bach-invention-8-f-bwv779.mid", "J.S. Bach - Invention No. 8 in F Major, BWV 779", -1),
        ("bach-invention-13-am-bwv784.mid", "J.S. Bach - Invention No. 13 in A Minor, BWV 784", -1),
        ("bach-bourree-em-bwv996.mid", "J.S. Bach - Bourree in E Minor, BWV 996", -1),
        ("bach-air-on-the-g-string-bwv1068.mid", "J.S. Bach - Air on the G String, BWV 1068", -1),
        ("bach-jesu-joy-bwv147.mid", "J.S. Bach - Jesu, Joy of Man's Desiring, BWV 147", -1),
        ("bach-toccata-dm-bwv565.mid", "J.S. Bach - Toccata and Fugue in D Minor, BWV 565", -1),
    ]

    m3u_path = os.path.join(out_dir, "bach-masterworks.m3u")
    with open(m3u_path, "w", encoding="utf-8") as f:
        f.write("#EXTM3U\n")
        f.write("#PLAYLIST:J.S. Bach Masterworks (Public Domain MIDI Collection)\n")
        for fname, title, dur in playlist_entries:
            f.write(f"#EXTINF:{dur},{title}\n")
            f.write(f"{fname}\n")
    print(f"Generated {m3u_path}")


if __name__ == "__main__":
    main()
