#include "board_view.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "sea_render.hpp"

namespace cksb {

namespace {

const double kPi = 3.14159265358979323846;

// Layout in base units. The sea is seen from the front and a little from
// above: its near edge is kA wide per cell, and everything shrinks with the
// distance (a simple perspective with its vanishing point high above the
// picture). The target board stands upright behind the far edge, facing the
// viewer.
const double kA = 46;                 // width of a cell at the near edge
const double kK = 0.0282;             // shrinking per cell of distance: the far edge is 0.78 as wide
const double kCx = 380;               // middle of the picture
const double kNearY = 572;            // the near edge of the sea
const double kSpan = 1227;            // from the vanishing point down to the near edge
const double kBW = 28, kBH = 22;      // a cell of the board
const double kBoardX = kCx - kSize * kBW / 2;
const double kBoardY = 52;
const double kShipHeight = 1.25;      // ship heights are in cell widths

// How large things are at sea row fy (1 at the near edge).
double shrink(double fy) { return 1.0 / (1.0 + kK * (kSize - fy)); }

// A fixed pseudo-random number in [0,1) per cell.
double cellNoise(int x, int y, int salt)
{
    unsigned v = unsigned(x) * 73856093u ^ unsigned(y) * 19349663u ^ unsigned(salt) * 83492791u;
    v ^= v >> 13;
    v *= 2246822519u;
    v ^= v >> 16;
    return double(v & 0xFFFF) / 65536.0;
}

// Strokes the current path with a line width in pixels, whatever the
// transformation was while the path was built.
void strokePx(cairo_t *cr, double width)
{
    cairo_save(cr);
    cairo_identity_matrix(cr);
    cairo_set_line_width(cr, width);
    cairo_stroke(cr);
    cairo_restore(cr);
}

} // namespace

void BoardView::resize(int w, int h)
{
    w_ = std::max(1, w);
    h_ = std::max(1, h);
    unit_ = std::max(0.25, std::min(w_ / kBaseW, h_ / kBaseH));
    ox_ = std::floor((w_ - kBaseW * unit_) / 2);
    oy_ = std::floor((h_ - kBaseH * unit_) / 2);
}

void BoardView::setColors(const double background[3], const double foreground[3])
{
    for (int i = 0; i < 3; ++i) {
        bg_[i] = background[i];
        fg_[i] = foreground[i];
    }
    staticKey_.clear(); // the texts are part of the kept picture
}

void BoardView::animatedRect(int &x, int &y, int &w, int &h) const
{
    double lx, ly, rx, ry, fx, fy;
    seaPoint(0, kSize, lx, ly);
    seaPoint(kSize, kSize, rx, ry);
    seaPoint(0, 0, fx, fy);
    // Smoke rises about two cells and drifts one cell to the right.
    const double c = kA * unit_;
    x = std::max(0, int(std::floor(lx - c * 0.5)));
    y = std::max(0, int(std::floor(fy - c * 2.4)));
    w = std::min(w_, int(std::ceil(rx + c * 1.3))) - x;
    h = std::min(h_, int(std::ceil(ly + 4))) - y;
}

// The outline of the sea.
void BoardView::seaPath(cairo_t *cr) const
{
    double px, py;
    cairo_new_path(cr);
    for (const auto &c : {std::pair<double, double>{0, 0}, {kSize, 0}, {kSize, kSize}, {0, kSize}}) {
        seaPoint(c.first, c.second, px, py);
        cairo_line_to(cr, px, py);
    }
    cairo_close_path(cr);
}

void BoardView::preferredSize(int &w, int &h) const
{
    w = int(std::lround(kBaseW * uiScale_));
    h = int(std::lround(kBaseH * uiScale_));
}

void BoardView::seaPoint(double fx, double fy, double &px, double &py) const
{
    const double k = shrink(fy);
    px = ox_ + (kCx + (fx - kSize / 2.0) * kA * k) * unit_;
    py = oy_ + (kNearY - kSpan + kSpan * k) * unit_;
}

void BoardView::seaAt(double px, double py, double &fx, double &fy) const
{
    double k = ((py - oy_) / unit_ - (kNearY - kSpan)) / kSpan;
    k = std::clamp(k, 0.3, 3.0); // far above or below the sea: still a number
    fy = kSize - (1.0 / k - 1.0) / kK;
    fx = kSize / 2.0 + ((px - ox_) / unit_ - kCx) / (kA * k);
}

void BoardView::boardPoint(double bx, double by, double &px, double &py) const
{
    px = ox_ + (kBoardX + bx * kBW) * unit_;
    py = oy_ + (kBoardY + by * kBH) * unit_;
}

void BoardView::boardAt(double px, double py, double &bx, double &by) const
{
    bx = ((px - ox_) / unit_ - kBoardX) / kBW;
    by = ((py - oy_) / unit_ - kBoardY) / kBH;
}

// Maps the rectangle of sea cells (x, y)-(x+w, y+h) to coordinates (0,0)-(w,h).
// The mapping is a parallelogram that agrees with the perspective along the
// rectangle's middle lines, which is close enough for something of ship size.
void BoardView::seaMatrix(cairo_t *cr, double x, double y, double w, double h) const
{
    double ax, ay, bx, by, lx, ly, rx, ry;
    seaPoint(x + w / 2, y, ax, ay);     // middle of the far side
    seaPoint(x + w / 2, y + h, bx, by); // middle of the near side
    seaPoint(x, y + h / 2, lx, ly);
    seaPoint(x + w, y + h / 2, rx, ry);
    cairo_matrix_t m;
    cairo_matrix_init(&m, (rx - lx) / w, 0, (bx - ax) / h, (by - ay) / h, 0, 0);
    m.x0 = ax - m.xx * w / 2;
    m.y0 = ay;
    cairo_transform(cr, &m);
}

void BoardView::boardMatrix(cairo_t *cr) const
{
    cairo_matrix_t m;
    cairo_matrix_init(&m, kBW * unit_, 0, 0, kBH * unit_, ox_ + kBoardX * unit_, oy_ + kBoardY * unit_);
    cairo_transform(cr, &m);
}

// Pixels per cell width at sea row fy.
double BoardView::cellPx(double fy) const { return kA * shrink(fy) * unit_; }

bool BoardView::cellAt(double px, double py, int &grid, int &x, int &y) const
{
    double a, b;
    boardAt(px, py, a, b);
    if (a >= 0 && b >= 0 && a < kSize && b < kSize) {
        grid = 1;
        x = int(a);
        y = int(b);
        return true;
    }
    seaAt(px, py, a, b);
    if (a >= 0 && b >= 0 && a < kSize && b < kSize) {
        grid = 0;
        x = int(a);
        y = int(b);
        return true;
    }
    return false;
}

bool BoardView::snapShip(double px, double py, int grab, bool horizontal, int &x, int &y) const
{
    double fx, fy;
    seaAt(px, py, fx, fy);
    if (fx < -1.0 || fy < -1.0 || fx > kSize + 1.0 || fy > kSize + 1.0) return false;
    x = int(std::floor(fx)) - (horizontal ? grab : 0);
    y = int(std::floor(fy)) - (horizontal ? 0 : grab);
    return true;
}

void BoardView::trayPos(int type, double &fx, double &fy) const
{
    // Two ships wait at the left of the sea, three at the right.
    static const double pos[kShipTypes][2] = {{-1.6, 4.6}, {-2.9, 5.6}, {10.6, 6.6}, {11.9, 6.6}, {10.6, 3.4}};
    fx = pos[type][0];
    fy = pos[type][1];
}

int BoardView::trayShipAt(const Board &own, double px, double py) const
{
    double fx, fy;
    seaAt(px, py, fx, fy);
    for (int t = 0; t < kShipTypes; ++t) {
        if (own.ship(t).placed) continue;
        double x, y;
        trayPos(t, x, y);
        if (fx >= x - 0.15 && fx < x + 1.15 && fy >= y - 0.1 && fy < y + shipLength(t) + 0.1) return t;
    }
    return -1;
}

void BoardView::text(cairo_t *cr, const std::string &s, double x, double y, double size, bool bold, double align,
                     double alpha) const
{
    cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, size);
    cairo_text_extents_t e;
    cairo_text_extents(cr, s.c_str(), &e);
    const double tx = std::round(x - align * e.x_advance), ty = std::round(y);
    cairo_set_source_rgba(cr, fg_[0], fg_[1], fg_[2], alpha);
    cairo_move_to(cr, tx, ty);
    cairo_show_text(cr, s.c_str());
    cairo_new_path(cr); // show_text leaves a current point behind
}

