// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "todo_dynamic_icon.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <X11/Xutil.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>

namespace ck::todo {
namespace {

constexpr int kDefaultIconSize = 48;
constexpr int kMinIconSize = 24;
constexpr int kMaxIconSize = 128;

void draw_rounded_rect(cairo_t* cr, double x, double y, double w, double h, double r) {
    const double rad = std::min({r, w * 0.5, h * 0.5});
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rad, y + rad, rad, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - rad, y + h - rad, rad, 0.0, M_PI * 0.5);
    cairo_arc(cr, x + rad, y + h - rad, rad, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + rad, y + rad, rad, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

void draw_centered_text(cairo_t* cr,
                        const char* text,
                        double cx,
                        double cy,
                        double font_size,
                        bool bold,
                        double r,
                        double g,
                        double b) {
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL,
                           bold ? CAIRO_FONT_WEIGHT_BOLD : CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, font_size);
    cairo_text_extents_t ext{};
    cairo_text_extents(cr, text, &ext);
    const double tx = cx - (ext.width * 0.5 + ext.x_bearing);
    const double ty = cy - (ext.height * 0.5 + ext.y_bearing);
    cairo_set_source_rgb(cr, r, g, b);
    cairo_move_to(cr, tx, ty);
    cairo_show_text(cr, text);
}

}  // namespace

TodoDynamicIcon::~TodoDynamicIcon() {
    destroy();
}

void TodoDynamicIcon::destroy() {
    if (display_ && current_pixmap_ != 0) {
        XFreePixmap(display_, current_pixmap_);
    }
    current_pixmap_ = 0;
    display_ = nullptr;
    last_width_ = 0;
    last_height_ = 0;
    last_open_ = static_cast<std::size_t>(-1);
    last_overdue_ = static_cast<std::size_t>(-1);
    last_today_ = static_cast<std::size_t>(-1);
}

void TodoDynamicIcon::query_icon_size(Display* display, int& out_w, int& out_h) {
    out_w = kDefaultIconSize;
    out_h = kDefaultIconSize;
    if (!display) return;

    int count = 0;
    XIconSize* sizes = nullptr;
    if (!XGetIconSizes(display, RootWindow(display, DefaultScreen(display)), &sizes, &count) ||
        !sizes || count <= 0) {
        if (sizes) XFree(sizes);
        return;
    }

    int best_w = 0;
    int best_h = 0;
    for (int i = 0; i < count; ++i) {
        const int w = sizes[i].max_width > 0 ? sizes[i].max_width : sizes[i].min_width;
        const int h = sizes[i].max_height > 0 ? sizes[i].max_height : sizes[i].min_height;
        if (w > best_w) best_w = w;
        if (h > best_h) best_h = h;
    }
    XFree(sizes);

    if (best_w >= kMinIconSize && best_w <= kMaxIconSize) out_w = best_w;
    if (best_h >= kMinIconSize && best_h <= kMaxIconSize) out_h = best_h;
}

bool TodoDynamicIcon::update(Display* display,
                             Window window,
                             std::size_t open_count,
                             std::size_t overdue_count,
                             std::size_t today_count) {
    if (!display || window == 0) return false;

    int w = kDefaultIconSize;
    int h = kDefaultIconSize;
    query_icon_size(display, w, h);

    if (current_pixmap_ != 0 &&
        display_ == display &&
        w == last_width_ &&
        h == last_height_ &&
        open_count == last_open_ &&
        overdue_count == last_overdue_ &&
        today_count == last_today_) {
        return true;
    }

    const int screen = DefaultScreen(display);
    Visual* visual = DefaultVisual(display, screen);
    const unsigned int depth = static_cast<unsigned int>(DefaultDepth(display, screen));
    Pixmap new_pixmap = XCreatePixmap(display, window,
                                      static_cast<unsigned int>(w),
                                      static_cast<unsigned int>(h),
                                      depth);
    if (new_pixmap == 0) return false;

    cairo_surface_t* surface = cairo_xlib_surface_create(display, new_pixmap, visual, w, h);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        XFreePixmap(display, new_pixmap);
        return false;
    }

    cairo_t* cr = cairo_create(surface);
    const double dw = static_cast<double>(w);
    const double dh = static_cast<double>(h);
    const double scale = std::min(dw, dh) / 48.0;

    // 1. CDE-beveled card tile background
    cairo_set_source_rgb(cr, 0.87, 0.88, 0.90);
    cairo_rectangle(cr, 0, 0, dw, dh);
    cairo_fill(cr);

    // Outer 3D CDE highlight (top/left) and shadow (bottom/right)
    const double bw = std::max(1.0, std::round(1.5 * scale));
    cairo_set_source_rgb(cr, 0.97, 0.98, 0.99);
    cairo_rectangle(cr, 0, 0, dw, bw);
    cairo_rectangle(cr, 0, 0, bw, dh);
    cairo_fill(cr);

    cairo_set_source_rgb(cr, 0.42, 0.45, 0.50);
    cairo_rectangle(cr, 0, dh - bw, dw, bw);
    cairo_rectangle(cr, dw - bw, 0, bw, dh);
    cairo_fill(cr);

