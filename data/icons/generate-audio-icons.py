#!/usr/bin/env python3
"""Draw the Audio Player (Fpaudio / ck-audio) and large Audio File (Dtaudio.l)
CDE symbolic XPM icons, pixel by pixel.

Uses the exact CDE symbolic icon palette (6- or 12-hex-digit colors, top-left
highlight '$', bottom-right shadow '*', and checkerboard dithers) matching
generate-midi-sound-icons.py, generate-video-icons.py, and stock CDE icons.

Usage:
  python3 data/icons/generate-audio-icons.py <cde_icons_outdir> [ck_audio_icons_outdir]
"""
import os
import sys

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

SIZES = {'t': 16, 'm': 32, 'l': 48}


class Canvas:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = [[NONE] * w for _ in range(h)]

    def set(self, x, y, c):
        if 0 <= x < self.w and 0 <= y < self.h and c is not None:
            self.px[y][x] = c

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
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                self.set(x, y, a if (x + y) % 2 == 0 else b)

    def bevel(self, x0, y0, x1, y1, light, dark):
        self.hline(x0, x1 - 1, y0, light)
        self.vline(x0, y0, y1 - 1, light)
        self.hline(x0 + 1, x1, y1, dark)
        self.vline(x1, y0 + 1, y1, dark)

    def text(self):
        return [''.join(r) for r in self.px]


def fpaudio(size):
    c = Canvas(size, size)
    if size == 16:
        # Compact 16x16 hi-fi audio deck with green/yellow spectrum bars
        c.rect(1, 2, 14, 13, G4)
        c.bevel(1, 2, 14, 13, G1, BLACK)
        c.rect(3, 4, 12, 9, BLACK)
        heights = [3, 5, 4, 2, 5, 3]
        for i, h in enumerate(heights):
            x = 3 + i * 2
            if x > 12:
                break
            for dy in range(h):
                y = 9 - dy
                col = RED if dy >= 4 else (YELLOW if dy == 3 else GREEN)
                c.set(x, y, col)
        # Transport dots
        c.hline(3, 5, 11, G7)
        c.set(7, 11, GREEN)
        c.set(9, 11, YELLOW)
        c.set(11, 11, BLUE)
        return c

    if size == 32:
        # 32x32 Winamp-inspired CDE stereo deck
        c.rect(2, 3, 29, 28, G4)
        c.dither(3, 4, 28, 27, G2, G4)
        c.bevel(2, 3, 29, 28, WHITE, BLACK)
        c.bevel(3, 4, 28, 27, G1, G6)

        # Header accent bar (royal blue title strip)
        c.rect(4, 5, 27, 7, BLUE)
        c.hline(4, 27, 5, CYAN)
        c.hline(6, 16, 6, WHITE)
        c.set(25, 6, YELLOW)
        c.set(26, 6, YELLOW)

        # Sunken black LCD display with spectrum bars
        c.rect(5, 9, 26, 20, BLACK)
        c.bevel(4, 8, 27, 21, G6, G1)

        # 7 bright spectrum analyzer bars with peak dots
        heights = [5, 8, 10, 7, 9, 6, 4]
        for i, h in enumerate(heights):
            bx = 6 + i * 3
            for dy in range(h):
                y = 19 - dy
                col = RED if dy >= 8 else (YELLOW if dy >= 6 else GREEN)
                c.hline(bx, bx + 1, y, col)
            peak_y = max(10, 19 - h - 1)
            c.hline(bx, bx + 1, peak_y, WHITE)

        # Transport buttons along bottom
        btn_cols = [G2, GREEN, YELLOW, RED, G2]
        for i, bc in enumerate(btn_cols):
            bx0 = 5 + i * 4
            c.rect(bx0, 23, bx0 + 2, 25, G2)
            c.bevel(bx0, 23, bx0 + 2, 25, WHITE, G7)
            c.set(bx0 + 1, 24, bc)
        # Volume slider accent on right
        c.hline(25, 27, 24, G7)
        c.set(26, 23, CYAN)
        c.set(26, 24, CYAN)
        c.set(26, 25, CYAN)
        return c

    # 48x48 hi-fi stereo deck with title strip, LCD spectrum, EQ sliders & transport
    c.rect(3, 4, 44, 43, G4)
    c.dither(4, 5, 43, 42, G2, G4)
    c.bevel(3, 4, 44, 43, WHITE, BLACK)
    c.bevel(4, 5, 43, 42, G1, G6)

    # Classic top deck title strip
    c.rect(6, 7, 41, 10, BLUE)
    c.hline(6, 41, 7, CYAN)
    c.hline(8, 25, 8, WHITE)
    c.hline(8, 22, 9, G1)
    # Golden lightning-bolt emblem on right of title strip
    c.set(38, 7, YELLOW)
    c.set(37, 8, YELLOW)
    c.set(38, 8, YELLOW)
    c.set(39, 8, YELLOW)
    c.set(38, 9, YELLOW)
    c.set(37, 10, YELLOW)

    # Sunken dark LCD screen
    c.rect(7, 13, 40, 29, BLACK)
    c.bevel(6, 12, 41, 30, G6, WHITE)

    # LED status ticks top-right of LCD
    c.hline(30, 38, 15, CYAN)
    c.hline(30, 36, 17, GREEN)

    # 10 segmented spectrum bars with peak-hold dots
    heights = [6, 10, 13, 11, 14, 9, 12, 8, 6, 4]
    for i, h in enumerate(heights):
        bx = 9 + i * 3
        for dy in range(h):
            y = 28 - dy
            if dy % 2 == 1:
                continue
            col = RED if dy >= 12 else (YELLOW if dy >= 8 else GREEN)
            c.hline(bx, bx + 1, y, col)
        peak_y = max(14, 28 - h - 1)
        c.hline(bx, bx + 1, peak_y, WHITE)

    # Seek scrubber trough
    c.rect(7, 32, 40, 34, G7)
    c.bevel(6, 31, 41, 35, G6, G1)
    c.rect(8, 33, 24, 33, CYAN)
    c.rect(23, 32, 26, 34, YELLOW)

    # Transport buttons row
    btn_accents = [BLACK, GREEN, YELLOW, RED, BLACK]
    for i, acc in enumerate(btn_accents):
        bx0 = 7 + i * 6
        c.rect(bx0, 37, bx0 + 4, 40, G2)
        c.bevel(bx0, 37, bx0 + 4, 40, WHITE, G7)
        c.rect(bx0 + 1, 38, bx0 + 3, 39, acc)

    # Right-side [EQ] and [PL] indicator buttons
    c.rect(37, 37, 40, 40, BLUE)
    c.bevel(37, 37, 40, 40, CYAN, BLACK)
    return c


