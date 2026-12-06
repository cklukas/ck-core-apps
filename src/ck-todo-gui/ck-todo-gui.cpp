// Copyright (c) 2026 C. Klukas. All rights reserved.
// SPDX-License-Identifier: GPL-2.0-or-later
//
// ck-todo-gui — Native Motif / CK Core CDE GUI counterpart to ck-todo.
// Uses the exact same UTF-8 JSON workspace format, atomic writes, daily
// pre-mutation backups, archive records, and optimistic concurrency protocol
// as ck-todo so both apps can safely operate on the same data directory.

#include "calendar_clock.hpp"
#include "memory_todo_repository.hpp"
#include "posix_todo_repository.hpp"
#include "todo_controller.hpp"
#include "todo_host.hpp"
#include "todo_model.hpp"
#include "todo_ui_helpers.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Xm/CascadeB.h>
#include <Xm/CascadeBG.h>
#include <Xm/DialogS.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/LabelG.h>
#include <Xm/MenuShell.h>
#include <Xm/MessageB.h>
#include <Xm/PushB.h>
#include <Xm/PushBG.h>
#include <Xm/RowColumn.h>
#include <Xm/ScrollBar.h>
#include <Xm/ScrolledW.h>
#include <Xm/Separator.h>
#include <Xm/SeparatoG.h>
#include <Xm/Text.h>
#include <Xm/TextF.h>
#include <Xm/ToggleB.h>
#include <Xm/ToggleBG.h>
#include <Xm/Protocols.h>
#include <Xm/Xm.h>
#include <X11/Shell.h>
#include <X11/Xatom.h>
#include <X11/cursorfont.h>
#include <X11/keysym.h>

#include <Dt/Dt.h>
#include <Dt/Session.h>

#include "todo_dynamic_icon.hpp"

extern "C" {
#include "../shared/about_dialog.h"
#include "../shared/ck-table/ck_table.h"
#include "../shared/config_utils.h"
#include "../shared/dpi_utils.h"
#include "../shared/session_utils.h"
#include "../shared/toolbar_icons.h"
}

// Avoid X11 macro collisions with C++ enum members (e.g. DueStatus::None)
#ifdef None
#undef None
#endif

namespace {

using namespace ck::todo;

constexpr unsigned long kPollIntervalMs = 2000;
constexpr unsigned long kDragAutoScrollMs = 60;
constexpr unsigned long kTransientStatusMs = 4000;
constexpr unsigned long kResizeDebounceMs = 40;
constexpr unsigned long kDropFlashMs = 600;
constexpr std::size_t kMaxUndoEntries = 32;
constexpr int kDragThresholdPx = 6;
constexpr Time kDoubleClickMs = 400;
constexpr Dimension kLaneColumnWidth = 276;
constexpr Dimension kCollapsedLaneWidth = 48;
constexpr Dimension kInspectorWidth = 320;
constexpr const char* kViewPrefsFile = "ck-todo-gui.view";

Dimension todo_scaled_dim(Widget w, Dimension base_px) {
    return ck_dpi_scale_dim(base_px, ck_dpi_get_widget_scale(w));
}

enum class ViewMode { Kanban, Table };

struct CardViewRef {
    TaskId task_id;
    LaneId lane_id;
    Widget frame = nullptr;
    Widget form = nullptr;
    Widget title_w = nullptr;
    Widget meta_w = nullptr;
    Pixel normal_bg = 0;
};

struct LaneColumnView {
    LaneId lane_id;
    bool collapsed = false;
    Widget frame = nullptr;
    Widget col_form = nullptr;
    Widget header = nullptr;
    Widget cards_scroll = nullptr;
    Widget list_rc = nullptr;
    Widget quick_add_field = nullptr;
    Pixel normal_border_pixel = 0;
    std::vector<CardViewRef> cards;
};

struct BoardViewState {
    int h_scroll = 0;
    std::unordered_map<std::uint64_t, int> lane_v_scroll;
    std::optional<TaskId> last_selected_task;
    std::optional<LaneId> last_selected_lane;
};

struct DragState {
    bool button_down = false;
    bool dragging = false;
    bool kbd_grabbed = false;
    Widget source_widget = nullptr;
    TaskId task_id{};
    LaneId source_lane_id{};
    int press_root_x = 0;
    int press_root_y = 0;
    int last_root_x = 0;
    int last_root_y = 0;
    Widget ghost_shell = nullptr;
    Widget drop_indicator_shell = nullptr;
    std::optional<LaneId> hovered_lane_id;
    std::optional<TaskId> drop_before_task_id;
    Cursor drag_cursor = 0;
    XtIntervalId autoscroll_timer = 0;
};

struct TodoGuiApp {
    XtAppContext app_ctx = nullptr;
    Widget toplevel = nullptr;
    Widget main_form = nullptr;
    Widget toolbar_frame = nullptr;
    Widget board_option_menu = nullptr;
    Widget board_pulldown = nullptr;
    Widget btn_view_kanban = nullptr;
    Widget btn_view_table = nullptr;
    Widget tb_all_boards = nullptr;
    Widget tb_inspector = nullptr;
    Widget filter_field = nullptr;
    Widget chip_overdue = nullptr;
    Widget chip_today = nullptr;
    Widget chip_high = nullptr;
    Widget filter_count_label = nullptr;

    Widget content_form = nullptr;
    Widget main_view_pane = nullptr;
    Widget kanban_scroll = nullptr;
    Widget kanban_row = nullptr;
    Widget table_container = nullptr;
    Widget table_scrollbar = nullptr;
    CkTable* table = nullptr;
    int table_row_start = 0;
    int table_sort_column = -1;
    TableSortDirection table_sort_direction = TABLE_SORT_NONE;

    // Non-modal Side Inspector Pane
    Widget inspector_frame = nullptr;
    Widget inspector_meta_label = nullptr;
    Widget inspector_audit_label = nullptr;
    Widget inspector_title_field = nullptr;
    Widget inspector_details_text = nullptr;
    Widget inspector_note_text = nullptr;
    Widget inspector_apply_btn = nullptr;
    Widget inspector_revert_btn = nullptr;
    Widget inspector_dirty_label = nullptr;
    std::optional<TaskId> inspector_task_id;
    bool inspector_dirty = false;
    bool inspector_updating = false;

    Widget detail_label = nullptr;
    Widget status_label = nullptr;
    Widget about_shell = nullptr;
    Widget active_popup_menu = nullptr;

    // Toolbar & menu action widgets whose sensitivity or state is synced
    Widget tb_edit = nullptr;
    Widget tb_move = nullptr;
    Widget tb_archive = nullptr;
    Widget tb_delete = nullptr;
    Widget tb_undo = nullptr;

    Widget mi_prev_board = nullptr;
    Widget mi_next_board = nullptr;
    Widget mi_merge_board = nullptr;
    Widget mi_archive_board = nullptr;
    Widget mi_merge_lane = nullptr;
    Widget mi_archive_lane = nullptr;

    Widget mi_undo = nullptr;
    Widget mi_redo = nullptr;
    Widget mi_edit = nullptr;
    Widget mi_move = nullptr;
    Widget mi_move_left = nullptr;
    Widget mi_move_right = nullptr;
    Widget mi_move_up = nullptr;
    Widget mi_move_down = nullptr;
    Widget mi_archive = nullptr;
    Widget mi_delete = nullptr;

    Widget mi_view_kanban = nullptr;
    Widget mi_view_table = nullptr;
    Widget mi_table_all_boards = nullptr;
    Widget mi_view_inspector = nullptr;
    Widget mi_compact_cards = nullptr;

    SessionData* session_data = nullptr;
    std::string exec_path;

    bool demo_mode = false;
    std::string data_directory;
    std::string workspace_desc;
    std::string user_identity;

    std::unique_ptr<CalendarClock> clock;
    std::unique_ptr<TodoRepository> repository;
    std::unique_ptr<TodoController> controller;
    TodoDynamicIcon dynamic_icon;

    ViewMode view_mode = ViewMode::Kanban;
    bool table_all_boards = false;
    bool inspector_visible = false;
    bool compact_cards = false;
    std::unordered_set<std::uint64_t> collapsed_lanes;
    std::optional<LaneId> refocus_quick_add_lane_id;

    BoardId active_board_id{};
    std::optional<LaneId> selected_lane_id;
    std::optional<TaskId> selected_task_id;
    TaskFilterOptions filter;
    std::string status_override;

    std::vector<LaneColumnView> lane_views;
    BoardId lane_views_board_id{};
    std::vector<TableRowItem> table_rows;
    std::unordered_map<std::uint64_t, BoardViewState> board_states;

    std::vector<TodoWorkspace> undo_stack;
    std::vector<TodoWorkspace> redo_stack;

    // X11 clipboard payload owned via XtOwnSelection
    std::string clipboard_text;

    // Double-click tracking
    std::optional<TaskId> last_click_task_id;
    Time last_click_time = 0;

    // Drop landing highlight flash
    std::optional<TaskId> drop_flash_task_id;
    XtIntervalId drop_flash_timer = 0;
    XtIntervalId resize_debounce_timer = 0;

    DragState drag;
    int modal_depth = 0;
    XtIntervalId poll_timer = 0;
    XtIntervalId status_timer = 0;
    XtIntervalId scroll_restore_timer = 0;
    bool shutting_down = false;
};

// Forward declarations
void rebuild_all_views(TodoGuiApp* app);
void rebuild_board_selector(TodoGuiApp* app);
void rebuild_kanban_view(TodoGuiApp* app);
void rebuild_table_view(TodoGuiApp* app);
void update_detail_and_status(TodoGuiApp* app);
void update_action_sensitivity(TodoGuiApp* app);
void update_filter_badge(TodoGuiApp* app);
void update_dynamic_window_icon(TodoGuiApp* app);
void sync_inspector_from_selection(TodoGuiApp* app, bool force = false);
void cmd_set_inspector_visible(TodoGuiApp* app, bool visible);
void cmd_inspector_apply(TodoGuiApp* app);
void cmd_inspector_revert(TodoGuiApp* app);
void cmd_set_table_all_boards(TodoGuiApp* app, bool all_boards);
void cmd_set_compact_cards(TodoGuiApp* app, bool compact);
void cmd_toggle_lane_collapsed(TodoGuiApp* app, LaneId lane_id);
void cmd_move_lane(TodoGuiApp* app, LaneId lane_id, int delta);
void cmd_archive_lane_tasks(TodoGuiApp* app, LaneId lane_id);
void cmd_switch_board_relative(TodoGuiApp* app, int delta);
void cmd_quick_set_task_due_preset(TodoGuiApp* app, TaskId task_id, DuePreset preset);
void cmd_duplicate_task(TodoGuiApp* app, TaskId task_id);
void copy_text_to_clipboard(TodoGuiApp* app, const std::string& text, const char* label);
void load_view_preferences(TodoGuiApp* app);
void save_view_preferences(const TodoGuiApp* app);
void set_transient_status(TodoGuiApp* app, std::string msg, unsigned long timeout_ms = kTransientStatusMs);
void clear_transient_status(TodoGuiApp* app);
void push_undo_snapshot(TodoGuiApp* app, const TodoWorkspace& before);
void clear_undo_history(TodoGuiApp* app);
void show_task_dialog(TodoGuiApp* app, std::optional<TaskId> edit_task_id, std::optional<LaneId> default_lane_id);
void show_move_task_dialog(TodoGuiApp* app, TaskId task_id);
void show_task_context_menu(TodoGuiApp* app, TaskId task_id, XButtonEvent* event);
void show_lane_popup_menu(TodoGuiApp* app, Widget anchor, LaneId lane_id, XButtonEvent* event);
void update_kanban_selection_visuals(TodoGuiApp* app);
void scroll_kanban_card_into_view(TodoGuiApp* app, const LaneColumnView& lv, Widget card_frame);

// --- Utility helpers ---------------------------------------------------------

Pixel alloc_named_color(Widget w, const char* hex_or_name, Pixel fallback) {
    if (!w || !hex_or_name || !hex_or_name[0]) return fallback;
    Display* dpy = XtDisplay(w);
    Colormap cmap = DefaultColormapOfScreen(XtScreen(w));
    XColor exact{}, screen{};
    if (XAllocNamedColor(dpy, cmap, hex_or_name, &screen, &exact)) {
        return screen.pixel;
    }
    return fallback;
}

Pixel get_widget_bg(Widget w) {
    Pixel p = 0;
    XtVaGetValues(w, XmNbackground, &p, NULL);
    return p;
}

Pixel get_widget_fg(Widget w) {
    Pixel p = 0;
    XtVaGetValues(w, XmNforeground, &p, NULL);
    return p;
}

std::string trim_copy(std::string_view s) {
    std::size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
        --end;
    }
    return std::string(s.substr(start, end - start));
}

std::string truncate_line(const std::string& text, std::size_t max_chars) {
    std::string out;
    out.reserve(std::min(text.size(), max_chars + 4));
    for (const char c : text) {
        if (c == '\n' || c == '\r') {
            if (!out.empty()) out.push_back(' ');
            continue;
        }
        out.push_back(c);
        if (out.size() >= max_chars) {
            out += "...";
            break;
        }
    }
    return out;
}

std::optional<IsoDate> current_local_date(TodoGuiApp* app) {
    if (!app || !app->clock) return std::nullopt;
    const auto reading = app->clock->read();
    if (!reading) return std::nullopt;
    return reading.value->local_date;
}

const Board* active_board(const TodoGuiApp* app) {
    if (!app || !app->controller || !app->controller->workspace()) return nullptr;
    const TodoWorkspace* ws = app->controller->workspace();
    if (const Board* b = ws->find_board(app->active_board_id)) return b;
    if (const Board* b = ws->find_board(ws->snapshot().last_board_id)) return b;
    if (!ws->snapshot().boards.empty()) return &ws->snapshot().boards.front();
    return nullptr;
}

void ensure_valid_selection(TodoGuiApp* app) {
    const Board* board = active_board(app);
    if (!board) {
        app->active_board_id = {};
        app->selected_lane_id = std::nullopt;
        app->selected_task_id = std::nullopt;
        return;
    }
    app->active_board_id = board->id;
    const TodoWorkspace* ws = app->controller->workspace();

    if (app->selected_task_id) {
        const auto lane_id = ws->lane_of(*app->selected_task_id);
        const auto board_id = lane_id ? ws->board_of(*lane_id) : std::nullopt;
        const bool allow_cross_board = (app->view_mode == ViewMode::Table && app->table_all_boards);
        if (!board_id || (!allow_cross_board && *board_id != board->id)) {
            app->selected_task_id = std::nullopt;
        } else {
            app->selected_lane_id = lane_id;
        }
    }

    if (app->selected_lane_id) {
        const auto board_id = ws->board_of(*app->selected_lane_id);
        const bool allow_cross_board = (app->view_mode == ViewMode::Table && app->table_all_boards);
        if (!board_id || (!allow_cross_board && *board_id != board->id)) {
            app->selected_lane_id = std::nullopt;
        }
    }
    if (!app->selected_lane_id && !board->lanes.empty()) {
        app->selected_lane_id = board->lanes.front().id;
    }
}

void load_view_preferences(TodoGuiApp* app) {
    if (!app) return;
    const int vm = config_read_int(kViewPrefsFile, "view_mode", 0);
    app->view_mode = (vm == 1) ? ViewMode::Table : ViewMode::Kanban;
    app->table_all_boards = (config_read_int(kViewPrefsFile, "table_all_boards", 0) != 0);
    app->inspector_visible = (config_read_int(kViewPrefsFile, "inspector_visible", 0) != 0);
    app->compact_cards = (config_read_int(kViewPrefsFile, "compact_cards", 0) != 0);
    app->collapsed_lanes.clear();
    if (char* raw = config_read_string(kViewPrefsFile, "collapsed_lanes", "")) {
        std::stringstream ss(raw);
        std::string token;
        while (std::getline(ss, token, ',')) {
            const std::string t = trim_copy(token);
            if (t.empty()) continue;
            char* endp = nullptr;
            const unsigned long long val = std::strtoull(t.c_str(), &endp, 10);
            if (endp && *endp == '\0' && val > 0) {
                app->collapsed_lanes.insert(static_cast<std::uint64_t>(val));
            }
        }
        std::free(raw);
    }
}

void save_view_preferences(const TodoGuiApp* app) {
    if (!app || app->demo_mode) return;
    char path[4096];
    config_build_path(path, sizeof(path), kViewPrefsFile);
    // Ensure all parent directory components exist (handles fresh XDG_CONFIG_HOME)
    std::string dir(path);
    const std::size_t slash = dir.rfind('/');
    if (slash != std::string::npos && slash > 0) {
        dir.resize(slash);
        for (std::size_t pos = 1; pos < dir.size(); ++pos) {
            if (dir[pos] == '/') {
                dir[pos] = '\0';
                (void)mkdir(dir.c_str(), 0700);
                dir[pos] = '/';
            }
        }
        (void)mkdir(dir.c_str(), 0700);
    }
    std::vector<std::uint64_t> ids(app->collapsed_lanes.begin(), app->collapsed_lanes.end());
    std::sort(ids.begin(), ids.end());
    std::string joined;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) joined.push_back(',');
        joined += std::to_string(ids[i]);
    }
    if (FILE* f = std::fopen(path, "w")) {
        std::fprintf(f, "view_mode %d\n", app->view_mode == ViewMode::Table ? 1 : 0);
        std::fprintf(f, "table_all_boards %d\n", app->table_all_boards ? 1 : 0);
        std::fprintf(f, "inspector_visible %d\n", app->inspector_visible ? 1 : 0);
        std::fprintf(f, "compact_cards %d\n", app->compact_cards ? 1 : 0);
        std::fprintf(f, "collapsed_lanes %s\n", joined.c_str());
        std::fclose(f);
    }
}

void update_dynamic_window_icon(TodoGuiApp* app) {
    if (!app || !app->toplevel || !XtIsRealized(app->toplevel) || !app->controller || !app->controller->workspace()) {
        return;
    }
    const TaskUrgencyCounts wc = summarize_workspace_tasks(*app->controller->workspace(), current_local_date(app));
    const Pixmap prev = app->dynamic_icon.pixmap();
    if (app->dynamic_icon.update(XtDisplay(app->toplevel), XtWindow(app->toplevel),
                                 wc.total, wc.overdue, wc.today)) {
        const Pixmap cur = app->dynamic_icon.pixmap();
        if (cur != 0 && cur != prev) {
            XtVaSetValues(app->toplevel, XmNiconPixmap, cur, NULL);
        }
    }
}

TodoGuiApp* g_clipboard_owner_app = nullptr;

Boolean on_convert_selection(Widget w,
                             Atom* /*selection*/,
                             Atom* target,
                             Atom* type_return,
                             XtPointer* value_return,
                             unsigned long* length_return,
                             int* format_return) {
    if (!g_clipboard_owner_app || !w || !target) return False;
    Display* dpy = XtDisplay(w);
    const Atom xa_targets = XInternAtom(dpy, "TARGETS", False);
    const Atom xa_utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    const Atom xa_text = XInternAtom(dpy, "TEXT", False);

    if (*target == xa_targets) {
        auto* atoms = reinterpret_cast<Atom*>(XtMalloc(sizeof(Atom) * 4));
        atoms[0] = xa_targets;
        atoms[1] = xa_utf8;
        atoms[2] = XA_STRING;
        atoms[3] = xa_text;
        *type_return = XA_ATOM;
        *value_return = atoms;
        *length_return = 4;
        *format_return = 32;
        return True;
    }
    if (*target == xa_utf8 || *target == XA_STRING || *target == xa_text) {
        const std::string& s = g_clipboard_owner_app->clipboard_text;
        char* buf = static_cast<char*>(XtMalloc(s.size() + 1));
        std::memcpy(buf, s.data(), s.size());
        buf[s.size()] = '\0';
        *type_return = (*target == xa_utf8) ? xa_utf8 : XA_STRING;
        *value_return = buf;
        *length_return = static_cast<unsigned long>(s.size());
        *format_return = 8;
        return True;
    }
    return False;
}

void copy_text_to_clipboard(TodoGuiApp* app, const std::string& text, const char* label) {
    if (!app || !app->toplevel || !XtIsRealized(app->toplevel)) return;
    app->clipboard_text = text;
    g_clipboard_owner_app = app;
    Display* dpy = XtDisplay(app->toplevel);
    const Time ts = XtLastTimestampProcessed(dpy);
    const Atom xa_clipboard = XInternAtom(dpy, "CLIPBOARD", False);
    XtOwnSelection(app->toplevel, xa_clipboard, ts, on_convert_selection, nullptr, nullptr);
    XtOwnSelection(app->toplevel, XA_PRIMARY, ts, on_convert_selection, nullptr, nullptr);
    set_transient_status(app, std::string("Copied ") + label + " to clipboard.");
}

void show_message_dialog(TodoGuiApp* app, unsigned char dialog_type,
                         const char* title, const std::string& message) {
    Widget dlg = XmCreateMessageDialog(app->toplevel, const_cast<char*>("todoMsgDialog"), nullptr, 0);
    XmString xtitle = XmStringCreateLocalized(const_cast<char*>(title));
    XmString xmsg = XmStringCreateLtoR(const_cast<char*>(message.c_str()), XmFONTLIST_DEFAULT_TAG);
    XtVaSetValues(dlg,
                  XmNdialogType, dialog_type,
                  XmNdialogTitle, xtitle,
                  XmNmessageString, xmsg,
                  XmNdialogStyle, XmDIALOG_PRIMARY_APPLICATION_MODAL,
                  NULL);
    XmStringFree(xtitle);
    XmStringFree(xmsg);
    if (Widget cancel = XmMessageBoxGetChild(dlg, XmDIALOG_CANCEL_BUTTON)) XtUnmanageChild(cancel);
    if (Widget help = XmMessageBoxGetChild(dlg, XmDIALOG_HELP_BUTTON)) XtUnmanageChild(help);

    bool done = false;
    auto on_ok = [](Widget, XtPointer client, XtPointer) { *static_cast<bool*>(client) = true; };
    XtAddCallback(dlg, XmNokCallback, on_ok, &done);
    Atom wm_del = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(XtParent(dlg), wm_del, on_ok, &done);

    ++app->modal_depth;
    XtManageChild(dlg);
    while (!done && !app->shutting_down) {
        XEvent ev;
        XtAppNextEvent(app->app_ctx, &ev);
        XtDispatchEvent(&ev);
    }
    --app->modal_depth;
    XtDestroyWidget(XtParent(dlg));
}

bool show_confirm_dialog(TodoGuiApp* app, const char* title, const std::string& message,
                         const char* ok_label, bool default_cancel = true) {
    Widget dlg = XmCreateQuestionDialog(app->toplevel, const_cast<char*>("todoConfirmDialog"), nullptr, 0);
    XmString xtitle = XmStringCreateLocalized(const_cast<char*>(title));
    XmString xmsg = XmStringCreateLtoR(const_cast<char*>(message.c_str()), XmFONTLIST_DEFAULT_TAG);
    XmString xok = XmStringCreateLocalized(const_cast<char*>(ok_label));
    XmString xcancel = XmStringCreateLocalized(const_cast<char*>("Cancel"));
    XtVaSetValues(dlg,
                  XmNdialogTitle, xtitle,
                  XmNmessageString, xmsg,
                  XmNokLabelString, xok,
                  XmNcancelLabelString, xcancel,
                  XmNdefaultButtonType, default_cancel ? XmDIALOG_CANCEL_BUTTON : XmDIALOG_OK_BUTTON,
                  XmNdialogStyle, XmDIALOG_PRIMARY_APPLICATION_MODAL,
                  NULL);
    XmStringFree(xtitle);
    XmStringFree(xmsg);
    XmStringFree(xok);
    XmStringFree(xcancel);
    if (Widget help = XmMessageBoxGetChild(dlg, XmDIALOG_HELP_BUTTON)) XtUnmanageChild(help);

    int choice = 0;  // 0 = waiting, 1 = ok, -1 = cancel
    auto on_ok = [](Widget, XtPointer client, XtPointer) { *static_cast<int*>(client) = 1; };
    auto on_cancel = [](Widget, XtPointer client, XtPointer) { *static_cast<int*>(client) = -1; };
    XtAddCallback(dlg, XmNokCallback, on_ok, &choice);
    XtAddCallback(dlg, XmNcancelCallback, on_cancel, &choice);
    Atom wm_del = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(XtParent(dlg), wm_del, on_cancel, &choice);

    ++app->modal_depth;
    XtManageChild(dlg);
    while (choice == 0 && !app->shutting_down) {
        XEvent ev;
        XtAppNextEvent(app->app_ctx, &ev);
        XtDispatchEvent(&ev);
    }
    --app->modal_depth;
    XtDestroyWidget(XtParent(dlg));
    return choice == 1;
}

std::optional<std::string> show_text_prompt_dialog(TodoGuiApp* app,
                                                   const char* title,
                                                   const char* prompt,
                                                   const std::string& initial_value) {
    Widget shell = XtVaCreatePopupShell("todoPromptShell", xmDialogShellWidgetClass, app->toplevel,
                                        XmNtitle, title,
                                        XmNdeleteResponse, XmDO_NOTHING,
                                        NULL);
    Widget form = XtVaCreateWidget("todoPromptForm", xmFormWidgetClass, shell,
                                   XmNdialogStyle, XmDIALOG_PRIMARY_APPLICATION_MODAL,
                                   XmNmarginWidth, 12,
                                   XmNmarginHeight, 12,
                                   XmNfractionBase, 100,
                                   NULL);
    XmString xprompt = XmStringCreateLocalized(const_cast<char*>(prompt));
    Widget lbl = XtVaCreateManagedWidget("promptLabel", xmLabelGadgetClass, form,
                                         XmNlabelString, xprompt,
                                         XmNtopAttachment, XmATTACH_FORM,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         XmNalignment, XmALIGNMENT_BEGINNING,
                                         NULL);
    XmStringFree(xprompt);

    Widget field = XtVaCreateManagedWidget("promptField", xmTextFieldWidgetClass, form,
                                           XmNvalue, const_cast<char*>(initial_value.c_str()),
                                           XmNcolumns, 34,
                                           XmNtopAttachment, XmATTACH_WIDGET,
                                           XmNtopWidget, lbl,
                                           XmNtopOffset, 6,
                                           XmNleftAttachment, XmATTACH_FORM,
                                           XmNrightAttachment, XmATTACH_FORM,
                                           NULL);

    Widget sep = XtVaCreateManagedWidget("promptSep", xmSeparatorGadgetClass, form,
                                         XmNtopAttachment, XmATTACH_WIDGET,
                                         XmNtopWidget, field,
                                         XmNtopOffset, 10,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         NULL);

    XmString xok = XmStringCreateLocalized(const_cast<char*>("OK"));
    XmString xcancel = XmStringCreateLocalized(const_cast<char*>("Cancel"));
    Widget ok_btn = XtVaCreateManagedWidget("promptOk", xmPushButtonWidgetClass, form,
                                            XmNlabelString, xok,
                                            XmNshowAsDefault, 1,
                                            XmNmarginWidth, 12,
                                            XmNtopAttachment, XmATTACH_WIDGET,
                                            XmNtopWidget, sep,
                                            XmNtopOffset, 8,
                                            XmNbottomAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_POSITION,
                                            XmNrightPosition, 48,
                                            NULL);
    Widget cancel_btn = XtVaCreateManagedWidget("promptCancel", xmPushButtonWidgetClass, form,
                                                XmNlabelString, xcancel,
                                                XmNmarginWidth, 12,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, sep,
                                                XmNtopOffset, 8,
                                                XmNbottomAttachment, XmATTACH_FORM,
                                                XmNleftAttachment, XmATTACH_POSITION,
                                                XmNleftPosition, 52,
                                                NULL);
    XmStringFree(xok);
    XmStringFree(xcancel);

    XtVaSetValues(form, XmNdefaultButton, ok_btn, XmNcancelButton, cancel_btn, NULL);

    int choice = 0;
    auto on_ok = [](Widget, XtPointer client, XtPointer) { *static_cast<int*>(client) = 1; };
    auto on_cancel = [](Widget, XtPointer client, XtPointer) { *static_cast<int*>(client) = -1; };
    XtAddCallback(ok_btn, XmNactivateCallback, on_ok, &choice);
    XtAddCallback(field, XmNactivateCallback, on_ok, &choice);
    XtAddCallback(cancel_btn, XmNactivateCallback, on_cancel, &choice);
    Atom wm_del = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(shell, wm_del, on_cancel, &choice);

    ++app->modal_depth;
    XtManageChild(form);
    XmProcessTraversal(field, XmTRAVERSE_CURRENT);
    while (choice == 0 && !app->shutting_down) {
        XEvent ev;
        XtAppNextEvent(app->app_ctx, &ev);
        XtDispatchEvent(&ev);
    }
    --app->modal_depth;

    std::optional<std::string> result;
    if (choice == 1) {
        char* raw = XmTextFieldGetString(field);
        if (raw) {
            result = trim_copy(raw);
            XtFree(raw);
        }
    }
    XtDestroyWidget(shell);
    return result;
}

std::optional<int> show_choice_dialog(TodoGuiApp* app,
                                      const char* title,
                                      const char* prompt,
                                      const std::vector<std::string>& labels,
                                      int initial_index = 0) {
    if (labels.empty()) return std::nullopt;
    Widget shell = XtVaCreatePopupShell("todoChoiceShell", xmDialogShellWidgetClass, app->toplevel,
                                        XmNtitle, title,
                                        XmNdeleteResponse, XmDO_NOTHING,
                                        NULL);
    Widget form = XtVaCreateWidget("todoChoiceForm", xmFormWidgetClass, shell,
                                   XmNdialogStyle, XmDIALOG_PRIMARY_APPLICATION_MODAL,
                                   XmNmarginWidth, 12,
                                   XmNmarginHeight, 12,
                                   XmNfractionBase, 100,
                                   NULL);
    XmString xprompt = XmStringCreateLocalized(const_cast<char*>(prompt));
    Widget lbl = XtVaCreateManagedWidget("choiceLabel", xmLabelGadgetClass, form,
                                         XmNlabelString, xprompt,
                                         XmNtopAttachment, XmATTACH_FORM,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         XmNalignment, XmALIGNMENT_BEGINNING,
                                         NULL);
    XmStringFree(xprompt);

    Widget pulldown = XmCreatePulldownMenu(form, const_cast<char*>("choicePulldown"), nullptr, 0);
    int selected_index = std::clamp(initial_index, 0, static_cast<int>(labels.size()) - 1);
    Widget initial_btn = nullptr;
    struct ChoiceCtx {
        int* selected;
        int index;
    };
    std::vector<ChoiceCtx> ctxs(labels.size());
    for (std::size_t i = 0; i < labels.size(); ++i) {
        ctxs[i] = ChoiceCtx{&selected_index, static_cast<int>(i)};
        XmString xitem = XmStringCreateLocalized(const_cast<char*>(labels[i].c_str()));
        Widget btn = XtVaCreateManagedWidget("choiceItem", xmPushButtonGadgetClass, pulldown,
                                             XmNlabelString, xitem,
                                             NULL);
        XmStringFree(xitem);
        XtAddCallback(btn, XmNactivateCallback,
                      [](Widget, XtPointer client, XtPointer) {
                          auto* c = static_cast<ChoiceCtx*>(client);
                          *c->selected = c->index;
                      },
                      &ctxs[i]);
        if (static_cast<int>(i) == selected_index) initial_btn = btn;
    }
    Arg opt_args[4];
    int n = 0;
    XtSetArg(opt_args[n], XmNsubMenuId, pulldown); ++n;
    if (initial_btn) {
        XtSetArg(opt_args[n], XmNmenuHistory, initial_btn); ++n;
    }
    Widget opt = XmCreateOptionMenu(form, const_cast<char*>("choiceOption"), opt_args, n);
    XtVaSetValues(opt,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, lbl,
                  XmNtopOffset, 8,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(opt);

    Widget sep = XtVaCreateManagedWidget("choiceSep", xmSeparatorGadgetClass, form,
                                         XmNtopAttachment, XmATTACH_WIDGET,
                                         XmNtopWidget, opt,
                                         XmNtopOffset, 10,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         NULL);

    XmString xok = XmStringCreateLocalized(const_cast<char*>("OK"));
    XmString xcancel = XmStringCreateLocalized(const_cast<char*>("Cancel"));
    Widget ok_btn = XtVaCreateManagedWidget("choiceOk", xmPushButtonWidgetClass, form,
                                            XmNlabelString, xok,
                                            XmNshowAsDefault, 1,
                                            XmNmarginWidth, 12,
                                            XmNtopAttachment, XmATTACH_WIDGET,
                                            XmNtopWidget, sep,
                                            XmNtopOffset, 8,
                                            XmNbottomAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_POSITION,
                                            XmNrightPosition, 48,
                                            NULL);
    Widget cancel_btn = XtVaCreateManagedWidget("choiceCancel", xmPushButtonWidgetClass, form,
                                                XmNlabelString, xcancel,
                                                XmNmarginWidth, 12,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, sep,
                                                XmNtopOffset, 8,
                                                XmNbottomAttachment, XmATTACH_FORM,
                                                XmNleftAttachment, XmATTACH_POSITION,
                                                XmNleftPosition, 52,
                                                NULL);
    XmStringFree(xok);
    XmStringFree(xcancel);
    XtVaSetValues(form, XmNdefaultButton, ok_btn, XmNcancelButton, cancel_btn, NULL);

    int choice = 0;
    auto on_ok = [](Widget, XtPointer client, XtPointer) { *static_cast<int*>(client) = 1; };
    auto on_cancel = [](Widget, XtPointer client, XtPointer) { *static_cast<int*>(client) = -1; };
    XtAddCallback(ok_btn, XmNactivateCallback, on_ok, &choice);
    XtAddCallback(cancel_btn, XmNactivateCallback, on_cancel, &choice);
    Atom wm_del = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(shell, wm_del, on_cancel, &choice);

    ++app->modal_depth;
    XtManageChild(form);
    while (choice == 0 && !app->shutting_down) {
        XEvent ev;
        XtAppNextEvent(app->app_ctx, &ev);
        XtDispatchEvent(&ev);
    }
    --app->modal_depth;
    XtDestroyWidget(shell);
    if (choice == 1) return selected_index;
    return std::nullopt;
}

void on_status_timer(XtPointer client, XtIntervalId*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app || app->shutting_down) return;
    app->status_timer = 0;
    app->status_override.clear();
    update_detail_and_status(app);
}

