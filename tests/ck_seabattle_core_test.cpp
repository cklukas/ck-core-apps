// ck-seabattle: headless tests for the grid, the turn order and the computer opponent.
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

#include "../src/games/ck-seabattle/core/ai.hpp"
#include "../src/games/ck-seabattle/core/board.hpp"
#include "../src/games/ck-seabattle/core/match.hpp"
#include "../src/games/ck-seabattle/core/settings.hpp"

using namespace cksb;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static void testPlacement()
{
    Rules classic, apart;
    apart.mayTouch = false;
    Board b;
    CHECK(shipLength(Carrier) == 5 && shipLength(Battleship) == 4 && shipLength(Cruiser) == 3 &&
          shipLength(Submarine) == 3 && shipLength(Destroyer) == 2);
    CHECK(coordName(1, 6) == "B7" && coordName(9, 9) == "J10");
    CHECK(b.place(Carrier, 0, 0, true, classic));
    CHECK(!b.canPlace(Battleship, 7, 0, true, classic));  // hangs off the grid
    CHECK(!b.canPlace(Battleship, 0, 7, false, classic)); // hangs off the grid
    CHECK(!b.canPlace(Battleship, 4, 0, false, classic)); // overlaps the carrier
    CHECK(b.canPlace(Battleship, 5, 0, true, classic));   // touching is fine in the classic rules
    CHECK(!b.canPlace(Battleship, 5, 0, true, apart));
    CHECK(!b.canPlace(Battleship, 5, 1, true, apart));    // not even corner to corner
    CHECK(b.canPlace(Battleship, 6, 0, true, apart));
    CHECK(b.canPlace(Carrier, 1, 0, true, classic));      // moving a ship ignores its old place
    CHECK(!b.complete());
    CHECK(b.shipAt(4, 0) == Carrier && b.shipAt(5, 0) == -1);
    b.remove(Carrier);
    CHECK(b.shipAt(4, 0) == -1);

    for (uint64_t seed = 1; seed <= 300; ++seed) {
        for (const Rules &r : {classic, apart}) {
            Rng rng(seed);
            Board f;
            f.randomize(rng, r);
            CHECK(f.complete());
            int cells = 0;
            for (int y = 0; y < kSize; ++y)
                for (int x = 0; x < kSize; ++x)
                    if (f.shipAt(x, y) >= 0) ++cells;
            CHECK(cells == 17);
            for (int t = 0; t < kShipTypes; ++t) {
                Board g = f;
                const Ship s = f.ship(t);
                g.remove(t);
                CHECK(g.canPlace(t, s.x, s.y, s.horizontal, r));
            }
            Board copy;
            CHECK(copy.decode(f.encode(), r));
            CHECK(copy.encode() == f.encode());
        }
    }
    Rng a(7), c(7);
    Board x, y;
    x.randomize(a, classic);
    y.randomize(c, classic);
    CHECK(x.encode() == y.encode()); // reproducible from the seed

    Board d;
    CHECK(!d.decode("", classic));
    CHECK(!d.decode("00h 00h 00h 00h 00h", classic));     // overlapping
    CHECK(!d.decode("60h 01h 02h 03h 04h", classic));     // carrier off the grid
    CHECK(!d.decode("00h 01h 02h 03h 04x", classic));
    CHECK(!d.decode("00h 01h 02h 03h 04h ", classic));
    CHECK(d.decode("00h 01h 02h 03h 04h", classic));
    CHECK(!d.decode("00h 01h 02h 03h 04h", apart));
}

