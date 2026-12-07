// ck-seabattle: headless tests for the Cairo painting and the layout.
// With a directory as argument it also writes PNG pictures of some scenes.
#include <cairo.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/games/ck-seabattle/core/ai.hpp"
#include "../src/games/ck-seabattle/core/match.hpp"
#include "../src/games/ck-seabattle/ui/board_view.hpp"
#include "../src/games/ck-seabattle/ui/sea_render.hpp"

using namespace cksb;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static bool opaque(cairo_surface_t *s)
{
    cairo_surface_flush(s);
    const unsigned char *d = cairo_image_surface_get_data(s);
    const int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s),
              stride = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; ++y) {
        const unsigned *row = reinterpret_cast<const unsigned *>(d + y * stride);
        for (int x = 0; x < w; ++x)
            if ((row[x] >> 24) != 0xFF) return false;
    }
    return true;
}

// Largest difference of a colour channel between two pictures of equal size.
static int maxDiff(cairo_surface_t *a, cairo_surface_t *b)
{
    cairo_surface_flush(a);
    cairo_surface_flush(b);
    const unsigned char *da = cairo_image_surface_get_data(a), *db = cairo_image_surface_get_data(b);
    const int n = cairo_image_surface_get_stride(a) * cairo_image_surface_get_height(a);
    int m = 0;
    for (int i = 0; i < n; ++i) m = std::max(m, std::abs(int(da[i]) - int(db[i])));
    return m;
}

static cairo_surface_t *frame(BoardView &v, const Scene &sc, int w, int h, double t)
{
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t *cr = cairo_create(s);
    v.resize(w, h);
    v.paint(cr, sc, t);
    CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
    cairo_destroy(cr);
    return s;
}

static void save(cairo_surface_t *s, const std::string &dir, const std::string &name)
{
    if (!dir.empty()) cairo_surface_write_to_png(s, (dir + "/" + name).c_str());
}