void clear_transient_status(TodoGuiApp* app) {
    if (!app) return;
    if (app->status_timer) {
        XtRemoveTimeOut(app->status_timer);
        app->status_timer = 0;
    }
    app->status_override.clear();
}

void set_transient_status(TodoGuiApp* app, std::string msg, unsigned long timeout_ms) {
    if (!app) return;
    if (app->status_timer) {
        XtRemoveTimeOut(app->status_timer);
        app->status_timer = 0;
    }
    app->status_override = std::move(msg);
    update_detail_and_status(app);
    if (timeout_ms > 0 && app->app_ctx && !app->shutting_down) {
        app->status_timer = XtAppAddTimeOut(app->app_ctx, timeout_ms, on_status_timer, app);
    }
}

void push_undo_snapshot(TodoGuiApp* app, const TodoWorkspace& before) {
    if (!app) return;
    app->undo_stack.push_back(before);
    if (app->undo_stack.size() > kMaxUndoEntries) {
        app->undo_stack.erase(app->undo_stack.begin());
    }
    app->redo_stack.clear();
}

void clear_undo_history(TodoGuiApp* app) {
    if (!app) return;
    app->undo_stack.clear();
    app->redo_stack.clear();
}

int get_scrollbar_value(Widget sb) {
    if (!sb) return 0;
    int val = 0;
    XtVaGetValues(sb, XmNvalue, &val, NULL);
    return val;
}

bool set_scrollbar_value(Widget sb, int target) {
    if (!sb) return false;
    int min_v = 0, max_v = 0, slider = 0, inc = 0, page = 0, cur = 0;
    XtVaGetValues(sb,
                  XmNminimum, &min_v,
                  XmNmaximum, &max_v,
                  XmNsliderSize, &slider,
                  XmNincrement, &inc,
                  XmNpageIncrement, &page,
                  XmNvalue, &cur,
                  NULL);
    const int max_val = std::max(min_v, max_v - slider);
    const int clamped = std::clamp(target, min_v, max_val);
    if (clamped == cur) return false;
    XmScrollBarSetValues(sb, clamped, slider, inc, page, True);
    return true;
}

bool scroll_scrollbar_by(Widget sb, int delta) {
    if (!sb || delta == 0) return false;
    return set_scrollbar_value(sb, get_scrollbar_value(sb) + delta);
}

void save_current_board_view_state(TodoGuiApp* app) {
    if (!app) return;
    const BoardId owner_id = (app->lane_views_board_id.value != 0)
                                 ? app->lane_views_board_id
                                 : app->active_board_id;
    if (owner_id.value == 0) return;
    BoardViewState& st = app->board_states[owner_id.value];
    if (app->kanban_scroll) {
        Widget hsb = nullptr;
        XtVaGetValues(app->kanban_scroll, XmNhorizontalScrollBar, &hsb, NULL);
        if (hsb) st.h_scroll = get_scrollbar_value(hsb);
    }
    for (const auto& lv : app->lane_views) {
        if (lv.cards_scroll) {
            Widget vsb = nullptr;
            XtVaGetValues(lv.cards_scroll, XmNverticalScrollBar, &vsb, NULL);
            if (vsb) st.lane_v_scroll[lv.lane_id.value] = get_scrollbar_value(vsb);
        }
    }
    if (owner_id == app->active_board_id) {
        st.last_selected_task = app->selected_task_id;
        st.last_selected_lane = app->selected_lane_id;
    }
}

void apply_saved_board_scroll(TodoGuiApp* app) {
    if (!app || app->active_board_id.value == 0) return;
    const auto it = app->board_states.find(app->active_board_id.value);
    if (it == app->board_states.end()) return;
    const BoardViewState& st = it->second;
    if (app->kanban_scroll) {
        Widget hsb = nullptr;
        XtVaGetValues(app->kanban_scroll, XmNhorizontalScrollBar, &hsb, NULL);
        if (hsb) (void)set_scrollbar_value(hsb, st.h_scroll);
    }
    for (const auto& lv : app->lane_views) {
        if (!lv.cards_scroll) continue;
        const auto lit = st.lane_v_scroll.find(lv.lane_id.value);
        if (lit == st.lane_v_scroll.end()) continue;
        Widget vsb = nullptr;
        XtVaGetValues(lv.cards_scroll, XmNverticalScrollBar, &vsb, NULL);
        if (vsb) (void)set_scrollbar_value(vsb, lit->second);
    }
}

void on_scroll_restore_timer(XtPointer client, XtIntervalId*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app || app->shutting_down) return;
    app->scroll_restore_timer = 0;
    apply_saved_board_scroll(app);
}

void handle_controller_error(TodoGuiApp* app, const ControllerError& err, const char* action_name) {
    if (err.code == ControllerErrorCode::Conflict) {
        (void)app->controller->reload_if_changed();
        clear_undo_history(app);
        set_transient_status(app, "Workspace changed externally (e.g. ck-todo); reloaded latest version.");
        rebuild_all_views(app);
        show_message_dialog(app, XmDIALOG_WARNING, "Workspace Updated Externally",
                            std::string(action_name) + " could not be saved because todo.json was modified "
                            "by another process (such as ck-todo).\n\nThe latest workspace has been reloaded.");
        return;
    }
    set_transient_status(app, std::string(action_name) + " failed: " + err.diagnostic);
    show_message_dialog(app, XmDIALOG_ERROR, action_name, err.diagnostic);
}

// --- Drag and drop (fluent pane-to-pane & intra-lane reordering) -------------

void on_drop_flash_timer(XtPointer client, XtIntervalId*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app) return;
    app->drop_flash_timer = 0;
    app->drop_flash_task_id = std::nullopt;
    if (!app->shutting_down) {
        update_kanban_selection_visuals(app);
    }
}

void update_kanban_selection_visuals(TodoGuiApp* app) {
    if (!app) return;
    Pixel sel_px = alloc_named_color(app->toplevel, "#3568c8", get_widget_fg(app->toplevel));
    Pixel active_lane_px = alloc_named_color(app->toplevel, "#5d82b8", sel_px);
    Pixel flash_px = alloc_named_color(app->toplevel, "#2b7a3d", sel_px);
    Pixel dim_border_px = alloc_named_color(app->toplevel, "#747a84", get_widget_fg(app->toplevel));
    Pixel dim_bg_px = alloc_named_color(app->toplevel, "#aeb2b8", get_widget_bg(app->toplevel));
    for (auto& lv : app->lane_views) {
        const bool lane_active = app->selected_lane_id && *app->selected_lane_id == lv.lane_id;
        if (lv.frame && !app->drag.dragging) {
            XtVaSetValues(lv.frame,
                          XmNborderColor, lane_active ? active_lane_px : lv.normal_border_pixel,
                          NULL);
        }
        for (auto& cv : lv.cards) {
            if (!cv.frame) continue;
            const bool is_dragged = app->drag.dragging && (app->drag.task_id == cv.task_id);
            const bool is_flashed = app->drop_flash_task_id && (*app->drop_flash_task_id == cv.task_id);
            const bool sel = app->selected_task_id && *app->selected_task_id == cv.task_id;
            const Pixel bg = is_dragged ? dim_bg_px : cv.normal_bg;
            if (is_dragged) {
                XtVaSetValues(cv.frame,
                              XmNshadowType, XmSHADOW_ETCHED_IN,
                              XmNborderColor, dim_border_px,
                              XmNbackground, bg,
                              NULL);
            } else if (is_flashed) {
                XtVaSetValues(cv.frame,
                              XmNshadowType, XmSHADOW_OUT,
                              XmNborderColor, flash_px,
                              XmNbackground, bg,
                              NULL);
            } else {
                XtVaSetValues(cv.frame,
                              XmNshadowType, sel ? XmSHADOW_IN : XmSHADOW_OUT,
                              XmNborderColor, sel ? sel_px : lv.normal_border_pixel,
                              XmNbackground, bg,
                              NULL);
            }
            if (cv.form) XtVaSetValues(cv.form, XmNbackground, bg, NULL);
            if (cv.title_w) XtVaSetValues(cv.title_w, XmNbackground, bg, NULL);
            if (cv.meta_w) XtVaSetValues(cv.meta_w, XmNbackground, bg, NULL);
        }
    }
}

void clear_lane_drop_highlight(TodoGuiApp* app) {
    Pixel active_lane_px = alloc_named_color(app->toplevel, "#5d82b8", get_widget_fg(app->toplevel));
    for (auto& lv : app->lane_views) {
        if (lv.frame) {
            const bool lane_active = app->selected_lane_id && *app->selected_lane_id == lv.lane_id;
            XtVaSetValues(lv.frame,
                          XmNborderColor, lane_active ? active_lane_px : lv.normal_border_pixel,
                          NULL);
        }
    }
    if (app->drag.drop_indicator_shell) {
        XtPopdown(app->drag.drop_indicator_shell);
    }
}

void end_drag_visuals(TodoGuiApp* app) {
    if (app->drag.autoscroll_timer) {
        XtRemoveTimeOut(app->drag.autoscroll_timer);
        app->drag.autoscroll_timer = 0;
    }
    clear_lane_drop_highlight(app);
    if (app->drag.kbd_grabbed && app->drag.source_widget) {
        XtUngrabKeyboard(app->drag.source_widget, CurrentTime);
    }
    app->drag.kbd_grabbed = false;
    app->drag.source_widget = nullptr;
    if (app->drag.ghost_shell) {
        XtDestroyWidget(app->drag.ghost_shell);
        app->drag.ghost_shell = nullptr;
    }
    if (app->drag.drop_indicator_shell) {
        XtDestroyWidget(app->drag.drop_indicator_shell);
        app->drag.drop_indicator_shell = nullptr;
    }
    if (app->toplevel && XtIsRealized(app->toplevel)) {
        XUndefineCursor(XtDisplay(app->toplevel), XtWindow(app->toplevel));
    }
    app->drag.dragging = false;
    app->drag.button_down = false;
    app->drag.hovered_lane_id = std::nullopt;
    app->drag.drop_before_task_id = std::nullopt;
    update_kanban_selection_visuals(app);
}

void show_drop_indicator(TodoGuiApp* app, int root_x, int root_y, Dimension width) {
    if (width < 20) width = 20;
    if (!app->drag.drop_indicator_shell) {
        Pixel hi = alloc_named_color(app->toplevel, "#3568c8", get_widget_fg(app->toplevel));
        Widget shell = XtVaCreatePopupShell("dropIndicatorShell", overrideShellWidgetClass, app->toplevel,
                                            XmNx, static_cast<Position>(root_x),
                                            XmNy, static_cast<Position>(root_y),
                                            XmNwidth, width,
                                            XmNheight, 4,
                                            XmNbackground, hi,
                                            XmNborderWidth, 0,
                                            NULL);
        XtVaCreateManagedWidget("dropIndicatorBar", xmFormWidgetClass, shell,
                                XmNwidth, width,
                                XmNheight, 4,
                                XmNbackground, hi,
                                NULL);
        app->drag.drop_indicator_shell = shell;
    } else {
        XtVaSetValues(app->drag.drop_indicator_shell,
                      XmNx, static_cast<Position>(root_x),
                      XmNy, static_cast<Position>(root_y),
                      XmNwidth, width,
                      XmNheight, 4,
                      NULL);
    }
    XtPopup(app->drag.drop_indicator_shell, XtGrabNone);
    if (XtIsRealized(app->drag.drop_indicator_shell)) {
        XRaiseWindow(XtDisplay(app->drag.drop_indicator_shell), XtWindow(app->drag.drop_indicator_shell));
    }
}

void create_drag_ghost(TodoGuiApp* app, TaskId task_id, int root_x, int root_y) {
    if (app->drag.ghost_shell) {
        XtDestroyWidget(app->drag.ghost_shell);
        app->drag.ghost_shell = nullptr;
    }
    const Task* task = app->controller->workspace()->find_task(task_id);
    if (!task) return;

    Widget shell = XtVaCreatePopupShell("dragGhostShell", overrideShellWidgetClass, app->toplevel,
                                        XmNx, static_cast<Position>(root_x + 14),
                                        XmNy, static_cast<Position>(root_y + 10),
                                        XmNallowShellResize, True,
                                        XmNborderWidth, 2,
                                        NULL);
    Pixel border_px = alloc_named_color(app->toplevel, "#3568c8", get_widget_fg(app->toplevel));
    if (task->color) {
        if (const ColorSpec* spec = find_color_spec(*task->color)) {
            border_px = alloc_named_color(app->toplevel, spec->hex_rgb, border_px);
        }
    }
    XtVaSetValues(shell, XmNborderColor, border_px, NULL);

    Widget frame = XtVaCreateManagedWidget("dragGhostFrame", xmFrameWidgetClass, shell,
                                           XmNshadowType, XmSHADOW_OUT,
                                           XmNshadowThickness, 2,
                                           NULL);
    const char* pfx = priority_card_prefix(task->priority);
    std::string text = (pfx[0] ? (std::string(pfx) + " ") : std::string()) + truncate_line(task->title, 34);
    XmString xms = XmStringCreateLocalized(const_cast<char*>(text.c_str()));
    XtVaCreateManagedWidget("dragGhostLabel", xmLabelGadgetClass, frame,
                            XmNlabelString, xms,
                            XmNmarginWidth, 8,
                            XmNmarginHeight, 5,
                            NULL);
    XmStringFree(xms);
    XtPopup(shell, XtGrabNone);
    app->drag.ghost_shell = shell;
}

void update_drag_target(TodoGuiApp* app, int root_x, int root_y, bool force_indicator_refresh = false) {
    app->drag.last_root_x = root_x;
    app->drag.last_root_y = root_y;

    if (app->drag.ghost_shell) {
        XtVaSetValues(app->drag.ghost_shell,
                      XmNx, static_cast<Position>(root_x + 14),
                      XmNy, static_cast<Position>(root_y + 10),
                      NULL);
    }

    // Clip hit-testing to the visible kanban viewport so dragging over the
    // toolbar, status bar, or outside the scrolled window never drops onto a
    // clipped/off-screen lane.
    bool in_viewport = true;
    int clip_x0 = -100000, clip_y0 = -100000, clip_x1 = 100000, clip_y1 = 100000;
    if (app->kanban_scroll && XtIsRealized(app->kanban_scroll)) {
        Widget clip = nullptr;
        XtVaGetValues(app->kanban_scroll, XmNclipWindow, &clip, NULL);
        Widget vp = (clip && XtIsRealized(clip)) ? clip : app->kanban_scroll;
        Position vx = 0, vy = 0;
        Dimension vw = 0, vh = 0;
        XtTranslateCoords(vp, 0, 0, &vx, &vy);
        XtVaGetValues(vp, XmNwidth, &vw, XmNheight, &vh, NULL);
        clip_x0 = static_cast<int>(vx);
        clip_y0 = static_cast<int>(vy);
        clip_x1 = clip_x0 + static_cast<int>(vw);
        clip_y1 = clip_y0 + static_cast<int>(vh);
        in_viewport = (root_x >= clip_x0 && root_x <= clip_x1 &&
                       root_y >= clip_y0 && root_y <= clip_y1);
    }

    std::optional<LaneId> hit_lane;
    const LaneColumnView* hit_view = nullptr;
    if (in_viewport) {
        for (const auto& lv : app->lane_views) {
            if (!lv.frame || !XtIsRealized(lv.frame)) continue;
            Position lx = 0, ly = 0;
            Dimension lw = 0, lh = 0;
            XtTranslateCoords(lv.frame, 0, 0, &lx, &ly);
            XtVaGetValues(lv.frame, XmNwidth, &lw, XmNheight, &lh, NULL);
            const int x0 = std::max(static_cast<int>(lx), clip_x0);
            const int y0 = std::max(static_cast<int>(ly), clip_y0);
            const int x1 = std::min(static_cast<int>(lx) + static_cast<int>(lw), clip_x1);
            const int y1 = std::min(static_cast<int>(ly) + static_cast<int>(lh), clip_y1);
            if (root_x >= x0 && root_x <= x1 && root_y >= y0 && root_y <= y1) {
                hit_lane = lv.lane_id;
                hit_view = &lv;
                break;
            }
        }
    }

    std::optional<TaskId> drop_before;
    std::optional<int> indicator_y;
    int indicator_x = 0;
    Dimension indicator_w = 0;
    if (hit_lane && hit_view) {
        int lane_clip_y0 = clip_y0;
        int lane_clip_y1 = clip_y1;
        if (hit_view->cards_scroll && XtIsRealized(hit_view->cards_scroll)) {
            Widget lclip = nullptr;
            XtVaGetValues(hit_view->cards_scroll, XmNclipWindow, &lclip, NULL);
            Widget lvp = (lclip && XtIsRealized(lclip)) ? lclip : hit_view->cards_scroll;
            Position lvy = 0, lvx = 0;
            Dimension lvh = 0;
            XtTranslateCoords(lvp, 0, 0, &lvx, &lvy);
            XtVaGetValues(lvp, XmNheight, &lvh, NULL);
            lane_clip_y0 = std::max(lane_clip_y0, static_cast<int>(lvy));
            lane_clip_y1 = std::min(lane_clip_y1, static_cast<int>(lvy) + static_cast<int>(lvh));
        }

        const Lane* target_lane = app->controller->workspace()->find_lane(*hit_lane);
        if (target_lane && target_lane->sort == SortMode::Manual) {
            std::vector<DropCardBox> boxes;
            boxes.reserve(hit_view->cards.size());
            for (const auto& cv : hit_view->cards) {
                if (!cv.frame || !XtIsRealized(cv.frame)) continue;
                Position cx = 0, cy = 0;
                Dimension ch = 0;
                XtTranslateCoords(cv.frame, 0, 0, &cx, &cy);
                XtVaGetValues(cv.frame, XmNheight, &ch, NULL);
                boxes.push_back(DropCardBox{cv.task_id, static_cast<int>(cy), static_cast<int>(ch)});
            }
            drop_before = compute_manual_drop_before(boxes, app->drag.task_id, root_y);

            if (hit_view->frame && XtIsRealized(hit_view->frame)) {
                Position lx = 0, ly = 0;
                Dimension lw = 0;
                XtTranslateCoords(hit_view->frame, 0, 0, &lx, &ly);
                XtVaGetValues(hit_view->frame, XmNwidth, &lw, NULL);
                indicator_x = static_cast<int>(lx) + 10;
                indicator_w = (lw > 20) ? static_cast<Dimension>(lw - 20) : lw;
                if (drop_before) {
                    for (const auto& b : boxes) {
                        if (b.task_id == *drop_before) {
                            indicator_y = b.y_top - 3;
                            break;
                        }
                    }
                } else if (!boxes.empty()) {
                    indicator_y = boxes.back().y_top + boxes.back().height + 2;
                } else if (hit_view->list_rc && XtIsRealized(hit_view->list_rc)) {
                    Position rx = 0, ry = 0;
                    XtTranslateCoords(hit_view->list_rc, 0, 0, &rx, &ry);
                    indicator_y = static_cast<int>(ry) + 4;
                }
                if (indicator_y && (*indicator_y < lane_clip_y0 || *indicator_y > lane_clip_y1)) {
                    indicator_y = std::nullopt;
                }
            }
        }
    }

    if (force_indicator_refresh || hit_lane != app->drag.hovered_lane_id || drop_before != app->drag.drop_before_task_id) {
        clear_lane_drop_highlight(app);
        app->drag.hovered_lane_id = hit_lane;
        app->drag.drop_before_task_id = drop_before;
        if (hit_lane) {
            Pixel hi = alloc_named_color(app->toplevel, "#3568c8", get_widget_fg(app->toplevel));
            for (auto& lv : app->lane_views) {
                if (lv.lane_id == *hit_lane && lv.frame) {
                    XtVaSetValues(lv.frame, XmNborderColor, hi, NULL);
                }
            }
            if (indicator_y) {
                show_drop_indicator(app, indicator_x, *indicator_y, indicator_w);
            }
            const Lane* lane = app->controller->workspace()->find_lane(*hit_lane);
            const Task* dragged = app->controller->workspace()->find_task(app->drag.task_id);
            if (lane && dragged) {
                std::string msg = "Drop \"" + truncate_line(dragged->title, 28) + "\" -> " + lane->title;
                if (drop_before) {
                    if (const Task* before_t = app->controller->workspace()->find_task(*drop_before)) {
                        msg += " (before \"" + truncate_line(before_t->title, 22) + "\")";
                    }
                } else if (lane->sort != SortMode::Manual) {
                    msg += " (sorted by " + std::string(sort_mode_label(lane->sort)) + ")";
                }
                clear_transient_status(app);
                app->status_override = msg;
                update_detail_and_status(app);
            }
        } else {
            clear_transient_status(app);
            app->status_override = "Drag over a lane pane to move task (Esc or right-click to cancel)";
            update_detail_and_status(app);
        }
    }
}

void on_drag_autoscroll_timer(XtPointer client, XtIntervalId*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app || app->shutting_down || !app->drag.dragging) {
        if (app) app->drag.autoscroll_timer = 0;
        return;
    }
    app->drag.autoscroll_timer = 0;

    bool scrolled = false;
    const int rx = app->drag.last_root_x;
    const int ry = app->drag.last_root_y;

    // Horizontal edge auto-scroll of kanban_scroll
    if (app->kanban_scroll && XtIsRealized(app->kanban_scroll)) {
        Widget clip = nullptr;
        Widget hsb = nullptr;
        XtVaGetValues(app->kanban_scroll, XmNclipWindow, &clip, XmNhorizontalScrollBar, &hsb, NULL);
        Widget vp = (clip && XtIsRealized(clip)) ? clip : app->kanban_scroll;
        if (hsb && XtIsManaged(hsb)) {
            Position vx = 0, vy = 0;
            Dimension vw = 0, vh = 0;
            XtTranslateCoords(vp, 0, 0, &vx, &vy);
            XtVaGetValues(vp, XmNwidth, &vw, XmNheight, &vh, NULL);
            if (ry >= static_cast<int>(vy) && ry <= static_cast<int>(vy) + static_cast<int>(vh)) {
                constexpr int kEdgeX = 40;
                if (rx >= static_cast<int>(vx) && rx < static_cast<int>(vx) + kEdgeX) {
                    scrolled = scroll_scrollbar_by(hsb, -24) || scrolled;
                } else if (rx <= static_cast<int>(vx) + static_cast<int>(vw) &&
                           rx > static_cast<int>(vx) + static_cast<int>(vw) - kEdgeX) {
                    scrolled = scroll_scrollbar_by(hsb, 24) || scrolled;
                }
            }
        }
    }

    // Vertical edge auto-scroll of hovered lane's cards_scroll
    if (app->drag.hovered_lane_id) {
        for (const auto& lv : app->lane_views) {
            if (lv.lane_id != *app->drag.hovered_lane_id || !lv.cards_scroll || !XtIsRealized(lv.cards_scroll)) {
                continue;
            }
            Widget lclip = nullptr;
            Widget vsb = nullptr;
            XtVaGetValues(lv.cards_scroll, XmNclipWindow, &lclip, XmNverticalScrollBar, &vsb, NULL);
            Widget lvp = (lclip && XtIsRealized(lclip)) ? lclip : lv.cards_scroll;
            if (vsb && XtIsManaged(vsb)) {
                Position lvx = 0, lvy = 0;
                Dimension lvw = 0, lvh = 0;
                XtTranslateCoords(lvp, 0, 0, &lvx, &lvy);
                XtVaGetValues(lvp, XmNwidth, &lvw, XmNheight, &lvh, NULL);
                constexpr int kEdgeY = 32;
                if (rx >= static_cast<int>(lvx) && rx <= static_cast<int>(lvx) + static_cast<int>(lvw)) {
                    if (ry >= static_cast<int>(lvy) && ry < static_cast<int>(lvy) + kEdgeY) {
                        scrolled = scroll_scrollbar_by(vsb, -20) || scrolled;
                    } else if (ry <= static_cast<int>(lvy) + static_cast<int>(lvh) &&
                               ry > static_cast<int>(lvy) + static_cast<int>(lvh) - kEdgeY) {
                        scrolled = scroll_scrollbar_by(vsb, 20) || scrolled;
                    }
                }
            }
            break;
        }
    }

    if (scrolled) {
        update_drag_target(app, rx, ry, true);
    }
    if (app->drag.dragging && !app->shutting_down) {
        app->drag.autoscroll_timer = XtAppAddTimeOut(app->app_ctx, kDragAutoScrollMs, on_drag_autoscroll_timer, app);
    }
}

void commit_drag_drop(TodoGuiApp* app) {
    const TaskId tid = app->drag.task_id;
    const auto target_lane = app->drag.hovered_lane_id;
    const auto drop_before = app->drag.drop_before_task_id;
    end_drag_visuals(app);

    if (!target_lane) {
        clear_transient_status(app);
        update_detail_and_status(app);
        return;
    }

    const TodoWorkspace before = *app->controller->workspace();
    const auto begun = app->controller->begin_task_move(tid);
    if (!begun) {
        handle_controller_error(app, begun.error, "Move Task");
        return;
    }
    const auto staged = app->controller->stage_task_move(*begun.value, *target_lane, drop_before);
    if (!staged) {
        handle_controller_error(app, staged.error, "Move Task");
        return;
    }
    const auto committed = app->controller->commit_task_move(*staged.value);
    if (!committed) {
        handle_controller_error(app, committed.error, "Move Task");
        return;
    }
    app->selected_task_id = tid;
    app->selected_lane_id = *target_lane;
    if (committed.value->changed) {
        push_undo_snapshot(app, before);
        const Lane* lane = app->controller->workspace()->find_lane(*target_lane);
        set_transient_status(app, "Moved task #" + std::to_string(tid.value) +
                                  (lane ? (" to " + lane->title) : ""));
        if (app->drop_flash_timer) {
            XtRemoveTimeOut(app->drop_flash_timer);
            app->drop_flash_timer = 0;
        }
        app->drop_flash_task_id = tid;
        if (app->app_ctx && !app->shutting_down) {
            app->drop_flash_timer = XtAppAddTimeOut(app->app_ctx, kDropFlashMs, on_drop_flash_timer, app);
        }
    } else {
        clear_transient_status(app);
    }
    rebuild_all_views(app);
}

struct CardEventCtx {
    TodoGuiApp* app = nullptr;
    TaskId task_id{};
    LaneId lane_id{};
};

void scroll_lane_wheel(TodoGuiApp* app, LaneId lane_id, unsigned int button) {
    if (!app) return;
    const int delta = (button == Button4) ? -42 : (button == Button5 ? 42 : 0);
    if (delta == 0) return;
    for (const auto& lv : app->lane_views) {
        if (lv.lane_id == lane_id && lv.cards_scroll) {
            Widget vsb = nullptr;
            XtVaGetValues(lv.cards_scroll, XmNverticalScrollBar, &vsb, NULL);
            if (vsb && XtIsManaged(vsb)) {
                (void)scroll_scrollbar_by(vsb, delta);
            }
            break;
        }
    }
}