// The fleet as a row of small flat ships; the sunk ones burnt and crossed out.
void BoardView::paintStrip(cairo_t *cr, double x, double y, const Scene &scene, bool enemy) const
{
    const double u = unit_, sc = 8 * u;
    for (int t = 0; t < kShipTypes; ++t) {
        bool sunk = false;
        if (!enemy) sunk = scene.own && scene.own->ship(t).sunk();
        else sunk = (scene.track && scene.track->sunk(t)) || (scene.foeReveal && scene.foeReveal->ship(t).sunk());
        const double len = shipLength(t) * sc;
        drawShip(cr, t, x, y, sc, true, sunk);
        if (sunk) {
            cairo_set_source_rgba(cr, 1.0, 0.30, 0.18, 0.95);
            cairo_set_line_width(cr, std::max(1.5, 1.8 * u));
            cairo_move_to(cr, x + 1 * u, y + sc);
            cairo_line_to(cr, x + len - 1 * u, y);
            cairo_stroke(cr);
        }
        x += len + 9 * u;
    }
}

// ---------------------------------------------------------------- the sea

void BoardView::paintSea(cairo_t *cr, const Scene &scene) const
{
    const double u = unit_;
    double px, py;

    // The water itself is painted below this picture; here a fine grid and
    // a dark rim like the edge of a basin.
    seaPath(cr);
    cairo_set_source_rgb(cr, 0.05, 0.13, 0.26);
    cairo_set_line_width(cr, std::max(2.0, std::floor(3 * u)));
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_stroke(cr);
    for (int i = 1; i < kSize; ++i) {
        seaPoint(i, 0, px, py);
        cairo_move_to(cr, px, py);
        seaPoint(i, kSize, px, py);
        cairo_line_to(cr, px, py);
        seaPoint(0, i, px, py);
        cairo_move_to(cr, px, std::floor(py) + 0.5);
        seaPoint(kSize, i, px, py);
        cairo_line_to(cr, px, std::floor(py) + 0.5);
    }
    cairo_set_source_rgba(cr, 1, 1, 1, 0.22);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    // Letters along the near edge, numbers down the left edge.
    for (int i = 0; i < kSize; ++i) {
        seaPoint(i + 0.5, kSize, px, py);
        text(cr, std::string(1, char('A' + i)), px, py + 17 * u, 12 * u, true, 0.5, 0.9);
        seaPoint(-0.38, i + 0.5, px, py);
        text(cr, std::to_string(i + 1), px, py + 4 * u, 12 * u * shrink(i + 0.5), true, 0.5, 0.9);
    }
    if (!scene.own) return;
    const Board &own = *scene.own;

    // Marks that lie on the water: misses, the last shot, and a red frame
    // around every cell where a ship was hit.
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const Cell k = own.shot(x, y);
            const bool last = scene.lastX[0] == x && scene.lastY[0] == y;
            if (k == Cell::Unknown && !last) continue;
            cairo_save(cr);
            seaMatrix(cr, x, y, 1, 1);
            if (k == Cell::Miss) {
                for (double r : {0.34, 0.21}) {
                    cairo_new_path(cr);
                    cairo_arc(cr, 0.5, 0.5, r, 0, 2 * kPi);
                    cairo_set_source_rgba(cr, 0.92, 0.98, 1.0, r > 0.3 ? 0.50 : 0.80);
                    strokePx(cr, std::max(1.0, 1.3 * u));
                }
                cairo_arc(cr, 0.5, 0.5, 0.09, 0, 2 * kPi);
                cairo_set_source_rgba(cr, 0.97, 1.0, 1.0, 0.95);
                cairo_fill(cr);
            } else if (k == Cell::Hit || k == Cell::Sunk) {
                cairo_rectangle(cr, 0.04, 0.04, 0.92, 0.92);
                cairo_set_source_rgba(cr, 1.0, 0.16, 0.10, 0.22);
                cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, 1.0, 0.25, 0.15, 0.95);
                strokePx(cr, std::max(1.5, 1.8 * u));
            }
            if (last) {
                cairo_rectangle(cr, 0.10, 0.10, 0.80, 0.80);
                cairo_set_source_rgba(cr, 1.0, 0.92, 0.35, 0.95);
                strokePx(cr, std::max(1.0, 1.5 * u));
            }
            cairo_restore(cr);
        }

    // The ships, far ones first.
    struct Item {
        int type;
        double x, y;
        bool horizontal, sunk;
        double depth;
    };
    std::vector<Item> items;
    for (int ty = 0; ty < kShipTypes; ++ty) {
        const Ship &s = own.ship(ty);
        if (ty == scene.dragType) continue;
        if (s.placed) {
            items.push_back({ty, double(s.x), double(s.y), s.horizontal, s.sunk(),
                             s.y + (s.horizontal ? 1.0 : s.length())});
        } else if (scene.placing) {
            double fx, fy;
            trayPos(ty, fx, fy);
            items.push_back({ty, fx, fy, false, false, fy + shipLength(ty)});
        }
    }
    std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.depth < b.depth; });
    for (const Item &it : items) paintShip(cr, it.type, it.x, it.y, it.horizontal, it.sunk, 1.0);
}

