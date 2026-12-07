// ck-seabattle: vector art drawn with Cairo - the moving water, the five
// ships seen from above, and the marks and effects of the shots. No X11.
#ifndef CK_SEABATTLE_UI_SEA_RENDER_HPP
#define CK_SEABATTLE_UI_SEA_RENDER_HPP

#include <cairo.h>

namespace cksb {

// The whole water animation repeats after this many seconds.
constexpr double kWaterCycle = 60.0;

// Fills (0,0)-(w,h) with water at time t (seconds). `scale` is the size of
// one base unit in pixels, so waves keep their look at every display scale.
void drawWater(cairo_t *cr, double w, double h, double scale, double t);

// Draws a ship whose first cell has its top left corner at (x, y) in the
// current coordinates; `cell` is the cell size. A horizontal ship extends
// along x, the other along y. Sunk ships are drawn dark and burnt.
// heightPx > 0 raises the ship's parts on the screen by that many pixels per
// cell of height: use it together with an isometric transformation.
void drawShip(cairo_t *cr, int type, double x, double y, double cell, bool horizontal, bool sunk = false,
              double alpha = 1.0, double heightPx = 0.0);

// Marks in the cell with the centre (cx, cy).
void drawMiss(cairo_t *cr, double cx, double cy, double cell);
void drawHit(cairo_t *cr, double cx, double cy, double cell, double t, bool sunk);
// Short effects; progress runs from 0 to 1.
void drawSplash(cairo_t *cr, double cx, double cy, double cell, double progress);
void drawExplosion(cairo_t *cr, double cx, double cy, double cell, double progress);

} // namespace cksb

#endif