void on_card_pointer_event(Widget w, XtPointer client, XEvent* event, Boolean*) {
    auto* ctx = static_cast<CardEventCtx*>(client);
    TodoGuiApp* app = ctx->app;
    if (!app || app->modal_depth > 0) return;

    if (event->type == KeyPress && app->drag.dragging) {
        const KeySym sym = XLookupKeysym(&event->xkey, 0);
        if (sym == XK_Escape) {
            end_drag_visuals(app);
            set_transient_status(app, "Drag cancelled.");
        }
        return;
    }

    if (event->type == ButtonPress && (event->xbutton.button == Button4 || event->xbutton.button == Button5)) {
        scroll_lane_wheel(app, ctx->lane_id, event->xbutton.button);
        return;
    }

    if (event->type == ButtonPress && event->xbutton.button == Button3) {
        if (app->drag.dragging) {
            end_drag_visuals(app);
            set_transient_status(app, "Drag cancelled.");
            return;
        }
        app->selected_task_id = ctx->task_id;
        app->selected_lane_id = ctx->lane_id;
        update_kanban_selection_visuals(app);
        update_action_sensitivity(app);
        update_detail_and_status(app);
        show_task_context_menu(app, ctx->task_id, &event->xbutton);
        return;
    }

    if (event->type == ButtonPress && event->xbutton.button == Button1) {
        Widget fw = XmGetFocusWidget(app->toplevel);
        if (fw && (XmIsTextField(fw) || XmIsText(fw)) && app->kanban_scroll) {
            XmProcessTraversal(app->kanban_scroll, XmTRAVERSE_CURRENT);
        }
        const bool is_double = app->last_click_task_id &&
                               *app->last_click_task_id == ctx->task_id &&
                               (event->xbutton.time - app->last_click_time) <= kDoubleClickMs;
        app->last_click_task_id = ctx->task_id;
        app->last_click_time = event->xbutton.time;

        const bool selection_changed = !app->selected_task_id || *app->selected_task_id != ctx->task_id ||
                                       !app->selected_lane_id || *app->selected_lane_id != ctx->lane_id;
        app->selected_task_id = ctx->task_id;
        app->selected_lane_id = ctx->lane_id;

        if (is_double) {
            app->drag.button_down = false;
            show_task_dialog(app, ctx->task_id, ctx->lane_id);
            return;
        }

        app->drag.button_down = true;
        app->drag.dragging = false;
        app->drag.source_widget = w;
        app->drag.task_id = ctx->task_id;
        app->drag.source_lane_id = ctx->lane_id;
        app->drag.press_root_x = event->xbutton.x_root;
        app->drag.press_root_y = event->xbutton.y_root;
        app->drag.last_root_x = event->xbutton.x_root;
        app->drag.last_root_y = event->xbutton.y_root;

        if (selection_changed) {
            update_kanban_selection_visuals(app);
            update_action_sensitivity(app);
            update_detail_and_status(app);
        }
    } else if (event->type == MotionNotify && app->drag.button_down) {
        const int dx = event->xmotion.x_root - app->drag.press_root_x;
        const int dy = event->xmotion.y_root - app->drag.press_root_y;
        if (!app->drag.dragging && (dx * dx + dy * dy >= kDragThresholdPx * kDragThresholdPx)) {
            app->drag.dragging = true;
            if (app->drag.drag_cursor == 0) {
                app->drag.drag_cursor = XCreateFontCursor(XtDisplay(app->toplevel), XC_fleur);
            }
            if (XtIsRealized(app->toplevel)) {
                XDefineCursor(XtDisplay(app->toplevel), XtWindow(app->toplevel), app->drag.drag_cursor);
            }
            if (w && XtIsRealized(w)) {
                if (XtGrabKeyboard(w, False, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess) {
                    app->drag.kbd_grabbed = true;
                    app->drag.source_widget = w;
                }
            }
            create_drag_ghost(app, app->drag.task_id, event->xmotion.x_root, event->xmotion.y_root);
            update_kanban_selection_visuals(app);
            if (!app->drag.autoscroll_timer && app->app_ctx) {
                app->drag.autoscroll_timer = XtAppAddTimeOut(app->app_ctx, kDragAutoScrollMs,
                                                             on_drag_autoscroll_timer, app);
            }
        }
        if (app->drag.dragging) {
            update_drag_target(app, event->xmotion.x_root, event->xmotion.y_root);
        }
    } else if (event->type == ButtonRelease && event->xbutton.button == Button1) {
        if (app->drag.dragging) {
            commit_drag_drop(app);
        } else {
            app->drag.button_down = false;
            app->drag.source_widget = nullptr;
        }
    }
}

void attach_card_drag_handlers(Widget w, CardEventCtx* ctx) {
    XtAddEventHandler(w, ButtonPressMask | ButtonReleaseMask | Button1MotionMask | KeyPressMask,
                      False, on_card_pointer_event, ctx);
}

// --- Task Editor Dialog ------------------------------------------------------

void show_task_dialog(TodoGuiApp* app, std::optional<TaskId> edit_task_id, std::optional<LaneId> default_lane_id) {
    const TodoWorkspace* ws = app->controller->workspace();
    if (!ws) return;
    const Task* existing = edit_task_id ? ws->find_task(*edit_task_id) : nullptr;
    const bool is_edit = (existing != nullptr);
    const std::optional<TaskId> edited_task_id = is_edit ? std::optional<TaskId>(existing->id) : std::nullopt;

    const Board* board = active_board(app);
    if (is_edit) {
        if (const auto lid = ws->lane_of(existing->id)) {
            if (const auto bid = ws->board_of(*lid)) {
                if (const Board* owner = ws->find_board(*bid)) board = owner;
            }
        }
    }
    if (!board || board->lanes.empty()) return;

    LaneId chosen_lane = board->lanes.front().id;
    if (is_edit) {
        if (const auto lid = app->controller->workspace()->lane_of(existing->id)) chosen_lane = *lid;
    } else if (default_lane_id) {
        chosen_lane = *default_lane_id;
    } else if (app->selected_lane_id) {
        chosen_lane = *app->selected_lane_id;
    }

    Widget shell = XtVaCreatePopupShell("taskEditShell", xmDialogShellWidgetClass, app->toplevel,
                                        XmNtitle, is_edit ? "Edit Task" : "New Task",
                                        XmNdeleteResponse, XmDO_NOTHING,
                                        NULL);
    Widget form = XtVaCreateWidget("taskEditForm", xmFormWidgetClass, shell,
                                   XmNdialogStyle, XmDIALOG_PRIMARY_APPLICATION_MODAL,
                                   XmNautoUnmanage, False,
                                   XmNmarginWidth, 12,
                                   XmNmarginHeight, 12,
                                   XmNfractionBase, 100,
                                   NULL);

    auto make_lbl = [&](const char* name, const char* text, Widget top_w) {
        XmString x = XmStringCreateLocalized(const_cast<char*>(text));
        Widget l = XtVaCreateManagedWidget(name, xmLabelGadgetClass, form,
                                           XmNlabelString, x,
                                           XmNalignment, XmALIGNMENT_BEGINNING,
                                           XmNleftAttachment, XmATTACH_FORM,
                                           XmNtopAttachment, top_w ? XmATTACH_WIDGET : XmATTACH_FORM,
                                           XmNtopWidget, top_w,
                                           XmNtopOffset, top_w ? 8 : 0,
                                           NULL);
        XmStringFree(x);
        return l;
    };

    Widget title_lbl = make_lbl("lblTitle", "Title:", nullptr);
    Widget title_field = XtVaCreateManagedWidget("fieldTitle", xmTextFieldWidgetClass, form,
                                                 XmNcolumns, 44,
                                                 XmNvalue, const_cast<char*>(is_edit ? existing->title.c_str() : ""),
                                                 XmNtopAttachment, XmATTACH_WIDGET,
                                                 XmNtopWidget, title_lbl,
                                                 XmNtopOffset, 2,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 NULL);

    // Row for Lane + Priority + Color
    Widget meta_row = XtVaCreateManagedWidget("taskMetaRow", xmRowColumnWidgetClass, form,
                                              XmNorientation, XmHORIZONTAL,
                                              XmNpacking, XmPACK_TIGHT,
                                              XmNspacing, 10,
                                              XmNtopAttachment, XmATTACH_WIDGET,
                                              XmNtopWidget, title_field,
                                              XmNtopOffset, 8,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              NULL);

    // Lane selector
    Widget lane_pd = XmCreatePulldownMenu(meta_row, const_cast<char*>("laneOptPd"), nullptr, 0);
    Widget lane_init = nullptr;
    struct LaneOptCtx { LaneId* target; LaneId id; };
    std::vector<LaneOptCtx> lane_ctxs(board->lanes.size());
    for (std::size_t i = 0; i < board->lanes.size(); ++i) {
        lane_ctxs[i] = LaneOptCtx{&chosen_lane, board->lanes[i].id};
        XmString xl = XmStringCreateLocalized(const_cast<char*>(board->lanes[i].title.c_str()));
        Widget b = XtVaCreateManagedWidget("laneOptItem", xmPushButtonGadgetClass, lane_pd,
                                           XmNlabelString, xl, NULL);
        XmStringFree(xl);
        XtAddCallback(b, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<LaneOptCtx*>(c);
                          *ctx->target = ctx->id;
                      },
                      &lane_ctxs[i]);
        if (board->lanes[i].id == chosen_lane) lane_init = b;
    }
    XmString xlane_lbl = XmStringCreateLocalized(const_cast<char*>("Lane:"));
    Arg la[4];
    int ln = 0;
    XtSetArg(la[ln], XmNlabelString, xlane_lbl); ++ln;
    XtSetArg(la[ln], XmNsubMenuId, lane_pd); ++ln;
    if (lane_init) { XtSetArg(la[ln], XmNmenuHistory, lane_init); ++ln; }
    Widget lane_opt = XmCreateOptionMenu(meta_row, const_cast<char*>("laneOpt"), la, ln);
    XmStringFree(xlane_lbl);
    XtManageChild(lane_opt);

    // Priority selector
    Priority chosen_prio = is_edit ? existing->priority : Priority::Normal;
    Widget prio_pd = XmCreatePulldownMenu(meta_row, const_cast<char*>("prioOptPd"), nullptr, 0);
    Widget prio_init = nullptr;
    constexpr Priority kPrios[4] = {Priority::High, Priority::Normal, Priority::Low, Priority::Idle};
    struct PrioOptCtx { Priority* target; Priority value; };
    PrioOptCtx prio_ctxs[4];
    for (int i = 0; i < 4; ++i) {
        prio_ctxs[i] = PrioOptCtx{&chosen_prio, kPrios[i]};
        XmString xp = XmStringCreateLocalized(const_cast<char*>(priority_label(kPrios[i])));
        Widget b = XtVaCreateManagedWidget("prioOptItem", xmPushButtonGadgetClass, prio_pd,
                                           XmNlabelString, xp, NULL);
        XmStringFree(xp);
        XtAddCallback(b, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<PrioOptCtx*>(c);
                          *ctx->target = ctx->value;
                      },
                      &prio_ctxs[i]);
        if (kPrios[i] == chosen_prio) prio_init = b;
    }
    XmString xprio_lbl = XmStringCreateLocalized(const_cast<char*>("Priority:"));
    Arg pa[4];
    int pn = 0;
    XtSetArg(pa[pn], XmNlabelString, xprio_lbl); ++pn;
    XtSetArg(pa[pn], XmNsubMenuId, prio_pd); ++pn;
    if (prio_init) { XtSetArg(pa[pn], XmNmenuHistory, prio_init); ++pn; }
    Widget prio_opt = XmCreateOptionMenu(meta_row, const_cast<char*>("prioOpt"), pa, pn);
    XmStringFree(xprio_lbl);
    XtManageChild(prio_opt);

    // Color selector
    std::optional<TodoColor> chosen_color = is_edit ? existing->color : std::nullopt;
    Widget color_pd = XmCreatePulldownMenu(meta_row, const_cast<char*>("colorOptPd"), nullptr, 0);
    Widget color_init = nullptr;
    const auto& specs = all_color_specs();
    struct ColorOptCtx { std::optional<TodoColor>* target; std::optional<TodoColor> value; };
    std::vector<ColorOptCtx> color_ctxs;
    color_ctxs.reserve(specs.size() + 1);
    color_ctxs.push_back(ColorOptCtx{&chosen_color, std::nullopt});
    {
        XmString xnone = XmStringCreateLocalized(const_cast<char*>("None"));
        Widget b = XtVaCreateManagedWidget("colorNone", xmPushButtonGadgetClass, color_pd,
                                           XmNlabelString, xnone, NULL);
        XmStringFree(xnone);
        XtAddCallback(b, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<ColorOptCtx*>(c);
                          *ctx->target = ctx->value;
                      },
                      &color_ctxs[0]);
        if (!chosen_color) color_init = b;
    }
    for (std::size_t i = 0; i < specs.size(); ++i) {
        color_ctxs.push_back(ColorOptCtx{&chosen_color, specs[i].color});
        XmString xc = XmStringCreateLocalized(const_cast<char*>(specs[i].label));
        Widget b = XtVaCreateManagedWidget("colorOptItem", xmPushButtonGadgetClass, color_pd,
                                           XmNlabelString, xc, NULL);
        XmStringFree(xc);
        XtAddCallback(b, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<ColorOptCtx*>(c);
                          *ctx->target = ctx->value;
                      },
                      &color_ctxs.back());
        if (chosen_color && *chosen_color == specs[i].color) color_init = b;
    }
    XmString xcol_lbl = XmStringCreateLocalized(const_cast<char*>("Color:"));
    Arg ca[4];
    int cn = 0;
    XtSetArg(ca[cn], XmNlabelString, xcol_lbl); ++cn;
    XtSetArg(ca[cn], XmNsubMenuId, color_pd); ++cn;
    if (color_init) { XtSetArg(ca[cn], XmNmenuHistory, color_init); ++cn; }
    Widget color_opt = XmCreateOptionMenu(meta_row, const_cast<char*>("colorOpt"), ca, cn);
    XmStringFree(xcol_lbl);
    XtManageChild(color_opt);

    // Due Date + Due Time row
    Widget due_row = XtVaCreateManagedWidget("dueRow", xmRowColumnWidgetClass, form,
                                             XmNorientation, XmHORIZONTAL,
                                             XmNpacking, XmPACK_TIGHT,
                                             XmNspacing, 8,
                                             XmNtopAttachment, XmATTACH_WIDGET,
                                             XmNtopWidget, meta_row,
                                             XmNtopOffset, 8,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             XmNrightAttachment, XmATTACH_FORM,
                                             NULL);
    XmString xd = XmStringCreateLocalized(const_cast<char*>("Due Date (YYYY-MM-DD):"));
    XtVaCreateManagedWidget("lblDueDate", xmLabelGadgetClass, due_row, XmNlabelString, xd, NULL);
    XmStringFree(xd);
    Widget due_date_field = XtVaCreateManagedWidget(
        "fieldDueDate", xmTextFieldWidgetClass, due_row,
        XmNcolumns, 12,
        XmNvalue, const_cast<char*>((is_edit && existing->due_date) ? existing->due_date->value.c_str() : ""),
        NULL);
    XmString xt = XmStringCreateLocalized(const_cast<char*>("Time (HH:MM):"));
    XtVaCreateManagedWidget("lblDueTime", xmLabelGadgetClass, due_row, XmNlabelString, xt, NULL);
    XmStringFree(xt);
    Widget due_time_field = XtVaCreateManagedWidget(
        "fieldDueTime", xmTextFieldWidgetClass, due_row,
        XmNcolumns, 7,
        XmNvalue, const_cast<char*>((is_edit && existing->due_time) ? existing->due_time->value.c_str() : ""),
        NULL);

    // Quick Due-Date Presets row
    Widget preset_row = XtVaCreateManagedWidget("duePresetRow", xmRowColumnWidgetClass, form,
                                                XmNorientation, XmHORIZONTAL,
                                                XmNpacking, XmPACK_TIGHT,
                                                XmNspacing, 4,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, due_row,
                                                XmNtopOffset, 4,
                                                XmNleftAttachment, XmATTACH_FORM,
                                                XmNrightAttachment, XmATTACH_FORM,
                                                NULL);
    XmString xplbl = XmStringCreateLocalized(const_cast<char*>("Quick Due:"));
    XtVaCreateManagedWidget("lblDuePresets", xmLabelGadgetClass, preset_row, XmNlabelString, xplbl, NULL);
    XmStringFree(xplbl);

    struct DuePresetCtx {
        TodoGuiApp* app;
        Widget date_field;
        Widget time_field;
        DuePreset preset;
    };
    const std::pair<const char*, DuePreset> kPresets[5] = {
        {"Today", DuePreset::Today},
        {"Tomorrow", DuePreset::Tomorrow},
        {"+7d", DuePreset::Plus7Days},
        {"Next Mon", DuePreset::NextMonday},
        {"Clear", DuePreset::Clear},
    };
    DuePresetCtx preset_ctxs[5];
    for (int i = 0; i < 5; ++i) {
        preset_ctxs[i] = DuePresetCtx{app, due_date_field, due_time_field, kPresets[i].second};
        XmString xp = XmStringCreateLocalized(const_cast<char*>(kPresets[i].first));
        Widget pb = XtVaCreateManagedWidget("duePresetBtn", xmPushButtonWidgetClass, preset_row,
                                            XmNlabelString, xp,
                                            XmNmarginWidth, 6,
                                            XmNmarginHeight, 1,
                                            NULL);
        XmStringFree(xp);
        XtAddCallback(pb, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<DuePresetCtx*>(c);
                          if (ctx->preset == DuePreset::Clear) {
                              XmTextFieldSetString(ctx->date_field, const_cast<char*>(""));
                              XmTextFieldSetString(ctx->time_field, const_cast<char*>(""));
                              return;
                          }
                          const auto today = current_local_date(ctx->app);
                          if (!today) return;
                          if (const auto d = compute_due_preset(ctx->preset, *today)) {
                              XmTextFieldSetString(ctx->date_field, const_cast<char*>(d->value.c_str()));
                          }
                      },
                      &preset_ctxs[i]);
    }

    // Details
    Widget details_lbl = make_lbl("lblDetails", "Details:", preset_row);
    Arg dta[6];
    int dtn = 0;
    XtSetArg(dta[dtn], XmNeditMode, XmMULTI_LINE_EDIT); ++dtn;
    XtSetArg(dta[dtn], XmNrows, 3); ++dtn;
    XtSetArg(dta[dtn], XmNcolumns, 44); ++dtn;
    XtSetArg(dta[dtn], XmNwordWrap, True); ++dtn;
    XtSetArg(dta[dtn], XmNvalue, const_cast<char*>(is_edit ? existing->details.c_str() : "")); ++dtn;
    Widget details_text = XmCreateScrolledText(form, const_cast<char*>("fieldDetails"), dta, dtn);
    XtVaSetValues(XtParent(details_text),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, details_lbl,
                  XmNtopOffset, 2,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(details_text);

    // Note
    Widget note_lbl = make_lbl("lblNote", "Note:", XtParent(details_text));
    Arg nta[6];
    int ntn = 0;
    XtSetArg(nta[ntn], XmNeditMode, XmMULTI_LINE_EDIT); ++ntn;
    XtSetArg(nta[ntn], XmNrows, 5); ++ntn;
    XtSetArg(nta[ntn], XmNcolumns, 44); ++ntn;
    XtSetArg(nta[ntn], XmNwordWrap, True); ++ntn;
    XtSetArg(nta[ntn], XmNvalue, const_cast<char*>(is_edit ? existing->note.c_str() : "")); ++ntn;
    Widget note_text = XmCreateScrolledText(form, const_cast<char*>("fieldNote"), nta, ntn);
    XtVaSetValues(XtParent(note_text),
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, note_lbl,
                  XmNtopOffset, 2,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(note_text);

    // Optional read-only audit metadata footer for existing tasks
    Widget after_note_w = XtParent(note_text);
    if (is_edit && existing) {
        const std::string audit = format_audit_line(*existing);
        XmString xaudit = XmStringCreateLocalized(const_cast<char*>(audit.c_str()));
        Widget audit_lbl = XtVaCreateManagedWidget(
            "taskAuditLbl", xmLabelGadgetClass, form,
            XmNlabelString, xaudit,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNforeground, alloc_named_color(app->toplevel, "#585c62", get_widget_fg(app->toplevel)),
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, after_note_w,
            XmNtopOffset, 6,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL);
        XmStringFree(xaudit);
        after_note_w = audit_lbl;
    }

    // Inline error label
    XmString xempty = XmStringCreateLocalized(const_cast<char*>(" "));
    Widget err_lbl = XtVaCreateManagedWidget("taskErrLbl", xmLabelGadgetClass, form,
                                             XmNlabelString, xempty,
                                             XmNalignment, XmALIGNMENT_BEGINNING,
                                             XmNforeground, alloc_named_color(app->toplevel, "#b82020", get_widget_fg(app->toplevel)),
                                             XmNtopAttachment, XmATTACH_WIDGET,
                                             XmNtopWidget, after_note_w,
                                             XmNtopOffset, 4,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             XmNrightAttachment, XmATTACH_FORM,
                                             NULL);
    XmStringFree(xempty);

    Widget sep = XtVaCreateManagedWidget("taskSep", xmSeparatorGadgetClass, form,
                                         XmNtopAttachment, XmATTACH_WIDGET,
                                         XmNtopWidget, err_lbl,
                                         XmNtopOffset, 6,
                                         XmNleftAttachment, XmATTACH_FORM,
                                         XmNrightAttachment, XmATTACH_FORM,
                                         NULL);

    XmString xok = XmStringCreateLocalized(const_cast<char*>(is_edit ? "Save" : "Create"));
    XmString xcancel = XmStringCreateLocalized(const_cast<char*>("Cancel"));
    Widget ok_btn = XtVaCreateManagedWidget("taskOk", xmPushButtonWidgetClass, form,
                                            XmNlabelString, xok,
                                            XmNshowAsDefault, 1,
                                            XmNmarginWidth, 14,
                                            XmNtopAttachment, XmATTACH_WIDGET,
                                            XmNtopWidget, sep,
                                            XmNtopOffset, 8,
                                            XmNbottomAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_POSITION,
                                            XmNrightPosition, 48,
                                            NULL);
    Widget cancel_btn = XtVaCreateManagedWidget("taskCancel", xmPushButtonWidgetClass, form,
                                                XmNlabelString, xcancel,
                                                XmNmarginWidth, 14,
                                                XmNtopAttachment, XmATTACH_WIDGET,
                                                XmNtopWidget, sep,
                                                XmNtopOffset, 8,
                                                XmNbottomAttachment, XmATTACH_FORM,
                                                XmNleftAttachment, XmATTACH_POSITION,
                                                XmNleftPosition, 52,
                                                NULL);
    XmStringFree(xok);
    XmStringFree(xcancel);
    XtVaSetValues(form, XmNdefaultButton, ok_btn, XmNcancelButton, cancel_btn, NULL);

    int action = 0;  // 0 = running, 1 = try submit, -1 = cancel
    auto on_ok = [](Widget, XtPointer c, XtPointer) { *static_cast<int*>(c) = 1; };
    auto on_cancel = [](Widget, XtPointer c, XtPointer) { *static_cast<int*>(c) = -1; };
    XtAddCallback(ok_btn, XmNactivateCallback, on_ok, &action);
    XtAddCallback(title_field, XmNactivateCallback, on_ok, &action);
    XtAddCallback(due_date_field, XmNactivateCallback, on_ok, &action);
    XtAddCallback(due_time_field, XmNactivateCallback, on_ok, &action);
    XtAddCallback(cancel_btn, XmNactivateCallback, on_cancel, &action);
    Atom wm_del = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(shell, wm_del, on_cancel, &action);

    ++app->modal_depth;
    XtManageChild(form);
    XmProcessTraversal(title_field, XmTRAVERSE_CURRENT);

    bool saved = false;
    while (!app->shutting_down) {
        while (action == 0 && !app->shutting_down) {
            XEvent ev;
            XtAppNextEvent(app->app_ctx, &ev);
            XtDispatchEvent(&ev);
        }
        if (action == -1 || app->shutting_down) break;
        action = 0;

        auto get_tf = [](Widget w) -> std::string {
            char* s = XmTextFieldGetString(w);
            std::string out = s ? s : "";
            if (s) XtFree(s);
            return out;
        };
        auto get_txt = [](Widget w) -> std::string {
            char* s = XmTextGetString(w);
            std::string out = s ? s : "";
            if (s) XtFree(s);
            return out;
        };

        TaskDraft draft;
        draft.title = trim_copy(get_tf(title_field));
        draft.details = get_txt(details_text);
        draft.note = get_txt(note_text);
        draft.priority = chosen_prio;
        draft.color = chosen_color;

        const std::string dd = trim_copy(get_tf(due_date_field));
        const std::string dt = trim_copy(get_tf(due_time_field));
        if (!dd.empty()) draft.due_date = IsoDate{dd};
        if (!dt.empty()) draft.due_time = IsoTime{dt};

        auto handle_dialog_conflict = [&](const char* op_name) {
            (void)app->controller->reload_if_changed();
            clear_undo_history(app);
            rebuild_all_views(app);
            XmString xerr = XmStringCreateLocalized(const_cast<char*>(
                "External changes reloaded - click Save again to apply or Cancel."));
            XtVaSetValues(err_lbl, XmNlabelString, xerr, NULL);
            XmStringFree(xerr);
            show_message_dialog(
                app, XmDIALOG_WARNING, "External Changes Detected",
                std::string(op_name) + ": External changes were saved by another process (e.g. ck-todo).\n\n"
                "The board has been refreshed - review and click Save again to apply your changes, "
                "or Cancel to discard.");
        };

        const TodoWorkspace before_ws = *app->controller->workspace();

        if (is_edit && edited_task_id) {
            const TaskId tid = *edited_task_id;
            const auto res = app->controller->edit_task(tid, std::move(draft));
            if (!res) {
                if (res.error.code == ControllerErrorCode::Conflict) {
                    handle_dialog_conflict("Edit Task");
                    continue;
                }
                XmString xerr = XmStringCreateLocalized(const_cast<char*>(res.error.diagnostic.c_str()));
                XtVaSetValues(err_lbl, XmNlabelString, xerr, NULL);
                XmStringFree(xerr);
                continue;
            }
            // If user changed lane in Edit dialog, move it too.
            const auto current_lane = app->controller->workspace()->lane_of(tid);
            if (current_lane && *current_lane != chosen_lane) {
                const auto b = app->controller->begin_task_move(tid);
                if (!b) {
                    handle_controller_error(app, b.error, "Move Task");
                    continue;
                }
                const auto s = app->controller->stage_task_move(*b.value, chosen_lane, std::nullopt);
                if (!s) {
                    handle_controller_error(app, s.error, "Move Task");
                    continue;
                }
                const auto c = app->controller->commit_task_move(*s.value);
                if (!c) {
                    if (c.error.code == ControllerErrorCode::Conflict) {
                        handle_dialog_conflict("Move Task");
                        continue;
                    }
                    XmString xerr = XmStringCreateLocalized(const_cast<char*>(c.error.diagnostic.c_str()));
                    XtVaSetValues(err_lbl, XmNlabelString, xerr, NULL);
                    XmStringFree(xerr);
                    continue;
                }
            }
            push_undo_snapshot(app, before_ws);
            app->selected_task_id = tid;
            app->selected_lane_id = chosen_lane;
            set_transient_status(app, "Saved task #" + std::to_string(tid.value));
            saved = true;
            break;
        } else {
            const auto res = app->controller->add_task(chosen_lane, std::move(draft));
            if (!res) {
                if (res.error.code == ControllerErrorCode::Conflict) {
                    handle_dialog_conflict("New Task");
                    continue;
                }
                XmString xerr = XmStringCreateLocalized(const_cast<char*>(res.error.diagnostic.c_str()));
                XtVaSetValues(err_lbl, XmNlabelString, xerr, NULL);
                XmStringFree(xerr);
                continue;
            }
            push_undo_snapshot(app, before_ws);
            app->selected_task_id = *res.value;
            app->selected_lane_id = chosen_lane;
            set_transient_status(app, "Created task #" + std::to_string(res.value->value));
            saved = true;
            break;
        }
    }

    --app->modal_depth;
    XtDestroyWidget(shell);
    if (saved) {
        rebuild_all_views(app);
    }
}

void show_move_task_dialog(TodoGuiApp* app, TaskId task_id) {
    const TodoWorkspace* ws = app->controller->workspace();
    if (!ws || ws->snapshot().boards.empty()) return;
    const auto cur_lane = ws->lane_of(task_id);
    const bool multi_board = ws->snapshot().boards.size() > 1;
    int init_idx = 0;
    std::vector<LaneId> lane_ids;
    std::vector<std::string> lane_names;
    for (const Board& b : ws->snapshot().boards) {
        for (const Lane& l : b.lanes) {
            if (cur_lane && l.id == *cur_lane) {
                init_idx = static_cast<int>(lane_ids.size());
            }
            lane_ids.push_back(l.id);
            lane_names.push_back(multi_board ? (b.name + " / " + l.title) : l.title);
        }
    }
    if (lane_ids.empty()) return;
    const auto picked = show_choice_dialog(app, "Move Task", "Move task to lane:", lane_names, init_idx);
    if (!picked) return;
    const TodoWorkspace before = *app->controller->workspace();
    const LaneId target_lane = lane_ids[static_cast<std::size_t>(*picked)];
    const std::string target_lane_title = lane_names[static_cast<std::size_t>(*picked)];
    const auto begun = app->controller->begin_task_move(task_id);
    if (!begun) {
        handle_controller_error(app, begun.error, "Move Task");
        return;
    }
    const auto staged = app->controller->stage_task_move(*begun.value, target_lane, std::nullopt);
    if (!staged) {
        handle_controller_error(app, staged.error, "Move Task");
        return;
    }
    const auto committed = app->controller->commit_task_move(*staged.value);
    if (!committed) {
        handle_controller_error(app, committed.error, "Move Task");
        return;
    }
    if (committed.value->changed) push_undo_snapshot(app, before);
    app->selected_task_id = task_id;
    app->selected_lane_id = target_lane;
    set_transient_status(app, "Moved task #" + std::to_string(task_id.value) + " to " + target_lane_title);
    rebuild_all_views(app);
}

// --- Command Handlers --------------------------------------------------------

void cmd_undo(TodoGuiApp* app) {
    if (!app || app->undo_stack.empty() || !app->controller->workspace()) return;
    const TodoWorkspace current = *app->controller->workspace();
    TodoWorkspace target = app->undo_stack.back();
    const auto res = app->controller->restore_workspace(std::move(target));
    if (!res) {
        handle_controller_error(app, res.error, "Undo");
        return;
    }
    app->undo_stack.pop_back();
    app->redo_stack.push_back(current);
    if (app->redo_stack.size() > kMaxUndoEntries) {
        app->redo_stack.erase(app->redo_stack.begin());
    }
    set_transient_status(app, "Undid last change.");
    rebuild_all_views(app);
}

void cmd_redo(TodoGuiApp* app) {
    if (!app || app->redo_stack.empty() || !app->controller->workspace()) return;
    const TodoWorkspace current = *app->controller->workspace();
    TodoWorkspace target = app->redo_stack.back();
    const auto res = app->controller->restore_workspace(std::move(target));
    if (!res) {
        handle_controller_error(app, res.error, "Redo");
        return;
    }
    app->redo_stack.pop_back();
    app->undo_stack.push_back(current);
    if (app->undo_stack.size() > kMaxUndoEntries) {
        app->undo_stack.erase(app->undo_stack.begin());
    }
    set_transient_status(app, "Redid change.");
    rebuild_all_views(app);
}

void cmd_quick_set_task_priority(TodoGuiApp* app, TaskId task_id, Priority prio) {
    const Task* task = app->controller->workspace()->find_task(task_id);
    if (!task || task->priority == prio) return;
    const TodoWorkspace before = *app->controller->workspace();
    TaskDraft draft;
    draft.title = task->title;
    draft.details = task->details;
    draft.note = task->note;
    draft.priority = prio;
    draft.due_date = task->due_date;
    draft.due_time = task->due_time;
    draft.color = task->color;
    const auto res = app->controller->edit_task(task_id, std::move(draft));
    if (!res) {
        handle_controller_error(app, res.error, "Set Priority");
        return;
    }
    push_undo_snapshot(app, before);
    app->selected_task_id = task_id;
    set_transient_status(app, "Set task #" + std::to_string(task_id.value) +
                              " priority to " + priority_label(prio) + ".");
    rebuild_all_views(app);
}

void cmd_quick_set_task_color(TodoGuiApp* app, TaskId task_id, std::optional<TodoColor> color) {
    const Task* task = app->controller->workspace()->find_task(task_id);
    if (!task || task->color == color) return;
    const TodoWorkspace before = *app->controller->workspace();
    TaskDraft draft;
    draft.title = task->title;
    draft.details = task->details;
    draft.note = task->note;
    draft.priority = task->priority;
    draft.due_date = task->due_date;
    draft.due_time = task->due_time;
    draft.color = color;
    const auto res = app->controller->edit_task(task_id, std::move(draft));
    if (!res) {
        handle_controller_error(app, res.error, "Set Color");
        return;
    }
    push_undo_snapshot(app, before);
    app->selected_task_id = task_id;
    std::string color_name = "None";
    if (color) {
        if (const ColorSpec* spec = find_color_spec(*color)) color_name = spec->label;
    }
    set_transient_status(app, "Set task #" + std::to_string(task_id.value) + " color to " + color_name + ".");
    rebuild_all_views(app);
}

void cmd_quick_move_task_to_lane(TodoGuiApp* app, TaskId task_id, LaneId target_lane) {
    const Lane* lane = app->controller->workspace()->find_lane(target_lane);
    if (!lane) return;
    const std::string lane_title = lane->title;
    const TodoWorkspace before = *app->controller->workspace();
    const auto b = app->controller->begin_task_move(task_id);
    if (!b) { handle_controller_error(app, b.error, "Move Task"); return; }
    const auto s = app->controller->stage_task_move(*b.value, target_lane, std::nullopt);
    if (!s) { handle_controller_error(app, s.error, "Move Task"); return; }
    const auto c = app->controller->commit_task_move(*s.value);
    if (!c) { handle_controller_error(app, c.error, "Move Task"); return; }
    if (c.value->changed) push_undo_snapshot(app, before);
    app->selected_task_id = task_id;
    app->selected_lane_id = target_lane;
    set_transient_status(app, "Moved task #" + std::to_string(task_id.value) + " to " + lane_title);
    rebuild_all_views(app);
}

void cmd_new_task(TodoGuiApp* app, std::optional<LaneId> lane_id = std::nullopt) {
    show_task_dialog(app, std::nullopt, lane_id);
}

void cmd_edit_selected_task(TodoGuiApp* app) {
    if (!app->selected_task_id) return;
    show_task_dialog(app, *app->selected_task_id, app->selected_lane_id);
}

void cmd_move_selected_task(TodoGuiApp* app) {
    if (!app->selected_task_id) return;
    show_move_task_dialog(app, *app->selected_task_id);
}

void cmd_move_task_relative_lane(TodoGuiApp* app, int delta) {
    if (!app->selected_task_id) return;
    const Board* board = active_board(app);
    if (!board || board->lanes.size() < 2) return;
    const auto cur_lane = app->controller->workspace()->lane_of(*app->selected_task_id);
    if (!cur_lane) return;
    int idx = -1;
    for (std::size_t i = 0; i < board->lanes.size(); ++i) {
        if (board->lanes[i].id == *cur_lane) { idx = static_cast<int>(i); break; }
    }
    const int next_idx = idx + delta;
    if (idx < 0 || next_idx < 0 || next_idx >= static_cast<int>(board->lanes.size())) return;
    const LaneId target = board->lanes[static_cast<std::size_t>(next_idx)].id;
    const std::string target_title = board->lanes[static_cast<std::size_t>(next_idx)].title;
    const TodoWorkspace before = *app->controller->workspace();
    const auto b = app->controller->begin_task_move(*app->selected_task_id);
    if (!b) { handle_controller_error(app, b.error, "Move Task"); return; }
    const auto s = app->controller->stage_task_move(*b.value, target, std::nullopt);
    if (!s) { handle_controller_error(app, s.error, "Move Task"); return; }
    const auto c = app->controller->commit_task_move(*s.value);
    if (!c) { handle_controller_error(app, c.error, "Move Task"); return; }
    if (c.value->changed) push_undo_snapshot(app, before);
    app->selected_lane_id = target;
    set_transient_status(app, "Moved task to " + target_title);
    rebuild_all_views(app);
}

void cmd_move_task_vertical(TodoGuiApp* app, int delta) {
    if (!app->selected_task_id) return;
    const auto cur_lane_id = app->controller->workspace()->lane_of(*app->selected_task_id);
    if (!cur_lane_id) return;
    const Lane* lane = app->controller->workspace()->find_lane(*cur_lane_id);
    if (!lane || lane->sort != SortMode::Manual) {
        set_transient_status(app, "Switch lane sort to Manual to reorder tasks vertically.");
        return;
    }
    const auto& ids = lane->task_ids;
    int idx = -1;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] == *app->selected_task_id) { idx = static_cast<int>(i); break; }
    }
    if (idx < 0) return;
    std::optional<TaskId> before_tid;
    if (delta < 0) {
        if (idx == 0) return;
        before_tid = ids[static_cast<std::size_t>(idx - 1)];
    } else {
        if (idx + 1 >= static_cast<int>(ids.size())) return;
        if (idx + 2 < static_cast<int>(ids.size())) {
            before_tid = ids[static_cast<std::size_t>(idx + 2)];
        }
    }
    const TodoWorkspace before_ws = *app->controller->workspace();
    const auto b = app->controller->begin_task_move(*app->selected_task_id);
    if (!b) { handle_controller_error(app, b.error, "Reorder Task"); return; }
    const auto s = app->controller->stage_task_move(*b.value, *cur_lane_id, before_tid);
    if (!s) { handle_controller_error(app, s.error, "Reorder Task"); return; }
    const auto c = app->controller->commit_task_move(*s.value);
    if (!c) { handle_controller_error(app, c.error, "Reorder Task"); return; }
    if (c.value->changed) push_undo_snapshot(app, before_ws);
    rebuild_all_views(app);
}

void cmd_archive_selected_task(TodoGuiApp* app) {
    if (!app->selected_task_id) return;
    const Task* task = app->controller->workspace()->find_task(*app->selected_task_id);
    if (!task) return;
    if (!show_confirm_dialog(app, "Archive Task",
                             "Archive task \"" + task->title + "\"?\n\n"
                             "A backup record will be written to the internal archive folder and "
                             "the task will be removed from the active board.",
                             "Archive", true)) {
        return;
    }
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->archive_task(*app->selected_task_id);
    if (!res) {
        handle_controller_error(app, res.error, "Archive Task");
        return;
    }
    push_undo_snapshot(app, before);
    app->selected_task_id = std::nullopt;
    set_transient_status(app, "Task archived.");
    rebuild_all_views(app);
}

void cmd_delete_selected_task(TodoGuiApp* app) {
    if (!app->selected_task_id) return;
    const Task* task = app->controller->workspace()->find_task(*app->selected_task_id);
    if (!task) return;
    if (!show_confirm_dialog(app, "Delete Task",
                             "Permanently delete task \"" + task->title + "\" without archiving?",
                             "Delete", true)) {
        return;
    }
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->delete_task(*app->selected_task_id);
    if (!res) {
        handle_controller_error(app, res.error, "Delete Task");
        return;
    }
    push_undo_snapshot(app, before);
    app->selected_task_id = std::nullopt;
    set_transient_status(app, "Task deleted.");
    rebuild_all_views(app);
}

void cmd_reload(TodoGuiApp* app, bool explicit_user = true) {
    const auto res = app->controller->reload_if_changed();
    if (!res) {
        if (explicit_user) handle_controller_error(app, res.error, "Reload Workspace");
        return;
    }
    if (res.value->changed) {
        clear_undo_history(app);
        set_transient_status(app, "Reloaded external changes from disk.");
        rebuild_all_views(app);
    } else if (explicit_user) {
        update_dynamic_window_icon(app);
        set_transient_status(app, "Workspace is already up to date.");
    }
}

void cmd_switch_board(TodoGuiApp* app, BoardId board_id) {
    if (app->active_board_id == board_id) return;
    save_current_board_view_state(app);
    const auto res = app->controller->switch_board(board_id);
    if (!res) {
        handle_controller_error(app, res.error, "Switch Board");
        return;
    }
    app->active_board_id = board_id;
    const auto it = app->board_states.find(board_id.value);
    if (it != app->board_states.end()) {
        app->selected_lane_id = it->second.last_selected_lane;
        app->selected_task_id = it->second.last_selected_task;
    } else {
        app->selected_lane_id = std::nullopt;
        app->selected_task_id = std::nullopt;
    }
    clear_transient_status(app);
    rebuild_all_views(app);
}

void cmd_new_board(TodoGuiApp* app) {
    const auto name = show_text_prompt_dialog(app, "New Board", "Board name:", "");
    if (!name || name->empty()) return;
    save_current_board_view_state(app);
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->add_board(*name);
    if (!res) {
        handle_controller_error(app, res.error, "New Board");
        return;
    }
    push_undo_snapshot(app, before);
    (void)app->controller->switch_board(*res.value);
    app->active_board_id = *res.value;
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    set_transient_status(app, "Created board \"" + *name + "\".");
    rebuild_all_views(app);
}

void cmd_rename_board(TodoGuiApp* app) {
    const Board* b = active_board(app);
    if (!b) return;
    const BoardId board_id = b->id;
    const std::string old_name = b->name;
    const auto name = show_text_prompt_dialog(app, "Rename Board", "New board name:", old_name);
    if (!name || name->empty() || *name == old_name) return;
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->rename_board(board_id, *name);
    if (!res) {
        handle_controller_error(app, res.error, "Rename Board");
        return;
    }
    push_undo_snapshot(app, before);
    set_transient_status(app, "Renamed board to \"" + *name + "\".");
    rebuild_all_views(app);
}

