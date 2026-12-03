---
title: CK Todo (ck-todo-gui)
sidebar_label: CK Todo
description: Native Motif Kanban board and sortable table GUI counterpart to ck-todo, sharing the exact same UTF-8 JSON workspace, daily backups, internal archives, and optimistic concurrency protocol.
---

# CK Todo (`ck-todo-gui`)

`ck-todo-gui` (`CkTodoGui` X application class, window title **CK Todo**) is the native Motif / CK Core CDE graphical counterpart to `ck-todo` from `ckUtilities`. Both applications read and write the exact same UTF-8 JSON workspace and can be used side-by-side against the same data directory.

## Views & Drag-and-Drop

- **Kanban Board (`Ctrl+1`):** Displays one column pane per lane on the active board with optional lane colors, task counts, lane sort indicators, and a `+ Add Task` footer per lane. Task cards show priority badges (`[H]` High, `[N]` Normal, `[L]` Low, `[I]` Idle), color accent stripes, due/overdue indicators, and details/note previews.
  - **Drag-and-Drop:** Press and drag any task card smoothly between lane panes to move it, or drop above/below cards within a **Manual**-sorted lane to reorder. A floating card ghost follows the pointer, the target lane highlights, and the status bar previews the exact drop target (`Esc` cancels mid-drag).
  - Double-click a card to open the Task Editor.
- **Sortable Table (`Ctrl+2`):** Built on the shared virtual `CkTable` widget with sortable columns (`ID`, `Title`, `Lane`, `Priority`, `Due`, `Color`, `Modified`, `By`). Empty due dates sort to the end regardless of sort direction.
- **Toolbar & Live Filter:** Includes a Board switcher, icon buttons (`New Task`, `Edit`, `Move`, `Archive`, `Delete`, `Reload`) loaded via `ck_toolbar_apply_icon`, `Kanban` / `Table` view toggles, and a live case-insensitive filter (`Ctrl+F`) matching titles, details, notes, lane titles, priorities, due dates, and colors.

## Data Format & Coexistence with `ck-todo`

- **Default data directory:** `$XDG_CONFIG_HOME/ck-utilities/todo` when `XDG_CONFIG_HOME` is set, otherwise `~/.config/ck-utilities/todo` (overridable via `--data-dir PATH`).
- **Workspace file (`todo.json`):** Schema version `2` UTF-8 JSON with identical validation rules, limits, sort modes (`manual`, `color`, `due`, `created`, `modified`, `priority`), 16-color palette, and strict UTF-8 / duplicate-key rejection.
- **Daily backups (`backup/YYYY-MM-DD.json`):** On the first mutation of a given date, the pre-mutation `todo.json` bytes are written atomically with must-not-exist semantics. Existing daily backups are never overwritten.
- **Internal archives (`archive/YYYY-MM-DDTHH-MM-SS--task-<id>.json`):** Archiving a task, lane, or board writes schema version `1` archive records with must-not-exist semantics before committing the updated `todo.json`. Archives are internal backup records and are not browsed from the GUI.
- **Optimistic concurrency:** `ck-todo-gui` polls `todo.json` every 2 seconds (and on `Ctrl+R`) to reload external changes made by `ck-todo`. If a write encounters a concurrent external modification, `ck-todo-gui` reloads the latest workspace instead of overwriting external edits.

## Command-line options

```sh
ck-todo-gui [--demo] [--data-dir PATH] [--board NAME | NAME]
            [--help] [--version] [-session ID]
```

- `--demo`: Open the guided starter workspace in memory without writing to disk.
- `--data-dir PATH`: Store `todo.json`, `backup/`, and `archive/` under `PATH`.
- `--board NAME` (or positional `NAME`): Open the named board after loading the workspace.
- `-session ID`: Restore window geometry and active view mode (`kanban` / `table`) across CDE sessions.
