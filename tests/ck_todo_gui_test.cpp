// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

#include "../src/ck-todo-gui/calendar_clock.hpp"
#include "../src/ck-todo-gui/memory_todo_repository.hpp"
#include "../src/ck-todo-gui/posix_todo_repository.hpp"
#include "../src/ck-todo-gui/todo_codec.hpp"
#include "../src/ck-todo-gui/todo_controller.hpp"
#include "../src/ck-todo-gui/todo_host.hpp"
#include "../src/ck-todo-gui/todo_model.hpp"
#include "../src/ck-todo-gui/todo_ui_helpers.hpp"

namespace fs = std::filesystem;
using namespace ck::todo;

namespace {

std::string read_file_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    assert(in.good());
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

fs::path make_temp_test_dir() {
    const char* tmpdir = std::getenv("TMPDIR");
    fs::path base = (tmpdir && tmpdir[0] != '\0') ? fs::path(tmpdir) : fs::current_path();
    fs::path dir = base / ("ck-todo-gui-test-" + std::to_string(::getpid()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    assert(fs::create_directories(dir));
    return dir;
}

void test_codec_and_validation() {
    const AuditStamp stamp{IsoTimestamp{"2026-08-25T12:00:00Z"}, "alice"};
    const auto guided = TodoWorkspace::guided(stamp);
    assert(guided);

    const auto encoded = encode_workspace(*guided.value);
    assert(encoded);
    assert(encoded.value->find("\"schema_version\": 2") != std::string::npos);
    assert(encoded.value->find("\"last_board_id\"") != std::string::npos);
    assert(encoded.value->find("\"next_task_id\"") != std::string::npos);

    const auto decoded = decode_workspace(*encoded.value);
    assert(decoded);
    assert(decoded.value->snapshot() == guided.value->snapshot());

    // Duplicate JSON key rejection
    const std::string dup_json =
        "{\"schema_version\":2,\"schema_version\":2,\"last_board_id\":1,"
        "\"next_board_id\":2,\"next_lane_id\":2,\"next_task_id\":1,"
        "\"boards\":[{\"id\":1,\"name\":\"Main\",\"lanes\":[{\"id\":1,\"title\":\"Todo\",\"color\":null,\"sort\":\"manual\",\"task_ids\":[]}]}],"
        "\"tasks\":[]}";
    const auto dup_res = decode_workspace(dup_json);
    assert(!dup_res);
    assert(dup_res.error.code == TodoCodecErrorCode::DuplicateField);

    // Invalid UTF-8 rejection
    std::string bad_utf8 = *encoded.value;
    const std::size_t pos = bad_utf8.find("\"name\": \"");
    assert(pos != std::string::npos);
    bad_utf8[pos + 9] = static_cast<char>(0xFF);
    const auto utf8_res = decode_workspace(bad_utf8);
    assert(!utf8_res);
    assert(utf8_res.error.code == TodoCodecErrorCode::InvalidUtf8);

    // Date validation (non-leap vs leap year)
    assert(!is_valid(IsoDate{"2026-02-29"}));
    assert(is_valid(IsoDate{"2028-02-29"}));
    assert(is_valid(IsoTime{"23:59"}));
    assert(!is_valid(IsoTime{"24:00"}));

    // due_time without due_date rejected by model
    TodoWorkspace ws = *guided.value;
    const LaneId first_lane = ws.snapshot().boards.front().lanes.front().id;
    TaskDraft bad_draft;
    bad_draft.title = "Has time only";
    bad_draft.due_time = IsoTime{"09:30"};
    const auto bad_add = ws.add_task(first_lane, bad_draft, stamp);
    assert(!bad_add);
    assert(bad_add.error.code == ModelErrorCode::InvalidValue);

    std::cout << "  [ok] codec & model validation\n";
}

void test_posix_coexistence_backups_and_archives() {
    const fs::path root = make_temp_test_dir();
    const fs::path data_dir = root / "workspace";

    FixedCalendarClock clock(CalendarReading{
        IsoTimestamp{"2026-08-25T10:00:00Z"},
        IsoDate{"2026-08-25"},
        IsoTime{"10:00"},
    });

    PosixTodoRepository repo1(data_dir.string());
    TodoController ctrl1(repo1, clock, "gui-user");

    // Directory is created lazily: should not exist before first commit
    assert(!fs::exists(data_dir));
    const auto open_missing = ctrl1.open();
    assert(open_missing && *open_missing.value == WorkspaceOpenState::Missing);
    assert(!fs::exists(data_dir));

    // Create guided workspace
    const auto created = ctrl1.create(InitialWorkspace::Guided);
    assert(created && created.value->changed);
    assert(fs::exists(data_dir / "todo.json"));
    const std::string initial_bytes = read_file_bytes(data_dir / "todo.json");
    assert(!fs::exists(data_dir / "backup" / "2026-08-25.json"));

    // First mutation on 2026-08-25 creates daily backup with exact pre-mutation bytes
    const LaneId lane1 = ctrl1.workspace()->snapshot().boards.front().lanes.front().id;
    TaskDraft d1;
    d1.title = "Write ck-todo-gui tests";
    d1.details = "Verify coexistence with ck-todo";
    d1.priority = Priority::High;
    d1.due_date = IsoDate{"2026-08-26"};
    d1.due_time = IsoTime{"15:30"};
    d1.color = TodoColor::Blue;
    const auto added1 = ctrl1.add_task(lane1, d1);
    assert(added1);
    assert(fs::exists(data_dir / "backup" / "2026-08-25.json"));
    assert(read_file_bytes(data_dir / "backup" / "2026-08-25.json") == initial_bytes);

    // Second mutation on same day must NOT overwrite daily backup
    TaskDraft d2;
    d2.title = "Second task same day";
    const auto added2 = ctrl1.add_task(lane1, d2);
    assert(added2);
    assert(read_file_bytes(data_dir / "backup" / "2026-08-25.json") == initial_bytes);

    // Simulate concurrent ck-todo process opening and mutating the same directory
    PosixTodoRepository repo_tui(data_dir.string());
    TodoController ctrl_tui(repo_tui, clock, "tui-user");
    const auto tui_open = ctrl_tui.open();
    assert(tui_open && *tui_open.value == WorkspaceOpenState::Loaded);

    TaskDraft d_tui;
    d_tui.title = "Added from ck-todo TUI";
    const auto tui_added = ctrl_tui.add_task(lane1, d_tui);
    assert(tui_added);

    // ctrl1 now has a stale revision: attempting a mutation MUST fail with Conflict
    TaskDraft d_stale;
    d_stale.title = "Stale GUI write";
    const auto conflict_res = ctrl1.add_task(lane1, d_stale);
    assert(!conflict_res);
    assert(conflict_res.error.code == ControllerErrorCode::Conflict);

    // Reload picks up the external TUI task cleanly
    const auto reloaded = ctrl1.reload_if_changed();
    assert(reloaded && reloaded.value->changed);
    assert(ctrl1.workspace()->find_task(*tui_added.value) != nullptr);
    assert(ctrl1.workspace()->find_task(*tui_added.value)->title == "Added from ck-todo TUI");

    // Advance clock to next day and archive a task
    clock.set(CalendarReading{
        IsoTimestamp{"2026-08-26T09:15:30Z"},
        IsoDate{"2026-08-26"},
        IsoTime{"09:15"},
    });
    const auto arch_res = ctrl1.archive_task(*added1.value);
    assert(arch_res && arch_res.value->changed);
    assert(ctrl1.workspace()->find_task(*added1.value) == nullptr);

    // Next-day backup was created
    assert(fs::exists(data_dir / "backup" / "2026-08-26.json"));

    // Archive file matches exact ck-todo naming & schema_version 1
    const fs::path arch_file = data_dir / "archive" /
                               ("2026-08-26T09-15-30--task-" + std::to_string(added1.value->value) + ".json");
    assert(fs::exists(arch_file));
    const std::string arch_json = read_file_bytes(arch_file);
    assert(arch_json.find("\"schema_version\": 1") != std::string::npos);
    assert(arch_json.find("\"archived_at\": \"2026-08-26T09:15:30Z\"") != std::string::npos);
    assert(arch_json.find("\"archived_by\": \"gui-user\"") != std::string::npos);
    assert(arch_json.find("\"Write ck-todo-gui tests\"") != std::string::npos);

    // Drag-and-drop move between lanes (and commit)
    const auto& lanes = ctrl1.workspace()->snapshot().boards.front().lanes;
    assert(lanes.size() >= 2);
    const LaneId lane2 = lanes[1].id;
    const auto begun = ctrl1.begin_task_move(*added2.value);
    assert(begun);
    const auto staged = ctrl1.stage_task_move(*begun.value, lane2, std::nullopt);
    assert(staged);
    const auto moved = ctrl1.commit_task_move(*staged.value);
    assert(moved && moved.value->changed);
    assert(ctrl1.workspace()->lane_of(*added2.value) == lane2);

    // Intra-lane manual reorder: add another task to lane2 and move it before added2
    TaskDraft d3;
    d3.title = "Reorder candidate";
    const auto added3 = ctrl1.add_task(lane2, d3);
    assert(added3);
    {
        const auto b = ctrl1.begin_task_move(*added3.value);
        assert(b);
        const auto s = ctrl1.stage_task_move(*b.value, lane2, *added2.value);
        assert(s);
        const auto c = ctrl1.commit_task_move(*s.value);
        assert(c && c.value->changed);
        const Lane* l2 = ctrl1.workspace()->find_lane(lane2);
        assert(l2);
        std::size_t idx3 = l2->task_ids.size();
        std::size_t idx2 = l2->task_ids.size();
        for (std::size_t i = 0; i < l2->task_ids.size(); ++i) {
            if (l2->task_ids[i] == *added3.value) idx3 = i;
            if (l2->task_ids[i] == *added2.value) idx2 = i;
        }
        assert(idx3 < idx2);
    }

    // Archive idempotency and conflict detection
    {
        ArchivedTask arch_rec;
        arch_rec.archived = AuditStamp{IsoTimestamp{"2026-08-26T09:15:30Z"}, "gui-user"};
        arch_rec.origin_board_id = BoardId{1};
        arch_rec.origin_board_name = "main";
        arch_rec.origin_lane_id = lane1;
        arch_rec.origin_lane_title = "To Do";
        arch_rec.task.id = *added1.value;
        arch_rec.task.title = "Conflicting different title";
        arch_rec.task.priority = Priority::Normal;
        arch_rec.task.created_at = IsoTimestamp{"2026-08-25T10:00:00Z"};
        arch_rec.task.created_by = "gui-user";
        arch_rec.task.modified_at = IsoTimestamp{"2026-08-25T10:00:00Z"};
        arch_rec.task.modified_by = "gui-user";
        const auto conflict_arch = repo1.store_archive(arch_rec);
        assert(!conflict_arch);
        assert(conflict_arch.error.code == RepositoryErrorCode::ArchiveConflict);
    }

    // Corrupted todo.json returns InvalidData
    {
        const fs::path bad_dir = root / "corrupt";
        assert(fs::create_directories(bad_dir));
        {
            std::ofstream out(bad_dir / "todo.json", std::ios::binary);
            out << "{not valid json";
        }
        PosixTodoRepository bad_repo(bad_dir.string());
        const auto bad_load = bad_repo.load();
        assert(!bad_load);
        assert(bad_load.error.code == RepositoryErrorCode::InvalidData);
    }

    // XDG_CONFIG_HOME resolution
    {
        const char* prev_xdg = std::getenv("XDG_CONFIG_HOME");
        std::string saved_xdg = prev_xdg ? prev_xdg : "";
        const bool had_xdg = (prev_xdg != nullptr);
        ::setenv("XDG_CONFIG_HOME", "/custom/xdg/root/", 1);
        assert(resolve_default_data_directory() == "/custom/xdg/root/ck-utilities/todo");
        if (had_xdg) ::setenv("XDG_CONFIG_HOME", saved_xdg.c_str(), 1);
        else ::unsetenv("XDG_CONFIG_HOME");
    }

    std::error_code ec;
    fs::remove_all(root, ec);
    std::cout << "  [ok] POSIX repository coexistence, backups, archives & moves\n";
}

void test_cli_arguments() {
    {
        const auto r = parse_todo_arguments({"--data-dir", "/tmp/x", "--board", "Work"});
        assert(r);
        assert(!r.value->demo);
        assert(r.value->data_directory == "/tmp/x");
        assert(r.value->board_name == "Work");
    }
    {
        const auto r = parse_todo_arguments({"--demo", "--data-dir", "/tmp/x"});
        assert(!r);
    }
    {
        const auto r = parse_todo_arguments({"--help"});
        assert(r && r.value->show_help);
    }
    {
        const auto r = parse_todo_arguments({"--version"});
        assert(r && r.value->show_version);
    }
    std::cout << "  [ok] CLI argument parsing\n";
}

void test_ui_helpers_sorting_filtering_and_dnd() {
    const AuditStamp stamp{IsoTimestamp{"2026-08-25T12:00:00Z"}, "tester"};
    auto ws_res = TodoWorkspace::guided(stamp);
    assert(ws_res);
    TodoWorkspace ws = std::move(*ws_res.value);
    const BoardId bid = ws.snapshot().boards.front().id;
    const LaneId lid = ws.snapshot().boards.front().lanes.front().id;

    TaskDraft overdue_d;
    overdue_d.title = "Overdue Alpha";
    overdue_d.priority = Priority::High;
    overdue_d.due_date = IsoDate{"2026-08-20"};
    overdue_d.color = TodoColor::Red;
    const auto t_over = ws.add_task(lid, overdue_d, stamp);
    assert(t_over);

    TaskDraft nodue_d;
    nodue_d.title = "No Due Zeta";
    nodue_d.priority = Priority::Idle;
    nodue_d.note = "Secret keyword banana";
    const auto t_nodue = ws.add_task(lid, nodue_d, stamp);
    assert(t_nodue);

    const IsoDate today{"2026-08-25"};
    assert(classify_due(IsoDate{"2026-08-20"}, today) == DueStatus::Overdue);
    assert(classify_due(IsoDate{"2026-08-25"}, today) == DueStatus::Today);
    assert(classify_due(IsoDate{"2026-08-26"}, today) == DueStatus::Upcoming);
    assert(classify_due(std::nullopt, today) == DueStatus::None);

    // Filter matching note text case-insensitively
    const auto filtered = build_board_table_rows(ws, bid, "BANANA", today);
    assert(filtered.size() == 1);
    assert(filtered[0].task_id == *t_nodue.value);

    // Sorting by Due keeps empty due dates last in both asc and desc
    const auto all_rows = build_board_table_rows(ws, bid, "", today);
    const TableRowItem* r_over = nullptr;
    const TableRowItem* r_nodue = nullptr;
    for (const auto& r : all_rows) {
        if (r.task_id == *t_over.value) r_over = &r;
        if (r.task_id == *t_nodue.value) r_nodue = &r;
    }
    assert(r_over && r_nodue);
    assert(compare_table_rows(*r_over, *r_nodue, TableColumn::Due, true) < 0);
    assert(compare_table_rows(*r_over, *r_nodue, TableColumn::Due, false) < 0);
    assert(compare_table_rows(*r_over, *r_nodue, TableColumn::Priority, true) < 0);
    assert(compare_table_rows(*r_over, *r_nodue, TableColumn::Priority, false) > 0);

    // Manual drag-and-drop insertion anchor math
    const std::vector<DropCardBox> boxes = {
        {TaskId{1}, 100, 40},  // midpoint 120
        {TaskId{2}, 150, 40},  // midpoint 170
        {TaskId{3}, 200, 40},  // midpoint 220
    };
    // Dragging task 99 from another lane:
    assert(compute_manual_drop_before(boxes, TaskId{99}, 110) == TaskId{1});
    assert(compute_manual_drop_before(boxes, TaskId{99}, 130) == TaskId{2});
    assert(compute_manual_drop_before(boxes, TaskId{99}, 190) == TaskId{3});
    assert(!compute_manual_drop_before(boxes, TaskId{99}, 250).has_value());
    // Dragging task 1 within same lane skips task 1 itself:
    assert(compute_manual_drop_before(boxes, TaskId{1}, 110) == TaskId{2});
    // Empty lane and single-card lane:
    assert(!compute_manual_drop_before({}, TaskId{1}, 50).has_value());
    assert(!compute_manual_drop_before({{TaskId{1}, 100, 40}}, TaskId{1}, 50).has_value());

    // Timestamp display formatting (raw modified_at kept for sorting)
    assert(format_modified_display("2026-12-03T21:05:00Z") == "2026-12-03 21:05");
    assert(format_modified_display("2026-01-09 08:30:12") == "2026-01-09 08:30");
    assert(format_modified_display("invalid") == "invalid");
    assert(format_modified_display("").empty());
    assert(r_over->modified_display == "2026-08-25 12:00");

    // Clean priority card prefixes (no [N] noise on Normal)
    assert(std::string(priority_card_prefix(Priority::High)) == "[HIGH]");
    assert(std::string(priority_card_prefix(Priority::Normal)).empty());
    assert(std::string(priority_card_prefix(Priority::Low)) == "[Low]");
    assert(std::string(priority_card_prefix(Priority::Idle)) == "[Idle]");

    // 2-line card title wrapping & ellipsis
    assert(wrap_card_title("Short title", 30, 2) == "Short title");
    assert(wrap_card_title("  Line1\nLine2  ", 30, 2) == "Line1 Line2");
    {
        const std::string wrapped = wrap_card_title(
            "Implement per-lane vertical scrolling and drag auto-scroll", 28, 2);
        const std::size_t nl = wrapped.find('\n');
        assert(nl != std::string::npos);
        assert(wrapped.find('\n', nl + 1) == std::string::npos);
        assert(wrapped.size() >= 3 && wrapped.substr(wrapped.size() - 3) == "...");
    }
    assert(wrap_card_title("", 30, 2).empty());

    // Quick-filter options & urgency summaries
    TaskDraft today_d;
    today_d.title = "Due Today Beta";
    today_d.priority = Priority::Normal;
    today_d.due_date = IsoDate{"2026-08-25"};
    const auto t_today = ws.add_task(lid, today_d, stamp);
    assert(t_today);

    {
        TaskFilterOptions f_over;
        f_over.only_overdue = true;
        const auto rows = build_board_table_rows(ws, bid, f_over, today);
        assert(rows.size() == 1 && rows[0].task_id == *t_over.value);

        TaskFilterOptions f_today;
        f_today.only_today = true;
        const auto rows_t = build_board_table_rows(ws, bid, f_today, today);
        assert(rows_t.size() == 1 && rows_t[0].task_id == *t_today.value);

        // Union of Overdue + Today chips
        TaskFilterOptions f_both;
        f_both.only_overdue = true;
        f_both.only_today = true;
        const auto rows_b = build_board_table_rows(ws, bid, f_both, today);
        assert(rows_b.size() == 2);

        // Intersection with High priority
        f_both.only_high = true;
        const auto rows_bh = build_board_table_rows(ws, bid, f_both, today);
        assert(rows_bh.size() == 1 && rows_bh[0].task_id == *t_over.value);

        // Urgency summaries (unfiltered and filtered)
        const TaskUrgencyCounts lane_all = summarize_lane_tasks(ws, lid, TaskFilterOptions{}, today);
        assert(lane_all.visible == lane_all.total);
        assert(lane_all.overdue == 1);
        assert(lane_all.today == 1);

        const TaskUrgencyCounts board_filt = summarize_board_tasks(ws, bid, f_over, today);
        assert(board_filt.visible == 1);
        assert(board_filt.total >= 3);
        assert(board_filt.overdue == 1);
        assert(board_filt.today == 0);
    }

    std::cout << "  [ok] UI helpers (filtering, wrapping, formatting, urgency, table sorting, DnD)\n";
}

void test_restore_workspace_undo_redo_and_conflict() {
    const fs::path root = make_temp_test_dir();
    const fs::path data_dir = root / "undo-ws";

    FixedCalendarClock clock(CalendarReading{
        IsoTimestamp{"2026-12-03T12:00:00Z"},
        IsoDate{"2026-12-03"},
        IsoTime{"12:00"},
    });

    PosixTodoRepository repo1(data_dir.string());
    TodoController ctrl1(repo1, clock, "gui");
    assert(ctrl1.open());
    assert(ctrl1.create(InitialWorkspace::Guided));

    const TodoWorkspace snap0 = *ctrl1.workspace();
    const LaneId lane1 = snap0.snapshot().boards.front().lanes.front().id;

    TaskDraft d;
    d.title = "Undoable Task";
    const auto added = ctrl1.add_task(lane1, d);
    assert(added);
    const TodoWorkspace snap1 = *ctrl1.workspace();
    assert(ctrl1.workspace()->find_task(*added.value) != nullptr);

    // Undo via restore_workspace
    const auto undone = ctrl1.restore_workspace(snap0);
    assert(undone && undone.value->changed);
    assert(ctrl1.workspace()->find_task(*added.value) == nullptr);

    // Redo via restore_workspace
    const auto redone = ctrl1.restore_workspace(snap1);
    assert(redone && redone.value->changed);
    assert(ctrl1.workspace()->find_task(*added.value) != nullptr);

    // External concurrent edit causes restore_workspace to fail with Conflict
    PosixTodoRepository repo2(data_dir.string());
    TodoController ctrl2(repo2, clock, "tui");
    assert(ctrl2.open());
    TaskDraft d_ext;
    d_ext.title = "External TUI Edit";
    assert(ctrl2.add_task(lane1, d_ext));

    const auto stale_undo = ctrl1.restore_workspace(snap0);
    assert(!stale_undo);
    assert(stale_undo.error.code == ControllerErrorCode::Conflict);

    std::error_code ec;
    fs::remove_all(root, ec);
    std::cout << "  [ok] TodoController::restore_workspace (Undo/Redo + optimistic conflict)\n";
}

void test_move_lane_archive_lane_tasks_and_cross_board_move() {
    const fs::path root = make_temp_test_dir();
    const fs::path data_dir = root / "round2-ws";

    FixedCalendarClock clock(CalendarReading{
        IsoTimestamp{"2026-12-04T09:00:00Z"},
        IsoDate{"2026-12-04"},
        IsoTime{"09:00"},
    });

    PosixTodoRepository repo(data_dir.string());
    TodoController ctrl(repo, clock, "tester");
    assert(ctrl.open());
    assert(ctrl.create(InitialWorkspace::Guided));

    const BoardId main_bid = ctrl.workspace()->snapshot().boards.front().id;
    assert(ctrl.workspace()->find_board(main_bid)->lanes.size() == 3);
    const LaneId l0 = ctrl.workspace()->find_board(main_bid)->lanes[0].id;
    const LaneId l1 = ctrl.workspace()->find_board(main_bid)->lanes[1].id;
    const LaneId l2 = ctrl.workspace()->find_board(main_bid)->lanes[2].id;

    // Edge no-op: moving leftmost lane left returns changed=false
    const auto noop_left = ctrl.move_lane(l0, -1);
    assert(noop_left && !noop_left.value->changed);

    // Move leftmost lane right -> order becomes [l1, l0, l2]
    const TodoWorkspace before_move = *ctrl.workspace();
    const auto moved_r = ctrl.move_lane(l0, 1);
    assert(moved_r && moved_r.value->changed);
    {
        const auto& lanes = ctrl.workspace()->find_board(main_bid)->lanes;
        assert(lanes[0].id == l1 && lanes[1].id == l0 && lanes[2].id == l2);
    }

    // Move l0 left back -> [l0, l1, l2]
    const auto moved_l = ctrl.move_lane(l0, -1);
    assert(moved_l && moved_l.value->changed);
    {
        const auto& lanes = ctrl.workspace()->find_board(main_bid)->lanes;
        assert(lanes[0].id == l0 && lanes[1].id == l1 && lanes[2].id == l2);
    }

    // Undo move_lane via restore_workspace
    const auto moved_l2 = ctrl.move_lane(l2, -1);
    assert(moved_l2 && moved_l2.value->changed);
    assert(ctrl.workspace()->find_board(main_bid)->lanes[1].id == l2);
    const auto restored_mv = ctrl.restore_workspace(before_move);
    assert(restored_mv && restored_mv.value->changed);
    assert(ctrl.workspace()->find_board(main_bid)->lanes[2].id == l2);

    // Add a second board and move a task across boards
    const auto b2_res = ctrl.add_board("Work");
    assert(b2_res);
    const BoardId b2_id = *b2_res.value;
    const LaneId b2_l0 = ctrl.workspace()->find_board(b2_id)->lanes[0].id;

    TaskDraft d1;
    d1.title = "Cross-board item";
    d1.note = "Keep this note";
    const auto t_cross = ctrl.add_task(l0, d1);
    assert(t_cross);

    const auto begun = ctrl.begin_task_move(*t_cross.value);
    assert(begun);
    const auto staged = ctrl.stage_task_move(*begun.value, b2_l0, std::nullopt);
    assert(staged);
    const auto committed = ctrl.commit_task_move(*staged.value);
    assert(committed && committed.value->changed);
    assert(ctrl.workspace()->lane_of(*t_cross.value) == b2_l0);
    assert(ctrl.workspace()->board_of(b2_l0) == b2_id);

    // Reduce Work board to a single sole lane and test archive_lane_tasks on sole lane
    const LaneId b2_l1 = ctrl.workspace()->find_board(b2_id)->lanes[1].id;
    const LaneId b2_l2 = ctrl.workspace()->find_board(b2_id)->lanes[2].id;
    assert(ctrl.archive_lane(b2_l1));
    assert(ctrl.archive_lane(b2_l2));
    assert(ctrl.workspace()->find_board(b2_id)->lanes.size() == 1);

    TaskDraft d2;
    d2.title = "Second task in sole lane";
    assert(ctrl.add_task(b2_l0, d2));
    assert(ctrl.workspace()->find_lane(b2_l0)->task_ids.size() == 2);

    const auto arch_res = ctrl.archive_lane_tasks(b2_l0);
    assert(arch_res && arch_res.value->changed);
    assert(ctrl.workspace()->find_lane(b2_l0) != nullptr);  // Sole lane preserved!
    assert(ctrl.workspace()->find_lane(b2_l0)->task_ids.empty());
    assert(ctrl.workspace()->find_task(*t_cross.value) == nullptr);

    // Archiving an already empty lane is a clean no-op
    const auto arch_empty = ctrl.archive_lane_tasks(b2_l0);
    assert(arch_empty && !arch_empty.value->changed);

    // Verify archive directory has schema v1 files for both archived tasks
    std::size_t archive_files = 0;
    for (const auto& entry : fs::directory_iterator(data_dir / "archive")) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            ++archive_files;
        }
    }
    assert(archive_files >= 2);

    std::error_code ec;
    fs::remove_all(root, ec);
    std::cout << "  [ok] move_lane, archive_lane_tasks (sole lane + archive files), cross-board move\n";
}

void test_due_presets_all_boards_table_and_audit() {
    // Leap-year & non-leap-year & year-rollover arithmetic
    assert(compute_due_preset(DuePreset::Today, IsoDate{"2024-02-28"}) == IsoDate{"2024-02-28"});
    assert(compute_due_preset(DuePreset::Tomorrow, IsoDate{"2024-02-28"}) == IsoDate{"2024-02-29"});
    assert(compute_due_preset(DuePreset::Tomorrow, IsoDate{"2024-02-29"}) == IsoDate{"2024-03-01"});
    assert(compute_due_preset(DuePreset::Tomorrow, IsoDate{"2026-02-28"}) == IsoDate{"2026-03-01"});
    assert(compute_due_preset(DuePreset::Tomorrow, IsoDate{"2026-12-31"}) == IsoDate{"2027-01-01"});
    assert(compute_due_preset(DuePreset::Plus7Days, IsoDate{"2026-12-28"}) == IsoDate{"2027-01-04"});
    assert(!compute_due_preset(DuePreset::Clear, IsoDate{"2026-08-25"}).has_value());
    assert(!compute_due_preset(DuePreset::Tomorrow, IsoDate{"not-a-date"}).has_value());

    // NextMonday across weekdays (2026-08-23 is Sunday, 2026-08-24 is Monday)
    assert(compute_due_preset(DuePreset::NextMonday, IsoDate{"2026-08-23"}) == IsoDate{"2026-08-24"});
    assert(compute_due_preset(DuePreset::NextMonday, IsoDate{"2026-08-24"}) == IsoDate{"2026-08-31"});
    assert(compute_due_preset(DuePreset::NextMonday, IsoDate{"2026-08-25"}) == IsoDate{"2026-08-31"});
    assert(compute_due_preset(DuePreset::NextMonday, IsoDate{"2026-08-29"}) == IsoDate{"2026-08-31"});

    // Cross-board table rows, note markers, title ellipsis, workspace summary, and audit line
    const AuditStamp stamp{IsoTimestamp{"2026-08-25T10:15:00Z"}, "alice"};
    TodoWorkspace ws = TodoWorkspace::empty();
    const BoardId b1 = ws.snapshot().boards[0].id;
    const LaneId b1_l0 = ws.snapshot().boards[0].lanes[0].id;
    const auto b2_res = ws.add_board("Personal");
    assert(b2_res);
    const BoardId b2 = *b2_res.value;
    const LaneId b2_l0 = ws.find_board(b2)->lanes[0].id;

    TaskDraft td1;
    td1.title = "A very long task title that should be cleanly truncated with an ellipsis for table display";
    td1.note = "Detailed markdown note";
    td1.due_date = IsoDate{"2026-08-24"};
    const auto t1 = ws.add_task(b1_l0, td1, stamp);
    assert(t1);

    TaskDraft td2;
    td2.title = "Buy groceries";
    td2.due_date = IsoDate{"2026-08-25"};
    const auto t2 = ws.add_task(b2_l0, td2, stamp);
    assert(t2);

    const IsoDate today{"2026-08-25"};
    const auto all_rows = build_all_boards_table_rows(ws, TaskFilterOptions{}, today);
    assert(all_rows.size() == 2);
    assert(all_rows[0].board_id == b1 && all_rows[0].board_name == "main");
    assert(all_rows[0].lane_title == "main / To Do");
    assert(all_rows[0].has_note == true);
    assert(all_rows[0].title_display.find("...") != std::string::npos);
    assert(all_rows[0].title_display.find("[Note]") != std::string::npos);
    assert(all_rows[1].board_id == b2 && all_rows[1].board_name == "Personal");
    assert(all_rows[1].lane_title == "Personal / To Do");
    assert(all_rows[1].has_note == false);

    // Filter by board name in All Boards scope
    TaskFilterOptions board_filter;
    board_filter.query = "personal";
    const auto filtered_rows = build_all_boards_table_rows(ws, board_filter, today);
    assert(filtered_rows.size() == 1 && filtered_rows[0].task_id == *t2.value);

    // Workspace-wide summary for dynamic window icon
    const TaskUrgencyCounts wc = summarize_workspace_tasks(ws, today);
    assert(wc.total == 2 && wc.overdue == 1 && wc.today == 1);

    // Audit line formatting
    const Task* task1 = ws.find_task(*t1.value);
    assert(task1 != nullptr);
    const std::string audit = format_audit_line(*task1);
    assert(audit == "Created: 2026-08-25 10:15 (alice)  |  Modified: 2026-08-25 10:15 (alice)");

    std::cout << "  [ok] Due presets, All Boards table rows, workspace summary, audit line\n";
}

}  // namespace

int main() {
    std::cout << "Running ck-todo-gui tests...\n";
    test_codec_and_validation();
    test_posix_coexistence_backups_and_archives();
    test_cli_arguments();
    test_ui_helpers_sorting_filtering_and_dnd();
    test_restore_workspace_undo_redo_and_conflict();
    test_move_lane_archive_lane_tasks_and_cross_board_move();
    test_due_presets_all_boards_table_and_audit();
    std::cout << "ck_todo_gui_test: all checks passed!\n";
    return 0;
}
