// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "todo_ui_helpers.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace ck::todo {
namespace {

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

bool contains_ci(std::string_view haystack, std::string_view needle_lower) {
    if (needle_lower.empty()) return true;
    const std::string h = to_lower_ascii(haystack);
    return h.find(needle_lower) != std::string::npos;
}

int compare_ci(std::string_view a, std::string_view b) {
    const std::string la = to_lower_ascii(a);
    const std::string lb = to_lower_ascii(b);
    if (la < lb) return -1;
    if (la > lb) return 1;
    return 0;
}

}  // namespace

const std::vector<ColorSpec>& all_color_specs() {
    static const std::vector<ColorSpec> specs = {
        {TodoColor::Black, "black", "Black", "#202020", true},
        {TodoColor::DarkBlue, "dark_blue", "Dark Blue", "#1e3a6e", true},
        {TodoColor::DarkGreen, "dark_green", "Dark Green", "#1e5a38", true},
        {TodoColor::DarkCyan, "dark_cyan", "Dark Cyan", "#1b5e68", true},
        {TodoColor::DarkRed, "dark_red", "Dark Red", "#7a1f24", true},
        {TodoColor::DarkMagenta, "dark_magenta", "Dark Magenta", "#662468", true},
        {TodoColor::Brown, "brown", "Brown", "#7a4d22", true},
        {TodoColor::LightGray, "light_gray", "Light Gray", "#b8bcc0", false},
        {TodoColor::DarkGray, "dark_gray", "Dark Gray", "#5a5e64", true},
        {TodoColor::Blue, "blue", "Blue", "#3568c8", true},
        {TodoColor::Green, "green", "Green", "#2f8f4e", true},
        {TodoColor::Cyan, "cyan", "Cyan", "#2892a6", true},
        {TodoColor::Red, "red", "Red", "#c83737", true},
        {TodoColor::Magenta, "magenta", "Magenta", "#a838a8", true},
        {TodoColor::Yellow, "yellow", "Yellow", "#d8b228", false},
        {TodoColor::White, "white", "White", "#e8e8e6", false},
    };
    return specs;
}

const ColorSpec* find_color_spec(TodoColor color) {
    for (const auto& spec : all_color_specs()) {
        if (spec.color == color) return &spec;
    }
    return nullptr;
}

const char* priority_label(Priority p) noexcept {
    switch (p) {
        case Priority::High: return "High";
        case Priority::Normal: return "Normal";
        case Priority::Low: return "Low";
        case Priority::Idle: return "Idle";
    }
    return "Normal";
}

const char* priority_badge(Priority p) noexcept {
    switch (p) {
        case Priority::High: return "[H]";
        case Priority::Normal: return "[N]";
        case Priority::Low: return "[L]";
        case Priority::Idle: return "[I]";
    }
    return "[N]";
}

const char* priority_card_prefix(Priority p) noexcept {
    switch (p) {
        case Priority::High: return "[HIGH]";
        case Priority::Normal: return "";
        case Priority::Low: return "[Low]";
        case Priority::Idle: return "[Idle]";
    }
    return "";
}

const char* sort_mode_label(SortMode s) noexcept {
    switch (s) {
        case SortMode::Manual: return "Manual";
        case SortMode::Color: return "Color";
        case SortMode::Due: return "Due";
        case SortMode::Created: return "Created";
        case SortMode::Modified: return "Modified";
        case SortMode::Priority: return "Priority";
    }
    return "Manual";
}

std::string format_due(const std::optional<IsoDate>& date,
                       const std::optional<IsoTime>& time) {
    if (!date) return {};
    if (time) return date->value + " " + time->value;
    return date->value;
}

std::string format_modified_display(std::string_view iso_utc) {
    // Convert "YYYY-MM-DDTHH:MM:SSZ" -> "YYYY-MM-DD HH:MM" deterministically.
    if (iso_utc.size() >= 16 &&
        iso_utc[4] == '-' && iso_utc[7] == '-' &&
        (iso_utc[10] == 'T' || iso_utc[10] == ' ') &&
        iso_utc[13] == ':') {
        std::string out(iso_utc.substr(0, 16));
        out[10] = ' ';
        return out;
    }
    return std::string(iso_utc);
}

namespace {

std::size_t utf8_char_bytes(std::string_view s, std::size_t pos) {
    if (pos >= s.size()) return 0;
    const unsigned char c = static_cast<unsigned char>(s[pos]);
    std::size_t len = 1;
    if ((c & 0xE0U) == 0xC0U) len = 2;
    else if ((c & 0xF0U) == 0xE0U) len = 3;
    else if ((c & 0xF8U) == 0xF0U) len = 4;
    if (pos + len > s.size()) return s.size() - pos;
    return len;
}

}  // namespace

