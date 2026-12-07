// ck-seabattle: Motif shell of Sea Battle.
//
// The window is an XmMainWindow with a menu bar, a drawing area for the sea,
// a row of buttons and two status lines. BoardView paints the scene into a
// Cairo image surface that is pushed to the window with XPutImage, which
// works the same on X11 and in the Wayland session. A timer repaints the
// scene about twenty times a second while the water is animated.

#include <cairo.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <unistd.h>
#include <vector>

#include <X11/Intrinsic.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <Xm/CascadeB.h>
#include <Xm/DrawingA.h>
#include <Xm/Form.h>
#include <Xm/Label.h>
#include <Xm/MainW.h>
#include <Xm/MessageB.h>
#include <Xm/Protocols.h>
#include <Xm/PushB.h>
#include <Xm/RowColumn.h>
#include <Xm/Separator.h>
#include <Xm/Text.h>
#include <Xm/ToggleB.h>
#include <Xm/Xm.h>

extern "C" {
#include "../../../shared/about_dialog.h"
#include "../../../shared/config_utils.h"
#include "../../../shared/dpi_utils.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wwrite-strings"
#include "../ck-seabattle.l.pm"
#pragma GCC diagnostic pop
}

#include "../core/ai.hpp"
#include "../core/match.hpp"
#include "../core/settings.hpp"
#include "../text/help.hpp"
#include "board_view.hpp"

using namespace cksb;

namespace {

const char *const kConfigFile = "ck-seabattle.conf";
const int kFrameMs = 80;         // the slow water: about twelve pictures a second
const int kFastFrameMs = 40;     // while a shot effect plays
const int kComputerDelayMs = 750; // the computer "thinks" before it fires
const int kDemoDelayMs = 380;
const int kDemoRestartMs = 6000;

enum class Mode { Computer, Demo };
enum class Phase { Placing, Battle, Over };

struct App {
    XtAppContext ctx = nullptr;
    Widget top = nullptr, mainw = nullptr, canvas = nullptr;
    Widget message = nullptr, status = nullptr;
    Widget btnRandom = nullptr, btnClear = nullptr, btnStart = nullptr;
    Widget miRandom = nullptr, miStart = nullptr;
    Widget aboutShell = nullptr;
    Display *dpy = nullptr;
    GC gc = nullptr;

    BoardView view;
    cairo_surface_t *frame = nullptr;
    int frameW = 0, frameH = 0;
    bool envScale = false;
    std::string dumpPath; // --dump-frame: write the first frame as PNG and exit
    bool profile = false;

    // The game.
    Match match;
    Mode mode = Mode::Computer;
    Phase phase = Phase::Placing;
    Level level = Level::Medium;
    Rules rules; // as set in Options; a game keeps the rules it started with
    Rng rng;
    XtIntervalId stepTimer = 0;
    int lastX[2] = {-1, -1}, lastY[2] = {-1, -1};
    std::vector<Effect> effects;

    // Animation.
    bool animate = true, obscured = false, iconified = false;
    XtIntervalId frameTimer = 0;
    double t = 0; // seconds since the program started

    // Placing ships by hand.
    int dragType = -1, dragGrab = 0;
    bool dragHorizontal = true;
    int pointerX = 0, pointerY = 0;

    // Aiming.
    int aimX = -1, aimY = -1;
};

App A;
Settings S;

// ---------------------------------------------------------------- helpers

XmString xs(const std::string &s) { return XmStringCreateLocalized(const_cast<char *>(s.c_str())); }

void setLabel(Widget w, const std::string &s)
{
    if (!w) return;
    XmString x = xs(s.empty() ? std::string(" ") : s);
    XtVaSetValues(w, XmNlabelString, x, NULL);
    XmStringFree(x);
}

void setMessage(const std::string &s) { setLabel(A.message, s); }

double now()
{
    static timespec start = {0, 0};
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    if (!start.tv_sec && !start.tv_nsec) start = ts;
    return double(ts.tv_sec - start.tv_sec) + double(ts.tv_nsec - start.tv_nsec) / 1e9;
}

const char *levelKey(Level l) { return l == Level::Easy ? "easy" : l == Level::Hard ? "hard" : "medium"; }

LText levelName(Level l)
{
    if (l == Level::Easy) return {"Easy", "Leicht"};
    if (l == Level::Hard) return {"Hard", "Schwer"};
    return {"Medium", "Mittel"};
}

Board &myFleet() { return A.match.side[0].own; }

// ---------------------------------------------------------------- painting

void ensureFrame()
{
    Dimension w = 0, h = 0;
    XtVaGetValues(A.canvas, XmNwidth, &w, XmNheight, &h, NULL);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (A.frame && A.frameW == int(w) && A.frameH == int(h)) return;
    if (A.frame) cairo_surface_destroy(A.frame);
    A.frame = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    A.frameW = w;
    A.frameH = h;
    A.view.resize(w, h);
}

// Copies a rectangle of the frame to the window.
void present(int x, int y, int w, int h)
{
    if (!A.frame || !XtIsRealized(A.canvas)) return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > A.frameW) w = A.frameW - x;
    if (y + h > A.frameH) h = A.frameH - y;
    if (w <= 0 || h <= 0) return;

