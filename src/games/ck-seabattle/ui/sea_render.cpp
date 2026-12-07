#include "sea_render.hpp"

#include <algorithm>
#include <cmath>

#include "../core/board.hpp"

namespace cksb {

namespace {

const double kPi = 3.14159265358979323846;

// A fixed pseudo-random number in [0,1) for an index, so that every wave has
// its own shape that does not change between frames.
double noise(int i, int salt)
{
    unsigned v = unsigned(i) * 2654435761u + unsigned(salt) * 40503u + 12345u;
    v ^= v >> 13;
    v *= 2246822519u;
    v ^= v >> 16;
    return double(v & 0xFFFFFF) / double(0x1000000);
}

// Time phase that completes `turns` whole turns per water cycle.
double phase(double t, int turns) { return 2 * kPi * turns * t / kWaterCycle; }

struct Wave {
    double k1, k2, a1, a2, p1, p2;
    int n1, n2;
    double at(double x, double t) const
    {
        return a1 * std::sin(k1 * x + phase(t, n1) + p1) + a2 * std::sin(k2 * x - phase(t, n2) + p2);
    }
};

Wave makeWave(int i, int salt, double scale)
{
    Wave w;
    w.k1 = (2 * kPi / (150 + 110 * noise(i, salt + 1))) / scale;
    w.k2 = (2 * kPi / (55 + 50 * noise(i, salt + 2))) / scale;
    w.a1 = (3.2 + 2.6 * noise(i, salt + 3)) * scale;
    w.a2 = (1.0 + 1.3 * noise(i, salt + 4)) * scale;
    w.p1 = 2 * kPi * noise(i, salt + 5);
    w.p2 = 2 * kPi * noise(i, salt + 6);
    w.n1 = 3 + int(3 * noise(i, salt + 7)); // 3..5 turns a minute: slow swell
    w.n2 = 5 + int(4 * noise(i, salt + 8)); // 5..8: quicker ripples
    return w;
}

} // namespace

void drawWater(cairo_t *cr, double w, double h, double scale, double t)
{
    if (scale <= 0) scale = 1;
    cairo_save(cr);
    // The depth gradient never changes, so it is painted once and copied.
    static cairo_surface_t *deepSea = nullptr;
    const int iw = std::max(1, int(std::ceil(w))), ih = std::max(1, int(std::ceil(h)));
    if (!deepSea || cairo_image_surface_get_width(deepSea) != iw || cairo_image_surface_get_height(deepSea) != ih) {
        if (deepSea) cairo_surface_destroy(deepSea);
        deepSea = cairo_image_surface_create(CAIRO_FORMAT_RGB24, iw, ih);
        cairo_t *d = cairo_create(deepSea);
        cairo_pattern_t *deep = cairo_pattern_create_linear(0, 0, 0, h);
        cairo_pattern_add_color_stop_rgb(deep, 0.0, 0.07, 0.36, 0.58);
        cairo_pattern_add_color_stop_rgb(deep, 0.55, 0.04, 0.26, 0.48);
        cairo_pattern_add_color_stop_rgb(deep, 1.0, 0.02, 0.17, 0.38);
        cairo_set_source(d, deep);
        cairo_paint(d);
        cairo_pattern_destroy(deep);
        cairo_destroy(d);
    }
    cairo_set_source_surface(cr, deepSea, 0, 0);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_rectangle(cr, 0, 0, w, h);
    cairo_fill(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    cairo_rectangle(cr, 0, 0, w, h);
    cairo_clip(cr);

    const double spacing = 21 * scale, step = 7 * scale;
    const int bands = int(std::ceil(h / spacing)) + 2;
    for (int i = 0; i < bands; ++i) {
        const Wave top = makeWave(i, 0, scale), bottom = makeWave(i, 100, scale);
        const double y0 = (i - 0.5) * spacing;
        // The band breathes: its thickness swells and shrinks slowly.
        const double thick = spacing * (0.42 + 0.16 * std::sin(phase(t, 2 + i % 3) + 2 * kPi * noise(i, 9)));
        const bool light = i % 2 == 0;

        cairo_new_path(cr);
        for (double x = -step; x <= w + step; x += step) cairo_line_to(cr, x, y0 + top.at(x, t));
        for (double x = w + step; x >= -step; x -= step) cairo_line_to(cr, x, y0 + thick + bottom.at(x, t));
        cairo_close_path(cr);
        if (light) cairo_set_source_rgba(cr, 0.45, 0.78, 0.96, 0.115);
        else cairo_set_source_rgba(cr, 0.0, 0.05, 0.22, 0.14);
        cairo_fill(cr);

        if (light) {
            // A glint of light along the crest; it fades in and out along the wave.
            cairo_set_line_width(cr, std::max(1.0, scale));
            const double seg = 9 * step;
            int n = 0;
            for (double x = -step; x <= w + step; x += seg, ++n) {
                const double a = 0.5 + 0.5 * std::sin(0.013 * x / scale + phase(t, 4) + 2 * kPi * noise(i * 31 + n, 11));
                if (a < 0.35) continue;
                cairo_new_path(cr);
                for (double xx = x; xx <= x + seg + 0.5; xx += step) cairo_line_to(cr, xx, y0 + top.at(xx, t));
                cairo_set_source_rgba(cr, 0.85, 0.96, 1.0, 0.26 * (a - 0.35) / 0.65);
                cairo_stroke(cr);
            }
        }
    }
    cairo_restore(cr);
}

// ---------------------------------------------------------------- ships
//
// A ship is drawn in its own coordinates: it lies along x from the stern at
// 0 to the bow at its length, one cell wide. Every part has a height; with
// zpx > 0 the parts are extruded upwards on the screen, which gives solid
// ships under the isometric view of the sea. With zpx == 0 the same code
// draws the flat top view used on the upright board and in the fleet strips.

namespace {

struct Paint {
    cairo_t *cr;
    bool sunk;
    double zpx; // screen pixels per unit of height; 0: flat
    void rgb(double r, double g, double b, double a = 1.0) const
    {
        if (sunk) {
            // Burnt: dark, with a little rust.
            const double grey = 0.34 * (0.3 * r + 0.6 * g + 0.1 * b);
            r = grey + 0.08;
            g = grey + 0.025;
            b = grey;
        }
        cairo_set_source_rgba(cr, r, g, b, a);
    }
    void ink() const { rgb(0.12, 0.15, 0.19); }
};

// Moves the drawing straight up on the screen by d pixels, whatever the
// current transformation is.
void lift(cairo_t *cr, double d)
{
    double dx = 0, dy = -d;
    cairo_device_to_user_distance(cr, &dx, &dy);
    cairo_translate(cr, dx, dy);
}

// Runs `draw` at height z.
template <class F> void at(const Paint &p, double z, F draw)
{
    cairo_save(p.cr);
    if (p.zpx > 0) lift(p.cr, z * p.zpx);
    draw();
    cairo_restore(p.cr);
}

// A solid part: the outline `path` raised from z0 to z1, its walls darker
// than its top.
template <class F> void solid(const Paint &p, F path, double z0, double z1, double r, double g, double b)
{
    cairo_t *cr = p.cr;
    if (p.zpx > 0) {
        const double d1 = z1 * p.zpx;
        for (double d = z0 * p.zpx; d < d1; d += 1.0) {
            cairo_save(cr);
            lift(cr, d);
            path();
            p.rgb(r * 0.50, g * 0.52, b * 0.58);
            cairo_fill(cr);
            cairo_restore(cr);
        }
    }
    at(p, z1, [&] {
        path();
        p.rgb(r, g, b);
        cairo_fill_preserve(cr);
        p.ink();
        cairo_set_line_width(cr, 0.04);
        cairo_stroke(cr);
    });
}

void roundRect(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -kPi / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, kPi / 2);
    cairo_arc(cr, x + r, y + h - r, r, kPi / 2, kPi);
    cairo_arc(cr, x + r, y + r, r, kPi, 3 * kPi / 2);
    cairo_close_path(cr);
}

// A surface ship's hull: round stern on the left, pointed bow on the right.
void hullPath(cairo_t *cr, double len, double beam, double inset = 0)
{
    const double m = 0.10 + inset, b = beam - inset, tip = len - 0.08 - inset * 2.2;
    cairo_new_path(cr);
    cairo_move_to(cr, m + 0.16, 0.5 - b);
    cairo_curve_to(cr, len * 0.62, 0.5 - b, tip - 0.42, 0.5 - b * 0.82, tip, 0.5);
    cairo_curve_to(cr, tip - 0.42, 0.5 + b * 0.82, len * 0.62, 0.5 + b, m + 0.16, 0.5 + b);
    cairo_curve_to(cr, m - 0.02, 0.5 + b, m - 0.02, 0.5 - b, m + 0.16, 0.5 - b);
    cairo_close_path(cr);
}

const double kDeck = 0.17; // height of the main deck

void hull(const Paint &p, double len, double beam)
{
    cairo_t *cr = p.cr;
    solid(p, [&] { hullPath(cr, len, beam); }, 0, kDeck, 0.52, 0.56, 0.62);
    at(p, kDeck, [&] {
        hullPath(cr, len, beam, 0.07);
        p.rgb(0.74, 0.77, 0.80);
        cairo_fill(cr);
    });
}

// A gun turret with two barrels pointing along the ship (dir +1: to the bow).
void turret(const Paint &p, double x, double r, int dir)
{
    cairo_t *cr = p.cr;
    const double z0 = kDeck, z1 = kDeck + 0.13;
    auto barrels = [&] {
        at(p, (z0 + z1) / 2 + 0.03, [&] {
            p.rgb(0.20, 0.23, 0.27);
            cairo_set_line_width(cr, r * 0.28);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
            for (int s = -1; s <= 1; s += 2) {
                cairo_move_to(cr, x, 0.5 + s * r * 0.38);
                cairo_line_to(cr, x + dir * r * 2.5, 0.5 + s * r * 0.38);
                cairo_stroke(cr);
            }
        });
    };
    // Barrels that point away from the viewer lie behind the turret.
    if (dir < 0) barrels();
    solid(p, [&] { cairo_new_path(cr); cairo_arc(cr, x, 0.5, r, 0, 2 * kPi); }, z0, z1, 0.56, 0.60, 0.65);
    if (dir > 0) barrels();
}

void block(const Paint &p, double x, double y, double w, double h, double r, double grey, double z0, double z1)
{
    cairo_t *cr = p.cr;
    solid(p, [&] { cairo_new_path(cr); roundRect(cr, x, y, w, h, r); }, z0, z1, grey, grey + 0.03, grey + 0.07);
}

void funnel(const Paint &p, double x, double r, double z0, double z1)
{
    cairo_t *cr = p.cr;
    solid(p, [&] { cairo_new_path(cr); cairo_arc(cr, x, 0.5, r, 0, 2 * kPi); }, z0, z1, 0.36, 0.38, 0.42);
    at(p, z1, [&] {
        cairo_arc(cr, x, 0.5, r * 0.55, 0, 2 * kPi);
        p.rgb(0.07, 0.08, 0.10);
        cairo_fill(cr);
    });
}

void carrier(const Paint &p)
{
    cairo_t *cr = p.cr;
    hull(p, 5, 0.36);
    auto deck = [&] {
        cairo_new_path(cr);
        cairo_move_to(cr, 0.22, 0.13);
        cairo_line_to(cr, 3.9, 0.13);
        cairo_line_to(cr, 4.62, 0.33);
        cairo_line_to(cr, 4.62, 0.67);
        cairo_line_to(cr, 3.9, 0.87);
        cairo_line_to(cr, 0.22, 0.87);
        cairo_close_path(cr);
    };
    const double top = kDeck + 0.07;
    solid(p, deck, kDeck, top, 0.34, 0.37, 0.41);
    at(p, top, [&] {
        // Runway markings.
        p.rgb(0.93, 0.93, 0.88);
        cairo_set_line_width(cr, 0.035);
        const double dash[2] = {0.22, 0.16};
        cairo_set_dash(cr, dash, 2, 0);
        cairo_move_to(cr, 0.45, 0.5);
        cairo_line_to(cr, 4.4, 0.5);
        cairo_stroke(cr);
        cairo_set_dash(cr, nullptr, 0, 0);
        p.rgb(0.93, 0.80, 0.25);
        cairo_move_to(cr, 0.4, 0.74);
        cairo_line_to(cr, 3.0, 0.26); // the angled landing strip
        cairo_stroke(cr);
        p.rgb(0.93, 0.93, 0.88);
        cairo_move_to(cr, 0.32, 0.22);
        cairo_line_to(cr, 0.32, 0.78);
        cairo_stroke(cr);
        // Two lifts, flush with the deck.
        for (double lx : {1.25, 3.35}) {
            cairo_rectangle(cr, lx, lx < 2 ? 0.20 : 0.60, 0.42, 0.20);
            p.rgb(0.42, 0.45, 0.49);
            cairo_fill_preserve(cr);
            p.ink();
            cairo_set_line_width(cr, 0.025);
            cairo_stroke(cr);
        }
    });
    // The island at the near side.
    block(p, 2.30, 0.66, 0.85, 0.18, 0.04, 0.66, top, top + 0.26);
    block(p, 2.50, 0.69, 0.32, 0.12, 0.03, 0.74, top + 0.26, top + 0.40);
}

void battleship(const Paint &p)
{
    hull(p, 4, 0.34);
    turret(p, 0.80, 0.19, -1);
    block(p, 1.32, 0.27, 1.0, 0.46, 0.08, 0.60, kDeck, kDeck + 0.15);
    funnel(p, 1.52, 0.11, kDeck + 0.15, kDeck + 0.42);
    block(p, 1.80, 0.34, 0.42, 0.32, 0.06, 0.72, kDeck + 0.15, kDeck + 0.34);
    turret(p, 2.62, 0.19, +1);
    turret(p, 3.12, 0.16, +1);
}

void cruiser(const Paint &p)
{
    hull(p, 3, 0.30);
    turret(p, 0.62, 0.16, -1);
    block(p, 1.02, 0.29, 0.78, 0.42, 0.08, 0.60, kDeck, kDeck + 0.14);
    funnel(p, 1.20, 0.10, kDeck + 0.14, kDeck + 0.38);
    block(p, 1.42, 0.36, 0.32, 0.28, 0.05, 0.72, kDeck + 0.14, kDeck + 0.30);
    turret(p, 2.10, 0.16, +1);
}

void destroyer(const Paint &p)
{
    hull(p, 2, 0.27);
    block(p, 0.50, 0.31, 0.56, 0.38, 0.07, 0.62, kDeck, kDeck + 0.14);
    funnel(p, 0.66, 0.085, kDeck + 0.14, kDeck + 0.34);
    turret(p, 1.36, 0.14, +1);
}

void submarine(const Paint &p)
{
    cairo_t *cr = p.cr;
    const double len = 3, b = 0.22, back = 0.10;
    // Rear fins and bow planes just at the water line.
    at(p, 0.02, [&] {
        p.rgb(0.16, 0.19, 0.22);
        cairo_new_path(cr);
        cairo_move_to(cr, 0.22, 0.5 - 0.30);
        cairo_line_to(cr, 0.50, 0.5 - 0.12);
        cairo_line_to(cr, 0.50, 0.5 + 0.12);
        cairo_line_to(cr, 0.22, 0.5 + 0.30);
        cairo_close_path(cr);
        cairo_fill(cr);
        roundRect(cr, 2.15, 0.5 - 0.33, 0.16, 0.66, 0.05);
        cairo_fill(cr);
    });
    // The cigar-shaped hull, low in the water.
    auto cigar = [&] {
        cairo_new_path(cr);
        cairo_move_to(cr, 0.55, 0.5 - b);
        cairo_curve_to(cr, 1.6, 0.5 - b * 1.12, 2.55, 0.5 - b * 1.05, len - 0.10, 0.5);
        cairo_curve_to(cr, 2.55, 0.5 + b * 1.05, 1.6, 0.5 + b * 1.12, 0.55, 0.5 + b);
        cairo_curve_to(cr, 0.30, 0.5 + b * 0.7, 0.12, 0.5 + 0.05, 0.10, 0.5);
        cairo_curve_to(cr, 0.12, 0.5 - 0.05, 0.30, 0.5 - b * 0.7, 0.55, 0.5 - b);
        cairo_close_path(cr);
    };
    solid(p, cigar, 0, back, 0.25, 0.30, 0.34);
    at(p, back, [&] {
        p.rgb(0.55, 0.62, 0.66, 0.8);
        cairo_set_line_width(cr, 0.03);
        cairo_move_to(cr, 0.6, 0.5);
        cairo_line_to(cr, 2.6, 0.5);
        cairo_stroke(cr);
    });
    // The conning tower with its periscope.
    auto tower = [&] {
        cairo_new_path(cr);
        cairo_save(cr);
        cairo_translate(cr, 1.55, 0.5);
        cairo_scale(cr, 0.40, 0.14);
        cairo_arc(cr, 0, 0, 1, 0, 2 * kPi);
        cairo_restore(cr);
    };
    solid(p, tower, back, back + 0.24, 0.30, 0.35, 0.39);
    solid(p, [&] { cairo_new_path(cr); cairo_arc(cr, 1.68, 0.5, 0.045, 0, 2 * kPi); }, back + 0.24, back + 0.44, 0.80,
          0.84, 0.86);
}

void shipArt(const Paint &p, int type)
{
    switch (type) {
    case Carrier: carrier(p); break;
    case Battleship: battleship(p); break;
    case Cruiser: cruiser(p); break;
    case Submarine: submarine(p); break;
    default: destroyer(p); break;
    }
}

void shipShadow(cairo_t *cr, int type)
{
    if (type == Submarine) {
        cairo_save(cr);
        cairo_translate(cr, 1.5, 0.5);
        cairo_scale(cr, 1.42, 0.25);
        cairo_arc(cr, 0, 0, 1, 0, 2 * kPi);
        cairo_restore(cr);
    } else {
        static const double beam[kShipTypes] = {0.38, 0.34, 0.30, 0.22, 0.27};
        hullPath(cr, shipLength(type), beam[type]);
    }
    cairo_set_source_rgba(cr, 0, 0.02, 0.10, 0.36);
    cairo_fill(cr);
}

} // namespace

void drawShip(cairo_t *cr, int type, double x, double y, double cell, bool horizontal, bool sunk, double alpha,
              double heightPx)
{
    if (type < 0 || type >= kShipTypes || cell <= 0) return;
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, cell, cell);
    if (alpha < 1.0) cairo_push_group(cr);
    // The shadow on the water, in grid directions so it is right for both ways a ship can lie.
    cairo_save(cr);
    cairo_translate(cr, 0.07, 0.07);
    if (!horizontal) {
        cairo_rotate(cr, kPi / 2);
        cairo_scale(cr, 1, -1);
    }
    shipShadow(cr, type);
    cairo_restore(cr);
    if (!horizontal) {
        // The ship runs along y. Mirrored rather than turned, so that the
        // side of the ship that faces the viewer stays the same.
        cairo_rotate(cr, kPi / 2);
        cairo_scale(cr, 1, -1);
    }
    shipArt(Paint{cr, sunk, heightPx}, type);
    if (alpha < 1.0) {
        cairo_pop_group_to_source(cr);
        cairo_paint_with_alpha(cr, alpha);
    }
    cairo_restore(cr);
}

