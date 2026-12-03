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

std::vector<TableRowItem> build_board_table_rows(const TodoWorkspace& workspace,
                                                 BoardId board_id,
                                                 std::string_view filter_query,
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
            if (!task_matches_filter(*task, lane.title, filter_query)) continue;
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