    Window win = XtWindow(A.canvas);
    XWindowAttributes wa;
    if (!XGetWindowAttributes(A.dpy, win, &wa)) return;
    cairo_surface_flush(A.frame);
    unsigned char *data = cairo_image_surface_get_data(A.frame);
    const int stride = cairo_image_surface_get_stride(A.frame);
    XImage *img = XCreateImage(A.dpy, wa.visual, unsigned(wa.depth), ZPixmap, 0, nullptr, unsigned(A.frameW),
                               unsigned(A.frameH), 32, 0);
    if (!img) return;
    const int one = 1;
    const bool hostLsb = *reinterpret_cast<const char *>(&one) == 1;
    if (img->bits_per_pixel == 32 && img->red_mask == 0xFF0000 && img->green_mask == 0x00FF00 &&
        img->blue_mask == 0x0000FF) {
        // Cairo ARGB32 is native-endian 0xAARRGGBB: hand the buffer over as is.
        img->data = reinterpret_cast<char *>(data);
        img->bytes_per_line = stride;
        img->byte_order = hostLsb ? LSBFirst : MSBFirst;
        XPutImage(A.dpy, win, A.gc, img, x, y, x, y, unsigned(w), unsigned(h));
        img->data = nullptr;
    } else {
        // Unusual visual: convert the rectangle pixel by pixel.
        img->data = static_cast<char *>(std::calloc(size_t(img->bytes_per_line), size_t(A.frameH)));
        if (img->data) {
            auto chan = [](unsigned v, unsigned long mask) -> unsigned long {
                if (!mask) return 0;
                int shift = 0, bits = 0;
                while (!((mask >> shift) & 1)) ++shift;
                while ((mask >> (shift + bits)) & 1) ++bits;
                unsigned long scaled = bits >= 8 ? (unsigned long)v << (bits - 8) : v >> (8 - bits);
                return (scaled << shift) & mask;
            };
            for (int yy = y; yy < y + h; ++yy) {
                const unsigned *row = reinterpret_cast<const unsigned *>(data + yy * stride);
                for (int xx = x; xx < x + w; ++xx) {
                    unsigned p = row[xx];
                    XPutPixel(img, xx, yy,
                              chan((p >> 16) & 0xFF, img->red_mask) | chan((p >> 8) & 0xFF, img->green_mask) |
                                  chan(p & 0xFF, img->blue_mask));
                }
            }
            XPutImage(A.dpy, win, A.gc, img, x, y, x, y, unsigned(w), unsigned(h));
        }
    }
    XDestroyImage(img);
}

bool revealEnemy() { return A.mode == Mode::Demo || A.phase == Phase::Over; }

Scene buildScene()
{
    Scene sc;
    sc.own = &A.match.side[0].own;
    sc.track = &A.match.side[0].track;
    if (revealEnemy() && A.match.side[1].own.complete()) sc.foeReveal = &A.match.side[1].own;
    if (A.mode == Mode::Demo) {
        sc.ownTitle = tr({"Fleet A", "Flotte A"});
        sc.targetTitle = tr({"Fleet B", "Flotte B"});
    } else {
        sc.ownTitle = tr({"Your Fleet", "Deine Flotte"});
        sc.targetTitle = tr({"Enemy Waters", "Gegnerische Gew\xC3\xA4sser"});
    }
    if (A.phase == Phase::Placing) {
        sc.placing = true;
        sc.targetTitle = tr({"Place Your Ships", "Schiffe aufstellen"});
        sc.hintLines = {tr({"Drag the ships onto the sea.", "Ziehe die Schiffe aufs Meer."}),
                        tr({"A right click turns a ship.", "Ein Rechtsklick dreht ein Schiff."})};
        if (A.dragType >= 0) {
            sc.dragType = A.dragType;
            sc.dragHorizontal = A.dragHorizontal;
            int x = 0, y = 0;
            if (A.view.snapShip(A.pointerX, A.pointerY, A.dragGrab, A.dragHorizontal, x, y)) {
                sc.dragSnapped = true;
                sc.dragX = x;
                sc.dragY = y;
                sc.dragValid = myFleet().canPlace(A.dragType, x, y, A.dragHorizontal, A.match.rules);
            } else {
                double fx, fy;
                A.view.seaAt(A.pointerX, A.pointerY, fx, fy);
                sc.dragFx = fx - (A.dragHorizontal ? A.dragGrab + 0.5 : 0.5);
                sc.dragFy = fy - (A.dragHorizontal ? 0.5 : A.dragGrab + 0.5);
            }
        }
    }
    if (A.phase == Phase::Battle && A.mode == Mode::Computer && A.match.turn() == 0 && inGrid(A.aimX, A.aimY)) {
        sc.aimX = A.aimX;
        sc.aimY = A.aimY;
        sc.aimOpen = A.match.side[0].track.at(A.aimX, A.aimY) == Cell::Unknown;
    }
    for (int g = 0; g < 2; ++g) {
        sc.lastX[g] = A.lastX[g];
        sc.lastY[g] = A.lastY[g];
    }
    if (A.animate) sc.effects = A.effects;
    return sc;
}

// Paints the scene and shows it. With `full` false only the part that moves
// by itself (the water with fire and smoke) is painted and sent to the
// window, which is what keeps the animation cheap.
void repaintAll(bool full = true)
{
    if (!A.canvas || !XtIsRealized(A.canvas)) return;
    const bool fresh = !A.frame;
    ensureFrame();
    int rx = 0, ry = 0, rw = A.frameW, rh = A.frameH;
    if (!full && !fresh) A.view.animatedRect(rx, ry, rw, rh);
    const double t0 = A.profile ? now() : 0;
    cairo_t *cr = cairo_create(A.frame);
    cairo_rectangle(cr, rx, ry, rw, rh);
    cairo_clip(cr);
    // With the animation switched off the picture stands still: time 0.
    A.view.paint(cr, buildScene(), A.animate ? A.t : 0.0, A.animate);
    cairo_destroy(cr);
    const double t1 = A.profile ? now() : 0;
    present(rx, ry, rw, rh);
    if (A.profile) {
        // CK_SEABATTLE_PROFILE=1: average cost of a frame, printed every 100 frames.
        XSync(A.dpy, False);
        static double paintSum = 0, presentSum = 0;
        static int frames = 0;
        paintSum += t1 - t0;
        presentSum += now() - t1;
        if (++frames == 100) {
            std::printf("ck-seabattle: %dx%d paint %.1f ms, present %.1f ms per frame\n", A.frameW, A.frameH,
                        paintSum * 10, presentSum * 10);
            std::fflush(stdout);
            paintSum = presentSum = 0;
            frames = 0;
        }
    }
}

void frameTick(XtPointer, XtIntervalId *);

// Starts or stops the animation timer according to the options and to
// whether the window can be seen at all.
void updateAnimation()
{
    const bool run = A.animate && !A.obscured && !A.iconified && A.canvas && XtIsRealized(A.canvas);
    if (run && !A.frameTimer)
        A.frameTimer = XtAppAddTimeOut(A.ctx, A.effects.empty() ? kFrameMs : kFastFrameMs, frameTick, nullptr);
    if (!run && A.frameTimer) {
        XtRemoveTimeOut(A.frameTimer);
        A.frameTimer = 0;
    }
}

void frameTick(XtPointer, XtIntervalId *)
{
    A.frameTimer = 0;
    A.t = now();
    // Effects can play anywhere, so they need the whole picture, and one
    // more whole picture after the last one has ended.
    const bool hadEffects = !A.effects.empty();
    A.effects.erase(std::remove_if(A.effects.begin(), A.effects.end(),
                                   [](const Effect &e) { return A.t - e.start > kEffectSeconds; }),
                    A.effects.end());
    repaintAll(hadEffects);
    updateAnimation();
}

