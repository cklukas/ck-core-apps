// ck-seabattle: turn order of one battle between two sides. A local game
// holds both fleets; in a network game side 1's fleet is unknown and its
// answers arrive as ShotReports, so firing is split into receive() + record().
#ifndef CK_SEABATTLE_CORE_MATCH_HPP
#define CK_SEABATTLE_CORE_MATCH_HPP

#include "board.hpp"

namespace cksb {

struct Side {
    Board own;   // the side's fleet and the shots that fell on it
    Track track; // what the side knows about the other grid
};

class Match {
public:
    Rules rules;
    Side side[2];

    // Forgets the battle (fleets included).
    void reset();
    // Starts the battle; `first` (0 or 1) fires first.
    void begin(int first);

    bool started() const { return started_; }
    bool over() const { return winner_ >= 0; }
    int winner() const { return winner_; }
    int turn() const { return turn_; }           // whose shots are due
    int shotsLeft() const { return shotsLeft_; } // in this turn
    // Shots per turn: 1, or with the salvo rule one per own ship afloat.
    int budget(int player) const;
    bool canFire(int player, int x, int y) const;

    // The defender answers a shot on its own grid.
    ShotReport receive(int defender, int x, int y);
    // The attacker enters the answer; advances the turn. False (and no
    // change) when it is not the attacker's turn or the answer is impossible.
    bool record(int attacker, int x, int y, const ShotReport &report);
    // Both steps for a game that holds both fleets.
    ShotReport fire(int attacker, int x, int y);

    int shotsFired(int player) const { return fired_[player]; }

private:
    bool started_ = false;
    int turn_ = 0, shotsLeft_ = 0, winner_ = -1;
    int fired_[2] = {0, 0};
};

} // namespace cksb

#endif