std::string wrap_card_title(std::string_view title,
                            std::size_t line_chars,
                            std::size_t max_lines) {
    if (line_chars == 0 || max_lines == 0) return {};
    // Normalize whitespace/newlines to single spaces.
    std::string norm;
    norm.reserve(title.size());
    bool prev_space = true;
    for (const char c : title) {
        if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
            if (!prev_space) {
                norm.push_back(' ');
                prev_space = true;
            }
        } else {
            norm.push_back(c);
            prev_space = false;
        }
    }
    while (!norm.empty() && norm.back() == ' ') norm.pop_back();
    if (norm.empty()) return {};

    std::vector<std::string> lines;
    lines.reserve(max_lines);
    std::size_t pos = 0;

    while (pos < norm.size() && lines.size() < max_lines) {
        while (pos < norm.size() && norm[pos] == ' ') ++pos;
        if (pos >= norm.size()) break;

        const bool is_last_line = (lines.size() + 1 == max_lines);
        // Walk up to line_chars UTF-8 scalars.
        std::size_t cur = pos;
        std::size_t count = 0;
        std::size_t last_space_byte = std::string::npos;
        std::size_t last_space_count = 0;
        std::size_t ellipsis_cut = pos;

        while (cur < norm.size() && count < line_chars) {
            if (norm[cur] == ' ') {
                last_space_byte = cur;
                last_space_count = count;
            }
            const std::size_t step = utf8_char_bytes(norm, cur);
            cur += step;
            ++count;
            if (line_chars > 3 && count <= line_chars - 3) {
                ellipsis_cut = cur;
            }
        }

        if (cur >= norm.size()) {
            // Everything fits on this line.
            lines.push_back(norm.substr(pos));
            pos = norm.size();
            break;
        }

        if (is_last_line) {
            std::size_t cut = (line_chars > 3) ? ellipsis_cut : cur;
            while (cut > pos && norm[cut - 1] == ' ') --cut;
            std::string line = norm.substr(pos, cut - pos);
            line += "...";
            lines.push_back(std::move(line));
            pos = norm.size();
            break;
        }

        // Not the last line: break at a word boundary if available past 1/3 of line_chars.
        std::size_t break_pos = cur;
        if (norm[cur] == ' ') {
            break_pos = cur;
        } else if (last_space_byte != std::string::npos && last_space_count >= line_chars / 3) {
            break_pos = last_space_byte;
        }
        std::string line = norm.substr(pos, break_pos - pos);
        while (!line.empty() && line.back() == ' ') line.pop_back();
        lines.push_back(std::move(line));
        pos = break_pos;
    }

    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) out.push_back('\n');
        out += lines[i];
    }
    return out;
}

DueStatus classify_due(const std::optional<IsoDate>& date,
                       const std::optional<IsoDate>& today) {
    if (!date || !today) return DueStatus::None;
    if (date->value < today->value) return DueStatus::Overdue;
    if (date->value == today->value) return DueStatus::Today;
    return DueStatus::Upcoming;
}

bool task_matches_filter(const Task& task,
                         std::string_view lane_title,
                         std::string_view filter_query) {
    if (filter_query.empty()) return true;
    const std::string needle = to_lower_ascii(filter_query);
    if (contains_ci(task.title, needle)) return true;
    if (contains_ci(task.details, needle)) return true;
    if (contains_ci(task.note, needle)) return true;
    if (contains_ci(lane_title, needle)) return true;
    if (contains_ci(priority_label(task.priority), needle)) return true;
    if (task.due_date && contains_ci(task.due_date->value, needle)) return true;
    if (task.color) {
        if (const ColorSpec* spec = find_color_spec(*task.color)) {
            if (contains_ci(spec->label, needle) || contains_ci(spec->json_name, needle)) {
                return true;
            }
        }
    }
    return false;
}

bool task_matches_filter(const Task& task,
                         std::string_view lane_title,
                         const TaskFilterOptions& options,
                         const std::optional<IsoDate>& today) {
    if (options.only_high && task.priority != Priority::High) {
        return false;
    }
    if (options.only_overdue || options.only_today) {
        const DueStatus ds = classify_due(task.due_date, today);
        const bool match_due = (options.only_overdue && ds == DueStatus::Overdue) ||
                               (options.only_today && ds == DueStatus::Today);
        if (!match_due) return false;
    }
    return task_matches_filter(task, lane_title, options.query);
}

TaskUrgencyCounts summarize_lane_tasks(const TodoWorkspace& workspace,
                                       LaneId lane_id,
                                       const TaskFilterOptions& options,
                                       const std::optional<IsoDate>& today) {
    TaskUrgencyCounts counts;
    const Lane* lane = workspace.find_lane(lane_id);
    if (!lane) return counts;
    for (const TaskId tid : lane->task_ids) {
        const Task* task = workspace.find_task(tid);
        if (!task) continue;
        ++counts.total;
        if (!task_matches_filter(*task, lane->title, options, today)) continue;
        ++counts.visible;
        const DueStatus ds = classify_due(task->due_date, today);
        if (ds == DueStatus::Overdue) ++counts.overdue;
        else if (ds == DueStatus::Today) ++counts.today;
    }
    return counts;
}

