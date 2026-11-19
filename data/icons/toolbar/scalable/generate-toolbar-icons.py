#!/usr/bin/env python3
"""Toolbar icon generator: two hand-tuned pixel grids per icon.

The 16 grid renders 16x16 and 32x32, the 24 grid renders 24x24 and 48x48,
so every stem sits on whole pixels at all four sizes.
Needs rsvg-convert and Pillow.\nUsage: generate-toolbar-icons.py <outdir>
"""
import math, os, subprocess, sys

# The CDE icon palette (the 16 static colors of the stock .pm icons and of
# dticon): iconColor1-8 and iconGray1-8. Every opaque pixel of every icon is
# exactly one of these, and every pixel is either opaque or fully transparent,
# so the set matches the stock desktop icons and survives reduced color depths.
BLACK = "#000000"; WHITE = "#ffffff"; RED = "#ff0000"; GREEN = "#00ff00"
BLUE = "#0000ff"; YELLOW = "#ffff00"; CYAN = "#00ffff"; MAGENTA = "#ff00ff"
GRAY1 = "#dedede"; GRAY2 = "#bdbdbd"; GRAY3 = "#adadad"; GRAY4 = "#949494"
GRAY5 = "#737373"; GRAY6 = "#636363"; GRAY7 = "#424242"; GRAY8 = "#212121"
PALETTE = [BLACK, WHITE, RED, GREEN, BLUE, YELLOW, CYAN, MAGENTA,
           GRAY1, GRAY2, GRAY3, GRAY4, GRAY5, GRAY6, GRAY7, GRAY8]

def _rgb(h):
    return tuple(int(h[i:i + 2], 16) for i in (1, 3, 5))