def dtaudio_large():
    # 48x48 CDE document icon for digital audio / playlists
    c = Canvas(48, 48)
    # Page shadow + body
    c.rect(9, 4, 39, 43, G1)
    c.dither(10, 5, 38, 42, G1, G2)
    c.bevel(9, 4, 39, 43, WHITE, BLACK)
    # Folded top-right corner
    for k in range(7):
        c.hline(33 + k, 39, 4 + k, NONE)
    c.rect(32, 4, 32, 10, G6)
    c.hline(32, 39, 10, G6)
    for k in range(6):
        c.hline(33, 33 + k, 5 + k, G2)

    # Dark soundwave band across middle of sheet
    c.rect(13, 15, 35, 31, BLACK)
    c.bevel(12, 14, 36, 32, G6, WHITE)
    bars = [4, 9, 12, 7, 13, 10, 6]
    for i, h in enumerate(bars):
        bx = 15 + i * 3
        y0 = 23 - h // 2
        y1 = 23 + h // 2
        for y in range(y0, y1 + 1):
            col = YELLOW if abs(y - 23) >= 4 else GREEN
            c.hline(bx, bx + 1, y, col)

    # Decorative label stripes at bottom
    c.hline(14, 34, 35, BLUE)
    c.hline(14, 29, 37, G6)
    c.hline(14, 24, 39, G6)
    return c


def write_xpm(path, var_name, canvas):
    lines = canvas.text()
    used = {ch for row in lines for ch in row}
    pal = [p for p in PALETTE if p[0] in used]
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with open(path, 'w', encoding='ascii') as f:
        f.write('/* XPM */\n')
        f.write(f'static char * {var_name}[] = {{\n')
        f.write(f'"{canvas.w} {canvas.h} {len(pal)} 1",\n')
        for sym, cname, mono, rgb in pal:
            f.write(f'"{sym}\ts {cname}\tm {mono}\tc {rgb}",\n')
        for idx, row in enumerate(lines):
            comma = ',' if idx < len(lines) - 1 else ''
            f.write(f'"{row}"{comma}\n')
        f.write('};\n')


def main():
    if len(sys.argv) < 2:
        print("Usage: generate-audio-icons.py <cde_icons_outdir> [ck_audio_icons_outdir]")
        sys.exit(1)

    cde_out = sys.argv[1]
    app_out = sys.argv[2] if len(sys.argv) > 2 else None

    for suffix, sz in SIZES.items():
        c = fpaudio(sz)
        write_xpm(os.path.join(cde_out, f'Fpaudio.{suffix}.pm'), f'Fpaudio_{suffix}_pm', c)
        if app_out and suffix in ('m', 'l'):
            write_xpm(os.path.join(app_out, f'ck-audio.{suffix}.pm'), f'ck_audio_{suffix}_pm', c)

    write_xpm(os.path.join(cde_out, 'Dtaudio.l.pm'), 'Dtaudio_l_pm', dtaudio_large())
    print("Generated Fpaudio.{t,m,l}.pm, Dtaudio.l.pm" + (" and ck-audio.{m,l}.pm" if app_out else ""))


if __name__ == '__main__':
    main()