static void testFire()
{
    Rules r;
    Board b;
    CHECK(b.decode("00h 02h 04h 06h 08h", r));
    CHECK(b.fire(-1, 0).kind == Shot::Invalid && b.fire(0, 10).kind == Shot::Invalid);
    CHECK(b.fire(9, 9).kind == Shot::Miss);
    CHECK(b.fire(9, 9).kind == Shot::Invalid); // repeated
    CHECK(b.shot(9, 9) == Cell::Miss && b.shot(8, 8) == Cell::Unknown);
    CHECK(b.fire(0, 8).kind == Shot::Hit);
    CHECK(b.shot(0, 8) == Cell::Hit && b.afloat() == 5);
    ShotReport s = b.fire(1, 8);
    CHECK(s.kind == Shot::Sunk && s.ship.type == Destroyer && s.ship.x == 0 && s.ship.y == 8 && s.ship.horizontal);
    CHECK(b.shot(0, 8) == Cell::Sunk && b.afloat() == 4 && !b.allSunk());

    Track t;
    ShotReport miss, hit;
    miss.kind = Shot::Miss;
    hit.kind = Shot::Hit;
    CHECK(t.record(9, 9, miss) && !t.record(9, 9, miss));
    CHECK(!t.record(1, 8, s));          // the other cell was never hit: impossible
    CHECK(t.at(1, 8) == Cell::Unknown); // and nothing changed
    CHECK(t.record(0, 8, hit));
    ShotReport wrong = s;
    wrong.ship.y = 7;
    CHECK(!t.record(1, 8, wrong)); // the sunk ship does not cover the shot
    CHECK(t.record(1, 8, s));
    CHECK(t.sunk(Destroyer) && t.sunkCount() == 1 && t.at(0, 8) == Cell::Sunk && t.unknownCount() == 97);
    CHECK(t.consistentWith(b));
    Board other;
    CHECK(other.decode("00h 02h 04h 06h 99h", r) == false);
    CHECK(other.decode("00h 02h 04h 06h 07h", r));
    CHECK(!t.consistentWith(other)); // claims the destroyer lay elsewhere
}

// Plays a whole battle with the computer on both sides.
static int playOut(Match &m, Level l0, Level l1, uint64_t seed)
{
    Rng rng(seed);
    m.reset();
    m.side[0].own.randomize(rng, m.rules);
    m.side[1].own.randomize(rng, m.rules);
    m.begin(int(seed % 2));
    int guard = 0;
    while (!m.over() && ++guard < 400) {
        const int p = m.turn();
        const int before = m.shotsLeft();
        CHECK(before >= 1 && before <= m.budget(p));
        Coord c = chooseShot(p == 0 ? l0 : l1, m.side[p].track, m.rules, rng);
        CHECK(c.valid());
        CHECK(m.side[p].track.at(c.x, c.y) == Cell::Unknown); // never fires twice at a cell
        CHECK(!m.canFire(1 - p, c.x, c.y));                   // the other side has to wait
        ShotReport r = m.fire(p, c.x, c.y);
        CHECK(r.kind != Shot::Invalid);
        CHECK(m.fire(p, c.x, c.y).kind == Shot::Invalid);
    }
    CHECK(m.over());
    const int w = m.winner();
    CHECK(w == 0 || w == 1);
    if (w == 0 || w == 1) {
        CHECK(m.side[1 - w].own.allSunk() && !m.side[w].own.allSunk());
        CHECK(m.side[w].track.sunkCount() == kShipTypes);
        CHECK(m.side[0].track.consistentWith(m.side[1].own));
        CHECK(m.side[1].track.consistentWith(m.side[0].own));
    }
    return w;
}

static void testMatch()
{
    Match m;
    for (uint64_t seed = 1; seed <= 40; ++seed) {
        m.rules = Rules();
        playOut(m, Level::Medium, Level::Hard, seed);
        // Classic rules: the sides alternate, so the shot counts differ by at most one.
        int d = m.shotsFired(0) - m.shotsFired(1);
        CHECK(d >= -1 && d <= 1);
        m.rules.salvo = true;
        m.rules.mayTouch = seed % 2 == 0;
        playOut(m, Level::Hard, Level::Easy, seed);
    }

    // Salvo: as many shots as own ships afloat.
    Match s;
    s.rules.salvo = true;
    CHECK(s.side[0].own.decode("00h 02h 04h 06h 08h", s.rules));
    CHECK(s.side[1].own.decode("00h 02h 04h 06h 08h", s.rules));
    s.begin(0);
    CHECK(s.turn() == 0 && s.shotsLeft() == 5 && s.budget(1) == 5);
    CHECK(s.fire(0, 0, 8).kind == Shot::Hit);
    CHECK(s.fire(0, 1, 8).kind == Shot::Sunk);
    CHECK(s.turn() == 0 && s.shotsLeft() == 3);
    CHECK(s.fire(0, 9, 9).kind == Shot::Miss && s.fire(0, 8, 9).kind == Shot::Miss && s.fire(0, 7, 9).kind == Shot::Miss);
    CHECK(s.turn() == 1 && s.shotsLeft() == 4); // the destroyer is gone: four shots
    CHECK(s.fire(0, 6, 9).kind == Shot::Invalid);
}

