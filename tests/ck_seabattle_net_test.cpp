// ck-seabattle: network play without a window. Checks the message parser,
// the conversation rules and whole matches between two programs' worth of
// state over a real TCP connection on this machine, made with the shared
// network library (which has its own test for transport and discovery).
#include "../src/games/ck-seabattle/core/ai.hpp"
#include "../src/games/ck-seabattle/net/session.hpp"
#include "../src/shared/net/ck_net.h"

#include <cstdio>
#include <poll.h>

using namespace cksb;
using namespace cksb::net;

static int failures = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static void testProtocol()
{
    Msg m;
    const char *good[] = {"HELLO 1 Anna",        "HELLO 1 Anna Maria",  "RULES 0 1",  "RULES 1 0", "READY",
                          "FIRE 0 0",            "FIRE 9 9",            "RESULT 3 4 miss", "RESULT 3 4 hit",
                          "RESULT 3 4 sunk 4 3 4 h", "RESULT 3 5 sunk 0 3 1 v", "REVEAL 00h 02h 04h 06h 08h",
                          "REMATCH",             "BYE"};
    for (const char *g : good) {
        CHECK(parse(g, m));
        // What was understood is written the same way again.
        if (parse(g, m)) CHECK(encode(m) == g);
    }
    const char *bad[] = {"",
                         "hello 1 Anna",
                         "HELLO",
                         "HELLO 1",
                         "HELLO x Anna",
                         "HELLO 1 A name that is far too long to be a player name",
                         "RULES 1",
                         "RULES 2 0",
                         "RULES 1 0 1",
                         "READY now",
                         "FIRE 10 0",
                         "FIRE 0 -1",
                         "FIRE 0",
                         "FIRE 1 2 3",
                         "FIRE 0x1 2",
                         "FIRE 1e0 2",
                         "RESULT 3 4",
                         "RESULT 3 4 boom",
                         "RESULT 3 4 hit 1",
                         "RESULT 3 4 sunk 5 3 4 h",  // no such ship
                         "RESULT 3 4 sunk 4 3 4 d",  // no such direction
                         "RESULT 3 4 sunk 4 9 4 h",  // leaves the grid
                         "RESULT 3 4 sunk 4 6 6 h",  // does not cover the shot
                         "RESULT 3 4 sunk 4 3 4",
                         "REVEAL 00h 02h 04h 06h",
                         "REVEAL 00h 02h 04h 06h 08x",
                         "REVEAL 00h 02h 04h 06h 08h 09h",
                         "REMATCH 1",
                         "BYE BYE",
                         "QUIT",
                         "FIRE 1 2\tx"};
    for (const char *b : bad) {
        if (parse(b, m)) std::fprintf(stderr, "accepted: \"%s\"\n", b);
        CHECK(!parse(b, m));
    }
    CHECK(!parse(std::string(kMaxLine + 1, 'A'), m));
    CHECK(!parse(std::string("FIRE 1 2\0", 9), m));

    CHECK(cleanName("") == "Player");
    CHECK(cleanName("  Anna \n Maria ") == "Anna Maria");
    CHECK(cleanName(std::string(60, 'x')).size() == kMaxName);
    // A cut never ends inside a UTF-8 character ("ä" is two bytes).
    std::string umlauts;
    for (int i = 0; i < 20; ++i) umlauts += "\xC3\xA4";
    const std::string cut = cleanName("x" + umlauts);
    CHECK(cut.size() <= kMaxName && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80);
    CHECK((cut.size() - 1) % 2 == 0);
}

// One program: its match, the conversation and the connection.
struct Player {
    Match match;
    Session session{match};
    CkNetConn *conn = nullptr;
    Rng rng;
    Level level;
    std::vector<Event> seen;
    bool closed = false;

    Player(uint64_t seed, Level l) : rng(seed), level(l) {}
    ~Player() { ck_net_conn_close(conn); }
    void hangUp()
    {
        ck_net_conn_close(conn);
        conn = nullptr;
    }

    void flush()
    {
        for (const std::string &l : session.out) CHECK(ck_net_conn_send(conn, l.c_str()) == 0);
        session.out.clear();
        for (const Event &e : session.events) seen.push_back(e);
        session.events.clear();
    }
    // What a person at the screen would do next.
    void act()
    {
        if (session.state() == Session::State::Placing && !session.meReady()) {
            match.side[0].own.randomize(rng, match.rules);
            CHECK(session.ready());
        }
        if (session.state() == Session::State::Battle && !session.awaiting() && match.turn() == 0) {
            const Coord c = chooseShot(level, match.side[0].track, match.rules, rng);
            CHECK(c.valid() && session.fire(c.x, c.y));
        }
        flush();
    }
    int count(Event::Kind k) const
    {
        int n = 0;
        for (const Event &e : seen)
            if (e.kind == k) ++n;
        return n;
    }
};

