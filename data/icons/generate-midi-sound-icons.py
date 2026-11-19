#!/usr/bin/env python3
"""Draw the MIDI and sound icons as CDE symbolic XPM, pixel by pixel.

Every icon is drawn on a character grid, one character per pixel, with the
symbolic CDE icon colors. Larger color areas are dithered and shapes carry a
light edge at the top left and a dark one at the bottom right, as the stock
CDE icons do.

Usage: generate-midi-sound-icons.py <outdir>\nwrites Dtmidi, Fpsound and Fpmidi as .t.pm (16), .m.pm (32) and .l.pm (48),\nthe copies ck-sound.{m,l}.pm and ck-midi.{m,l}.pm, and a preview sheet.png\n(the preview needs Pillow).
"""
import os, sys

# character -> (symbolic name, mono, color). A color is written with 6 or 12
# hexadecimal digits; X accepts 3, 6, 9 or 12 and rejects any other count.
PALETTE = [
    (' ', 'none',              'none',  'none'),
    ('$', 'topShadowColor',    'white', '#bdbdbdbdbdbd'),
    ('*', 'bottomShadowColor', 'black', '#636363636363'),
    ('.', 'iconColor1',        'black', 'black'),
    (',', 'iconColor2',        'white', 'white'),
    ('R', 'iconColor3',        'black', '#d42c2c'),
    ('G', 'iconColor4',        'white', '#26b856'),
    ('B', 'iconColor5',        'black', '#2868d8'),
    ('Y', 'iconColor6',        'white', '#f0c420'),
    ('C', 'iconColor7',        'white', '#2ac4d4'),
    ('<', 'iconGray1',         'white', '#dededededede'),
    ('>', 'iconGray2',         'white', '#bdbdbdbdbdbd'),
    ('D', 'iconGray4',         'white', '#949494949494'),
    ('H', 'iconGray6',         'black', '#636363636363'),
    ('J', 'iconGray7',         'black', '#424242424242'),
]
NONE, TOP, BOT, BLACK, WHITE = ' ', '$', '*', '.', ','
RED, GREEN, BLUE, YELLOW, CYAN = 'R', 'G', 'B', 'Y', 'C'
G1, G2, G4, G6, G7 = '<', '>', 'D', 'H', 'J'


class Canvas:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = [[NONE] * w for _ in range(h)]

    def set(self, x, y, c):
        if 0 <= x < self.w and 0 <= y < self.h and c is not None:
            self.px[y][x] = c

    def get(self, x, y):
        return self.px[y][x] if 0 <= x < self.w and 0 <= y < self.h else NONE

    def hline(self, x0, x1, y, c):
        for x in range(x0, x1 + 1):
            self.set(x, y, c)

    def vline(self, x, y0, y1, c):
        for y in range(y0, y1 + 1):
            self.set(x, y, c)

    def rect(self, x0, y0, x1, y1, c):
        for y in range(y0, y1 + 1):
            self.hline(x0, x1, y, c)

    def dither(self, x0, y0, x1, y1, a, b):
        """A one-pixel checkerboard of two colors."""
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                self.set(x, y, a if (x + y) % 2 == 0 else b)

    def frame(self, x0, y0, x1, y1, c):
        self.hline(x0, x1, y0, c); self.hline(x0, x1, y1, c)
        self.vline(x0, y0, y1, c); self.vline(x1, y0, y1, c)

    def rows(self, x, y, lines, key):
        """Stamp a small picture given as text rows; `key` maps its characters
        to colors, a blank leaves the pixel as it is."""
        for dy, line in enumerate(lines):
            for dx, ch in enumerate(line):
                if ch != ' ':
                    self.set(x + dx, y + dy, key[ch])

    def text(self):
        return [''.join(r) for r in self.px]


# ------------------------------------------------------------------ motifs

def head(c, x, y, w, h, fill, light, dark):
    """A note head: a slanted oval, lit from the top left."""
    for dy in range(h):
        for dx in range(w):
            # cut the top-left and bottom-right corners for the slant
            if (dy == 0 and dx == 0) or (dy == h - 1 and dx == w - 1):
                continue
            if w >= 5 and ((dy == 0 and dx == 1) or (dy == h - 1 and dx == w - 2)):
                continue
            col = fill
            if dy == h - 1 or dx == w - 1:
                col = dark
            c.set(x + dx, y + dy, col)
    if light:
        c.set(x + (2 if w >= 5 else 1), y + (1 if h >= 3 else 0), light)