// Average number of shots a level needs to sink a random fleet.
static double averageShots(Level level, const Rules &rules)
{
    long total = 0;
    const int games = 150;
    for (int i = 0; i < games; ++i) {
        Rng rng(1000 + uint64_t(i));
        Board fleet;
        fleet.randomize(rng, rules);
        Track track;
        int shots = 0;
        while (track.sunkCount() < kShipTypes && shots < 101) {
            Coord c = chooseShot(level, track, rules, rng);
            if (!c.valid()) break;
            CHECK(track.record(c.x, c.y, fleet.fire(c.x, c.y)));
            ++shots;
        }
        CHECK(track.sunkCount() == kShipTypes);
        total += shots;
    }
    return double(total) / games;
}

static void testAi()
{
    Rules classic, apart;
    apart.mayTouch = false;
    const double easy = averageShots(Level::Easy, classic), medium = averageShots(Level::Medium, classic),
                 hard = averageShots(Level::Hard, classic), hardApart = averageShots(Level::Hard, apart);
    std::printf("ck-seabattle: average shots to sink a fleet: easy %.1f, medium %.1f, hard %.1f (apart %.1f)\n", easy,
                medium, hard, hardApart);
    CHECK(easy > 85);
    CHECK(medium < easy - 15);
    CHECK(hard < medium - 5);
    CHECK(hard < 55 && hardApart < 55);

    // A salvo never names a cell twice, and the last cells are still found.
    Track t;
    Rng rng(5);
    std::vector<Coord> pending;
    for (int i = 0; i < 100; ++i) {
        Coord c = chooseShot(Level::Hard, t, classic, rng, pending);
        CHECK(c.valid());
        for (const Coord &p : pending) CHECK(!(p == c));
        pending.push_back(c);
    }
    CHECK(!chooseShot(Level::Hard, t, classic, rng, pending).valid());
    CHECK(!chooseShot(Level::Easy, t, classic, rng, pending).valid());
    CHECK(!chooseShot(Level::Medium, t, classic, rng, pending).valid());

    // After a hit the stronger levels fire next to it.
    Track h;
    ShotReport hit;
    hit.kind = Shot::Hit;
    CHECK(h.record(4, 4, hit));
    for (Level l : {Level::Medium, Level::Hard}) {
        Coord c = chooseShot(l, h, classic, rng);
        CHECK(std::abs(c.x - 4) + std::abs(c.y - 4) == 1);
    }
}

static void testSettings(const std::string &dir)
{
    const std::string path = dir + "/ck-seabattle-test.conf";
    std::remove(path.c_str());
    {
        Settings s;
        s.open(path);
        CHECK(s.getInt("level", 1) == 1);
        s.setInt("level", 2);
        s.set("name", "Ada Lovelace");
    }
    Settings s;
    s.open(path);
    CHECK(s.getInt("level") == 2 && s.get("name") == "Ada Lovelace");
    std::remove(path.c_str());
}

int main(int argc, char **argv)
{
    testPlacement();
    testFire();
    testMatch();
    testAi();
    testSettings(argc > 1 ? argv[1] : ".");
    setLanguage(Lang::German);
    CHECK(std::string(tr(shipName(Submarine))) == "U-Boot");
    CHECK(trf({"%1 sinks %2", "%1 versenkt %2"}, "A", "B") == "A versenkt B");
    setLanguage(Lang::English);
    if (g_fail) {
        std::fprintf(stderr, "ck-seabattle core test: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("ck-seabattle core test: ok\n");
    return 0;
}
