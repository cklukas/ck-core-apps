#!/usr/bin/env python3
"""Toolbar icon generator: two hand-tuned pixel grids per icon.

The 16 grid renders 16x16 and 32x32, the 24 grid renders 24x24 and 48x48,
so every stem sits on whole pixels at all four sizes.

Each icon is a list of elements painted in order. An outlined element is
rasterized as a hard-edged silhouette; its keyline is then the silhouette's
own border, exactly one pixel wide (two at the doubled sizes) all the way
round, and the rest takes the fill. Nothing is antialiased.

Depth comes from three devices of the stock icons, all inside the palette:
a raised shape gets a light inner edge at the top left and a darker one at
the bottom right, a sunken one the reverse, and an element lying on top of
another casts a dithered shadow one pixel down and to the right.

Needs rsvg-convert and Pillow.
Usage: generate-toolbar-icons.py <outdir>
"""
import io, math, os, subprocess, sys

# The CDE icon palette (the 16 static colors of the stock .pm icons and of
# dticon): iconColor1-8 and iconGray1-8. Every opaque pixel of every icon is
# exactly one of these, and every pixel is either opaque or fully transparent,
# so the set matches the stock desktop icons and survives reduced color depths.
BLACK = "#000000"; WHITE = "#ffffff"; RED = "#ff0000"; GREEN = "#00ff00"
BLUE = "#0000ff"; YELLOW = "#ffff00"; CYAN = "#00ffff"; MAGENTA = "#ff00ff"
GRAY1 = "#dedede"; GRAY2 = "#bdbdbd"; GRAY3 = "#adadad"; GRAY4 = "#949494"
GRAY5 = "#737373"; GRAY6 = "#636363"; GRAY7 = "#424242"; GRAY8 = "#212121"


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

O = BLACK  # keyline

# Inner edges of a beveled fill: (light edge, dark edge). A pair is a
# checkerboard; None leaves the fill as it is.
BEVEL = {
    WHITE: (None, GRAY2),
    GRAY1: (WHITE, GRAY4),
    GRAY2: (WHITE, GRAY5),
    GRAY4: (GRAY1, GRAY6),
    Y_W: (WHITE, (YELLOW, GRAY4)),
    Y_G: ((YELLOW, WHITE), (YELLOW, GRAY6)),
    R_G: (WHITE, (RED, GRAY6)),
    B_C: (WHITE, BLUE),
    B_G: (GRAY2, (BLUE, GRAY8)),
    G_G: (WHITE, (GREEN, GRAY5)),
    C_W: (WHITE, (CYAN, GRAY4)),
}
SHADOW = GRAY6


def f(v):
    return ("%.3f" % v).rstrip("0").rstrip(".")


class El:
    """One painted element. `svg` is its display form for the SVG source,
    `mask` the same geometry as a solid silhouette."""

    def __init__(self, svg, mask, color, outlined):
        self.svg, self.mask, self.color, self.outlined, self.tf = svg, mask, color, outlined, None
        self.bevel = "up" if outlined else None   # "up" raised, "down" sunken
        self.cast = False                         # casts a shadow on what lies below


def flat(e):
    e.bevel = None
    return e


def sunken(e):
    e.bevel = "down"
    return e


def cast(e):
    e.cast = True
    return e


def _d(pts, close):
    d = "M" + " L".join("%s %s" % (f(x + .5), f(y + .5)) for x, y in pts)
    return d + (" Z" if close else "")


def P(pts, fill):
    """Outlined polygon through cell centres."""
    d = _d(pts, True)
    t = '<path d="%s" fill="%s" stroke="%s" stroke-width="1" stroke-linejoin="round"/>'
    return El(t % (d, fill, O), t % (d, O, O), fill, True)


def R(x0, y0, x1, y1, fill):
    """Outlined rectangle covering cells x0..x1, y0..y1."""
    return P([(x0, y0), (x1, y0), (x1, y1), (x0, y1)], fill)


def B(x, y, w, h, fill):
    """Borderless pixel block, pixel coordinates."""
    t = '<rect x="%s" y="%s" width="%s" height="%s" fill="%%s"/>' % (f(x), f(y), f(w), f(h))
    return El(t % fill, t % O, fill, False)


