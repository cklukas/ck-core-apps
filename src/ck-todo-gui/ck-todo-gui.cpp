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
#include <string>
#include <string_view>
#include <vector>

#include <Xm/CascadeBG.h>
#include <Xm/DialogS.h>
#include <Xm/Form.h>
#include <Xm/Frame.h>
#include <Xm/Label.h>
#include <Xm/LabelG.h>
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
#include <X11/cursorfont.h>
#include <X11/keysym.h>

#include <Dt/Dt.h>
#include <Dt/Session.h>

extern "C" {
#include "../shared/about_dialog.h"
#include "../shared/ck-table/ck_table.h"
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
constexpr int kDragThresholdPx = 6;
constexpr Time kDoubleClickMs = 400;
constexpr Dimension kLaneColumnWidth = 276;

enum class ViewMode { Kanban, Table };

struct CardViewRef {
    TaskId task_id;
    LaneId lane_id;
    Widget frame = nullptr;
};

struct LaneColumnView {
    LaneId lane_id;
    Widget frame = nullptr;
    Widget header = nullptr;
    Widget list_rc = nullptr;
    Pixel normal_border_pixel = 0;
    std::vector<CardViewRef> cards;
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
    Widget ghost_shell = nullptr;
    Widget drop_indicator_shell = nullptr;
    std::optional<LaneId> hovered_lane_id;
    std::optional<TaskId> drop_before_task_id;
    Cursor drag_cursor = 0;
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
    Widget filter_field = nullptr;

    Widget content_form = nullptr;
    Widget kanban_scroll = nullptr;
    Widget kanban_row = nullptr;
    Widget table_container = nullptr;
    Widget table_scrollbar = nullptr;
    CkTable* table = nullptr;
    int table_row_start = 0;

    Widget detail_label = nullptr;
    Widget status_label = nullptr;
    Widget about_shell = nullptr;

    // Task action widgets whose sensitivity depends on selection
    Widget tb_edit = nullptr;
    Widget tb_move = nullptr;
    Widget tb_archive = nullptr;
    Widget tb_delete = nullptr;
    Widget mi_edit = nullptr;
    Widget mi_move = nullptr;
    Widget mi_move_left = nullptr;
    Widget mi_move_right = nullptr;
    Widget mi_move_up = nullptr;
    Widget mi_move_down = nullptr;
    Widget mi_archive = nullptr;
    Widget mi_delete = nullptr;

    SessionData* session_data = nullptr;
    std::string exec_path;

    bool demo_mode = false;
    std::string data_directory;
    std::string workspace_desc;
    std::string user_identity;

    std::unique_ptr<CalendarClock> clock;
    std::unique_ptr<TodoRepository> repository;
    std::unique_ptr<TodoController> controller;

    ViewMode view_mode = ViewMode::Kanban;
    BoardId active_board_id{};
    std::optional<LaneId> selected_lane_id;
    std::optional<TaskId> selected_task_id;
    std::string filter_query;
    std::string status_override;

    std::vector<LaneColumnView> lane_views;
    std::vector<TableRowItem> table_rows;

    // Double-click tracking
    std::optional<TaskId> last_click_task_id;
    Time last_click_time = 0;

    DragState drag;
    int modal_depth = 0;
    XtIntervalId poll_timer = 0;
    bool shutting_down = false;
};

// Forward declarations
void rebuild_all_views(TodoGuiApp* app);
void rebuild_board_selector(TodoGuiApp* app);
void rebuild_kanban_view(TodoGuiApp* app);
void rebuild_table_view(TodoGuiApp* app);
void update_detail_and_status(TodoGuiApp* app);
void update_action_sensitivity(TodoGuiApp* app);
void show_task_dialog(TodoGuiApp* app, std::optional<TaskId> edit_task_id, std::optional<LaneId> default_lane_id);
void show_move_task_dialog(TodoGuiApp* app, TaskId task_id);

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
        if (!board_id || *board_id != board->id) {
            app->selected_task_id = std::nullopt;
        } else {
            app->selected_lane_id = lane_id;
        }
    }

    if (app->selected_lane_id) {
        const auto board_id = ws->board_of(*app->selected_lane_id);
        if (!board_id || *board_id != board->id) {
            app->selected_lane_id = std::nullopt;
        }
    }
    if (!app->selected_lane_id && !board->lanes.empty()) {
        app->selected_lane_id = board->lanes.front().id;
    }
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

void handle_controller_error(TodoGuiApp* app, const ControllerError& err, const char* action_name) {
    if (err.code == ControllerErrorCode::Conflict) {
        (void)app->controller->reload_if_changed();
        app->status_override = "Workspace changed externally (e.g. ck-todo); reloaded latest version.";
        rebuild_all_views(app);
        show_message_dialog(app, XmDIALOG_WARNING, "Workspace Updated Externally",
                            std::string(action_name) + " could not be saved because todo.json was modified "
                            "by another process (such as ck-todo).\n\nThe latest workspace has been reloaded.");
        return;
    }
    app->status_override = std::string(action_name) + " failed: " + err.diagnostic;
    update_detail_and_status(app);
    show_message_dialog(app, XmDIALOG_ERROR, action_name, err.diagnostic);
}

// --- Drag and drop (fluent pane-to-pane & intra-lane reordering) -------------

void clear_lane_drop_highlight(TodoGuiApp* app) {
    for (auto& lv : app->lane_views) {
        if (lv.frame) {
            XtVaSetValues(lv.frame,
                          XmNborderColor, lv.normal_border_pixel,
                          NULL);
        }
    }
    if (app->drag.drop_indicator_shell) {
        XtPopdown(app->drag.drop_indicator_shell);
    }
}

void end_drag_visuals(TodoGuiApp* app) {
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
    std::string text = std::string(priority_badge(task->priority)) + " " + truncate_line(task->title, 34);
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

void update_drag_target(TodoGuiApp* app, int root_x, int root_y) {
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
                if (indicator_y && (*indicator_y < clip_y0 || *indicator_y > clip_y1)) {
                    indicator_y = std::nullopt;
                }
            }
        }
    }

    if (hit_lane != app->drag.hovered_lane_id || drop_before != app->drag.drop_before_task_id) {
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
                app->status_override = msg;
                update_detail_and_status(app);
            }
        } else {
            app->status_override = "Drag over a lane pane to move task (Esc or right-click to cancel)";
            update_detail_and_status(app);
        }
    }
}

void commit_drag_drop(TodoGuiApp* app) {
    const TaskId tid = app->drag.task_id;
    const auto target_lane = app->drag.hovered_lane_id;
    const auto drop_before = app->drag.drop_before_task_id;
    end_drag_visuals(app);

    if (!target_lane) {
        app->status_override.clear();
        update_detail_and_status(app);
        return;
    }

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
        const Lane* lane = app->controller->workspace()->find_lane(*target_lane);
        app->status_override = "Moved task #" + std::to_string(tid.value) +
                               (lane ? (" to " + lane->title) : "");
    } else {
        app->status_override.clear();
    }
    rebuild_all_views(app);
}