// Shows a change at once. While the animation runs the next frame would
// show it too, but only up to 80 ms later, which feels slow under the pointer.
void refresh()
{
    A.t = now();
    repaintAll();
}

// ---------------------------------------------------------------- game flow

void stepTimerCb(XtPointer, XtIntervalId *);
void newGame(Mode mode);

void cancelStep()
{
    if (A.stepTimer) XtRemoveTimeOut(A.stepTimer);
    A.stepTimer = 0;
}

void scheduleStep(int ms)
{
    cancelStep();
    A.stepTimer = XtAppAddTimeOut(A.ctx, (unsigned long)ms, stepTimerCb, nullptr);
}

void updateTitle()
{
    std::string t = tr({"Sea Battle", "Schiffe versenken"});
    if (A.mode == Mode::Demo) t += std::string(" - ") + tr({"Demo", "Demo"});
    else t += std::string(" - ") + tr({"Computer", "Computer"}) + " (" + tr(levelName(A.level)) + ")";
    XtVaSetValues(A.top, XmNtitle, t.c_str(), XmNiconName, tr({"Sea Battle", "Schiffe versenken"}), NULL);
}

std::string sideName(int side, bool capital)
{
    if (A.mode == Mode::Demo) return side == 0 ? tr({"Fleet A", "Flotte A"}) : tr({"Fleet B", "Flotte B"});
    if (side == 0) return capital ? tr({"You", "Du"}) : tr({"you", "du"});
    return capital ? tr({"The computer", "Der Computer"}) : tr({"the computer", "der Computer"});
}

void updateStatus()
{
    const bool placing = A.phase == Phase::Placing;
    XtSetSensitive(A.btnRandom, placing);
    XtSetSensitive(A.btnClear, placing);
    XtSetSensitive(A.btnStart, placing && myFleet().complete());
    XtSetSensitive(A.miRandom, placing);
    XtSetSensitive(A.miStart, placing && myFleet().complete());

    std::string s;
    if (placing) {
        int placed = 0;
        for (int t = 0; t < kShipTypes; ++t)
            if (myFleet().ship(t).placed) ++placed;
        s = trf({"%1 of 5 ships placed", "%1 von 5 Schiffen aufgestellt"}, std::to_string(placed));
    } else {
        const int mine = kShipTypes - A.match.side[1].track.sunkCount();
        const int theirs = kShipTypes - A.match.side[0].track.sunkCount();
        if (A.phase == Phase::Battle) {
            if (A.mode == Mode::Demo) s = trf({"%1 fires", "%1 schie\xC3\x9Ft"}, sideName(A.match.turn(), true));
            else if (A.match.turn() == 0) s = tr({"Your turn", "Du bist am Zug"});
            else s = tr({"The computer's turn", "Der Computer ist am Zug"});
            if (A.match.rules.salvo)
                s += trf({" - %1 shot(s) left", " - noch %1 Schuss"}, std::to_string(A.match.shotsLeft()));
            s += "    ";
        }
        s += std::string(tr({"Afloat: ", "Schwimmend: "})) + sideName(0, false) + " " + std::to_string(mine) + ", " +
             sideName(1, false) + " " + std::to_string(theirs);
    }
    std::string rules;
    if (A.match.rules.salvo) rules += tr({"Salvo", "Salve"});
    if (!A.match.rules.mayTouch) {
        if (!rules.empty()) rules += ", ";
        rules += tr({"ships apart", "Schiffe mit Abstand"});
    }
    if (!rules.empty()) s += "    [" + rules + "]";
    setLabel(A.status, s);
}

void finish()
{
    A.phase = Phase::Over;
    cancelStep();
    const int w = A.match.winner();
    if (A.mode == Mode::Demo) {
        setMessage(trf({"%1 wins after %2 shots. A new battle begins shortly.",
                        "%1 gewinnt nach %2 Sch\xC3\xBCssen. Gleich beginnt ein neues Gefecht."},
                       sideName(w, true), std::to_string(A.match.shotsFired(w))));
        scheduleStep(kDemoRestartMs);
    } else {
        const std::string key = levelKey(A.level);
        if (w == 0) {
            S.setInt("won_" + key, S.getInt("won_" + key) + 1);
            setMessage(trf({"Victory! You sank the whole enemy fleet with %1 shots.",
                            "Sieg! Du hast die ganze gegnerische Flotte mit %1 Sch\xC3\xBCssen versenkt."},
                           std::to_string(A.match.shotsFired(0))));
        } else {
            setMessage(tr({"Your fleet is sunk - the computer wins. The board shows where its ships lay.",
                           "Deine Flotte ist versenkt - der Computer gewinnt. Die Tafel zeigt, wo seine Schiffe lagen."}));
        }
    }
    updateStatus();
}

// Reports a shot that was just fired and moves the game on.
void afterShot(int attacker, int x, int y, const ShotReport &r)
{
    const int grid = attacker == 0 ? 1 : 0; // my shots show on the target board
    A.lastX[grid] = x;
    A.lastY[grid] = y;
    if (A.animate) {
        A.effects.push_back({grid, x, y, r.kind != Shot::Miss, now()});
        // Switch to the quick frame rate for the effect.
        if (A.frameTimer) {
            XtRemoveTimeOut(A.frameTimer);
            A.frameTimer = 0;
        }
        updateAnimation();
    }

    std::string what;
    const std::string cell = coordName(x, y);
    if (A.mode == Mode::Demo || attacker == 1) {
        const std::string who = sideName(attacker, true);
        if (r.kind == Shot::Miss) what = trf({"%1 fires at %2: miss.", "%1 schie\xC3\x9Ft auf %2: daneben."}, who, cell);
        else if (r.kind == Shot::Hit) what = trf({"%1 fires at %2: hit!", "%1 schie\xC3\x9Ft auf %2: Treffer!"}, who, cell);
        else
            what = trf({"%1 fires at %2 and sinks the %3!", "%1 schie\xC3\x9Ft auf %2 und versenkt: %3!"}, who, cell,
                       tr(shipName(r.ship.type)));
    } else {
        if (r.kind == Shot::Miss) what = trf({"%1: miss.", "%1: daneben."}, cell);
        else if (r.kind == Shot::Hit) what = trf({"%1: hit!", "%1: Treffer!"}, cell);
        else what = trf({"%1: hit - you sank the %2!", "%1: Treffer - versenkt: %2!"}, cell, tr(shipName(r.ship.type)));
    }
    setMessage(what);

    if (A.match.over()) {
        finish();
    } else {
        updateStatus();
        if (A.mode == Mode::Demo) scheduleStep(kDemoDelayMs);
        else if (A.match.turn() == 1) scheduleStep(kComputerDelayMs);
    }
    refresh();
}