TaskUrgencyCounts summarize_board_tasks(const TodoWorkspace& workspace,
                                        BoardId board_id,
                                        const TaskFilterOptions& options,
                                        const std::optional<IsoDate>& today) {
    TaskUrgencyCounts counts;
    const Board* board = workspace.find_board(board_id);
    if (!board) return counts;
    for (const Lane& lane : board->lanes) {
        const TaskUrgencyCounts lc = summarize_lane_tasks(workspace, lane.id, options, today);
        counts.visible += lc.visible;
        counts.total += lc.total;
        counts.overdue += lc.overdue;
        counts.today += lc.today;
    }
    return counts;
}

std::vector<TableRowItem> build_board_table_rows(const TodoWorkspace& workspace,
                                                 BoardId board_id,
                                                 std::string_view filter_query,
                                                 const std::optional<IsoDate>& today) {
    TaskFilterOptions opts;
    opts.query = std::string(filter_query);
    return build_board_table_rows(workspace, board_id, opts, today);
}

std::vector<TableRowItem> build_board_table_rows(const TodoWorkspace& workspace,
                                                 BoardId board_id,
                                                 const TaskFilterOptions& options,
                                                 const std::optional<IsoDate>& today) {
    std::vector<TableRowItem> rows;
    const Board* board = workspace.find_board(board_id);
    if (!board) return rows;

    for (const Lane& lane : board->lanes) {
        const auto ordered = workspace.ordered_tasks(lane.id);
        const std::vector<TaskId>& ids = ordered ? *ordered.value : lane.task_ids;
        for (const TaskId tid : ids) {
            const Task* task = workspace.find_task(tid);
            if (!task) continue;
            if (!task_matches_filter(*task, lane.title, options, today)) continue;
            TableRowItem item;
            item.task_id = task->id;
            item.lane_id = lane.id;
            item.id_text = std::to_string(task->id.value);
            item.title = task->title;
            item.lane_title = lane.title;
            item.priority = task->priority;
            item.priority_text = priority_label(task->priority);
            item.due_text = format_due(task->due_date, task->due_time);
            if (task->due_date) {
                item.due_sort_key = task->due_date->value + " " +
                                    (task->due_time ? task->due_time->value : std::string("99:99"));
            }
            item.due_status = classify_due(task->due_date, today);
            item.color = task->color;
            if (task->color) {
                if (const ColorSpec* spec = find_color_spec(*task->color)) {
                    item.color_text = spec->label;
                }
            }
            item.modified_at = task->modified_at.value;
            item.modified_display = format_modified_display(task->modified_at.value);
            item.modified_by = task->modified_by;
            rows.push_back(std::move(item));
        }
    }
    return rows;
}

int compare_table_rows(const TableRowItem& a,
                       const TableRowItem& b,
                       TableColumn column,
                       bool ascending) {
    int cmp = 0;
    switch (column) {
        case TableColumn::Id:
            if (a.task_id.value < b.task_id.value) cmp = -1;
            else if (a.task_id.value > b.task_id.value) cmp = 1;
            break;
        case TableColumn::Title:
            cmp = compare_ci(a.title, b.title);
            break;
        case TableColumn::Lane:
            cmp = compare_ci(a.lane_title, b.lane_title);
            break;
        case TableColumn::Priority: {
            const auto pa = static_cast<int>(a.priority);
            const auto pb = static_cast<int>(b.priority);
            cmp = (pa < pb) ? -1 : (pa > pb ? 1 : 0);
            break;
        }
        case TableColumn::Due: {
            const bool a_empty = a.due_sort_key.empty();
            const bool b_empty = b.due_sort_key.empty();
            if (a_empty != b_empty) {
                // Keep tasks without due dates at the end regardless of direction.
                return a_empty ? 1 : -1;
            }
            if (a.due_sort_key < b.due_sort_key) cmp = -1;
            else if (a.due_sort_key > b.due_sort_key) cmp = 1;
            break;
        }
        case TableColumn::Color: {
            const bool a_empty = a.color_text.empty();
            const bool b_empty = b.color_text.empty();
            if (a_empty != b_empty) return a_empty ? 1 : -1;
            cmp = compare_ci(a.color_text, b.color_text);
            break;
        }
        case TableColumn::Modified:
            if (a.modified_at < b.modified_at) cmp = -1;
            else if (a.modified_at > b.modified_at) cmp = 1;
            break;
        case TableColumn::ModifiedBy:
            cmp = compare_ci(a.modified_by, b.modified_by);
            break;
        case TableColumn::Count:
            break;
    }
    if (cmp == 0) {
        if (a.task_id.value < b.task_id.value) cmp = -1;
        else if (a.task_id.value > b.task_id.value) cmp = 1;
    }
    return ascending ? cmp : -cmp;
}

std::optional<TaskId> compute_manual_drop_before(const std::vector<DropCardBox>& cards,
                                                 TaskId dragged_task_id,
                                                 int pointer_y) {
    for (const auto& box : cards) {
        if (box.task_id == dragged_task_id) continue;
        const int midpoint = box.y_top + (box.height / 2);
        if (pointer_y < midpoint) {
            return box.task_id;
        }
    }
    return std::nullopt;
}

}  // namespace ck::todo
