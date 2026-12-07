#include "session.hpp"

namespace cksb::net {

bool Session::fail(const char *why)
{
    error_ = why;
    state_ = State::Idle;
    return false;
}

void Session::start(bool host, const std::string &myName)
{
    host_ = host;
    gotHello_ = false;
    meReady_ = peerReady_ = awaiting_ = revealed_ = askedRematch_ = false;
    round_ = 0;
    peerName_.clear();
    error_.clear();
    state_ = State::Greeting;
    Msg hello;
    hello.type = MsgType::Hello;
    hello.name = myName;
    send(hello);
    if (host_) {
        Msg rules;
        rules.type = MsgType::Rules;
        rules.rules = match_.rules;
        send(rules);
    }
}

void Session::maybeBegin()
{
    if (!meReady_ || !peerReady_) return;
    // The host fires first in the first battle, then the sides take turns.
    const bool hostFirst = round_ % 2 == 0;
    match_.begin(hostFirst == host_ ? 0 : 1);
    state_ = State::Battle;
    events.push_back({Event::Begin});
}

void Session::finished()
{
    state_ = State::Over;
    awaiting_ = false;
    Msg m;
    m.type = MsgType::Reveal;
    m.fleet = match_.side[0].own.encode();
    send(m);
}

void Session::newRound()
{
    const Rules rules = match_.rules;
    match_.reset();
    match_.rules = rules;
    ++round_;
    meReady_ = peerReady_ = awaiting_ = revealed_ = false;
    state_ = State::Placing;
}

bool Session::ready()
{
    if (state_ != State::Placing || meReady_ || !match_.side[0].own.complete()) return false;
    meReady_ = true;
    Msg m;
    m.type = MsgType::Ready;
    send(m);
    maybeBegin();
    return true;
}

bool Session::fire(int x, int y)
{
    if (state_ != State::Battle || awaiting_ || !match_.canFire(0, x, y)) return false;
    awaiting_ = true;
    px_ = x;
    py_ = y;
    Msg m;
    m.type = MsgType::Fire;
    m.x = x;
    m.y = y;
    send(m);
    return true;
}

bool Session::rematch()
{
    if (state_ != State::Over) return false;
    Msg m;
    m.type = MsgType::Rematch;
    send(m);
    newRound();
    askedRematch_ = true;
    return true;
}

bool Session::handle(const std::string &line)
{
    if (state_ == State::Idle) return fail("no game is running");
    Msg m;
    if (!parse(line, m)) return fail("a message could not be understood");
    switch (m.type) {
    case MsgType::Hello:
        if (state_ != State::Greeting || gotHello_) return fail("unexpected greeting");
        if (m.version != kVersion) return fail("the other program speaks a different version");
        gotHello_ = true;
        peerName_ = m.name;
        if (host_) {
            state_ = State::Placing;
            events.push_back({Event::Joined});
        }
        return true;
    case MsgType::Rules:
        if (host_ || state_ != State::Greeting || !gotHello_) return fail("unexpected rules");
        match_.rules = m.rules;
        state_ = State::Placing;
        events.push_back({Event::RulesSet});
        events.push_back({Event::Joined});
        return true;
    case MsgType::Ready:
        if (state_ != State::Placing || peerReady_) return fail("unexpected ready message");
        peerReady_ = true;
        events.push_back({Event::PeerReady});
        maybeBegin();
        return true;
    case MsgType::Fire: {
        if (state_ != State::Battle || !match_.canFire(1, m.x, m.y)) return fail("a shot out of turn");
        Event e{Event::TheirShot};
        e.x = m.x;
        e.y = m.y;
        e.report = match_.receive(0, m.x, m.y);
        if (e.report.kind == Shot::Invalid || !match_.record(1, m.x, m.y, e.report)) return fail("a shot out of turn");
        Msg r;
        r.type = MsgType::Result;
        r.x = m.x;
        r.y = m.y;
        r.report = e.report;
        send(r);
        events.push_back(e);
        if (match_.over()) finished();
        return true;
    }
    case MsgType::Result: {
        if (state_ != State::Battle || !awaiting_ || m.x != px_ || m.y != py_) return fail("an answer nobody asked for");
        if (!match_.record(0, m.x, m.y, m.report)) return fail("an answer that cannot be true");
        awaiting_ = false;
        Event e{Event::MyShot};
        e.x = m.x;
        e.y = m.y;
        e.report = m.report;
        events.push_back(e);
        if (match_.over()) finished();
        return true;
    }
    case MsgType::Reveal: {
        if (state_ != State::Over || revealed_) return fail("unexpected fleet");
        Board fleet;
        Event e{Event::Revealed};
        // A fleet that is not even a legal placement is as bad as one that
        // contradicts the answers.
        e.ok = fleet.decode(m.fleet, match_.rules) && match_.side[0].track.consistentWith(fleet);
        if (e.ok) match_.side[1].own = fleet;
        revealed_ = true;
        events.push_back(e);
        return true;
    }
    case MsgType::Rematch:
        if (state_ == State::Over) {
            newRound();
            events.push_back({Event::Rematch});
            return true;
        }
        if (state_ == State::Placing && askedRematch_) { // both asked at the same time
            askedRematch_ = false;
            return true;
        }
        return fail("unexpected rematch");
    case MsgType::Bye:
        state_ = State::Idle;
        events.push_back({Event::Left});
        return true;
    }
    return fail("unknown message");
}

} // namespace cksb::net