void cmd_merge_board(TodoGuiApp* app) {
    const Board* src = active_board(app);
    if (!src) return;
    const BoardId src_id = src->id;
    const std::string src_name = src->name;
    const auto& boards = app->controller->workspace()->snapshot().boards;
    std::vector<BoardId> targets;
    std::vector<std::string> names;
    for (const auto& b : boards) {
        if (b.id != src_id) {
            targets.push_back(b.id);
            names.push_back(b.name);
        }
    }
    if (targets.empty()) {
        show_message_dialog(app, XmDIALOG_INFORMATION, "Merge Board",
                            "There is no other board to merge into.");
        return;
    }
    const auto picked = show_choice_dialog(app, "Merge Board",
                                           ("Merge \"" + src_name + "\" into:").c_str(), names);
    if (!picked) return;
    const BoardId dst = targets[static_cast<std::size_t>(*picked)];
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->merge_board(src_id, dst);
    if (!res) {
        handle_controller_error(app, res.error, "Merge Board");
        return;
    }
    push_undo_snapshot(app, before);
    app->active_board_id = dst;
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    set_transient_status(app, "Merged board into \"" + names[static_cast<std::size_t>(*picked)] + "\".");
    rebuild_all_views(app);
}

void cmd_archive_board(TodoGuiApp* app) {
    const Board* b = active_board(app);
    if (!b) return;
    const BoardId board_id = b->id;
    const std::string board_name = b->name;
    if (!show_confirm_dialog(app, "Archive Board",
                             "Archive board \"" + board_name + "\" and all of its tasks?\n\n"
                             "Tasks are written to the internal archive folder before removing the board.",
                             "Archive Board", true)) {
        return;
    }
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->archive_board(board_id);
    if (!res) {
        handle_controller_error(app, res.error, "Archive Board");
        return;
    }
    push_undo_snapshot(app, before);
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    set_transient_status(app, "Archived board \"" + board_name + "\".");
    rebuild_all_views(app);
}

std::optional<LaneId> resolve_target_lane(TodoGuiApp* app, std::optional<LaneId> explicit_lane) {
    if (explicit_lane) return explicit_lane;
    if (app->selected_lane_id) return app->selected_lane_id;
    const Board* b = active_board(app);
    if (b && !b->lanes.empty()) return b->lanes.front().id;
    return std::nullopt;
}

void cmd_add_lane(TodoGuiApp* app) {
    const Board* b = active_board(app);
    if (!b) return;
    const BoardId board_id = b->id;
    const auto title = show_text_prompt_dialog(app, "Add Lane", "Lane title:", "");
    if (!title || title->empty()) return;
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->insert_lane(board_id, *title);
    if (!res) {
        handle_controller_error(app, res.error, "Add Lane");
        return;
    }
    push_undo_snapshot(app, before);
    app->selected_lane_id = *res.value;
    set_transient_status(app, "Added lane \"" + *title + "\".");
    rebuild_all_views(app);
}

void cmd_rename_lane(TodoGuiApp* app, std::optional<LaneId> explicit_lane = std::nullopt) {
    const auto lid = resolve_target_lane(app, explicit_lane);
    if (!lid) return;
    const Lane* lane = app->controller->workspace()->find_lane(*lid);
    if (!lane) return;
    const std::string old_title = lane->title;
    const auto title = show_text_prompt_dialog(app, "Rename Lane", "New lane title:", old_title);
    if (!title || title->empty() || *title == old_title) return;
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->rename_lane(*lid, *title);
    if (!res) {
        handle_controller_error(app, res.error, "Rename Lane");
        return;
    }
    push_undo_snapshot(app, before);
    set_transient_status(app, "Renamed lane to \"" + *title + "\".");
    rebuild_all_views(app);
}

void cmd_set_lane_color(TodoGuiApp* app, std::optional<LaneId> explicit_lane = std::nullopt) {
    const auto lid = resolve_target_lane(app, explicit_lane);
    if (!lid) return;
    const Lane* lane = app->controller->workspace()->find_lane(*lid);
    if (!lane) return;
    const auto& specs = all_color_specs();
    std::vector<std::string> names;
    names.push_back("None");
    int init_idx = 0;
    for (std::size_t i = 0; i < specs.size(); ++i) {
        names.push_back(specs[i].label);
        if (lane->color && *lane->color == specs[i].color) init_idx = static_cast<int>(i + 1);
    }
    const auto picked = show_choice_dialog(app, "Lane Color",
                                           ("Color for lane \"" + lane->title + "\":").c_str(),
                                           names, init_idx);
    if (!picked) return;
    std::optional<TodoColor> new_color;
    if (*picked > 0) new_color = specs[static_cast<std::size_t>(*picked - 1)].color;
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->set_lane_color(*lid, new_color);
    if (!res) {
        handle_controller_error(app, res.error, "Lane Color");
        return;
    }
    push_undo_snapshot(app, before);
    rebuild_all_views(app);
}

void cmd_set_lane_sort(TodoGuiApp* app, std::optional<LaneId> explicit_lane = std::nullopt) {
    const auto lid = resolve_target_lane(app, explicit_lane);
    if (!lid) return;
    const Lane* lane = app->controller->workspace()->find_lane(*lid);
    if (!lane) return;
    constexpr SortMode kModes[6] = {
        SortMode::Manual, SortMode::Priority, SortMode::Due,
        SortMode::Color, SortMode::Created, SortMode::Modified
    };
    std::vector<std::string> names;
    int init_idx = 0;
    for (int i = 0; i < 6; ++i) {
        names.push_back(sort_mode_label(kModes[i]));
        if (lane->sort == kModes[i]) init_idx = i;
    }
    const auto picked = show_choice_dialog(app, "Lane Sort Order",
                                           ("Sort order for lane \"" + lane->title + "\":").c_str(),
                                           names, init_idx);
    if (!picked) return;
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->set_lane_sort(*lid, kModes[*picked]);
    if (!res) {
        handle_controller_error(app, res.error, "Lane Sort");
        return;
    }
    push_undo_snapshot(app, before);
    rebuild_all_views(app);
}

void cmd_merge_lane(TodoGuiApp* app, std::optional<LaneId> explicit_lane = std::nullopt) {
    const auto lid = resolve_target_lane(app, explicit_lane);
    const Board* b = active_board(app);
    if (!lid || !b) return;
    const Lane* src = app->controller->workspace()->find_lane(*lid);
    if (!src) return;
    std::vector<LaneId> targets;
    std::vector<std::string> names;
    for (const auto& l : b->lanes) {
        if (l.id != *lid) {
            targets.push_back(l.id);
            names.push_back(l.title);
        }
    }
    if (targets.empty()) {
        show_message_dialog(app, XmDIALOG_INFORMATION, "Merge Lane",
                            "This is the only lane on the board.");
        return;
    }
    const auto picked = show_choice_dialog(app, "Merge Lane",
                                           ("Merge lane \"" + src->title + "\" into:").c_str(), names);
    if (!picked) return;
    const LaneId dst = targets[static_cast<std::size_t>(*picked)];
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->merge_lane(*lid, dst);
    if (!res) {
        handle_controller_error(app, res.error, "Merge Lane");
        return;
    }
    push_undo_snapshot(app, before);
    app->selected_lane_id = dst;
    set_transient_status(app, "Merged lane into \"" + names[static_cast<std::size_t>(*picked)] + "\".");
    rebuild_all_views(app);
}

void cmd_archive_lane(TodoGuiApp* app, std::optional<LaneId> explicit_lane = std::nullopt) {
    const auto lid = resolve_target_lane(app, explicit_lane);
    if (!lid) return;
    const Lane* lane = app->controller->workspace()->find_lane(*lid);
    if (!lane) return;
    const std::string lane_title = lane->title;
    if (!show_confirm_dialog(app, "Archive Lane",
                             "Archive lane \"" + lane_title + "\" and all of its tasks?\n\n"
                             "Tasks are written to the internal archive folder before removing the lane.",
                             "Archive Lane", true)) {
        return;
    }
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->archive_lane(*lid);
    if (!res) {
        handle_controller_error(app, res.error, "Archive Lane");
        return;
    }
    push_undo_snapshot(app, before);
    app->collapsed_lanes.erase(lid->value);
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    set_transient_status(app, "Archived lane \"" + lane_title + "\".");
    save_view_preferences(app);
    rebuild_all_views(app);
}

void cmd_quick_set_lane_color(TodoGuiApp* app, LaneId lane_id, std::optional<TodoColor> color) {
    if (!app || !app->controller->workspace()) return;
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->set_lane_color(lane_id, color);
    if (!res) {
        handle_controller_error(app, res.error, "Set Lane Color");
        return;
    }
    if (res.value->changed) {
        push_undo_snapshot(app, before);
        const char* cname = color ? (find_color_spec(*color) ? find_color_spec(*color)->label : "Custom") : "None";
        set_transient_status(app, std::string("Lane color set to ") + cname + ".");
    }
    rebuild_all_views(app);
}

void cmd_quick_set_lane_sort(TodoGuiApp* app, LaneId lane_id, SortMode sort) {
    if (!app || !app->controller->workspace()) return;
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->set_lane_sort(lane_id, sort);
    if (!res) {
        handle_controller_error(app, res.error, "Set Lane Sort Order");
        return;
    }
    if (res.value->changed) {
        push_undo_snapshot(app, before);
        set_transient_status(app, std::string("Lane sort order set to ") + sort_mode_label(sort) + ".");
    }
    rebuild_all_views(app);
}

void cmd_move_lane(TodoGuiApp* app, LaneId lane_id, int delta) {
    if (!app || !app->controller->workspace()) return;
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->move_lane(lane_id, delta);
    if (!res) {
        handle_controller_error(app, res.error, "Move Lane");
        return;
    }
    if (res.value->changed) {
        push_undo_snapshot(app, before);
        const Lane* l = app->controller->workspace()->find_lane(lane_id);
        set_transient_status(app, std::string("Moved lane ") + (l ? ("\"" + l->title + "\" ") : "") +
                                  (delta < 0 ? "left." : "right."));
        rebuild_all_views(app);
    }
}

void cmd_toggle_lane_collapsed(TodoGuiApp* app, LaneId lane_id) {
    if (!app) return;
    if (app->collapsed_lanes.count(lane_id.value) > 0) {
        app->collapsed_lanes.erase(lane_id.value);
    } else {
        app->collapsed_lanes.insert(lane_id.value);
    }
    save_view_preferences(app);
    if (app->view_mode == ViewMode::Kanban) {
        rebuild_kanban_view(app);
    }
}

void cmd_archive_lane_tasks(TodoGuiApp* app, LaneId lane_id) {
    if (!app || !app->controller->workspace()) return;
    const Lane* lane = app->controller->workspace()->find_lane(lane_id);
    if (!lane || lane->task_ids.empty()) return;
    const std::string lane_title = lane->title;
    const std::size_t count = lane->task_ids.size();
    if (!show_confirm_dialog(app, "Archive All Tasks in Lane",
                             "Archive all " + std::to_string(count) +
                             (count == 1 ? " task" : " tasks") + " in lane \"" + lane_title + "\"?\n\n"
                             "Tasks are written to the internal archive folder while keeping the lane intact.",
                             "Archive All Tasks", true)) {
        return;
    }
    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->archive_lane_tasks(lane_id);
    if (!res) {
        handle_controller_error(app, res.error, "Archive All Tasks");
        return;
    }
    if (res.value->changed) {
        push_undo_snapshot(app, before);
        set_transient_status(app, "Archived " + std::to_string(count) +
                                  (count == 1 ? " task" : " tasks") + " from \"" + lane_title + "\".");
    }
    rebuild_all_views(app);
}

void cmd_quick_set_task_due_preset(TodoGuiApp* app, TaskId task_id, DuePreset preset) {
    if (!app || !app->controller->workspace()) return;
    const Task* task = app->controller->workspace()->find_task(task_id);
    if (!task) return;
    std::optional<IsoDate> new_due;
    if (preset != DuePreset::Clear) {
        const auto today = current_local_date(app);
        if (!today) return;
        new_due = compute_due_preset(preset, *today);
        if (!new_due) return;
    }
    TaskDraft draft;
    draft.title = task->title;
    draft.details = task->details;
    draft.note = task->note;
    draft.priority = task->priority;
    draft.due_date = new_due;
    draft.due_time = (preset == DuePreset::Clear) ? std::nullopt : task->due_time;
    draft.color = task->color;

    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->edit_task(task_id, std::move(draft));
    if (!res) {
        handle_controller_error(app, res.error, "Set Due Date");
        return;
    }
    if (res.value->changed) {
        push_undo_snapshot(app, before);
        set_transient_status(app, new_due
                                      ? ("Task #" + std::to_string(task_id.value) + " due date set to " + new_due->value)
                                      : ("Cleared due date on task #" + std::to_string(task_id.value)));
    }
    app->selected_task_id = task_id;
    rebuild_all_views(app);
}

void cmd_duplicate_task(TodoGuiApp* app, TaskId task_id) {
    if (!app || !app->controller->workspace()) return;
    const TodoWorkspace* ws = app->controller->workspace();
    const Task* task = ws->find_task(task_id);
    const auto lid = ws->lane_of(task_id);
    if (!task || !lid) return;

    TaskDraft draft;
    draft.title = task->title;
    draft.details = task->details;
    draft.note = task->note;
    draft.priority = task->priority;
    draft.due_date = task->due_date;
    draft.due_time = task->due_time;
    draft.color = task->color;

    const TodoWorkspace before = *ws;
    const auto res = app->controller->add_task(*lid, std::move(draft));
    if (!res) {
        handle_controller_error(app, res.error, "Duplicate Task");
        return;
    }
    push_undo_snapshot(app, before);
    app->selected_task_id = *res.value;
    app->selected_lane_id = *lid;
    set_transient_status(app, "Duplicated task #" + std::to_string(task_id.value) +
                              " -> #" + std::to_string(res.value->value));
    rebuild_all_views(app);
}

void cmd_switch_board_relative(TodoGuiApp* app, int delta) {
    if (!app || !app->controller->workspace() || delta == 0) return;
    const auto& boards = app->controller->workspace()->snapshot().boards;
    if (boards.size() < 2) return;
    std::size_t idx = 0;
    for (std::size_t i = 0; i < boards.size(); ++i) {
        if (boards[i].id == app->active_board_id) {
            idx = i;
            break;
        }
    }
    const std::ptrdiff_t n = static_cast<std::ptrdiff_t>(boards.size());
    const std::ptrdiff_t rem = (static_cast<std::ptrdiff_t>(idx) + static_cast<std::ptrdiff_t>(delta)) % n;
    const std::size_t next = static_cast<std::size_t>(rem < 0 ? (rem + n) : rem);
    cmd_switch_board(app, boards[next].id);
}

void update_inspector_dirty_ui(TodoGuiApp* app) {
    if (!app) return;
    const Boolean dirty_sens = (app->inspector_dirty && app->inspector_task_id.has_value()) ? True : False;
    if (app->inspector_apply_btn) XtSetSensitive(app->inspector_apply_btn, dirty_sens);
    if (app->inspector_revert_btn) XtSetSensitive(app->inspector_revert_btn, dirty_sens);
    if (app->inspector_dirty_label) {
        const char* txt = !app->inspector_task_id ? ""
                          : (app->inspector_dirty ? "Unsaved changes (Ctrl+S)" : "In sync");
        XmString x = XmStringCreateLocalized(const_cast<char*>(txt));
        XtVaSetValues(app->inspector_dirty_label, XmNlabelString, x, NULL);
        XmStringFree(x);
    }
}

void sync_inspector_from_selection(TodoGuiApp* app, bool force) {
    if (!app || !app->inspector_visible || !app->inspector_title_field) return;
    if (app->inspector_dirty && !force && app->inspector_task_id &&
        app->selected_task_id && *app->inspector_task_id == *app->selected_task_id) {
        return;
    }

    const TodoWorkspace* ws = app->controller ? app->controller->workspace() : nullptr;
    const Task* task = (ws && app->selected_task_id) ? ws->find_task(*app->selected_task_id) : nullptr;
    const auto today = current_local_date(app);

    app->inspector_updating = true;
    if (task) {
        app->inspector_task_id = task->id;
        const auto lid = ws->lane_of(task->id);
        const Lane* lane = lid ? ws->find_lane(*lid) : nullptr;
        const auto bid = lid ? ws->board_of(*lid) : std::nullopt;
        const Board* b = bid ? ws->find_board(*bid) : nullptr;

        std::string meta = "#" + std::to_string(task->id.value) + "  |  " +
                           (b && ws->snapshot().boards.size() > 1 ? (b->name + " / ") : "") +
                           (lane ? lane->title : "?") + "  |  " + priority_label(task->priority);
        if (task->due_date) {
            const DueStatus ds = classify_due(task->due_date, today);
            meta += "\nDue: " + format_due(task->due_date, task->due_time);
            if (ds == DueStatus::Overdue) meta += " [OVERDUE]";
            else if (ds == DueStatus::Today) meta += " [TODAY]";
        }
        if (app->inspector_meta_label) {
            XmString xm = XmStringCreateLtoR(const_cast<char*>(meta.c_str()), XmFONTLIST_DEFAULT_TAG);
            XtVaSetValues(app->inspector_meta_label, XmNlabelString, xm, NULL);
            XmStringFree(xm);
        }
        if (app->inspector_audit_label) {
            const std::string audit =
                "Created:  " + format_modified_display(task->created_at.value) + " (" + task->created_by + ")\n" +
                "Modified: " + format_modified_display(task->modified_at.value) + " (" + task->modified_by + ")";
            XmString xa = XmStringCreateLtoR(const_cast<char*>(audit.c_str()), XmFONTLIST_DEFAULT_TAG);
            XtVaSetValues(app->inspector_audit_label, XmNlabelString, xa, NULL);
            XmStringFree(xa);
        }
        XmTextFieldSetString(app->inspector_title_field, const_cast<char*>(task->title.c_str()));
        XmTextSetString(app->inspector_details_text, const_cast<char*>(task->details.c_str()));
        XmTextSetString(app->inspector_note_text, const_cast<char*>(task->note.c_str()));
        XtSetSensitive(app->inspector_title_field, True);
        XtSetSensitive(app->inspector_details_text, True);
        XtSetSensitive(app->inspector_note_text, True);
    } else {
        app->inspector_task_id = std::nullopt;
        if (app->inspector_meta_label) {
            XmString xm = XmStringCreateLocalized(const_cast<char*>("No task selected"));
            XtVaSetValues(app->inspector_meta_label, XmNlabelString, xm, NULL);
            XmStringFree(xm);
        }
        if (app->inspector_audit_label) {
            XmString xa = XmStringCreateLocalized(const_cast<char*>("Select a task to view or edit details and notes."));
            XtVaSetValues(app->inspector_audit_label, XmNlabelString, xa, NULL);
            XmStringFree(xa);
        }
        XmTextFieldSetString(app->inspector_title_field, const_cast<char*>(""));
        XmTextSetString(app->inspector_details_text, const_cast<char*>(""));
        XmTextSetString(app->inspector_note_text, const_cast<char*>(""));
        XtSetSensitive(app->inspector_title_field, False);
        XtSetSensitive(app->inspector_details_text, False);
        XtSetSensitive(app->inspector_note_text, False);
    }
    app->inspector_dirty = false;
    app->inspector_updating = false;
    update_inspector_dirty_ui(app);
}

void cmd_inspector_apply(TodoGuiApp* app) {
    if (!app || !app->inspector_task_id || !app->controller->workspace()) return;
    const TaskId tid = *app->inspector_task_id;
    const Task* existing = app->controller->workspace()->find_task(tid);
    if (!existing) {
        show_message_dialog(app, XmDIALOG_WARNING, "Task No Longer Exists",
                            "Task #" + std::to_string(tid.value) +
                            " was removed or archived externally and cannot be updated.");
        app->inspector_dirty = false;
        rebuild_all_views(app);
        sync_inspector_from_selection(app, true);
        return;
    }

    char* raw_title = XmTextFieldGetString(app->inspector_title_field);
    char* raw_details = XmTextGetString(app->inspector_details_text);
    char* raw_note = XmTextGetString(app->inspector_note_text);
    TaskDraft draft;
    draft.title = raw_title ? trim_copy(raw_title) : "";
    draft.details = raw_details ? std::string(raw_details) : "";
    draft.note = raw_note ? std::string(raw_note) : "";
    if (raw_title) XtFree(raw_title);
    if (raw_details) XtFree(raw_details);
    if (raw_note) XtFree(raw_note);

    draft.priority = existing->priority;
    draft.due_date = existing->due_date;
    draft.due_time = existing->due_time;
    draft.color = existing->color;

    const TodoWorkspace before = *app->controller->workspace();
    const auto res = app->controller->edit_task(tid, std::move(draft));
    if (!res) {
        if (res.error.code == ControllerErrorCode::Conflict) {
            (void)app->controller->reload_if_changed();
            clear_undo_history(app);
            const bool still_exists = app->controller->workspace() &&
                                      app->controller->workspace()->find_task(tid) != nullptr;
            if (!still_exists) {
                app->inspector_dirty = false;
                rebuild_all_views(app);
                sync_inspector_from_selection(app, true);
                show_message_dialog(app, XmDIALOG_WARNING, "External Changes Detected",
                                    "Inspector Apply: Task #" + std::to_string(tid.value) +
                                    " was deleted or archived by another process.");
            } else {
                rebuild_all_views(app);
                show_message_dialog(app, XmDIALOG_WARNING, "External Changes Detected",
                                    "Inspector Apply: External changes were saved by another process.\n\n"
                                    "Click Apply again to overwrite with your inspector edits, or Revert to reload.");
            }
            return;
        }
        handle_controller_error(app, res.error, "Apply Inspector Changes");
        return;
    }
    if (res.value->changed) {
        push_undo_snapshot(app, before);
        set_transient_status(app, "Saved task #" + std::to_string(tid.value) + " from Inspector.");
    }
    app->inspector_dirty = false;
    rebuild_all_views(app);
    sync_inspector_from_selection(app, true);
}

void cmd_inspector_revert(TodoGuiApp* app) {
    if (!app) return;
    sync_inspector_from_selection(app, true);
    set_transient_status(app, "Reverted inspector changes.");
}

void cmd_set_inspector_visible(TodoGuiApp* app, bool visible) {
    if (!app) return;
    app->inspector_visible = visible;
    if (app->tb_inspector) XmToggleButtonSetState(app->tb_inspector, visible ? True : False, False);
    if (app->mi_view_inspector) XmToggleButtonGadgetSetState(app->mi_view_inspector, visible ? True : False, False);
    if (app->inspector_frame && app->main_view_pane) {
        if (visible) {
            XtManageChild(app->inspector_frame);
            XtVaSetValues(app->main_view_pane,
                          XmNrightAttachment, XmATTACH_WIDGET,
                          XmNrightWidget, app->inspector_frame,
                          XmNrightOffset, 6,
                          NULL);
            sync_inspector_from_selection(app, true);
        } else {
            XtVaSetValues(app->main_view_pane,
                          XmNrightAttachment, XmATTACH_FORM,
                          XmNrightOffset, 0,
                          NULL);
            XtUnmanageChild(app->inspector_frame);
        }
    }
    save_view_preferences(app);
}

void cmd_set_table_all_boards(TodoGuiApp* app, bool all_boards) {
    if (!app) return;
    app->table_all_boards = all_boards;
    if (app->tb_all_boards) XmToggleButtonSetState(app->tb_all_boards, all_boards ? True : False, False);
    if (app->mi_table_all_boards) XmToggleButtonGadgetSetState(app->mi_table_all_boards, all_boards ? True : False, False);
    save_view_preferences(app);
    if (app->view_mode == ViewMode::Table) {
        rebuild_table_view(app);
        update_action_sensitivity(app);
        update_detail_and_status(app);
    }
}

void cmd_set_compact_cards(TodoGuiApp* app, bool compact) {
    if (!app) return;
    app->compact_cards = compact;
    if (app->mi_compact_cards) XmToggleButtonGadgetSetState(app->mi_compact_cards, compact ? True : False, False);
    save_view_preferences(app);
    if (app->view_mode == ViewMode::Kanban) {
        rebuild_kanban_view(app);
    }
}

void cmd_set_view_mode(TodoGuiApp* app, ViewMode mode) {
    if (app->view_mode == ViewMode::Kanban && mode != ViewMode::Kanban) {
        save_current_board_view_state(app);
    } else if (app->view_mode == ViewMode::Table && app->table) {
        app->table_sort_column = ck_table_get_sort_column(app->table);
        app->table_sort_direction = ck_table_get_sort_direction(app->table);
    }
    app->view_mode = mode;
    if (app->btn_view_kanban) XmToggleButtonSetState(app->btn_view_kanban, mode == ViewMode::Kanban, False);
    if (app->btn_view_table) XmToggleButtonSetState(app->btn_view_table, mode == ViewMode::Table, False);
    if (app->mi_view_kanban) XmToggleButtonGadgetSetState(app->mi_view_kanban, mode == ViewMode::Kanban, False);
    if (app->mi_view_table) XmToggleButtonGadgetSetState(app->mi_view_table, mode == ViewMode::Table, False);
    if (app->tb_all_boards) XtSetSensitive(app->tb_all_boards, mode == ViewMode::Table ? True : False);

    if (mode == ViewMode::Kanban) {
        if (app->table_container) XtUnmanageChild(app->table_container);
        if (app->kanban_scroll) XtManageChild(app->kanban_scroll);
        rebuild_kanban_view(app);
    } else {
        if (app->kanban_scroll) XtUnmanageChild(app->kanban_scroll);
        if (app->table_container) XtManageChild(app->table_container);
        rebuild_table_view(app);
    }
    save_view_preferences(app);
    update_action_sensitivity(app);
    update_detail_and_status(app);
    sync_inspector_from_selection(app);
}

void cmd_show_about(TodoGuiApp* app) {
    if (app->about_shell && XtIsRealized(app->about_shell)) {
        XtPopup(app->about_shell, XtGrabNone);
        XRaiseWindow(XtDisplay(app->about_shell), XtWindow(app->about_shell));
        return;
    }
    Widget notebook = about_dialog_build(app->toplevel, "todoAboutShell", "About CK Todo", &app->about_shell);
    about_add_standard_pages(
        notebook, 1,
        "CK Todo",
        "CK Todo (ck-todo-gui)",
        "Native Motif Kanban & sortable table frontend compatible with ck-todo.\n"
        "Shares todo.json (schema v2), daily backups, internal archives,\n"
        "and optimistic concurrency with ckUtilities ck-todo.",
        True);
    XtPopup(app->about_shell, XtGrabNone);
}

// --- Table View Callbacks ----------------------------------------------------

const char* table_cell_text(void*, const void* entries, int row, int col, char* buf, size_t buf_len) {
    const auto* rows = static_cast<const TableRowItem*>(entries);
    if (!rows || row < 0) return "";
    const TableRowItem& r = rows[row];
    const char* s = "";
    switch (static_cast<TableColumn>(col)) {
        case TableColumn::Id: s = r.id_text.c_str(); break;
        case TableColumn::Title: s = r.title_display.c_str(); break;
        case TableColumn::Lane: s = r.lane_title.c_str(); break;
        case TableColumn::Priority: s = r.priority_text.c_str(); break;
        case TableColumn::Due: s = r.due_text.empty() ? "-" : r.due_text.c_str(); break;
        case TableColumn::Color: s = r.color_text.empty() ? "-" : r.color_text.c_str(); break;
        case TableColumn::Modified: s = r.modified_display.c_str(); break;
        case TableColumn::ModifiedBy: s = r.modified_by.c_str(); break;
        default: s = "-"; break;
    }
    if (buf && buf_len > 0) {
        std::snprintf(buf, buf_len, "%s", s);
        return buf;
    }
    return s;
}

Boolean table_cell_color(void* context, const void* entries, int row, int col, Pixel* out_fg) {
    auto* app = static_cast<TodoGuiApp*>(context);
    const auto* rows = static_cast<const TableRowItem*>(entries);
    if (!app || !rows || row < 0 || !out_fg) return False;
    const TableRowItem& r = rows[row];
    const Pixel def_fg = get_widget_fg(app->toplevel);
    switch (static_cast<TableColumn>(col)) {
        case TableColumn::Due:
            if (r.due_status == DueStatus::Overdue) {
                *out_fg = alloc_named_color(app->toplevel, "#c82828", def_fg);
                return True;
            }
            if (r.due_status == DueStatus::Today) {
                *out_fg = alloc_named_color(app->toplevel, "#9c6200", def_fg);
                return True;
            }
            return False;
        case TableColumn::Priority:
            if (r.priority == Priority::High) {
                *out_fg = alloc_named_color(app->toplevel, "#b82020", def_fg);
                return True;
            }
            if (r.priority == Priority::Low || r.priority == Priority::Idle) {
                *out_fg = alloc_named_color(app->toplevel, "#585c62", def_fg);
                return True;
            }
            return False;
        case TableColumn::Color:
            if (r.color) {
                const char* hex = nullptr;
                switch (*r.color) {
                    case TodoColor::Yellow: hex = "#8a6800"; break;
                    case TodoColor::LightGray: hex = "#5a5e64"; break;
                    case TodoColor::White: hex = "#686c72"; break;
                    case TodoColor::Cyan: hex = "#166878"; break;
                    default:
                        if (const ColorSpec* spec = find_color_spec(*r.color)) {
                            hex = spec->hex_rgb;
                        }
                        break;
                }
                if (hex) {
                    *out_fg = alloc_named_color(app->toplevel, hex, def_fg);
                    return True;
                }
            }
            return False;
        default:
            return False;
    }
}

double table_cell_number(void*, const void* entries, int row, int col, Boolean* has_value) {
    const auto* rows = static_cast<const TableRowItem*>(entries);
    if (!rows || row < 0) {
        if (has_value) *has_value = False;
        return 0.0;
    }
    if (static_cast<TableColumn>(col) == TableColumn::Id) {
        if (has_value) *has_value = True;
        return static_cast<double>(rows[row].task_id.value);
    }
    if (has_value) *has_value = False;
    return 0.0;
}

int table_sort_compare(void*, const void* entries, int left, int right, int col, TableSortDirection dir) {
    const auto* rows = static_cast<const TableRowItem*>(entries);
    if (!rows || left < 0 || right < 0) return 0;
    const bool asc = (dir != TABLE_SORT_DESCENDING);
    return compare_table_rows(rows[left], rows[right], static_cast<TableColumn>(col), asc);
}

void on_table_select(void* context, int entry_index) {
    auto* app = static_cast<TodoGuiApp*>(context);
    if (!app) return;
    if (app->filter_field && XmGetFocusWidget(app->toplevel) == app->filter_field && app->table) {
        if (Widget tw = ck_table_get_widget(app->table)) {
            XmProcessTraversal(tw, XmTRAVERSE_CURRENT);
        }
    }
    if (entry_index >= 0 && static_cast<std::size_t>(entry_index) < app->table_rows.size()) {
        app->selected_task_id = app->table_rows[static_cast<std::size_t>(entry_index)].task_id;
        app->selected_lane_id = app->table_rows[static_cast<std::size_t>(entry_index)].lane_id;
    } else {
        app->selected_task_id = std::nullopt;
    }
    update_action_sensitivity(app);
    update_detail_and_status(app);
}

void on_table_activate(void* context, int entry_index) {
    auto* app = static_cast<TodoGuiApp*>(context);
    if (!app || app->modal_depth > 0) return;
    if (entry_index >= 0 && static_cast<std::size_t>(entry_index) < app->table_rows.size()) {
        app->selected_task_id = app->table_rows[static_cast<std::size_t>(entry_index)].task_id;
        app->selected_lane_id = app->table_rows[static_cast<std::size_t>(entry_index)].lane_id;
        cmd_edit_selected_task(app);
    }
}

void on_table_context_menu(void* context, int entry_index, XButtonEvent* event) {
    auto* app = static_cast<TodoGuiApp*>(context);
    if (!app || app->modal_depth > 0 || !event) return;
    if (entry_index >= 0 && static_cast<std::size_t>(entry_index) < app->table_rows.size()) {
        const TaskId tid = app->table_rows[static_cast<std::size_t>(entry_index)].task_id;
        app->selected_task_id = tid;
        app->selected_lane_id = app->table_rows[static_cast<std::size_t>(entry_index)].lane_id;
        update_action_sensitivity(app);
        update_detail_and_status(app);
        show_task_context_menu(app, tid, event);
    }
}

void update_table_scrollbar(TodoGuiApp* app) {
    if (!app || !app->table || !app->table_scrollbar) return;
    const int total = static_cast<int>(app->table_rows.size());
    int page = ck_table_get_virtual_row_page_size(app->table);
    if (page <= 0) page = 1;
    const int slider_size = total > 0 ? (total < page ? total : page) : 1;
    const int max_start = total > page ? (total - page) : 0;
    const int maximum = max_start + slider_size;
    int value = app->table_row_start;
    if (value < 0) value = 0;
    if (value > max_start) value = max_start;
    XtVaSetValues(app->table_scrollbar,
                  XmNminimum, 0,
                  XmNmaximum, maximum,
                  XmNsliderSize, slider_size,
                  XmNvalue, value,
                  XmNincrement, 1,
                  XmNpageIncrement, page,
                  NULL);
}

void set_table_row_window(TodoGuiApp* app, int start) {
    if (!app || !app->table) return;
    const int total = static_cast<int>(app->table_rows.size());
    int page = ck_table_get_virtual_row_page_size(app->table);
    if (page <= 0) page = 1;
    const int max_start = total > page ? (total - page) : 0;
    if (start < 0) start = 0;
    if (start > max_start) start = max_start;
    app->table_row_start = start;
    ck_table_set_virtual_row_window(app->table, start);
    update_table_scrollbar(app);
}

void on_table_viewport_changed(void* context) {
    auto* app = static_cast<TodoGuiApp*>(context);
    if (!app || !app->table) return;
    app->table_row_start = ck_table_get_virtual_row_window(app->table);
    update_table_scrollbar(app);
}

void on_table_scroll(Widget, XtPointer client, XtPointer call) {
    auto* app = static_cast<TodoGuiApp*>(client);
    auto* cb = static_cast<XmScrollBarCallbackStruct*>(call);
    if (!app || !cb) return;
    set_table_row_window(app, cb->value);
}

// --- View Rebuilders ---------------------------------------------------------