def _mix(a, b):
    """A dithered fill: a 1-pixel checkerboard of two palette colors, the way
    the stock icons soften large color patches. The SVG carries the blend;
    the renderer resolves it to the two colors by pixel parity."""
    h = "#%02x%02x%02x" % tuple((p + q) // 2 for p, q in zip(_rgb(a), _rgb(b)))
    MIXES[h] = (a, b)
    return h


MIXES = {}
Y_W = _mix(YELLOW, WHITE)   # pale yellow
Y_G = _mix(YELLOW, GRAY4)   # shaded yellow
R_G = _mix(RED, GRAY2)      # soft red
B_C = _mix(BLUE, CYAN)      # azure
B_G = _mix(BLUE, GRAY5)     # slate blue
G_G = _mix(GREEN, GRAY1)    # soft green
G_D = _mix(GREEN, GRAY5)    # shaded green
C_W = _mix(CYAN, WHITE)     # pale cyan

O = BLACK           # keyline
TEAL = B_C; TEAL_L = WHITE; SKY = C_W; GLASS = GRAY1
PARCH = WHITE; PAPER_SH = GRAY3
AMBER = Y_W; AMBER_L = Y_W; AMBER_D = Y_G
CORAL = R_G; STOP = R_G; CORAL_L = WHITE
SLATE = GRAY6; SLATE_L = GRAY4; STEEL = GRAY2
GREEN_D = GREEN; CASE = GRAY1


def f(v):
    return ("%.3f" % v).rstrip("0").rstrip(".")


def P(pts, fill, close=True, sw=1, stroke=O, join="miter"):
    """Polygon through cell centres, 1px keyline."""
    d = "M" + " L".join("%s %s" % (f(x + .5), f(y + .5)) for x, y in pts)
    if close:
        d += " Z"
    return '<path d="%s" fill="%s" stroke="%s" stroke-width="%s" stroke-linejoin="%s"/>' % (
        d, fill, stroke, f(sw), join)


def R(x0, y0, x1, y1, fill):
    """Outlined rectangle covering cells x0..x1, y0..y1."""
    return P([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], fill)


def B(x, y, w, h, fill):
    """Borderless pixel block, pixel coordinates."""
    return '<rect x="%s" y="%s" width="%s" height="%s" fill="%s"/>' % (f(x), f(y), f(w), f(h), fill)


def C(cx, cy, r, fill, stroke=O, sw=1):
    return '<circle cx="%s" cy="%s" r="%s" fill="%s" stroke="%s" stroke-width="%s"/>' % (
        f(cx), f(cy), f(r), fill, stroke, f(sw))


def cased(d, w, fill, cap="round"):
    """Stroke with a 1px keyline on both sides (pixel coordinates)."""
    t = '<path d="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="%s" stroke-linejoin="round"/>'
    return [t % (d, O, f(w + 2), cap), t % (d, fill, f(w), cap)]


def cased_many(ds, w, fill):
    a = [cased(d, w, fill) for d in ds]
    return [x[0] for x in a] + [x[1] for x in a]


def line(x0, y0, x1, y1):
    return "M%s %s L%s %s" % (f(x0), f(y0), f(x1), f(y1))


def arc_arrow(cx, cy, r, a0, a1, w, hw, hl, fill):
    """Cased arc from angle a0 to a1 (degrees, screen clockwise positive when
    a1 > a0) with an arrowhead at a1. Pixel coordinates."""
    cw = a1 > a0
    pt = lambda a, rr=r: (cx + rr * math.cos(math.radians(a)), cy + rr * math.sin(math.radians(a)))
    x0, y0 = pt(a0); x1, y1 = pt(a1)
    large = 1 if abs(a1 - a0) > 180 else 0
    d = "M%s %s A%s %s 0 %d %d %s %s" % (f(x0), f(y0), f(r), f(r), large, 1 if cw else 0, f(x1), f(y1))
    t = '<path d="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="butt"/>'
    # start cap: small keyline across the band
    sx0, sy0 = pt(a0, r - w / 2 - .5); sx1, sy1 = pt(a0, r + w / 2 + .5)
    out = [t % (d, O, f(w + 2)), t % (d, fill, f(w)),
           '<path d="%s" stroke="%s" stroke-width="1" stroke-linecap="butt"/>' % (line(sx0, sy0, sx1, sy1), O)]
    # head: base radial at a1, tip along the tangent
    tx, ty = (-math.sin(math.radians(a1)), math.cos(math.radians(a1)))
    if not cw:
        tx, ty = -tx, -ty
    bx0, by0 = pt(a1, r - hw); bx1, by1 = pt(a1, r + hw)
    tipx, tipy = x1 + tx * hl, y1 + ty * hl
    out.append('<path d="M%s %s L%s %s L%s %s Z" fill="%s" stroke="%s" stroke-width="1" stroke-linejoin="round"/>' % (
        f(bx0), f(by0), f(bx1), f(by1), f(tipx), f(tipy), fill, O))
    return out


def mirror_x(G, els):
    return ['<g transform="translate(%d 0) scale(-1 1)">' % G] + els + ["</g>"]


def mirror_y(G, els):
    return ['<g transform="translate(0 %d) scale(1 -1)">' % G] + els + ["</g>"]


def hl(pts, color):
    """Unclosed 1px highlight polyline through cell centres."""
    d = "M" + " L".join("%s %s" % (f(x + .5), f(y + .5)) for x, y in pts)
    return '<path d="%s" fill="none" stroke="%s" stroke-width="1" stroke-linecap="square"/>' % (d, color)


# ---------------------------------------------------------------- icons

def document_open(G):
    if G == 24:
        return [P([(2, 19), (2, 6), (3, 5), (8, 5), (9, 7), (18, 7), (18, 19)], AMBER_D),
                R(5, 3, 15, 14, WHITE),
                B(7, 5, 7, 1, SLATE_L), B(7, 7, 7, 1, SLATE_L),
                P([(2, 19), (5, 10), (21, 10), (18, 19)], AMBER_L, join="round"),
                hl([(6, 11), (19, 11)], WHITE)]
    return [P([(1, 13), (1, 4), (2, 3), (5, 3), (6, 4), (12, 4), (12, 13)], AMBER_D),
            R(3, 2, 10, 9, WHITE),
            B(5, 4, 4, 1, SLATE_L),
            P([(1, 13), (3, 7), (14, 7), (12, 13)], AMBER_L, join="round")]


def document_save(G):
    if G == 24:
        return [P([(2, 2), (19, 2), (21, 4), (21, 21), (2, 21)], B_G),
                hl([(3, 20), (3, 3), (6, 3)], GRAY2),
                R(7, 2, 16, 8, STEEL), B(13, 4, 2, 3, SLATE),
                R(5, 12, 18, 21, WHITE),
                B(7, 14, 10, 1, SLATE_L), B(7, 16, 10, 1, SLATE_L), B(7, 18, 6, 1, SLATE_L)]
    return [P([(1, 1), (12, 1), (14, 3), (14, 14), (1, 14)], B_G),
            R(4, 1, 10, 5, STEEL), B(8, 2, 1, 3, SLATE),
            R(3, 8, 12, 14, WHITE),
            B(5, 10, 6, 1, SLATE_L), B(5, 12, 4, 1, SLATE_L)]


def document_print(G):
    if G == 24:
        return [R(7, 2, 16, 10, WHITE),
                B(9, 4, 6, 1, SLATE_L), B(9, 6, 6, 1, SLATE_L),
                R(4, 16, 19, 20, SLATE_L),
                R(2, 9, 21, 17, CASE),
                hl([(3, 16), (3, 10), (20, 10)], WHITE),
                B(5, 12, 11, 1, O), B(5, 13, 11, 1, GRAY5),
                B(18, 12, 2, 2, GREEN_D)]
    return [R(4, 1, 11, 7, WHITE),
            B(6, 3, 4, 1, SLATE_L),
            R(3, 11, 12, 14, SLATE_L),
            R(1, 6, 14, 11, CASE),
            B(3, 8, 7, 1, O), B(12, 8, 1, 1, GREEN_D)]


def go_previous(G):
    if G == 24:
        return [P([(2, 11.5), (11, 2), (11, 7), (21, 7), (21, 16), (11, 16), (11, 21)], TEAL, join="round"),
                hl([(4, 11), (10, 4.6)], TEAL_L), hl([(12, 8), (20, 8)], TEAL_L)]
    return [P([(1, 7.5), (7, 1), (7, 5), (14, 5), (14, 10), (7, 10), (7, 14)], TEAL, join="round"),
            hl([(8, 6), (13, 6)], TEAL_L)]


def go_next(G):
    return mirror_x(G, go_previous(G))


def go_home(G):
    if G == 24:
        return [R(15, 3, 17, 9, CORAL),
                R(4, 11, 19, 21, PARCH),
                P([(2, 11), (11.5, 2), (21, 11)], CORAL, join="round"),
                                R(10, 14, 13, 21, B_G),
                R(15, 14, 17, 16, SKY)]
    return [R(10, 2, 12, 5, CORAL),
            R(3, 7, 12, 14, PARCH),
            P([(1, 7), (7.5, 1), (14, 7)], CORAL, join="round"),
            R(6, 10, 9, 14, B_G)]


def view_refresh(G):
    if G == 24:
        return arc_arrow(12, 12, 6.5, 35, 300, 3, 4, 5.5, TEAL)
    return arc_arrow(8, 8, 4.5, 40, 300, 2, 3, 3.8, TEAL)


def process_stop(G):
    x = '<path d="%s %s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="round"/>'
    if G == 24:
        return [P([(8, 2), (15, 2), (21, 8), (21, 15), (15, 21), (8, 21), (2, 15), (2, 8)], STOP),
                                x % (line(8.5, 8.5, 15.5, 15.5), line(15.5, 8.5, 8.5, 15.5), PARCH, "2.6")]
    return [P([(5, 1), (10, 1), (14, 5), (14, 10), (10, 14), (5, 14), (1, 10), (1, 5)], STOP),
            x % (line(5.5, 5.5, 10.5, 10.5), line(10.5, 5.5, 5.5, 10.5), PARCH, "2")]


def _lens(G, inner):
    if G == 24:
        els = cased(line(15.5, 15.5, 19.5, 19.5), 2.5, AMBER)
        els += [C(10, 10, 7.5, SLATE_L), C(10, 10, 5.5, GLASS)]
        if inner == "+":
            els += [B(7, 9, 6, 2, O), B(9, 7, 2, 6, O)]
        elif inner == "-":
            els += [B(7, 9, 6, 2, O)]
        else:
            els += ['<path d="M6.8 9.6 A3.4 3.4 0 0 1 9.6 6.8" fill="none" stroke="#ffffff" stroke-width="1.4" stroke-linecap="round"/>']
        return els
    els = cased(line(10.5, 10.5, 13, 13), 2, AMBER)
    els += [C(6.5, 6.5, 5, GLASS)]
    if inner == "+":
        els += [B(4, 6, 5, 1, O), B(6, 4, 1, 5, O)]
    elif inner == "-":
        els += [B(4, 6, 5, 1, O)]
    else:
        els += ['<path d="M4.2 6.6 A2.4 2.4 0 0 1 6.6 4.2" fill="none" stroke="#ffffff" stroke-width="1.2" stroke-linecap="round"/>']
    return els


def zoom_in(G): return _lens(G, "+")
def zoom_out(G): return _lens(G, "-")
def edit_find(G): return _lens(G, "")


def zoom_fit_best(G):
    if G == 24:
        a, b = 2, 21
        els = cased_many([line(5.5, 5.5, 8.5, 8.5), line(18.5, 5.5, 15.5, 8.5),
                          line(5.5, 18.5, 8.5, 15.5), line(18.5, 18.5, 15.5, 15.5)], 1.5, TEAL)
        els += [P([(a, a), (a + 5, a), (a, a + 5)], TEAL, join="round"),
                P([(b, a), (b - 5, a), (b, a + 5)], TEAL, join="round"),
                P([(a, b), (a + 5, b), (a, b - 5)], TEAL, join="round"),
                P([(b, b), (b - 5, b), (b, b - 5)], TEAL, join="round"),
                R(8, 8, 15, 15, PARCH), B(10, 10, 4, 4, SKY)]
        return els
    a, b = 1, 14
    return [P([(a, a), (a + 3, a), (a, a + 3)], TEAL, join="round"),
            P([(b, a), (b - 3, a), (b, a + 3)], TEAL, join="round"),
            P([(a, b), (a + 3, b), (a, b - 3)], TEAL, join="round"),
            P([(b, b), (b - 3, b), (b, b - 3)], TEAL, join="round"),
            R(5, 5, 10, 10, PARCH)]


def zoom_original(G):
    if G == 24:
        return [R(2, 5, 21, 18, PARCH),
                B(6, 8, 2, 8, O), B(5, 9, 1, 1, O), B(4, 10, 1, 1, O),
                B(11, 10, 2, 2, O), B(11, 13, 2, 2, O),
                B(17, 8, 2, 8, O), B(16, 9, 1, 1, O), B(15, 10, 1, 1, O)]
    return [R(1, 3, 14, 12, PARCH),
            B(4, 5, 1, 6, O), B(3, 6, 1, 1, O),
            B(7, 7, 2, 1, O), B(7, 9, 2, 1, O),
            B(12, 5, 1, 6, O), B(11, 6, 1, 1, O)]


def zoom_fit_width(G):
    if G == 24:
        return [R(6, 2, 17, 21, WHITE),
                B(8, 4, 8, 1, SLATE_L), B(8, 19, 8, 1, SLATE_L),
                P([(2, 11.5), (7, 7), (7, 10), (16, 10), (16, 7), (21, 11.5), (16, 16), (16, 13), (7, 13), (7, 16)],
                  TEAL, join="round"),
                hl([(8, 11), (15, 11)], TEAL_L)]
    return [R(4, 1, 11, 14, WHITE),
            P([(1, 7.5), (5, 4), (5, 6), (10, 6), (10, 4), (14, 7.5), (10, 11), (10, 9), (5, 9), (5, 11)],
              TEAL, join="round")]


def zoom_fit_page(G):
    if G == 24:
        nw = [(2, 2), (7, 2), (7, 4), (4, 4), (4, 7), (2, 7)]
        mx = lambda p: [(23 - x, y) for x, y in p]
        my = lambda p: [(x, 23 - y) for x, y in p]
        return [P(nw, TEAL), P(mx(nw), TEAL), P(my(nw), TEAL), P(mx(my(nw)), TEAL),
                P([(7, 6), (13, 6), (16, 9), (16, 17), (7, 17)], WHITE),
                P([(13, 6), (13, 9), (16, 9)], GRAY2, join="round"),
                B(9, 11, 6, 1, SLATE_L), B(9, 13, 6, 1, SLATE_L), B(9, 15, 4, 1, SLATE_L)]
    els = []
    for sx in (0, 1):
        for sy in (0, 1):
            x = 1 if not sx else 11
            y = 1 if not sy else 11
            els += [B(x, 1 if not sy else 13, 4, 2, TEAL), B(1 if not sx else 13, y, 2, 4, TEAL)]
    els += [P([(5, 3), (8, 3), (10, 5), (10, 12), (5, 12)], WHITE),
            B(7, 7, 2, 1, SLATE_L), B(7, 9, 2, 1, SLATE_L)]
    return els


def object_rotate_left(G):
    if G == 24:
        return [R(12, 12, 21, 21, PARCH), B(14, 14, 6, 6, SKY)] + \
            arc_arrow(14.5, 13, 8, 300, 180, 3, 3.5, 5, AMBER)
    return [R(9, 9, 14, 14, PARCH)] + arc_arrow(9.5, 8.5, 5.5, 300, 180, 2, 2.5, 3.6, AMBER)


def object_rotate_right(G):
    return mirror_x(G, object_rotate_left(G))


def transform_crop(G):
    if G == 24:
        return [B(8, 8, 8, 8, SKY),
                P([(5, 2), (7, 2), (7, 16), (21, 16), (21, 18), (5, 18)], AMBER_L),
                P([(2, 5), (18, 5), (18, 21), (16, 21), (16, 7), (2, 7)], PARCH)]
    return [B(6, 6, 4, 4, SKY),
            P([(3, 1), (5, 1), (5, 10), (14, 10), (14, 12), (3, 12)], AMBER_L),
            P([(1, 3), (12, 3), (12, 14), (10, 14), (10, 5), (1, 5)], PARCH)]


def preferences_desktop_wallpaper(G):
    if G == 24:
        return [R(9, 17, 14, 19, GRAY4), R(6, 19, 17, 21, GRAY2),
                R(2, 3, 21, 17, CASE), hl([(3, 16), (3, 4), (20, 4)], WHITE),
                R(4, 5, 19, 15, SKY),
                '<clipPath id="scr"><rect x="5" y="6" width="14" height="9"/></clipPath>',
                '<g clip-path="url(#scr)">',
                '<circle cx="15.5" cy="8.5" r="1.6" fill="%s"/>' % YELLOW,
                '<path d="M5 15 L9.5 9 L12.5 13 L14.5 10.5 L19 15 Z" fill="%s"/>' % G_D,
                '<path d="M9.5 9 L8 11 L9.5 10.4 L10.6 11.2 L11 11 Z" fill="#ffffff"/>',
                "</g>"]
    return [R(5, 11, 10, 12, GRAY4), R(4, 12, 11, 14, GRAY2),
            R(1, 1, 14, 11, CASE),
            B(3, 3, 10, 7, SKY),
            '<clipPath id="scr"><rect x="3" y="3" width="10" height="7"/></clipPath>',
            '<g clip-path="url(#scr)">',
            '<circle cx="10.5" cy="5" r="1.2" fill="%s"/>' % YELLOW,
            '<path d="M3 10 L6 5.5 L8.5 8.5 L10 7 L13 10 Z" fill="%s"/>' % G_D,
            "</g>"]


def sidebar_outline(G):
    if G == 24:
        els = [R(2, 3, 21, 20, PARCH), B(3, 4, 7, 16, GRAY2), B(10, 4, 1, 16, O)]
        for y in (6, 10, 14):
            els += [B(4, y, 2, 2, O), B(7, y, 2, 2, BLUE)]
        for y in (6, 9, 12, 15):
            els += [B(13, y, 7 if y != 15 else 4, 1, SLATE_L)]
        return els
    els = [R(1, 2, 14, 13, PARCH), B(2, 3, 4, 10, GRAY2), B(6, 3, 1, 10, O)]
    for y in (4, 7, 10):
        els += [B(3, y, 1, 1, O), B(4, y, 2, 1, BLUE)]
    for y in (4, 6, 8, 10):
        els += [B(8, y, 5 if y != 10 else 3, 1, SLATE_L)]
    return els


def find_previous(G):
    if G == 24:
        return [P([(11.5, 5), (20, 17), (3, 17)], AMBER, join="round"),
                hl([(5.4, 16), (11.5, 7)], AMBER_L)]
    return [P([(7.5, 3), (13, 11), (2, 11)], AMBER, join="round")]


def find_next(G):
    return mirror_y(G, find_previous(G))


def tab_new(G):
    if G == 24:
        return [P([(9, 3), (14, 3), (14, 9), (20, 9), (20, 14), (14, 14), (14, 20), (9, 20), (9, 14), (3, 14),
                   (3, 9), (9, 9)], G_G),
                hl([(10, 19), (10, 4), (13, 4)], WHITE), hl([(4, 13), (4, 10), (8, 10)], WHITE)]
    return [P([(6, 2), (9, 2), (9, 6), (13, 6), (13, 9), (9, 9), (9, 13), (6, 13), (6, 9), (2, 9), (2, 6),
               (6, 6)], G_G)]


def _cross(lo, hi, w, fill):
    return cased_many([line(lo, lo, hi, hi), line(hi, lo, lo, hi)], w, fill)


def tab_close(G):
    return _cross(7.5, 16.5, 2.4, PARCH) if G == 24 else _cross(5, 11, 1.6, PARCH)


def window_close(G):
    return _cross(6, 18, 3.2, CORAL) if G == 24 else _cross(4.2, 11.8, 2.2, CORAL)


ICONS = {
    "document-open": document_open, "document-save": document_save, "document-print": document_print,
    "go-previous": go_previous, "go-next": go_next, "go-home": go_home,
    "view-refresh": view_refresh, "process-stop": process_stop,
    "zoom-in": zoom_in, "zoom-out": zoom_out, "zoom-fit-best": zoom_fit_best,
    "zoom-original": zoom_original, "zoom-fit-width": zoom_fit_width, "zoom-fit-page": zoom_fit_page,
    "object-rotate-left": object_rotate_left, "object-rotate-right": object_rotate_right,
    "transform-crop": transform_crop, "preferences-desktop-wallpaper": preferences_desktop_wallpaper,
    "sidebar-outline": sidebar_outline, "find-previous": find_previous, "find-next": find_next,
    "edit-find": edit_find, "tab-new": tab_new, "tab-close": tab_close, "window-close": window_close,
}


def svg(name, G):
    body = "\n  ".join(ICONS[name](G))
    return ('<?xml version="1.0" encoding="UTF-8"?>\n'
            '<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d">\n'
            '  <title>%s</title>\n  %s\n</svg>\n' % (G, G, G, G, name, body))


SS = 8  # supersampling factor


def render(svg_path, px, png_path):
    """Render without antialiasing: each output pixel becomes transparent or
    exactly one palette color, with the keyline winning along slanted edges
    and blended fills resolved to their two-color checkerboard."""
    from PIL import Image
    import io
    raw = subprocess.run(["rsvg-convert", "-w", str(px * SS), "-h", str(px * SS), svg_path],
                         check=True, capture_output=True).stdout
    big = Image.open(io.BytesIO(raw)).convert("RGBA")
    names = PALETTE + list(MIXES)
    pal = [_rgb(h) for h in names]
    src = big.load()
    out = Image.new("RGBA", (px, px), (0, 0, 0, 0))
    dst = out.load()
    n = SS * SS
    for y in range(px):
        for x in range(px):
            votes = {}
            clear = 0
            for sy in range(SS):
                for sx in range(SS):
                    r, g, b, a = src[x * SS + sx, y * SS + sy]
                    if a < 128:
                        clear += 1
                        continue
                    k = min(range(len(pal)), key=lambda i: (pal[i][0] - r) ** 2 + (pal[i][1] - g) ** 2 + (pal[i][2] - b) ** 2)
                    votes[k] = votes.get(k, 0) + 1
            if clear * 2 > n or not votes:
                continue
            if votes.get(0, 0) * 100 >= KEY_SHARE * n:
                k = 0
            else:
                k = max(votes, key=votes.get)
            if names[k] in MIXES:
                k = PALETTE.index(MIXES[names[k]][(x + y) & 1])
            dst[x, y] = pal[k] + (255,)
    out.save(png_path)


KEY_SHARE = 30  # percent of a pixel the keyline must cover to claim it


def main(out):
    for G, sub in ((24, "scalable"), (16, "scalable/compact")):
        os.makedirs(os.path.join(out, sub), exist_ok=True)
        for name in ICONS:
            path = os.path.join(out, sub, name + ".svg")
            with open(path, "w") as fh:
                fh.write(svg(name, G))
            for mult in (1, 2):
                px = G * mult
                d = os.path.join(out, "%dx%d" % (px, px))
                os.makedirs(d, exist_ok=True)
                render(path, px, os.path.join(d, name + ".png"))


if __name__ == "__main__":
    main(sys.argv[1])
