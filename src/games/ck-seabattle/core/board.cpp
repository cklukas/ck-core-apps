#include "board.hpp"

#include <cstdlib>

namespace cksb {

int shipLength(int type)
{
    static const int len[kShipTypes] = {5, 4, 3, 3, 2};
    return type >= 0 && type < kShipTypes ? len[type] : 0;
}

const LText &shipName(int type)
{
    static const LText names[kShipTypes + 1] = {{"Carrier", "Flugzeugtr\xC3\xA4ger"},
                                                {"Battleship", "Schlachtschiff"},
                                                {"Cruiser", "Kreuzer"},
                                                {"Submarine", "U-Boot"},
                                                {"Destroyer", "Zerst\xC3\xB6rer"},
                                                {"?", "?"}};
    return names[type >= 0 && type < kShipTypes ? type : kShipTypes];
}

std::string coordName(int x, int y)
{
    if (!inGrid(x, y)) return "?";
    return std::string(1, char('A' + x)) + std::to_string(y + 1);
}

bool Ship::covers(int cx, int cy) const
{
    if (!placed) return false;
    if (horizontal) return cy == y && cx >= x && cx < x + length();
    return cx == x && cy >= y && cy < y + length();
}

bool Ship::inGrid() const
{
    if (type < 0 || type >= kShipTypes || x < 0 || y < 0) return false;
    return horizontal ? (x + length() <= kSize && y < kSize) : (y + length() <= kSize && x < kSize);
}

// ---------------------------------------------------------------- Board

void Board::clear()
{
    for (int t = 0; t < kShipTypes; ++t) {
        ships_[t] = Ship();
        ships_[t].type = t;
    }
    for (auto &row : fired_)
        for (bool &f : row) f = false;
}

bool Board::canPlace(int type, int x, int y, bool horizontal, const Rules &rules) const
{
    Ship s;
    s.type = type;
    s.x = x;
    s.y = y;
    s.horizontal = horizontal;
    s.placed = true;
    if (!s.inGrid()) return false;
    const int gap = rules.mayTouch ? 0 : 1;
    for (int t = 0; t < kShipTypes; ++t) {
        const Ship &o = ships_[t];
        if (t == type || !o.placed) continue;
        for (int i = 0; i < s.length(); ++i) {
            const int cx = horizontal ? x + i : x, cy = horizontal ? y : y + i;
            for (int j = 0; j < o.length(); ++j) {
                const int ox = o.horizontal ? o.x + j : o.x, oy = o.horizontal ? o.y : o.y + j;
                if (std::abs(cx - ox) <= gap && std::abs(cy - oy) <= gap) return false;
            }
        }
    }
    return true;
}

bool Board::place(int type, int x, int y, bool horizontal, const Rules &rules)
{
    if (type < 0 || type >= kShipTypes || !canPlace(type, x, y, horizontal, rules)) return false;
    Ship &s = ships_[type];
    s.x = x;
    s.y = y;
    s.horizontal = horizontal;
    s.hits = 0;
    s.placed = true;
    return true;
}

void Board::remove(int type)
{
    if (type < 0 || type >= kShipTypes) return;
    ships_[type] = Ship();
    ships_[type].type = type;
}

bool Board::complete() const
{
    for (const Ship &s : ships_)
        if (!s.placed) return false;
    return true;
}

void Board::randomize(Rng &rng, const Rules &rules)
{
    for (;;) {
        clear();
        bool ok = true;
        for (int t = 0; t < kShipTypes && ok; ++t) {
            ok = false;
            for (int attempt = 0; attempt < 400 && !ok; ++attempt) {
                const bool h = rng.below(2) == 0;
                const int span = kSize - shipLength(t) + 1;
                const int x = int(rng.below(uint32_t(h ? span : kSize)));
                const int y = int(rng.below(uint32_t(h ? kSize : span)));
                ok = place(t, x, y, h, rules);
            }
        }
        if (ok) return; // a dead end is so rare that starting over is fine
    }
}

int Board::shipAt(int x, int y) const
{
    for (const Ship &s : ships_)
        if (s.covers(x, y)) return s.type;
    return -1;
}

ShotReport Board::fire(int x, int y)
{
    ShotReport r;
    if (!inGrid(x, y) || fired_[y][x]) return r;
    fired_[y][x] = true;
    const int t = shipAt(x, y);
    if (t < 0) {
        r.kind = Shot::Miss;
        return r;
    }
    Ship &s = ships_[t];
    ++s.hits;
    if (s.sunk()) {
        r.kind = Shot::Sunk;
        r.ship = s;
    } else {
        r.kind = Shot::Hit;
    }
    return r;
}

Cell Board::shot(int x, int y) const
{
    if (!inGrid(x, y) || !fired_[y][x]) return Cell::Unknown;
    const int t = shipAt(x, y);
    if (t < 0) return Cell::Miss;
    return ships_[t].sunk() ? Cell::Sunk : Cell::Hit;
}

int Board::afloat() const
{
    int n = 0;
    for (const Ship &s : ships_)
        if (s.placed && !s.sunk()) ++n;
    return n;
}

std::string Board::encode() const
{
    std::string out;
    for (const Ship &s : ships_) {
        if (!out.empty()) out += ' ';
        if (!s.placed) {
            out += "---";
            continue;
        }
        out += char('0' + s.x);
        out += char('0' + s.y);
        out += s.horizontal ? 'h' : 'v';
    }
    return out;
}

bool Board::decode(const std::string &text, const Rules &rules)
{
    // Exactly five "xyd" groups separated by single spaces.
    if (text.size() != size_t(kShipTypes * 4 - 1)) return false;
    Board b;
    for (int t = 0; t < kShipTypes; ++t) {
        const char *p = text.c_str() + t * 4;
        if (t > 0 && p[-1] != ' ') return false;
        if (p[0] < '0' || p[0] > '9' || p[1] < '0' || p[1] > '9' || (p[2] != 'h' && p[2] != 'v')) return false;
        if (!b.place(t, p[0] - '0', p[1] - '0', p[2] == 'h', rules)) return false;
    }
    for (int t = 0; t < kShipTypes; ++t) ships_[t] = b.ships_[t];
    for (auto &row : fired_)
        for (bool &f : row) f = false;
    return true;
}

// ---------------------------------------------------------------- Track

void Track::clear()
{
    for (auto &row : cells_)
        for (Cell &c : row) c = Cell::Unknown;
    for (int t = 0; t < kShipTypes; ++t) {
        sunk_[t] = Ship();
        sunk_[t].type = t;
    }
}

bool Track::record(int x, int y, const ShotReport &report)
{
    if (!inGrid(x, y) || cells_[y][x] != Cell::Unknown) return false;
    switch (report.kind) {
    case Shot::Miss: cells_[y][x] = Cell::Miss; return true;
    case Shot::Hit: cells_[y][x] = Cell::Hit; return true;
    case Shot::Sunk: {
        Ship s = report.ship;
        s.placed = true;
        if (!s.inGrid() || sunk_[s.type].placed || !s.covers(x, y)) return false;
        for (int i = 0; i < s.length(); ++i) {
            const int cx = s.horizontal ? s.x + i : s.x, cy = s.horizontal ? s.y : s.y + i;
            if (cx == x && cy == y) continue;
            if (cells_[cy][cx] != Cell::Hit) return false; // the rest of it must have been hit before
        }
        for (int i = 0; i < s.length(); ++i) {
            const int cx = s.horizontal ? s.x + i : s.x, cy = s.horizontal ? s.y : s.y + i;
            cells_[cy][cx] = Cell::Sunk;
        }
        s.hits = s.length();
        sunk_[s.type] = s;
        return true;
    }
    default: return false;
    }
}

int Track::sunkCount() const
{
    int n = 0;
    for (const Ship &s : sunk_)
        if (s.placed) ++n;
    return n;
}

int Track::unknownCount() const
{
    int n = 0;
    for (const auto &row : cells_)
        for (Cell c : row)
            if (c == Cell::Unknown) ++n;
    return n;
}

bool Track::consistentWith(const Board &fleet) const
{
    if (!fleet.complete()) return false;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const int t = fleet.shipAt(x, y);
            switch (cells_[y][x]) {
            case Cell::Miss:
                if (t >= 0) return false;
                break;
            case Cell::Hit:
                if (t < 0 || sunk_[t].placed) return false;
                break;
            case Cell::Sunk:
                if (t < 0 || !sunk_[t].placed) return false;
                break;
            default: break;
            }
        }
    for (int t = 0; t < kShipTypes; ++t) {
        const Ship &a = sunk_[t], &b = fleet.ship(t);
        if (a.placed && (a.x != b.x || a.y != b.y || a.horizontal != b.horizontal)) return false;
    }
    return true;
}

} // namespace cksb