// ---------------------------------------------------------------- marks

void drawMiss(cairo_t *cr, double cx, double cy, double cell)
{
    cairo_save(cr);
    cairo_new_path(cr);
    cairo_set_line_width(cr, std::max(1.0, cell * 0.05));
    cairo_arc(cr, cx, cy, cell * 0.30, 0, 2 * kPi);
    cairo_set_source_rgba(cr, 0.90, 0.97, 1.0, 0.45);
    cairo_stroke(cr);
    cairo_arc(cr, cx, cy, cell * 0.19, 0, 2 * kPi);
    cairo_set_source_rgba(cr, 0.90, 0.97, 1.0, 0.75);
    cairo_stroke(cr);
    cairo_arc(cr, cx, cy, cell * 0.085, 0, 2 * kPi);
    cairo_set_source_rgba(cr, 0.96, 0.99, 1.0, 0.95);
    cairo_fill(cr);
    cairo_restore(cr);
}

void drawHit(cairo_t *cr, double cx, double cy, double cell, double t, bool sunk)
{
    cairo_save(cr);
    cairo_translate(cr, cx, cy);
    // Every cell flickers on its own.
    const double own = 6.28 * noise(int(cx * 7 + cy * 13), 3);
    const double flick = 1.0 + 0.09 * std::sin(t * 7.0 + own) + 0.05 * std::sin(t * 11.0 + 2 * own);
    const double r = cell * (sunk ? 0.24 : 0.31) * flick;
    cairo_arc(cr, 0, 0, cell * 0.36, 0, 2 * kPi);
    cairo_set_source_rgba(cr, 0.08, 0.03, 0.02, sunk ? 0.45 : 0.62);
    cairo_fill(cr);
    // A jagged flame: an eight-pointed star that turns slowly.
    cairo_rotate(cr, 0.35 * std::sin(t * 1.7 + own));
    cairo_new_path(cr);
    for (int i = 0; i < 16; ++i) {
        const double a = i * kPi / 8, rr = i % 2 == 0 ? r : r * 0.55;
        cairo_line_to(cr, rr * std::cos(a), rr * std::sin(a));
    }
    cairo_close_path(cr);
    cairo_pattern_t *g = cairo_pattern_create_radial(0, 0, 0, 0, 0, r);
    cairo_pattern_add_color_stop_rgba(g, 0.0, 1.0, 0.95, 0.55, 1.0);
    cairo_pattern_add_color_stop_rgba(g, 0.45, 1.0, 0.62, 0.10, 1.0);
    cairo_pattern_add_color_stop_rgba(g, 1.0, 0.85, 0.10, 0.05, sunk ? 0.75 : 0.95);
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
    cairo_restore(cr);
}

