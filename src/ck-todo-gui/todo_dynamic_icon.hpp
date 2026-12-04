// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <X11/Xlib.h>

namespace ck::todo {

class TodoDynamicIcon {
public:
    TodoDynamicIcon() = default;
    ~TodoDynamicIcon();

    TodoDynamicIcon(const TodoDynamicIcon&) = delete;
    TodoDynamicIcon& operator=(const TodoDynamicIcon&) = delete;

    // Event-driven update: queries WM_ICON_SIZE, redraws via Cairo only when
    // geometry or task counts change, and publishes IconPixmapHint via XSetWMHints.
    bool update(Display* display,
                Window window,
                std::size_t open_count,
                std::size_t overdue_count,
                std::size_t today_count);

    void destroy();

    int width() const noexcept { return last_width_; }
    int height() const noexcept { return last_height_; }
    Pixmap pixmap() const noexcept { return current_pixmap_; }

private:
    static void query_icon_size(Display* display, int& out_w, int& out_h);

    Display* display_ = nullptr;
    Pixmap current_pixmap_ = 0;
    int last_width_ = 0;
    int last_height_ = 0;
    std::size_t last_open_ = static_cast<std::size_t>(-1);
    std::size_t last_overdue_ = static_cast<std::size_t>(-1);
    std::size_t last_today_ = static_cast<std::size_t>(-1);
};

}  // namespace ck::todo