// One solid ship with its first cell at sea cell (x, y).
void BoardView::paintShip(cairo_t *cr, int type, double x, double y, bool horizontal, bool sunk, double alpha) const
{
    const int len = shipLength(type);
    const double w = horizontal ? len : 1, h = horizontal ? 1 : len;
    cairo_save(cr);
    seaMatrix(cr, x, y, w, h);
    // A sunk ship lies deep in the water.
    drawShip(cr, type, 0, 0, 1.0, horizontal, sunk, alpha, cellPx(y + h / 2) * kShipHeight * (sunk ? 0.45 : 1.0));
    cairo_restore(cr);
}

// The ship in the hand while placing, and where it would land.
void BoardView::paintDrag(cairo_t *cr, const Scene &scene) const
{
    if (scene.dragType < 0) return;
    const int len = shipLength(scene.dragType);
    if (scene.dragSnapped) {
        // Mark the cells inside the sea that the ship would cover.
        for (int i = 0; i < len; ++i) {
            const int x = scene.dragHorizontal ? scene.dragX + i : scene.dragX;
            const int y = scene.dragHorizontal ? scene.dragY : scene.dragY + i;
            if (!inGrid(x, y)) continue;
            cairo_save(cr);
            seaMatrix(cr, x, y, 1, 1);
            cairo_rectangle(cr, 0, 0, 1, 1);
            if (scene.dragValid) cairo_set_source_rgba(cr, 0.35, 1.0, 0.45, 0.30);
            else cairo_set_source_rgba(cr, 1.0, 0.20, 0.15, 0.45);
            cairo_fill(cr);
            cairo_restore(cr);
        }
    }
    const double x = scene.dragSnapped ? scene.dragX : scene.dragFx, y = scene.dragSnapped ? scene.dragY : scene.dragFy;
    paintShip(cr, scene.dragType, x, y, scene.dragHorizontal, false, scene.dragSnapped && !scene.dragValid ? 0.55 : 0.92);
}