// Moves bytes between the two until nothing happens any more or `done`.
template <class Done> static bool pump(Player &a, Player &b, Done done)
{
    for (int round = 0; round < 20000; ++round) {
        if (done()) return true;
        Player *ps[2] = {&a, &b};
        pollfd fds[2];
        for (int i = 0; i < 2; ++i) {
            fds[i].fd = ps[i]->conn ? ck_net_conn_fd(ps[i]->conn) : -1;
            fds[i].events = POLLIN | (ps[i]->conn && ck_net_conn_want_write(ps[i]->conn) ? POLLOUT : 0);
            fds[i].revents = 0;
        }
        if (poll(fds, 2, 2000) <= 0) return false;
        for (int i = 0; i < 2; ++i) {
            Player &p = *ps[i];
            if (!p.conn) continue;
            if (fds[i].revents & POLLOUT) CHECK(ck_net_conn_writable(p.conn) == 0);
            if (fds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                const auto onLine = [](const char *line, void *data) -> int {
                    Player &q = *static_cast<Player *>(data);
                    const bool ok = q.session.handle(line);
                    if (!ok) std::fprintf(stderr, "refused \"%s\": %s\n", line, q.session.error().c_str());
                    CHECK(ok);
                    return 0;
                };
                if (ck_net_conn_read(p.conn, onLine, &p) != 0) p.closed = true;
            }
            if (!p.closed) {
                p.act();
            } else { // the last lines may have arrived together with the end
                for (const Event &e : p.session.events) p.seen.push_back(e);
                p.session.events.clear();
            }
        }
    }
    return false;
}

static void connectPair(Player &host, Player &guest)
{
    char err[160] = "";
    CkNetListener *l = ck_net_listen(0, 1, err, sizeof err);
    CHECK(l && ck_net_listener_port(l) > 0);
    if (!l) return;
    const std::string address = "127.0.0.1:" + std::to_string(ck_net_listener_port(l));
    guest.conn = ck_net_connect(address.c_str(), kDefaultPort, kMaxLine, err, sizeof err);
    CHECK(guest.conn);
    pollfd lf{ck_net_listener_fd(l), POLLIN, 0};
    CHECK(poll(&lf, 1, 2000) == 1);
    host.conn = ck_net_accept(l, kMaxLine);
    CHECK(host.conn);
    ck_net_listener_close(l); // nobody else is served
}

static void testMatch(bool salvo)
{
    Player host(11, Level::Hard), guest(22, Level::Medium);
    host.match.rules.salvo = salvo;
    host.match.rules.mayTouch = false;
    connectPair(host, guest);
    host.session.start(true, "Host");
    guest.session.start(false, "Gast \xC3\xA4");
    host.flush();
    guest.flush();

    auto bothOver = [&] {
        return host.session.state() == Session::State::Over && guest.session.state() == Session::State::Over &&
               host.session.revealed() && guest.session.revealed();
    };
    CHECK(pump(host, guest, bothOver));
    CHECK(host.session.peerName() == "Gast \xC3\xA4" && guest.session.peerName() == "Host");
    // The guest plays by the host's rules.
    CHECK(guest.match.rules.salvo == salvo && !guest.match.rules.mayTouch);
    CHECK(guest.count(Event::RulesSet) == 1 && host.count(Event::RulesSet) == 0);
    CHECK(host.count(Event::Begin) == 1 && guest.count(Event::Begin) == 1);
    // Both agree on the winner and on every shot.
    CHECK(host.match.over() && guest.match.over());
    CHECK(host.match.winner() + guest.match.winner() == 1);
    CHECK(host.match.shotsFired(0) == guest.match.shotsFired(1));
    CHECK(host.match.shotsFired(1) == guest.match.shotsFired(0));
    CHECK(host.count(Event::MyShot) == guest.count(Event::TheirShot));
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            CHECK(host.match.side[0].track.at(x, y) == guest.match.side[1].track.at(x, y));
            CHECK(host.match.side[1].track.at(x, y) == guest.match.side[0].track.at(x, y));
        }
    // The fleets were shown and agree with what was answered.
    CHECK(host.count(Event::Revealed) == 1 && guest.count(Event::Revealed) == 1);
    for (const Player *p : {&host, &guest})
        for (const Event &e : p->seen)
            if (e.kind == Event::Revealed) CHECK(e.ok);
    CHECK(host.match.side[1].own.encode() == guest.match.side[0].own.encode());

    // Another battle: the guest fires first this time.
    const int firstShots = host.match.shotsFired(0);
    CHECK(firstShots >= 17);
    CHECK(guest.session.rematch());
    guest.flush();
    auto begun = [&] { return host.count(Event::Begin) == 2 && guest.count(Event::Begin) == 2; };
    CHECK(pump(host, guest, begun) || begun());
    CHECK(host.count(Event::Rematch) == 1 && guest.count(Event::Rematch) == 0);
    CHECK(pump(host, guest, bothOver));
    CHECK(host.match.winner() + guest.match.winner() == 1);

    // Leaving ends it for the other side too.
    Msg bye;
    bye.type = MsgType::Bye;
    CHECK(ck_net_conn_send(host.conn, encode(bye).c_str()) == 0);
    host.hangUp();
    pump(host, guest, [&] { return guest.closed; });
    CHECK(guest.closed);
    CHECK(guest.count(Event::Left) == 1 && guest.session.state() == Session::State::Idle);
}

