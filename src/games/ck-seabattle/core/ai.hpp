// ck-seabattle: the computer opponent. It sees only a Track, i.e. exactly
// what a human player knows about the other grid.
#ifndef CK_SEABATTLE_CORE_AI_HPP
#define CK_SEABATTLE_CORE_AI_HPP

#include <vector>

#include "board.hpp"

namespace cksb {

enum class Level { Easy = 0, Medium = 1, Hard = 2 };

struct Coord {
    int x = -1, y = -1;
    bool valid() const { return inGrid(x, y); }
    bool operator==(const Coord &o) const { return x == o.x && y == o.y; }
};

// Picks the next cell to fire at; `pending` are cells already chosen for the
// running salvo whose answers are not known yet. Returns an invalid Coord
// only when no unknown cell is left.
//   Easy:   any unknown cell.
//   Medium: checkerboard search; after a hit it tries the neighbours and
//           follows a line of hits.
//   Hard:   counts in how many ways the ships still afloat can lie over each
//           cell and fires where that is most likely.
Coord chooseShot(Level level, const Track &track, const Rules &rules, Rng &rng,
                 const std::vector<Coord> &pending = {});

// The likelihood map of the Hard level (0 for cells that are known or pending).
void shipDensity(const Track &track, const Rules &rules, const std::vector<Coord> &pending,
                 double out[kSize][kSize]);

} // namespace cksb

#endif