// Damage on the ships: a burnt hole in the deck, fire, and smoke that drifts
// away. Far cells first.
void BoardView::paintDamage(cairo_t *cr, const Scene &scene, double t) const
{
    if (!scene.own) return;
    const Board &own = *scene.own;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const Cell k = own.shot(x, y);
            if (k != Cell::Hit && k != Cell::Sunk) continue;
            const bool sunk = k == Cell::Sunk;
            const double c = cellPx(y + 0.5);
            double px, py;
            seaPoint(x + 0.5, y + 0.5, px, py);
            const double deck = c * (sunk ? 0.08 : 0.19) * kShipHeight;
            // The hole: a dark ragged patch lying on the deck.
            cairo_save(cr);
            cairo_translate(cr, px, py - deck);
            cairo_scale(cr, 1, 0.55);
            cairo_new_path(cr);
            for (int i = 0; i < 12; ++i) {
                const double a = i * kPi / 6, r = c * (0.26 + 0.11 * cellNoise(x * 12 + i, y, 5));
                cairo_line_to(cr, r * std::cos(a), r * std::sin(a));
            }
            cairo_close_path(cr);
            cairo_set_source_rgba(cr, 0.05, 0.03, 0.03, 0.88);
            cairo_fill(cr);
            cairo_arc(cr, 0, 0, c * 0.14, 0, 2 * kPi);
            cairo_set_source_rgba(cr, 0.75, 0.20, 0.05, 0.9);
            cairo_fill(cr);
            cairo_restore(cr);
            // Smoke: puffs that rise, grow, drift to the right and fade.
            const double own0 = cellNoise(x, y, 1);
            const int puffs = sunk ? 3 : 4;
            for (int i = 0; i < puffs; ++i) {
                double q = std::fmod(t * 0.33 + own0 + double(i) / puffs, 1.0);
                if (q < 0) q += 1;
                const double rise = c * (0.25 + 1.5 * q), drift = c * 0.5 * q * q;
                const double r = c * (0.12 + 0.26 * q);
                const double grey = sunk ? 0.30 + 0.15 * q : 0.42 + 0.25 * q;
                cairo_arc(cr, px + drift + c * 0.07 * std::sin(6.28 * (q + own0 + i * 0.3)), py - deck - rise, r, 0,
                          2 * kPi);
                cairo_set_source_rgba(cr, grey, grey, grey + 0.02, 0.55 * (1 - q) * (q < 0.1 ? q * 10 : 1));
                cairo_fill(cr);
            }
            drawHit(cr, px, py - deck - c * (sunk ? 0.10 : 0.22), c * (sunk ? 0.7 : 1.0), t, sunk);
        }
}

