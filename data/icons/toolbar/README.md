# Toolbar Icon Assets

Place RGBA PNG toolbar icons in the size directories alongside this README:

- `16x16/<icon-name>.png` — Compact inline controls (tab `+`, tab close, small steppers)
- `24x24/<icon-name>.png` — Standard 1x toolbar buttons (`96 DPI`)
- `32x32/<icon-name>.png` — Medium / 1.5x toolbar buttons (`144 DPI`)
- `48x48/<icon-name>.png` — HiDPI 2x toolbar buttons (`192 DPI`)

Applications using `src/shared/toolbar_icons.c` automatically load matching icons at startup (composited onto the active CDE Motif button and armed-button palette surfaces) and fall back to text labels for any icon not yet present.

## Sources

Each icon is drawn on two pixel grids so that every stem lands on whole pixels:

- `scalable/<icon-name>.svg` — 24-unit grid, rendered to `24x24/` and `48x48/`
- `scalable/compact/<icon-name>.svg` — 16-unit grid, rendered to `16x16/` and `32x32/`

`scalable/generate-toolbar-icons.py <outdir>` writes all SVG sources and renders the PNGs with `rsvg-convert`. Change the artwork there and regenerate rather than editing a PNG by hand.

## Installing

Programs started from the build tree read this directory directly. For an installed program, `make install-toolbar-icons` copies the PNGs to `$(PREFIX)/share/ck-core/icons/toolbar/<size>/` (`PREFIX` defaults to `/usr/local`; `DESTDIR` is honored). `make uninstall-toolbar-icons` removes them again.