void stepTimerCb(XtPointer, XtIntervalId *)
{
    A.stepTimer = 0;
    if (A.phase == Phase::Over) {
        if (A.mode == Mode::Demo) newGame(Mode::Demo);
        return;
    }
    if (A.phase != Phase::Battle) return;
    const int p = A.match.turn();
    if (A.mode == Mode::Computer && p != 1) return;
    const Coord c = chooseShot(A.level, A.match.side[p].track, A.match.rules, A.rng);
    if (!c.valid()) return;
    const ShotReport r = A.match.fire(p, c.x, c.y);
    if (r.kind != Shot::Invalid) afterShot(p, c.x, c.y, r);
}

void playerFire(int x, int y)
{
    if (A.phase != Phase::Battle || A.mode != Mode::Computer) return;
    if (A.match.turn() != 0) {
        setMessage(tr({"Wait - the computer is firing.", "Warte - der Computer schie\xC3\x9Ft gerade."}));
        return;
    }
    if (!A.match.canFire(0, x, y)) {
        setMessage(trf({"You have already fired at %1.", "Auf %1 hast du schon geschossen."}, coordName(x, y)));
        return;
    }
    const ShotReport r = A.match.fire(0, x, y);
    if (r.kind != Shot::Invalid) afterShot(0, x, y, r);
}

void startBattle()
{
    if (A.phase != Phase::Placing || !myFleet().complete()) return;
    A.dragType = -1;
    A.match.begin(0);
    A.phase = Phase::Battle;
    const std::string key = levelKey(A.level);
    S.setInt("played_" + key, S.getInt("played_" + key) + 1);
    setMessage(tr({"The battle begins. Fire at the upright board: click a cell, or use the arrow keys and space.",
                   "Das Gefecht beginnt. Schie\xC3\x9F" "e auf die Tafel: Klick auf ein K\xC3\xA4stchen, oder Pfeiltasten und Leertaste."}));
    updateStatus();
    refresh();
}

void newGame(Mode mode)
{
    cancelStep();
    A.mode = mode;
    A.match.reset();
    A.match.rules = A.rules;
    A.effects.clear();
    A.dragType = -1;
    A.aimX = A.aimY = -1;
    for (int g = 0; g < 2; ++g) A.lastX[g] = A.lastY[g] = -1;
    A.match.side[1].own.randomize(A.rng, A.match.rules);
    if (mode == Mode::Demo) {
        A.match.side[0].own.randomize(A.rng, A.match.rules);
        A.match.begin(int(A.rng.below(2)));
        A.phase = Phase::Battle;
        setMessage(tr({"Demo: the computer plays against itself. Game > New Game starts your own battle.",
                       "Demo: Der Computer spielt gegen sich selbst. Spiel > Neues Spiel startet dein eigenes Gefecht."}));
        scheduleStep(kDemoDelayMs);
    } else {
        A.phase = Phase::Placing;
        setMessage(tr({"Place your five ships on the sea, then press Start Battle.",
                       "Stelle deine f\xC3\xBCnf Schiffe auf dem Meer auf und dr\xC3\xBC" "cke dann \"Gefecht beginnen\"."}));
    }
    updateTitle();
    updateStatus();
    refresh();
}

// ---------------------------------------------------------------- placing ships

void placementChanged()
{
    if (myFleet().complete())
        setMessage(tr({"All ships are placed. Press Start Battle, or move ships around first.",
                       "Alle Schiffe sind aufgestellt. Dr\xC3\xBC" "cke \"Gefecht beginnen\" oder verschiebe noch Schiffe."}));
    updateStatus();
    refresh();
}

// Turns a placed ship where it lies, keeping the clicked cell if possible.
void turnPlacedShip(int type, int cellX, int cellY)
{
    const Ship s = myFleet().ship(type);
    const int k = s.horizontal ? cellX - s.x : cellY - s.y; // the clicked cell along the ship
    const bool h = !s.horizontal;
    const int tries[2][2] = {{h ? cellX - k : cellX, h ? cellY : cellY - k}, {s.x, s.y}};
    for (const auto &p : tries) {
        if (myFleet().place(type, p[0], p[1], h, A.match.rules)) {
            placementChanged();
            return;
        }
    }
    setMessage(tr({"There is no room to turn the ship here.", "Hier ist kein Platz, um das Schiff zu drehen."}));
}

void placingPress(XButtonEvent &e)
{
    A.pointerX = e.x;
    A.pointerY = e.y;
    const bool turn = e.button == Button3 || e.button == Button2 || e.button == Button4 || e.button == Button5;
    if (A.dragType >= 0) {
        if (turn) {
            A.dragHorizontal = !A.dragHorizontal;
            refresh();
        }
        return;
    }
    int grid = 0, x = 0, y = 0;
    const bool onSea = A.view.cellAt(e.x, e.y, grid, x, y) && grid == 0;
    const int placed = onSea ? myFleet().shipAt(x, y) : -1;
    if (turn) {
        if ((e.button == Button3 || e.button == Button2) && placed >= 0) turnPlacedShip(placed, x, y);
        return;
    }
    if (e.button != Button1) return;
    if (placed >= 0) {
        const Ship &s = myFleet().ship(placed);
        A.dragType = placed;
        A.dragHorizontal = s.horizontal;
        A.dragGrab = s.horizontal ? x - s.x : y - s.y;
    } else {
        const int t = A.view.trayShipAt(myFleet(), e.x, e.y);
        if (t < 0) return;
        double fx, fy, tx, ty;
        A.view.seaAt(e.x, e.y, fx, fy);
        A.view.trayPos(t, tx, ty);
        A.dragType = t;
        A.dragHorizontal = false; // as it lies waiting
        A.dragGrab = std::clamp(int(std::floor(fy - ty)), 0, shipLength(t) - 1);
    }
    refresh();
}

