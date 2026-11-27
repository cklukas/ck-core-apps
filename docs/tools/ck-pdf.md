---
title: PDF Viewer (ck-pdf)
sidebar_label: PDF Viewer
description: Lightweight native Motif PDF document viewer built on poppler-glib and Cairo with collapsible outline tree, full-document search, text copy, and CUPS printing.
---

# PDF Viewer (`ck-pdf`)

`ck-pdf` (`CkPdf` X application class, window title **PDF Viewer**) is a fast, native Motif ABI 9 PDF viewer powered by `poppler-glib` and Cairo without any GTK widget dependencies.

## Features

- **Crisp native-DPI Wayland subsurface `512×512` tile rendering:** Under native Wayland (`<Xm/Wayland.h>`), `ck-pdf` attaches a `wl_subsurface` + `wp_viewporter` (`CkPdfWaylandSurface`, backed by persistent `GBM`/`DRM` `DMA-BUF` slots or double-buffered `wl_shm` + `XmWaylandSetSurfaceFifo`) and rasterizes visible page regions on demand (`ck_pdf_doc_render_page_tile`) into a 24-slot LRU cache of `512×512` physical-pixel tiles at `zoom × output_scale`. Vector glyphs stay razor-sharp at `1:1` physical HiDPI resolution across **Fit Width**, **Fit Page**, **Actual Size (`100%`)**, **Zoom In** (`+`), and **Zoom Out** (`-`) up to `400%` without allocating huge whole-page bitmaps, while smooth scrolling reuses cached tiles (`tile_hits` / `tile_misses` and `presenter` reported via `_CK_PDF_STATE`; set `CK_PDF_DISABLE_DMABUF=1` to force `wl_shm` backing). On X11 sessions, `ck-pdf` falls back transparently to offscreen Cairo Xlib page blits.
- **Resizable & collapsible Document Outline:** Hosts the left-hand **Contents** sidebar and the PDF page viewport inside a horizontal `XmPaned` split with a draggable divider sash (`110–650 px`, defaulting to `220 px`). Populates bookmarks from the PDF's `/Outlines` hierarchy (`PopplerIndexIter`), collapses cleanly when a document has no bookmarks (**View → Document Outline** or toolbar **Outline** toggles visibility), and remembers the user's chosen sidebar width across show/hide toggles and CDE sessions.
- **DPI-aware toolbar icons with text fallback:** Automatically loads `16x16`–`48x48` RGBA PNG toolbar icons (`document-open`, `document-print`, `sidebar-outline`, `go-previous`, `go-next`, `zoom-out`, `zoom-in`, `zoom-fit-width`, `zoom-fit-page`, `find-previous`, `find-next`) from `data/icons/toolbar` / `/usr/share/ck-core/icons/toolbar` (or `$CK_TOOLBAR_ICON_DIR`), composited onto the active CDE button palette with automatic text-label fallback.
- **Page navigation:** Toolbar **Prev** / **Next** buttons, `PgUp` / `PgDn` / `Home` / `End` keys, mouse-wheel scrolling across pages, and direct page-number entry (`Page N / M`).
- **Full-document search (`Ctrl+F`):** Case-insensitive phrase search across all pages with translucent yellow match highlights, active-match orange outline, status-bar match counter (`Match k/N`), and **Find Next** / **Find Prev** wrap-around navigation.
- **Text selection & clipboard copy:** Drag across any region on the page to highlight and extract glyph-accurate text (`poppler_page_get_selected_text`), or use **Edit → Copy Selection** (`Ctrl+C`) / **Copy Entire Page Text** to publish UTF-8 text to Motif `XmClipboard`, X11 `CLIPBOARD` / `PRIMARY`, and Wayland `wl-copy`.
- **CUPS printing:** **File → Print...** (`Ctrl+P`) enumerates local CUPS queues via `lpstat -p` and submits jobs with copy count via `lp`.

## Command-line options and session state

```sh
ck-pdf [document.pdf] [-session <session_id>] [Xt options...]
```

- **Desktop integration:** Registered via `data/applications/ck-pdf.desktop` and prepended to `VPDF` in CDE `dtopen` (`DisplayPDF` / `CkPdf` action) for `application/pdf` files in `dtfile`.
- **CDE session state:** Saves and restores window geometry (`x`, `y`, `w`, `h`), `file_path`, `page_index`, `fit_mode`, `zoom_pct`, `outline_visible`, and `outline_width` across CDE sessions via `WM_SAVE_YOURSELF`.
