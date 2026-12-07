// ck-seabattle: lays out and paints the scene. The player's own sea lies
// flat and is seen from the front in perspective, with solid ships on it;
// behind it stands the upright target board on which pegs record every shot
// fired at the enemy. Cairo only, no X11.
#ifndef CK_SEABATTLE_UI_BOARD_VIEW_HPP
#define CK_SEABATTLE_UI_BOARD_VIEW_HPP

#include <cairo.h>
#include <string>
#include <vector>

#include "../core/board.hpp"

namespace cksb {

struct Effect {
    int grid = 0; // 0: the own sea, 1: the target board
    int x = 0, y = 0;
    bool hit = false;
    double start = 0; // animation time when it began
};

constexpr double kEffectSeconds = 0.8;

// Everything the view shows. The pointers are borrowed for one paint() call.
struct Scene {
    const Board *own = nullptr;       // the sea: fleet and the shots it took
    const Track *track = nullptr;     // the target board: what is known of the enemy
    const Board *foeReveal = nullptr; // target board: also show these ships (demo, end of game)
    std::string ownTitle, targetTitle;

    bool placing = false; // unplaced ships wait beside the sea
    std::vector<std::string> hintLines;

    // A ship being dragged while placing.
    int dragType = -1;
    bool dragHorizontal = true;
    bool dragSnapped = false;      // lies over the sea with its first cell at (dragX, dragY)
    bool dragValid = false;
    int dragX = 0, dragY = 0;
    double dragFx = 0, dragFy = 0; // otherwise: free position of its first cell, in cells

    // The aiming cursor on the target board and the last shot on each grid.
    int aimX = -1, aimY = -1;
    bool aimOpen = true;
    int lastX[2] = {-1, -1}, lastY[2] = {-1, -1};

    std::vector<Effect> effects;
};

class BoardView {
public:
    BoardView() = default;
    ~BoardView();
    BoardView(const BoardView &) = delete;
    BoardView &operator=(const BoardView &) = delete;

    // Size of the whole picture in base units (pixels at 100 %).
    static constexpr double kBaseW = 760, kBaseH = 650;

    void setUiScale(double s) { uiScale_ = s; }
    // The window's own background and text colours (0..1 each); everything
    // around the sea is painted with them.
    void setColors(const double background[3], const double foreground[3]);
    // The part of the picture that changes from frame to frame without the
    // game changing: the water with the fire and smoke above it.
    void animatedRect(int &x, int &y, int &w, int &h) const;
    double uiScale() const { return uiScale_; }
    void resize(int w, int h);
    void preferredSize(int &w, int &h) const;

    double unit() const { return unit_; } // pixels per base unit

    // Sea coordinates are in cells: (0,0) is the far left corner, x runs to
    // the right, y towards the viewer. Board coordinates: x to the right, y
    // down.
    void seaPoint(double fx, double fy, double &px, double &py) const;
    void seaAt(double px, double py, double &fx, double &fy) const;
    void boardPoint(double bx, double by, double &px, double &py) const;
    void boardAt(double px, double py, double &bx, double &by) const;

    // The cell under a pixel: grid 0 is the sea, 1 the target board.
    bool cellAt(double px, double py, int &grid, int &x, int &y) const;
    // First cell of a dragged ship held `grab` cells from its stern with the
    // pointer at (px, py); false when the pointer is far from the sea.
    bool snapShip(double px, double py, int grab, bool horizontal, int &x, int &y) const;
    // Where an unplaced ship waits beside the sea (first cell, in sea cells;
    // it lies along y), and which waiting ship is under a pixel.
    void trayPos(int type, double &fx, double &fy) const;
    int trayShipAt(const Board &own, double px, double py) const;

    void paint(cairo_t *cr, const Scene &scene, double t, bool animateWater = true);

private:
    void seaMatrix(cairo_t *cr, double x, double y, double w, double h) const;
    double cellPx(double fy) const;
    void paintShip(cairo_t *cr, int type, double x, double y, bool horizontal, bool sunk, double alpha) const;
    void boardMatrix(cairo_t *cr) const;
    void text(cairo_t *cr, const std::string &s, double x, double y, double size, bool bold, double align,
              double alpha = 1.0) const;
    void seaPath(cairo_t *cr) const;
    void paintStatic(cairo_t *cr, const Scene &scene) const;
    void paintSea(cairo_t *cr, const Scene &scene) const;
    void paintBoard(cairo_t *cr, const Scene &scene) const;
    void paintDamage(cairo_t *cr, const Scene &scene, double t) const;
    void paintAim(cairo_t *cr, const Scene &scene) const;
    void paintDrag(cairo_t *cr, const Scene &scene) const;
    std::string staticKey(const Scene &scene) const;
    void paintStrip(cairo_t *cr, double x, double y, const Scene &scene, bool enemy) const;

    double uiScale_ = 1.0;
    int w_ = int(kBaseW), h_ = int(kBaseH);
    double unit_ = 1.0, ox_ = 0, oy_ = 0;
    double bg_[3] = {0.78, 0.78, 0.80}, fg_[3] = {0, 0, 0};
    cairo_surface_t *static_ = nullptr; // the picture without water, fire and effects
    std::string staticKey_;
};

} // namespace cksb

#endif