// ---------------------------------------------------------------- the target board

void BoardView::paintBoard(cairo_t *cr, const Scene &scene) const
{
    const double u = unit_;
    const double m = 0.45; // frame around the grid, in cells
    double x0, y0, x1, y1, x2, y2, x3, y3;
    boardPoint(-m, -m, x0, y0);               // top left
    boardPoint(kSize + m, -m, x1, y1);        // top right
    boardPoint(kSize + m, kSize + m, x2, y2); // bottom right
    boardPoint(-m, kSize + m, x3, y3);        // bottom left
    const double tx = 6 * u, ty = -6 * u;     // thickness: the back is up and to the right

    // Its feet and its shadow on the water.
    {
        double fx0, fy0;
        seaPoint(0, -0.55, fx0, fy0);
        cairo_rectangle(cr, x3, y3, x2 - x3, std::max(2.0, fy0 - y3 + 3 * u));
        cairo_set_source_rgba(cr, 0, 0.02, 0.10, 0.30);
        cairo_fill(cr);
        for (double fx : {x3 + (x2 - x3) * 0.10, x3 + (x2 - x3) * 0.90}) {
            cairo_rectangle(cr, fx - 5 * u, y3 - 1, 10 * u, fy0 - y3 + 1);
            cairo_set_source_rgb(cr, 0.30, 0.36, 0.45);
            cairo_fill(cr);
        }
    }

    // Top and right edge, then the face.
    cairo_new_path(cr);
    cairo_move_to(cr, x0, y0);
    cairo_line_to(cr, x1, y1);
    cairo_line_to(cr, x1 + tx, y1 + ty);
    cairo_line_to(cr, x0 + tx, y0 + ty);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, 0.46, 0.52, 0.60);
    cairo_fill(cr);
    cairo_new_path(cr);
    cairo_move_to(cr, x1, y1);
    cairo_line_to(cr, x2, y2);
    cairo_line_to(cr, x2 + tx, y2 + ty);
    cairo_line_to(cr, x1 + tx, y1 + ty);
    cairo_close_path(cr);
    cairo_set_source_rgb(cr, 0.20, 0.25, 0.33);
    cairo_fill(cr);

    cairo_new_path(cr);
    cairo_move_to(cr, x0, y0);
    cairo_line_to(cr, x1, y1);
    cairo_line_to(cr, x2, y2);
    cairo_line_to(cr, x3, y3);
    cairo_close_path(cr);
    cairo_pattern_t *g = cairo_pattern_create_linear(x0, y0, x3, y2);
    cairo_pattern_add_color_stop_rgba(g, 0, 0.11, 0.20, 0.34, 0.96);
    cairo_pattern_add_color_stop_rgba(g, 1, 0.04, 0.09, 0.19, 0.96);
    cairo_set_source(cr, g);
    cairo_fill_preserve(cr);
    cairo_pattern_destroy(g);
    cairo_set_source_rgb(cr, 0.60, 0.68, 0.78);
    cairo_set_line_width(cr, std::max(1.0, 1.5 * u));
    cairo_stroke(cr);

    // Grid and peg holes.
    cairo_save(cr);
    boardMatrix(cr);
    for (int i = 0; i <= kSize; ++i) {
        cairo_move_to(cr, i, 0);
        cairo_line_to(cr, i, kSize);
        cairo_move_to(cr, 0, i);
        cairo_line_to(cr, kSize, i);
    }
    cairo_set_source_rgba(cr, 0.55, 0.80, 1.0, 0.34);
    strokePx(cr, 1);
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            cairo_new_sub_path(cr);
            cairo_arc(cr, x + 0.5, y + 0.5, 0.07, 0, 2 * kPi);
        }
    cairo_set_source_rgba(cr, 0, 0.02, 0.06, 0.75);
    cairo_fill(cr);

    // Ships that are known: sunk ones, or all of them when the fleet is shown.
    for (int ty = 0; ty < kShipTypes; ++ty) {
        const Ship *s = nullptr;
        bool sunk = false;
        if (scene.track && scene.track->sunk(ty)) {
            s = &scene.track->sunkShip(ty);
            sunk = true;
        } else if (scene.foeReveal && scene.foeReveal->ship(ty).placed) {
            s = &scene.foeReveal->ship(ty);
            sunk = s->sunk();
        }
        if (!s) continue;
        drawShip(cr, ty, s->x, s->y, 1.0, s->horizontal, false, sunk ? 0.80 : 0.95);
        if (sunk) {
            cairo_new_path(cr);
            cairo_rectangle(cr, s->x + 0.06, s->y + 0.06, (s->horizontal ? s->length() : 1) - 0.12,
                            (s->horizontal ? 1 : s->length()) - 0.12);
            cairo_set_source_rgba(cr, 1.0, 0.20, 0.12, 0.20);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, 1.0, 0.30, 0.18, 0.95);
            strokePx(cr, std::max(1.5, 1.8 * u));
        }
    }
    cairo_restore(cr);

    // Pegs: white for a miss, red for a hit. They stick out of the board, so
    // they are drawn round, with a small shadow and a highlight.
    if (scene.track) {
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) {
                const Cell k = scene.track->at(x, y);
                if (k == Cell::Unknown) continue;
                double px, py;
                boardPoint(x + 0.5, y + 0.5, px, py);
                const bool hit = k != Cell::Miss;
                const double r = kBH * u * (hit ? 0.34 : 0.26);
                cairo_arc(cr, px + 1.5 * u, py + 2 * u, r, 0, 2 * kPi);
                cairo_set_source_rgba(cr, 0, 0, 0.05, 0.45);
                cairo_fill(cr);
                cairo_pattern_t *pg = cairo_pattern_create_radial(px - r * 0.35, py - r * 0.4, r * 0.1, px, py, r);
                if (hit) {
                    cairo_pattern_add_color_stop_rgb(pg, 0, 1.0, 0.72, 0.60);
                    cairo_pattern_add_color_stop_rgb(pg, 0.45, 0.93, 0.16, 0.10);
                    cairo_pattern_add_color_stop_rgb(pg, 1, 0.50, 0.04, 0.04);
                } else {
                    cairo_pattern_add_color_stop_rgb(pg, 0, 1.0, 1.0, 1.0);
                    cairo_pattern_add_color_stop_rgb(pg, 0.6, 0.86, 0.90, 0.95);
                    cairo_pattern_add_color_stop_rgb(pg, 1, 0.52, 0.60, 0.70);
                }
                cairo_set_source(cr, pg);
                cairo_arc(cr, px, py, r, 0, 2 * kPi);
                cairo_fill(cr);
                cairo_pattern_destroy(pg);
            }
    }

    // Letters above, numbers at the left.
    for (int i = 0; i < kSize; ++i) {
        double px, py;
        boardPoint(i + 0.5, -m - 0.50, px, py);
        text(cr, std::string(1, char('A' + i)), px, py + 4 * u, 11.5 * u, true, 0.5, 0.9);
        boardPoint(-m - 0.50, i + 0.5, px, py);
        text(cr, std::to_string(i + 1), px, py + 4 * u, 11.5 * u, true, 0.5, 0.9);
    }

    // The last shot and the aiming cursor.
    cairo_save(cr);
    boardMatrix(cr);
    if (inGrid(scene.lastX[1], scene.lastY[1])) {
        cairo_rectangle(cr, scene.lastX[1] + 0.06, scene.lastY[1] + 0.06, 0.88, 0.88);
        cairo_set_source_rgba(cr, 1.0, 0.92, 0.35, 0.95);
        strokePx(cr, std::max(1.0, 1.5 * u));
    }
    cairo_restore(cr);
}

