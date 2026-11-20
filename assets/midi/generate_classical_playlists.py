#!/usr/bin/env python3
"""
generate_classical_playlists.py — Generate Public-Domain Bedrich Smetana and
W.A. Mozart Masterworks Standard MIDI Files (SMF Format 1) and .m3u playlists
for CK Core Apps (ck-audio).

All compositions are public-domain works of Bedrich Smetana (1824-1884) and
Wolfgang Amadeus Mozart (1756-1791). These clean-room MIDI encodings are
dedicated to the public domain (CC0 1.0).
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
              tracks_events, time_sig=(4, 4), extra_conductor=None):
    conductor = [
        (0, 0, text_event(0x03, title)),
        (0, 1, text_event(0x02, copyright_str)),
        (0, 2, timesig_event(time_sig[0], time_sig[1])),
        (0, 3, tempo_event(bpm)),
    ]
    if extra_conductor:
        conductor.extend(extra_conductor)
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
               pan: int = 64, reverb: int = 44):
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


def estimate_duration_sec(bpm_segments) -> int:
    total = 0.0
    for beats, bpm in bpm_segments:
        total += beats * (60.0 / bpm)
    return max(10, int(round(total)))


# ============================================================================
# BEDRICH SMETANA (1824-1884) — MASTERWORKS DEMO PLAYLIST
# ============================================================================

def gen_smetana_moldau(out_dir: str):
    """
    Vltava (Die Moldau) from Ma vlast — featuring authentic tempo & meter
    changes along the river's course:
      1. The Two Springs (6/8, 118 BPM)
      2. Main River Theme in E Minor (6/8, 112 BPM)
      3. Forest Hunt (6/8, 124 BPM)
      4. Peasant Wedding Polka (2/4, 106 BPM)
      5. Moonlight & Water Nymphs (4/4, 74 BPM)
      6. Return of the Moldau (6/8, 116 BPM)
      7. St. John's Rapids (6/8, 138 BPM)
      8. Vysehrad Climax in E Major (6/8, Piu moto 144 BPM) & Distant Fade (92 BPM)
    """
    flute   = init_voice(0, 73, "Flutes (Springs & Theme)", volume=102, pan=50, reverb=54)
    clari   = init_voice(1, 71, "Clarinets & Oboe",         volume=96,  pan=78, reverb=50)
    strings = init_voice(2, 48, "String Ensemble",          volume=106, pan=64, reverb=56)
    horns   = init_voice(3, 60, "French Horns & Brass",     volume=98,  pan=86, reverb=52)
    harp    = init_voice(4, 46, "Orchestral Harp",          volume=92,  pan=40, reverb=62)
    bass    = init_voice(5, 43, "Cellos & Contrabass",      volume=100, pan=74, reverb=46)
    timp    = init_voice(6, 47, "Timpani",                  volume=94,  pan=64, reverb=50)

    cond = []
    segs = []
    t = 0.0

    def set_sec(beats_pos, bpm, num, den):
        cond.append((int(round(beats_pos * PPQ)), 2, timesig_event(num, den)))
        cond.append((int(round(beats_pos * PPQ)), 3, tempo_event(bpm)))

    # --- Section 1: The Two Springs (6/8 = 3 quarter beats per bar, 8 bars = 24 beats) ---
    set_sec(t, 118.0, 6, 8)
    spring_fl = ["E5", "F#5", "G5", "A5", "B5", "A5", "G5", "F#5", "E5", "F#5", "G5", "F#5"]
    spring_cl = ["B4", "A4", "G4", "F#4", "E4", "F#4", "G4", "A4", "B4", "A4", "G4", "A4"]
    for bar in range(8):
        for i, p in enumerate(spring_fl):
            add_note(flute, 0, p, t + i * 0.25, 0.25, vel=68 + (i % 4) * 4, legato=0.96)
        if bar >= 2:
            for i, p in enumerate(spring_cl):
                add_note(clari, 1, p, t + i * 0.25, 0.25, vel=64 + (i % 3) * 4, legato=0.95)
        if bar >= 4:
            add_note(harp, 4, "E3" if bar % 2 == 0 else "B2", t, 1.5, vel=66)
            add_note(harp, 4, "B3", t + 1.5, 1.5, vel=60)
        t += 3.0
    segs.append((24.0, 118.0))

    # --- Section 2: Main Moldau Theme in E Minor (16 bars = 48 beats) ---
    set_sec(t, 112.0, 6, 8)
    moldau_melody = [
        ("B4", 0.5), ("E5", 1.0), ("F#5", 0.5), ("G5", 1.0),
        ("A5", 0.5), ("B5", 1.0), ("B5", 0.5), ("B5", 1.0),
        ("C6", 1.0), ("B5", 0.5), ("A5", 1.0), ("G5", 0.5),
        ("F#5", 1.5), ("E5", 1.0), ("R", 0.5),
        ("B4", 0.5), ("E5", 1.0), ("F#5", 0.5), ("G5", 1.0),
        ("A5", 0.5), ("B5", 1.0), ("D6", 0.5), ("C6", 1.0),
        ("B5", 0.5), ("A5", 1.0), ("G5", 0.5), ("F#5", 1.0),
        ("E5", 2.5), ("R", 0.5),
        # G-major lyrical middle phrase
        ("G5", 0.5), ("B5", 1.0), ("D6", 0.5), ("D6", 1.0),
        ("E6", 0.5), ("D6", 1.0), ("C6", 0.5), ("B5", 1.0),
        ("A5", 0.5), ("G5", 1.0), ("F#5", 0.5), ("E5", 1.0),
        ("D5", 1.5), ("B4", 1.0), ("R", 0.5),
        ("B4", 0.5), ("E5", 1.0), ("F#5", 0.5), ("G5", 1.0),
        ("A5", 0.5), ("B5", 1.0), ("G5", 0.5), ("F#5", 1.0),
        ("E5", 1.5), ("D#5", 0.5), ("F#5", 1.0),
        ("E5", 3.0),
    ]
    add_seq(strings, 2, moldau_melody, t, vel=94, legato=0.96)
    add_seq(flute, 0, [(p, d, 78) for p, d in moldau_melody], t, vel=78, legato=0.95)
    bass_prog = [
        ("E2", ["E3", "G3", "B3"]), ("E2", ["E3", "G3", "B3"]),
        ("A2", ["A3", "C4", "E4"]), ("B2", ["B3", "D#4", "F#4"]),
        ("E2", ["E3", "G3", "B3"]), ("C2", ["C3", "E3", "G3"]),
        ("A2", ["A3", "C4", "E4"]), ("E2", ["E3", "G3", "B3"]),
        ("G2", ["G3", "B3", "D4"]), ("C2", ["C3", "E3", "G3"]),
        ("D2", ["D3", "F#3", "A3"]), ("G2", ["G3", "B3", "D4"]),
        ("E2", ["E3", "G3", "B3"]), ("A2", ["A3", "C4", "E4"]),
        ("B2", ["B3", "D#4", "F#4"]), ("E2", ["E3", "G3", "B3"]),
    ]
    for bar, (bn, chd) in enumerate(bass_prog):
        bt = t + bar * 3.0
        add_note(bass, 5, bn, bt, 2.8, vel=84)
        for k in range(6):
            add_note(harp, 4, chd[k % 3], bt + k * 0.5, 0.48, vel=68)
    t += 48.0
    segs.append((48.0, 112.0))

    # --- Section 3: Forest Hunt (6/8, brisk 124 BPM, 8 bars = 24 beats) ---
    set_sec(t, 124.0, 6, 8)
    hunt_motif = [
        ("C4", 0.5), ("G4", 1.0), ("G4", 0.5), ("E4", 1.0),
        ("C4", 0.5), ("G4", 1.0), ("C5", 0.5), ("G4", 1.0),
        ("A4", 0.5), ("G4", 0.5), ("F4", 0.5), ("E4", 0.5), ("D4", 0.5), ("C4", 0.5),
        ("G4", 2.5), ("R", 0.5),
    ]
    for rep in range(2):
        add_seq(horns, 3, hunt_motif, t + rep * 12.0, vel=100, legato=0.88)
        for bar in range(4):
            bt = t + rep * 12.0 + bar * 3.0
            add_note(bass, 5, "C2" if bar < 3 else "G2", bt, 1.4, vel=88)
            add_note(bass, 5, "G2", bt + 1.5, 1.4, vel=82)
            add_note(timp, 6, "C3" if bar % 2 == 0 else "G2", bt, 0.5, vel=86)
            add_note(timp, 6, "G2", bt + 1.5, 0.5, vel=76)
            for k in range(6):
                add_note(strings, 2, ["E4", "G4", "C5"][k % 3], bt + k * 0.5, 0.42, vel=72, legato=0.82)
    t += 24.0
    segs.append((24.0, 124.0))

    # --- Section 4: Peasant Wedding Polka (2/4, 106 BPM, 12 bars = 24 beats) ---
    set_sec(t, 106.0, 2, 4)
    polka = [
        ("G5", 0.5), ("B5", 0.5), ("D6", 0.5), ("B5", 0.5),
        ("C6", 0.5), ("A5", 0.5), ("F#5", 0.5), ("D5", 0.5),
        ("G5", 0.5), ("A5", 0.5), ("B5", 0.5), ("G5", 0.5),
        ("A5", 1.0), ("D5", 1.0),
        ("G5", 0.5), ("B5", 0.5), ("D6", 0.5), ("G6", 0.5),
        ("E6", 0.5), ("C6", 0.5), ("A5", 0.5), ("C6", 0.5),
        ("B5", 0.5), ("G5", 0.5), ("A5", 0.5), ("F#5", 0.5),
        ("G5", 1.5), ("R", 0.5),
        ("D5", 0.5), ("G5", 0.5), ("B5", 0.5), ("D6", 0.5),
        ("C6", 0.5), ("B5", 0.5), ("A5", 0.5), ("G5", 0.5),
        ("F#5", 0.5), ("A5", 0.5), ("D6", 0.5), ("F#5", 0.5),
        ("G5", 1.5), ("R", 0.5),
    ]
    for rep in range(2):
        add_seq(clari, 1, polka, t + rep * 24.0, vel=92 + rep * 6, legato=0.84)
        add_seq(strings, 2, [(p, d, 84 + rep * 6) for p, d in polka], t + rep * 24.0, vel=84 + rep * 6, legato=0.82)
        for bar in range(12):
            bt = t + rep * 24.0 + bar * 2.0
            root = "G2" if bar in (0, 2, 4, 6, 7, 8, 11) else ("C3" if bar in (5, 9) else "D2")
            chd = ["G3", "B3", "D4"] if root == "G2" else (["C4", "E4", "G4"] if root == "C3" else ["D3", "F#3", "A3"])
            add_note(bass, 5, root, bt, 0.5, vel=88, legato=0.75)
            add_chord(horns, 3, chd, bt + 0.5, 0.45, vel=72, legato=0.75)
            add_note(bass, 5, "D3" if root == "G2" else root, bt + 1.0, 0.5, vel=80, legato=0.75)
            add_chord(horns, 3, chd, bt + 1.5, 0.45, vel=70, legato=0.75)
    t += 48.0
    segs.append((48.0, 106.0))

    # --- Section 5: Moonlight & Water Nymphs (4/4, slow 72 BPM, 12 bars = 48 beats) ---
    set_sec(t, 72.0, 4, 4)
    nymph_chords = [
        ("Ab2", ["Ab3", "C4", "Eb4", "Ab4"], "Eb5"),
        ("Db2", ["Db3", "F3", "Ab3", "Db4"], "F5"),
        ("Eb2", ["Eb3", "G3", "Bb3", "Eb4"], "G5"),
        ("Ab2", ["Ab3", "C4", "Eb4", "Ab4"], "Ab5"),
        ("F2",  ["F3", "Ab3", "C4", "F4"],   "G5"),
        ("B2",  ["B3", "D#4", "F#4", "B4"],  "F#5"),
    ]
    for rep in range(2):
        for bar, (bn, arp, top) in enumerate(nymph_chords):
            bt = t + (rep * 6 + bar) * 4.0
            add_note(bass, 5, bn, bt, 3.8, vel=64 + rep * 6)
            add_note(strings, 2, top, bt, 3.8, vel=70 + rep * 6, legato=0.98)
            for k in range(8):
                add_note(harp, 4, arp[k % 4], bt + k * 0.5, 0.6, vel=62 + (k % 2) * 6, legato=0.98)
                add_note(flute, 0, arp[(k + 2) % 4], bt + k * 0.5, 0.48, vel=54 + rep * 4, legato=0.96)
    t += 48.0
    segs.append((48.0, 72.0))

    # --- Section 6: Return of the Main Moldau Theme (6/8, 116 BPM, 16 bars = 48 beats) ---
    set_sec(t, 116.0, 6, 8)
    add_seq(strings, 2, moldau_melody, t, vel=100, legato=0.96)
    add_seq(flute, 0, [(p, d, 86) for p, d in moldau_melody], t, vel=86, legato=0.95)
    add_seq(clari, 1, [(n(p) - 12 if n(p) > 0 else -1, d, 76) for p, d in moldau_melody], t, vel=76)
    for bar, (bn, chd) in enumerate(bass_prog):
        bt = t + bar * 3.0
        add_note(bass, 5, bn, bt, 2.8, vel=90)
        for k in range(6):
            add_note(harp, 4, chd[k % 3], bt + k * 0.5, 0.48, vel=72)
    t += 48.0
    segs.append((48.0, 116.0))

    # --- Section 7: St. John's Rapids (6/8, turbulent 138 BPM, 16 bars = 48 beats) ---
    set_sec(t, 138.0, 6, 8)
    rapids_run = ["E4", "F4", "G4", "A4", "Bb4", "C5", "B4", "A4", "G4", "F#4", "E4", "D#4"]
    for bar in range(16):
        bt = t + bar * 3.0
        shift = (bar % 4) * 2
        for k, pn in enumerate(rapids_run):
            add_note(strings, 2, n(pn) + shift, bt + k * 0.25, 0.24, vel=96 + (k % 3) * 6, legato=0.9)
        add_chord(horns, 3, ["E3", "B3", "E4"] if bar % 2 == 0 else ["B2", "F#3", "B3"], bt, 1.4, vel=108)
        add_note(timp, 6, "E2" if bar % 2 == 0 else "B2", bt, 0.4, vel=110)
        add_note(timp, 6, "E2", bt + 1.5, 0.4, vel=100)
        add_note(bass, 5, "E2" if bar % 2 == 0 else "B1", bt, 2.8, vel=106)
    t += 48.0
    segs.append((48.0, 138.0))

    # --- Section 8: Vysehrad Climax in E Major (Piu moto 144 BPM, 16 bars = 48 beats) ---
    set_sec(t, 144.0, 6, 8)
    climax = [
        ("B4", 0.5), ("E5", 1.0), ("F#5", 0.5), ("G#5", 1.0),
        ("A5", 0.5), ("B5", 1.0), ("B5", 0.5), ("B5", 1.0),
        ("C#6", 1.0), ("B5", 0.5), ("A5", 1.0), ("G#5", 0.5),
        ("F#5", 1.5), ("E5", 1.5),
        ("G#5", 1.0), ("B5", 0.5), ("E6", 1.5),
        ("D#6", 1.0), ("C#6", 0.5), ("B5", 1.5),
        ("A5", 1.0), ("G#5", 0.5), ("F#5", 1.5),
        ("E5", 3.0),
    ]
    for rep in range(2):
        add_seq(strings, 2, climax, t + rep * 24.0, vel=108 + rep * 4, legato=0.96)
        add_seq(horns, 3, [(n(p) - 12 if n(p) > 0 else -1, d, 102) for p, d in climax], t + rep * 24.0, vel=102)
        add_seq(flute, 0, [(p, d, 96) for p, d in climax], t + rep * 24.0, vel=96)
        for bar in range(8):
            bt = t + rep * 24.0 + bar * 3.0
            bn = ["E2", "E2", "A2", "B2", "E2", "C#2", "B2", "E2"][bar]
            add_note(bass, 5, bn, bt, 2.9, vel=104)
            add_note(timp, 6, "E2" if bn == "E2" else "B2", bt, 0.5, vel=100)
    t += 48.0
    segs.append((48.0, 144.0))

    # --- Section 8: Distant Fade & Two Final Chords (92 BPM, 4 bars = 12 beats) ---
    set_sec(t, 92.0, 6, 8)
    for bar in range(2):
        bt = t + bar * 3.0
        for k, pn in enumerate(["E5", "G#5", "B5", "E6", "B5", "G#5"]):
            add_note(harp, 4, pn, bt + k * 0.5, 0.6, vel=68 - bar * 14)
        add_note(bass, 5, "E2", bt, 2.8, vel=68 - bar * 14)
    # Famous final V - I punctuation chords
    add_chord(strings, 2, ["B3", "D#4", "F#4", "B4"], t + 6.0, 1.5, vel=92)
    add_chord(horns, 3, ["B2", "F#3", "B3"], t + 6.0, 1.5, vel=90)
    add_note(timp, 6, "B2", t + 6.0, 1.0, vel=96)
    add_chord(strings, 2, ["E3", "G#3", "B3", "E4", "E5"], t + 8.0, 3.8, vel=104)
    add_chord(horns, 3, ["E3", "B3", "E4"], t + 8.0, 3.8, vel=100)
    add_note(bass, 5, "E2", t + 8.0, 3.8, vel=104)
    add_note(timp, 6, "E2", t + 8.0, 1.2, vel=104)
    segs.append((12.0, 92.0))

    fn = "smetana-die-moldau-vltava.mid"
    write_smf(os.path.join(out_dir, fn),
              "B. Smetana - Vltava (Die Moldau), from Ma vlast",
              "Public Domain (B. Smetana / CC0 MIDI encoding)",
              118.0, [flute, clari, strings, horns, harp, bass, timp],
              time_sig=(6, 8), extra_conductor=cond)
    return fn, "B. Smetana - Vltava (Die Moldau), from Ma vlast", estimate_duration_sec(segs)


def gen_smetana_vysehrad(out_dir: str):
    """Vysehrad from Ma vlast — Harp bard motif & majestic brass/strings hymn."""
    harp    = init_voice(0, 46, "Solo Harp",       volume=104, pan=48, reverb=64)
    strings = init_voice(1, 48, "Strings",         volume=100, pan=64, reverb=58)
    horns   = init_voice(2, 60, "French Horns",    volume=98,  pan=80, reverb=56)
    bass    = init_voice(3, 43, "Cellos & Basses", volume=96,  pan=72, reverb=50)

    t = 0.0
    # Iconic 4-note Vysehrad motif: Bb - Eb - D - Bb (in Eb major)
    for rep in range(2):
        add_chord(harp, 0, ["Eb3", "G3", "Bb3", "Eb4"], t, 1.5, vel=82, roll_beats=0.06)
        add_note(harp, 0, "Bb4", t + 1.5, 1.5, vel=90)
        add_chord(harp, 0, ["Eb3", "Bb3", "Eb4", "G4"], t + 3.0, 1.5, vel=84, roll_beats=0.06)
        add_note(harp, 0, "Eb5", t + 4.5, 1.5, vel=92)
        add_chord(harp, 0, ["Bb2", "F3", "Bb3", "D4"],  t + 6.0, 1.5, vel=80, roll_beats=0.06)
        add_note(harp, 0, "D5", t + 7.5, 1.5, vel=88)
        add_chord(harp, 0, ["Eb3", "G3", "Bb3", "Eb4"], t + 9.0, 3.0, vel=84, roll_beats=0.06)
        add_note(harp, 0, "Bb4", t + 9.0, 3.0, vel=86)
        t += 12.0

    # Majestic orchestral hymn
    hymn = [
        ("Bb4", 1.5), ("Eb5", 1.5), ("D5", 1.5), ("Bb4", 1.5),
        ("C5", 1.5),  ("Ab4", 1.5), ("Bb4", 3.0),
        ("Bb4", 1.5), ("G5", 1.5),  ("F5", 1.5), ("Eb5", 1.5),
        ("D5", 1.5),  ("C5", 1.5),  ("Bb4", 3.0),
        ("Eb5", 1.5), ("F5", 1.5),  ("G5", 1.5), ("Ab5", 1.5),
        ("G5", 1.5),  ("F5", 1.5),  ("Eb5", 3.0),
        ("D5", 1.5),  ("F5", 1.5),  ("Bb4", 1.5), ("D5", 1.5),
        ("Eb5", 6.0),
    ]
    add_seq(strings, 1, hymn, t, vel=100, legato=0.97)
    add_seq(horns, 2, [(n(p) - 12, d, 92) for p, d in hymn], t, vel=92, legato=0.95)
    bass_h = [
        ("Eb2", 3.0), ("Bb2", 3.0), ("Ab2", 3.0), ("Eb2", 3.0),
        ("Eb2", 3.0), ("C2", 3.0),  ("F2", 3.0),  ("Bb1", 3.0),
        ("Eb2", 3.0), ("Ab2", 3.0), ("Bb2", 3.0), ("Eb2", 3.0),
        ("Bb1", 6.0), ("Eb2", 6.0),
    ]
    add_seq(bass, 3, bass_h, t, vel=94)
    for bar in range(16):
        add_chord(harp, 0, ["Eb3", "G3", "Bb3", "Eb4"], t + bar * 3.0, 2.8, vel=72, roll_beats=0.05)
    t += 54.0

    fn = "smetana-vysehrad.mid"
    write_smf(os.path.join(out_dir, fn),
              "B. Smetana - Vysehrad, from Ma vlast",
              "Public Domain (B. Smetana / CC0 MIDI encoding)",
              78.0, [harp, strings, horns, bass], time_sig=(3, 4))
    return fn, "B. Smetana - Vysehrad, from Ma vlast", estimate_duration_sec([(t, 78.0)])


def gen_smetana_bartered_bride_overture(out_dir: str):
    """The Bartered Bride — Overture (Vivacissimo F-major string fugato)."""
    vln1  = init_voice(0, 48, "Violins I",      volume=104, pan=48, reverb=46)
    vln2  = init_voice(1, 48, "Violins II",     volume=96,  pan=78, reverb=46)
    winds = init_voice(2, 68, "Woodwinds",      volume=92,  pan=60, reverb=48)
    brass = init_voice(3, 60, "Horns & Brass",  volume=98,  pan=84, reverb=48)
    bass  = init_voice(4, 43, "Cellos & Bass",  volume=100, pan=70, reverb=44)

    t = 0.0
    # Opening tutti fanfare in F major
    for i in range(2):
        add_chord(vln1, 0, ["F4", "A4", "C5", "F5"], t, 1.5, vel=112)
        add_chord(brass, 3, ["F3", "C4", "F4"], t, 1.5, vel=108)
        add_note(bass, 4, "F2", t, 1.5, vel=110)
        add_chord(vln1, 0, ["E4", "G4", "C5", "E5"], t + 2.0, 1.5, vel=108)
        add_chord(brass, 3, ["C3", "G3", "C4"], t + 2.0, 1.5, vel=104)
        add_note(bass, 4, "C2", t + 2.0, 1.5, vel=106)
        t += 4.0

    # Sparkling rapid 8th-note fugato subject
    subj = [
        "F5", "E5", "F5", "G5", "A5", "G5", "A5", "Bb5",
        "C6", "Bb5", "A5", "G5", "F5", "E5", "D5", "C5",
        "D5", "E5", "F5", "G5", "A5", "F5", "G5", "E5",
        "F5", "C5", "A4", "C5", "F5", "G5", "A5", "C6",
    ]
    for rep in range(4):
        bt = t + rep * 16.0
        for i, p in enumerate(subj):
            add_note(vln1, 0, p, bt + i * 0.5, 0.45, vel=92 + (i % 4) * 4, legato=0.86)
        if rep >= 1:
            for i, p in enumerate(subj):
                add_note(vln2, 1, n(p) - 5, bt + 4.0 + i * 0.5, 0.45, vel=84, legato=0.86)
        if rep >= 2:
            for i in range(0, len(subj), 4):
                add_note(winds, 2, subj[i], bt + i * 0.5, 1.5, vel=88)
        for bar in range(4):
            bn = ["F2", "C2", "Bb1", "C2"][bar]
            add_note(bass, 4, bn, bt + bar * 4.0, 1.8, vel=94)
            add_note(bass, 4, "C2" if bar % 2 == 0 else "F2", bt + bar * 4.0 + 2.0, 1.8, vel=88)
            if rep >= 2:
                add_chord(brass, 3, ["F3", "A3", "C4"] if bar % 2 == 0 else ["C3", "G3", "C4"],
                          bt + bar * 4.0, 1.0, vel=96)
    t += 64.0
    # Final cadence
    add_chord(vln1, 0, ["C5", "E5", "G5", "C6"], t, 1.5, vel=110)
    add_chord(brass, 3, ["C3", "G3", "C4"], t, 1.5, vel=108)
    add_chord(vln1, 0, ["F4", "A4", "C5", "F5"], t + 2.0, 3.8, vel=114)
    add_chord(brass, 3, ["F3", "C4", "F4"], t + 2.0, 3.8, vel=112)
    add_note(bass, 4, "F2", t + 2.0, 3.8, vel=112)
    t += 6.0

    fn = "smetana-bartered-bride-overture.mid"
    write_smf(os.path.join(out_dir, fn),
              "B. Smetana - The Bartered Bride: Overture",
              "Public Domain (B. Smetana / CC0 MIDI encoding)",
              152.0, [vln1, vln2, winds, brass, bass], time_sig=(2, 2))
    return fn, "B. Smetana - The Bartered Bride: Overture", estimate_duration_sec([(t, 152.0)])


def gen_smetana_polka(out_dir: str):
    """The Bartered Bride — Polka (Joyful Czech folk dance in Bb major, 2/4)."""
    winds   = init_voice(0, 71, "Clarinets & Flute", volume=98, pan=54, reverb=46)
    strings = init_voice(1, 48, "Strings",           volume=100, pan=68, reverb=48)
    brass   = init_voice(2, 60, "Horns",             volume=88, pan=82, reverb=46)
    bass    = init_voice(3, 43, "Basses",            volume=96, pan=64, reverb=42)

    mel = [
        ("Bb4", 0.5), ("D5", 0.5), ("F5", 0.5), ("D5", 0.5),
        ("Eb5", 0.5), ("G5", 0.5), ("F5", 1.0),
        ("D5", 0.5), ("F5", 0.5), ("Bb5", 0.5), ("G5", 0.5),
        ("F5", 0.5), ("Eb5", 0.5), ("D5", 1.0),
        ("C5", 0.5), ("Eb5", 0.5), ("G5", 0.5), ("Eb5", 0.5),
        ("D5", 0.5), ("F5", 0.5), ("Bb5", 1.0),
        ("A5", 0.5), ("G5", 0.5), ("F5", 0.5), ("Eb5", 0.5),
        ("D5", 0.5), ("C5", 0.5), ("Bb4", 1.0),
    ]
    t = 0.0
    for rep in range(4):
        vel = 88 if rep in (0, 2) else 102
        add_seq(winds, 0, mel, t, vel=vel, legato=0.84)
        add_seq(strings, 1, [(p, d, vel - 4) for p, d in mel], t, vel=vel - 4, legato=0.84)
        roots = ["Bb2", "Eb2", "Bb2", "F2", "Eb2", "Bb2", "F2", "Bb2"]
        for bar, r in enumerate(roots):
            bt = t + bar * 2.0
            chd = ["Bb3", "D4", "F4"] if r == "Bb2" else (["Eb3", "G3", "Bb3"] if r == "Eb2" else ["F3", "A3", "C4"])
            add_note(bass, 3, r, bt, 0.5, vel=92, legato=0.75)
            add_chord(brass, 2, chd, bt + 0.5, 0.45, vel=76, legato=0.75)
            add_note(bass, 3, "F2" if r == "Bb2" else r, bt + 1.0, 0.5, vel=84, legato=0.75)
            add_chord(brass, 2, chd, bt + 1.5, 0.45, vel=74, legato=0.75)
        t += 16.0
    add_chord(strings, 1, ["Bb3", "D4", "F4", "Bb4"], t, 2.0, vel=104)
    add_note(bass, 3, "Bb1", t, 2.0, vel=104)
    t += 2.0

    fn = "smetana-bartered-bride-polka.mid"
    write_smf(os.path.join(out_dir, fn),
              "B. Smetana - The Bartered Bride: Polka",
              "Public Domain (B. Smetana / CC0 MIDI encoding)",
              112.0, [winds, strings, brass, bass], time_sig=(2, 4))
    return fn, "B. Smetana - The Bartered Bride: Polka", estimate_duration_sec([(t, 112.0)])


def gen_smetana_furiant(out_dir: str):
    """The Bartered Bride — Furiant (Fiery 3/4 vs 2/4 hemiola Czech dance)."""
    strings = init_voice(0, 48, "Strings", volume=104, pan=56, reverb=48)
    brass   = init_voice(1, 61, "Brass",   volume=98,  pan=80, reverb=48)
    winds   = init_voice(2, 73, "Flutes",  volume=92,  pan=44, reverb=48)
    bass    = init_voice(3, 43, "Basses",  volume=100, pan=68, reverb=44)
    timp    = init_voice(4, 47, "Timpani", volume=96,  pan=64, reverb=46)

    # Classic Furiant 2-bar hemiola (3+3 grouped as 2+2+2) followed by two 3/4 bars
    t = 0.0
    for rep in range(5):
        # 2-bar hemiola = 6 beats accented on 0, 2, 4
        add_chord(strings, 0, ["D4", "F#4", "A4", "D5"], t + 0.0, 1.8, vel=108)
        add_chord(brass,   1, ["D3", "A3", "D4"],        t + 0.0, 1.6, vel=104)
        add_note(timp,     4, "D3",                       t + 0.0, 0.5, vel=106)
        add_chord(strings, 0, ["E4", "G4", "A4", "C#5"], t + 2.0, 1.8, vel=108)
        add_chord(brass,   1, ["A2", "E3", "A3"],        t + 2.0, 1.6, vel=104)
        add_note(timp,     4, "A2",                       t + 2.0, 0.5, vel=104)
        add_chord(strings, 0, ["F#4", "A4", "D5", "F#5"],t + 4.0, 1.8, vel=110)
        add_chord(brass,   1, ["D3", "A3", "D4"],        t + 4.0, 1.6, vel=106)
        add_note(timp,     4, "D3",                       t + 4.0, 0.5, vel=108)
        add_note(bass, 3, "D2", t + 0.0, 1.8, vel=104)
        add_note(bass, 3, "A1", t + 2.0, 1.8, vel=102)
        add_note(bass, 3, "D2", t + 4.0, 1.8, vel=104)

        # Two crisp 3/4 response bars = 6 beats
        resp = [
            ("G5", 1.0), ("F#5", 0.5), ("E5", 0.5), ("D5", 1.0),
            ("C#5", 1.0), ("E5", 1.0), ("D5", 1.0),
        ]
        add_seq(strings, 0, resp, t + 6.0, vel=96, legato=0.86)
        add_seq(winds,   2, resp, t + 6.0, vel=90, legato=0.86)
        add_note(bass, 3, "G2", t + 6.0, 2.8, vel=96)
        add_note(bass, 3, "A2", t + 9.0, 1.8, vel=96)
        add_note(bass, 3, "D2", t + 11.0, 0.9, vel=100)
        t += 12.0

    add_chord(strings, 0, ["D4", "F#4", "A4", "D5"], t, 3.0, vel=112)
    add_chord(brass,   1, ["D3", "A3", "D4"],        t, 3.0, vel=110)
    add_note(timp,     4, "D3",                       t, 1.0, vel=112)
    t += 3.0

    fn = "smetana-bartered-bride-furiant.mid"
    write_smf(os.path.join(out_dir, fn),
              "B. Smetana - The Bartered Bride: Furiant",
              "Public Domain (B. Smetana / CC0 MIDI encoding)",
              138.0, [strings, brass, winds, bass, timp], time_sig=(3, 4))
    return fn, "B. Smetana - The Bartered Bride: Furiant", estimate_duration_sec([(t, 138.0)])


def gen_smetana_comedians(out_dir: str):
    """The Bartered Bride — Dance of the Comedians (Skocna, Vivace 2/4)."""
    flute   = init_voice(0, 73, "Flute & Piccolo", volume=98,  pan=48, reverb=44)
    strings = init_voice(1, 48, "Strings",         volume=102, pan=64, reverb=46)
    brass   = init_voice(2, 60, "Horns",           volume=90,  pan=82, reverb=44)
    bass    = init_voice(3, 43, "Basses",          volume=96,  pan=72, reverb=42)

    motif = [
        ("C5", 0.25), ("D5", 0.25), ("E5", 0.25), ("F5", 0.25),
        ("G5", 0.5),  ("E5", 0.5),
        ("A5", 0.5),  ("F5", 0.5),
        ("G5", 0.5),  ("E5", 0.5),
        ("D5", 0.25), ("E5", 0.25), ("F5", 0.25), ("G5", 0.25),
        ("A5", 0.5),  ("G5", 0.5),
        ("F5", 0.5),  ("D5", 0.5),
        ("C5", 0.75), ("R", 0.25),
    ]
    t = 0.0
    for rep in range(6):
        add_seq(strings, 1, motif, t, vel=96 if rep % 2 == 0 else 106, legato=0.8)
        if rep >= 1:
            add_seq(flute, 0, [(n(p) + 12 if n(p) > 0 else -1, d, 88) for p, d in motif], t, vel=88, legato=0.8)
        for bar in range(4):
            bt = t + bar * 2.0
            r = ["C2", "F2", "G2", "C2"][bar]
            add_note(bass, 3, r, bt, 0.45, vel=94, legato=0.75)
            add_note(bass, 3, "G2" if r == "C2" else r, bt + 1.0, 0.45, vel=88, legato=0.75)
            add_chord(brass, 2, ["C4", "E4", "G4"] if r == "C2" else ["G3", "B3", "D4"], bt + 0.5, 0.4, vel=76)
            add_chord(brass, 2, ["C4", "E4", "G4"] if r == "C2" else ["G3", "B3", "D4"], bt + 1.5, 0.4, vel=74)
        t += 8.0
    add_chord(strings, 1, ["C4", "E4", "G4", "C5"], t, 2.0, vel=110)
    add_note(bass, 3, "C2", t, 2.0, vel=110)
    t += 2.0

    fn = "smetana-dance-of-the-comedians.mid"
    write_smf(os.path.join(out_dir, fn),
              "B. Smetana - Dance of the Comedians (Skocna)",
              "Public Domain (B. Smetana / CC0 MIDI encoding)",
              132.0, [flute, strings, brass, bass], time_sig=(2, 4))
    return fn, "B. Smetana - Dance of the Comedians (Skocna)", estimate_duration_sec([(t, 132.0)])


def gen_smetana_salon_polka(out_dir: str):
    """Three Salon Polkas, Op. 7 — No. 1 in F# Major (Solo Piano)."""
    rh = init_voice(0, 0, "Piano Right Hand", volume=104, pan=58, reverb=54)
    lh = init_voice(1, 0, "Piano Left Hand",  volume=92,  pan=70, reverb=54)

    mel = [
        ("C#5", 0.5), ("A#5", 0.5), ("G#5", 0.5), ("F#5", 0.5),
        ("D#5", 0.5), ("B5", 0.5),  ("A#5", 0.5), ("G#5", 0.5),
        ("F#5", 0.5), ("E#5", 0.5), ("F#5", 0.5), ("G#5", 0.5),
        ("C#5", 1.5), ("R", 0.5),
        ("C#5", 0.5), ("A#5", 0.5), ("G#5", 0.5), ("F#5", 0.5),
        ("B5", 0.5),  ("A#5", 0.5), ("G#5", 0.5), ("F#5", 0.5),
        ("E#5", 0.5), ("G#5", 0.5), ("C#6", 0.5), ("A#5", 0.5),
        ("F#5", 1.5), ("R", 0.5),
    ]
    t = 0.0
    for rep in range(3):
        add_seq(rh, 0, mel, t, vel=88 if rep != 1 else 96, legato=0.92)
        roots = ["F#2", "B2", "C#2", "F#2", "F#2", "B2", "C#2", "F#2"]
        for bar, r in enumerate(roots):
            bt = t + bar * 2.0
            ch = ["F#3", "A#3", "C#4"] if r == "F#2" else (["B3", "D#4", "F#4"] if r == "B2" else ["C#3", "E#3", "G#3"])
            add_note(lh, 1, r, bt, 0.5, vel=78, legato=0.8)
            add_chord(lh, 1, ch, bt + 0.5, 0.45, vel=68, legato=0.8)
            add_note(lh, 1, r, bt + 1.0, 0.5, vel=74, legato=0.8)
            add_chord(lh, 1, ch, bt + 1.5, 0.45, vel=66, legato=0.8)
        t += 16.0
    add_chord(rh, 0, ["F#4", "A#4", "C#5", "F#5"], t, 2.5, vel=84)
    add_note(lh, 1, "F#2", t, 2.5, vel=80)
    t += 2.5

    fn = "smetana-salon-polka-op7-no1.mid"
    write_smf(os.path.join(out_dir, fn),
              "B. Smetana - Salon Polka in F# Major, Op. 7 No. 1",
              "Public Domain (B. Smetana / CC0 MIDI encoding)",
              100.0, [rh, lh], time_sig=(2, 4))
    return fn, "B. Smetana - Salon Polka in F# Major, Op. 7 No. 1", estimate_duration_sec([(t, 100.0)])