int main(int argc, char **argv)
{
    const std::string dir = argc > 1 ? argv[1] : "";

    // A battle some way in, played by the computer against itself.
    Match m;
    Rng rng(42);
    m.side[0].own.randomize(rng, m.rules);
    m.side[1].own.randomize(rng, m.rules);
    m.begin(0);
    for (int i = 0; i < 64 && !m.over(); ++i) {
        const int p = m.turn();
        Coord c = chooseShot(Level::Hard, m.side[p].track, m.rules, rng);
        m.fire(p, c.x, c.y);
    }
    CHECK(m.side[0].track.sunkCount() >= 1);

    Scene play;
    play.own = &m.side[0].own;
    play.track = &m.side[0].track;
    play.ownTitle = "Your Fleet";
    play.targetTitle = "Enemy Waters";
    play.aimX = 6;
    play.aimY = 2;
    play.lastX[0] = 3;
    play.lastY[0] = 3;
    play.effects.push_back({0, 2, 7, false, 9.7});
    play.effects.push_back({1, 6, 6, true, 9.8});

    Scene placing;
    Board half;
    half.place(Carrier, 1, 1, true, Rules());
    half.place(Cruiser, 7, 3, false, Rules());
    placing.own = &half;
    placing.placing = true;
    placing.ownTitle = "Your Fleet";
    placing.targetTitle = "Place Your Ships";
    placing.hintLines = {"Drag the ships onto the sea.", "A right click turns a ship."};
    placing.dragType = Battleship;
    placing.dragSnapped = true;
    placing.dragValid = false;
    placing.dragX = 3;
    placing.dragY = 1;
    placing.dragHorizontal = false;

    Scene demo = play;
    demo.foeReveal = &m.side[1].own;
    demo.aimX = -1;

    for (double scale : {1.0, 1.25, 1.5, 1.75, 2.0}) {
        BoardView v;
        v.setUiScale(scale);
        int w = 0, h = 0;
        v.preferredSize(w, h);
        CHECK(w == int(std::lround(BoardView::kBaseW * scale)) && h == int(std::lround(BoardView::kBaseH * scale)));
        char tag[32];
        std::snprintf(tag, sizeof tag, "%03d", int(std::lround(scale * 100)));

        cairo_surface_t *a = frame(v, play, w, h, 10.0);
        CHECK(std::fabs(v.unit() - scale) < 0.01);
        CHECK(opaque(a));
        save(a, dir, std::string("play-") + tag + ".png");

        // Hit testing: every cell of the sea and of the board is found at its
        // centre and near its corners, and the two grids do not overlap.
        for (int g = 0; g < 2; ++g)
            for (int y = 0; y < kSize; ++y)
                for (int x = 0; x < kSize; ++x)
                    for (double off : {0.5, 0.12, 0.88}) {
                        double px, py;
                        if (g == 0) v.seaPoint(x + off, y + off, px, py);
                        else v.boardPoint(x + off, y + off, px, py);
                        int hg = -1, hx = -1, hy = -1;
                        CHECK(v.cellAt(px, py, hg, hx, hy));
                        CHECK(hg == g && hx == x && hy == y);
                    }
        {
            double px, py;
            int hg, hx, hy;
            v.seaPoint(-0.3, 4, px, py);
            CHECK(!v.cellAt(px, py, hg, hx, hy));
            v.seaPoint(10.2, 10.2, px, py);
            CHECK(!v.cellAt(px, py, hg, hx, hy));
            v.boardPoint(-0.2, 3, px, py);
            CHECK(!v.cellAt(px, py, hg, hx, hy));
            // Points and their inverse agree.
            double fx, fy;
            v.seaPoint(3.25, 7.5, px, py);
            v.seaAt(px, py, fx, fy);
            CHECK(std::fabs(fx - 3.25) < 1e-6 && std::fabs(fy - 7.5) < 1e-6);
            v.boardPoint(8.5, 1.25, px, py);
            v.boardAt(px, py, fx, fy);
            CHECK(std::fabs(fx - 8.5) < 1e-6 && std::fabs(fy - 1.25) < 1e-6);
            // A ship held by its third cell lands with its stern two cells back.
            int sx, sy;
            v.seaPoint(4.5, 6.5, px, py);
            CHECK(v.snapShip(px, py, 2, true, sx, sy) && sx == 2 && sy == 6);
            CHECK(v.snapShip(px, py, 2, false, sx, sy) && sx == 4 && sy == 4);
            v.seaPoint(-6, 3, px, py);
            CHECK(!v.snapShip(px, py, 0, true, sx, sy));
        }
        // The ships that are not placed yet wait beside the sea, inside the picture.
        for (int t = 0; t < kShipTypes; ++t) {
            double fx, fy, px, py;
            v.trayPos(t, fx, fy);
            v.seaPoint(fx + 0.5, fy + 0.5, px, py);
            CHECK(v.trayShipAt(half, px, py) == (half.ship(t).placed ? -1 : t));
            for (double end : {0.0, double(shipLength(t))}) {
                v.seaPoint(fx + 0.5, fy + end, px, py);
                CHECK(px > 4 && py > 4 && px < w - 4 && py < h - 4);
            }
        }

        // The water moves, and comes back to the same picture after one cycle.
        Scene still;
        cairo_surface_t *w0 = frame(v, still, w, h, 4.0), *w1 = frame(v, still, w, h, 4.0 + kWaterCycle),
                        *w2 = frame(v, still, w, h, 6.5);
        CHECK(maxDiff(w0, w1) <= 1);
        CHECK(maxDiff(w0, w2) > 8);
        {
            // Only the sea moves: outside the animated part nothing changes,
            // and the corners show the plain window background.
            int ax, ay, aw, ah;
            v.animatedRect(ax, ay, aw, ah);
            CHECK(ax > 0 && ay > 0 && ax + aw <= w && ay + ah <= h && aw * ah < w * h / 2);
            cairo_surface_flush(w0);
            cairo_surface_flush(w2);
            const unsigned char *d0 = cairo_image_surface_get_data(w0), *d2 = cairo_image_surface_get_data(w2);
            const int stride = cairo_image_surface_get_stride(w0);
            bool same = true;
            for (int y = 0; y < h && same; ++y)
                for (int x = 0; x < w; ++x) {
                    if (x >= ax && x < ax + aw && y >= ay && y < ay + ah) continue;
                    if (std::memcmp(d0 + y * stride + x * 4, d2 + y * stride + x * 4, 4) != 0) { same = false; break; }
                }
            CHECK(same);
            const unsigned corner = *reinterpret_cast<const unsigned *>(d0 + 2 * stride + 8);
            CHECK(corner == 0xFFC7C7CCu); // the default background 0.78 0.78 0.80
        }
        cairo_surface_destroy(w0);
        cairo_surface_destroy(w1);
        cairo_surface_destroy(w2);
        cairo_surface_destroy(a);

        cairo_surface_t *p = frame(v, placing, w, h, 2.0);
        CHECK(opaque(p));
        save(p, dir, std::string("placing-") + tag + ".png");
        cairo_surface_destroy(p);
        cairo_surface_t *d = frame(v, demo, w, h, 2.0);
        CHECK(opaque(d));
        save(d, dir, std::string("demo-") + tag + ".png");
        cairo_surface_destroy(d);
    }

    // A window that is not at the preferred size: the picture is fitted and centred.
    {
        BoardView v;
        Scene s;
        cairo_surface_t *a = frame(v, s, 1040, 650, 0);
        CHECK(std::fabs(v.unit() - 1.0) < 0.01);
        double px, py;
        v.seaPoint(0, 0, px, py);
        CHECK(std::fabs(px - (140 + 380 - 230 / 1.282)) < 1.5);
        cairo_surface_destroy(a);
        a = frame(v, s, 380, 400, 0);
        CHECK(std::fabs(v.unit() - 0.5) < 0.01 && opaque(a));
        cairo_surface_destroy(a);
    }

    // Every ship paints inside its cells (plus its small shadow), both ways,
    // flat; raised, it only grows upwards.
    for (int t = 0; t < kShipTypes; ++t)
        for (int horizontal = 0; horizontal < 2; ++horizontal)
            for (int raised = 0; raised < 2; ++raised) {
                const int cell = 40, len = shipLength(t), pad = cell;
                const int w = (horizontal ? len : 1) * cell + 2 * pad, h = (horizontal ? 1 : len) * cell + 2 * pad;
                cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
                cairo_t *cr = cairo_create(s);
                drawShip(cr, t, pad, pad, cell, horizontal != 0, false, 1.0, raised ? cell * 0.5 : 0.0);
                CHECK(cairo_status(cr) == CAIRO_STATUS_SUCCESS);
                cairo_destroy(cr);
                cairo_surface_flush(s);
                const unsigned char *d = cairo_image_surface_get_data(s);
                const int stride = cairo_image_surface_get_stride(s);
                int minX = w, minY = h, maxX = -1, maxY = -1;
                long inked = 0;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        if (d[y * stride + x * 4 + 3] > 24) {
                            ++inked;
                            minX = std::min(minX, x);
                            maxX = std::max(maxX, x);
                            minY = std::min(minY, y);
                            maxY = std::max(maxY, y);
                        }
                CHECK(inked > long(len) * cell * cell / 4);
                CHECK(minX >= pad - 1 && minY >= pad - 1 - (raised ? cell / 2 : 0));
                CHECK(maxX <= w - pad + 5 && maxY <= h - pad + 5);
                if (raised) CHECK(minY < pad + cell / 4 - 2); // it really is higher
                cairo_surface_destroy(s);
            }

    if (g_fail) {
        std::fprintf(stderr, "ck-seabattle render test: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("ck-seabattle render test: ok\n");
    return 0;
}