// The cross hairs on the target board.
void BoardView::paintAim(cairo_t *cr, const Scene &scene) const
{
    const double u = unit_;
    cairo_save(cr);
    boardMatrix(cr);
    if (inGrid(scene.aimX, scene.aimY)) {
        const double x = scene.aimX, y = scene.aimY;
        cairo_rectangle(cr, x + 0.03, y + 0.03, 0.94, 0.94);
        if (scene.aimOpen) {
            cairo_set_source_rgba(cr, 1.0, 0.95, 0.4, 0.22);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, 1.0, 0.95, 0.4, 1.0);
        } else {
            cairo_set_source_rgba(cr, 1.0, 0.35, 0.25, 0.9);
        }
        strokePx(cr, std::max(1.5, 2 * u));
        if (scene.aimOpen) {
            cairo_new_path(cr);
            cairo_arc(cr, x + 0.5, y + 0.5, 0.24, 0, 2 * kPi);
            cairo_move_to(cr, x + 0.12, y + 0.5);
            cairo_line_to(cr, x + 0.88, y + 0.5);
            cairo_move_to(cr, x + 0.5, y + 0.12);
            cairo_line_to(cr, x + 0.5, y + 0.88);
            strokePx(cr, std::max(1.0, 1.5 * u));
        }
    }
    cairo_restore(cr);
}