# ============================================================================
# WOLFGANG AMADEUS MOZART (1756-1791) — MASTERWORKS DEMO PLAYLIST
# ============================================================================

def gen_mozart_eine_kleine(out_dir: str):
    """Eine kleine Nachtmusik, K. 525 — I. Allegro (String Ensemble in G Major)."""
    vln1 = init_voice(0, 48, "Violins I",      volume=104, pan=48, reverb=50)
    vln2 = init_voice(1, 48, "Violins II",     volume=94,  pan=76, reverb=50)
    bass = init_voice(2, 43, "Cellos & Bass",  volume=98,  pan=66, reverb=46)

    opening = [
        ("G4", 1.0), ("R", 0.5), ("D4", 0.5), ("G4", 1.0), ("R", 0.5), ("D4", 0.5),
        ("G4", 0.5), ("D4", 0.5), ("G4", 0.5), ("B4", 0.5), ("D5", 1.5), ("R", 0.5),
        ("C5", 1.0), ("R", 0.5), ("A4", 0.5), ("C5", 1.0), ("R", 0.5), ("A4", 0.5),
        ("C5", 0.5), ("A4", 0.5), ("F#4", 0.5), ("A4", 0.5), ("D4", 1.5), ("R", 0.5),
        ("G4", 0.5), ("G4", 0.5), ("G4", 0.5), ("B4", 0.5), ("A4", 0.5), ("G4", 0.5), ("F#4", 0.5), ("G4", 0.5),
        ("A4", 0.5), ("A4", 0.5), ("A4", 0.5), ("C5", 0.5), ("B4", 0.5), ("A4", 0.5), ("G4", 0.5), ("A4", 0.5),
        ("B4", 0.5), ("C5", 0.5), ("D5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 0.5), ("B4", 0.5), ("A4", 0.5),
        ("G4", 1.5), ("F#4", 0.5), ("G4", 1.5), ("R", 0.5),
    ]
    t = 0.0
    for rep in range(3):
        add_seq(vln1, 0, opening, t, vel=100 if rep != 1 else 88, legato=0.86)
        add_seq(vln2, 1, [(n(p) - 12 if n(p) > 0 and i < 20 else p, d, 84)
                          for i, (p, d) in enumerate(opening)], t, vel=84, legato=0.84)
        for bar in range(8):
            bt = t + bar * 4.0
            bn = ["G2", "G2", "D2", "D2", "G2", "D2", "C2", "G2"][bar]
            for k in range(4):
                add_note(bass, 2, bn, bt + k * 1.0, 0.65, vel=90, legato=0.78)
        t += 32.0

    fn = "mozart-eine-kleine-nachtmusik-k525.mid"
    write_smf(os.path.join(out_dir, fn),
              "W.A. Mozart - Eine kleine Nachtmusik, K. 525 (Allegro)",
              "Public Domain (W.A. Mozart / CC0 MIDI encoding)",
              136.0, [vln1, vln2, bass], time_sig=(4, 4))
    return fn, "W.A. Mozart - Eine kleine Nachtmusik, K. 525 (Allegro)", estimate_duration_sec([(t, 136.0)])


def gen_mozart_turkish_march(out_dir: str):
    """Piano Sonata No. 11, K. 331 — III. Rondo Alla Turca (Turkish March)."""
    rh = init_voice(0, 0, "Piano Right Hand", volume=104, pan=58, reverb=46)
    lh = init_voice(1, 0, "Piano Left Hand",  volume=94,  pan=70, reverb=46)

    a_mel = [
        ("B4", 0.25), ("A4", 0.25), ("G#4", 0.25), ("A4", 0.25),
        ("C5", 1.0),
        ("D5", 0.25), ("C5", 0.25), ("B4", 0.25), ("C5", 0.25),
        ("E5", 1.0),
        ("F5", 0.25), ("E5", 0.25), ("D#5", 0.25), ("E5", 0.25),
        ("B5", 0.25), ("A5", 0.25), ("G#5", 0.25), ("A5", 0.25),
        ("B5", 0.25), ("A5", 0.25), ("G#5", 0.25), ("A5", 0.25),
        ("C6", 1.0), ("A5", 0.5), ("C6", 0.5),
        ("B5", 0.5), ("A5", 0.5), ("G5", 0.5), ("A5", 0.5),
        ("B5", 0.5), ("A5", 0.5), ("G5", 0.5), ("A5", 0.5),
        ("B5", 0.5), ("A5", 0.5), ("G5", 0.5), ("F#5", 0.5),
        ("E5", 1.0),
    ]
    b_mel = [
        (["A4", "A5"], 0.5), (["B4", "B5"], 0.5), (["C#5", "C#6"], 0.5), (["C#5", "C#6"], 0.5),
        (["C#5", "C#6"], 0.25), ("D6", 0.25), ("C#6", 0.25), ("B5", 0.25), ("A5", 0.5), ("G#5", 0.5),
        ("F#5", 0.5), ("G#5", 0.5), ("A5", 0.5), ("B5", 0.5),
        ("G#5", 0.5), ("E5", 0.5), ("E5", 1.0),
        (["A4", "A5"], 0.5), (["B4", "B5"], 0.5), (["C#5", "C#6"], 0.5), (["C#5", "C#6"], 0.5),
        (["C#5", "C#6"], 0.25), ("D6", 0.25), ("C#6", 0.25), ("B5", 0.25), ("A5", 0.5), ("G#5", 0.5),
        ("F#5", 0.5), ("B5", 0.5), ("G#5", 0.5), ("E5", 0.5),
        (["A4", "C#5", "A5"], 1.5), ("R", 0.5),
    ]
    t = 0.0
    for sec in range(2):
        # A section twice
        for _ in range(2):
            bt = t
            end_t = add_seq(rh, 0, a_mel, bt, vel=94, legato=0.82)
            n_bars = int((end_t - bt) / 2.0)
            for bar in range(n_bars):
                add_note(lh, 1, "A2" if bar % 2 == 0 else "E2", bt + bar * 2.0 + 0.5, 0.45, vel=82, legato=0.75)
                add_chord(lh, 1, ["A3", "C4", "E4"] if bar % 2 == 0 else ["E3", "G#3", "B3"],
                          bt + bar * 2.0 + 1.0, 0.45, vel=76, legato=0.75)
            t = end_t + 1.0
        # B section (A Major janissary chorus)
        bt = t
        end_t = add_seq(rh, 0, b_mel, bt, vel=104, legato=0.84)
        for bar in range(8):
            r = "A2" if bar in (0, 1, 4, 5, 7) else ("D2" if bar in (2, 6) else "E2")
            add_note(lh, 1, r, bt + bar * 2.0, 0.45, vel=96, legato=0.75)
            add_chord(lh, 1, ["A3", "C#4", "E4"] if r == "A2" else ["E3", "G#3", "B3"],
                      bt + bar * 2.0 + 0.5, 0.45, vel=88, legato=0.75)
            add_note(lh, 1, "E2" if r == "A2" else r, bt + bar * 2.0 + 1.0, 0.45, vel=90, legato=0.75)
            add_chord(lh, 1, ["A3", "C#4", "E4"] if r == "A2" else ["E3", "G#3", "B3"],
                      bt + bar * 2.0 + 1.5, 0.45, vel=84, legato=0.75)
        t = end_t

    fn = "mozart-rondo-alla-turca-k331.mid"
    write_smf(os.path.join(out_dir, fn),
              "W.A. Mozart - Rondo Alla Turca (Turkish March), K. 331",
              "Public Domain (W.A. Mozart / CC0 MIDI encoding)",
              124.0, [rh, lh], time_sig=(2, 4))
    return fn, "W.A. Mozart - Rondo Alla Turca (Turkish March), K. 331", estimate_duration_sec([(t, 124.0)])


def gen_mozart_symphony_40(out_dir: str):
    """Symphony No. 40 in G Minor, K. 550 — I. Molto allegro."""
    vln1  = init_voice(0, 48, "Violins I",      volume=104, pan=48, reverb=52)
    viola = init_voice(1, 48, "Violas",         volume=86,  pan=72, reverb=50)
    winds = init_voice(2, 68, "Oboes & Horns",  volume=92,  pan=62, reverb=52)
    bass  = init_voice(3, 43, "Cellos & Bass",  volume=98,  pan=68, reverb=46)

    theme = [
        ("Eb5", 0.5), ("D5", 0.5), ("D5", 1.0),
        ("Eb5", 0.5), ("D5", 0.5), ("D5", 1.0),
        ("Eb5", 0.5), ("D5", 0.5), ("D5", 1.0), ("Bb5", 1.0),
        ("Bb5", 0.5), ("A5", 0.5), ("G5", 0.5), ("F#5", 0.5), ("G5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 0.5),
        ("D5", 0.5), ("C5", 0.5), ("C5", 1.0),
        ("D5", 0.5), ("C5", 0.5), ("C5", 1.0),
        ("D5", 0.5), ("C5", 0.5), ("C5", 1.0), ("A5", 1.0),
        ("A5", 0.5), ("G5", 0.5), ("F#5", 0.5), ("E5", 0.5), ("D5", 1.0), ("G4", 1.0),
    ]
    t = 0.0
    for rep in range(3):
        add_seq(vln1, 0, theme, t, vel=98 if rep != 1 else 108, legato=0.90)
        if rep >= 1:
            add_seq(winds, 2, [(p, d, 84) for p, d in theme], t, vel=84, legato=0.90)
        for bar in range(8):
            bt = t + bar * 4.0
            bn = ["G2", "G2", "G2", "C3", "D2", "D2", "D2", "G2"][bar]
            add_note(bass, 3, bn, bt, 3.6, vel=90)
            for k in range(8):
                add_note(viola, 1, "G3" if k % 2 == 0 else "Bb3", bt + k * 0.5, 0.45, vel=68, legato=0.85)
        t += 32.0

    fn = "mozart-symphony-40-gm-k550.mid"
    write_smf(os.path.join(out_dir, fn),
              "W.A. Mozart - Symphony No. 40 in G Minor, K. 550 (Molto allegro)",
              "Public Domain (W.A. Mozart / CC0 MIDI encoding)",
              144.0, [vln1, viola, winds, bass], time_sig=(4, 4))
    return fn, "W.A. Mozart - Symphony No. 40 in G Minor, K. 550 (Molto allegro)", estimate_duration_sec([(t, 144.0)])


def gen_mozart_sonata_k545(out_dir: str):
    """Piano Sonata No. 16 in C Major, K. 545 — I. Allegro."""
    rh = init_voice(0, 0, "Piano Right Hand", volume=102, pan=56, reverb=50)
    lh = init_voice(1, 0, "Piano Left Hand",  volume=88,  pan=70, reverb=50)

    mel = [
        ("C5", 2.0), ("E5", 1.0), ("G5", 1.0),
        ("B4", 1.5), ("C5", 0.25), ("D5", 0.25), ("C5", 1.0), ("R", 1.0),
        ("A5", 2.0), ("G5", 1.0), ("C6", 1.0),
        ("G5", 1.0), ("F5", 0.5), ("E5", 0.5), ("E5", 1.0), ("R", 1.0),
        ("A5", 0.5), ("G5", 0.25), ("F5", 0.25), ("E5", 0.25), ("D5", 0.25), ("C5", 0.25), ("B4", 0.25), ("A4", 0.5), ("G4", 0.5), ("C5", 1.0),
        ("G5", 0.5), ("F5", 0.25), ("E5", 0.25), ("D5", 0.25), ("C5", 0.25), ("B4", 0.25), ("A4", 0.25), ("G4", 0.5), ("F4", 0.5), ("B4", 1.0),
        ("F5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 0.5), ("B4", 0.5), ("A4", 0.5), ("G4", 0.5), ("F4", 0.5),
        ("E4", 1.0), ("G4", 1.0), ("C5", 2.0),
    ]
    alberti = [
        ["C4", "G4", "E4", "G4"], ["B3", "G4", "D4", "G4"],
        ["C4", "A4", "F4", "A4"], ["C4", "G4", "E4", "G4"],
        ["F3", "C4", "A3", "C4"], ["G3", "D4", "B3", "D4"],
        ["G3", "F4", "B3", "F4"], ["C4", "G4", "E4", "G4"],
    ]
    t = 0.0
    for rep in range(3):
        add_seq(rh, 0, mel, t, vel=90, legato=0.92)
        for bar, pat in enumerate(alberti):
            bt = t + bar * 4.0
            for k in range(16):
                add_note(lh, 1, pat[k % 4], bt + k * 0.25, 0.24, vel=68 if k % 4 else 76, legato=0.92)
        t += 32.0

    fn = "mozart-sonata-facile-k545.mid"
    write_smf(os.path.join(out_dir, fn),
              "W.A. Mozart - Piano Sonata No. 16 in C Major, K. 545 (Allegro)",
              "Public Domain (W.A. Mozart / CC0 MIDI encoding)",
              126.0, [rh, lh], time_sig=(4, 4))
    return fn, "W.A. Mozart - Piano Sonata No. 16 in C Major, K. 545 (Allegro)", estimate_duration_sec([(t, 126.0)])


def gen_mozart_figaro(out_dir: str):
    """The Marriage of Figaro, K. 492 — Overture (Presto in D Major)."""
    strings = init_voice(0, 48, "Strings",    volume=104, pan=56, reverb=48)
    winds   = init_voice(1, 68, "Woodwinds",  volume=94,  pan=68, reverb=48)
    horns   = init_voice(2, 60, "Horns",      volume=96,  pan=82, reverb=48)
    bass    = init_voice(3, 43, "Basses",     volume=100, pan=64, reverb=44)

    whirl = [
        "D4", "C#4", "D4", "E4", "F#4", "G4", "A4", "B4",
        "A4", "G4", "F#4", "E4", "D4", "E4", "F#4", "D4",
        "A4", "G#4", "A4", "B4", "C#5", "D5", "E5", "F#5",
        "E5", "D5", "C#5", "B4", "A4", "B4", "C#5", "A4",
    ]
    t = 0.0
    for rep in range(4):
        bt = t + rep * 16.0
        vel = 78 if rep == 0 else 104
        for i, p in enumerate(whirl):
            add_note(strings, 0, p, bt + i * 0.5, 0.45, vel=vel, legato=0.88)
        if rep >= 1:
            for bar in range(4):
                add_chord(horns, 2, ["D3", "A3", "D4"] if bar % 2 == 0 else ["A2", "E3", "A3"],
                          bt + bar * 4.0, 1.5, vel=100)
                add_chord(winds, 1, ["F#5", "A5"] if bar % 2 == 0 else ["E5", "G5"],
                          bt + bar * 4.0 + 2.0, 1.5, vel=94)
        for bar in range(4):
            add_note(bass, 3, "D2" if bar % 2 == 0 else "A1", bt + bar * 4.0, 3.6, vel=vel)
    t += 64.0
    add_chord(strings, 0, ["D4", "F#4", "A4", "D5"], t, 3.5, vel=112)
    add_chord(horns, 2, ["D3", "A3", "D4"], t, 3.5, vel=110)
    add_note(bass, 3, "D2", t, 3.5, vel=110)
    t += 4.0

    fn = "mozart-marriage-of-figaro-k492.mid"
    write_smf(os.path.join(out_dir, fn),
              "W.A. Mozart - The Marriage of Figaro, K. 492 (Overture)",
              "Public Domain (W.A. Mozart / CC0 MIDI encoding)",
              156.0, [strings, winds, horns, bass], time_sig=(2, 2))
    return fn, "W.A. Mozart - The Marriage of Figaro, K. 492 (Overture)", estimate_duration_sec([(t, 156.0)])


def gen_mozart_clarinet_adagio(out_dir: str):
    """Clarinet Concerto in A Major, K. 622 — II. Adagio."""
    clari   = init_voice(0, 71, "Solo Clarinet",  volume=106, pan=58, reverb=60)
    strings = init_voice(1, 48, "Warm Strings",   volume=86,  pan=68, reverb=62)
    bass    = init_voice(2, 43, "Cellos",         volume=84,  pan=72, reverb=54)

    mel = [
        ("F#4", 1.5), ("A4", 0.5), ("D5", 1.0),
        ("C#5", 1.0), ("B4", 0.5), ("A4", 0.5), ("G4", 1.0),
        ("F#4", 1.5), ("E4", 0.5), ("D4", 1.0),
        ("E4", 2.0), ("R", 1.0),
        ("A4", 1.5), ("B4", 0.5), ("C#5", 1.0),
        ("D5", 1.5), ("E5", 0.5), ("F#5", 1.0),
        ("E5", 1.0), ("D5", 0.5), ("C#5", 0.5), ("B4", 1.0),
        ("A4", 2.5), ("R", 0.5),
        ("D5", 1.5), ("C#5", 0.5), ("B4", 1.0),
        ("A4", 1.5), ("G4", 0.5), ("F#4", 1.0),
        ("G4", 1.0), ("F#4", 0.5), ("E4", 0.5), ("A4", 1.0),
        ("D4", 3.0),
    ]
    chords = [
        ("D2", ["D3", "F#3", "A3"]), ("G2", ["G3", "B3", "D4"]),
        ("D2", ["D3", "F#3", "A3"]), ("A2", ["A3", "C#4", "E4"]),
        ("A2", ["A3", "C#4", "E4"]), ("D2", ["D3", "F#3", "A3"]),
        ("E2", ["E3", "G#3", "B3"]), ("A2", ["A3", "C#4", "E4"]),
        ("G2", ["G3", "B3", "D4"]),  ("D2", ["D3", "F#3", "A3"]),
        ("A2", ["A3", "C#4", "E4"]), ("D2", ["D3", "F#3", "A3"]),
    ]
    t = 0.0
    for rep in range(2):
        add_seq(clari, 0, mel, t, vel=84 if rep == 0 else 92, legato=0.98)
        for bar, (bn, ch) in enumerate(chords):
            bt = t + bar * 3.0
            add_note(bass, 2, bn, bt, 2.9, vel=72)
            add_chord(strings, 1, ch, bt, 2.9, vel=66, legato=0.98)
        t += 36.0

    fn = "mozart-clarinet-concerto-adagio-k622.mid"
    write_smf(os.path.join(out_dir, fn),
              "W.A. Mozart - Clarinet Concerto in A Major, K. 622 (Adagio)",
              "Public Domain (W.A. Mozart / CC0 MIDI encoding)",
              66.0, [clari, strings, bass], time_sig=(3, 4))
    return fn, "W.A. Mozart - Clarinet Concerto in A Major, K. 622 (Adagio)", estimate_duration_sec([(t, 66.0)])


def gen_mozart_piano_concerto_21(out_dir: str):
    """Piano Concerto No. 21 in C Major, K. 467 — II. Andante (Elvira Madigan)."""
    piano   = init_voice(0, 0,  "Solo Piano",    volume=104, pan=56, reverb=58)
    strings = init_voice(1, 49, "Slow Strings",  volume=84,  pan=68, reverb=62)
    bass    = init_voice(2, 43, "Pizz/Cellos",   volume=84,  pan=72, reverb=54)

    mel = [
        ("C5", 1.0), ("F5", 1.0), ("A5", 2.0),
        ("G5", 0.5), ("F5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 2.0),
        ("Bb4", 1.0), ("D5", 1.0), ("G5", 2.0),
        ("F5", 0.5), ("E5", 0.5), ("D5", 0.5), ("C5", 0.5), ("A4", 2.0),
        ("C5", 1.0), ("A5", 1.5), ("G5", 0.5), ("F5", 1.0),
        ("E5", 1.0), ("D5", 1.0), ("C5", 2.0),
        ("Bb4", 1.0), ("C5", 1.0), ("D5", 1.0), ("E5", 1.0),
        ("F5", 3.5), ("R", 0.5),
    ]
    chords = [
        ("F2", ["F3", "A3", "C4"]),  ("C2", ["C3", "E3", "G3"]),
        ("G2", ["G3", "Bb3", "D4"]), ("F2", ["F3", "A3", "C4"]),
        ("F2", ["F3", "A3", "C4"]),  ("C2", ["C3", "E3", "G3"]),
        ("Bb1", ["Bb2", "D3", "F3"]),("F2", ["F3", "A3", "C4"]),
    ]
    t = 0.0
    for rep in range(2):
        add_seq(piano, 0, mel, t, vel=86 if rep == 0 else 94, legato=0.96)
        for bar, (bn, ch) in enumerate(chords):
            bt = t + bar * 4.0
            add_note(bass, 2, bn, bt, 3.8, vel=72)
            # Signature gently pulsing triplet accompaniment
            for k in range(12):
                add_note(strings, 1, ch[k % 3], bt + k * (4.0 / 12.0), 0.30, vel=58 + (k % 3 == 0) * 6, legato=0.92)
        t += 32.0

    fn = "mozart-piano-concerto-21-andante-k467.mid"
    write_smf(os.path.join(out_dir, fn),
              "W.A. Mozart - Piano Concerto No. 21, K. 467 (Andante)",
              "Public Domain (W.A. Mozart / CC0 MIDI encoding)",
              70.0, [piano, strings, bass], time_sig=(4, 4))
    return fn, "W.A. Mozart - Piano Concerto No. 21, K. 467 (Andante)", estimate_duration_sec([(t, 70.0)])


def gen_mozart_lacrimosa(out_dir: str):
    """Requiem in D Minor, K. 626 — Lacrimosa (Choir & Strings in 12/8)."""
    choir   = init_voice(0, 52, "Choir Aahs",     volume=102, pan=64, reverb=68)
    strings = init_voice(1, 48, "Strings",        volume=96,  pan=52, reverb=62)
    bass    = init_voice(2, 43, "Cellos & Bass",  volume=96,  pan=74, reverb=56)

    # Solemn 12/8 = 4 dotted-quarter beats per bar; weeping rising chromatic sigh
    prog = [
        ("D2", ["D3", "F3", "A3"],  "A4", "F4"),
        ("Bb1",["Bb2", "D3", "F3"], "Bb4","F4"),
        ("A1", ["A2", "C#3", "E3"], "A4", "E4"),
        ("D2", ["D3", "F3", "A3"],  "D5", "A4"),
        ("G2", ["G3", "Bb3", "D4"], "E5", "Bb4"),
        ("A2", ["A3", "C#4", "E4"], "F5", "C#5"),
        ("Bb2",["Bb3", "D4", "F4"], "G5", "D5"),
        ("A2", ["A3", "C#4", "E4"], "A5", "E5"),
        ("D2", ["D3", "F3", "A3"],  "F5", "D5"),
        ("G2", ["G3", "Bb3", "D4"], "E5", "C#5"),
        ("A2", ["A3", "C#4", "E4"], "E5", "C#5"),
        ("D2", ["D3", "F#3", "A3"], "D5", "A4"),
    ]
    t = 0.0
    for rep in range(2):
        for bar, (bn, ch, sop, alt) in enumerate(prog):
            bt = t + bar * 4.0
            vel = 74 + bar * 3 if bar < 8 else 96 - (bar - 8) * 6
            add_note(bass, 2, bn, bt, 3.8, vel=vel)
            # Weeping 12/8 string ostinato (rest - sigh - sigh)
            for k in range(4):
                add_chord(strings, 1, ch, bt + k * 1.0 + 0.33, 0.62, vel=vel - 8, legato=0.92)
            # Expressive choir entrance
            add_note(choir, 0, sop, bt, 3.8, vel=vel, legato=0.98)
            add_note(choir, 0, alt, bt, 3.8, vel=vel - 6, legato=0.98)
        t += 48.0

    fn = "mozart-requiem-lacrimosa-k626.mid"
    write_smf(os.path.join(out_dir, fn),
              "W.A. Mozart - Requiem in D Minor, K. 626 (Lacrimosa)",
              "Public Domain (W.A. Mozart / CC0 MIDI encoding)",
              58.0, [choir, strings, bass], time_sig=(12, 8))
    return fn, "W.A. Mozart - Requiem in D Minor, K. 626 (Lacrimosa)", estimate_duration_sec([(t, 58.0)])


def write_m3u(path: str, entries):
    with open(path, "w", encoding="utf-8") as f:
        f.write("#EXTM3U\n")
        for fn, title, dur in entries:
            f.write(f"#EXTINF:{dur},{title}\n")
            f.write(f"{fn}\n")


def main():
    out_dir = os.path.dirname(os.path.abspath(__file__))

    smetana_entries = [
        gen_smetana_moldau(out_dir),
        gen_smetana_vysehrad(out_dir),
        gen_smetana_bartered_bride_overture(out_dir),
        gen_smetana_polka(out_dir),
        gen_smetana_furiant(out_dir),
        gen_smetana_comedians(out_dir),
        gen_smetana_salon_polka(out_dir),
    ]
    write_m3u(os.path.join(out_dir, "smetana-masterworks.m3u"), smetana_entries)
    print(f"Generated {len(smetana_entries)} Smetana MIDI tracks + smetana-masterworks.m3u")

    mozart_entries = [
        gen_mozart_eine_kleine(out_dir),
        gen_mozart_turkish_march(out_dir),
        gen_mozart_symphony_40(out_dir),
        gen_mozart_sonata_k545(out_dir),
        gen_mozart_figaro(out_dir),
        gen_mozart_clarinet_adagio(out_dir),
        gen_mozart_piano_concerto_21(out_dir),
        gen_mozart_lacrimosa(out_dir),
    ]
    write_m3u(os.path.join(out_dir, "mozart-masterworks.m3u"), mozart_entries)
    print(f"Generated {len(mozart_entries)} Mozart MIDI tracks + mozart-masterworks.m3u")


if __name__ == "__main__":
    main()
