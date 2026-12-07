// ck-seabattle: one side of a network game. It owns the rules of the
// conversation: which message is allowed when, what is sent in return and
// what it does to the Match. Side 0 of the match is this player, side 1 the
// player at the other end, whose fleet stays unknown until it is revealed.
// No sockets here: lines come in through handle() and go out through `out`.
#ifndef CK_SEABATTLE_NET_SESSION_HPP
#define CK_SEABATTLE_NET_SESSION_HPP

#include "../core/match.hpp"
#include "protocol.hpp"

#include <string>
#include <vector>

namespace cksb::net {

struct Event {
    enum Kind {
        Joined,    // the other player is known; ships can be placed (text: name)
        RulesSet,  // the host's rules were taken over (guest only)
        PeerReady, // the other fleet is placed
        Begin,     // the battle starts
        MyShot,    // the answer to my shot arrived
        TheirShot, // the other side fired at me
        Revealed,  // the other fleet was shown; ok false: it contradicts the answers given
        Rematch,   // the other side asked for a new battle; back to placing
        Left       // the other side said goodbye
    } kind;
    Event(Kind k) : kind(k) {}
    int x = -1, y = -1;
    ShotReport report;
    bool ok = true;
};

class Session {
public:
    enum class State { Idle, Greeting, Placing, Battle, Over };

    Session(Match &match) : match_(match) {}

    std::vector<std::string> out; // lines to send, without '\n'
    std::vector<Event> events;    // what happened, for the user interface

    // The connection stands: greets the other side. The host also sends its rules.
    void start(bool host, const std::string &myName);
    // One received line. False: the other side broke the rules of the
    // conversation; error() says how and the connection should be closed.
    bool handle(const std::string &line);
    // My fleet is placed. False when that is not possible now.
    bool ready();
    // Fires at the other grid. False when it is not my shot.
    bool fire(int x, int y);
    // After a battle: asks for another one and returns to placing.
    bool rematch();
    void stop() { state_ = State::Idle; }

    State state() const { return state_; }
    bool host() const { return host_; }
    bool meReady() const { return meReady_; }
    bool peerReady() const { return peerReady_; }
    bool awaiting() const { return awaiting_; } // a shot of mine is unanswered
    bool revealed() const { return revealed_; }
    const std::string &peerName() const { return peerName_; }
    const std::string &error() const { return error_; }

private:
    bool fail(const char *why);
    void send(const Msg &m) { out.push_back(encode(m)); }
    void maybeBegin();
    void finished();
    void newRound();

    Match &match_;
    State state_ = State::Idle;
    bool host_ = false, gotHello_ = false;
    bool meReady_ = false, peerReady_ = false, awaiting_ = false, revealed_ = false, askedRematch_ = false;
    int px_ = 0, py_ = 0, round_ = 0;
    std::string peerName_, error_;
};

} // namespace cksb::net

#endif
