# Toolbar Icon Assets

Place RGBA PNG toolbar icons in the size directories alongside this README:

- `16x16/<icon-name>.png` — Compact inline controls (tab `+`, tab close, small steppers)
- `24x24/<icon-name>.png` — Standard 1x toolbar buttons (`96 DPI`)
- `32x32/<icon-name>.png` — Medium / 1.5x toolbar buttons (`144 DPI`)
- `48x48/<icon-name>.png` — HiDPI 2x toolbar buttons (`192 DPI`)

Applications using `src/shared/toolbar_icons.c` automatically load matching icons at startup (composited onto the active CDE Motif button and armed-button palette surfaces) and fall back to text labels for any icon not yet present.