def F(frag, color):
    """Borderless free-form element; `frag` has one %s for its color."""
    return El(frag % color, frag % O, color, False)


def C(cx, cy, r, fill):
    """Outlined disc; r is the keyline's centre radius."""
    return flat(El('<circle cx="%s" cy="%s" r="%s" fill="%s" stroke="%s" stroke-width="1"/>' % (f(cx), f(cy), f(r), fill, O),
                   '<circle cx="%s" cy="%s" r="%s" fill="%s"/>' % (f(cx), f(cy), f(r + .5), O), fill, True))


def line(x0, y0, x1, y1):
    return "M%s %s L%s %s" % (f(x0), f(y0), f(x1), f(y1))


def cased(ds, w, fill):
    """Round-capped strokes of inner width w sharing one keyline."""
    t = '<path d="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="round" stroke-linejoin="round"/>'
    d = " ".join(ds)
    return El(t % (d, O, f(w + 2)) + t % (d, fill, f(w)), t % (d, O, f(w + 2)), fill, True)


def bent_arrow(pts, w, hw, hl, fill, r):
    """Arrow along a polyline with rounded corners (radius r), band of inner
    width w, ending in a triangular head (half-width hw, length hl). Band and
    head form one silhouette, so the keyline runs unbroken round both.
    Pixel coordinates; the last segment gives the head direction."""
    d = "M%s %s" % (f(pts[0][0]), f(pts[0][1]))
    for i in range(1, len(pts) - 1):
        (ax, ay), (bx, by), (cx, cy) = pts[i - 1], pts[i], pts[i + 1]
        la = math.hypot(bx - ax, by - ay); lc = math.hypot(cx - bx, cy - by)
        p1 = (bx - (bx - ax) / la * r, by - (by - ay) / la * r)
        p2 = (bx + (cx - bx) / lc * r, by + (cy - by) / lc * r)
        d += " L%s %s Q%s %s %s %s" % (f(p1[0]), f(p1[1]), f(bx), f(by), f(p2[0]), f(p2[1]))
    (ax, ay), (bx, by) = pts[-2], pts[-1]
    ln = math.hypot(bx - ax, by - ay)
    ux, uy = (bx - ax) / ln, (by - ay) / ln
    ex, ey = bx - ux * hl, by - uy * hl          # head base centre
    d += " L%s %s" % (f(ex), f(ey))
    head = "M%s %s L%s %s L%s %s Z" % (f(ex - uy * hw), f(ey + ux * hw), f(bx), f(by), f(ex + uy * hw), f(ey - ux * hw))
    band = '<path d="%s" fill="none" stroke="%s" stroke-width="%s" stroke-linecap="butt" stroke-linejoin="round"/>'
    tip = '<path d="%s" fill="%s" stroke="%s" stroke-width="1" stroke-linejoin="round"/>'
    svg = band % (d, O, f(w + 2)) + tip % (head, fill, O) + band % (d, fill, f(w))
    return El(svg, band % (d, O, f(w + 2)) + tip % (head, O, O), fill, True)


def mirror_x(G, els):
    for e in els:
        e.tf = "translate(%d 0) scale(-1 1)" % G
    return els


def mirror_y(G, els):
    for e in els:
        e.tf = "translate(0 %d) scale(1 -1)" % G
    return els


# ---------------------------------------------------------------- icons
# Slanted edges run at exactly 45 degrees (or 1:2, 1:3) through cell centres, so
# their keyline is a regular staircase.

def document_open(G):
    if G == 24:
        return [P([(2, 19), (2, 6), (3, 5), (8, 5), (9, 7), (18, 7), (18, 19)], Y_G),
                cast(R(5, 3, 15, 14, WHITE)),
                B(7, 5, 7, 1, GRAY4), B(7, 7, 7, 1, GRAY4),
                P([(2, 19), (5, 10), (21, 10), (18, 19)], Y_W)]
    return [P([(1, 13), (1, 4), (2, 3), (5, 3), (6, 4), (12, 4), (12, 13)], Y_G),
            cast(R(3, 2, 10, 9, WHITE)),
            B(5, 4, 4, 1, GRAY4),
            P([(1, 13), (3, 7), (14, 7), (12, 13)], Y_W)]