// ---------------------------------------------------------------- everything

// Everything that only changes when the game does: the board with its pegs,
// the sea grid with marks and ships, and the texts.
void BoardView::paintStatic(cairo_t *cr, const Scene &scene) const
{
    const double u = unit_;
    paintBoard(cr, scene);
    paintSea(cr, scene);

    // Top left: what the upright board shows, or how to place the ships.
    double y = oy_ + 30 * u;
    const double left = ox_ + 18 * u;
    text(cr, scene.targetTitle, left, y, 16 * u, true, 0.0);
    if (scene.placing) {
        y += 21 * u;
        for (const std::string &line : scene.hintLines) {
            text(cr, line, left, y, 11.5 * u, false, 0.0, 0.94);
            y += 15.5 * u;
        }
    } else {
        paintStrip(cr, left, y + 12 * u, scene, true);
    }
    // Bottom left: the own fleet.
    const double top = oy_ + (kBaseH - 46) * u;
    paintStrip(cr, left, top, scene, false);
    text(cr, scene.ownTitle, left, top + 8 * u + 24 * u, 16 * u, true, 0.0);
}

// A text that changes exactly when the static picture has to be painted again.
std::string BoardView::staticKey(const Scene &scene) const
{
    std::string k = std::to_string(w_) + "x" + std::to_string(h_) + "|" + scene.ownTitle + "|" + scene.targetTitle + "|";
    for (const std::string &l : scene.hintLines) k += l + "|";
    k += scene.placing ? 'P' : 'B';
    k += char('a' + scene.dragType + 1);
    for (int g = 0; g < 2; ++g) k += std::to_string(scene.lastX[g]) + "," + std::to_string(scene.lastY[g]) + ";";
    if (scene.own) {
        k += scene.own->encode();
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) k += char('0' + int(scene.own->shot(x, y)));
    }
    k += '|';
    if (scene.track)
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) k += char('0' + int(scene.track->at(x, y)));
    k += '|';
    if (scene.foeReveal) {
        k += scene.foeReveal->encode();
        for (int t = 0; t < kShipTypes; ++t) k += scene.foeReveal->ship(t).sunk() ? 's' : 'f';
    }
    return k;
}