void placingRelease(XButtonEvent &e)
{
    if (e.button != Button1 || A.dragType < 0) return;
    A.pointerX = e.x;
    A.pointerY = e.y;
    const int type = A.dragType;
    int x = 0, y = 0;
    A.dragType = -1;
    if (A.view.snapShip(e.x, e.y, A.dragGrab, A.dragHorizontal, x, y)) {
        if (!myFleet().place(type, x, y, A.dragHorizontal, A.match.rules)) {
            setMessage(A.match.rules.mayTouch
                           ? tr({"The ship does not fit there: it must lie inside the grid and not on another ship.",
                                 "Dort passt das Schiff nicht hin: Es muss im Feld liegen und nicht auf einem anderen Schiff."})
                           : tr({"The ship does not fit there: ships must keep one cell of water between them.",
                                 "Dort passt das Schiff nicht hin: Zwischen Schiffen muss ein K\xC3\xA4stchen Wasser bleiben."}));
            refresh();
            return;
        }
    } else {
        myFleet().remove(type); // dropped beside the sea: back to the waiting ships
    }
    placementChanged();
}

// ---------------------------------------------------------------- input

void inputHandler(Widget, XtPointer, XEvent *ev, Boolean *)
{
    switch (ev->type) {
    case ButtonPress:
        XmProcessTraversal(A.canvas, XmTRAVERSE_CURRENT);
        if (A.phase == Phase::Placing) {
            placingPress(ev->xbutton);
        } else if (ev->xbutton.button == Button1) {
            int grid = 0, x = 0, y = 0;
            if (A.view.cellAt(ev->xbutton.x, ev->xbutton.y, grid, x, y)) {
                if (grid == 1) {
                    A.aimX = x;
                    A.aimY = y;
                    playerFire(x, y);
                } else if (A.phase == Phase::Battle && A.mode == Mode::Computer) {
                    setMessage(tr({"That is your own sea. Fire at the upright board behind it.",
                                   "Das ist dein eigenes Meer. Schie\xC3\x9F" "e auf die Tafel dahinter."}));
                }
            }
        }
        break;
    case ButtonRelease:
        if (A.phase == Phase::Placing) placingRelease(ev->xbutton);
        break;
    case MotionNotify: {
        A.pointerX = ev->xmotion.x;
        A.pointerY = ev->xmotion.y;
        if (A.phase == Phase::Placing) {
            if (A.dragType >= 0) refresh();
            break;
        }
        int grid = 0, x = -1, y = -1;
        if (!A.view.cellAt(ev->xmotion.x, ev->xmotion.y, grid, x, y) || grid != 1) x = y = -1;
        if (x != A.aimX || y != A.aimY) {
            // Leaving the board keeps the cross hairs where the keys can move them on.
            if (x >= 0) {
                A.aimX = x;
                A.aimY = y;
                refresh();
            }
        }
        break;
    }
    case KeyPress: {
        const KeySym ks = XLookupKeysym(&ev->xkey, 0);
        if (A.phase == Phase::Placing) {
            if ((ks == XK_r || ks == XK_R) && A.dragType >= 0) {
                A.dragHorizontal = !A.dragHorizontal;
                refresh();
            }
            break;
        }
        if (A.phase != Phase::Battle || A.mode != Mode::Computer) break;
        int dx = 0, dy = 0;
        if (ks == XK_Left || ks == XK_KP_Left) dx = -1;
        else if (ks == XK_Right || ks == XK_KP_Right) dx = 1;
        else if (ks == XK_Up || ks == XK_KP_Up) dy = -1;
        else if (ks == XK_Down || ks == XK_KP_Down) dy = 1;
        else if (ks == XK_space || ks == XK_Return || ks == XK_KP_Enter) {
            if (inGrid(A.aimX, A.aimY)) playerFire(A.aimX, A.aimY);
            break;
        } else {
            break;
        }
        if (!inGrid(A.aimX, A.aimY)) {
            A.aimX = A.aimY = 4;
        } else {
            A.aimX = std::clamp(A.aimX + dx, 0, kSize - 1);
            A.aimY = std::clamp(A.aimY + dy, 0, kSize - 1);
        }
        refresh();
        break;
    }
    case VisibilityNotify:
        A.obscured = ev->xvisibility.state == VisibilityFullyObscured;
        updateAnimation();
        break;
    default: break;
    }
}

void shellHandler(Widget, XtPointer, XEvent *ev, Boolean *)
{
    if (ev->type == UnmapNotify) A.iconified = true;
    else if (ev->type == MapNotify) A.iconified = false;
    else return;
    updateAnimation();
}

void exposeCb(Widget, XtPointer, XtPointer call)
{
    auto *cbs = static_cast<XmDrawingAreaCallbackStruct *>(call);
    if (!A.frame) {
        repaintAll();
    } else if (cbs && cbs->event && cbs->event->type == Expose) {
        const XExposeEvent &e = cbs->event->xexpose;
        present(e.x, e.y, e.width, e.height);
    } else {
        present(0, 0, A.frameW, A.frameH);
    }
    updateAnimation();
    if (!A.dumpPath.empty() && A.frame) {
        cairo_status_t st = cairo_surface_write_to_png(A.frame, A.dumpPath.c_str());
        std::printf("ck-seabattle: frame %dx%d ui-scale %.2f unit %.3f -> %s\n", A.frameW, A.frameH, A.view.uiScale(),
                    A.view.unit(), A.dumpPath.c_str());
        std::exit(st == CAIRO_STATUS_SUCCESS ? 0 : 1);
    }
}

void resizeCb(Widget, XtPointer, XtPointer)
{
    if (!XtIsRealized(A.canvas)) return;
    if (A.frame) {
        // A new size needs a new frame, painted completely.
        cairo_surface_destroy(A.frame);
        A.frame = nullptr;
    }
    repaintAll();
}

// Takes the colours around the sea from the window, so the game follows the
// desktop's colour palette.
void adoptWidgetColors()
{
    Pixel bg = 0, fg = 0;
    Colormap cmap = 0;
    XtVaGetValues(A.canvas, XmNbackground, &bg, XmNforeground, &fg, XmNcolormap, &cmap, NULL);
    XColor c[2];
    c[0].pixel = bg;
    c[1].pixel = fg;
    if (!cmap || !XQueryColors(A.dpy, cmap, c, 2)) return;
    const double b[3] = {c[0].red / 65535.0, c[0].green / 65535.0, c[0].blue / 65535.0};
    const double f[3] = {c[1].red / 65535.0, c[1].green / 65535.0, c[1].blue / 65535.0};
    A.view.setColors(b, f);
}