def document_save(G):
    if G == 24:
        return [P([(2, 2), (19, 2), (21, 4), (21, 21), (2, 21)], B_G),
                R(7, 2, 16, 8, GRAY2), B(13, 4, 2, 3, GRAY6),
                R(5, 12, 18, 21, WHITE),
                B(7, 14, 10, 1, GRAY4), B(7, 16, 10, 1, GRAY4), B(7, 18, 6, 1, GRAY4)]
    return [P([(1, 1), (12, 1), (14, 3), (14, 14), (1, 14)], B_G),
            R(4, 1, 10, 5, GRAY2), B(8, 2, 1, 3, GRAY6),
            R(3, 8, 12, 14, WHITE),
            B(5, 10, 6, 1, GRAY4), B(5, 12, 4, 1, GRAY4)]


def document_print(G):
    if G == 24:
        return [R(7, 2, 16, 10, WHITE),
                B(9, 4, 6, 1, GRAY4), B(9, 6, 6, 1, GRAY4),
                R(4, 16, 19, 20, GRAY4),
                R(2, 9, 21, 17, GRAY1),
                B(5, 12, 11, 1, O), B(5, 13, 11, 1, GRAY5),
                B(18, 12, 2, 2, GREEN)]
    return [R(4, 1, 11, 7, WHITE),
            B(6, 3, 4, 1, GRAY4),
            R(3, 11, 12, 14, GRAY4),
            R(1, 6, 14, 11, GRAY1),
            B(3, 8, 7, 1, O), B(12, 8, 1, 1, GREEN)]


def go_previous(G):
    if G == 24:
        return [P([(2, 11), (11, 2), (11, 7), (21, 7), (21, 15), (11, 15), (11, 20)], B_C)]
    return [P([(1, 7), (7, 1), (7, 5), (14, 5), (14, 9), (7, 9), (7, 13)], B_C)]


def go_next(G):
    return mirror_x(G, go_previous(G))


def go_home(G):
    if G == 24:
        return [R(15, 3, 17, 9, R_G),
                R(4, 11, 18, 20, WHITE),
                cast(P([(2, 11), (11, 2), (20, 11)], R_G)),
                R(10, 14, 12, 20, B_G),
                R(14, 14, 16, 16, C_W)]
    return [R(9, 2, 11, 5, R_G),
            R(3, 7, 11, 13, WHITE),
            cast(P([(1, 7), (7, 1), (13, 7)], R_G)),
            R(6, 10, 8, 13, B_G)]


def view_refresh(G):
    # A square loop with rounded corners, open at the top right, where the
    # arrowhead points back into the gap.
    if G == 24:
        return [bent_arrow([(19, 13), (19, 19), (5, 19), (5, 7), (20, 7)], 2, 4, 6, B_C, 5)]
    return [bent_arrow([(12.5, 9.5), (12.5, 12.5), (3.5, 12.5), (3.5, 4.5), (13.5, 4.5)], 1, 3, 4, B_C, 3)]


def process_stop(G):
    x = '<path d="%s %s" fill="none" stroke="%%s" stroke-width="%s" stroke-linecap="round"/>'
    if G == 24:
        return [P([(8, 2), (15, 2), (21, 8), (21, 15), (15, 21), (8, 21), (2, 15), (2, 8)], R_G),
                cast(F(x % (line(8.5, 8.5, 15.5, 15.5), line(15.5, 8.5, 8.5, 15.5), "2.6"), WHITE))]
    return [P([(5, 1), (10, 1), (14, 5), (14, 10), (10, 14), (5, 14), (1, 10), (1, 5)], R_G),
            cast(F(x % (line(5.5, 5.5, 10.5, 10.5), line(10.5, 5.5, 5.5, 10.5), "2"), WHITE))]


def _lens(G, inner):
    if G == 24:
        els = [cased([line(15.5, 15.5, 19.5, 19.5)], 2.5, Y_W), C(10, 10, 7.5, GRAY4), C(10, 10, 5.5, GRAY1)]
        if inner == "+":
            els += [B(7, 9, 6, 2, O), B(9, 7, 2, 6, O)]
        elif inner == "-":
            els += [B(7, 9, 6, 2, O)]
        else:
            els += [B(7, 8, 1, 2, WHITE), B(8, 7, 2, 1, WHITE)]
        return els
    els = [cased([line(10.5, 10.5, 13, 13)], 2, Y_W), C(6.5, 6.5, 5, GRAY1)]
    if inner == "+":
        els += [B(4, 6, 5, 1, O), B(6, 4, 1, 5, O)]
    elif inner == "-":
        els += [B(4, 6, 5, 1, O)]
    else:
        els += [B(4, 5, 1, 2, WHITE), B(5, 4, 2, 1, WHITE)]
    return els


