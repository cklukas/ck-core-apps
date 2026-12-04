// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "todo_model.hpp"

namespace ck::todo {

enum class DueStatus : std::uint8_t {
    None,
    Overdue,
    Today,
    Upcoming,
};

enum class DuePreset : std::uint8_t {
    Today,
    Tomorrow,
    Plus7Days,
    NextMonday,
    Clear,
};

enum class TableColumn : int {
    Id = 0,
    Title = 1,
    Lane = 2,
    Priority = 3,
    Due = 4,
    Color = 5,
    Modified = 6,
    ModifiedBy = 7,
    Count = 8,
};

struct TableRowItem {
    BoardId board_id;
    std::string board_name;
    TaskId task_id;
    LaneId lane_id;
    std::string id_text;
    std::string title;
    std::string title_display;
    bool has_note = false;
    std::string lane_title;
    Priority priority = Priority::Normal;
    std::string priority_text;
    std::string due_text;
    std::string due_sort_key;
    DueStatus due_status = DueStatus::None;
    std::optional<TodoColor> color;
    std::string color_text;
    std::string modified_at;
    std::string modified_display;
    std::string modified_by;
};

struct TaskFilterOptions {
    std::string query;
    bool only_overdue = false;
    bool only_today = false;
    bool only_high = false;

    bool active() const noexcept {
        return !query.empty() || only_overdue || only_today || only_high;
    }
};

struct TaskUrgencyCounts {
    std::size_t visible = 0;
    std::size_t total = 0;
    std::size_t overdue = 0;
    std::size_t today = 0;
};

struct ColorSpec {
    TodoColor color;
    const char* json_name;
    const char* label;
    const char* hex_rgb;
    bool light_text;
};

const std::vector<ColorSpec>& all_color_specs();
const ColorSpec* find_color_spec(TodoColor color);
const char* priority_label(Priority p) noexcept;
const char* priority_badge(Priority p) noexcept;
const char* priority_card_prefix(Priority p) noexcept;
const char* sort_mode_label(SortMode s) noexcept;
std::string format_due(const std::optional<IsoDate>& date,
                       const std::optional<IsoTime>& time);
std::string format_modified_display(std::string_view iso_utc);
std::string format_audit_line(const Task& task);
std::string format_table_title(std::string_view title,
                               bool has_note,
                               std::size_t max_chars = 52);
std::string wrap_card_title(std::string_view title,
                            std::size_t line_chars = 32,
                            std::size_t max_lines = 2);
DueStatus classify_due(const std::optional<IsoDate>& date,
                       const std::optional<IsoDate>& today);
std::optional<IsoDate> compute_due_preset(DuePreset preset, const IsoDate& today);

bool task_matches_filter(const Task& task,
                         std::string_view lane_title,
                         std::string_view filter_query);

bool task_matches_filter(const Task& task,
                         std::string_view lane_title,
                         const TaskFilterOptions& options,
                         const std::optional<IsoDate>& today);

TaskUrgencyCounts summarize_lane_tasks(const TodoWorkspace& workspace,
                                       LaneId lane_id,
                                       const TaskFilterOptions& options,
                                       const std::optional<IsoDate>& today);

TaskUrgencyCounts summarize_board_tasks(const TodoWorkspace& workspace,
                                        BoardId board_id,
                                        const TaskFilterOptions& options,
                                        const std::optional<IsoDate>& today);

TaskUrgencyCounts summarize_workspace_tasks(const TodoWorkspace& workspace,
                                            const std::optional<IsoDate>& today);

std::vector<TableRowItem> build_board_table_rows(const TodoWorkspace& workspace,
                                                 BoardId board_id,
                                                 std::string_view filter_query,
                                                 const std::optional<IsoDate>& today);

std::vector<TableRowItem> build_board_table_rows(const TodoWorkspace& workspace,
                                                 BoardId board_id,
                                                 const TaskFilterOptions& options,
                                                 const std::optional<IsoDate>& today);

std::vector<TableRowItem> build_all_boards_table_rows(const TodoWorkspace& workspace,
                                                      const TaskFilterOptions& options,
                                                      const std::optional<IsoDate>& today);

int compare_table_rows(const TableRowItem& a,
                       const TableRowItem& b,
                       TableColumn column,
                       bool ascending);

struct DropCardBox {
    TaskId task_id;
    int y_top = 0;
    int height = 0;
};

// Given a pointer Y coordinate (in the same coordinate space as cards) and the
// list of cards in a Manual-sorted lane, returns the TaskId before which the
// dragged task should be inserted (or std::nullopt to append at the end).
std::optional<TaskId> compute_manual_drop_before(const std::vector<DropCardBox>& cards,
                                                 TaskId dragged_task_id,
                                                 int pointer_y);

}  // namespace ck::todo
