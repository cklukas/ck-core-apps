#!/usr/bin/env python3
"""Draw the Video Player and Video File CDE symbolic XPM icons, pixel by pixel.

Uses the exact CDE symbolic icon palette (6- or 12-hex-digit colors, top-left
highlight '$', bottom-right shadow '*', and checkerboard dithers) matching
generate-midi-sound-icons.py and stock CDE icons.

Usage:
  python3 data/icons/generate-video-icons.py <cde_icons_outdir> [ck_video_icons_outdir]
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


def draw_play_triangle(c, cx, cy, half_h, fill, hi):
    w = half_h + 2
    x0 = cx - w // 2
    for dy in range(-half_h, half_h + 1):
        span = int((half_h - abs(dy)) * w / max(1, half_h)) + 1
        for dx in range(span):
            col = hi if (dy <= 0 and dx == 0) else fill
            c.set(x0 + dx, cy + dy, col)


def draw_film_band(c, x0, y0, x1, y1, hole_step):
    c.rect(x0, y0, x1, y1, J_COL := G7)
    c.hline(x0, x1, y0, BLACK)
    c.hline(x0, x1, y1, BLACK)
    # Sprocket holes top and bottom
    for x in range(x0 + 2, x1 - 1, hole_step):
        c.set(x, y0 + 1, WHITE)
        if hole_step >= 4:
            c.set(x + 1, y0 + 1, G1)
        c.set(x, y1 - 1, WHITE)
        if hole_step >= 4:
            c.set(x + 1, y1 - 1, G1)


def fpvideo(size):
    """Studio CRT video monitor with glowing plasma/cinema frame, play emblem, and filmstrip base."""
    n = SIZES[size]
    c = Canvas(n, n)
    if size == 't':
        # 16x16 compact monitor + filmstrip
        c.dither(1, 1, 14, 11, G2, G4)
        c.bevel(1, 1, 14, 11, WHITE, BLACK)
        c.dither(3, 3, 12, 9, BLUE, CYAN)
        draw_play_triangle(c, 8, 6, 2, YELLOW, WHITE)
        draw_film_band(c, 1, 12, 14, 15, 3)
        return c

    if size == 'm':
        # 32x32 monitor + sprocketed filmstrip ribbon
        c.dither(2, 2, 29, 22, G2, G4)
        c.bevel(2, 2, 29, 22, WHITE, G7)
        c.frame_rect = (1, 1, 30, 23)
        c.hline(2, 29, 1, G6)
        c.vline(1, 2, 22, G6)
        c.hline(2, 30, 23, BLACK)
        c.vline(30, 2, 23, BLACK)
        # Sunken dark screen bezel
        c.bevel(4, 4, 27, 19, G7, G1)
        c.dither(5, 5, 26, 18, BLUE, J_COL := G7)
        c.dither(7, 6, 18, 13, BLUE, CYAN)
        c.dither(15, 10, 25, 17, RED, BLUE)
        draw_play_triangle(c, 16, 11, 4, YELLOW, WHITE)
        # Power LED
        c.set(26, 21, GREEN)
        c.set(27, 21, GREEN)
        # Filmstrip across lower foreground
        draw_film_band(c, 3, 24, 28, 30, 4)
        c.dither(5, 26, 11, 28, CYAN, BLUE)
        c.dither(13, 26, 19, 28, YELLOW, RED)
        c.dither(21, 26, 26, 28, GREEN, CYAN)
        return c

    # 48x48 detailed workstation video monitor + cinema filmstrip
    c.dither(3, 3, 44, 33, G2, G4)
    c.bevel(3, 3, 44, 33, WHITE, G7)
    c.hline(3, 44, 2, G6)
    c.vline(2, 3, 33, G6)
    c.hline(3, 45, 34, BLACK)
    c.vline(45, 3, 34, BLACK)

    # Sunken CRT glass bezel
    c.bevel(6, 6, 41, 28, BLACK, G1)
    c.rect(7, 7, 40, 27, BLACK)
    c.dither(8, 8, 39, 26, BLUE, G7)
    c.dither(10, 9, 27, 19, CYAN, BLUE)
    c.dither(22, 14, 38, 25, RED, BLUE)
    c.dither(11, 18, 23, 25, G7, CYAN)

    # Crisp centered Play triangle with shadow
    draw_play_triangle(c, 25, 18, 6, BLACK, BLACK)
    draw_play_triangle(c, 24, 17, 6, YELLOW, WHITE)

    # Monitor control LEDs & buttons
    c.rect(38, 30, 40, 31, GREEN)
    c.rect(33, 30, 35, 31, G6)
    c.rect(29, 30, 31, 31, G6)

    # Sprocketed 35mm filmstrip across bottom
    draw_film_band(c, 4, 36, 43, 45, 5)
    c.dither(6, 39, 15, 42, CYAN, BLUE)
    c.dither(17, 39, 28, 42, YELLOW, RED)
    c.dither(30, 39, 41, 42, GREEN, CYAN)
    c.vline(16, 38, 43, BLACK)
    c.vline(29, 38, 43, BLACK)
    return c


def dtvideo(size):
    """Folded-corner CDE document sheet with sprocketed 35mm cinema filmstrip."""
    n = SIZES[size]
    c = Canvas(n, n)
    if size == 't':
        c.dither(2, 1, 13, 14, WHITE, G1)
        c.bevel(2, 1, 13, 14, WHITE, BLACK)
        draw_film_band(c, 1, 5, 14, 11, 3)
        c.dither(3, 7, 7, 9, CYAN, BLUE)
        c.dither(9, 7, 12, 9, YELLOW, RED)
        return c

    if size == 'm':
        # Document sheet (5..26, 2..29) with top-right folded corner
        c.dither(5, 2, 26, 29, WHITE, G1)
        c.hline(5, 20, 2, G6)
        c.vline(5, 2, 29, G6)
        c.hline(5, 26, 29, BLACK)
        c.vline(26, 8, 29, BLACK)
        # Folded corner
        for i in range(6):
            c.hline(21, 21 + i, 2 + i, G2)
            c.set(21 + i, 2 + i, BLACK)
        c.hline(21, 26, 8, G6)
        c.vline(20, 2, 8, G6)
        # Filmstrip across document middle
        draw_film_band(c, 2, 11, 29, 22, 4)
        c.dither(4, 14, 11, 19, CYAN, BLUE)
        c.dither(13, 14, 19, 19, YELLOW, RED)
        c.dither(21, 14, 27, 19, GREEN, BLUE)
        draw_play_triangle(c, 16, 16, 2, WHITE, WHITE)
        return c

    # 48x48 document sheet + rich sprocketed filmstrip
    c.dither(7, 3, 40, 44, WHITE, G1)
    c.hline(7, 31, 3, G6)
    c.vline(7, 3, 44, G6)
    c.hline(7, 40, 44, BLACK)
    c.vline(40, 12, 44, BLACK)
    for i in range(9):
        c.hline(32, 32 + i, 3 + i, G2)
        c.set(32 + i, 3 + i, BLACK)
    c.hline(32, 40, 12, G6)
    c.vline(31, 3, 12, G6)

    draw_film_band(c, 3, 17, 44, 34, 5)
    c.dither(5, 21, 16, 30, CYAN, BLUE)
    c.dither(18, 21, 30, 30, BLUE, G7)
    c.dither(32, 21, 42, 30, RED, YELLOW)
    c.vline(17, 20, 31, BLACK)
    c.vline(31, 20, 31, BLACK)
    draw_play_triangle(c, 24, 25, 4, YELLOW, WHITE)
    return c


def xpm(canvas, ident):
    used = []
    seen = set()
    for r in canvas.px:
        for ch in r:
            if ch not in seen:
                seen.add(ch)
                used.append(ch)
    pal_map = {ch: (sym, mono, color) for ch, sym, mono, color in PALETTE}
    lines = [
        '/* XPM */',
        'static char * %s[] = {' % ident,
        '"%d %d %d 1",' % (canvas.w, canvas.h, len(used)),
    ]
    for ch in PALETTE:
        if ch[0] in seen:
            sym, mono, color = pal_map[ch[0]]
            lines.append('"%s s %s m %s c %s",' % (ch[0], sym, mono, color))
    rows = canvas.text()
    for i, row in enumerate(rows):
        lines.append('"%s"%s' % (row, '};' if i == len(rows) - 1 else ','))
    return '\n'.join(lines) + '\n'


def main():
    if len(sys.argv) < 2:
        print('Usage: generate-video-icons.py <cde_icons_dir> [app_icons_dir]', file=sys.stderr)
        sys.exit(2)

    cde_out = sys.argv[1]
    app_out = sys.argv[2] if len(sys.argv) >= 3 else cde_out
    os.makedirs(cde_out, exist_ok=True)
    os.makedirs(app_out, exist_ok=True)

    for name, fn in (('Fpvideo', fpvideo), ('Dtvideo', dtvideo)):
        for sz in ('t', 'm', 'l'):
            cv = fn(sz)
            with open(os.path.join(cde_out, f'{name}.{sz}.pm'), 'w') as fh:
                fh.write(xpm(cv, f'{name}_{sz}_pm'))

    for sz, fname, ident in (('m', 'ck-video.m.pm', 'ck_video_m_pm'),
                             ('l', 'ck-video.l.pm', 'ck_video_l_pm')):
        cv = fpvideo(sz)
        with open(os.path.join(app_out, fname), 'w') as fh:
            fh.write(xpm(cv, ident))


if __name__ == '__main__':
    main()