void update_action_sensitivity(TodoGuiApp* app) {
    const TodoWorkspace* ws = (app && app->controller) ? app->controller->workspace() : nullptr;
    const Board* board = active_board(app);
    const bool has_task = app->selected_task_id.has_value();

    const bool multi_board = ws && ws->snapshot().boards.size() > 1;
    const bool multi_lane = board && board->lanes.size() > 1;

    bool can_move_left = false;
    bool can_move_right = false;
    bool can_move_up = false;
    bool can_move_down = false;

    if (has_task && ws) {
        const auto cur_lane_id = ws->lane_of(*app->selected_task_id);
        const auto owner_board_id = cur_lane_id ? ws->board_of(*cur_lane_id) : std::nullopt;
        const Board* task_board = owner_board_id ? ws->find_board(*owner_board_id) : board;
        if (cur_lane_id && task_board) {
            int lane_idx = -1;
            for (std::size_t i = 0; i < task_board->lanes.size(); ++i) {
                if (task_board->lanes[i].id == *cur_lane_id) {
                    lane_idx = static_cast<int>(i);
                    break;
                }
            }
            if (lane_idx >= 0) {
                can_move_left = (lane_idx > 0);
                can_move_right = (lane_idx + 1 < static_cast<int>(task_board->lanes.size()));
                const Lane& lane = task_board->lanes[static_cast<std::size_t>(lane_idx)];
                if (lane.sort == SortMode::Manual) {
                    for (std::size_t j = 0; j < lane.task_ids.size(); ++j) {
                        if (lane.task_ids[j] == *app->selected_task_id) {
                            can_move_up = (j > 0);
                            can_move_down = (j + 1 < lane.task_ids.size());
                            break;
                        }
                    }
                }
            }
        }
    }

    const Boolean task_sens = has_task ? True : False;
    const Boolean can_undo = !app->undo_stack.empty() ? True : False;
    const Boolean can_redo = !app->redo_stack.empty() ? True : False;

    if (app->tb_edit) XtSetSensitive(app->tb_edit, task_sens);
    if (app->tb_move) XtSetSensitive(app->tb_move, (has_task && (multi_lane || multi_board)) ? True : False);
    if (app->tb_archive) XtSetSensitive(app->tb_archive, task_sens);
    if (app->tb_delete) XtSetSensitive(app->tb_delete, task_sens);
    if (app->tb_undo) XtSetSensitive(app->tb_undo, can_undo);

    if (app->mi_prev_board) XtSetSensitive(app->mi_prev_board, multi_board ? True : False);
    if (app->mi_next_board) XtSetSensitive(app->mi_next_board, multi_board ? True : False);
    if (app->mi_merge_board) XtSetSensitive(app->mi_merge_board, multi_board ? True : False);
    if (app->mi_archive_board) XtSetSensitive(app->mi_archive_board, multi_board ? True : False);
    if (app->mi_merge_lane) XtSetSensitive(app->mi_merge_lane, multi_lane ? True : False);
    if (app->mi_archive_lane) XtSetSensitive(app->mi_archive_lane, multi_lane ? True : False);

    if (app->mi_undo) XtSetSensitive(app->mi_undo, can_undo);
    if (app->mi_redo) XtSetSensitive(app->mi_redo, can_redo);
    if (app->mi_edit) XtSetSensitive(app->mi_edit, task_sens);
    if (app->mi_move) XtSetSensitive(app->mi_move, (has_task && (multi_lane || multi_board)) ? True : False);
    if (app->mi_move_left) XtSetSensitive(app->mi_move_left, can_move_left ? True : False);
    if (app->mi_move_right) XtSetSensitive(app->mi_move_right, can_move_right ? True : False);
    if (app->mi_move_up) XtSetSensitive(app->mi_move_up, can_move_up ? True : False);
    if (app->mi_move_down) XtSetSensitive(app->mi_move_down, can_move_down ? True : False);
    if (app->mi_archive) XtSetSensitive(app->mi_archive, task_sens);
    if (app->mi_delete) XtSetSensitive(app->mi_delete, task_sens);
}

void update_filter_badge(TodoGuiApp* app) {
    if (!app || !app->filter_count_label) return;
    const Board* board = active_board(app);
    const TodoWorkspace* ws = (app->controller) ? app->controller->workspace() : nullptr;
    std::string badge;
    if (app->filter.active() && ws) {
        if (app->view_mode == ViewMode::Table && app->table_all_boards) {
            const TaskUrgencyCounts wc = summarize_workspace_tasks(*ws, current_local_date(app));
            badge = std::to_string(app->table_rows.size()) + "/" + std::to_string(wc.total);
        } else if (board) {
            const TaskUrgencyCounts bc = summarize_board_tasks(*ws, board->id, app->filter, current_local_date(app));
            badge = std::to_string(bc.visible) + "/" + std::to_string(bc.total);
        }
    }
    XmString x = XmStringCreateLocalized(const_cast<char*>(badge.c_str()));
    XtVaSetValues(app->filter_count_label, XmNlabelString, x, NULL);
    XmStringFree(x);
}

void update_detail_and_status(TodoGuiApp* app) {
    const Board* board = active_board(app);
    const TodoWorkspace* ws = app->controller ? app->controller->workspace() : nullptr;
    const auto today = current_local_date(app);

    update_filter_badge(app);

    // Detail bar
    if (app->detail_label) {
        std::string detail_txt;
        if (ws && app->selected_task_id) {
            if (const Task* t = ws->find_task(*app->selected_task_id)) {
                const auto lid = ws->lane_of(t->id);
                const Lane* l = lid ? ws->find_lane(*lid) : nullptr;
                const char* pfx = priority_card_prefix(t->priority);
                detail_txt = "#" + std::to_string(t->id.value) + " " +
                             (pfx[0] ? (std::string(pfx) + " ") : std::string()) +
                             truncate_line(t->title, 56);
                if (l) detail_txt += "  |  Lane: " + l->title;
                if (t->due_date) {
                    const DueStatus ds = classify_due(t->due_date, today);
                    detail_txt += "  |  Due: " + format_due(t->due_date, t->due_time);
                    if (ds == DueStatus::Overdue) detail_txt += " [OVERDUE]";
                    else if (ds == DueStatus::Today) detail_txt += " [TODAY]";
                }
                if (!t->details.empty()) detail_txt += "  |  " + truncate_line(t->details, 46);
                if (!t->note.empty()) detail_txt += "  |  [Note]";
            }
        }
        if (detail_txt.empty()) {
            detail_txt = (app->view_mode == ViewMode::Kanban)
                             ? "Click a task to select, right-click for actions, drag between lanes to move, double-click or Return to edit."
                             : "Click a column header to sort, double-click or Return to edit, right-click for actions, scroll wheel to browse.";
        }
        XmString x = XmStringCreateLocalized(const_cast<char*>(detail_txt.c_str()));
        XtVaSetValues(app->detail_label, XmNlabelString, x, NULL);
        XmStringFree(x);
    }

    // Status bar
    if (app->status_label) {
        std::string status;
        if (!app->status_override.empty()) {
            status = app->status_override;
        } else if (ws && app->view_mode == ViewMode::Table && app->table_all_boards) {
            const TaskUrgencyCounts wc = summarize_workspace_tasks(*ws, today);
            status = (app->demo_mode ? "[DEMO] " : "") + std::string("All Boards (") +
                     std::to_string(ws->snapshot().boards.size()) + " boards, ";
            if (app->filter.active()) {
                status += std::to_string(app->table_rows.size()) + "/" + std::to_string(wc.total) + " tasks";
            } else {
                status += std::to_string(wc.total) + " tasks";
            }
            if (wc.overdue > 0) status += " | " + std::to_string(wc.overdue) + " overdue";
            if (wc.today > 0) status += " | " + std::to_string(wc.today) + " today";
            status += ")";
            if (!app->demo_mode) status += "  |  " + app->data_directory;
        } else if (board && ws) {
            const TaskUrgencyCounts bc = summarize_board_tasks(*ws, board->id, app->filter, today);
            status = (app->demo_mode ? "[DEMO] " : "") + std::string("Board: ") + board->name +
                     " (" + std::to_string(board->lanes.size()) + " lanes, ";
            if (app->filter.active()) {
                status += std::to_string(bc.visible) + "/" + std::to_string(bc.total) + " tasks";
            } else {
                status += std::to_string(bc.total) + " tasks";
            }
            if (bc.overdue > 0) status += " | " + std::to_string(bc.overdue) + " overdue";
            if (bc.today > 0) status += " | " + std::to_string(bc.today) + " today";
            status += ")";
            if (!app->filter.query.empty()) {
                status += "  |  Filter: \"" + app->filter.query + "\"";
            }
            if (!app->demo_mode) {
                status += "  |  " + app->data_directory;
            }
        } else {
            status = app->workspace_desc;
        }
        XmString x = XmStringCreateLocalized(const_cast<char*>(status.c_str()));
        XtVaSetValues(app->status_label, XmNlabelString, x, NULL);
        XmStringFree(x);
    }

    sync_inspector_from_selection(app);
}

void rebuild_board_selector(TodoGuiApp* app) {
    if (!app->board_pulldown || !app->board_option_menu || !app->controller->workspace()) return;

    // Destroy old pulldown children (copy WidgetList first because XtDestroyWidget mutates it)
    WidgetList children = nullptr;
    Cardinal num_children = 0;
    XtVaGetValues(app->board_pulldown, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    std::vector<Widget> old_children(children, children + num_children);
    for (Widget child : old_children) {
        if (XtIsManaged(child)) XtUnmanageChild(child);
        XtDestroyWidget(child);
    }

    const auto& boards = app->controller->workspace()->snapshot().boards;
    Widget active_btn = nullptr;
    for (const auto& b : boards) {
        XmString xname = XmStringCreateLocalized(const_cast<char*>(b.name.c_str()));
        Widget btn = XtVaCreateManagedWidget("boardMenuItem", xmPushButtonGadgetClass, app->board_pulldown,
                                             XmNlabelString, xname, NULL);
        XmStringFree(xname);
        struct BoardPickCtx { TodoGuiApp* app; BoardId id; };
        auto* ctx = new BoardPickCtx{app, b.id};
        XtAddCallback(btn, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* p = static_cast<BoardPickCtx*>(c);
                          cmd_switch_board(p->app, p->id);
                      },
                      ctx);
        XtAddCallback(btn, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<BoardPickCtx*>(c); },
                      ctx);
        if (b.id == app->active_board_id) active_btn = btn;
    }
    if (active_btn) {
        XtVaSetValues(app->board_option_menu, XmNmenuHistory, active_btn, NULL);
        if (Widget opt_btn = XmOptionButtonGadget(app->board_option_menu)) {
            const Board* b = active_board(app);
            if (b) {
                XmString xlbl = XmStringCreateLocalized(const_cast<char*>(b->name.c_str()));
                XtVaSetValues(opt_btn, XmNlabelString, xlbl, NULL);
                XmStringFree(xlbl);
            }
        }
    }
}

void destroy_active_popup_menu(TodoGuiApp* app) {
    if (!app || !app->active_popup_menu) return;
    Widget shell = XtParent(app->active_popup_menu);
    app->active_popup_menu = nullptr;
    if (shell) XtDestroyWidget(shell);
}

void show_task_context_menu(TodoGuiApp* app, TaskId task_id, XButtonEvent* event) {
    if (!app || !event || !app->main_form || !app->controller->workspace()) return;
    const TodoWorkspace* ws = app->controller->workspace();
    const Task* task = ws->find_task(task_id);
    if (!task) return;
    const auto cur_lane = ws->lane_of(task_id);
    const Board* board = active_board(app);
    if (cur_lane) {
        if (const auto bid = ws->board_of(*cur_lane)) {
            if (const Board* owner = ws->find_board(*bid)) board = owner;
        }
    }
    if (!board) return;

    destroy_active_popup_menu(app);

    Arg pargs[2];
    int pn = 0;
    XtSetArg(pargs[pn], XmNpopupEnabled, XmPOPUP_DISABLED); ++pn;
    Widget popup = XmCreatePopupMenu(app->main_form, const_cast<char*>("taskContextMenu"), pargs, pn);
    app->active_popup_menu = popup;

    auto add_task_item = [&](Widget menu, const char* name, const char* label,
                             void (*fn)(TodoGuiApp*, TaskId)) {
        XmString x = XmStringCreateLocalized(const_cast<char*>(label));
        Widget btn = XtVaCreateManagedWidget(name, xmPushButtonGadgetClass, menu,
                                             XmNlabelString, x, NULL);
        XmStringFree(x);
        struct Ctx { TodoGuiApp* app; TaskId id; void (*fn)(TodoGuiApp*, TaskId); };
        auto* ctx = new Ctx{app, task_id, fn};
        XtAddCallback(btn, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* p = static_cast<Ctx*>(c);
                          p->fn(p->app, p->id);
                      }, ctx);
        XtAddCallback(btn, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<Ctx*>(c); }, ctx);
        return btn;
    };

    add_task_item(popup, "ctxEditTask", "Edit Task...",
                  [](TodoGuiApp* a, TaskId tid) {
                      a->selected_task_id = tid;
                      cmd_edit_selected_task(a);
                  });

    // Priority submenu
    Widget prio_sub = XmCreatePulldownMenu(popup, const_cast<char*>("ctxPrioMenu"), nullptr, 0);
    XmString xprio = XmStringCreateLocalized(const_cast<char*>("Priority"));
    XtVaCreateManagedWidget("ctxPrioCascade", xmCascadeButtonWidgetClass, popup,
                            XmNlabelString, xprio, XmNsubMenuId, prio_sub, NULL);
    XmStringFree(xprio);
    constexpr Priority kPrios[4] = {Priority::High, Priority::Normal, Priority::Low, Priority::Idle};
    for (Priority p : kPrios) {
        XmString xp = XmStringCreateLocalized(const_cast<char*>(priority_label(p)));
        Widget tb = XtVaCreateManagedWidget("ctxPrioItem", xmToggleButtonGadgetClass, prio_sub,
                                            XmNlabelString, xp,
                                            XmNindicatorType, XmONE_OF_MANY,
                                            XmNset, (task->priority == p) ? True : False,
                                            NULL);
        XmStringFree(xp);
        struct PrioCtx { TodoGuiApp* app; TaskId id; Priority prio; };
        auto* pctx = new PrioCtx{app, task_id, p};
        XtAddCallback(tb, XmNvalueChangedCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<PrioCtx*>(c);
                          cmd_quick_set_task_priority(ctx->app, ctx->id, ctx->prio);
                      }, pctx);
        XtAddCallback(tb, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<PrioCtx*>(c); }, pctx);
    }

    // Due Date presets submenu
    Widget due_sub = XmCreatePulldownMenu(popup, const_cast<char*>("ctxDueMenu"), nullptr, 0);
    XmString xdue = XmStringCreateLocalized(const_cast<char*>("Due Date"));
    XtVaCreateManagedWidget("ctxDueCascade", xmCascadeButtonWidgetClass, popup,
                            XmNlabelString, xdue, XmNsubMenuId, due_sub, NULL);
    XmStringFree(xdue);
    auto add_due_item = [&](const char* label, DuePreset preset) {
        XmString xd = XmStringCreateLocalized(const_cast<char*>(label));
        Widget db = XtVaCreateManagedWidget("ctxDueItem", xmPushButtonGadgetClass, due_sub,
                                            XmNlabelString, xd, NULL);
        XmStringFree(xd);
        struct DueCtx { TodoGuiApp* app; TaskId tid; DuePreset preset; };
        auto* dctx = new DueCtx{app, task_id, preset};
        XtAddCallback(db, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<DueCtx*>(c);
                          cmd_quick_set_task_due_preset(ctx->app, ctx->tid, ctx->preset);
                      }, dctx);
        XtAddCallback(db, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<DueCtx*>(c); }, dctx);
    };
    add_due_item("Today", DuePreset::Today);
    add_due_item("Tomorrow", DuePreset::Tomorrow);
    add_due_item("+7 Days", DuePreset::Plus7Days);
    add_due_item("Next Monday", DuePreset::NextMonday);
    XtVaCreateManagedWidget("ctxDueSep", xmSeparatorGadgetClass, due_sub, NULL);
    add_due_item("Clear Due Date", DuePreset::Clear);

    // Move to Lane submenu (lanes on owning board)
    Widget lane_sub = XmCreatePulldownMenu(popup, const_cast<char*>("ctxMoveLaneMenu"), nullptr, 0);
    XmString xmove = XmStringCreateLocalized(const_cast<char*>("Move to Lane"));
    Widget move_cas = XtVaCreateManagedWidget("ctxMoveLaneCascade", xmCascadeButtonWidgetClass, popup,
                                              XmNlabelString, xmove, XmNsubMenuId, lane_sub, NULL);
    XmStringFree(xmove);
    if (board->lanes.size() <= 1) {
        XtSetSensitive(move_cas, False);
    } else {
        for (const Lane& lane : board->lanes) {
            XmString xl = XmStringCreateLocalized(const_cast<char*>(lane.title.c_str()));
            Widget lb = XtVaCreateManagedWidget("ctxLaneItem", xmPushButtonGadgetClass, lane_sub,
                                                XmNlabelString, xl,
                                                XmNsensitive, (!cur_lane || lane.id != *cur_lane) ? True : False,
                                                NULL);
            XmStringFree(xl);
            struct MoveCtx { TodoGuiApp* app; TaskId tid; LaneId lid; };
            auto* mctx = new MoveCtx{app, task_id, lane.id};
            XtAddCallback(lb, XmNactivateCallback,
                          [](Widget, XtPointer c, XtPointer) {
                              auto* ctx = static_cast<MoveCtx*>(c);
                              cmd_quick_move_task_to_lane(ctx->app, ctx->tid, ctx->lid);
                          }, mctx);
            XtAddCallback(lb, XmNdestroyCallback,
                          [](Widget, XtPointer c, XtPointer) { delete static_cast<MoveCtx*>(c); }, mctx);
        }
    }

    // Move to Board submenu (when multiple boards exist)
    if (ws->snapshot().boards.size() > 1) {
        Widget boards_sub = XmCreatePulldownMenu(popup, const_cast<char*>("ctxMoveBoardMenu"), nullptr, 0);
        XmString xmb = XmStringCreateLocalized(const_cast<char*>("Move to Board"));
        XtVaCreateManagedWidget("ctxMoveBoardCascade", xmCascadeButtonWidgetClass, popup,
                                XmNlabelString, xmb, XmNsubMenuId, boards_sub, NULL);
        XmStringFree(xmb);
        for (const Board& other : ws->snapshot().boards) {
            if (other.id == board->id) continue;
            Widget other_sub = XmCreatePulldownMenu(boards_sub, const_cast<char*>("ctxOtherBoardSub"), nullptr, 0);
            XmString xob = XmStringCreateLocalized(const_cast<char*>(other.name.c_str()));
            XtVaCreateManagedWidget("ctxOtherBoardCas", xmCascadeButtonWidgetClass, boards_sub,
                                    XmNlabelString, xob, XmNsubMenuId, other_sub, NULL);
            XmStringFree(xob);
            for (const Lane& ol : other.lanes) {
                XmString xol = XmStringCreateLocalized(const_cast<char*>(ol.title.c_str()));
                Widget olb = XtVaCreateManagedWidget("ctxOtherLaneItem", xmPushButtonGadgetClass, other_sub,
                                                     XmNlabelString, xol, NULL);
                XmStringFree(xol);
                struct MoveCtx { TodoGuiApp* app; TaskId tid; LaneId lid; };
                auto* mctx = new MoveCtx{app, task_id, ol.id};
                XtAddCallback(olb, XmNactivateCallback,
                              [](Widget, XtPointer c, XtPointer) {
                                  auto* ctx = static_cast<MoveCtx*>(c);
                                  cmd_quick_move_task_to_lane(ctx->app, ctx->tid, ctx->lid);
                              }, mctx);
                XtAddCallback(olb, XmNdestroyCallback,
                              [](Widget, XtPointer c, XtPointer) { delete static_cast<MoveCtx*>(c); }, mctx);
            }
        }
    }

    // Set Color submenu
    Widget col_sub = XmCreatePulldownMenu(popup, const_cast<char*>("ctxColorMenu"), nullptr, 0);
    XmString xcol = XmStringCreateLocalized(const_cast<char*>("Set Color"));
    XtVaCreateManagedWidget("ctxColorCascade", xmCascadeButtonWidgetClass, popup,
                            XmNlabelString, xcol, XmNsubMenuId, col_sub, NULL);
    XmStringFree(xcol);
    auto add_color_item = [&](const char* label, std::optional<TodoColor> col_val) {
        XmString xc = XmStringCreateLocalized(const_cast<char*>(label));
        Widget cb = XtVaCreateManagedWidget("ctxColorItem", xmToggleButtonGadgetClass, col_sub,
                                            XmNlabelString, xc,
                                            XmNindicatorType, XmONE_OF_MANY,
                                            XmNset, (task->color == col_val) ? True : False,
                                            NULL);
        XmStringFree(xc);
        struct ColCtx { TodoGuiApp* app; TaskId tid; std::optional<TodoColor> color; };
        auto* cctx = new ColCtx{app, task_id, col_val};
        XtAddCallback(cb, XmNvalueChangedCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<ColCtx*>(c);
                          cmd_quick_set_task_color(ctx->app, ctx->tid, ctx->color);
                      }, cctx);
        XtAddCallback(cb, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<ColCtx*>(c); }, cctx);
    };
    add_color_item("None", std::nullopt);
    for (const auto& spec : all_color_specs()) {
        add_color_item(spec.label, spec.color);
    }

    XtVaCreateManagedWidget("ctxTaskSep0", xmSeparatorGadgetClass, popup, NULL);

    add_task_item(popup, "ctxDuplicateTask", "Duplicate Task",
                  [](TodoGuiApp* a, TaskId tid) { cmd_duplicate_task(a, tid); });
    add_task_item(popup, "ctxCopyTitle", "Copy Title",
                  [](TodoGuiApp* a, TaskId tid) {
                      if (const Task* t = a->controller->workspace()->find_task(tid)) {
                          copy_text_to_clipboard(a, t->title, "task title");
                      }
                  });
    if (!task->note.empty()) {
        add_task_item(popup, "ctxCopyNote", "Copy Note",
                      [](TodoGuiApp* a, TaskId tid) {
                          if (const Task* t = a->controller->workspace()->find_task(tid)) {
                              copy_text_to_clipboard(a, t->note, "task note");
                          }
                      });
    }

    XtVaCreateManagedWidget("ctxTaskSep", xmSeparatorGadgetClass, popup, NULL);

    add_task_item(popup, "ctxArchiveTask", "Archive Task...",
                  [](TodoGuiApp* a, TaskId tid) {
                      a->selected_task_id = tid;
                      cmd_archive_selected_task(a);
                  });
    add_task_item(popup, "ctxDeleteTask", "Delete Task...",
                  [](TodoGuiApp* a, TaskId tid) {
                      a->selected_task_id = tid;
                      cmd_delete_selected_task(a);
                  });

    XmMenuPosition(popup, event);
    XtManageChild(popup);
}

void show_lane_popup_menu(TodoGuiApp* app, Widget anchor, LaneId lane_id, XButtonEvent* event) {
    if (!app || !app->main_form || !app->controller->workspace()) return;
    const Lane* lane = app->controller->workspace()->find_lane(lane_id);
    const Board* board = active_board(app);
    if (!lane || !board) return;
    app->selected_lane_id = lane_id;
    update_kanban_selection_visuals(app);
    update_action_sensitivity(app);

    destroy_active_popup_menu(app);

    Arg pargs[4];
    int pn = 0;
    XtSetArg(pargs[pn], XmNpopupEnabled, XmPOPUP_DISABLED); ++pn;
    XtSetArg(pargs[pn], XmNwhichButton, event ? event->button : Button1); ++pn;
    Widget popup = XmCreatePopupMenu(app->main_form, const_cast<char*>("laneContextMenu"), pargs, pn);
    app->active_popup_menu = popup;

    auto add_lane_item = [&](const char* name, const std::string& label, bool sensitive,
                             void (*fn)(TodoGuiApp*, LaneId)) {
        XmString x = XmStringCreateLocalized(const_cast<char*>(label.c_str()));
        Widget btn = XtVaCreateManagedWidget(name, xmPushButtonGadgetClass, popup,
                                             XmNlabelString, x,
                                             XmNsensitive, sensitive ? True : False,
                                             NULL);
        XmStringFree(x);
        struct Ctx { TodoGuiApp* app; LaneId lid; void (*fn)(TodoGuiApp*, LaneId); };
        auto* ctx = new Ctx{app, lane_id, fn};
        XtAddCallback(btn, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* p = static_cast<Ctx*>(c);
                          p->fn(p->app, p->lid);
                      }, ctx);
        XtAddCallback(btn, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<Ctx*>(c); }, ctx);
    };

    int lane_idx = -1;
    for (std::size_t i = 0; i < board->lanes.size(); ++i) {
        if (board->lanes[i].id == lane_id) {
            lane_idx = static_cast<int>(i);
            break;
        }
    }
    const bool multi_lane = board->lanes.size() > 1;
    const bool can_move_left = (lane_idx > 0);
    const bool can_move_right = (lane_idx >= 0 && lane_idx + 1 < static_cast<int>(board->lanes.size()));
    const bool is_collapsed = (app->collapsed_lanes.count(lane_id.value) > 0);
    const bool has_tasks = !lane->task_ids.empty();

    add_lane_item("ctxLaneAddTask", "Add Task...", true,
                  [](TodoGuiApp* a, LaneId lid) { cmd_new_task(a, lid); });
    add_lane_item("ctxLaneRename", "Rename Lane...", true,
                  [](TodoGuiApp* a, LaneId lid) { cmd_rename_lane(a, lid); });

    // Inline Color cascade submenu
    Widget lcol_sub = XmCreatePulldownMenu(popup, const_cast<char*>("ctxLaneColorSub"), nullptr, 0);
    XmString xlcol = XmStringCreateLocalized(const_cast<char*>("Color"));
    XtVaCreateManagedWidget("ctxLaneColorCascade", xmCascadeButtonWidgetClass, popup,
                            XmNlabelString, xlcol, XmNsubMenuId, lcol_sub, NULL);
    XmStringFree(xlcol);
    auto add_lane_color_item = [&](const char* label, std::optional<TodoColor> col_val) {
        XmString xc = XmStringCreateLocalized(const_cast<char*>(label));
        Widget cb = XtVaCreateManagedWidget("ctxLaneColorItem", xmToggleButtonGadgetClass, lcol_sub,
                                            XmNlabelString, xc,
                                            XmNindicatorType, XmONE_OF_MANY,
                                            XmNset, (lane->color == col_val) ? True : False,
                                            NULL);
        XmStringFree(xc);
        struct LColCtx { TodoGuiApp* app; LaneId lid; std::optional<TodoColor> color; };
        auto* cctx = new LColCtx{app, lane_id, col_val};
        XtAddCallback(cb, XmNvalueChangedCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<LColCtx*>(c);
                          cmd_quick_set_lane_color(ctx->app, ctx->lid, ctx->color);
                      }, cctx);
        XtAddCallback(cb, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<LColCtx*>(c); }, cctx);
    };
    add_lane_color_item("None", std::nullopt);
    for (const auto& spec : all_color_specs()) {
        add_lane_color_item(spec.label, spec.color);
    }

    // Inline Sort Order cascade submenu
    Widget lsort_sub = XmCreatePulldownMenu(popup, const_cast<char*>("ctxLaneSortSub"), nullptr, 0);
    XmString xlsort = XmStringCreateLocalized(const_cast<char*>("Sort Order"));
    XtVaCreateManagedWidget("ctxLaneSortCascade", xmCascadeButtonWidgetClass, popup,
                            XmNlabelString, xlsort, XmNsubMenuId, lsort_sub, NULL);
    XmStringFree(xlsort);
    constexpr SortMode kSorts[6] = {
        SortMode::Manual, SortMode::Color, SortMode::Due,
        SortMode::Created, SortMode::Modified, SortMode::Priority,
    };
    for (SortMode sm : kSorts) {
        XmString xs = XmStringCreateLocalized(const_cast<char*>(sort_mode_label(sm)));
        Widget sb = XtVaCreateManagedWidget("ctxLaneSortItem", xmToggleButtonGadgetClass, lsort_sub,
                                            XmNlabelString, xs,
                                            XmNindicatorType, XmONE_OF_MANY,
                                            XmNset, (lane->sort == sm) ? True : False,
                                            NULL);
        XmStringFree(xs);
        struct LSortCtx { TodoGuiApp* app; LaneId lid; SortMode sort; };
        auto* sctx = new LSortCtx{app, lane_id, sm};
        XtAddCallback(sb, XmNvalueChangedCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* ctx = static_cast<LSortCtx*>(c);
                          cmd_quick_set_lane_sort(ctx->app, ctx->lid, ctx->sort);
                      }, sctx);
        XtAddCallback(sb, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<LSortCtx*>(c); }, sctx);
    }

    XtVaCreateManagedWidget("ctxLaneSep0", xmSeparatorGadgetClass, popup, NULL);

    add_lane_item("ctxLaneMoveLeft", "Move Lane Left", can_move_left,
                  [](TodoGuiApp* a, LaneId lid) { cmd_move_lane(a, lid, -1); });
    add_lane_item("ctxLaneMoveRight", "Move Lane Right", can_move_right,
                  [](TodoGuiApp* a, LaneId lid) { cmd_move_lane(a, lid, 1); });
    add_lane_item("ctxLaneCollapse", is_collapsed ? "Expand Lane" : "Collapse Lane", true,
                  [](TodoGuiApp* a, LaneId lid) { cmd_toggle_lane_collapsed(a, lid); });
    add_lane_item("ctxLaneMerge", "Merge Lane Into...", multi_lane,
                  [](TodoGuiApp* a, LaneId lid) { cmd_merge_lane(a, lid); });

    XtVaCreateManagedWidget("ctxLaneSep", xmSeparatorGadgetClass, popup, NULL);

    add_lane_item("ctxLaneArchiveTasks", "Archive All Tasks in Lane...", has_tasks,
                  [](TodoGuiApp* a, LaneId lid) { cmd_archive_lane_tasks(a, lid); });
    add_lane_item("ctxLaneArchive", "Archive Lane...", multi_lane,
                  [](TodoGuiApp* a, LaneId lid) { cmd_archive_lane(a, lid); });

    XButtonEvent synth{};
    XButtonEvent* pos_ev = event;
    if (!pos_ev && anchor && XtIsRealized(anchor)) {
        Position rx = 0, ry = 0;
        Dimension ah = 0;
        XtTranslateCoords(anchor, 0, 0, &rx, &ry);
        XtVaGetValues(anchor, XmNheight, &ah, NULL);
        synth.type = ButtonPress;
        synth.display = XtDisplay(anchor);
        synth.window = XtWindow(anchor);
        synth.root = RootWindowOfScreen(XtScreen(anchor));
        synth.x_root = static_cast<int>(rx);
        synth.y_root = static_cast<int>(ry) + static_cast<int>(ah);
        synth.button = Button1;
        pos_ev = &synth;
    }
    if (pos_ev) {
        XmMenuPosition(popup, pos_ev);
    }
    XtManageChild(popup);
}

void on_lane_header_event(Widget w, XtPointer client, XEvent* event, Boolean*) {
    struct LaneHdrCtx { TodoGuiApp* app; LaneId id; };
    auto* ctx = static_cast<LaneHdrCtx*>(client);
    if (!ctx || !ctx->app || ctx->app->modal_depth > 0 || !event) return;
    if (event->type == ButtonPress && event->xbutton.button == Button3) {
        show_lane_popup_menu(ctx->app, w, ctx->id, &event->xbutton);
    } else if (event->type == ButtonPress && event->xbutton.button == Button1) {
        ctx->app->selected_lane_id = ctx->id;
        update_kanban_selection_visuals(ctx->app);
        update_action_sensitivity(ctx->app);
        update_detail_and_status(ctx->app);
    }
}

void on_lane_scroll_wheel(Widget, XtPointer client, XEvent* event, Boolean*) {
    struct LaneWheelCtx { TodoGuiApp* app; LaneId id; };
    auto* ctx = static_cast<LaneWheelCtx*>(client);
    if (!ctx || !ctx->app || !event || event->type != ButtonPress) return;
    if (event->xbutton.button == Button4 || event->xbutton.button == Button5) {
        scroll_lane_wheel(ctx->app, ctx->id, event->xbutton.button);
    }
}

Dimension compute_kanban_lane_height(TodoGuiApp* app) {
    Dimension min_lane_h = 440;
    if (app && app->kanban_scroll && XtIsRealized(app->kanban_scroll)) {
        Dimension scroll_h = 0;
        XtVaGetValues(app->kanban_scroll, XmNheight, &scroll_h, NULL);
        if (scroll_h > 80) {
            // Leave room for horizontal scrollbar, kanban_row margins, and lane frame border/shadow
            // so the outer kanban_scroll never spawns a redundant vertical scrollbar.
            min_lane_h = static_cast<Dimension>(scroll_h - 52);
        }
    }
    return min_lane_h;
}

void on_kanban_resize_timer(XtPointer client, XtIntervalId*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app) return;
    app->resize_debounce_timer = 0;
    if (app->shutting_down) return;
    const Dimension target_h = compute_kanban_lane_height(app);
    for (auto& lv : app->lane_views) {
        if (!lv.col_form) continue;
        Dimension cur_h = 0;
        XtVaGetValues(lv.col_form, XmNheight, &cur_h, NULL);
        if (std::abs(static_cast<int>(cur_h) - static_cast<int>(target_h)) > 4) {
            XtVaSetValues(lv.col_form, XmNheight, target_h, NULL);
        }
    }
}

void on_kanban_scroll_resize(Widget, XtPointer client, XEvent* event, Boolean*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app || app->shutting_down || !event || event->type != ConfigureNotify) return;
    if (app->resize_debounce_timer) {
        XtRemoveTimeOut(app->resize_debounce_timer);
        app->resize_debounce_timer = 0;
    }
    if (app->app_ctx) {
        app->resize_debounce_timer = XtAppAddTimeOut(app->app_ctx, kResizeDebounceMs, on_kanban_resize_timer, app);
    }
}