void fitWindow()
{
    int w = 0, h = 0;
    A.view.preferredSize(w, h);
    if (!XtIsRealized(A.top)) {
        XtVaSetValues(A.canvas, XmNwidth, (Dimension)w, XmNheight, (Dimension)h, NULL);
        return;
    }
    Dimension sw = 0, sh = 0, cw = 0, ch = 0;
    XtVaGetValues(A.top, XmNwidth, &sw, XmNheight, &sh, NULL);
    XtVaGetValues(A.canvas, XmNwidth, &cw, XmNheight, &ch, NULL);
    int nw = w + std::max(0, int(sw) - int(cw)), nh = h + std::max(0, int(sh) - int(ch));
    nw = std::min(nw, WidthOfScreen(XtScreen(A.top)));
    nh = std::min(nh, HeightOfScreen(XtScreen(A.top)));
    XtVaSetValues(A.top, XmNwidth, (Dimension)nw, XmNheight, (Dimension)nh, NULL);
}

void scaleChangedCb(Widget, double, double newScale, XtPointer)
{
    if (A.envScale) return;
    newScale = std::clamp(newScale, 1.0, 4.0);
    if (std::fabs(newScale - A.view.uiScale()) < 0.01) return;
    A.view.setUiScale(newScale);
    fitWindow();
    repaintAll();
}

// ---------------------------------------------------------------- dialogs

void showTextDialog(const std::string &title, const std::string &text, int rows)
{
    Arg a[8];
    int n = 0;
    XmString xt = xs(title);
    XtSetArg(a[n], XmNdialogTitle, xt); n++;
    XtSetArg(a[n], XmNautoUnmanage, True); n++;
    Widget dlg = XmCreateTemplateDialog(A.top, const_cast<char *>("helpDialog"), a, n);
    XmStringFree(xt);
    XmString ok = xs(tr({"Close", "Schlie\xC3\x9F" "en"}));
    XtVaSetValues(dlg, XmNokLabelString, ok, NULL);
    XmStringFree(ok);

    n = 0;
    XtSetArg(a[n], XmNeditMode, XmMULTI_LINE_EDIT); n++;
    XtSetArg(a[n], XmNeditable, False); n++;
    XtSetArg(a[n], XmNcursorPositionVisible, False); n++;
    XtSetArg(a[n], XmNrows, rows); n++;
    XtSetArg(a[n], XmNcolumns, 76); n++;
    XtSetArg(a[n], XmNscrollHorizontal, False); n++;
    XtSetArg(a[n], XmNwordWrap, True); n++;
    Widget txt = XmCreateScrolledText(dlg, const_cast<char *>("helpText"), a, n);
    XmRenderTable rt = ck_dpi_create_xft_render_table(A.top, "monospace", NULL, 10);
    if (rt) {
        XtVaSetValues(txt, XmNrenderTable, rt, NULL);
        XmRenderTableFree(rt);
    }
    XmTextSetString(txt, const_cast<char *>(text.c_str()));
    XtManageChild(txt);
    XtAddCallback(dlg, XmNokCallback, [](Widget w, XtPointer, XtPointer) { XtDestroyWidget(XtParent(w)); }, nullptr);
    XtManageChild(dlg);
}

void statisticsCb(Widget, XtPointer, XtPointer)
{
    std::string text = tr({"BATTLES AGAINST THE COMPUTER\n\nLevel        Played    Won\n",
                           "GEFECHTE GEGEN DEN COMPUTER\n\nStufe      Gespielt  Gewonnen\n"});
    for (Level l : {Level::Easy, Level::Medium, Level::Hard}) {
        char line[160];
        const std::string key = levelKey(l);
        std::snprintf(line, sizeof line, "%-10s %8d %8d\n", tr(levelName(l)), S.getInt("played_" + key),
                      S.getInt("won_" + key));
        text += line;
    }
    showTextDialog(tr({"Statistics", "Statistik"}), text, 8);
}

void howToCb(Widget, XtPointer, XtPointer)
{
    showTextDialog(tr({"How to Play", "So wird gespielt"}), tr(kHowToPlay), 28);
}

void aboutCb(Widget, XtPointer, XtPointer)
{
    if (A.aboutShell) {
        XtPopup(A.aboutShell, XtGrabNone);
        if (XtIsRealized(A.aboutShell)) XRaiseWindow(A.dpy, XtWindow(A.aboutShell));
        return;
    }
    Widget shell = nullptr;
    Widget notebook = about_dialog_build(A.top, "about_seabattle",
                                         tr({"About Sea Battle", "\xC3\x9C" "ber Schiffe versenken"}), &shell);
    if (!notebook || !shell) return;
    A.aboutShell = shell;
    XtAddCallback(shell, XmNdestroyCallback, [](Widget, XtPointer, XtPointer) { A.aboutShell = nullptr; }, nullptr);
    about_add_standard_pages(notebook, 1, "Sea Battle", "Sea Battle for CK-Core",
                             " (c) 2026 C. Klukas\n\nSink the enemy fleet before it sinks yours.\n"
                             "Environment:\n  CK_SEABATTLE_SCALE=1.5\n  CK_SEABATTLE_LANG=de",
                             True);
    double s = ck_dpi_get_widget_scale(A.top);
    XtVaSetValues(shell, XmNwidth, ck_dpi_scale_dim(700, s), XmNheight, ck_dpi_scale_dim(550, s), NULL);
    XtPopup(shell, XtGrabNone);
}

// ---------------------------------------------------------------- menu callbacks

void newComputerCb(Widget, XtPointer, XtPointer) { newGame(Mode::Computer); }
void newDemoCb(Widget, XtPointer, XtPointer) { newGame(Mode::Demo); }
void exitCb(Widget, XtPointer, XtPointer) { std::exit(0); }
void startCb(Widget, XtPointer, XtPointer) { startBattle(); }

void randomCb(Widget, XtPointer, XtPointer)
{
    if (A.phase != Phase::Placing) return;
    A.dragType = -1;
    myFleet().randomize(A.rng, A.match.rules);
    placementChanged();
}

