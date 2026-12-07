// ck-seabattle: the sea grid, the fleet and what a player knows about the
// opponent's grid. No X11 here: everything in core/ is tested headlessly.
#ifndef CK_SEABATTLE_CORE_BOARD_HPP
#define CK_SEABATTLE_CORE_BOARD_HPP

#include <cstdint>
#include <string>

#include "i18n.hpp"
#include "rng.hpp"

namespace cksb {

constexpr int kSize = 10;     // the grid is kSize x kSize
constexpr int kShipTypes = 5; // one ship of each type

enum ShipType { Carrier = 0, Battleship = 1, Cruiser = 2, Submarine = 3, Destroyer = 4 };

int shipLength(int type);       // 5, 4, 3, 3, 2
const LText &shipName(int type); // "Carrier" / "Flugzeugträger" ...
std::string coordName(int x, int y); // column letter and row number: (1, 6) is "B7"

struct Rules {
    bool salvo = false;   // one shot per own ship afloat instead of one shot per turn
    bool mayTouch = true; // false: ships keep one cell of water between them
    bool operator==(const Rules &o) const { return salvo == o.salvo && mayTouch == o.mayTouch; }
};

struct Ship {
    int type = -1;
    int x = 0, y = 0;       // the cell of the stern: the ship extends right or down from it
    bool horizontal = true;
    int hits = 0;
    bool placed = false;

    int length() const { return shipLength(type); }
    bool sunk() const { return placed && hits >= length(); }
    bool covers(int cx, int cy) const;
    bool inGrid() const;
};

enum class Shot { Miss, Hit, Sunk, Invalid };

// The answer to one shot. For Shot::Sunk it names the ship and where it lay.
struct ShotReport {
    Shot kind = Shot::Invalid;
    Ship ship;
};

enum class Cell : uint8_t { Unknown, Miss, Hit, Sunk };

inline bool inGrid(int x, int y) { return x >= 0 && y >= 0 && x < kSize && y < kSize; }

// A player's own grid: the fleet and the shots that fell on it.
class Board {
public:
    Board() { clear(); }
    void clear();

    const Ship &ship(int type) const { return ships_[type]; }
    // Whether the ship fits there. Its own current position does not count.
    bool canPlace(int type, int x, int y, bool horizontal, const Rules &rules) const;
    bool place(int type, int x, int y, bool horizontal, const Rules &rules);
    void remove(int type);
    bool complete() const;
    // Replaces the fleet by a random legal one.
    void randomize(Rng &rng, const Rules &rules);

    int shipAt(int x, int y) const; // type or -1
    ShotReport fire(int x, int y);  // Invalid: outside the grid or fired at before
    Cell shot(int x, int y) const;  // what the shots revealed of that cell
    int afloat() const;
    bool allSunk() const { return complete() && afloat() == 0; }

    // "xyd" for each ship type in order, e.g. "00h 34v 90v 27h 55h".
    std::string encode() const;
    bool decode(const std::string &text, const Rules &rules);

private:
    Ship ships_[kShipTypes];
    bool fired_[kSize][kSize];
};

// What a player has learned about the opponent's grid.
class Track {
public:
    Track() { clear(); }
    void clear();

    Cell at(int x, int y) const { return cells_[y][x]; }
    // Enters the answer to a shot. Returns false, changing nothing, when the
    // answer cannot be true (cell already known, impossible sunk ship).
    bool record(int x, int y, const ShotReport &report);
    bool sunk(int type) const { return sunk_[type].placed; }
    const Ship &sunkShip(int type) const { return sunk_[type]; }
    int sunkCount() const;
    int unknownCount() const;
    // Whether a revealed fleet agrees with every answer that was given.
    bool consistentWith(const Board &fleet) const;

private:
    Cell cells_[kSize][kSize];
    Ship sunk_[kShipTypes];
};

} // namespace cksb

#endif