def zoom_in(G): return _lens(G, "+")
def zoom_out(G): return _lens(G, "-")
def edit_find(G): return _lens(G, "")


def zoom_fit_best(G):
    if G == 24:
        a, b = 2, 21
        return [cased([line(5.5, 5.5, 8.5, 8.5), line(18.5, 5.5, 15.5, 8.5),
                       line(5.5, 18.5, 8.5, 15.5), line(18.5, 18.5, 15.5, 15.5)], 1.5, B_C),
                P([(a, a), (a + 5, a), (a, a + 5)], B_C), P([(b, a), (b - 5, a), (b, a + 5)], B_C),
                P([(a, b), (a + 5, b), (a, b - 5)], B_C), P([(b, b), (b - 5, b), (b, b - 5)], B_C),
                R(8, 8, 15, 15, WHITE), sunken(B(10, 10, 4, 4, C_W))]
    a, b = 1, 14
    return [P([(a, a), (a + 3, a), (a, a + 3)], B_C), P([(b, a), (b - 3, a), (b, a + 3)], B_C),
            P([(a, b), (a + 3, b), (a, b - 3)], B_C), P([(b, b), (b - 3, b), (b, b - 3)], B_C),
            R(5, 5, 10, 10, WHITE)]


def zoom_original(G):
    if G == 24:
        return [R(2, 5, 21, 18, WHITE),
                B(6, 8, 2, 8, O), B(5, 9, 1, 1, O), B(4, 10, 1, 1, O),
                B(11, 10, 2, 2, O), B(11, 13, 2, 2, O),
                B(17, 8, 2, 8, O), B(16, 9, 1, 1, O), B(15, 10, 1, 1, O)]
    return [R(1, 3, 14, 12, WHITE),
            B(4, 5, 1, 6, O), B(3, 6, 1, 1, O),
            B(7, 7, 2, 1, O), B(7, 9, 2, 1, O),
            B(12, 5, 1, 6, O), B(11, 6, 1, 1, O)]


def zoom_fit_width(G):
    if G == 24:
        return [P([(2, 11), (7, 6), (7, 16)], B_C), P([(20, 11), (15, 6), (15, 16)], B_C),
                cast(R(7, 2, 15, 20, WHITE)),
                B(9, 5, 5, 1, GRAY4), B(9, 8, 5, 1, GRAY4), B(9, 11, 5, 1, GRAY4), B(9, 14, 5, 1, GRAY4),
                B(9, 17, 3, 1, GRAY4)]
    return [P([(1, 7), (4, 4), (4, 10)], B_C), P([(13, 7), (10, 4), (10, 10)], B_C),
            cast(R(4, 1, 10, 13, WHITE)),
            B(6, 4, 3, 1, GRAY4), B(6, 7, 3, 1, GRAY4), B(6, 10, 2, 1, GRAY4)]


def zoom_fit_page(G):
    if G == 24:
        nw = [(2, 2), (7, 2), (7, 4), (4, 4), (4, 7), (2, 7)]
        mx = lambda p: [(23 - x, y) for x, y in p]
        my = lambda p: [(x, 23 - y) for x, y in p]
        return [P(nw, B_C), P(mx(nw), B_C), P(my(nw), B_C), P(mx(my(nw)), B_C),
                P([(7, 6), (13, 6), (16, 9), (16, 17), (7, 17)], WHITE),
                P([(13, 6), (13, 9), (16, 9)], GRAY2),
                B(9, 11, 6, 1, GRAY4), B(9, 13, 6, 1, GRAY4), B(9, 15, 4, 1, GRAY4)]
    els = []
    for x in (1, 11):
        for y in (1, 11):
            els += [B(x, 1 if y == 1 else 13, 4, 2, B_C), B(1 if x == 1 else 13, y, 2, 4, B_C)]
    els += [P([(5, 3), (8, 3), (10, 5), (10, 12), (5, 12)], WHITE),
            B(7, 7, 2, 1, GRAY4), B(7, 9, 2, 1, GRAY4)]
    return els