void clearCb(Widget, XtPointer, XtPointer)
{
    if (A.phase != Phase::Placing) return;
    A.dragType = -1;
    myFleet().clear();
    setMessage(tr({"Place your five ships on the sea, then press Start Battle.",
                   "Stelle deine f\xC3\xBCnf Schiffe auf dem Meer auf und dr\xC3\xBC" "cke dann \"Gefecht beginnen\"."}));
    placementChanged();
}

// A changed rule or level applies to the next game; while the ships are
// still being placed that next game can start right away.
void optionsChanged()
{
    if (A.phase == Phase::Placing && A.mode == Mode::Computer) {
        newGame(Mode::Computer);
    } else {
        updateTitle();
        setMessage(tr({"The change applies from the next game.", "Die \xC3\x84nderung gilt ab dem n\xC3\xA4" "chsten Spiel."}));
    }
}

void levelCb(Widget, XtPointer client, XtPointer call)
{
    if (!static_cast<XmToggleButtonCallbackStruct *>(call)->set) return;
    const Level l = Level(int((long)client));
    if (l == A.level) return;
    S.setInt("level", int(l));
    if (A.phase == Phase::Placing || A.mode == Mode::Demo) {
        A.level = l;
        updateTitle();
    } else {
        // Do not change the opponent in the middle of a battle.
        A.level = l;
        newGame(Mode::Computer);
    }
}

void salvoCb(Widget, XtPointer, XtPointer call)
{
    A.rules.salvo = static_cast<XmToggleButtonCallbackStruct *>(call)->set != 0;
    S.setInt("salvo", A.rules.salvo ? 1 : 0);
    optionsChanged();
}

void touchCb(Widget, XtPointer, XtPointer call)
{
    A.rules.mayTouch = static_cast<XmToggleButtonCallbackStruct *>(call)->set != 0;
    S.setInt("touch", A.rules.mayTouch ? 1 : 0);
    optionsChanged();
}

void animateCb(Widget, XtPointer, XtPointer call)
{
    A.animate = static_cast<XmToggleButtonCallbackStruct *>(call)->set != 0;
    S.setInt("animate", A.animate ? 1 : 0);
    A.effects.clear();
    updateAnimation();
    repaintAll();
}

// ---------------------------------------------------------------- UI construction

Widget menuItem(Widget menu, const LText &label, XtCallbackProc cb, const char *accel = nullptr,
                const char *accelText = nullptr)
{
    XmString l = xs(tr(label));
    Widget w = XtVaCreateManagedWidget("item", xmPushButtonWidgetClass, menu, XmNlabelString, l, NULL);
    XmStringFree(l);
    if (accel) {
        XmString at = xs(accelText ? accelText : "");
        XtVaSetValues(w, XmNaccelerator, accel, XmNacceleratorText, at, NULL);
        XmStringFree(at);
    }
    if (cb) XtAddCallback(w, XmNactivateCallback, cb, nullptr);
    return w;
}

Widget toggleItem(Widget menu, const LText &label, bool set, XtCallbackProc cb, XtPointer client = nullptr,
                  bool radio = false)
{
    XmString l = xs(tr(label));
    Widget w = XtVaCreateManagedWidget("toggle", xmToggleButtonWidgetClass, menu, XmNlabelString, l, XmNset,
                                       set ? True : False, XmNindicatorType, radio ? XmONE_OF_MANY : XmN_OF_MANY,
                                       NULL);
    XmStringFree(l);
    XtAddCallback(w, XmNvalueChangedCallback, cb, client);
    return w;
}

Widget pulldown(Widget parent, const LText &label, KeySym mnemonic, Widget *cascadeOut = nullptr)
{
    Widget pd = XmCreatePulldownMenu(parent, const_cast<char *>("pulldown"), nullptr, 0);
    XmString l = xs(tr(label));
    Widget cas = XtVaCreateManagedWidget("cascade", xmCascadeButtonWidgetClass, parent, XmNlabelString, l,
                                         XmNsubMenuId, pd, NULL);
    if (mnemonic) XtVaSetValues(cas, XmNmnemonic, mnemonic, NULL);
    XmStringFree(l);
    if (cascadeOut) *cascadeOut = cas;
    return pd;
}

void sep(Widget menu) { XtVaCreateManagedWidget("sep", xmSeparatorWidgetClass, menu, NULL); }

Widget button(Widget row, const LText &label, XtCallbackProc cb)
{
    XmString l = xs(tr(label));
    Widget b = XtVaCreateManagedWidget("button", xmPushButtonWidgetClass, row, XmNlabelString, l, NULL);
    XmStringFree(l);
    XtAddCallback(b, XmNactivateCallback, cb, nullptr);
    return b;
}