def beamed_note(c, x, y, size, fill, light, dark):
    """Two beamed eighth notes. (x, y) is the top left of the motif."""
    if size == 't':
        # 9 wide, 7 high
        c.rows(x, y, ["   ffffff",
                      "  fffffdd",
                      "  f    f ",
                      "  f    f ",
                      "  f  fff ",
                      "fff  fdd ",
                      "fdd      "], {'f': fill, 'd': dark})
        return
    sw = 2 if size == 'm' else 3              # stem width
    hw, hh = (5, 4) if size == 'm' else (7, 5)
    gap = 9 if size == 'm' else 13            # between the stems
    rise = 2 if size == 'm' else 3            # the beam climbs to the right
    stem = 10 if size == 'm' else 15
    beam = 3 if size == 'm' else 4
    x1 = x + hw - sw                          # left stem
    x2 = x1 + gap
    # beam: a slanted bar from the left stem top to the right stem top
    for i in range(gap + sw):
        top = y + rise - (i * rise) // (gap + sw - 1)
        for t in range(beam):
            c.set(x1 + i, top + t, dark if t == beam - 1 else fill)
        if light:
            c.set(x1 + i, top, light)                 # the lit upper edge of the beam
    # stems, with a dark right edge
    for (sx, top) in ((x1, y + rise), (x2, y)):
        for yy in range(top + beam, top + stem):
            for t in range(sw):
                c.set(sx + t, yy, dark if t == sw - 1 else fill)
    head(c, x, y + rise + stem - hh + 1, hw, hh, fill, light, dark)
    head(c, x2 - hw + sw, y + stem - hh + 1, hw, hh, fill, light, dark)


def single_note(c, x, y, size, fill, light, dark):
    """One eighth note with its flag."""
    if size == 't':
        c.rows(x, y, ["  ff ",
                      "  fdf",
                      "  f f",
                      "  f  ",
                      "fff  ",
                      "fdd  "], {'f': fill, 'd': dark})
        return
    sw = 2 if size == 'm' else 3
    hw, hh = (5, 4) if size == 'm' else (7, 5)
    stem = 10 if size == 'm' else 15
    sx = x + hw - sw
    for yy in range(y, y + stem):
        for t in range(sw):
            c.set(sx + t, yy, dark if t == sw - 1 else fill)
    # the flag: a curve falling away to the right
    flag = [(0, 0), (1, 1), (2, 2), (3, 3), (3, 4), (2, 5)] if size == 'm' else \
           [(0, 0), (1, 1), (2, 2), (3, 3), (4, 4), (5, 5), (5, 6), (5, 7), (4, 8)]
    for (dx, dy) in flag:
        for t in range(2 if size == 'm' else 3):
            c.set(sx + sw + dx, y + dy + t, dark if t else fill)
    head(c, x, y + stem - hh + 1, hw, hh, fill, light, dark)