void drawSplash(cairo_t *cr, double cx, double cy, double cell, double p)
{
    p = std::clamp(p, 0.0, 1.0);
    cairo_save(cr);
    cairo_set_line_width(cr, std::max(1.0, cell * 0.07 * (1 - p) + 1));
    for (int ring = 0; ring < 2; ++ring) {
        const double q = p - ring * 0.25;
        if (q <= 0) continue;
        cairo_new_path(cr);
        cairo_arc(cr, cx, cy, cell * (0.10 + 0.62 * q), 0, 2 * kPi);
        cairo_set_source_rgba(cr, 0.92, 0.98, 1.0, 0.9 * (1 - q));
        cairo_stroke(cr);
    }
    // Drops thrown up and outwards.
    for (int i = 0; i < 7; ++i) {
        const double a = i * 2 * kPi / 7 + 0.4, d = cell * (0.12 + 0.55 * p);
        cairo_arc(cr, cx + d * std::cos(a), cy + d * std::sin(a) - cell * 0.25 * std::sin(kPi * p),
                  cell * 0.05 * (1 - p) + 0.6, 0, 2 * kPi);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.9 * (1 - p));
        cairo_fill(cr);
    }
    cairo_restore(cr);
}

void drawExplosion(cairo_t *cr, double cx, double cy, double cell, double p)
{
    p = std::clamp(p, 0.0, 1.0);
    cairo_save(cr);
    const double r = cell * (0.25 + 0.85 * std::sqrt(p));
    cairo_pattern_t *g = cairo_pattern_create_radial(cx, cy, 0, cx, cy, r);
    cairo_pattern_add_color_stop_rgba(g, 0.0, 1.0, 1.0, 0.85, 0.95 * (1 - p));
    cairo_pattern_add_color_stop_rgba(g, 0.4, 1.0, 0.70, 0.15, 0.85 * (1 - p));
    cairo_pattern_add_color_stop_rgba(g, 1.0, 0.80, 0.10, 0.02, 0.0);
    cairo_set_source(cr, g);
    cairo_arc(cr, cx, cy, r, 0, 2 * kPi);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
    cairo_arc(cr, cx, cy, r * 0.92, 0, 2 * kPi);
    cairo_set_line_width(cr, std::max(1.0, cell * 0.06));
    cairo_set_source_rgba(cr, 1.0, 0.9, 0.6, 0.7 * (1 - p));
    cairo_stroke(cr);
    cairo_restore(cr);
}

} // namespace cksb