    // 2. Top Kanban header bar (slate blue)
    const double pad = std::max(2.0, std::round(3.0 * scale));
    const double header_h = std::max(7.0, std::round(10.0 * scale));
    cairo_set_source_rgb(cr, 0.21, 0.39, 0.68);
    cairo_rectangle(cr, pad, pad, dw - 2.0 * pad, header_h);
    cairo_fill(cr);

    // Three subtle Kanban lane pips inside the header bar
    const double pip_w = std::max(3.0, (dw - 2.0 * pad - 6.0 * scale) / 3.0);
    const double pip_h = std::max(2.0, header_h * 0.36);
    const double pip_y = pad + (header_h - pip_h) * 0.5;
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.78);
    for (int i = 0; i < 3; ++i) {
        const double px = pad + 2.0 * scale + i * (pip_w + 1.0 * scale);
        cairo_rectangle(cr, px, pip_y, pip_w - 1.0 * scale, pip_h);
    }
    cairo_fill(cr);

    // 3. Inner white card sheet
    const double card_y = pad + header_h + std::max(1.0, std::round(1.5 * scale));
    const double card_h = dh - card_y - pad;
    cairo_set_source_rgb(cr, 0.99, 0.99, 1.0);
    cairo_rectangle(cr, pad, card_y, dw - 2.0 * pad, card_h);
    cairo_fill(cr);

    cairo_set_source_rgb(cr, 0.72, 0.75, 0.80);
    cairo_set_line_width(cr, std::max(1.0, scale * 0.8));
    cairo_rectangle(cr, pad + 0.5, card_y + 0.5, dw - 2.0 * pad - 1.0, card_h - 1.0);
    cairo_stroke(cr);

    // 4. Main open task count numeral
    char count_buf[16];
    if (open_count > 999) {
        std::snprintf(count_buf, sizeof(count_buf), "999+");
    } else {
        std::snprintf(count_buf, sizeof(count_buf), "%zu", open_count);
    }

    const bool has_badge = (overdue_count > 0 || today_count > 0);
    const double pill_h = std::max(8.5, std::round(11.0 * scale));
    const double pill_gap = std::max(1.0, std::round(1.5 * scale));
    const double pill_y = card_y + card_h - pill_h - pill_gap;

    double num_cy = card_y + card_h * 0.52;
    double num_font = (std::strlen(count_buf) >= 3) ? (14.0 * scale) : (19.0 * scale);
    if (has_badge) {
        const double avail_h = std::max(6.0, pill_y - card_y - std::max(1.0, scale));
        num_cy = card_y + avail_h * 0.52;
        num_font = std::min(num_font * 0.90, avail_h * 0.80);
    }
    draw_centered_text(cr, count_buf, dw * 0.5, num_cy, num_font, true, 0.14, 0.18, 0.24);

    // 5. Urgency badge (red for overdue, amber for today)
    if (has_badge) {
        char badge_buf[32];
        double br = 0.78, bg = 0.16, bb = 0.16;  // Red overdue
        if (overdue_count > 0) {
            if (w >= 64) {
                std::snprintf(badge_buf, sizeof(badge_buf), "!%zu DUE", overdue_count);
            } else {
                std::snprintf(badge_buf, sizeof(badge_buf), "!%zu", overdue_count);
            }
        } else {
            br = 0.76; bg = 0.45; bb = 0.06;  // Amber today
            if (w >= 64) {
                std::snprintf(badge_buf, sizeof(badge_buf), "%zu TODAY", today_count);
            } else {
                std::snprintf(badge_buf, sizeof(badge_buf), "%zuT", today_count);
            }
        }
        const double pill_w = dw - 2.0 * (pad + 2.0 * scale);
        const double pill_x = pad + 2.0 * scale;

        draw_rounded_rect(cr, pill_x, pill_y, pill_w, pill_h, 3.0 * scale);
        cairo_set_source_rgb(cr, br, bg, bb);
        cairo_fill(cr);

        const double badge_font = std::min(std::max(7.0, 8.6 * scale), pill_h * 0.76);
        draw_centered_text(cr, badge_buf, dw * 0.5, pill_y + pill_h * 0.52, badge_font, true, 1.0, 1.0, 1.0);
    }

    cairo_destroy(cr);
    cairo_surface_flush(surface);
    cairo_surface_destroy(surface);

    // Publish via WM_HINTS
    XWMHints* hints = XGetWMHints(display, window);
    XWMHints local{};
    if (hints) {
        local = *hints;
        XFree(hints);
    }
    local.flags |= IconPixmapHint;
    local.icon_pixmap = new_pixmap;
    XSetWMHints(display, window, &local);
    XFlush(display);

    if (display_ && current_pixmap_ != 0) {
        XFreePixmap(display_, current_pixmap_);
    }
    display_ = display;
    current_pixmap_ = new_pixmap;
    last_width_ = w;
    last_height_ = h;
    last_open_ = open_count;
    last_overdue_ = overdue_count;
    last_today_ = today_count;
    return true;
}

}  // namespace ck::todo