def keyboard(c, x, y, key_w, keys, h, black_h, pattern, lip=True):
    """Piano keys seen from above: white keys with a shaded front lip, black
    keys between those listed in `pattern` (index of the gap after key i).
    Draws its own black frame; (x, y) is the frame's top left."""
    inner_w = keys * key_w + (keys - 1)
    c.frame(x, y, x + inner_w + 1, y + h + 1, BLACK)
    c.rect(x + 1, y + 1, x + inner_w, y + h, WHITE)
    for i in range(1, keys):
        gx = x + i * (key_w + 1)
        c.vline(gx, y + 1, y + h, G4)
    if lip and h >= 6:
        c.hline(x + 1, x + inner_w, y + h, G1)          # the front edge of the keys
        for i in range(1, keys):
            c.set(x + i * (key_w + 1), y + h, G4)
    bw = 3 if key_w >= 3 else 1
    for i in pattern:
        gx = x + (i + 1) * (key_w + 1)
        for dx in range(-(bw // 2), bw // 2 + 1):
            c.vline(gx + dx, y + 1, y + black_h, BLACK)
        if bw == 3:
            c.vline(gx - 1, y + 1, y + black_h - 1, G7)  # a glint on the black key's left
            c.vline(gx, y + black_h + 1, y + h, G4)


def _mix(c, x, y, a, b):
    """A half tone: the checkerboard of two colors."""
    c.set(x, y, a if (x + y) % 2 == 0 else b)


def speaker(c, x, cy, size):
    """A loudspeaker horn seen from the side and a little from the front.
    It is a round body, lit from the upper left: a bright streak runs along
    the top of the cone, and it turns through dithered half tones into shade
    underneath. The mouth is an ellipse with a brass lip; inside, the far
    wall of the horn is in shadow at the top and catches the light at the
    bottom, and the hollow ends in a dark centre.
    (x, cy) is the left edge and the centre line."""
    import math
    if size == 't':
        # too small for an ellipse: a cone with a lit top, a shaded underside
        # and a rim line
        c.rows(x, cy - 4, ["    k ",
                           "   wk ",
                           "  wyk ",
                           " gyyk ",
                           "ghyyk ",
                           " jydk ",
                           "  hdk ",
                           "   jk ",
                           "    k "], {'k': BLACK, 'w': WHITE, 'y': YELLOW, 'g': G1,
                                        'h': G4, 'j': G7, 'd': G6})
        return
    box_w, h0, cone, ry, rx = {'m': (2, 2, 5, 8, 4), 'l': (4, 3, 8, 12, 6)}[size]

    # the magnet: a short cylinder, lit on top, its far end in shade
    for dy in range(-h0, h0 + 1):
        t = (dy + h0) / (2.0 * h0)
        col = G1 if t < 0.2 else G4 if t < 0.6 else G6
        c.hline(x, x + box_w - 1, cy + dy, col)
    c.hline(x, x + box_w - 1, cy + h0 + 1, BLACK)
    c.hline(x, x + box_w - 1, cy - h0 - 1, BLACK)
    c.vline(x - 1, cy - h0, cy + h0, BLACK)

    # the cone, from the magnet to the middle of the mouth
    ex = x + box_w + cone + rx // 2
    span = ex - (x + box_w)
    for i in range(span):
        half = h0 + 1 + int(round(i * (ry - 2 - h0) / float(span - 1)))
        cx = x + box_w + i
        for dy in range(-half, half + 1):
            t = (dy + half) / (2.0 * half)
            py = cy + dy
            if abs(dy) == half:
                c.set(cx, py, BLACK)                         # outline
            elif t < 0.16:
                c.set(cx, py, YELLOW)
            elif t < 0.30:
                c.set(cx, py, WHITE)                         # the bright streak
            elif t < 0.40:
                _mix(c, cx, py, WHITE, YELLOW)
            elif t < 0.60:
                c.set(cx, py, YELLOW)
            elif t < 0.74:
                _mix(c, cx, py, YELLOW, G4)
            elif t < 0.88:
                _mix(c, cx, py, YELLOW, G6)
            else:
                _mix(c, cx, py, G6, G7)

    # the mouth
    lx, ly = -0.6, -0.8                                      # towards the light
    for dx in range(-rx, rx + 1):
        for dy in range(-ry, ry + 1):
            u, v = dx / float(rx), dy / float(ry)
            r = math.sqrt(u * u + v * v)
            if r > 1.0:
                continue
            px, py = ex + dx, cy + dy
            facing = (u * lx + v * ly) / (r if r > 0 else 1.0)   # 1: this side of the lip looks at the light
            if r > 0.86:
                c.set(px, py, BLACK)                         # outline
            elif r > 0.60:
                # the brass lip, a rounded ring
                if facing > 0.55:
                    c.set(px, py, WHITE)
                elif facing > 0.15:
                    _mix(c, px, py, WHITE, YELLOW)
                elif facing > -0.35:
                    c.set(px, py, YELLOW)
                elif facing > -0.7:
                    _mix(c, px, py, YELLOW, G6)
                else:
                    _mix(c, px, py, G6, G7)
            elif r > 0.26:
                # the inside of the horn: its wall faces the other way
                if facing > 0.35:
                    _mix(c, px, py, G7, BLACK)               # under the lip, in shadow
                elif facing > -0.2:
                    _mix(c, px, py, G6, G7)
                elif facing > -0.6:
                    _mix(c, px, py, YELLOW, G6)
                else:
                    _mix(c, px, py, YELLOW, G4)              # lit from across
            else:
                c.set(px, py, BLACK)                         # the throat
    c.set(ex - 1, cy - 1, G4)                                # a glint on the cap in the throat


def tile(c, margin, a, b):
    """A raised control tile: light top and left edge, dark bottom and right
    edge, the field dithered from two colors."""
    lo, hi = margin, c.w - 1 - margin
    c.dither(lo + 1, lo + 1, hi - 1, hi - 1, a, b)
    c.hline(lo, hi - 1, lo, TOP)
    c.vline(lo, lo, hi, TOP)
    c.vline(hi, lo, hi, BOT)
    c.hline(lo + 1, hi, hi, BOT)


def sheet(c, right):
    """The CDE document sheet: gray, lit at the top and left, a black edge
    at the right and bottom, the columns right of it empty."""
    c.rect(0, 0, right, c.h - 1, G2)
    c.hline(0, right, 0, WHITE)
    c.vline(0, 0, c.h - 1, WHITE)
    c.vline(right, 1, c.h - 1, BLACK)
    c.hline(1, right, c.h - 1, BLACK)


def ground_shadow(c, x0, x1, y, rows):
    """A dithered shadow on the ground under a free-standing object."""
    for r in range(rows):
        for x in range(x0 + r, x1 + 1 + r):
            if (x + y + r) % 2 == 0 and c.get(x, y + r) == NONE:
                c.set(x, y + r, G6)


# ------------------------------------------------------------------- icons

def dtmidi(size):
    if size == 't':
        c = Canvas(16, 16)
        sheet(c, 11)
        beamed_note(c, 1, 2, 't', BLUE, None, BLACK)
        keyboard(c, 1, 10, 2, 3, 3, 2, [0, 1], lip=False)
        return c
    if size == 'm':
        c = Canvas(32, 32)
        sheet(c, 24)
        # a faint piano roll behind the notes
        for (x0, x1, y) in ((3, 6, 5), (9, 13, 8), (15, 21, 11), (4, 8, 14)):
            c.hline(x0, x1, y, G4)
        beamed_note(c, 5, 3, 'm', BLUE, CYAN, BLACK)
        keyboard(c, 2, 19, 3, 5, 8, 5, [0, 1, 3])
        c.hline(3, 22, 29, G4)          # the keyboard's shadow on the sheet
        return c
    c = Canvas(48, 48)
    sheet(c, 36)
    for (x0, x1, y) in ((4, 10, 7), (13, 21, 11), (24, 32, 15), (6, 13, 19), (20, 27, 23)):
        c.hline(x0, x1, y, G4)
        c.hline(x0, x1, y + 1, G4)
    beamed_note(c, 8, 5, 'l', BLUE, CYAN, BLACK)
    keyboard(c, 3, 29, 4, 6, 12, 7, [0, 1, 3, 4])
    c.hline(4, 34, 43, G4)
    c.hline(5, 34, 44, G4)
    return c


def fpsound(size):
    if size == 't':
        c = Canvas(16, 16)
        tile(c, 2, BLUE, G6)
        speaker(c, 3, 7, 't')
        single_note(c, 8, 4, 't', CYAN, None, BLACK)
        return c
    if size == 'm':
        c = Canvas(32, 32)
        tile(c, 4, BLUE, G6)
        speaker(c, 7, 13, 'm')
        single_note(c, 20, 6, 't', CYAN, None, BLACK)
        keyboard(c, 13, 18, 3, 3, 6, 4, [0, 1])
        return c
    c = Canvas(48, 48)
    tile(c, 6, BLUE, G6)
    speaker(c, 9, 20, 'l')
    single_note(c, 31, 9, 'm', CYAN, WHITE, BLACK)
    keyboard(c, 19, 27, 4, 4, 10, 6, [0, 1, 2])
    return c


def synth(c, x0, x1, top, panel_h, keys_h, key_w, keys, pattern, black_h, size):
    """A keyboard synthesizer seen a little from above: a dark panel with a
    display and lamps, the keys in front of it."""
    # the panel recedes: its top edge is a little shorter than its front
    for r in range(panel_h):
        inset = max(0, (2 if size != 't' else 1) - r)
        y = top + r
        c.hline(x0 + inset, x1 - inset, y, BLACK)
        for x in range(x0 + inset + 1, x1 - inset):
            c.set(x, y, G6 if (x + y) % 2 == 0 else G7)
        if r == 0:
            c.hline(x0 + inset + 1, x1 - inset - 1, y, G4)     # the lit back edge
    kx = x0
    keyboard(c, kx, top + panel_h - 1, key_w, keys, keys_h, black_h, pattern, lip=(size != 't'))
    return top + panel_h + keys_h + 1


def fpmidi(size):
    if size == 't':
        c = Canvas(16, 16)
        beamed_note(c, 4, 0, 't', YELLOW, None, BLACK)
        bottom = synth(c, 1, 14, 7, 3, 4, 2, 4, [0, 1, 2], 2, 't')
        c.set(3, 8, CYAN); c.set(4, 8, CYAN); c.set(11, 8, GREEN)
        ground_shadow(c, 2, 14, bottom, 1)
        return c
    if size == 'm':
        c = Canvas(32, 32)
        beamed_note(c, 12, 1, 'm', YELLOW, WHITE, BLACK)
        bottom = synth(c, 3, 27, 13, 6, 8, 3, 6, [0, 1, 3, 4], 5, 'm')
        # display and lamps on the panel
        c.frame(7, 15, 15, 17, BLACK)
        c.hline(8, 14, 16, CYAN)
        c.set(18, 16, GREEN); c.set(21, 16, RED)
        c.set(24, 16, G1); c.set(24, 15, G4)
        ground_shadow(c, 5, 28, bottom, 2)
        return c
    c = Canvas(48, 48)
    beamed_note(c, 18, 1, 'l', YELLOW, WHITE, BLACK)
    bottom = synth(c, 4, 40, 20, 9, 12, 4, 7, [0, 1, 3, 4, 5], 7, 'l')
    c.frame(10, 23, 23, 26, BLACK)
    c.rect(11, 24, 22, 25, CYAN)
    c.rect(27, 24, 28, 25, GREEN); c.rect(31, 24, 32, 25, RED)
    for kx in (35, 38):
        c.rect(kx, 24, kx + 1, 25, G1)
        c.set(kx + 1, 25, G4)
    ground_shadow(c, 7, 41, bottom, 3)
    return c


ICONS = {'Dtmidi': dtmidi, 'Fpsound': fpsound, 'Fpmidi': fpmidi}
SIZES = {'t': 16, 'm': 32, 'l': 48}


def xpm(canvas, identifier):
    lines = ['/* XPM */', 'static char * %s [] = {' % identifier,
             '"%d %d %d 1 0 0",' % (canvas.w, canvas.h, len(PALETTE))]
    for ch, sym, mono, color in PALETTE:
        if ch == ' ':
            lines.append('"  c none m none s none",')
        else:
            lines.append('"%s s %s m %s c %s",' % (ch, sym, mono, color))
    rows = canvas.text()
    for i, row in enumerate(rows):
        lines.append('"%s"%s' % (row, '};' if i == len(rows) - 1 else ','))
    return '\n'.join(lines) + '\n'


def preview(out, icons):
    from PIL import Image
    faces = [(0xc4, 0xb2, 0xa8), (0xae, 0xb2, 0xc3), (0x2b, 0x30, 0x38)]
    rgb = {}
    for ch, sym, mono, color in PALETTE:
        if color in ('none',):
            continue
        v = {'black': '#000000', 'white': '#ffffff'}.get(color, color)
        rgb[ch] = tuple(int(v[1 + 2 * i:3 + 2 * i], 16) for i in range(3))
    Z = 5
    names = list(icons)
    cell = 16 + 32 + 48 + 40
    sheet_img = Image.new('RGB', (len(faces) * cell * Z, len(names) * 60 * Z), (90, 90, 90))
    for fi, face in enumerate(faces):
        top = tuple(min(255, int(v * 1.3) + 25) for v in face)
        bot = tuple(int(v * 0.55) for v in face)
        for ni, name in enumerate(names):
            x = fi * cell + 6
            for size in 'tml':
                cv = icons[name][size]
                im = Image.new('RGB', (cv.w + 4, cv.h + 4), face)
                for yy, row in enumerate(cv.text()):
                    for xx, ch in enumerate(row):
                        if ch == ' ':
                            continue
                        col = top if ch == '$' else bot if ch == '*' else rgb[ch]
                        im.putpixel((xx + 2, yy + 2), col)
                im = im.resize((im.width * Z, im.height * Z), Image.NEAREST)
                sheet_img.paste(im, (x * Z, (ni * 60 + (56 - cv.h) // 2) * Z))
                x += cv.w + 10
    sheet_img.save(os.path.join(out, 'sheet.png'))


# The same pictures under other file names and C identifiers, for programs
# that carry their icon with them.
COPIES = [
    # (icon, size, file, identifier)
    ('Fpsound', 'm', 'ck-sound.m.pm', 'ck_sound_m_pm'),
    ('Fpsound', 'l', 'ck-sound.l.pm', 'ck_sound_l_pm'),
    ('Fpmidi',  'm', 'ck-midi.m.pm',  'ck_midi_m_pm'),
    ('Fpmidi',  'l', 'ck-midi.l.pm',  'ck_midi_l_pm'),
]


def main(out):
    os.makedirs(out, exist_ok=True)
    icons = {}
    for name, draw in ICONS.items():
        icons[name] = {}
        for size, px in SIZES.items():
            cv = draw(size)
            assert cv.w == px and cv.h == px
            icons[name][size] = cv
            with open(os.path.join(out, '%s.%s.pm' % (name, size)), 'w') as fh:
                fh.write(xpm(cv, '%s_%s' % (name, size)))
    for name, size, filename, identifier in COPIES:
        with open(os.path.join(out, filename), 'w') as fh:
            fh.write(xpm(icons[name][size], identifier))
    preview(out, icons)
    return icons


if __name__ == '__main__':
    main(sys.argv[1])