void buildUi()
{
    A.mainw = XtVaCreateManagedWidget("mainWindow", xmMainWindowWidgetClass, A.top, NULL);
    Widget bar = XmCreateMenuBar(A.mainw, const_cast<char *>("menuBar"), nullptr, 0);
    XtManageChild(bar);

    Widget game = pulldown(bar, {"Game", "Spiel"}, 'G');
    menuItem(game, {"New Game against the Computer", "Neues Spiel gegen den Computer"}, newComputerCb, "<Key>F2", "F2");
    menuItem(game, {"Demo: Computer against Computer", "Demo: Computer gegen Computer"}, newDemoCb, "<Key>F3", "F3");
    sep(game);
    A.miRandom = menuItem(game, {"Random Placement", "Zuf\xC3\xA4llig aufstellen"}, randomCb, "Ctrl<Key>r", "Ctrl+R");
    A.miStart = menuItem(game, {"Start Battle", "Gefecht beginnen"}, startCb, "Ctrl<Key>b", "Ctrl+B");
    sep(game);
    menuItem(game, {"Statistics...", "Statistik..."}, statisticsCb);
    sep(game);
    menuItem(game, {"Exit", "Beenden"}, exitCb, "Ctrl<Key>q", "Ctrl+Q");

    Widget opts = pulldown(bar, {"Options", "Optionen"}, 'O');
    Widget lvl = pulldown(opts, {"Computer", "Computer"}, 0);
    XtVaSetValues(lvl, XmNradioBehavior, True, NULL);
    for (Level l : {Level::Easy, Level::Medium, Level::Hard})
        toggleItem(lvl, levelName(l), l == A.level, levelCb, (XtPointer)(long)int(l), true);
    sep(opts);
    toggleItem(opts, {"Salvo (one shot for each ship afloat)", "Salve (ein Schuss je schwimmendem Schiff)"},
               A.rules.salvo, salvoCb);
    toggleItem(opts, {"Ships May Touch", "Schiffe d\xC3\xBCrfen sich ber\xC3\xBChren"}, A.rules.mayTouch, touchCb);
    sep(opts);
    toggleItem(opts, {"Animated Water and Effects", "Bewegtes Wasser und Effekte"}, A.animate, animateCb);

    Widget helpCascade = nullptr;
    Widget help = pulldown(bar, {"Help", "Hilfe"}, 'H', &helpCascade);
    menuItem(help, {"How to Play", "So wird gespielt"}, howToCb, "<Key>F1", "F1");
    sep(help);
    menuItem(help, {"About", "\xC3\x9C" "ber"}, aboutCb);
    XtVaSetValues(bar, XmNmenuHelpWidget, helpCascade, NULL);

    Widget form = XtVaCreateManagedWidget("work", xmFormWidgetClass, A.mainw, NULL);
    A.status = XtVaCreateManagedWidget("status", xmLabelWidgetClass, form, XmNalignment, XmALIGNMENT_BEGINNING,
                                       XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                                       XmNbottomAttachment, XmATTACH_FORM, XmNmarginWidth, 8, XmNrecomputeSize,
                                       False, NULL);
    A.message = XtVaCreateManagedWidget("message", xmLabelWidgetClass, form, XmNalignment, XmALIGNMENT_BEGINNING,
                                        XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                                        XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, A.status,
                                        XmNmarginWidth, 8, XmNrecomputeSize, False, NULL);
    Widget row = XtVaCreateManagedWidget("actions", xmRowColumnWidgetClass, form, XmNorientation, XmHORIZONTAL,
                                         XmNleftAttachment, XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM,
                                         XmNbottomAttachment, XmATTACH_WIDGET, XmNbottomWidget, A.message,
                                         XmNpacking, XmPACK_TIGHT, XmNadjustLast, False, NULL);
    button(row, {"New Game", "Neues Spiel"}, newComputerCb);
    A.btnRandom = button(row, {"Random Placement", "Zuf\xC3\xA4llig aufstellen"}, randomCb);
    A.btnClear = button(row, {"Clear", "Leeren"}, clearCb);
    A.btnStart = button(row, {"Start Battle", "Gefecht beginnen"}, startCb);

    int w = 0, h = 0;
    A.view.preferredSize(w, h);
    A.canvas = XtVaCreateManagedWidget("sea", xmDrawingAreaWidgetClass, form, XmNwidth, (Dimension)w, XmNheight,
                                       (Dimension)h, XmNtopAttachment, XmATTACH_FORM, XmNleftAttachment,
                                       XmATTACH_FORM, XmNrightAttachment, XmATTACH_FORM, XmNbottomAttachment,
                                       XmATTACH_WIDGET, XmNbottomWidget, row, XmNtraversalOn, True, NULL);
    XtAddCallback(A.canvas, XmNexposeCallback, exposeCb, nullptr);
    XtAddCallback(A.canvas, XmNresizeCallback, resizeCb, nullptr);
    XtAddEventHandler(A.canvas,
                      ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask | VisibilityChangeMask,
                      False, inputHandler, nullptr);
    XtAddEventHandler(A.top, StructureNotifyMask, False, shellHandler, nullptr);
    XtVaSetValues(A.mainw, XmNmenuBar, bar, XmNworkWindow, form, NULL);
}

} // namespace

int main(int argc, char **argv)
{
    XtSetLanguageProc(NULL, NULL, NULL);
    A.top = XtVaAppInitialize(&A.ctx, "ck-seabattle", NULL, 0, &argc, argv, NULL, XmNallowShellResize, False, NULL);
    A.dpy = XtDisplay(A.top);

    bool demo = false;
    int demoShots = 0;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--dump-frame") == 0 && i + 1 < argc) A.dumpPath = argv[++i];
        else if (std::strcmp(argv[i], "--demo") == 0) demo = true;
        else if (std::strcmp(argv[i], "--demo-shots") == 0 && i + 1 < argc) demoShots = std::atoi(argv[++i]);
    }

    const char *lang = std::getenv("CK_SEABATTLE_LANG");
    if (lang && *lang) setLanguage(std::strncmp(lang, "de", 2) == 0 ? Lang::German : Lang::English);
    else setLanguage(languageFromEnvironment());

    double scale = ck_dpi_get_widget_scale(A.top);
    const char *envScale = std::getenv("CK_SEABATTLE_SCALE");
    if (envScale && *envScale) {
        double v = std::atof(envScale);
        if (v >= 0.5 && v <= 4.0) { scale = v; A.envScale = true; }
    }
    A.view.setUiScale(scale);

    char cfgPath[4096];
    config_build_path(cfgPath, sizeof cfgPath, kConfigFile);
    S.open(cfgPath);
    A.level = Level(std::clamp(S.getInt("level", 1), 0, 2));
    A.rules.salvo = S.getInt("salvo", 0) != 0;
    A.rules.mayTouch = S.getInt("touch", 1) != 0;
    A.animate = S.getInt("animate", 1) != 0;

    A.profile = std::getenv("CK_SEABATTLE_PROFILE") != nullptr;
    const char *envSeed = std::getenv("CK_SEABATTLE_SEED");
    A.rng = Rng(envSeed && *envSeed ? uint64_t(std::atoll(envSeed))
                                    : uint64_t(time(nullptr)) * 2654435761u ^ uint64_t(getpid()));

    buildUi();
    XtRealizeWidget(A.top);
    about_set_window_icon_from_xpm(A.top, ck_seabattle_l_pm);
    A.gc = XCreateGC(A.dpy, XtWindow(A.canvas), 0, nullptr);
    adoptWidgetColors();
    ck_dpi_register_scale_change(A.top, scaleChangedCb, nullptr);
    XmProcessTraversal(A.canvas, XmTRAVERSE_CURRENT);

    A.t = now();
    newGame(demo ? Mode::Demo : Mode::Computer);
    // For screenshots: let the demo play some shots before the first picture.
    for (int i = 0; demo && i < demoShots && A.phase == Phase::Battle; ++i) {
        cancelStep();
        stepTimerCb(nullptr, nullptr);
    }
    A.effects.clear();
    XtAppMainLoop(A.ctx);
    return 0;
}
