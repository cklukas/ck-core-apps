#include "match.hpp"

#include <algorithm>

namespace cksb {

void Match::reset()
{
    for (Side &s : side) {
        s.own.clear();
        s.track.clear();
    }
    started_ = false;
    turn_ = 0;
    shotsLeft_ = 0;
    winner_ = -1;
    fired_[0] = fired_[1] = 0;
}

void Match::begin(int first)
{
    for (Side &s : side) s.track.clear();
    started_ = true;
    winner_ = -1;
    fired_[0] = fired_[1] = 0;
    turn_ = first == 1 ? 1 : 0;
    shotsLeft_ = budget(turn_);
}

int Match::budget(int player) const
{
    if (!rules.salvo) return 1;
    // The player's ships afloat are the ones the other side has not sunk; never
    // more shots than there are cells left to aim at.
    const int ships = kShipTypes - side[1 - player].track.sunkCount();
    return std::max(1, std::min(ships, side[player].track.unknownCount()));
}

bool Match::canFire(int player, int x, int y) const
{
    return started_ && !over() && player == turn_ && shotsLeft_ > 0 && inGrid(x, y) &&
           side[player].track.at(x, y) == Cell::Unknown;
}

ShotReport Match::receive(int defender, int x, int y) { return side[defender].own.fire(x, y); }

bool Match::record(int attacker, int x, int y, const ShotReport &report)
{
    if (!canFire(attacker, x, y)) return false;
    if (!side[attacker].track.record(x, y, report)) return false;
    ++fired_[attacker];
    if (side[attacker].track.sunkCount() == kShipTypes) {
        winner_ = attacker;
        shotsLeft_ = 0;
        return true;
    }
    if (--shotsLeft_ <= 0) {
        turn_ = 1 - attacker;
        shotsLeft_ = budget(turn_);
    }
    return true;
}

ShotReport Match::fire(int attacker, int x, int y)
{
    ShotReport r;
    if (!canFire(attacker, x, y)) return r;
    r = receive(1 - attacker, x, y);
    if (r.kind == Shot::Invalid || !record(attacker, x, y, r)) r.kind = Shot::Invalid;
    return r;
}

} // namespace cksb