void rebuild_kanban_view(TodoGuiApp* app) {
    if (!app->kanban_row || !app->controller->workspace()) return;

    // Preserve current scroll positions before tearing down lane widgets
    if (!app->lane_views.empty() && app->lane_views_board_id.value != 0) {
        save_current_board_view_state(app);
    }
    if (app->scroll_restore_timer) {
        XtRemoveTimeOut(app->scroll_restore_timer);
        app->scroll_restore_timer = 0;
    }

    // Destroy existing lane columns (copy WidgetList first because XtDestroyWidget mutates it)
    WidgetList children = nullptr;
    Cardinal num_children = 0;
    XtVaGetValues(app->kanban_row, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    std::vector<Widget> old_children(children, children + num_children);
    for (Widget child : old_children) {
        if (XtIsManaged(child)) XtUnmanageChild(child);
        XtDestroyWidget(child);
    }
    app->lane_views.clear();
    app->lane_views_board_id = {};

    const Board* board = active_board(app);
    if (!board) return;
    app->lane_views_board_id = board->id;
    const TodoWorkspace* ws = app->controller->workspace();
    const auto today = current_local_date(app);

    auto blend_pixel = [](Widget w, Pixel a, Pixel b, double t) -> Pixel {
        if (!w) return a;
        Display* dpy = XtDisplay(w);
        Colormap cmap = DefaultColormapOfScreen(XtScreen(w));
        XColor ca{}, cb{}, out{};
        ca.pixel = a;
        cb.pixel = b;
        XQueryColor(dpy, cmap, &ca);
        XQueryColor(dpy, cmap, &cb);
        out.red = static_cast<unsigned short>(ca.red + (cb.red - ca.red) * t);
        out.green = static_cast<unsigned short>(ca.green + (cb.green - ca.green) * t);
        out.blue = static_cast<unsigned short>(ca.blue + (cb.blue - ca.blue) * t);
        out.flags = DoRed | DoGreen | DoBlue;
        return XAllocColor(dpy, cmap, &out) ? out.pixel : a;
    };

    Pixel default_bg = get_widget_bg(app->kanban_row);
    Pixel default_fg = get_widget_fg(app->kanban_row);
    Pixel sel_px = alloc_named_color(app->toplevel, "#3568c8", default_fg);
    Pixel active_lane_px = alloc_named_color(app->toplevel, "#5d82b8", sel_px);
    Pixel active_hdr_bg = blend_pixel(app->toplevel, default_bg, sel_px, 0.22);
    Pixel overdue_px = alloc_named_color(app->toplevel, "#c82828", default_fg);
    Pixel today_px = alloc_named_color(app->toplevel, "#9c6200", default_fg);
    Pixel high_px = alloc_named_color(app->toplevel, "#b82020", default_fg);
    Pixel muted_px = blend_pixel(app->toplevel, default_bg, default_fg, 0.55);

    const Dimension lane_h = compute_kanban_lane_height(app);

    for (const Lane& lane : board->lanes) {
        const auto ordered = ws->ordered_tasks(lane.id);
        const std::vector<TaskId>& ids = ordered ? *ordered.value : lane.task_ids;

        std::vector<const Task*> visible_tasks;
        for (const TaskId tid : ids) {
            const Task* t = ws->find_task(tid);
            if (t && task_matches_filter(*t, lane.title, app->filter, today)) {
                visible_tasks.push_back(t);
            }
        }
        const TaskUrgencyCounts lc = summarize_lane_tasks(*ws, lane.id, app->filter, today);
        const bool is_active_lane = app->selected_lane_id && *app->selected_lane_id == lane.id;
        const bool is_collapsed = (app->collapsed_lanes.count(lane.id.value) > 0);

        LaneColumnView lv;
        lv.lane_id = lane.id;
        lv.collapsed = is_collapsed;
        lv.normal_border_pixel = default_bg;

        Pixel hdr_bg = is_active_lane ? active_hdr_bg : default_bg;
        Pixel hdr_fg = default_fg;
        if (lane.color) {
            if (const ColorSpec* spec = find_color_spec(*lane.color)) {
                hdr_bg = alloc_named_color(app->toplevel, spec->hex_rgb, default_bg);
                hdr_fg = alloc_named_color(app->toplevel, spec->light_text ? "#ffffff" : "#181818", default_fg);
            }
        }

        const Dimension lane_col_w = todo_scaled_dim(app->toplevel, kLaneColumnWidth);
        const Dimension collapsed_lane_w = todo_scaled_dim(app->toplevel, kCollapsedLaneWidth);

        if (is_collapsed) {
            lv.frame = XtVaCreateManagedWidget("laneFrameCollapsed", xmFrameWidgetClass, app->kanban_row,
                                               XmNshadowType, XmSHADOW_ETCHED_IN,
                                               XmNshadowThickness, 2,
                                               XmNborderWidth, 2,
                                               XmNborderColor, is_active_lane ? active_lane_px : default_bg,
                                               XmNwidth, collapsed_lane_w,
                                               NULL);
            lv.col_form = XtVaCreateManagedWidget("laneFormCollapsed", xmFormWidgetClass, lv.frame,
                                                  XmNwidth, static_cast<Dimension>(collapsed_lane_w > 8 ? collapsed_lane_w - 8 : collapsed_lane_w),
                                                  XmNheight, lane_h,
                                                  XmNresizePolicy, XmRESIZE_NONE,
                                                  XmNmarginWidth, 3,
                                                  XmNmarginHeight, 4,
                                                  XmNbackground, hdr_bg,
                                                  NULL);
            struct LaneHdrCtx { TodoGuiApp* app; LaneId id; };
            auto* hctx = new LaneHdrCtx{app, lane.id};
            XtAddEventHandler(lv.col_form, ButtonPressMask, False, on_lane_header_event, hctx);
            XtAddCallback(lv.col_form, XmNdestroyCallback,
                          [](Widget, XtPointer c, XtPointer) { delete static_cast<LaneHdrCtx*>(c); }, hctx);

            XmString xexp = XmStringCreateLocalized(const_cast<char*>(">"));
            Widget exp_btn = XtVaCreateManagedWidget("laneExpandBtn", xmPushButtonWidgetClass, lv.col_form,
                                                     XmNlabelString, xexp,
                                                     XmNmarginWidth, 4,
                                                     XmNmarginHeight, 2,
                                                     XmNtopAttachment, XmATTACH_FORM,
                                                     XmNleftAttachment, XmATTACH_FORM,
                                                     XmNrightAttachment, XmATTACH_FORM,
                                                     NULL);
            XmStringFree(xexp);
            struct LaneToggleCtx { TodoGuiApp* app; LaneId id; };
            auto* ectx = new LaneToggleCtx{app, lane.id};
            XtAddCallback(exp_btn, XmNactivateCallback,
                          [](Widget, XtPointer c, XtPointer) {
                              auto* p = static_cast<LaneToggleCtx*>(c);
                              cmd_toggle_lane_collapsed(p->app, p->id);
                          }, ectx);
            XtAddCallback(exp_btn, XmNdestroyCallback,
                          [](Widget, XtPointer c, XtPointer) { delete static_cast<LaneToggleCtx*>(c); }, ectx);

            // Count + stacked short title
            std::string badge = "(" + std::to_string(lc.total) + ")";
            if (lc.overdue > 0) badge += "\n!" + std::to_string(lc.overdue);
            std::string stacked = badge + "\n\n";
            const std::size_t max_chars = std::min<std::size_t>(lane.title.size(), 14);
            for (std::size_t ci = 0; ci < max_chars; ++ci) {
                const unsigned char ch = static_cast<unsigned char>(lane.title[ci]);
                if (ch < 0x80U) {
                    stacked.push_back(static_cast<char>(ch));
                    stacked.push_back('\n');
                }
            }
            XmString xst = XmStringCreateLtoR(const_cast<char*>(stacked.c_str()), XmFONTLIST_DEFAULT_TAG);
            Widget st_lbl = XtVaCreateManagedWidget("laneCollapsedTitle", xmLabelWidgetClass, lv.col_form,
                                                    XmNlabelString, xst,
                                                    XmNbackground, hdr_bg,
                                                    XmNforeground, hdr_fg,
                                                    XmNalignment, XmALIGNMENT_CENTER,
                                                    XmNtopAttachment, XmATTACH_WIDGET,
                                                    XmNtopWidget, exp_btn,
                                                    XmNtopOffset, 8,
                                                    XmNleftAttachment, XmATTACH_FORM,
                                                    XmNrightAttachment, XmATTACH_FORM,
                                                    NULL);
            XmStringFree(xst);
            XtAddEventHandler(st_lbl, ButtonPressMask, False, on_lane_header_event, hctx);

            app->lane_views.push_back(std::move(lv));
            continue;
        }

        lv.frame = XtVaCreateManagedWidget("laneFrame", xmFrameWidgetClass, app->kanban_row,
                                           XmNshadowType, XmSHADOW_ETCHED_IN,
                                           XmNshadowThickness, 2,
                                           XmNborderWidth, 2,
                                           XmNborderColor, is_active_lane ? active_lane_px : default_bg,
                                           XmNwidth, lane_col_w,
                                           NULL);

        lv.col_form = XtVaCreateManagedWidget("laneForm", xmFormWidgetClass, lv.frame,
                                              XmNwidth, static_cast<Dimension>(lane_col_w > 8 ? lane_col_w - 8 : lane_col_w),
                                              XmNheight, lane_h,
                                              XmNresizePolicy, XmRESIZE_NONE,
                                              XmNmarginWidth, 4,
                                              XmNmarginHeight, 4,
                                              NULL);

        // Lane Header (pinned to top)
        lv.header = XtVaCreateManagedWidget("laneHeader", xmFormWidgetClass, lv.col_form,
                                            XmNbackground, hdr_bg,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_FORM,
                                            XmNmarginWidth, 6,
                                            XmNmarginHeight, 5,
                                            NULL);

        struct LaneHdrCtx { TodoGuiApp* app; LaneId id; };
        auto* hctx = new LaneHdrCtx{app, lane.id};
        XtAddEventHandler(lv.header, ButtonPressMask, False, on_lane_header_event, hctx);
        XtAddCallback(lv.header, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<LaneHdrCtx*>(c); }, hctx);

        // Lane actions button on right of header
        XmString xdots = XmStringCreateLocalized(const_cast<char*>("..."));
        Widget lane_menu_btn = XtVaCreateManagedWidget("laneMenuBtn", xmPushButtonWidgetClass, lv.header,
                                                       XmNlabelString, xdots,
                                                       XmNmarginWidth, 4,
                                                       XmNmarginHeight, 1,
                                                       XmNtopAttachment, XmATTACH_FORM,
                                                       XmNbottomAttachment, XmATTACH_FORM,
                                                       XmNrightAttachment, XmATTACH_FORM,
                                                       NULL);
        XmStringFree(xdots);
        struct LaneBtnCtx { TodoGuiApp* app; LaneId id; };
        auto* lctx = new LaneBtnCtx{app, lane.id};
        XtAddEventHandler(lane_menu_btn, ButtonPressMask, False,
                          [](Widget w, XtPointer c, XEvent* ev, Boolean* cont) {
                              if (!ev || ev->type != ButtonPress) return;
                              if (ev->xbutton.button == Button1 || ev->xbutton.button == Button3) {
                                  auto* p = static_cast<LaneBtnCtx*>(c);
                                  show_lane_popup_menu(p->app, w, p->id, nullptr);
                                  if (cont) *cont = False;
                              }
                          },
                          lctx);
        XtAddCallback(lane_menu_btn, XmNactivateCallback,
                      [](Widget w, XtPointer c, XtPointer call) {
                          auto* cb = static_cast<XmPushButtonCallbackStruct*>(call);
                          if (cb && cb->event && cb->event->type == ButtonRelease) return;
                          auto* p = static_cast<LaneBtnCtx*>(c);
                          show_lane_popup_menu(p->app, w, p->id, nullptr);
                      },
                      lctx);
        XtAddCallback(lane_menu_btn, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<LaneBtnCtx*>(c); },
                      lctx);

        std::string header_text = lane.title + " (";
        if (app->filter.active()) {
            header_text += std::to_string(lc.visible) + "/" + std::to_string(lc.total);
        } else {
            header_text += std::to_string(lc.total);
        }
        if (lc.overdue > 0) {
            header_text += ", " + std::to_string(lc.overdue) + " ovd";
        } else if (lc.today > 0) {
            header_text += ", " + std::to_string(lc.today) + " today";
        }
        header_text += ")";
        if (lane.sort != SortMode::Manual) {
            header_text += " [" + std::string(sort_mode_label(lane.sort)) + "]";
        }
        XmString xhdr = XmStringCreateLocalized(const_cast<char*>(header_text.c_str()));
        Widget hdr_lbl = XtVaCreateManagedWidget("laneTitle", xmLabelWidgetClass, lv.header,
                                                 XmNlabelString, xhdr,
                                                 XmNbackground, hdr_bg,
                                                 XmNforeground, hdr_fg,
                                                 XmNalignment, XmALIGNMENT_BEGINNING,
                                                 XmNtopAttachment, XmATTACH_FORM,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_WIDGET,
                                                 XmNrightWidget, lane_menu_btn,
                                                 XmNrightOffset, 4,
                                                 NULL);
        XmStringFree(xhdr);
        XtAddEventHandler(hdr_lbl, ButtonPressMask, False, on_lane_header_event, hctx);

        // Bottom Inline Quick-Add footer: [ Quick add task... ] [ + ]
        const Dimension min_footer_h = todo_scaled_dim(app->toplevel, 34);
        const Dimension add_btn_w = todo_scaled_dim(app->toplevel, 30);
        const Dimension qadd_mh = todo_scaled_dim(app->toplevel, 4);
        const Dimension qadd_mw = todo_scaled_dim(app->toplevel, 4);
        Widget footer_form = XtVaCreateManagedWidget("laneFooter", xmFormWidgetClass, lv.col_form,
                                                     XmNwidth, static_cast<Dimension>(lane_col_w > 16 ? lane_col_w - 16 : lane_col_w),
                                                     XmNheight, min_footer_h,
                                                     XmNresizePolicy, XmRESIZE_NONE,
                                                     XmNbottomAttachment, XmATTACH_FORM,
                                                     XmNleftAttachment, XmATTACH_FORM,
                                                     XmNrightAttachment, XmATTACH_FORM,
                                                     NULL);
        XmString xplus = XmStringCreateLocalized(const_cast<char*>("+"));
        Widget add_btn = XtVaCreateManagedWidget("laneAddTaskBtn", xmPushButtonWidgetClass, footer_form,
                                                 XmNlabelString, xplus,
                                                 XmNwidth, add_btn_w,
                                                 XmNrecomputeSize, False,
                                                 XmNmarginWidth, qadd_mw,
                                                 XmNmarginHeight, qadd_mh,
                                                 XmNtopAttachment, XmATTACH_FORM,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 NULL);
        XmStringFree(xplus);
        auto* actx = new LaneBtnCtx{app, lane.id};
        XtAddCallback(add_btn, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* p = static_cast<LaneBtnCtx*>(c);
                          cmd_new_task(p->app, p->id);
                      },
                      actx);
        XtAddCallback(add_btn, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<LaneBtnCtx*>(c); },
                      actx);

        static constexpr const char* kQuickAddPlaceholder = "Quick add task...";
        lv.quick_add_field = XtVaCreateManagedWidget("laneQuickAdd", xmTextFieldWidgetClass, footer_form,
                                                     XmNvalue, const_cast<char*>(kQuickAddPlaceholder),
                                                     XmNforeground, muted_px,
                                                     XmNmarginHeight, qadd_mh,
                                                     XmNtopAttachment, XmATTACH_FORM,
                                                     XmNbottomAttachment, XmATTACH_FORM,
                                                     XmNleftAttachment, XmATTACH_FORM,
                                                     XmNrightAttachment, XmATTACH_WIDGET,
                                                     XmNrightWidget, add_btn,
                                                     XmNrightOffset, todo_scaled_dim(app->toplevel, 4),
                                                     NULL);
        {
            XtWidgetGeometry qpref{}, bpref{};
            XtQueryGeometry(lv.quick_add_field, nullptr, &qpref);
            XtQueryGeometry(add_btn, nullptr, &bpref);
            Dimension footer_h = min_footer_h;
            if ((qpref.request_mode & CWHeight) && qpref.height > footer_h)
                footer_h = qpref.height;
            if ((bpref.request_mode & CWHeight) && bpref.height > footer_h)
                footer_h = bpref.height;
            if (footer_h != min_footer_h) {
                XtVaSetValues(footer_form, XmNheight, footer_h, NULL);
            }
        }
        struct QuickAddCtx {
            TodoGuiApp* app;
            LaneId lane_id;
            Pixel normal_fg;
            Pixel placeholder_fg;
            bool showing_placeholder;
        };
        Pixel qa_bg = get_widget_bg(lv.quick_add_field);
        Pixel qa_fg = get_widget_fg(lv.quick_add_field);
        Pixel qa_placeholder_fg = blend_pixel(app->toplevel, qa_bg, qa_fg, 0.60);
        XtVaSetValues(lv.quick_add_field, XmNforeground, qa_placeholder_fg, NULL);
        auto* qctx = new QuickAddCtx{app, lane.id, qa_fg, qa_placeholder_fg, true};
        XtAddCallback(lv.quick_add_field, XmNfocusCallback,
                      [](Widget w, XtPointer c, XtPointer) {
                          auto* p = static_cast<QuickAddCtx*>(c);
                          if (p->showing_placeholder) {
                              p->showing_placeholder = false;
                              XmTextFieldSetString(w, const_cast<char*>(""));
                              XtVaSetValues(w, XmNforeground, p->normal_fg, NULL);
                          }
                      }, qctx);
        XtAddCallback(lv.quick_add_field, XmNlosingFocusCallback,
                      [](Widget w, XtPointer c, XtPointer) {
                          auto* p = static_cast<QuickAddCtx*>(c);
                          char* raw = XmTextFieldGetString(w);
                          const std::string t = raw ? trim_copy(raw) : "";
                          if (raw) XtFree(raw);
                          if (t.empty()) {
                              p->showing_placeholder = true;
                              XmTextFieldSetString(w, const_cast<char*>(kQuickAddPlaceholder));
                              XtVaSetValues(w, XmNforeground, p->placeholder_fg, NULL);
                          }
                      }, qctx);
        XtAddCallback(lv.quick_add_field, XmNactivateCallback,
                      [](Widget w, XtPointer c, XtPointer) {
                          auto* p = static_cast<QuickAddCtx*>(c);
                          if (!p || !p->app || !p->app->controller->workspace() || p->showing_placeholder) return;
                          char* raw = XmTextFieldGetString(w);
                          const std::string title = raw ? trim_copy(raw) : "";
                          if (raw) XtFree(raw);
                          if (title.empty()) return;

                          TaskDraft draft;
                          draft.title = title;
                          const TodoWorkspace before = *p->app->controller->workspace();
                          const auto res = p->app->controller->add_task(p->lane_id, std::move(draft));
                          if (!res) {
                              handle_controller_error(p->app, res.error, "Quick Add Task");
                              return;
                          }
                          push_undo_snapshot(p->app, before);
                          p->app->selected_task_id = *res.value;
                          p->app->selected_lane_id = p->lane_id;
                          p->app->refocus_quick_add_lane_id = p->lane_id;
                          set_transient_status(p->app, "Added task #" + std::to_string(res.value->value));
                          rebuild_all_views(p->app);
                      }, qctx);
        XtAddCallback(lv.quick_add_field, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<QuickAddCtx*>(c); }, qctx);

        // Per-lane vertical XmScrolledWindow (between header and quick-add footer)
        lv.cards_scroll = XtVaCreateManagedWidget("laneCardsScroll", xmScrolledWindowWidgetClass, lv.col_form,
                                                  XmNscrollingPolicy, XmAUTOMATIC,
                                                  XmNscrollBarDisplayPolicy, XmAS_NEEDED,
                                                  XmNshadowThickness, 0,
                                                  XmNtopAttachment, XmATTACH_WIDGET,
                                                  XmNtopWidget, lv.header,
                                                  XmNtopOffset, 4,
                                                  XmNbottomAttachment, XmATTACH_WIDGET,
                                                  XmNbottomWidget, footer_form,
                                                  XmNbottomOffset, 6,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  XmNrightAttachment, XmATTACH_FORM,
                                                  NULL);
        // Disable horizontal scrollbar inside individual lane columns
        Widget lane_hsb = nullptr;
        XtVaGetValues(lv.cards_scroll, XmNhorizontalScrollBar, &lane_hsb, NULL);
        if (lane_hsb) {
            XtUnmanageChild(lane_hsb);
        }

        // Task list vertical column inside per-lane scrolled window
        lv.list_rc = XtVaCreateManagedWidget("laneCards", xmRowColumnWidgetClass, lv.cards_scroll,
                                             XmNorientation, XmVERTICAL,
                                             XmNpacking, XmPACK_TIGHT,
                                             XmNspacing, app->compact_cards ? 3 : 6,
                                             XmNmarginWidth, 2,
                                             XmNmarginHeight, app->compact_cards ? 2 : 4,
                                             NULL);

        struct LaneWheelCtx { TodoGuiApp* app; LaneId id; };
        auto* wctx = new LaneWheelCtx{app, lane.id};
        XtAddEventHandler(lv.cards_scroll, ButtonPressMask, False, on_lane_scroll_wheel, wctx);
        XtAddEventHandler(lv.list_rc, ButtonPressMask, False, on_lane_scroll_wheel, wctx);
        XtAddCallback(lv.cards_scroll, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<LaneWheelCtx*>(c); }, wctx);

        if (visible_tasks.empty()) {
            XmString xempty = XmStringCreateLocalized(const_cast<char*>(
                app->filter.active() ? "(No matching tasks)" : "(No tasks)"));
            XtVaCreateManagedWidget("laneEmpty", xmLabelGadgetClass, lv.list_rc,
                                    XmNlabelString, xempty,
                                    XmNforeground, muted_px,
                                    XmNmarginHeight, 10,
                                    NULL);
            XmStringFree(xempty);
        }

        for (const Task* task : visible_tasks) {
            const bool is_sel = app->selected_task_id && *app->selected_task_id == task->id;
            const bool is_flashed = app->drop_flash_task_id && *app->drop_flash_task_id == task->id;
            Pixel flash_px = alloc_named_color(app->toplevel, "#2b7a3d", sel_px);
            Widget card_frame = XtVaCreateManagedWidget("taskCard", xmFrameWidgetClass, lv.list_rc,
                                                        XmNshadowType, is_sel && !is_flashed ? XmSHADOW_IN : XmSHADOW_OUT,
                                                        XmNshadowThickness, 2,
                                                        XmNborderWidth, 2,
                                                        XmNborderColor, is_flashed ? flash_px : (is_sel ? sel_px : default_bg),
                                                        NULL);
            const Dimension card_pad = todo_scaled_dim(app->toplevel, 46);
            Widget card_form = XtVaCreateManagedWidget("taskCardForm", xmFormWidgetClass, card_frame,
                                                       XmNmarginWidth, 6,
                                                       XmNmarginHeight, app->compact_cards ? 2 : 5,
                                                       XmNwidth, static_cast<Dimension>(lane_col_w > card_pad ? lane_col_w - card_pad : lane_col_w),
                                                       NULL);
            const Pixel card_normal_bg = get_widget_bg(card_frame);

            auto* ev_ctx = new CardEventCtx{app, task->id, lane.id};
            XtAddCallback(card_frame, XmNdestroyCallback,
                          [](Widget, XtPointer c, XtPointer) { delete static_cast<CardEventCtx*>(c); },
                          ev_ctx);
            attach_card_drag_handlers(card_frame, ev_ctx);
            attach_card_drag_handlers(card_form, ev_ctx);

            // Optional left color accent stripe
            Widget left_anchor = nullptr;
            if (task->color) {
                if (const ColorSpec* spec = find_color_spec(*task->color)) {
                    Pixel cpx = alloc_named_color(app->toplevel, spec->hex_rgb, default_fg);
                    XmString xs = XmStringCreateLocalized(const_cast<char*>(" "));
                    left_anchor = XtVaCreateManagedWidget("cardColorBar", xmLabelWidgetClass, card_form,
                                                          XmNlabelString, xs,
                                                          XmNbackground, cpx,
                                                          XmNwidth, 6,
                                                          XmNrecomputeSize, False,
                                                          XmNtopAttachment, XmATTACH_FORM,
                                                          XmNbottomAttachment, XmATTACH_FORM,
                                                          XmNleftAttachment, XmATTACH_FORM,
                                                          NULL);
                    XmStringFree(xs);
                    attach_card_drag_handlers(left_anchor, ev_ctx);
                }
            }

            const char* pfx = priority_card_prefix(task->priority);
            const DueStatus ds = classify_due(task->due_date, today);
            Pixel title_fg = default_fg;
            if (task->priority == Priority::High) title_fg = high_px;
            else if (task->priority == Priority::Low || task->priority == Priority::Idle) title_fg = muted_px;

            Widget card_title_w = nullptr;
            Widget card_meta_w = nullptr;
            if (app->compact_cards) {
                std::string line = (pfx[0] ? (std::string(pfx) + " ") : std::string()) + task->title;
                std::string suffix;
                if (task->due_date) {
                    const std::string short_due = task->due_date->value.size() >= 10
                                                      ? task->due_date->value.substr(5, 5)
                                                      : task->due_date->value;
                    suffix += " (" + short_due + (ds == DueStatus::Overdue ? "!" : "") + ")";
                }
                if (!task->note.empty()) suffix += " [N]";
                const std::size_t budget = left_anchor ? 29 : 31;
                const std::size_t title_budget = (budget > suffix.size() + 4) ? (budget - suffix.size()) : budget;
                const std::string compact_text = wrap_card_title(line, title_budget, 1) + suffix;
                if (ds == DueStatus::Overdue) title_fg = overdue_px;
                XmString xtitle = XmStringCreateLocalized(const_cast<char*>(compact_text.c_str()));
                card_title_w = XtVaCreateManagedWidget(
                    "cardTitle", xmLabelWidgetClass, card_form,
                    XmNlabelString, xtitle,
                    XmNalignment, XmALIGNMENT_BEGINNING,
                    XmNforeground, title_fg,
                    XmNtopAttachment, XmATTACH_FORM,
                    XmNbottomAttachment, XmATTACH_FORM,
                    XmNleftAttachment, left_anchor ? XmATTACH_WIDGET : XmATTACH_FORM,
                    XmNleftWidget, left_anchor,
                    XmNleftOffset, left_anchor ? 6 : 0,
                    XmNrightAttachment, XmATTACH_FORM,
                    NULL);
                XmStringFree(xtitle);
                attach_card_drag_handlers(card_title_w, ev_ctx);
            } else {
                // Comfortable 2-line wrapped title + metadata
                const std::string raw_title = (pfx[0] ? (std::string(pfx) + " ") : std::string()) + task->title;
                const std::string wrapped_title = wrap_card_title(raw_title, left_anchor ? 29 : 31, 2);

                XmString xtitle = XmStringCreateLtoR(const_cast<char*>(wrapped_title.c_str()),
                                                     XmFONTLIST_DEFAULT_TAG);
                card_title_w = XtVaCreateManagedWidget(
                    "cardTitle", xmLabelWidgetClass, card_form,
                    XmNlabelString, xtitle,
                    XmNalignment, XmALIGNMENT_BEGINNING,
                    XmNforeground, title_fg,
                    XmNtopAttachment, XmATTACH_FORM,
                    XmNleftAttachment, left_anchor ? XmATTACH_WIDGET : XmATTACH_FORM,
                    XmNleftWidget, left_anchor,
                    XmNleftOffset, left_anchor ? 6 : 0,
                    XmNrightAttachment, XmATTACH_FORM,
                    NULL);
                XmStringFree(xtitle);
                attach_card_drag_handlers(card_title_w, ev_ctx);

                // Optional metadata rows: due date on line 1, details + always-visible [Note] on line 2
                std::string due_line;
                if (task->due_date) {
                    due_line = "Due: " + format_due(task->due_date, task->due_time);
                    if (ds == DueStatus::Overdue) due_line += " [OVERDUE]";
                    else if (ds == DueStatus::Today) due_line += " [TODAY]";
                }
                std::string info_line;
                if (!task->details.empty()) {
                    info_line = truncate_line(task->details, task->note.empty() ? 28 : 20);
                }
                if (!task->note.empty()) {
                    if (!info_line.empty()) info_line += " ";
                    info_line += "[Note]";
                }
                std::string meta;
                if (!due_line.empty() && !info_line.empty()) {
                    meta = due_line + "\n" + info_line;
                } else if (!due_line.empty()) {
                    meta = due_line;
                } else {
                    meta = info_line;
                }

                if (!meta.empty()) {
                    Pixel meta_fg = muted_px;
                    if (ds == DueStatus::Overdue) meta_fg = overdue_px;
                    else if (ds == DueStatus::Today) meta_fg = today_px;
                    XmString xmeta = XmStringCreateLtoR(const_cast<char*>(meta.c_str()),
                                                        XmFONTLIST_DEFAULT_TAG);
                    card_meta_w = XtVaCreateManagedWidget(
                        "cardMeta", xmLabelWidgetClass, card_form,
                        XmNlabelString, xmeta,
                        XmNalignment, XmALIGNMENT_BEGINNING,
                        XmNforeground, meta_fg,
                        XmNtopAttachment, XmATTACH_WIDGET,
                        XmNtopWidget, card_title_w,
                        XmNtopOffset, 3,
                        XmNleftAttachment, left_anchor ? XmATTACH_WIDGET : XmATTACH_FORM,
                        XmNleftWidget, left_anchor,
                        XmNleftOffset, left_anchor ? 6 : 0,
                        XmNrightAttachment, XmATTACH_FORM,
                        XmNbottomAttachment, XmATTACH_FORM,
                        NULL);
                    XmStringFree(xmeta);
                    attach_card_drag_handlers(card_meta_w, ev_ctx);
                } else {
                    XtVaSetValues(card_title_w, XmNbottomAttachment, XmATTACH_FORM, NULL);
                }
            }

            lv.cards.push_back(CardViewRef{task->id, lane.id, card_frame, card_form, card_title_w, card_meta_w, card_normal_bg});
        }

        app->lane_views.push_back(std::move(lv));
    }

    // Restore saved scroll positions immediately and after layout settles
    apply_saved_board_scroll(app);
    if (app->app_ctx && !app->shutting_down) {
        app->scroll_restore_timer = XtAppAddTimeOut(app->app_ctx, 10, on_scroll_restore_timer, app);
    }

    // If a quick-add just created a task, scroll it into view and restore focus for rapid entry
    if (app->refocus_quick_add_lane_id) {
        const LaneId target_lid = *app->refocus_quick_add_lane_id;
        app->refocus_quick_add_lane_id = std::nullopt;
        for (const auto& lv : app->lane_views) {
            if (lv.lane_id == target_lid) {
                if (app->selected_task_id) {
                    for (const auto& cv : lv.cards) {
                        if (cv.task_id == *app->selected_task_id && cv.frame) {
                            scroll_kanban_card_into_view(app, lv, cv.frame);
                            break;
                        }
                    }
                }
                if (lv.quick_add_field) {
                    XmProcessTraversal(lv.quick_add_field, XmTRAVERSE_CURRENT);
                }
                break;
            }
        }
    }
}

void rebuild_table_view(TodoGuiApp* app) {
    if (!app->table || !app->controller->workspace()) return;
    const Board* board = active_board(app);
    if (!board && !app->table_all_boards) {
        app->table_rows.clear();
        app->table_row_start = 0;
        ck_table_set_virtual_data(app->table, nullptr, 0);
        update_table_scrollbar(app);
        return;
    }
    if (app->table_all_boards) {
        app->table_rows = build_all_boards_table_rows(*app->controller->workspace(),
                                                      app->filter,
                                                      current_local_date(app));
    } else {
        app->table_rows = build_board_table_rows(*app->controller->workspace(),
                                                 board->id,
                                                 app->filter,
                                                 current_local_date(app));
    }
    ck_table_set_virtual_data(app->table,
                              app->table_rows.empty() ? nullptr : app->table_rows.data(),
                              static_cast<int>(app->table_rows.size()));
    app->table_sort_column = ck_table_get_sort_column(app->table);
    app->table_sort_direction = ck_table_get_sort_direction(app->table);
    int sel_idx = -1;
    if (app->selected_task_id) {
        for (std::size_t i = 0; i < app->table_rows.size(); ++i) {
            if (app->table_rows[i].task_id == *app->selected_task_id) {
                sel_idx = static_cast<int>(i);
                break;
            }
        }
    }
    ck_table_set_virtual_selected_entry(app->table, sel_idx);
    set_table_row_window(app, app->table_row_start);
}

void rebuild_all_views(TodoGuiApp* app) {
    if (app->drag.dragging || app->drag.button_down) {
        end_drag_visuals(app);
    }
    ensure_valid_selection(app);
    rebuild_board_selector(app);
    if (app->view_mode == ViewMode::Kanban) {
        rebuild_kanban_view(app);
    } else {
        rebuild_table_view(app);
    }
    update_action_sensitivity(app);
    update_detail_and_status(app);
    update_dynamic_window_icon(app);
}

// --- Poll Timer & Session Persistence ---------------------------------------

void on_poll_timer(XtPointer client, XtIntervalId*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app || app->shutting_down) return;
    if (!app->demo_mode && !app->drag.dragging && app->modal_depth == 0 && app->controller->is_open()) {
        cmd_reload(app, false);
    }
    app->poll_timer = XtAppAddTimeOut(app->app_ctx, kPollIntervalMs, on_poll_timer, app);
}

void on_save_session(Widget, XtPointer client, XtPointer) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app || !app->session_data) return;
    session_capture_geometry(app->toplevel, app->session_data, "x", "y", "w", "h");
    session_data_set(app->session_data, "view", app->view_mode == ViewMode::Table ? "table" : "kanban");
    session_save(app->toplevel, app->session_data, app->exec_path.c_str());
}

void on_wm_close(Widget, XtPointer client, XtPointer) {
    auto* app = static_cast<TodoGuiApp*>(client);
    app->shutting_down = true;
    XtAppSetExitFlag(app->app_ctx);
}

void apply_filter_change(TodoGuiApp* app) {
    if (!app) return;
    clear_transient_status(app);
    if (app->selected_task_id && app->controller && app->controller->workspace()) {
        const auto* ws = app->controller->workspace();
        const Task* t = ws->find_task(*app->selected_task_id);
        const auto lid = t ? ws->lane_of(t->id) : std::nullopt;
        const Lane* l = lid ? ws->find_lane(*lid) : nullptr;
        if (!t || !l || !task_matches_filter(*t, l->title, app->filter, current_local_date(app))) {
            app->selected_task_id = std::nullopt;
        }
    }
    if (app->view_mode == ViewMode::Kanban) rebuild_kanban_view(app);
    else rebuild_table_view(app);
    update_action_sensitivity(app);
    update_detail_and_status(app);
}

