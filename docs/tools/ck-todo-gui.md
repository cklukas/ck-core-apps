---
title: CK Todo (ck-todo-gui)
sidebar_label: CK Todo
description: Native Motif Kanban board and sortable table GUI counterpart to ck-todo, sharing the exact same UTF-8 JSON workspace, daily backups, internal archives, and optimistic concurrency protocol.
---

# CK Todo (`ck-todo-gui`)

`ck-todo-gui` (`CkTodoGui` X application class, window title **CK Todo**) is the native Motif / CK Core CDE graphical counterpart to `ck-todo` from `ckUtilities`. Both applications read and write the exact same UTF-8 JSON workspace and can be used side-by-side against the same data directory.

## Views, Context Menus & Drag-and-Drop

- **Kanban Board (`Ctrl+1`):** Displays one column pane per lane on the active board with a pinned header (showing optional lane colors, task counts or filtered `visible/total` ratios, overdue/today counts, lane sort indicators, and active-lane highlight), a per-lane vertical `XmScrolledWindow` for cards, and a pinned **Inline Quick-Add** footer (`XmTextField` where pressing `Enter` creates a task immediately with Undo support, keeps focus for rapid entry, and scrolls the new card into view, alongside a compact `+` button for the full Task Editor dialog). Window resizes dynamically synchronize all lane column heights in-place via a debounced `ConfigureNotify` handler without tearing down cards.
  - **Cards & Density (`View → Compact Cards`):** Omit `[N]` noise on Normal tasks, highlight High priority with red `[HIGH]`, mute Low/Idle titles, wrap titles cleanly across up to 2 lines in Comfortable mode (or render dense single-line cards with inline due/note cues in **Compact Cards** mode), display color accent stripes and `[OVERDUE]`/`[TODAY]` tags, and always show `[Note]` when a note is attached.
  - **Collapsible Lanes:** Any lane can be collapsed from its lane menu into a narrow vertical strip showing an expand button (`>`), task/overdue count, and stacked title while continuing to accept drag-and-drop card drops directly onto the collapsed strip.
  - **Drag-and-Drop & Auto-Scroll:** Press and drag any task card smoothly between lane panes to move it, or drop above/below cards within a **Manual**-sorted lane to reorder. The dragged source card dims and recesses during the drag, and the landed card briefly highlights with an accent border on drop. Dragging near viewport edges automatically scrolls the board horizontally and the hovered lane vertically while updating the drop indicator live (`Esc` or right-click cancels). Per-board scroll and selection state is preserved across rebuilds and board switches.
  - **Non-Modal Side Inspector (`Ctrl+I`, `View → Task Inspector`, toolbar `Inspector` toggle):** Opens a collapsible right-hand inspector pane showing read-only task metadata, the `Created / Modified` audit line, and editable **Title**, **Details**, and **Note** fields with dirty-state tracking and explicit **Apply** (`Ctrl+S` when focused inside the inspector) / **Revert** controls.
  - **Context Menus:**
    - Right-click any task card (or Table row) to open a native Motif popup menu with **Edit Task...**, **Priority ▸**, **Due Date ▸** (`Today`, `Tomorrow`, `+7 Days`, `Next Monday`, `Clear Due Date`), **Move to Lane ▸**, **Move to Board ▸** (nested board → lane submenu when multiple boards exist), **Set Color ▸**, **Duplicate Task**, **Copy Title**, **Copy Note** (when non-empty, copying UTF-8 to X11 `CLIPBOARD` / `PRIMARY`), **Archive Task...**, and **Delete Task...**.
    - Click `...` or right-click any lane header for native lane actions including inline **Color ▸** and **Sort Order ▸** cascade submenus with active radio checkmarks, **Move Lane Left** / **Move Lane Right**, **Collapse Lane** / **Expand Lane**, **Merge Lane Into...**, **Archive All Tasks in Lane...** (archives every task in the lane while keeping the lane intact, even on a board's sole lane), and **Archive Lane...**.
  - **Task Editor & Move Dialog:** The Task Editor includes **Quick Due** preset buttons (`Today`, `Tomorrow`, `+7d`, `Next Mon`, `Clear`) and a read-only `Created / Modified` audit footer for existing tasks. The **Move Task** dialog (`Ctrl+M`) lists lanes across all boards (`Board / Lane`) for cross-board moves.
- **Sortable Table (`Ctrl+2`) & All Boards Scope:** Built on the shared virtual `CkTable` widget with sortable columns (`ID`, `Title`, `Lane`, `Priority`, `Due`, `Color`, `Modified`, `By`), remembered sort column/direction across view toggles, clean `Title` ellipsis truncation with `[Note]` markers, scannable `YYYY-MM-DD HH:MM` modified timestamps, color-coded Overdue/Today/Priority cells, tinted `Color` cells, double-click editing, right-click context menu, and mouse-wheel scrolling. Toggle **All Boards** (toolbar toggle in Table mode or `View → All Boards in Table`) to aggregate tasks across every board (`Board / Lane`). Empty due dates sort to the end regardless of sort direction.
- **Toolbar, Quick Filters & Undo/Redo:** Includes a Board switcher, icon buttons (`New`, `Move`, `Reload`), crisp text action buttons (`Edit`, `Archive`, `Delete`, `Undo`), `Kanban` / `Table` / `All Boards` / `Inspector` toggles, a live case-insensitive filter (`Ctrl+F`) with `Overdue` / `Today` / `High` quick-filter chips and a live `X/Y` match counter, and snapshot-based **Undo** (`Ctrl+Z`) / **Redo** (`Ctrl+Shift+Z`, up to 32 steps, cleared on external reload). Transient status messages automatically revert to the persistent board urgency summary after 4 seconds.
- **Keyboard Navigation:** Full Motif mnemonics on all menus and items, radio/checkbox view toggles, complete menu sensitivity gating, `Ctrl+PgUp` / `Ctrl+PgDn` (`Board → Previous Board` / `Next Board`) to cycle boards, `Ctrl+I` to toggle the Task Inspector, `Ctrl+S` inside the Inspector to apply edits, Arrow-key selection in both Kanban and Table views, `Return` to edit, `Delete` to delete, and `Esc` inside the Filter field to clear filters and return focus.
- **Dynamic Window Icon:** Publishes a Cairo-rendered `WM_HINTS` `IconPixmapHint` (32×32 to 96×96 per `WM_ICON_SIZE`) displaying the live workspace open task count and a red overdue badge (or amber today badge), updated purely on workspace load, mutation, or reload (`0%` idle CPU). See [Dynamic Icons](../dynamic-icons.md).

## Data Format, Preferences & Coexistence with `ck-todo`

- **Default data directory:** `$XDG_CONFIG_HOME/ck-utilities/todo` when `XDG_CONFIG_HOME` is set, otherwise `~/.config/ck-utilities/todo` (overridable via `--data-dir PATH`).
- **UI-only view preferences (`~/.config/ck-core/ck-todo-gui.view`):** Persists `view_mode`, `table_all_boards`, `inspector_visible`, `compact_cards`, and `collapsed_lanes` independently of `todo.json` so workspace files remain 100% compatible with `ck-todo`.
- **Workspace file (`todo.json`):** Schema version `2` UTF-8 JSON with identical validation rules, limits, sort modes (`manual`, `color`, `due`, `created`, `modified`, `priority`), 16-color palette, and strict UTF-8 / duplicate-key rejection.
- **Daily backups (`backup/YYYY-MM-DD.json`):** On the first mutation of a given date, the pre-mutation `todo.json` bytes are written atomically with must-not-exist semantics. Existing daily backups are never overwritten.
- **Internal archives (`archive/YYYY-MM-DDTHH-MM-SS--task-<id>.json`):** Archiving a task, all tasks in a lane, a lane, or a board writes schema version `1` archive records with must-not-exist semantics before committing the updated `todo.json`. Archives are internal backup records and are not browsed from the GUI.
- **Optimistic concurrency:** `ck-todo-gui` polls `todo.json` every 2 seconds (and on `Ctrl+R`) to reload external changes made by `ck-todo`. If a save inside the Task Editor encounters a concurrent external modification, `ck-todo-gui` keeps the dialog open with your draft intact, reloads the latest workspace, and lets you review and click **Save** again or **Cancel**.

## Command-line options

```sh
ck-todo-gui [--demo] [--data-dir PATH] [--board NAME | NAME]
            [--help] [--version] [-session ID]
```

- `--demo`: Open the guided starter workspace in memory without writing to disk.
- `--data-dir PATH`: Store `todo.json`, `backup/`, and `archive/` under `PATH`.
- `--board NAME` (or positional `NAME`): Open the named board after loading the workspace.
- `-session ID`: Restore window geometry and active view mode (`kanban` / `table`) across CDE sessions.