def object_rotate_left(G):
    # A picture with an arrow that leaves its top edge, turns a quarter and
    # points down beside it. The stem is slim and the head about twice as wide.
    if G == 24:
        return [R(13, 11, 21, 19, WHITE), sunken(B(15, 13, 5, 5, C_W)),
                bent_arrow([(19, 5), (7, 5), (7, 19)], 2, 4, 6, Y_W, 6)]
    return [R(9, 8, 14, 13, WHITE), B(11, 10, 2, 2, C_W),
            bent_arrow([(12, 3.5), (4.5, 3.5), (4.5, 13.5)], 1, 3, 4, Y_W, 3.5)]


def object_rotate_right(G):
    return mirror_x(G, object_rotate_left(G))


def transform_crop(G):
    if G == 24:
        return [sunken(B(8, 8, 8, 8, C_W)),
                P([(5, 2), (7, 2), (7, 16), (21, 16), (21, 18), (5, 18)], Y_W),
                P([(2, 5), (18, 5), (18, 21), (16, 21), (16, 7), (2, 7)], WHITE)]
    return [sunken(B(6, 6, 4, 4, C_W)),
            P([(3, 1), (5, 1), (5, 10), (14, 10), (14, 12), (3, 12)], Y_W),
            P([(1, 3), (12, 3), (12, 14), (10, 14), (10, 5), (1, 5)], WHITE)]


def preferences_desktop_wallpaper(G):
    poly = '<path d="%s" fill="%%s"/>'
    if G == 24:
        return [R(9, 17, 14, 19, GRAY4), R(6, 19, 17, 21, GRAY2),
                R(2, 3, 21, 17, GRAY1),
                sunken(R(4, 5, 19, 15, C_W)),
                B(15, 7, 2, 2, YELLOW),
                F(poly % "M5 15 L5 14 L9 10 L10 10 L12 12 L14 10 L15 10 L19 14 L19 15 Z", G_D),
                B(9, 10, 1, 1, WHITE)]
    return [R(5, 11, 10, 12, GRAY4), R(4, 12, 11, 14, GRAY2),
            R(1, 1, 14, 11, GRAY1),
            sunken(B(3, 3, 10, 7, C_W)),
            B(10, 4, 2, 2, YELLOW),
            F(poly % "M3 10 L3 9 L6 6 L7 6 L9 8 L10 7 L11 7 L13 9 L13 10 Z", G_D)]


def sidebar_outline(G):
    if G == 24:
        els = [R(2, 3, 21, 20, WHITE), B(3, 4, 7, 16, GRAY2), B(10, 4, 1, 16, O)]
        for y in (6, 10, 14):
            els += [B(4, y, 2, 2, O), B(7, y, 2, 2, BLUE)]
        for y in (6, 9, 12, 15):
            els += [B(13, y, 7 if y != 15 else 4, 1, GRAY4)]
        return els
    els = [R(1, 2, 14, 13, WHITE), B(2, 3, 4, 10, GRAY2), B(6, 3, 1, 10, O)]
    for y in (4, 7, 10):
        els += [B(3, y, 1, 1, O), B(4, y, 2, 1, BLUE)]
    for y in (4, 6, 8, 10):
        els += [B(8, y, 5 if y != 10 else 3, 1, GRAY4)]
    return els


def find_previous(G):
    if G == 24:
        return [P([(11, 5), (17, 17), (5, 17)], Y_W)]
    return [P([(7, 3), (11, 11), (3, 11)], Y_W)]


def find_next(G):
    return mirror_y(G, find_previous(G))


def tab_new(G):
    if G == 24:
        return [P([(9, 3), (14, 3), (14, 9), (20, 9), (20, 14), (14, 14), (14, 20), (9, 20), (9, 14), (3, 14),
                   (3, 9), (9, 9)], G_G)]
    return [P([(6, 2), (9, 2), (9, 6), (13, 6), (13, 9), (9, 9), (9, 13), (6, 13), (6, 9), (2, 9), (2, 6),
               (6, 6)], G_G)]