// The first battle is opened by the host, the next by the guest.
static void testFirstTurn()
{
    Match hm, gm;
    Session h(hm), g(gm);
    Rng rng(5);
    auto pass = [&] {
        for (int i = 0; i < 8 && (!h.out.empty() || !g.out.empty()); ++i) {
            std::vector<std::string> a, b;
            a.swap(h.out);
            b.swap(g.out);
            for (auto &l : a) CHECK(g.handle(l));
            for (auto &l : b) CHECK(h.handle(l));
        }
    };
    h.start(true, "H");
    g.start(false, "G");
    pass();
    CHECK(h.state() == Session::State::Placing && g.state() == Session::State::Placing);
    CHECK(!h.ready()); // no fleet yet
    hm.side[0].own.randomize(rng, hm.rules);
    gm.side[0].own.randomize(rng, gm.rules);
    CHECK(h.ready() && !h.ready());
    CHECK(h.state() == Session::State::Placing); // waits for the guest
    CHECK(g.ready());
    pass();
    CHECK(h.state() == Session::State::Battle && g.state() == Session::State::Battle);
    CHECK(hm.turn() == 0 && gm.turn() == 1);
    CHECK(!g.fire(0, 0)); // not the guest's turn
    CHECK(h.fire(0, 0) && !h.fire(1, 1)); // one unanswered shot at a time
    pass();
    CHECK(!h.awaiting() && hm.side[0].track.at(0, 0) != Cell::Unknown);

    // Out-of-turn and nonsense messages end the conversation.
    {
        Match m2 = gm;
        Session bad(m2);
        bad.start(false, "x");
        CHECK(!bad.handle("READY") && !bad.error().empty()); // before the greeting
    }
    {
        Match m2;
        Session s(m2);
        s.start(true, "x");
        CHECK(s.handle("HELLO 1 y"));
        CHECK(!s.handle("RULES 1 1")); // only the host sets rules
    }
    {
        Match m2;
        Session s(m2);
        s.start(false, "x");
        CHECK(!s.handle("HELLO 2 y")); // another protocol version
    }
    CHECK(hm.turn() == 1 || hm.side[0].track.at(0, 0) != Cell::Miss);
    if (hm.turn() == 1) {
        CHECK(!h.handle("RESULT 5 5 miss")); // nothing was asked
    }
}

// A host that lies about a hit is found out when the fleets are shown.
static void testCheat()
{
    Match gm;
    Session g(gm);
    Rng rng(9);
    g.start(false, "G");
    g.out.clear();
    CHECK(g.handle("HELLO 1 Liar") && g.handle("RULES 0 1"));
    gm.side[0].own.randomize(rng, gm.rules);
    CHECK(g.ready());
    CHECK(g.handle("READY"));
    CHECK(g.state() == Session::State::Battle && gm.turn() == 1);
    // The liar's fleet lies in rows 0, 2, 4, 6 and 8 from column 0. It
    // sinks the guest's fleet shot by shot and calls every shot at it a miss.
    int gx = 0;
    for (int y = 0; y < kSize && !gm.over(); ++y)
        for (int x = 0; x < kSize && !gm.over(); ++x) {
            if (gm.side[0].own.shipAt(x, y) < 0) continue;
            CHECK(g.handle("FIRE " + std::to_string(x) + " " + std::to_string(y)));
            if (gm.over()) break;
            CHECK(gm.turn() == 0);
            CHECK(g.fire(gx % kSize, gx / kSize)); // (0,0), (1,0), ... lie on the carrier
            CHECK(g.handle("RESULT " + std::to_string(gx % kSize) + " " + std::to_string(gx / kSize) + " miss"));
            ++gx;
        }
    CHECK(gm.over() && gm.winner() == 1 && g.state() == Session::State::Over);
    CHECK(gx >= 5);
    g.events.clear();
    CHECK(g.handle("REVEAL 00h 02h 04h 06h 08h"));
    CHECK(g.events.size() == 1 && g.events[0].kind == Event::Revealed && !g.events[0].ok);
    CHECK(!g.handle("REVEAL 00h 02h 04h 06h 08h")); // only once

    // An answer that cannot be true is refused at once.
    Match m2;
    Session s(m2);
    s.start(true, "H");
    CHECK(s.handle("HELLO 1 G"));
    m2.side[0].own.randomize(rng, m2.rules);
    CHECK(s.ready() && s.handle("READY"));
    CHECK(s.fire(4, 4));
    CHECK(!s.handle("RESULT 4 4 sunk 4 4 4 h")); // a destroyer sunk by its first hit
}

int main()
{
    testProtocol();
    testFirstTurn();
    testCheat();
    testMatch(false);
    testMatch(true);
    if (failures) {
        std::fprintf(stderr, "ck-seabattle net test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("ck-seabattle net test: ok\n");
    return 0;
}