void cmd_clear_all_filters(TodoGuiApp* app) {
    if (!app) return;
    app->filter = TaskFilterOptions{};
    if (app->chip_overdue) XmToggleButtonSetState(app->chip_overdue, False, False);
    if (app->chip_today) XmToggleButtonSetState(app->chip_today, False, False);
    if (app->chip_high) XmToggleButtonSetState(app->chip_high, False, False);
    if (app->filter_field) {
        char* raw = XmTextFieldGetString(app->filter_field);
        const bool had_text = (raw && raw[0] != '\0');
        if (raw) XtFree(raw);
        if (had_text) {
            XmTextFieldSetString(app->filter_field, const_cast<char*>(""));
            return;  // valueChangedCallback calls apply_filter_change
        }
    }
    apply_filter_change(app);
}

void on_filter_field_key(Widget, XtPointer client, XEvent* event, Boolean*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app || !event || event->type != KeyPress) return;
    const KeySym sym = XLookupKeysym(&event->xkey, 0);
    if (sym == XK_Escape) {
        cmd_clear_all_filters(app);
        Widget target = (app->view_mode == ViewMode::Kanban)
                            ? app->kanban_scroll
                            : (app->table ? ck_table_get_widget(app->table) : nullptr);
        if (target) XmProcessTraversal(target, XmTRAVERSE_CURRENT);
    }
}

void scroll_kanban_card_into_view(TodoGuiApp* app, const LaneColumnView& lv, Widget card_frame) {
    if (!app || !lv.cards_scroll || !card_frame || !XtIsRealized(card_frame)) return;
    Widget vsb = nullptr;
    Widget clip = nullptr;
    XtVaGetValues(lv.cards_scroll, XmNverticalScrollBar, &vsb, XmNclipWindow, &clip, NULL);
    if (!vsb || !XtIsManaged(vsb) || !clip || !XtIsRealized(clip)) return;
    Position cy = 0, cx = 0, vy = 0, vx = 0;
    Dimension ch = 0, vh = 0;
    XtTranslateCoords(card_frame, 0, 0, &cx, &cy);
    XtVaGetValues(card_frame, XmNheight, &ch, NULL);
    XtTranslateCoords(clip, 0, 0, &vx, &vy);
    XtVaGetValues(clip, XmNheight, &vh, NULL);
    if (static_cast<int>(cy) < static_cast<int>(vy)) {
        (void)scroll_scrollbar_by(vsb, static_cast<int>(cy) - static_cast<int>(vy) - 8);
    } else if (static_cast<int>(cy) + static_cast<int>(ch) > static_cast<int>(vy) + static_cast<int>(vh)) {
        (void)scroll_scrollbar_by(vsb, (static_cast<int>(cy) + static_cast<int>(ch)) -
                                       (static_cast<int>(vy) + static_cast<int>(vh)) + 8);
    }
}

void scroll_kanban_lane_into_view(TodoGuiApp* app, const LaneColumnView& lv) {
    if (!app || !app->kanban_scroll || !lv.frame || !XtIsRealized(lv.frame)) return;
    Widget hsb = nullptr;
    Widget clip = nullptr;
    XtVaGetValues(app->kanban_scroll, XmNhorizontalScrollBar, &hsb, XmNclipWindow, &clip, NULL);
    if (!hsb || !XtIsManaged(hsb) || !clip || !XtIsRealized(clip)) return;
    Position lx = 0, ly = 0, vx = 0, vy = 0;
    Dimension lw = 0, vw = 0;
    XtTranslateCoords(lv.frame, 0, 0, &lx, &ly);
    XtVaGetValues(lv.frame, XmNwidth, &lw, NULL);
    XtTranslateCoords(clip, 0, 0, &vx, &vy);
    XtVaGetValues(clip, XmNwidth, &vw, NULL);
    if (static_cast<int>(lx) < static_cast<int>(vx)) {
        (void)scroll_scrollbar_by(hsb, static_cast<int>(lx) - static_cast<int>(vx) - 8);
    } else if (static_cast<int>(lx) + static_cast<int>(lw) > static_cast<int>(vx) + static_cast<int>(vw)) {
        (void)scroll_scrollbar_by(hsb, (static_cast<int>(lx) + static_cast<int>(lw)) -
                                       (static_cast<int>(vx) + static_cast<int>(vw)) + 8);
    }
}

bool handle_global_key_event(TodoGuiApp* app, XEvent* event) {
    if (!app || !event || event->type != KeyPress || app->modal_depth > 0) return false;
    Widget target_w = XtWindowToWidget(event->xany.display, event->xany.window);
    if (!target_w) return false;
    bool under_main_window = false;
    for (Widget cur = target_w; cur != nullptr; cur = XtParent(cur)) {
        if (XmIsMenuShell(cur) || XmIsDialogShell(cur)) return false;
        if (cur == app->toplevel) {
            under_main_window = true;
            break;
        }
    }
    if (!under_main_window) return false;
    if (app->active_popup_menu && XtIsManaged(app->active_popup_menu)) return false;

    const KeySym sym = XLookupKeysym(&event->xkey, 0);
    if (sym == XK_Escape && app->drag.dragging) {
        end_drag_visuals(app);
        set_transient_status(app, "Drag cancelled.");
        return true;
    }

    Widget focus_w = XmGetFocusWidget(app->toplevel);
    const bool ctrl_only = ((event->xkey.state & ControlMask) != 0) && ((event->xkey.state & Mod1Mask) == 0);
    if (ctrl_only) {
        if (sym == XK_Page_Up || sym == XK_Prior) {
            cmd_switch_board_relative(app, -1);
            return true;
        }
        if (sym == XK_Page_Down || sym == XK_Next) {
            cmd_switch_board_relative(app, 1);
            return true;
        }
        if ((sym == XK_s || sym == XK_S) && app->inspector_visible && focus_w) {
            for (Widget cur = focus_w; cur != nullptr; cur = XtParent(cur)) {
                if (cur == app->inspector_frame) {
                    if (app->inspector_dirty) cmd_inspector_apply(app);
                    return true;
                }
            }
        }
    }

    // Do not intercept typing/navigation keys when focus is in any text input (filter, quick-add, inspector).
    if (focus_w && (XmIsTextField(focus_w) || XmIsText(focus_w))) {
        return false;
    }

    // Let Motif menu accelerators handle Ctrl/Alt shortcuts.
    if (event->xkey.state & (ControlMask | Mod1Mask)) {
        return false;
    }

    if (sym == XK_Return || sym == XK_KP_Enter) {
        if (app->selected_task_id) {
            cmd_edit_selected_task(app);
            return true;
        }
        return false;
    }
    if (sym == XK_Delete) {
        if (app->selected_task_id) {
            cmd_delete_selected_task(app);
            return true;
        }
        return false;
    }

    if (app->view_mode == ViewMode::Kanban) {
        if (app->lane_views.empty()) return false;
        if (sym != XK_Up && sym != XK_Down && sym != XK_Left && sym != XK_Right) return false;
        int cur_lane_idx = 0;
        int cur_card_idx = -1;
        for (std::size_t i = 0; i < app->lane_views.size(); ++i) {
            if (app->selected_lane_id && app->lane_views[i].lane_id == *app->selected_lane_id) {
                cur_lane_idx = static_cast<int>(i);
            }
            if (app->selected_task_id) {
                for (std::size_t j = 0; j < app->lane_views[i].cards.size(); ++j) {
                    if (app->lane_views[i].cards[j].task_id == *app->selected_task_id) {
                        cur_lane_idx = static_cast<int>(i);
                        cur_card_idx = static_cast<int>(j);
                        break;
                    }
                }
            }
        }

        if (sym == XK_Up || sym == XK_Down) {
            const auto& lv = app->lane_views[static_cast<std::size_t>(cur_lane_idx)];
            if (lv.cards.empty()) return true;
            int next_card = cur_card_idx;
            if (next_card < 0) next_card = 0;
            else next_card += (sym == XK_Down ? 1 : -1);
            next_card = std::clamp(next_card, 0, static_cast<int>(lv.cards.size()) - 1);
            app->selected_lane_id = lv.lane_id;
            app->selected_task_id = lv.cards[static_cast<std::size_t>(next_card)].task_id;
            update_kanban_selection_visuals(app);
            scroll_kanban_card_into_view(app, lv, lv.cards[static_cast<std::size_t>(next_card)].frame);
            update_action_sensitivity(app);
            update_detail_and_status(app);
            return true;
        } else if (sym == XK_Left || sym == XK_Right) {
            const int next_lane = std::clamp(cur_lane_idx + (sym == XK_Right ? 1 : -1),
                                             0, static_cast<int>(app->lane_views.size()) - 1);
            const auto& lv = app->lane_views[static_cast<std::size_t>(next_lane)];
            app->selected_lane_id = lv.lane_id;
            if (!lv.cards.empty()) {
                const int row = (cur_card_idx >= 0)
                                    ? std::min(cur_card_idx, static_cast<int>(lv.cards.size()) - 1)
                                    : 0;
                app->selected_task_id = lv.cards[static_cast<std::size_t>(row)].task_id;
                scroll_kanban_card_into_view(app, lv, lv.cards[static_cast<std::size_t>(row)].frame);
            } else {
                app->selected_task_id = std::nullopt;
            }
            scroll_kanban_lane_into_view(app, lv);
            update_kanban_selection_visuals(app);
            update_action_sensitivity(app);
            update_detail_and_status(app);
            return true;
        }
    } else if (app->view_mode == ViewMode::Table && app->table && !app->table_rows.empty()) {
        if (sym == XK_Up || sym == XK_Down) {
            const int total = static_cast<int>(app->table_rows.size());
            const int cur_entry = ck_table_get_virtual_selected_entry(app->table);
            int display_row = (cur_entry >= 0) ? ck_table_find_virtual_display_row(app->table, cur_entry) : -1;
            if (display_row < 0) display_row = 0;
            else display_row = std::clamp(display_row + (sym == XK_Down ? 1 : -1), 0, total - 1);

            const int next_entry = ck_table_get_virtual_entry_at_display_row(app->table, display_row);
            if (next_entry >= 0) {
                ck_table_set_virtual_selected_entry(app->table, next_entry);
                on_table_select(app, next_entry);
                const int page = std::max(1, ck_table_get_virtual_row_page_size(app->table));
                if (display_row < app->table_row_start) {
                    set_table_row_window(app, display_row);
                } else if (display_row >= app->table_row_start + page) {
                    set_table_row_window(app, display_row - page + 1);
                }
            }
            return true;
        }
    }
    return false;
}

// --- UI Construction ---------------------------------------------------------

Widget add_menu_btn(Widget menu, const char* name, const char* label,
                    KeySym mnemonic,
                    const char* accel, const char* accel_text,
                    XtCallbackProc cb, XtPointer client) {
    XmString xlbl = XmStringCreateLocalized(const_cast<char*>(label));
    Widget btn = XtVaCreateManagedWidget(name, xmPushButtonGadgetClass, menu,
                                         XmNlabelString, xlbl, NULL);
    XmStringFree(xlbl);
    if (mnemonic != 0) {
        XtVaSetValues(btn, XmNmnemonic, mnemonic, NULL);
    }
    if (accel && accel_text) {
        XmString xacc = XmStringCreateLocalized(const_cast<char*>(accel_text));
        XtVaSetValues(btn, XmNaccelerator, const_cast<char*>(accel),
                      XmNacceleratorText, xacc, NULL);
        XmStringFree(xacc);
    }
    if (cb) XtAddCallback(btn, XmNactivateCallback, cb, client);
    return btn;
}

Widget add_menu_radio_toggle(Widget menu, const char* name, const char* label,
                             KeySym mnemonic,
                             const char* accel, const char* accel_text,
                             Boolean initial_set,
                             XtCallbackProc cb, XtPointer client) {
    XmString xlbl = XmStringCreateLocalized(const_cast<char*>(label));
    Widget btn = XtVaCreateManagedWidget(name, xmToggleButtonGadgetClass, menu,
                                         XmNlabelString, xlbl,
                                         XmNindicatorType, XmONE_OF_MANY,
                                         XmNset, initial_set,
                                         NULL);
    XmStringFree(xlbl);
    if (mnemonic != 0) {
        XtVaSetValues(btn, XmNmnemonic, mnemonic, NULL);
    }
    if (accel && accel_text) {
        XmString xacc = XmStringCreateLocalized(const_cast<char*>(accel_text));
        XtVaSetValues(btn, XmNaccelerator, const_cast<char*>(accel),
                      XmNacceleratorText, xacc, NULL);
        XmStringFree(xacc);
    }
    if (cb) XtAddCallback(btn, XmNvalueChangedCallback, cb, client);
    return btn;
}

Widget add_menu_check_toggle(Widget menu, const char* name, const char* label,
                             KeySym mnemonic,
                             const char* accel, const char* accel_text,
                             Boolean initial_set,
                             XtCallbackProc cb, XtPointer client) {
    XmString xlbl = XmStringCreateLocalized(const_cast<char*>(label));
    Widget btn = XtVaCreateManagedWidget(name, xmToggleButtonGadgetClass, menu,
                                         XmNlabelString, xlbl,
                                         XmNindicatorType, XmN_OF_MANY,
                                         XmNset, initial_set,
                                         NULL);
    XmStringFree(xlbl);
    if (mnemonic != 0) {
        XtVaSetValues(btn, XmNmnemonic, mnemonic, NULL);
    }
    if (accel && accel_text) {
        XmString xacc = XmStringCreateLocalized(const_cast<char*>(accel_text));
        XtVaSetValues(btn, XmNaccelerator, const_cast<char*>(accel),
                      XmNacceleratorText, xacc, NULL);
        XmStringFree(xacc);
    }
    if (cb) XtAddCallback(btn, XmNvalueChangedCallback, cb, client);
    return btn;
}

Widget add_tool_btn(Widget bar, const char* name, const char* label,
                    const char* icon_name, const char* tooltip,
                    XtCallbackProc cb, XtPointer client) {
    XmString xms = XmStringCreateLocalized(const_cast<char*>(label));
    Widget btn = XtVaCreateManagedWidget(name, xmPushButtonWidgetClass, bar,
                                         XmNlabelString, xms,
                                         XmNmarginWidth, 6,
                                         XmNmarginHeight, 3,
                                         NULL);
    XmStringFree(xms);
    if (icon_name && icon_name[0]) {
        (void)ck_toolbar_apply_icon(btn, icon_name, tooltip ? tooltip : label, 24);
    }
    if (cb) XtAddCallback(btn, XmNactivateCallback, cb, client);
    return btn;
}

Widget add_filter_chip(Widget bar, const char* name, const char* label,
                       Pixel select_px, XtCallbackProc cb, XtPointer client) {
    XmString xms = XmStringCreateLocalized(const_cast<char*>(label));
    Widget btn = XtVaCreateManagedWidget(name, xmToggleButtonWidgetClass, bar,
                                         XmNlabelString, xms,
                                         XmNindicatorOn, XmINDICATOR_NONE,
                                         XmNfillOnSelect, True,
                                         XmNselectColor, select_px,
                                         XmNshadowThickness, 2,
                                         XmNset, False,
                                         XmNmarginWidth, 6,
                                         XmNmarginHeight, 2,
                                         NULL);
    XmStringFree(xms);
    if (cb) XtAddCallback(btn, XmNvalueChangedCallback, cb, client);
    return btn;
}