BoardView::~BoardView()
{
    if (static_) cairo_surface_destroy(static_);
}

void BoardView::paint(cairo_t *cr, const Scene &scene, double t, bool animateWater)
{
    const double u = unit_;
    cairo_set_source_rgb(cr, bg_[0], bg_[1], bg_[2]);
    cairo_paint(cr);
    // Water only inside the sea.
    {
        int ax, ay, aw, ah;
        animatedRect(ax, ay, aw, ah);
        double fx, fy, nx, ny;
        seaPoint(0, 0, fx, fy);
        seaPoint(0, kSize, nx, ny);
        const double top = std::floor(fy), left = std::floor(nx);
        cairo_save(cr);
        seaPath(cr);
        cairo_clip(cr);
        cairo_translate(cr, left, top);
        drawWater(cr, w_ - 2 * left, std::ceil(ny) - top + 1, u, animateWater ? t : 0.0);
        cairo_restore(cr);
    }

    // The static picture is kept between frames; only water, fire, smoke and
    // effects are painted for every frame.
    const std::string key = staticKey(scene);
    if (!static_ || key != staticKey_) {
        if (static_ && (cairo_image_surface_get_width(static_) != w_ || cairo_image_surface_get_height(static_) != h_)) {
            cairo_surface_destroy(static_);
            static_ = nullptr;
        }
        if (!static_) static_ = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w_, h_);
        cairo_t *sc = cairo_create(static_);
        cairo_set_operator(sc, CAIRO_OPERATOR_CLEAR);
        cairo_paint(sc);
        cairo_set_operator(sc, CAIRO_OPERATOR_OVER);
        paintStatic(sc, scene);
        cairo_destroy(sc);
        staticKey_ = key;
    }
    cairo_set_source_surface(cr, static_, 0, 0);
    cairo_paint(cr);

    paintDamage(cr, scene, t);
    paintAim(cr, scene);
    paintDrag(cr, scene);

    // Short effects of the shots.
    for (const Effect &e : scene.effects) {
        const double p = (t - e.start) / kEffectSeconds;
        if (p < 0 || p > 1) continue;
        double px, py;
        if (e.grid == 0) {
            const double c = cellPx(e.y + 0.5);
            seaPoint(e.x + 0.5, e.y + 0.5, px, py);
            if (e.hit) {
                drawExplosion(cr, px, py - c * 0.3, c * 1.5, p);
            } else {
                // A column of water: rings on the surface and spray above.
                cairo_save(cr);
                cairo_translate(cr, px, py);
                cairo_scale(cr, 1, 0.55);
                drawSplash(cr, 0, 0, c * 1.5, p);
                cairo_restore(cr);
                const double hgt = c * 1.5 * std::sin(kPi * std::min(1.0, p * 1.15));
                cairo_pattern_t *g = cairo_pattern_create_linear(0, py - hgt, 0, py);
                cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.0);
                cairo_pattern_add_color_stop_rgba(g, 0.35, 1, 1, 1, 0.85 * (1 - p));
                cairo_pattern_add_color_stop_rgba(g, 1, 0.8, 0.93, 1, 0.55 * (1 - p));
                cairo_set_source(cr, g);
                cairo_new_path(cr);
                cairo_move_to(cr, px - c * 0.20, py);
                cairo_curve_to(cr, px - c * 0.16, py - hgt * 0.6, px - c * 0.30, py - hgt, px, py - hgt);
                cairo_curve_to(cr, px + c * 0.30, py - hgt, px + c * 0.16, py - hgt * 0.6, px + c * 0.20, py);
                cairo_close_path(cr);
                cairo_fill(cr);
                cairo_pattern_destroy(g);
            }
        } else {
            boardPoint(e.x + 0.5, e.y + 0.5, px, py);
            if (e.hit) drawExplosion(cr, px, py, kBH * u * 1.3, p);
            else drawSplash(cr, px, py, kBH * u * 1.3, p);
        }
    }
}

} // namespace cksb