def _cross(lo, hi, w, fill):
    return [cased([line(lo, lo, hi, hi), line(hi, lo, lo, hi)], w, fill)]


def tab_close(G):
    return _cross(7.5, 16.5, 2.4, WHITE) if G == 24 else _cross(5, 11, 1.6, WHITE)


def window_close(G):
    return _cross(6, 18, 3.2, R_G) if G == 24 else _cross(4.2, 11.8, 2.2, R_G)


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

HEAD = ('<?xml version="1.0" encoding="UTF-8"?>\n'
        '<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d">\n')


def _wrap(e, frag):
    return '<g transform="%s">%s</g>' % (e.tf, frag) if e.tf else frag


def svg(name, G):
    body = "\n  ".join(_wrap(e, e.svg) for e in ICONS[name](G))
    return HEAD % (G, G, G, G) + "  <title>%s</title>\n  %s\n</svg>\n" % (name, body)


SS = 8  # supersampling factor for silhouettes


def _silhouette(e, G, px):
    """The element as a px*px grid of booleans: pixels it covers by half or more."""
    from PIL import Image
    doc = HEAD % (G, G, G, G) + _wrap(e, e.mask) + "</svg>"
    raw = subprocess.run(["rsvg-convert", "-w", str(px * SS), "-h", str(px * SS)],
                         input=doc.encode(), check=True, capture_output=True).stdout
    a = Image.open(io.BytesIO(raw)).convert("RGBA").getchannel("A").resize((px, px), Image.BOX)
    v = list(a.tobytes())
    return [[v[y * px + x] >= 128 for x in range(px)] for y in range(px)]


def _erode(m):
    n = len(m)
    inside = lambda x, y: 0 <= x < n and 0 <= y < n and m[y][x]
    return [[m[y][x] and inside(x - 1, y) and inside(x + 1, y) and inside(x, y - 1) and inside(x, y + 1)
             for x in range(n)] for y in range(n)]


def render(name, G, px, png_path):
    from PIL import Image
    out = Image.new("RGBA", (px, px), (0, 0, 0, 0))
    dst = out.load()
    k = px // G                       # keyline, bevel and shadow width
    key = _rgb(O) + (255,)

    def put(x, y, c):
        if c is not None:
            dst[x, y] = _rgb(c if isinstance(c, str) else c[(x + y) & 1]) + (255,)

    for e in ICONS[name](G):
        m = _silhouette(e, G, px)
        at = lambda g, x, y: 0 <= x < px and 0 <= y < px and g[y][x]
        if e.cast:
            for y in range(px):
                for x in range(px):
                    if (at(m, x - k, y - k) and not m[y][x] and (x + y) & 1
                            and dst[x, y][3] and dst[x, y] != key):
                        put(x, y, SHADOW)
        core = m
        if e.outlined:
            for _ in range(k):
                core = _erode(core)
        fill = MIXES.get(e.color, e.color)
        for y in range(px):
            for x in range(px):
                if m[y][x]:
                    put(x, y, fill if core[y][x] else O)
        if e.bevel and e.color in BEVEL:
            light, dark = BEVEL[e.color] if e.bevel == "up" else BEVEL[e.color][::-1]
            for y in range(px):
                for x in range(px):
                    if not core[y][x]:
                        continue
                    tl = any(not at(core, x - i, y) or not at(core, x, y - i) for i in range(1, k + 1))
                    br = any(not at(core, x + i, y) or not at(core, x, y + i) for i in range(1, k + 1))
                    if tl != br:      # parts too thin for both edges stay plain
                        put(x, y, light if tl else dark)
    out.save(png_path)


def main(out):
    for G, sub in ((24, "scalable"), (16, "scalable/compact")):
        os.makedirs(os.path.join(out, sub), exist_ok=True)
        for name in ICONS:
            with open(os.path.join(out, sub, name + ".svg"), "w") as fh:
                fh.write(svg(name, G))
            for mult in (1, 2):
                px = G * mult
                d = os.path.join(out, "%dx%d" % (px, px))
                os.makedirs(d, exist_ok=True)
                render(name, G, px, os.path.join(d, name + ".png"))


if __name__ == "__main__":
    main(sys.argv[1])