void build_ui(TodoGuiApp* app) {
    const std::string win_title = app->demo_mode ? "CK Todo [Demo]" : "CK Todo";
    Screen* scr = XtScreen(app->toplevel);
    const Dimension max_w = static_cast<Dimension>(WidthOfScreen(scr) * 9 / 10);
    const Dimension max_h = static_cast<Dimension>(HeightOfScreen(scr) * 9 / 10);
    Dimension init_w = todo_scaled_dim(app->toplevel, 1200);
    Dimension init_h = todo_scaled_dim(app->toplevel, 720);
    if (max_w > 0 && init_w > max_w) init_w = max_w;
    if (max_h > 0 && init_h > max_h) init_h = max_h;
    XtVaSetValues(app->toplevel,
                  XmNtitle, const_cast<char*>(win_title.c_str()),
                  XmNiconName, const_cast<char*>("CK Todo"),
                  XmNwidth, init_w,
                  XmNheight, init_h,
                  XmNdeleteResponse, XmDO_NOTHING,
                  NULL);

    app->main_form = XmCreateForm(app->toplevel, const_cast<char*>("todoMainForm"), nullptr, 0);
    XtManageChild(app->main_form);

    // --- Menu Bar ---
    Widget mbar = XmCreateMenuBar(app->main_form, const_cast<char*>("todoMenuBar"), nullptr, 0);
    XtVaSetValues(mbar,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(mbar);

    // File menu
    Widget file_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("fileMenu"), nullptr, 0);
    XmString s_file = XmStringCreateLocalized(const_cast<char*>("File"));
    XtVaCreateManagedWidget("fileCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_file, XmNmnemonic, 'F', XmNsubMenuId, file_menu, NULL);
    XmStringFree(s_file);
    add_menu_btn(file_menu, "newTask", "New Task...", 'N', "Ctrl<Key>n", "Ctrl+N",
                 [](Widget, XtPointer c, XtPointer) { cmd_new_task(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(file_menu, "reload", "Reload Workspace", 'R', "Ctrl<Key>r", "Ctrl+R",
                 [](Widget, XtPointer c, XtPointer) { cmd_reload(static_cast<TodoGuiApp*>(c), true); }, app);
    add_menu_btn(file_menu, "wsInfo", "Workspace Info...", 'I', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) {
                     auto* a = static_cast<TodoGuiApp*>(c);
                     const auto* ws = a->controller->workspace();
                     std::string info = "Workspace: " + a->workspace_desc + "\nUser identity: " + a->user_identity;
                     if (ws) {
                         info += "\nSchema version: " + std::to_string(ws->snapshot().schema_version) +
                                 "\nBoards: " + std::to_string(ws->snapshot().boards.size()) +
                                 "\nTotal tasks: " + std::to_string(ws->snapshot().tasks.size());
                     }
                     show_message_dialog(a, XmDIALOG_INFORMATION, "Workspace Info", info);
                 }, app);
    XtVaCreateManagedWidget("fsep1", xmSeparatorGadgetClass, file_menu, NULL);
    add_menu_btn(file_menu, "exit", "Exit", 'x', "Ctrl<Key>q", "Ctrl+Q", on_wm_close, app);

    // Board menu
    Widget board_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("boardMenu"), nullptr, 0);
    XmString s_board = XmStringCreateLocalized(const_cast<char*>("Board"));
    XtVaCreateManagedWidget("boardCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_board, XmNmnemonic, 'B', XmNsubMenuId, board_menu, NULL);
    XmStringFree(s_board);
    add_menu_btn(board_menu, "newBoard", "New Board...", 'N', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_new_board(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(board_menu, "renameBoard", "Rename Board...", 'R', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_rename_board(static_cast<TodoGuiApp*>(c)); }, app);
    app->mi_prev_board = add_menu_btn(board_menu, "prevBoard", "Previous Board", 'P', "Ctrl<Key>Prior", "Ctrl+PgUp",
                                      [](Widget, XtPointer c, XtPointer) { cmd_switch_board_relative(static_cast<TodoGuiApp*>(c), -1); }, app);
    app->mi_next_board = add_menu_btn(board_menu, "nextBoard", "Next Board", 'x', "Ctrl<Key>Next", "Ctrl+PgDn",
                                      [](Widget, XtPointer c, XtPointer) { cmd_switch_board_relative(static_cast<TodoGuiApp*>(c), 1); }, app);
    app->mi_merge_board = add_menu_btn(board_menu, "mergeBoard", "Merge Board Into...", 'M', nullptr, nullptr,
                                       [](Widget, XtPointer c, XtPointer) { cmd_merge_board(static_cast<TodoGuiApp*>(c)); }, app);
    XtVaCreateManagedWidget("bsep1", xmSeparatorGadgetClass, board_menu, NULL);
    app->mi_archive_board = add_menu_btn(board_menu, "archiveBoard", "Archive Board...", 'A', nullptr, nullptr,
                                         [](Widget, XtPointer c, XtPointer) { cmd_archive_board(static_cast<TodoGuiApp*>(c)); }, app);

    // Lane menu
    Widget lane_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("laneMenu"), nullptr, 0);
    XmString s_lane = XmStringCreateLocalized(const_cast<char*>("Lane"));
    XtVaCreateManagedWidget("laneCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_lane, XmNmnemonic, 'L', XmNsubMenuId, lane_menu, NULL);
    XmStringFree(s_lane);
    add_menu_btn(lane_menu, "addLane", "Add Lane...", 'A', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_add_lane(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(lane_menu, "renameLane", "Rename Lane...", 'R', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_rename_lane(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(lane_menu, "laneColor", "Set Lane Color...", 'C', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_set_lane_color(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(lane_menu, "laneSort", "Set Lane Sort Order...", 'S', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_set_lane_sort(static_cast<TodoGuiApp*>(c)); }, app);
    app->mi_merge_lane = add_menu_btn(lane_menu, "mergeLane", "Merge Lane Into...", 'M', nullptr, nullptr,
                                      [](Widget, XtPointer c, XtPointer) { cmd_merge_lane(static_cast<TodoGuiApp*>(c)); }, app);
    XtVaCreateManagedWidget("lsep1", xmSeparatorGadgetClass, lane_menu, NULL);
    app->mi_archive_lane = add_menu_btn(lane_menu, "archiveLane", "Archive Lane...", 'v', nullptr, nullptr,
                                        [](Widget, XtPointer c, XtPointer) { cmd_archive_lane(static_cast<TodoGuiApp*>(c)); }, app);

    // Task menu
    Widget task_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("taskMenu"), nullptr, 0);
    XmString s_task = XmStringCreateLocalized(const_cast<char*>("Task"));
    XtVaCreateManagedWidget("taskCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_task, XmNmnemonic, 'T', XmNsubMenuId, task_menu, NULL);
    XmStringFree(s_task);
    app->mi_undo = add_menu_btn(task_menu, "undoAction", "Undo", 'U', "Ctrl<Key>z", "Ctrl+Z",
                                [](Widget, XtPointer c, XtPointer) { cmd_undo(static_cast<TodoGuiApp*>(c)); }, app);
    app->mi_redo = add_menu_btn(task_menu, "redoAction", "Redo", 'o', "Ctrl Shift<Key>z", "Ctrl+Shift+Z",
                                [](Widget, XtPointer c, XtPointer) { cmd_redo(static_cast<TodoGuiApp*>(c)); }, app);
    XtVaCreateManagedWidget("tsep0", xmSeparatorGadgetClass, task_menu, NULL);
    app->mi_edit = add_menu_btn(task_menu, "editTask", "Edit Task...", 'E', "Ctrl<Key>e", "Ctrl+E",
                                [](Widget, XtPointer c, XtPointer) { cmd_edit_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->mi_move = add_menu_btn(task_menu, "moveTask", "Move to Lane...", 'M', "Ctrl<Key>m", "Ctrl+M",
                                [](Widget, XtPointer c, XtPointer) { cmd_move_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    XtVaCreateManagedWidget("tsep1", xmSeparatorGadgetClass, task_menu, NULL);
    app->mi_move_left = add_menu_btn(task_menu, "moveLeft", "Move to Previous Lane", 'P', "Alt<Key>Left", "Alt+Left",
                                     [](Widget, XtPointer c, XtPointer) { cmd_move_task_relative_lane(static_cast<TodoGuiApp*>(c), -1); }, app);
    app->mi_move_right = add_menu_btn(task_menu, "moveRight", "Move to Next Lane", 'N', "Alt<Key>Right", "Alt+Right",
                                      [](Widget, XtPointer c, XtPointer) { cmd_move_task_relative_lane(static_cast<TodoGuiApp*>(c), 1); }, app);
    app->mi_move_up = add_menu_btn(task_menu, "moveUp", "Move Up in Lane", 'p', "Alt<Key>Up", "Alt+Up",
                                   [](Widget, XtPointer c, XtPointer) { cmd_move_task_vertical(static_cast<TodoGuiApp*>(c), -1); }, app);
    app->mi_move_down = add_menu_btn(task_menu, "moveDown", "Move Down in Lane", 'w', "Alt<Key>Down", "Alt+Down",
                                     [](Widget, XtPointer c, XtPointer) { cmd_move_task_vertical(static_cast<TodoGuiApp*>(c), 1); }, app);
    XtVaCreateManagedWidget("tsep2", xmSeparatorGadgetClass, task_menu, NULL);
    app->mi_archive = add_menu_btn(task_menu, "archiveTask", "Archive Task...", 'A', nullptr, nullptr,
                                   [](Widget, XtPointer c, XtPointer) { cmd_archive_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->mi_delete = add_menu_btn(task_menu, "deleteTask", "Delete Task...", 'D', nullptr, nullptr,
                                  [](Widget, XtPointer c, XtPointer) { cmd_delete_selected_task(static_cast<TodoGuiApp*>(c)); }, app);

    // View menu
    Widget view_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("viewMenu"), nullptr, 0);
    XmString s_view = XmStringCreateLocalized(const_cast<char*>("View"));
    XtVaCreateManagedWidget("viewCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_view, XmNmnemonic, 'V', XmNsubMenuId, view_menu, NULL);
    XmStringFree(s_view);
    app->mi_view_kanban = add_menu_radio_toggle(
        view_menu, "viewKanban", "Kanban Board", 'K', "Ctrl<Key>1", "Ctrl+1", True,
        [](Widget, XtPointer c, XtPointer) { cmd_set_view_mode(static_cast<TodoGuiApp*>(c), ViewMode::Kanban); }, app);
    app->mi_view_table = add_menu_radio_toggle(
        view_menu, "viewTable", "Sortable Table", 'T', "Ctrl<Key>2", "Ctrl+2", False,
        [](Widget, XtPointer c, XtPointer) { cmd_set_view_mode(static_cast<TodoGuiApp*>(c), ViewMode::Table); }, app);
    app->mi_table_all_boards = add_menu_check_toggle(
        view_menu, "viewAllBoards", "All Boards in Table", 'A', nullptr, nullptr, False,
        [](Widget w, XtPointer c, XtPointer) {
            cmd_set_table_all_boards(static_cast<TodoGuiApp*>(c), XmToggleButtonGadgetGetState(w) == True);
        }, app);
    XtVaCreateManagedWidget("vsep0", xmSeparatorGadgetClass, view_menu, NULL);
    app->mi_view_inspector = add_menu_check_toggle(
        view_menu, "viewInspector", "Task Inspector", 'I', "Ctrl<Key>i", "Ctrl+I", False,
        [](Widget w, XtPointer c, XtPointer) {
            cmd_set_inspector_visible(static_cast<TodoGuiApp*>(c), XmToggleButtonGadgetGetState(w) == True);
        }, app);
    app->mi_compact_cards = add_menu_check_toggle(
        view_menu, "viewCompactCards", "Compact Cards", 'o', nullptr, nullptr, False,
        [](Widget w, XtPointer c, XtPointer) {
            cmd_set_compact_cards(static_cast<TodoGuiApp*>(c), XmToggleButtonGadgetGetState(w) == True);
        }, app);
    XtVaCreateManagedWidget("vsep1", xmSeparatorGadgetClass, view_menu, NULL);
    add_menu_btn(view_menu, "focusFilter", "Focus Filter", 'F', "Ctrl<Key>f", "Ctrl+F",
                 [](Widget, XtPointer c, XtPointer) {
                     auto* a = static_cast<TodoGuiApp*>(c);
                     if (a->filter_field) XmProcessTraversal(a->filter_field, XmTRAVERSE_CURRENT);
                 }, app);
    add_menu_btn(view_menu, "clearFilter", "Clear Filter", 'C', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_clear_all_filters(static_cast<TodoGuiApp*>(c)); }, app);

    // Help menu
    Widget help_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("helpMenu"), nullptr, 0);
    XmString s_help = XmStringCreateLocalized(const_cast<char*>("Help"));
    Widget hcas = XtVaCreateManagedWidget("helpCascade", xmCascadeButtonGadgetClass, mbar,
                                          XmNlabelString, s_help, XmNmnemonic, 'H', XmNsubMenuId, help_menu, NULL);
    XmStringFree(s_help);
    XtVaSetValues(mbar, XmNmenuHelpWidget, hcas, NULL);
    add_menu_btn(help_menu, "about", "About CK Todo...", 'A', nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_show_about(static_cast<TodoGuiApp*>(c)); }, app);

    // --- Toolbar ---
    app->toolbar_frame = XmCreateFrame(app->main_form, const_cast<char*>("toolbarFrame"), nullptr, 0);
    XtVaSetValues(app->toolbar_frame,
                  XmNshadowType, XmSHADOW_ETCHED_OUT,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, mbar,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(app->toolbar_frame);

    Widget tbar = XmCreateRowColumn(app->toolbar_frame, const_cast<char*>("toolbar"), nullptr, 0);
    XtVaSetValues(tbar,
                  XmNorientation, XmHORIZONTAL,
                  XmNpacking, XmPACK_TIGHT,
                  XmNspacing, 3,
                  XmNmarginWidth, 5,
                  XmNmarginHeight, 3,
                  NULL);

    // Board switcher option menu
    app->board_pulldown = XmCreatePulldownMenu(tbar, const_cast<char*>("boardPulldown"), nullptr, 0);
    XmString xboard_lbl = XmStringCreateLocalized(const_cast<char*>("Board:"));
    Arg ba[3];
    int bn = 0;
    XtSetArg(ba[bn], XmNlabelString, xboard_lbl); ++bn;
    XtSetArg(ba[bn], XmNsubMenuId, app->board_pulldown); ++bn;
    app->board_option_menu = XmCreateOptionMenu(tbar, const_cast<char*>("boardSelector"), ba, bn);
    XmStringFree(xboard_lbl);
    XtManageChild(app->board_option_menu);

    XtVaCreateManagedWidget("tbSep1", xmSeparatorGadgetClass, tbar, XmNorientation, XmVERTICAL, NULL);

    // Accurate icons for New, Move, Reload; crisp text buttons for Edit, Archive, Delete, Undo
    add_tool_btn(tbar, "tbNewTask", "New", "tab-new", "New Task (Ctrl+N)",
                 [](Widget, XtPointer c, XtPointer) { cmd_new_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_edit = add_tool_btn(tbar, "tbEditTask", "Edit", nullptr, "Edit Selected Task (Ctrl+E)",
                                [](Widget, XtPointer c, XtPointer) { cmd_edit_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_move = add_tool_btn(tbar, "tbMoveTask", "Move", "go-next", "Move Selected Task to Lane (Ctrl+M)",
                                [](Widget, XtPointer c, XtPointer) { cmd_move_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_archive = add_tool_btn(tbar, "tbArchiveTask", "Archive", nullptr, "Archive Selected Task",
                                   [](Widget, XtPointer c, XtPointer) { cmd_archive_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_delete = add_tool_btn(tbar, "tbDeleteTask", "Delete", nullptr, "Delete Selected Task",
                                  [](Widget, XtPointer c, XtPointer) { cmd_delete_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_undo = add_tool_btn(tbar, "tbUndo", "Undo", nullptr, "Undo (Ctrl+Z)",
                                [](Widget, XtPointer c, XtPointer) { cmd_undo(static_cast<TodoGuiApp*>(c)); }, app);

    XtVaCreateManagedWidget("tbSep2", xmSeparatorGadgetClass, tbar, XmNorientation, XmVERTICAL, NULL);

    // View mode toggle buttons
    Pixel toggle_sel_px = alloc_named_color(app->toplevel, "#9eb4d6", get_widget_bg(tbar));
    XmString xkan = XmStringCreateLocalized(const_cast<char*>("Kanban"));
    app->btn_view_kanban = XtVaCreateManagedWidget("tbKanban", xmToggleButtonWidgetClass, tbar,
                                                   XmNlabelString, xkan,
                                                   XmNindicatorOn, XmINDICATOR_NONE,
                                                   XmNfillOnSelect, True,
                                                   XmNselectColor, toggle_sel_px,
                                                   XmNshadowThickness, 2,
                                                   XmNset, True,
                                                   XmNmarginWidth, 7,
                                                   XmNmarginHeight, 3,
                                                   NULL);
    XmStringFree(xkan);
    XtAddCallback(app->btn_view_kanban, XmNvalueChangedCallback,
                  [](Widget, XtPointer c, XtPointer) {
                      cmd_set_view_mode(static_cast<TodoGuiApp*>(c), ViewMode::Kanban);
                  }, app);

    XmString xtbl = XmStringCreateLocalized(const_cast<char*>("Table"));
    app->btn_view_table = XtVaCreateManagedWidget("tbTable", xmToggleButtonWidgetClass, tbar,
                                                  XmNlabelString, xtbl,
                                                  XmNindicatorOn, XmINDICATOR_NONE,
                                                  XmNfillOnSelect, True,
                                                  XmNselectColor, toggle_sel_px,
                                                  XmNshadowThickness, 2,
                                                  XmNset, False,
                                                  XmNmarginWidth, 7,
                                                  XmNmarginHeight, 3,
                                                  NULL);
    XmStringFree(xtbl);
    XtAddCallback(app->btn_view_table, XmNvalueChangedCallback,
                  [](Widget, XtPointer c, XtPointer) {
                      cmd_set_view_mode(static_cast<TodoGuiApp*>(c), ViewMode::Table);
                  }, app);

    XmString xallb = XmStringCreateLocalized(const_cast<char*>("All Boards"));
    app->tb_all_boards = XtVaCreateManagedWidget("tbAllBoards", xmToggleButtonWidgetClass, tbar,
                                                 XmNlabelString, xallb,
                                                 XmNindicatorOn, XmINDICATOR_NONE,
                                                 XmNfillOnSelect, True,
                                                 XmNselectColor, toggle_sel_px,
                                                 XmNshadowThickness, 2,
                                                 XmNset, False,
                                                 XmNsensitive, False,
                                                 XmNmarginWidth, 6,
                                                 XmNmarginHeight, 3,
                                                 NULL);
    XmStringFree(xallb);
    XtAddCallback(app->tb_all_boards, XmNvalueChangedCallback,
                  [](Widget w, XtPointer c, XtPointer) {
                      cmd_set_table_all_boards(static_cast<TodoGuiApp*>(c), XmToggleButtonGetState(w) == True);
                  }, app);

    XmString xinsp = XmStringCreateLocalized(const_cast<char*>("Inspector"));
    app->tb_inspector = XtVaCreateManagedWidget("tbInspector", xmToggleButtonWidgetClass, tbar,
                                                XmNlabelString, xinsp,
                                                XmNindicatorOn, XmINDICATOR_NONE,
                                                XmNfillOnSelect, True,
                                                XmNselectColor, toggle_sel_px,
                                                XmNshadowThickness, 2,
                                                XmNset, False,
                                                XmNmarginWidth, 6,
                                                XmNmarginHeight, 3,
                                                NULL);
    XmStringFree(xinsp);
    XtAddCallback(app->tb_inspector, XmNvalueChangedCallback,
                  [](Widget w, XtPointer c, XtPointer) {
                      cmd_set_inspector_visible(static_cast<TodoGuiApp*>(c), XmToggleButtonGetState(w) == True);
                  }, app);

    add_tool_btn(tbar, "tbReload", "Reload", "view-refresh", "Reload Workspace (Ctrl+R)",
                 [](Widget, XtPointer c, XtPointer) { cmd_reload(static_cast<TodoGuiApp*>(c), true); }, app);

    XtVaCreateManagedWidget("tbSep3", xmSeparatorGadgetClass, tbar, XmNorientation, XmVERTICAL, NULL);

    // Filter input + quick-filter chips + live match badge
    XmString xfilt = XmStringCreateLocalized(const_cast<char*>("Filter:"));
    XtVaCreateManagedWidget("tbFilterLbl", xmLabelGadgetClass, tbar, XmNlabelString, xfilt, NULL);
    XmStringFree(xfilt);
    app->filter_field = XtVaCreateManagedWidget("tbFilterField", xmTextFieldWidgetClass, tbar,
                                                XmNcolumns, 12,
                                                XmNmarginHeight, todo_scaled_dim(app->toplevel, 3),
                                                NULL);
    XtAddEventHandler(app->filter_field, KeyPressMask, False, on_filter_field_key, app);
    XtAddCallback(app->filter_field, XmNvalueChangedCallback,
                  [](Widget w, XtPointer c, XtPointer) {
                      auto* a = static_cast<TodoGuiApp*>(c);
                      char* raw = XmTextFieldGetString(w);
                      a->filter.query = raw ? trim_copy(raw) : "";
                      if (raw) XtFree(raw);
                      apply_filter_change(a);
                  }, app);

    Pixel chip_overdue_px = alloc_named_color(app->toplevel, "#e6a6a6", toggle_sel_px);
    Pixel chip_today_px = alloc_named_color(app->toplevel, "#e6cf99", toggle_sel_px);
    app->chip_overdue = add_filter_chip(
        tbar, "tbChipOverdue", "Overdue", chip_overdue_px,
        [](Widget w, XtPointer c, XtPointer) {
            auto* a = static_cast<TodoGuiApp*>(c);
            a->filter.only_overdue = (XmToggleButtonGetState(w) == True);
            apply_filter_change(a);
        }, app);
    app->chip_today = add_filter_chip(
        tbar, "tbChipToday", "Today", chip_today_px,
        [](Widget w, XtPointer c, XtPointer) {
            auto* a = static_cast<TodoGuiApp*>(c);
            a->filter.only_today = (XmToggleButtonGetState(w) == True);
            apply_filter_change(a);
        }, app);
    app->chip_high = add_filter_chip(
        tbar, "tbChipHigh", "High", chip_overdue_px,
        [](Widget w, XtPointer c, XtPointer) {
            auto* a = static_cast<TodoGuiApp*>(c);
            a->filter.only_high = (XmToggleButtonGetState(w) == True);
            apply_filter_change(a);
        }, app);

    XmString xempty_badge = XmStringCreateLocalized(const_cast<char*>(""));
    app->filter_count_label = XtVaCreateManagedWidget(
        "tbFilterCount", xmLabelGadgetClass, tbar,
        XmNlabelString, xempty_badge,
        XmNforeground, alloc_named_color(app->toplevel, "#3568c8", get_widget_fg(tbar)),
        NULL);
    XmStringFree(xempty_badge);

    add_tool_btn(tbar, "tbClearFilter", "Clear", nullptr, "Clear Filter",
                 [](Widget, XtPointer c, XtPointer) { cmd_clear_all_filters(static_cast<TodoGuiApp*>(c)); }, app);

    XtManageChild(tbar);

    // --- Status Bar ---
    Widget sframe = XmCreateFrame(app->main_form, const_cast<char*>("statusFrame"), nullptr, 0);
    XtVaSetValues(sframe,
                  XmNshadowType, XmSHADOW_IN,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 6,
                  XmNrightOffset, 6,
                  XmNbottomOffset, 6,
                  NULL);
    XtManageChild(sframe);
    app->status_label = XtVaCreateManagedWidget("statusLabel", xmLabelGadgetClass, sframe,
                                                XmNalignment, XmALIGNMENT_BEGINNING,
                                                XmNmarginWidth, 6,
                                                XmNmarginHeight, 3,
                                                XmNrecomputeSize, False,
                                                NULL);

    // --- Selected Task Detail Strip ---
    Widget dframe = XmCreateFrame(app->main_form, const_cast<char*>("detailFrame"), nullptr, 0);
    XtVaSetValues(dframe,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, sframe,
                  XmNbottomOffset, 4,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 6,
                  XmNrightOffset, 6,
                  NULL);
    XtManageChild(dframe);
    app->detail_label = XtVaCreateManagedWidget("detailLabel", xmLabelGadgetClass, dframe,
                                                XmNalignment, XmALIGNMENT_BEGINNING,
                                                XmNmarginWidth, 8,
                                                XmNmarginHeight, 4,
                                                XmNrecomputeSize, False,
                                                NULL);

    // --- Main Content Container (Kanban / Table + Collapsible Side Inspector) ---
    app->content_form = XmCreateForm(app->main_form, const_cast<char*>("contentForm"), nullptr, 0);
    XtVaSetValues(app->content_form,
                  XmNtopAttachment, XmATTACH_WIDGET,
                  XmNtopWidget, app->toolbar_frame,
                  XmNtopOffset, 6,
                  XmNbottomAttachment, XmATTACH_WIDGET,
                  XmNbottomWidget, dframe,
                  XmNbottomOffset, 6,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNleftOffset, 6,
                  XmNrightOffset, 6,
                  NULL);
    XtManageChild(app->content_form);

    // Collapsible right-hand Side Inspector Pane (managed when inspector_visible)
    const Dimension insp_w = todo_scaled_dim(app->toplevel, kInspectorWidth);
    app->inspector_frame = XmCreateFrame(app->content_form, const_cast<char*>("inspectorFrame"), nullptr, 0);
    XtVaSetValues(app->inspector_frame,
                  XmNshadowType, XmSHADOW_ETCHED_IN,
                  XmNwidth, insp_w,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    {
        Widget iform = XtVaCreateManagedWidget("inspectorForm", xmFormWidgetClass, app->inspector_frame,
                                               XmNwidth, static_cast<Dimension>(insp_w > 8 ? insp_w - 8 : insp_w),
                                               XmNresizePolicy, XmRESIZE_NONE,
                                               XmNmarginWidth, 8,
                                               XmNmarginHeight, 6,
                                               NULL);
        XmString xclose = XmStringCreateLocalized(const_cast<char*>("X"));
        Widget close_btn = XtVaCreateManagedWidget("inspectorCloseBtn", xmPushButtonWidgetClass, iform,
                                                   XmNlabelString, xclose,
                                                   XmNmarginWidth, 4,
                                                   XmNmarginHeight, 1,
                                                   XmNtopAttachment, XmATTACH_FORM,
                                                   XmNrightAttachment, XmATTACH_FORM,
                                                   NULL);
        XmStringFree(xclose);
        XtAddCallback(close_btn, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          cmd_set_inspector_visible(static_cast<TodoGuiApp*>(c), false);
                      }, app);

        XmString xihdr = XmStringCreateLocalized(const_cast<char*>("Task Inspector"));
        Widget ihdr = XtVaCreateManagedWidget("inspectorHeader", xmLabelGadgetClass, iform,
                                              XmNlabelString, xihdr,
                                              XmNalignment, XmALIGNMENT_BEGINNING,
                                              XmNtopAttachment, XmATTACH_FORM,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_WIDGET,
                                              XmNrightWidget, close_btn,
                                              XmNrightOffset, 4,
                                              NULL);
        XmStringFree(xihdr);

        XmString xmeta = XmStringCreateLocalized(const_cast<char*>("No task selected"));
        app->inspector_meta_label = XtVaCreateManagedWidget(
            "inspectorMeta", xmLabelGadgetClass, iform,
            XmNlabelString, xmeta,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNforeground, alloc_named_color(app->toplevel, "#284b82", get_widget_fg(iform)),
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, close_btn,
            XmNtopOffset, 4,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL);
        XmStringFree(xmeta);

        XmString xaud = XmStringCreateLocalized(const_cast<char*>(" "));
        app->inspector_audit_label = XtVaCreateManagedWidget(
            "inspectorAudit", xmLabelGadgetClass, iform,
            XmNlabelString, xaud,
            XmNalignment, XmALIGNMENT_BEGINNING,
            XmNforeground, alloc_named_color(app->toplevel, "#585c62", get_widget_fg(iform)),
            XmNtopAttachment, XmATTACH_WIDGET,
            XmNtopWidget, app->inspector_meta_label,
            XmNtopOffset, 2,
            XmNleftAttachment, XmATTACH_FORM,
            XmNrightAttachment, XmATTACH_FORM,
            NULL);
        XmStringFree(xaud);

        Widget isep = XtVaCreateManagedWidget("inspectorSep", xmSeparatorGadgetClass, iform,
                                              XmNtopAttachment, XmATTACH_WIDGET,
                                              XmNtopWidget, app->inspector_audit_label,
                                              XmNtopOffset, 4,
                                              XmNleftAttachment, XmATTACH_FORM,
                                              XmNrightAttachment, XmATTACH_FORM,
                                              NULL);

        auto on_inspector_modified = [](Widget, XtPointer c, XtPointer) {
            auto* a = static_cast<TodoGuiApp*>(c);
            if (!a || a->inspector_updating || !a->inspector_task_id) return;
            a->inspector_dirty = true;
            update_inspector_dirty_ui(a);
        };

        XmString xtl = XmStringCreateLocalized(const_cast<char*>("Title:"));
        Widget title_lbl = XtVaCreateManagedWidget("inspTitleLbl", xmLabelGadgetClass, iform,
                                                   XmNlabelString, xtl,
                                                   XmNalignment, XmALIGNMENT_BEGINNING,
                                                   XmNtopAttachment, XmATTACH_WIDGET,
                                                   XmNtopWidget, isep,
                                                   XmNtopOffset, 6,
                                                   XmNleftAttachment, XmATTACH_FORM,
                                                   NULL);
        XmStringFree(xtl);
        app->inspector_title_field = XtVaCreateManagedWidget("inspTitleField", xmTextFieldWidgetClass, iform,
                                                             XmNtopAttachment, XmATTACH_WIDGET,
                                                             XmNtopWidget, title_lbl,
                                                             XmNtopOffset, 2,
                                                             XmNleftAttachment, XmATTACH_FORM,
                                                             XmNrightAttachment, XmATTACH_FORM,
                                                             NULL);
        XtAddCallback(app->inspector_title_field, XmNvalueChangedCallback, on_inspector_modified, app);
        XtAddCallback(app->inspector_title_field, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) {
                          auto* a = static_cast<TodoGuiApp*>(c);
                          if (a && a->inspector_dirty) cmd_inspector_apply(a);
                      }, app);

        XmString xdl = XmStringCreateLocalized(const_cast<char*>("Details:"));
        Widget det_lbl = XtVaCreateManagedWidget("inspDetLbl", xmLabelGadgetClass, iform,
                                                 XmNlabelString, xdl,
                                                 XmNalignment, XmALIGNMENT_BEGINNING,
                                                 XmNtopAttachment, XmATTACH_WIDGET,
                                                 XmNtopWidget, app->inspector_title_field,
                                                 XmNtopOffset, 6,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 NULL);
        XmStringFree(xdl);
        Arg idta[4];
        int idtn = 0;
        XtSetArg(idta[idtn], XmNeditMode, XmMULTI_LINE_EDIT); ++idtn;
        XtSetArg(idta[idtn], XmNrows, 4); ++idtn;
        XtSetArg(idta[idtn], XmNwordWrap, True); ++idtn;
        app->inspector_details_text = XmCreateScrolledText(iform, const_cast<char*>("inspDetailsText"), idta, idtn);
        XtVaSetValues(XtParent(app->inspector_details_text),
                      XmNtopAttachment, XmATTACH_WIDGET,
                      XmNtopWidget, det_lbl,
                      XmNtopOffset, 2,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      NULL);
        XtManageChild(app->inspector_details_text);
        XtAddCallback(app->inspector_details_text, XmNvalueChangedCallback, on_inspector_modified, app);

        // Bottom Apply / Revert / Status row
        Widget btn_row = XtVaCreateManagedWidget("inspBtnRow", xmRowColumnWidgetClass, iform,
                                                 XmNorientation, XmHORIZONTAL,
                                                 XmNpacking, XmPACK_TIGHT,
                                                 XmNspacing, 6,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 NULL);
        XmString xapp = XmStringCreateLocalized(const_cast<char*>("Apply"));
        app->inspector_apply_btn = XtVaCreateManagedWidget("inspApplyBtn", xmPushButtonWidgetClass, btn_row,
                                                           XmNlabelString, xapp,
                                                           XmNsensitive, False,
                                                           XmNmarginWidth, 10,
                                                           XmNmarginHeight, 2,
                                                           NULL);
        XmStringFree(xapp);
        XtAddCallback(app->inspector_apply_btn, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) { cmd_inspector_apply(static_cast<TodoGuiApp*>(c)); }, app);

        XmString xrev = XmStringCreateLocalized(const_cast<char*>("Revert"));
        app->inspector_revert_btn = XtVaCreateManagedWidget("inspRevertBtn", xmPushButtonWidgetClass, btn_row,
                                                            XmNlabelString, xrev,
                                                            XmNsensitive, False,
                                                            XmNmarginWidth, 10,
                                                            XmNmarginHeight, 2,
                                                            NULL);
        XmStringFree(xrev);
        XtAddCallback(app->inspector_revert_btn, XmNactivateCallback,
                      [](Widget, XtPointer c, XtPointer) { cmd_inspector_revert(static_cast<TodoGuiApp*>(c)); }, app);

        XmString xdirty = XmStringCreateLocalized(const_cast<char*>(""));
        app->inspector_dirty_label = XtVaCreateManagedWidget(
            "inspDirtyLbl", xmLabelGadgetClass, btn_row,
            XmNlabelString, xdirty,
            XmNforeground, alloc_named_color(app->toplevel, "#585c62", get_widget_fg(iform)),
            NULL);
        XmStringFree(xdirty);

        // Note (fills remaining vertical space between Details and button row)
        XmString xnl = XmStringCreateLocalized(const_cast<char*>("Note:"));
        Widget note_lbl = XtVaCreateManagedWidget("inspNoteLbl", xmLabelGadgetClass, iform,
                                                  XmNlabelString, xnl,
                                                  XmNalignment, XmALIGNMENT_BEGINNING,
                                                  XmNtopAttachment, XmATTACH_WIDGET,
                                                  XmNtopWidget, XtParent(app->inspector_details_text),
                                                  XmNtopOffset, 6,
                                                  XmNleftAttachment, XmATTACH_FORM,
                                                  NULL);
        XmStringFree(xnl);
        Arg inta[3];
        int intn = 0;
        XtSetArg(inta[intn], XmNeditMode, XmMULTI_LINE_EDIT); ++intn;
        XtSetArg(inta[intn], XmNwordWrap, True); ++intn;
        app->inspector_note_text = XmCreateScrolledText(iform, const_cast<char*>("inspNoteText"), inta, intn);
        XtVaSetValues(XtParent(app->inspector_note_text),
                      XmNtopAttachment, XmATTACH_WIDGET,
                      XmNtopWidget, note_lbl,
                      XmNtopOffset, 2,
                      XmNbottomAttachment, XmATTACH_WIDGET,
                      XmNbottomWidget, btn_row,
                      XmNbottomOffset, 6,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_FORM,
                      NULL);
        XtManageChild(app->inspector_note_text);
        XtAddCallback(app->inspector_note_text, XmNvalueChangedCallback, on_inspector_modified, app);
        (void)ihdr;
    }

    // Left main view pane (hosts Kanban or Table)
    app->main_view_pane = XmCreateForm(app->content_form, const_cast<char*>("mainViewPane"), nullptr, 0);
    XtVaSetValues(app->main_view_pane,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);
    XtManageChild(app->main_view_pane);

    // Kanban scrolled area (outer horizontal scroll across lane columns)
    app->kanban_scroll = XtVaCreateManagedWidget("kanbanScroll", xmScrolledWindowWidgetClass, app->main_view_pane,
                                                 XmNscrollingPolicy, XmAUTOMATIC,
                                                 XmNscrollBarDisplayPolicy, XmAS_NEEDED,
                                                 XmNtopAttachment, XmATTACH_FORM,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 NULL);
    // Outer kanban_scroll handles horizontal scrolling across lanes; each lane
    // manages its own vertical scrolling independently.
    Widget kanban_vsb = nullptr;
    XtVaGetValues(app->kanban_scroll, XmNverticalScrollBar, &kanban_vsb, NULL);
    if (kanban_vsb) {
        XtUnmanageChild(kanban_vsb);
    }
    XtAddEventHandler(app->kanban_scroll, StructureNotifyMask, False, on_kanban_scroll_resize, app);
    app->kanban_row = XtVaCreateManagedWidget("kanbanRow", xmRowColumnWidgetClass, app->kanban_scroll,
                                              XmNorientation, XmHORIZONTAL,
                                              XmNpacking, XmPACK_TIGHT,
                                              XmNspacing, 10,
                                              XmNmarginWidth, 6,
                                              XmNmarginHeight, 6,
                                              NULL);

    // Sortable Table area (using shared virtual CkTable)
    app->table_container = XmCreateForm(app->main_view_pane, const_cast<char*>("tableContainer"), nullptr, 0);
    XtVaSetValues(app->table_container,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNleftAttachment, XmATTACH_FORM,
                  XmNrightAttachment, XmATTACH_FORM,
                  NULL);

    app->table_scrollbar = XmCreateScrollBar(app->table_container, const_cast<char*>("todoTableScrollBar"), nullptr, 0);
    XtVaSetValues(app->table_scrollbar,
                  XmNrightAttachment, XmATTACH_FORM,
                  XmNtopAttachment, XmATTACH_FORM,
                  XmNbottomAttachment, XmATTACH_FORM,
                  XmNwidth, 20,
                  NULL);
    XtAddCallback(app->table_scrollbar, XmNvalueChangedCallback, on_table_scroll, app);
    XtAddCallback(app->table_scrollbar, XmNdragCallback, on_table_scroll, app);
    XtManageChild(app->table_scrollbar);

    static const TableColumnDef kColumns[] = {
        {"id", "ID", TABLE_ALIGN_RIGHT, True, True, 7},
        {"title", "Title", TABLE_ALIGN_LEFT, False, True, 33},
        {"lane", "Lane", TABLE_ALIGN_LEFT, False, True, 10},
        {"priority", "Priority", TABLE_ALIGN_LEFT, False, True, 8},
        {"due", "Due", TABLE_ALIGN_LEFT, False, True, 12},
        {"color", "Color", TABLE_ALIGN_LEFT, False, True, 8},
        {"modified", "Modified", TABLE_ALIGN_LEFT, False, True, 15},
        {"by", "By", TABLE_ALIGN_LEFT, False, True, 7},
    };
    app->table = ck_table_create_virtual(app->table_container, "todoTable", kColumns,
                                         static_cast<int>(TableColumn::Count));
    if (app->table) {
        Widget tw = ck_table_get_widget(app->table);
        XtVaSetValues(tw,
                      XmNtopAttachment, XmATTACH_FORM,
                      XmNbottomAttachment, XmATTACH_FORM,
                      XmNleftAttachment, XmATTACH_FORM,
                      XmNrightAttachment, XmATTACH_WIDGET,
                      XmNrightWidget, app->table_scrollbar,
                      XmNrightOffset, 4,
                      NULL);
        ck_table_set_grid(app->table, True);
        ck_table_set_alternate_row_colors(app->table, True);
        ck_table_set_virtual_callbacks(app->table, table_cell_text, table_cell_number, table_sort_compare, app);
        ck_table_set_virtual_viewport_changed_callback(app->table, on_table_viewport_changed, app);
        ck_table_set_virtual_selection_callback(app->table, on_table_select, app);
        ck_table_set_virtual_activate_callback(app->table, on_table_activate, app);
        ck_table_set_virtual_context_callback(app->table, on_table_context_menu, app);
        ck_table_set_virtual_cell_color_callback(app->table, table_cell_color, app);
    }

    // WM protocols
    Atom wm_del = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(app->toplevel, wm_del, on_wm_close, app);
    Atom wm_save = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_SAVE_YOURSELF"), False);
    XmAddWMProtocolCallback(app->toplevel, wm_save, on_save_session, app);
}

bool prompt_initial_workspace(TodoGuiApp* app) {
    Widget dlg = XmCreateQuestionDialog(app->toplevel, const_cast<char*>("initWsDialog"), nullptr, 0);
    std::string msg = "No TODO workspace exists yet in:\n" + app->data_directory +
                      "\n\nChoose OK to create a guided starter workspace, "
                      "or Cancel to create an empty workspace.";
    XmString xtitle = XmStringCreateLocalized(const_cast<char*>("Create TODO Workspace"));
    XmString xmsg = XmStringCreateLtoR(const_cast<char*>(msg.c_str()), XmFONTLIST_DEFAULT_TAG);
    XmString xok = XmStringCreateLocalized(const_cast<char*>("Guided Workspace"));
    XmString xcancel = XmStringCreateLocalized(const_cast<char*>("Empty Workspace"));
    XtVaSetValues(dlg,
                  XmNdialogTitle, xtitle,
                  XmNmessageString, xmsg,
                  XmNokLabelString, xok,
                  XmNcancelLabelString, xcancel,
                  XmNdefaultButtonType, XmDIALOG_OK_BUTTON,
                  XmNdialogStyle, XmDIALOG_PRIMARY_APPLICATION_MODAL,
                  NULL);
    XmStringFree(xtitle);
    XmStringFree(xmsg);
    XmStringFree(xok);
    XmStringFree(xcancel);
    if (Widget help = XmMessageBoxGetChild(dlg, XmDIALOG_HELP_BUTTON)) XtUnmanageChild(help);

    int choice = 0;  // 1 = guided, 2 = empty, -1 = closed
    auto on_guided = [](Widget, XtPointer c, XtPointer) { *static_cast<int*>(c) = 1; };
    auto on_empty = [](Widget, XtPointer c, XtPointer) { *static_cast<int*>(c) = 2; };
    auto on_close = [](Widget, XtPointer c, XtPointer) { *static_cast<int*>(c) = -1; };
    XtAddCallback(dlg, XmNokCallback, on_guided, &choice);
    XtAddCallback(dlg, XmNcancelCallback, on_empty, &choice);
    Atom wm_del = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(XtParent(dlg), wm_del, on_close, &choice);

    ++app->modal_depth;
    XtManageChild(dlg);
    while (choice == 0 && !app->shutting_down) {
        XEvent ev;
        XtAppNextEvent(app->app_ctx, &ev);
        XtDispatchEvent(&ev);
    }
    --app->modal_depth;
    XtDestroyWidget(XtParent(dlg));

    if (choice == -1 || app->shutting_down) return false;
    const auto created = app->controller->create(choice == 1 ? InitialWorkspace::Guided : InitialWorkspace::Empty);
    if (!created) {
        handle_controller_error(app, created.error, "Create Workspace");
        return false;
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    // Parse CDE -session before Xt and app CLI parsing
    char* session_id = session_parse_argument(&argc, argv);

    // Initialize Xt/Motif first so standard Xt flags (-display, -geometry, etc.) are consumed
    TodoGuiApp app;
    app.exec_path = (argc > 0 && argv[0]) ? argv[0] : "ck-todo-gui";

    // Pre-scan for --help / --version before touching X11 display so CLI queries work headless
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            std::cout << todo_usage();
            std::free(session_id);
            return 0;
        }
        if (arg == "--version") {
            std::cout << "ck-todo-gui 1.0 (CK Core Apps, compatible with ck-todo schema v2)\n";
            std::free(session_id);
            return 0;
        }
    }

    XtSetLanguageProc(nullptr, nullptr, nullptr);
    app.toplevel = XtVaAppInitialize(&app.app_ctx, "CkTodoGui", nullptr, 0, &argc, argv, nullptr, NULL);
    if (!app.toplevel) {
        std::cerr << "ck-todo-gui: failed to initialize X11/Motif display\n";
        std::free(session_id);
        return 1;
    }

    // Parse remaining ck-todo-compatible CLI arguments
    std::vector<std::string_view> cli_args;
    for (int i = 1; i < argc; ++i) cli_args.emplace_back(argv[i]);
    const auto parsed = parse_todo_arguments(cli_args);
    if (!parsed) {
        std::cerr << "ck-todo-gui: " << parsed.diagnostic << "\n\n" << todo_usage();
        std::free(session_id);
        return 2;
    }
    const TodoLaunchOptions& opts = *parsed.value;

    (void)DtInitialize(XtDisplay(app.toplevel), app.toplevel,
                       const_cast<char*>("ck-todo-gui"), const_cast<char*>("CkTodoGui"));
    about_set_window_icon_ck_core(app.toplevel);

    app.session_data = session_data_create(session_id);
    std::free(session_id);

    // Configure repository & controller
    app.demo_mode = opts.demo;
    if (opts.demo) {
        app.user_identity = "demo";
        app.workspace_desc = "in-memory demo workspace";
        app.clock = std::make_unique<FixedCalendarClock>(CalendarReading{
            IsoTimestamp{"2026-08-25T12:00:00Z"},
            IsoDate{"2026-08-25"},
            IsoTime{"14:30"},
        });
        const auto guided = TodoWorkspace::guided({IsoTimestamp{"2026-08-25T12:00:00Z"}, "demo"});
        if (!guided) {
            std::cerr << "ck-todo-gui: cannot create demo workspace: " << guided.error.diagnostic << '\n';
            return 1;
        }
        app.repository = std::make_unique<MemoryTodoRepository>(*guided.value);
    } else {
        app.user_identity = resolve_current_user_identity();
        app.data_directory = opts.data_directory ? *opts.data_directory : resolve_default_data_directory();
        if (app.data_directory.empty()) {
            std::cerr << "ck-todo-gui: cannot resolve configuration directory; use --data-dir PATH\n";
            return 2;
        }
        app.workspace_desc = app.data_directory;
        app.clock = std::make_unique<SystemCalendarClock>();
        app.repository = std::make_unique<PosixTodoRepository>(app.data_directory);
    }

    app.controller = std::make_unique<TodoController>(*app.repository, *app.clock, app.user_identity);

    build_ui(&app);

    // Load persisted UI-only view preferences before -session overrides
    load_view_preferences(&app);

    // Restore CDE session geometry/view if present
    if (app.session_data && session_load(app.toplevel, app.session_data)) {
        session_apply_geometry(app.toplevel, app.session_data, "x", "y", "w", "h");
        if (const char* v = session_data_get(app.session_data, "view")) {
            if (std::strcmp(v, "table") == 0) app.view_mode = ViewMode::Table;
        }
    }

    XtRealizeWidget(app.toplevel);

    // Open or initialize workspace
    const auto opened = app.controller->open();
    if (!opened) {
        show_message_dialog(&app, XmDIALOG_ERROR, "Cannot Open Workspace",
                            "Failed to open TODO workspace in " + app.workspace_desc + ":\n\n" +
                            opened.error.diagnostic);
        session_data_free(app.session_data);
        return 1;
    }
    if (*opened.value == WorkspaceOpenState::Missing) {
        if (!prompt_initial_workspace(&app)) {
            session_data_free(app.session_data);
            return 0;
        }
    }

    // Honor --board NAME if specified
    if (opts.board_name && app.controller->workspace()) {
        for (const auto& b : app.controller->workspace()->snapshot().boards) {
            if (b.name == *opts.board_name) {
                app.active_board_id = b.id;
                (void)app.controller->switch_board(b.id);
                break;
            }
        }
    }

    // Sync persisted toggle states before initial render
    if (app.tb_all_boards) XmToggleButtonSetState(app.tb_all_boards, app.table_all_boards ? True : False, False);
    if (app.mi_table_all_boards) XmToggleButtonGadgetSetState(app.mi_table_all_boards, app.table_all_boards ? True : False, False);
    if (app.mi_compact_cards) XmToggleButtonGadgetSetState(app.mi_compact_cards, app.compact_cards ? True : False, False);

    ensure_valid_selection(&app);
    rebuild_board_selector(&app);
    cmd_set_inspector_visible(&app, app.inspector_visible);
    cmd_set_view_mode(&app, app.view_mode);
    update_action_sensitivity(&app);
    update_detail_and_status(&app);
    update_dynamic_window_icon(&app);

    app.poll_timer = XtAppAddTimeOut(app.app_ctx, kPollIntervalMs, on_poll_timer, &app);
    static TodoGuiApp* s_theme_app = nullptr;
    static XtEventDispatchProc s_prev_prop_dispatch = nullptr;
    static Atom s_theme_state_atom = 0;
    static XtIntervalId s_theme_timer = 0;
    s_theme_app = &app;
    s_theme_state_atom = XInternAtom(XtDisplay(app.toplevel), "_DT_COLOR_THEME_STATE", False);
    s_prev_prop_dispatch = XtSetEventDispatcher(
        XtDisplay(app.toplevel), PropertyNotify,
        [](XEvent* ev) -> Boolean {
            Boolean handled = s_prev_prop_dispatch ? s_prev_prop_dispatch(ev) : False;
            if (ev && ev->type == PropertyNotify && s_theme_app && s_theme_app->toplevel &&
                s_theme_app->app_ctx && s_theme_state_atom != 0 &&
                ev->xproperty.window == DefaultRootWindow(XtDisplay(s_theme_app->toplevel)) &&
                ev->xproperty.atom == s_theme_state_atom &&
                s_theme_app->view_mode == ViewMode::Kanban) {
                if (s_theme_timer) XtRemoveTimeOut(s_theme_timer);
                s_theme_timer = XtAppAddTimeOut(
                    s_theme_app->app_ctx, 120,
                    [](XtPointer, XtIntervalId*) {
                        s_theme_timer = 0;
                        if (s_theme_app && s_theme_app->view_mode == ViewMode::Kanban) {
                            rebuild_kanban_view(s_theme_app);
                        }
                    },
                    nullptr);
            }
            return handled;
        });
    ck_dpi_register_scale_change(
        app.toplevel,
        [](Widget w, double old_scale, double new_scale, XtPointer closure) {
            auto* a = static_cast<TodoGuiApp*>(closure);
            if (!a || !a->toplevel || !XtIsRealized(a->toplevel)) return;
            if (old_scale <= 0.25) old_scale = 1.0;
            if (new_scale <= 0.25) new_scale = 1.0;
            const double ratio = new_scale / old_scale;
            Dimension cur_w = 0, cur_h = 0;
            XtVaGetValues(a->toplevel, XmNwidth, &cur_w, XmNheight, &cur_h, NULL);
            if (cur_w > 0 && cur_h > 0 && std::fabs(ratio - 1.0) > 0.01) {
                Screen* scr = XtScreen(a->toplevel);
                const Dimension max_w = static_cast<Dimension>(WidthOfScreen(scr) * 9 / 10);
                const Dimension max_h = static_cast<Dimension>(HeightOfScreen(scr) * 9 / 10);
                Dimension next_w = static_cast<Dimension>(std::lround(static_cast<double>(cur_w) * ratio));
                Dimension next_h = static_cast<Dimension>(std::lround(static_cast<double>(cur_h) * ratio));
                if (next_w < 320) next_w = 320;
                if (next_h < 240) next_h = 240;
                if (max_w > 0 && next_w > max_w) next_w = max_w;
                if (max_h > 0 && next_h > max_h) next_h = max_h;
                XtVaSetValues(a->toplevel, XmNwidth, next_w, XmNheight, next_h, NULL);
            }
            const Dimension insp_w = ck_dpi_scale_dim(kInspectorWidth, new_scale);
            if (a->inspector_frame) {
                XtVaSetValues(a->inspector_frame, XmNwidth, insp_w, NULL);
                WidgetList children = nullptr;
                Cardinal nchildren = 0;
                XtVaGetValues(a->inspector_frame, XmNchildren, &children, XmNnumChildren, &nchildren, NULL);
                if (children && nchildren > 0 && children[0]) {
                    XtVaSetValues(children[0],
                                  XmNwidth, static_cast<Dimension>(insp_w > 8 ? insp_w - 8 : insp_w),
                                  NULL);
                }
            }
            if (a->view_mode == ViewMode::Kanban) {
                rebuild_kanban_view(a);
            }
            update_detail_and_status(a);
            (void)w;
        },
        &app);
    while (!XtAppGetExitFlag(app.app_ctx) && !app.shutting_down) {
        XEvent ev;
        XtAppNextEvent(app.app_ctx, &ev);
        if (!handle_global_key_event(&app, &ev)) {
            XtDispatchEvent(&ev);
        }
    }

    if (app.poll_timer) XtRemoveTimeOut(app.poll_timer);
    if (app.status_timer) XtRemoveTimeOut(app.status_timer);
    if (app.scroll_restore_timer) XtRemoveTimeOut(app.scroll_restore_timer);
    if (app.drop_flash_timer) XtRemoveTimeOut(app.drop_flash_timer);
    if (app.resize_debounce_timer) XtRemoveTimeOut(app.resize_debounce_timer);
    if (app.drag.autoscroll_timer) XtRemoveTimeOut(app.drag.autoscroll_timer);
    destroy_active_popup_menu(&app);
    if (app.toplevel && XtIsRealized(app.toplevel)) {
        XtVaSetValues(app.toplevel, XmNiconPixmap, XmUNSPECIFIED_PIXMAP, NULL);
    }
    app.dynamic_icon.destroy();
    if (app.drag.drag_cursor != 0) XFreeCursor(XtDisplay(app.toplevel), app.drag.drag_cursor);
    if (app.table) ck_table_destroy(app.table);
    session_data_free(app.session_data);
    return 0;
}
