#include "ai.hpp"

#include <algorithm>

namespace cksb {

namespace {

struct Grid {
    bool open[kSize][kSize]; // unknown and not pending
};

Grid openCells(const Track &track, const std::vector<Coord> &pending)
{
    Grid g;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) g.open[y][x] = track.at(x, y) == Cell::Unknown;
    for (const Coord &c : pending)
        if (c.valid()) g.open[c.y][c.x] = false;
    return g;
}

Coord pickRandom(const std::vector<Coord> &cells, Rng &rng)
{
    if (cells.empty()) return {};
    return cells[rng.below(uint32_t(cells.size()))];
}

bool isHit(const Track &t, int x, int y) { return inGrid(x, y) && t.at(x, y) == Cell::Hit; }

Coord chooseMedium(const Track &track, const Grid &g, Rng &rng)
{
    static const int dx[4] = {1, -1, 0, 0}, dy[4] = {0, 0, 1, -1};
    std::vector<Coord> inLine, beside;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            if (!g.open[y][x]) continue;
            for (int d = 0; d < 4; ++d) {
                const int nx = x + dx[d], ny = y + dy[d];
                if (!isHit(track, nx, ny)) continue;
                // Two hits in a row behind this cell: the ship most likely goes on here.
                if (isHit(track, nx + dx[d], ny + dy[d])) inLine.push_back({x, y});
                else beside.push_back({x, y});
            }
        }
    if (!inLine.empty()) return pickRandom(inLine, rng);
    if (!beside.empty()) return pickRandom(beside, rng);
    std::vector<Coord> parity, any;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            if (!g.open[y][x]) continue;
            any.push_back({x, y});
            if ((x + y) % 2 == 0) parity.push_back({x, y});
        }
    return pickRandom(parity.empty() ? any : parity, rng);
}

} // namespace

void shipDensity(const Track &track, const Rules &rules, const std::vector<Coord> &pending,
                 double out[kSize][kSize])
{
    const Grid g = openCells(track, pending);
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) out[y][x] = 0;

    // Cells no ship afloat can cover: misses, sunk ships and, when ships may
    // not touch, the water around sunk ships.
    bool blocked[kSize][kSize];
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const Cell c = track.at(x, y);
            blocked[y][x] = c == Cell::Miss || c == Cell::Sunk;
        }
    if (!rules.mayTouch) {
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x) {
                if (track.at(x, y) != Cell::Sunk) continue;
                for (int ny = y - 1; ny <= y + 1; ++ny)
                    for (int nx = x - 1; nx <= x + 1; ++nx)
                        if (inGrid(nx, ny)) blocked[ny][nx] = true;
            }
    }

    for (int t = 0; t < kShipTypes; ++t) {
        if (track.sunk(t)) continue;
        const int len = shipLength(t);
        for (int horizontal = 0; horizontal < 2; ++horizontal) {
            const int maxX = horizontal ? kSize - len : kSize - 1;
            const int maxY = horizontal ? kSize - 1 : kSize - len;
            for (int y = 0; y <= maxY; ++y)
                for (int x = 0; x <= maxX; ++x) {
                    int hits = 0;
                    bool fits = true;
                    for (int i = 0; i < len && fits; ++i) {
                        const int cx = horizontal ? x + i : x, cy = horizontal ? y : y + i;
                        if (blocked[cy][cx]) fits = false;
                        else if (track.at(cx, cy) == Cell::Hit) ++hits;
                    }
                    if (!fits || hits == len) continue;
                    // A position that explains known hits is far more likely
                    // than one in open water.
                    double w = 1.0;
                    for (int i = 0; i < hits; ++i) w *= 40.0;
                    for (int i = 0; i < len; ++i) {
                        const int cx = horizontal ? x + i : x, cy = horizontal ? y : y + i;
                        if (g.open[cy][cx]) out[cy][cx] += w;
                    }
                }
        }
    }
}

Coord chooseShot(Level level, const Track &track, const Rules &rules, Rng &rng,
                 const std::vector<Coord> &pending)
{
    const Grid g = openCells(track, pending);
    std::vector<Coord> any;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
            if (g.open[y][x]) any.push_back({x, y});
    if (any.empty()) return {};

    if (level == Level::Easy) return pickRandom(any, rng);
    if (level == Level::Medium) return chooseMedium(track, g, rng);

    double d[kSize][kSize];
    shipDensity(track, rules, pending, d);
    double best = 0;
    for (const Coord &c : any) best = std::max(best, d[c.y][c.x]);
    if (best <= 0) return pickRandom(any, rng);
    std::vector<Coord> top;
    for (const Coord &c : any)
        if (d[c.y][c.x] >= best * 0.999) top.push_back(c);
    return pickRandom(top, rng);
}

} // namespace cksb
