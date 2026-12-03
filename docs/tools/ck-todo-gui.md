---
title: CK Todo (ck-todo-gui)
sidebar_label: CK Todo
description: Native Motif Kanban board and sortable table GUI counterpart to ck-todo, sharing the exact same UTF-8 JSON workspace, daily backups, internal archives, and optimistic concurrency protocol.
---

# CK Todo (`ck-todo-gui`)

`ck-todo-gui` (`CkTodoGui` X application class, window title **CK Todo**) is the native Motif / CK Core CDE graphical counterpart to `ck-todo` from `ckUtilities`. Both applications read and write the exact same UTF-8 JSON workspace and can be used side-by-side against the same data directory.

## Views, Context Menus & Drag-and-Drop

- **Kanban Board (`Ctrl+1`):** Displays one column pane per lane on the active board with a pinned header (showing optional lane colors, task counts or filtered `visible/total` ratios, overdue/today counts, lane sort indicators, and active-lane highlight), a per-lane vertical `XmScrolledWindow` for cards, and a pinned `+ Add Task` footer.
  - **Cards:** Omit `[N]` noise on Normal tasks, highlight High priority with red `[HIGH]`, mute Low/Idle titles, wrap titles cleanly across up to 2 lines, display color accent stripes and `[OVERDUE]`/`[TODAY]` tags, and always show `[Note]` when a note is attached (even alongside details).
  - **Drag-and-Drop & Auto-Scroll:** Press and drag any task card smoothly between lane panes to move it, or drop above/below cards within a **Manual**-sorted lane to reorder. Dragging near viewport edges automatically scrolls the board horizontally and the hovered lane vertically while updating the drop indicator live (`Esc` or right-click cancels). Per-board scroll and selection state is preserved across rebuilds and board switches.
  - **Context Menus:** Right-click any task card (or Table row) to open a native Motif popup menu with **Edit Task...**, **Priority ▸**, **Move to Lane ▸**, **Set Color ▸**, **Archive Task...**, and **Delete Task...**. Click `...` or right-click any lane header for native lane actions.
- **Sortable Table (`Ctrl+2`):** Built on the shared virtual `CkTable` widget with sortable columns (`ID`, `Title`, `Lane`, `Priority`, `Due`, `Color`, `Modified`, `By`), remembered sort column/direction across view toggles, scannable `YYYY-MM-DD HH:MM` modified timestamps, color-coded Overdue/Today/Priority cells, double-click editing, right-click context menu, and mouse-wheel scrolling. Empty due dates sort to the end regardless of sort direction.
- **Toolbar, Quick Filters & Undo/Redo:** Includes a Board switcher, icon buttons (`New`, `Move`, `Reload`), crisp text action buttons (`Edit`, `Archive`, `Delete`, `Undo`), `Kanban` / `Table` view toggles, a live case-insensitive filter (`Ctrl+F`) with `Overdue` / `Today` / `High` quick-filter chips and a live `X/Y` match counter, and snapshot-based **Undo** (`Ctrl+Z`) / **Redo** (`Ctrl+Shift+Z`, up to 32 steps, cleared on external reload). Transient status messages automatically revert to the persistent board urgency summary after 4 seconds.
- **Keyboard Navigation:** Full Motif mnemonics on all menus and items, radio view toggles, complete menu sensitivity gating, Arrow-key selection in both Kanban and Table views, `Return` to edit, `Delete` to delete, and `Esc` inside the Filter field to clear filters and return focus.

## Data Format & Coexistence with `ck-todo`

- **Default data directory:** `$XDG_CONFIG_HOME/ck-utilities/todo` when `XDG_CONFIG_HOME` is set, otherwise `~/.config/ck-utilities/todo` (overridable via `--data-dir PATH`).
- **Workspace file (`todo.json`):** Schema version `2` UTF-8 JSON with identical validation rules, limits, sort modes (`manual`, `color`, `due`, `created`, `modified`, `priority`), 16-color palette, and strict UTF-8 / duplicate-key rejection.
- **Daily backups (`backup/YYYY-MM-DD.json`):** On the first mutation of a given date, the pre-mutation `todo.json` bytes are written atomically with must-not-exist semantics. Existing daily backups are never overwritten.
- **Internal archives (`archive/YYYY-MM-DDTHH-MM-SS--task-<id>.json`):** Archiving a task, lane, or board writes schema version `1` archive records with must-not-exist semantics before committing the updated `todo.json`. Archives are internal backup records and are not browsed from the GUI.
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