struct CardEventCtx {
    TodoGuiApp* app = nullptr;
    TaskId task_id{};
    LaneId lane_id{};
};

void on_card_pointer_event(Widget w, XtPointer client, XEvent* event, Boolean*) {
    auto* ctx = static_cast<CardEventCtx*>(client);
    TodoGuiApp* app = ctx->app;
    if (!app || app->modal_depth > 0) return;

    if (event->type == KeyPress && app->drag.dragging) {
        const KeySym sym = XLookupKeysym(&event->xkey, 0);
        if (sym == XK_Escape) {
            end_drag_visuals(app);
            app->status_override = "Drag cancelled.";
            update_detail_and_status(app);
        }
        return;
    }

    if (event->type == ButtonPress && event->xbutton.button == Button3 && app->drag.dragging) {
        end_drag_visuals(app);
        app->status_override = "Drag cancelled.";
        update_detail_and_status(app);
        return;
    }

    if (event->type == ButtonPress && event->xbutton.button == Button1) {
        const bool is_double = app->last_click_task_id &&
                               *app->last_click_task_id == ctx->task_id &&
                               (event->xbutton.time - app->last_click_time) <= kDoubleClickMs;
        app->last_click_task_id = ctx->task_id;
        app->last_click_time = event->xbutton.time;

        const bool selection_changed = !app->selected_task_id || *app->selected_task_id != ctx->task_id;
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

        if (selection_changed) {
            // Update selection visual without tearing down or resizing widgets mid-press
            Pixel sel_px = alloc_named_color(app->toplevel, "#3568c8", get_widget_fg(app->toplevel));
            for (auto& lv : app->lane_views) {
                for (auto& cv : lv.cards) {
                    if (!cv.frame) continue;
                    const bool sel = (cv.task_id == ctx->task_id);
                    XtVaSetValues(cv.frame,
                                  XmNshadowType, sel ? XmSHADOW_IN : XmSHADOW_OUT,
                                  XmNborderColor, sel ? sel_px : lv.normal_border_pixel,
                                  NULL);
                }
            }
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
    const Board* board = active_board(app);
    if (!board || board->lanes.empty()) return;

    const Task* existing = edit_task_id ? app->controller->workspace()->find_task(*edit_task_id) : nullptr;
    const bool is_edit = (existing != nullptr);
    const std::optional<TaskId> edited_task_id = is_edit ? std::optional<TaskId>(existing->id) : std::nullopt;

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

    // Details
    Widget details_lbl = make_lbl("lblDetails", "Details:", due_row);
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

    // Inline error label
    XmString xempty = XmStringCreateLocalized(const_cast<char*>(" "));
    Widget err_lbl = XtVaCreateManagedWidget("taskErrLbl", xmLabelGadgetClass, form,
                                             XmNlabelString, xempty,
                                             XmNalignment, XmALIGNMENT_BEGINNING,
                                             XmNforeground, alloc_named_color(app->toplevel, "#b82020", get_widget_fg(app->toplevel)),
                                             XmNtopAttachment, XmATTACH_WIDGET,
                                             XmNtopWidget, XtParent(note_text),
                                             XmNtopOffset, 6,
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

        if (is_edit && edited_task_id) {
            const TaskId tid = *edited_task_id;
            const auto res = app->controller->edit_task(tid, std::move(draft));
            if (!res) {
                if (res.error.code == ControllerErrorCode::Conflict) {
                    --app->modal_depth;
                    XtDestroyWidget(shell);
                    handle_controller_error(app, res.error, "Edit Task");
                    return;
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
                    --app->modal_depth;
                    XtDestroyWidget(shell);
                    handle_controller_error(app, b.error, "Move Task");
                    return;
                }
                const auto s = app->controller->stage_task_move(*b.value, chosen_lane, std::nullopt);
                if (!s) {
                    --app->modal_depth;
                    XtDestroyWidget(shell);
                    handle_controller_error(app, s.error, "Move Task");
                    return;
                }
                const auto c = app->controller->commit_task_move(*s.value);
                if (!c) {
                    --app->modal_depth;
                    XtDestroyWidget(shell);
                    handle_controller_error(app, c.error, "Move Task");
                    return;
                }
            }
            app->selected_task_id = tid;
            app->selected_lane_id = chosen_lane;
            app->status_override = "Saved task #" + std::to_string(tid.value);
            saved = true;
            break;
        } else {
            const auto res = app->controller->add_task(chosen_lane, std::move(draft));
            if (!res) {
                if (res.error.code == ControllerErrorCode::Conflict) {
                    --app->modal_depth;
                    XtDestroyWidget(shell);
                    handle_controller_error(app, res.error, "New Task");
                    return;
                }
                XmString xerr = XmStringCreateLocalized(const_cast<char*>(res.error.diagnostic.c_str()));
                XtVaSetValues(err_lbl, XmNlabelString, xerr, NULL);
                XmStringFree(xerr);
                continue;
            }
            app->selected_task_id = *res.value;
            app->selected_lane_id = chosen_lane;
            app->status_override = "Created task #" + std::to_string(res.value->value);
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
    const Board* board = active_board(app);
    if (!board || board->lanes.empty()) return;
    const auto cur_lane = app->controller->workspace()->lane_of(task_id);
    int init_idx = 0;
    std::vector<LaneId> lane_ids;
    std::vector<std::string> lane_names;
    lane_ids.reserve(board->lanes.size());
    lane_names.reserve(board->lanes.size());
    for (std::size_t i = 0; i < board->lanes.size(); ++i) {
        lane_ids.push_back(board->lanes[i].id);
        lane_names.push_back(board->lanes[i].title);
        if (cur_lane && board->lanes[i].id == *cur_lane) init_idx = static_cast<int>(i);
    }
    const auto picked = show_choice_dialog(app, "Move Task", "Move task to lane:", lane_names, init_idx);
    if (!picked) return;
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
    app->selected_task_id = task_id;
    app->selected_lane_id = target_lane;
    app->status_override = "Moved task #" + std::to_string(task_id.value) + " to " + target_lane_title;
    rebuild_all_views(app);
}

// --- Command Handlers --------------------------------------------------------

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
    const auto b = app->controller->begin_task_move(*app->selected_task_id);
    if (!b) { handle_controller_error(app, b.error, "Move Task"); return; }
    const auto s = app->controller->stage_task_move(*b.value, target, std::nullopt);
    if (!s) { handle_controller_error(app, s.error, "Move Task"); return; }
    const auto c = app->controller->commit_task_move(*s.value);
    if (!c) { handle_controller_error(app, c.error, "Move Task"); return; }
    app->selected_lane_id = target;
    app->status_override = "Moved task to " + target_title;
    rebuild_all_views(app);
}

void cmd_move_task_vertical(TodoGuiApp* app, int delta) {
    if (!app->selected_task_id) return;
    const auto cur_lane_id = app->controller->workspace()->lane_of(*app->selected_task_id);
    if (!cur_lane_id) return;
    const Lane* lane = app->controller->workspace()->find_lane(*cur_lane_id);
    if (!lane || lane->sort != SortMode::Manual) {
        app->status_override = "Switch lane sort to Manual to reorder tasks vertically.";
        update_detail_and_status(app);
        return;
    }
    const auto& ids = lane->task_ids;
    int idx = -1;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (ids[i] == *app->selected_task_id) { idx = static_cast<int>(i); break; }
    }
    if (idx < 0) return;
    std::optional<TaskId> before;
    if (delta < 0) {
        if (idx == 0) return;
        before = ids[static_cast<std::size_t>(idx - 1)];
    } else {
        if (idx + 1 >= static_cast<int>(ids.size())) return;
        if (idx + 2 < static_cast<int>(ids.size())) {
            before = ids[static_cast<std::size_t>(idx + 2)];
        }
    }
    const auto b = app->controller->begin_task_move(*app->selected_task_id);
    if (!b) { handle_controller_error(app, b.error, "Reorder Task"); return; }
    const auto s = app->controller->stage_task_move(*b.value, *cur_lane_id, before);
    if (!s) { handle_controller_error(app, s.error, "Reorder Task"); return; }
    const auto c = app->controller->commit_task_move(*s.value);
    if (!c) { handle_controller_error(app, c.error, "Reorder Task"); return; }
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
    const auto res = app->controller->archive_task(*app->selected_task_id);
    if (!res) {
        handle_controller_error(app, res.error, "Archive Task");
        return;
    }
    app->selected_task_id = std::nullopt;
    app->status_override = "Task archived.";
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
    const auto res = app->controller->delete_task(*app->selected_task_id);
    if (!res) {
        handle_controller_error(app, res.error, "Delete Task");
        return;
    }
    app->selected_task_id = std::nullopt;
    app->status_override = "Task deleted.";
    rebuild_all_views(app);
}

void cmd_reload(TodoGuiApp* app, bool explicit_user = true) {
    const auto res = app->controller->reload_if_changed();
    if (!res) {
        if (explicit_user) handle_controller_error(app, res.error, "Reload Workspace");
        return;
    }
    if (res.value->changed) {
        app->status_override = "Reloaded external changes from disk.";
        rebuild_all_views(app);
    } else if (explicit_user) {
        app->status_override = "Workspace is already up to date.";
        update_detail_and_status(app);
    }
}

void cmd_switch_board(TodoGuiApp* app, BoardId board_id) {
    if (app->active_board_id == board_id) return;
    const auto res = app->controller->switch_board(board_id);
    if (!res) {
        handle_controller_error(app, res.error, "Switch Board");
        return;
    }
    app->active_board_id = board_id;
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    app->status_override.clear();
    rebuild_all_views(app);
}

void cmd_new_board(TodoGuiApp* app) {
    const auto name = show_text_prompt_dialog(app, "New Board", "Board name:", "");
    if (!name || name->empty()) return;
    const auto res = app->controller->add_board(*name);
    if (!res) {
        handle_controller_error(app, res.error, "New Board");
        return;
    }
    (void)app->controller->switch_board(*res.value);
    app->active_board_id = *res.value;
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    app->status_override = "Created board \"" + *name + "\".";
    rebuild_all_views(app);
}

void cmd_rename_board(TodoGuiApp* app) {
    const Board* b = active_board(app);
    if (!b) return;
    const BoardId board_id = b->id;
    const std::string old_name = b->name;
    const auto name = show_text_prompt_dialog(app, "Rename Board", "New board name:", old_name);
    if (!name || name->empty() || *name == old_name) return;
    const auto res = app->controller->rename_board(board_id, *name);
    if (!res) {
        handle_controller_error(app, res.error, "Rename Board");
        return;
    }
    app->status_override = "Renamed board to \"" + *name + "\".";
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
    const auto res = app->controller->merge_board(src_id, dst);
    if (!res) {
        handle_controller_error(app, res.error, "Merge Board");
        return;
    }
    app->active_board_id = dst;
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    app->status_override = "Merged board into \"" + names[static_cast<std::size_t>(*picked)] + "\".";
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
    const auto res = app->controller->archive_board(board_id);
    if (!res) {
        handle_controller_error(app, res.error, "Archive Board");
        return;
    }
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    app->status_override = "Archived board \"" + board_name + "\".";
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
    const auto res = app->controller->insert_lane(board_id, *title);
    if (!res) {
        handle_controller_error(app, res.error, "Add Lane");
        return;
    }
    app->selected_lane_id = *res.value;
    app->status_override = "Added lane \"" + *title + "\".";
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
    const auto res = app->controller->rename_lane(*lid, *title);
    if (!res) {
        handle_controller_error(app, res.error, "Rename Lane");
        return;
    }
    app->status_override = "Renamed lane to \"" + *title + "\".";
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
    const auto res = app->controller->set_lane_color(*lid, new_color);
    if (!res) {
        handle_controller_error(app, res.error, "Lane Color");
        return;
    }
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
    const auto res = app->controller->set_lane_sort(*lid, kModes[*picked]);
    if (!res) {
        handle_controller_error(app, res.error, "Lane Sort");
        return;
    }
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
    const auto res = app->controller->merge_lane(*lid, dst);
    if (!res) {
        handle_controller_error(app, res.error, "Merge Lane");
        return;
    }
    app->selected_lane_id = dst;
    app->status_override = "Merged lane into \"" + names[static_cast<std::size_t>(*picked)] + "\".";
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
    const auto res = app->controller->archive_lane(*lid);
    if (!res) {
        handle_controller_error(app, res.error, "Archive Lane");
        return;
    }
    app->selected_lane_id = std::nullopt;
    app->selected_task_id = std::nullopt;
    app->status_override = "Archived lane \"" + lane_title + "\".";
    rebuild_all_views(app);
}

void cmd_set_view_mode(TodoGuiApp* app, ViewMode mode) {
    app->view_mode = mode;
    if (app->btn_view_kanban) XmToggleButtonSetState(app->btn_view_kanban, mode == ViewMode::Kanban, False);
    if (app->btn_view_table) XmToggleButtonSetState(app->btn_view_table, mode == ViewMode::Table, False);

    if (mode == ViewMode::Kanban) {
        if (app->table_container) XtUnmanageChild(app->table_container);
        if (app->kanban_scroll) XtManageChild(app->kanban_scroll);
        rebuild_kanban_view(app);
    } else {
        if (app->kanban_scroll) XtUnmanageChild(app->kanban_scroll);
        if (app->table_container) XtManageChild(app->table_container);
        rebuild_table_view(app);
    }
    update_detail_and_status(app);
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
        case TableColumn::Title: s = r.title.c_str(); break;
        case TableColumn::Lane: s = r.lane_title.c_str(); break;
        case TableColumn::Priority: s = r.priority_text.c_str(); break;
        case TableColumn::Due: s = r.due_text.empty() ? "-" : r.due_text.c_str(); break;
        case TableColumn::Color: s = r.color_text.empty() ? "-" : r.color_text.c_str(); break;
        case TableColumn::Modified: s = r.modified_at.c_str(); break;
        case TableColumn::ModifiedBy: s = r.modified_by.c_str(); break;
        default: s = "-"; break;
    }
    if (buf && buf_len > 0) {
        std::snprintf(buf, buf_len, "%s", s);
        return buf;
    }
    return s;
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
    if (entry_index >= 0 && static_cast<std::size_t>(entry_index) < app->table_rows.size()) {
        app->selected_task_id = app->table_rows[static_cast<std::size_t>(entry_index)].task_id;
        app->selected_lane_id = app->table_rows[static_cast<std::size_t>(entry_index)].lane_id;
    } else {
        app->selected_task_id = std::nullopt;
    }
    update_action_sensitivity(app);
    update_detail_and_status(app);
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
    if (!app) return;
    set_table_row_window(app, app->table_row_start);
}

void on_table_scroll(Widget, XtPointer client, XtPointer call) {
    auto* app = static_cast<TodoGuiApp*>(client);
    auto* cb = static_cast<XmScrollBarCallbackStruct*>(call);
    if (!app || !cb) return;
    set_table_row_window(app, cb->value);
}

// --- View Rebuilders ---------------------------------------------------------

void update_action_sensitivity(TodoGuiApp* app) {
    const Boolean has_task = app->selected_task_id.has_value() ? True : False;
    if (app->tb_edit) XtSetSensitive(app->tb_edit, has_task);
    if (app->tb_move) XtSetSensitive(app->tb_move, has_task);
    if (app->tb_archive) XtSetSensitive(app->tb_archive, has_task);
    if (app->tb_delete) XtSetSensitive(app->tb_delete, has_task);
    if (app->mi_edit) XtSetSensitive(app->mi_edit, has_task);
    if (app->mi_move) XtSetSensitive(app->mi_move, has_task);
    if (app->mi_move_left) XtSetSensitive(app->mi_move_left, has_task);
    if (app->mi_move_right) XtSetSensitive(app->mi_move_right, has_task);
    if (app->mi_move_up) XtSetSensitive(app->mi_move_up, has_task);
    if (app->mi_move_down) XtSetSensitive(app->mi_move_down, has_task);
    if (app->mi_archive) XtSetSensitive(app->mi_archive, has_task);
    if (app->mi_delete) XtSetSensitive(app->mi_delete, has_task);
}

void update_detail_and_status(TodoGuiApp* app) {
    const Board* board = active_board(app);
    const TodoWorkspace* ws = app->controller ? app->controller->workspace() : nullptr;

    // Detail bar
    if (app->detail_label) {
        std::string detail_txt;
        if (ws && app->selected_task_id) {
            if (const Task* t = ws->find_task(*app->selected_task_id)) {
                const auto lid = ws->lane_of(t->id);
                const Lane* l = lid ? ws->find_lane(*lid) : nullptr;
                detail_txt = "#" + std::to_string(t->id.value) + " " +
                             std::string(priority_badge(t->priority)) + " " + truncate_line(t->title, 56);
                if (l) detail_txt += "  |  Lane: " + l->title;
                if (t->due_date) detail_txt += "  |  Due: " + format_due(t->due_date, t->due_time);
                if (!t->details.empty()) detail_txt += "  |  " + truncate_line(t->details, 52);
                else if (!t->note.empty()) detail_txt += "  |  Note: " + truncate_line(t->note, 48);
            }
        }
        if (detail_txt.empty()) {
            detail_txt = (app->view_mode == ViewMode::Kanban)
                             ? "Click a task to select, drag cards between lanes to move, double-click to edit."
                             : "Click a column header to sort, select a row and click Edit to modify.";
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
        } else if (board && ws) {
            std::size_t board_tasks = 0;
            for (const auto& l : board->lanes) board_tasks += l.task_ids.size();
            status = (app->demo_mode ? "[DEMO] " : "") + std::string("Board: ") + board->name +
                     " (" + std::to_string(board->lanes.size()) + " lanes, " +
                     std::to_string(board_tasks) + " tasks)";
            if (!app->filter_query.empty()) {
                status += "  |  Filter: \"" + app->filter_query + "\"";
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
}

void rebuild_board_selector(TodoGuiApp* app) {
    if (!app->board_pulldown || !app->board_option_menu || !app->controller->workspace()) return;

    // Destroy old pulldown children
    WidgetList children = nullptr;
    Cardinal num_children = 0;
    XtVaGetValues(app->board_pulldown, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    for (Cardinal i = 0; i < num_children; ++i) {
        XtDestroyWidget(children[i]);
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

void show_lane_context_menu(TodoGuiApp* app, Widget anchor, LaneId lane_id) {
    const Lane* lane = app->controller->workspace()->find_lane(lane_id);
    if (!lane) return;
    app->selected_lane_id = lane_id;

    std::vector<std::string> actions = {
        "Add Task to \"" + lane->title + "\"",
        "Rename Lane...",
        "Set Lane Color...",
        "Set Lane Sort Order...",
        "Merge Lane Into...",
        "Archive Lane...",
    };
    const auto picked = show_choice_dialog(app, "Lane Actions",
                                           ("Action for lane \"" + lane->title + "\":").c_str(),
                                           actions, 0);
    if (!picked) return;
    switch (*picked) {
        case 0: cmd_new_task(app, lane_id); break;
        case 1: cmd_rename_lane(app, lane_id); break;
        case 2: cmd_set_lane_color(app, lane_id); break;
        case 3: cmd_set_lane_sort(app, lane_id); break;
        case 4: cmd_merge_lane(app, lane_id); break;
        case 5: cmd_archive_lane(app, lane_id); break;
        default: break;
    }
    (void)anchor;
}

void rebuild_kanban_view(TodoGuiApp* app) {
    if (!app->kanban_row || !app->controller->workspace()) return;

    // Destroy existing lane columns
    WidgetList children = nullptr;
    Cardinal num_children = 0;
    XtVaGetValues(app->kanban_row, XmNchildren, &children, XmNnumChildren, &num_children, NULL);
    for (Cardinal i = 0; i < num_children; ++i) {
        XtDestroyWidget(children[i]);
    }
    app->lane_views.clear();

    const Board* board = active_board(app);
    if (!board) return;
    const TodoWorkspace* ws = app->controller->workspace();
    const auto today = current_local_date(app);

    Pixel default_bg = get_widget_bg(app->kanban_row);
    Pixel default_fg = get_widget_fg(app->kanban_row);
    Pixel sel_px = alloc_named_color(app->toplevel, "#3568c8", default_fg);
    Pixel overdue_px = alloc_named_color(app->toplevel, "#c82828", default_fg);
    Pixel today_px = alloc_named_color(app->toplevel, "#9c6200", default_fg);
    Pixel high_px = alloc_named_color(app->toplevel, "#b82020", default_fg);
    Pixel muted_px = alloc_named_color(app->toplevel, "#585c62", default_fg);

    // Give lane panes a full-viewport minimum height so dropping anywhere in a
    // lane column (even empty space below cards) lands cleanly.
    Dimension min_lane_h = 460;
    if (app->kanban_scroll && XtIsRealized(app->kanban_scroll)) {
        Dimension scroll_h = 0;
        XtVaGetValues(app->kanban_scroll, XmNheight, &scroll_h, NULL);
        if (scroll_h > 40) {
            min_lane_h = static_cast<Dimension>(scroll_h - 24);
        }
    }

    for (const Lane& lane : board->lanes) {
        const auto ordered = ws->ordered_tasks(lane.id);
        const std::vector<TaskId>& ids = ordered ? *ordered.value : lane.task_ids;

        std::vector<const Task*> visible_tasks;
        for (const TaskId tid : ids) {
            const Task* t = ws->find_task(tid);
            if (t && task_matches_filter(*t, lane.title, app->filter_query)) {
                visible_tasks.push_back(t);
            }
        }

        LaneColumnView lv;
        lv.lane_id = lane.id;
        lv.normal_border_pixel = default_bg;

        lv.frame = XtVaCreateManagedWidget("laneFrame", xmFrameWidgetClass, app->kanban_row,
                                           XmNshadowType, XmSHADOW_ETCHED_IN,
                                           XmNshadowThickness, 2,
                                           XmNborderWidth, 2,
                                           XmNborderColor, default_bg,
                                           XmNwidth, kLaneColumnWidth,
                                           NULL);

        Widget col_form = XtVaCreateManagedWidget("laneForm", xmFormWidgetClass, lv.frame,
                                                  XmNwidth, kLaneColumnWidth - 8,
                                                  XmNheight, min_lane_h,
                                                  XmNresizePolicy, XmRESIZE_GROW,
                                                  XmNmarginWidth, 4,
                                                  XmNmarginHeight, 4,
                                                  NULL);

        // Lane Header
        Pixel hdr_bg = default_bg;
        Pixel hdr_fg = default_fg;
        if (lane.color) {
            if (const ColorSpec* spec = find_color_spec(*lane.color)) {
                hdr_bg = alloc_named_color(app->toplevel, spec->hex_rgb, default_bg);
                hdr_fg = alloc_named_color(app->toplevel, spec->light_text ? "#ffffff" : "#181818", default_fg);
            }
        }
        lv.header = XtVaCreateManagedWidget("laneHeader", xmFormWidgetClass, col_form,
                                            XmNbackground, hdr_bg,
                                            XmNtopAttachment, XmATTACH_FORM,
                                            XmNleftAttachment, XmATTACH_FORM,
                                            XmNrightAttachment, XmATTACH_FORM,
                                            XmNmarginWidth, 6,
                                            XmNmarginHeight, 5,
                                            NULL);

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
        XtAddCallback(lane_menu_btn, XmNactivateCallback,
                      [](Widget w, XtPointer c, XtPointer) {
                          auto* p = static_cast<LaneBtnCtx*>(c);
                          show_lane_context_menu(p->app, w, p->id);
                      },
                      lctx);
        XtAddCallback(lane_menu_btn, XmNdestroyCallback,
                      [](Widget, XtPointer c, XtPointer) { delete static_cast<LaneBtnCtx*>(c); },
                      lctx);

        std::string header_text = lane.title + " (" + std::to_string(visible_tasks.size()) + ")";
        if (lane.sort != SortMode::Manual) {
            header_text += " [" + std::string(sort_mode_label(lane.sort)) + "]";
        }
        XmString xhdr = XmStringCreateLocalized(const_cast<char*>(header_text.c_str()));
        XtVaCreateManagedWidget("laneTitle", xmLabelWidgetClass, lv.header,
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

        // Bottom "+ Add Task" button (also anchors uniform lane column width)
        XmString xadd = XmStringCreateLocalized(const_cast<char*>("+ Add Task"));
        Widget add_btn = XtVaCreateManagedWidget("laneAddTaskBtn", xmPushButtonWidgetClass, col_form,
                                                 XmNlabelString, xadd,
                                                 XmNwidth, kLaneColumnWidth - 16,
                                                 XmNrecomputeSize, False,
                                                 XmNmarginHeight, 3,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 NULL);
        XmStringFree(xadd);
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

        // Task list vertical column
        lv.list_rc = XtVaCreateManagedWidget("laneCards", xmRowColumnWidgetClass, col_form,
                                             XmNorientation, XmVERTICAL,
                                             XmNpacking, XmPACK_TIGHT,
                                             XmNspacing, 6,
                                             XmNmarginWidth, 2,
                                             XmNmarginHeight, 4,
                                             XmNtopAttachment, XmATTACH_WIDGET,
                                             XmNtopWidget, lv.header,
                                             XmNtopOffset, 4,
                                             XmNbottomAttachment, XmATTACH_WIDGET,
                                             XmNbottomWidget, add_btn,
                                             XmNbottomOffset, 6,
                                             XmNleftAttachment, XmATTACH_FORM,
                                             XmNrightAttachment, XmATTACH_FORM,
                                             NULL);

        if (visible_tasks.empty()) {
            XmString xempty = XmStringCreateLocalized(const_cast<char*>(
                app->filter_query.empty() ? "(No tasks)" : "(No matching tasks)"));
            XtVaCreateManagedWidget("laneEmpty", xmLabelGadgetClass, lv.list_rc,
                                    XmNlabelString, xempty,
                                    XmNforeground, muted_px,
                                    XmNmarginHeight, 10,
                                    NULL);
            XmStringFree(xempty);
        }

        for (const Task* task : visible_tasks) {
            const bool is_sel = app->selected_task_id && *app->selected_task_id == task->id;
            Widget card_frame = XtVaCreateManagedWidget("taskCard", xmFrameWidgetClass, lv.list_rc,
                                                        XmNshadowType, is_sel ? XmSHADOW_IN : XmSHADOW_OUT,
                                                        XmNshadowThickness, 2,
                                                        XmNborderWidth, 2,
                                                        XmNborderColor, is_sel ? sel_px : default_bg,
                                                        NULL);
            Widget card_form = XtVaCreateManagedWidget("taskCardForm", xmFormWidgetClass, card_frame,
                                                       XmNmarginWidth, 6,
                                                       XmNmarginHeight, 5,
                                                       XmNwidth, kLaneColumnWidth - 28,
                                                       NULL);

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

            // Title row: Priority badge + Title
            std::string title_line = std::string(priority_badge(task->priority)) + " " +
                                     truncate_line(task->title, 34);
            XmString xtitle = XmStringCreateLocalized(const_cast<char*>(title_line.c_str()));
            Widget title_w = XtVaCreateManagedWidget(
                "cardTitle", xmLabelWidgetClass, card_form,
                XmNlabelString, xtitle,
                XmNalignment, XmALIGNMENT_BEGINNING,
                XmNforeground, (task->priority == Priority::High) ? high_px : default_fg,
                XmNtopAttachment, XmATTACH_FORM,
                XmNleftAttachment, left_anchor ? XmATTACH_WIDGET : XmATTACH_FORM,
                XmNleftWidget, left_anchor,
                XmNleftOffset, left_anchor ? 6 : 0,
                XmNrightAttachment, XmATTACH_FORM,
                NULL);
            XmStringFree(xtitle);
            attach_card_drag_handlers(title_w, ev_ctx);

            // Optional metadata row (due date + details/note indicator)
            std::string meta;
            const DueStatus ds = classify_due(task->due_date, today);
            if (task->due_date) {
                meta = "Due: " + format_due(task->due_date, task->due_time);
                if (ds == DueStatus::Overdue) meta += " (OVERDUE)";
                else if (ds == DueStatus::Today) meta += " (TODAY)";
            }
            if (!task->details.empty()) {
                if (!meta.empty()) meta += "  |  ";
                meta += truncate_line(task->details, 26);
            } else if (!task->note.empty()) {
                if (!meta.empty()) meta += "  |  ";
                meta += "[Note]";
            }

            if (!meta.empty()) {
                Pixel meta_fg = muted_px;
                if (ds == DueStatus::Overdue) meta_fg = overdue_px;
                else if (ds == DueStatus::Today) meta_fg = today_px;
                XmString xmeta = XmStringCreateLocalized(const_cast<char*>(meta.c_str()));
                Widget meta_w = XtVaCreateManagedWidget(
                    "cardMeta", xmLabelWidgetClass, card_form,
                    XmNlabelString, xmeta,
                    XmNalignment, XmALIGNMENT_BEGINNING,
                    XmNforeground, meta_fg,
                    XmNtopAttachment, XmATTACH_WIDGET,
                    XmNtopWidget, title_w,
                    XmNtopOffset, 3,
                    XmNleftAttachment, left_anchor ? XmATTACH_WIDGET : XmATTACH_FORM,
                    XmNleftWidget, left_anchor,
                    XmNleftOffset, left_anchor ? 6 : 0,
                    XmNrightAttachment, XmATTACH_FORM,
                    XmNbottomAttachment, XmATTACH_FORM,
                    NULL);
                XmStringFree(xmeta);
                attach_card_drag_handlers(meta_w, ev_ctx);
            } else {
                XtVaSetValues(title_w, XmNbottomAttachment, XmATTACH_FORM, NULL);
            }

            lv.cards.push_back(CardViewRef{task->id, lane.id, card_frame});
        }

        app->lane_views.push_back(std::move(lv));
    }
}

void rebuild_table_view(TodoGuiApp* app) {
    if (!app->table || !app->controller->workspace()) return;
    const Board* board = active_board(app);
    if (!board) {
        app->table_rows.clear();
        app->table_row_start = 0;
        ck_table_set_virtual_data(app->table, nullptr, 0);
        update_table_scrollbar(app);
        return;
    }
    app->table_rows = build_board_table_rows(*app->controller->workspace(),
                                             board->id,
                                             app->filter_query,
                                             current_local_date(app));
    ck_table_set_virtual_data(app->table,
                              app->table_rows.empty() ? nullptr : app->table_rows.data(),
                              static_cast<int>(app->table_rows.size()));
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

void on_toplevel_key(Widget, XtPointer client, XEvent* event, Boolean*) {
    auto* app = static_cast<TodoGuiApp*>(client);
    if (!app || event->type != KeyPress) return;
    const KeySym sym = XLookupKeysym(&event->xkey, 0);
    if (sym == XK_Escape && app->drag.dragging) {
        end_drag_visuals(app);
        app->status_override = "Drag cancelled.";
        update_detail_and_status(app);
    }
}

// --- UI Construction ---------------------------------------------------------

Widget add_menu_btn(Widget menu, const char* name, const char* label,
                    const char* accel, const char* accel_text,
                    XtCallbackProc cb, XtPointer client) {
    XmString xlbl = XmStringCreateLocalized(const_cast<char*>(label));
    Widget btn = XtVaCreateManagedWidget(name, xmPushButtonGadgetClass, menu,
                                         XmNlabelString, xlbl, NULL);
    XmStringFree(xlbl);
    if (accel && accel_text) {
        XmString xacc = XmStringCreateLocalized(const_cast<char*>(accel_text));
        XtVaSetValues(btn, XmNaccelerator, const_cast<char*>(accel),
                      XmNacceleratorText, xacc, NULL);
        XmStringFree(xacc);
    }
    if (cb) XtAddCallback(btn, XmNactivateCallback, cb, client);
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

void build_ui(TodoGuiApp* app) {
    const std::string win_title = app->demo_mode ? "CK Todo [Demo]" : "CK Todo";
    XtVaSetValues(app->toplevel,
                  XmNtitle, const_cast<char*>(win_title.c_str()),
                  XmNiconName, const_cast<char*>("CK Todo"),
                  XmNwidth, 1080,
                  XmNheight, 680,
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
                            XmNlabelString, s_file, XmNsubMenuId, file_menu, NULL);
    XmStringFree(s_file);
    add_menu_btn(file_menu, "newTask", "New Task...", "Ctrl<Key>n", "Ctrl+N",
                 [](Widget, XtPointer c, XtPointer) { cmd_new_task(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(file_menu, "reload", "Reload Workspace", "Ctrl<Key>r", "Ctrl+R",
                 [](Widget, XtPointer c, XtPointer) { cmd_reload(static_cast<TodoGuiApp*>(c), true); }, app);
    add_menu_btn(file_menu, "wsInfo", "Workspace Info...", nullptr, nullptr,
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
    add_menu_btn(file_menu, "exit", "Exit", "Ctrl<Key>q", "Ctrl+Q", on_wm_close, app);

    // Board menu
    Widget board_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("boardMenu"), nullptr, 0);
    XmString s_board = XmStringCreateLocalized(const_cast<char*>("Board"));
    XtVaCreateManagedWidget("boardCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_board, XmNsubMenuId, board_menu, NULL);
    XmStringFree(s_board);
    add_menu_btn(board_menu, "newBoard", "New Board...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_new_board(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(board_menu, "renameBoard", "Rename Board...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_rename_board(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(board_menu, "mergeBoard", "Merge Board Into...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_merge_board(static_cast<TodoGuiApp*>(c)); }, app);
    XtVaCreateManagedWidget("bsep1", xmSeparatorGadgetClass, board_menu, NULL);
    add_menu_btn(board_menu, "archiveBoard", "Archive Board...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_archive_board(static_cast<TodoGuiApp*>(c)); }, app);

    // Lane menu
    Widget lane_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("laneMenu"), nullptr, 0);
    XmString s_lane = XmStringCreateLocalized(const_cast<char*>("Lane"));
    XtVaCreateManagedWidget("laneCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_lane, XmNsubMenuId, lane_menu, NULL);
    XmStringFree(s_lane);
    add_menu_btn(lane_menu, "addLane", "Add Lane...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_add_lane(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(lane_menu, "renameLane", "Rename Lane...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_rename_lane(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(lane_menu, "laneColor", "Set Lane Color...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_set_lane_color(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(lane_menu, "laneSort", "Set Lane Sort Order...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_set_lane_sort(static_cast<TodoGuiApp*>(c)); }, app);
    add_menu_btn(lane_menu, "mergeLane", "Merge Lane Into...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_merge_lane(static_cast<TodoGuiApp*>(c)); }, app);
    XtVaCreateManagedWidget("lsep1", xmSeparatorGadgetClass, lane_menu, NULL);
    add_menu_btn(lane_menu, "archiveLane", "Archive Lane...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_archive_lane(static_cast<TodoGuiApp*>(c)); }, app);

    // Task menu
    Widget task_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("taskMenu"), nullptr, 0);
    XmString s_task = XmStringCreateLocalized(const_cast<char*>("Task"));
    XtVaCreateManagedWidget("taskCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_task, XmNsubMenuId, task_menu, NULL);
    XmStringFree(s_task);
    app->mi_edit = add_menu_btn(task_menu, "editTask", "Edit Task...", "Ctrl<Key>e", "Ctrl+E",
                                [](Widget, XtPointer c, XtPointer) { cmd_edit_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->mi_move = add_menu_btn(task_menu, "moveTask", "Move to Lane...", "Ctrl<Key>m", "Ctrl+M",
                                [](Widget, XtPointer c, XtPointer) { cmd_move_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    XtVaCreateManagedWidget("tsep1", xmSeparatorGadgetClass, task_menu, NULL);
    app->mi_move_left = add_menu_btn(task_menu, "moveLeft", "Move to Previous Lane", "Alt<Key>Left", "Alt+Left",
                                     [](Widget, XtPointer c, XtPointer) { cmd_move_task_relative_lane(static_cast<TodoGuiApp*>(c), -1); }, app);
    app->mi_move_right = add_menu_btn(task_menu, "moveRight", "Move to Next Lane", "Alt<Key>Right", "Alt+Right",
                                      [](Widget, XtPointer c, XtPointer) { cmd_move_task_relative_lane(static_cast<TodoGuiApp*>(c), 1); }, app);
    app->mi_move_up = add_menu_btn(task_menu, "moveUp", "Move Up in Lane", "Alt<Key>Up", "Alt+Up",
                                   [](Widget, XtPointer c, XtPointer) { cmd_move_task_vertical(static_cast<TodoGuiApp*>(c), -1); }, app);
    app->mi_move_down = add_menu_btn(task_menu, "moveDown", "Move Down in Lane", "Alt<Key>Down", "Alt+Down",
                                     [](Widget, XtPointer c, XtPointer) { cmd_move_task_vertical(static_cast<TodoGuiApp*>(c), 1); }, app);
    XtVaCreateManagedWidget("tsep2", xmSeparatorGadgetClass, task_menu, NULL);
    app->mi_archive = add_menu_btn(task_menu, "archiveTask", "Archive Task...", nullptr, nullptr,
                                   [](Widget, XtPointer c, XtPointer) { cmd_archive_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->mi_delete = add_menu_btn(task_menu, "deleteTask", "Delete Task...", nullptr, nullptr,
                                  [](Widget, XtPointer c, XtPointer) { cmd_delete_selected_task(static_cast<TodoGuiApp*>(c)); }, app);

    // View menu
    Widget view_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("viewMenu"), nullptr, 0);
    XmString s_view = XmStringCreateLocalized(const_cast<char*>("View"));
    XtVaCreateManagedWidget("viewCascade", xmCascadeButtonGadgetClass, mbar,
                            XmNlabelString, s_view, XmNsubMenuId, view_menu, NULL);
    XmStringFree(s_view);
    add_menu_btn(view_menu, "viewKanban", "Kanban Board", "Ctrl<Key>1", "Ctrl+1",
                 [](Widget, XtPointer c, XtPointer) { cmd_set_view_mode(static_cast<TodoGuiApp*>(c), ViewMode::Kanban); }, app);
    add_menu_btn(view_menu, "viewTable", "Sortable Table", "Ctrl<Key>2", "Ctrl+2",
                 [](Widget, XtPointer c, XtPointer) { cmd_set_view_mode(static_cast<TodoGuiApp*>(c), ViewMode::Table); }, app);
    XtVaCreateManagedWidget("vsep1", xmSeparatorGadgetClass, view_menu, NULL);
    add_menu_btn(view_menu, "focusFilter", "Focus Filter", "Ctrl<Key>f", "Ctrl+F",
                 [](Widget, XtPointer c, XtPointer) {
                     auto* a = static_cast<TodoGuiApp*>(c);
                     if (a->filter_field) XmProcessTraversal(a->filter_field, XmTRAVERSE_CURRENT);
                 }, app);
    add_menu_btn(view_menu, "clearFilter", "Clear Filter", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) {
                     auto* a = static_cast<TodoGuiApp*>(c);
                     if (a->filter_field) XmTextFieldSetString(a->filter_field, const_cast<char*>(""));
                 }, app);

    // Help menu
    Widget help_menu = XmCreatePulldownMenu(mbar, const_cast<char*>("helpMenu"), nullptr, 0);
    XmString s_help = XmStringCreateLocalized(const_cast<char*>("Help"));
    Widget hcas = XtVaCreateManagedWidget("helpCascade", xmCascadeButtonGadgetClass, mbar,
                                          XmNlabelString, s_help, XmNsubMenuId, help_menu, NULL);
    XmStringFree(s_help);
    XtVaSetValues(mbar, XmNmenuHelpWidget, hcas, NULL);
    add_menu_btn(help_menu, "about", "About CK Todo...", nullptr, nullptr,
                 [](Widget, XtPointer c, XtPointer) { cmd_show_about(static_cast<TodoGuiApp*>(c)); }, app);

    // --- Toolbar (matching ck-view / ck-pdf / ck-browser toolbar conventions) ---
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
                  XmNspacing, 4,
                  XmNmarginWidth, 6,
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

    add_tool_btn(tbar, "tbNewTask", "New Task", "tab-new", "New Task (Ctrl+N)",
                 [](Widget, XtPointer c, XtPointer) { cmd_new_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_edit = add_tool_btn(tbar, "tbEditTask", "Edit", "document-open", "Edit Selected Task (Ctrl+E)",
                                [](Widget, XtPointer c, XtPointer) { cmd_edit_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_move = add_tool_btn(tbar, "tbMoveTask", "Move", "go-next", "Move Selected Task to Lane (Ctrl+M)",
                                [](Widget, XtPointer c, XtPointer) { cmd_move_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_archive = add_tool_btn(tbar, "tbArchiveTask", "Archive", "document-save", "Archive Selected Task",
                                   [](Widget, XtPointer c, XtPointer) { cmd_archive_selected_task(static_cast<TodoGuiApp*>(c)); }, app);
    app->tb_delete = add_tool_btn(tbar, "tbDeleteTask", "Delete", "window-close", "Delete Selected Task",
                                  [](Widget, XtPointer c, XtPointer) { cmd_delete_selected_task(static_cast<TodoGuiApp*>(c)); }, app);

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
                                                   XmNmarginWidth, 8,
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
                                                  XmNmarginWidth, 8,
                                                  XmNmarginHeight, 3,
                                                  NULL);
    XmStringFree(xtbl);
    XtAddCallback(app->btn_view_table, XmNvalueChangedCallback,
                  [](Widget, XtPointer c, XtPointer) {
                      cmd_set_view_mode(static_cast<TodoGuiApp*>(c), ViewMode::Table);
                  }, app);

    add_tool_btn(tbar, "tbReload", "Reload", "view-refresh", "Reload Workspace (Ctrl+R)",
                 [](Widget, XtPointer c, XtPointer) { cmd_reload(static_cast<TodoGuiApp*>(c), true); }, app);

    XtVaCreateManagedWidget("tbSep3", xmSeparatorGadgetClass, tbar, XmNorientation, XmVERTICAL, NULL);

    // Filter input
    XmString xfilt = XmStringCreateLocalized(const_cast<char*>("Filter:"));
    XtVaCreateManagedWidget("tbFilterLbl", xmLabelGadgetClass, tbar, XmNlabelString, xfilt, NULL);
    XmStringFree(xfilt);
    app->filter_field = XtVaCreateManagedWidget("tbFilterField", xmTextFieldWidgetClass, tbar,
                                                XmNcolumns, 16,
                                                XmNmarginHeight, 2,
                                                NULL);
    XtAddCallback(app->filter_field, XmNvalueChangedCallback,
                  [](Widget w, XtPointer c, XtPointer) {
                      auto* a = static_cast<TodoGuiApp*>(c);
                      char* raw = XmTextFieldGetString(w);
                      a->filter_query = raw ? trim_copy(raw) : "";
                      if (raw) XtFree(raw);
                      a->status_override.clear();
                      if (a->selected_task_id && a->controller && a->controller->workspace()) {
                          const auto* ws = a->controller->workspace();
                          const Task* t = ws->find_task(*a->selected_task_id);
                          const auto lid = t ? ws->lane_of(t->id) : std::nullopt;
                          const Lane* l = lid ? ws->find_lane(*lid) : nullptr;
                          if (!t || !l || !task_matches_filter(*t, l->title, a->filter_query)) {
                              a->selected_task_id = std::nullopt;
                          }
                      }
                      if (a->view_mode == ViewMode::Kanban) rebuild_kanban_view(a);
                      else rebuild_table_view(a);
                      update_action_sensitivity(a);
                      update_detail_and_status(a);
                  }, app);

    add_tool_btn(tbar, "tbClearFilter", "Clear", nullptr, "Clear Filter",
                 [](Widget, XtPointer c, XtPointer) {
                     auto* a = static_cast<TodoGuiApp*>(c);
                     if (a->filter_field) XmTextFieldSetString(a->filter_field, const_cast<char*>(""));
                 }, app);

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

    // --- Main Content Container (Kanban + Sortable Table) ---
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

    // Kanban scrolled area
    app->kanban_scroll = XtVaCreateManagedWidget("kanbanScroll", xmScrolledWindowWidgetClass, app->content_form,
                                                 XmNscrollingPolicy, XmAUTOMATIC,
                                                 XmNscrollBarDisplayPolicy, XmAS_NEEDED,
                                                 XmNtopAttachment, XmATTACH_FORM,
                                                 XmNbottomAttachment, XmATTACH_FORM,
                                                 XmNleftAttachment, XmATTACH_FORM,
                                                 XmNrightAttachment, XmATTACH_FORM,
                                                 NULL);
    app->kanban_row = XtVaCreateManagedWidget("kanbanRow", xmRowColumnWidgetClass, app->kanban_scroll,
                                              XmNorientation, XmHORIZONTAL,
                                              XmNpacking, XmPACK_TIGHT,
                                              XmNspacing, 10,
                                              XmNmarginWidth, 6,
                                              XmNmarginHeight, 6,
                                              NULL);

    // Sortable Table area (using shared virtual CkTable)
    app->table_container = XmCreateForm(app->content_form, const_cast<char*>("tableContainer"), nullptr, 0);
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
    }

    // WM protocols & key handlers
    Atom wm_del = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_DELETE_WINDOW"), False);
    XmAddWMProtocolCallback(app->toplevel, wm_del, on_wm_close, app);
    Atom wm_save = XmInternAtom(XtDisplay(app->toplevel), const_cast<char*>("WM_SAVE_YOURSELF"), False);
    XmAddWMProtocolCallback(app->toplevel, wm_save, on_save_session, app);
    XtAddEventHandler(app->toplevel, KeyPressMask, False, on_toplevel_key, app);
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

    ensure_valid_selection(&app);
    rebuild_board_selector(&app);
    cmd_set_view_mode(&app, app.view_mode);
    update_action_sensitivity(&app);
    update_detail_and_status(&app);

    app.poll_timer = XtAppAddTimeOut(app.app_ctx, kPollIntervalMs, on_poll_timer, &app);
    XtAppMainLoop(app.app_ctx);

    if (app.poll_timer) XtRemoveTimeOut(app.poll_timer);
    if (app.drag.drag_cursor != 0) XFreeCursor(XtDisplay(app.toplevel), app.drag.drag_cursor);
    if (app.table) ck_table_destroy(app.table);
    session_data_free(app.session_data);
    return 0;
}
