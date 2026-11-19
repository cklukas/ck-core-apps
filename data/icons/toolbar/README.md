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

`scalable/generate-toolbar-icons.py <outdir>` writes all SVG sources and renders the PNGs (it needs `rsvg-convert` and Pillow), snapping every pixel to the palette below. Change the artwork there and regenerate rather than editing a PNG by hand.

## Installing

Programs started from the build tree read this directory directly. For an installed program, `make install-toolbar-icons` copies the PNGs to `$(PREFIX)/share/ck-core/icons/toolbar/<size>/` (`PREFIX` defaults to `/usr/local`; `DESTDIR` is honored). `make uninstall-toolbar-icons` removes them again.

## Palette

The icons use only the 16 static colors of the CDE icon palette, the same set the stock `.pm` desktop icons and `dticon` use: `iconColor1`-`iconColor8` (black, white, red, green, blue, yellow, cyan, magenta) and `iconGray1`-`iconGray8` (`#dedede`, `#bdbdbd`, `#adadad`, `#949494`, `#737373`, `#636363`, `#424242`, `#212121`). Every pixel is either fully transparent or fully opaque, without antialiasing, so the icons match the stock ones and survive reduced color depths unchanged. Shapes carry a black keyline around a light fill; marks that must read on dark palettes are never plain blue.

Larger color areas are not filled with one flat primary. As in the stock icons, they are dithered: a one-pixel checkerboard of two palette colors, for example yellow with white (folder, triangles), red with `iconGray2` (roof, stop sign), blue with cyan (arrows), blue with `iconGray5` (disk), green with `iconGray1` (plus) and cyan with white (sky, selections). The checkerboard is always one output pixel wide, at every size. In the SVG sources such a fill appears as the blend of its two colors; the generator resolves it to the checkerboard.

## Keylines

The keyline of a shape is the border of its own hard-edged silhouette: exactly one pixel wide at 16 and 24 px and two at 32 and 48 px, unbroken all the way round. Slanted edges run at 45 degrees or at 1:2 or 1:3 through pixel centres, so they step in a regular staircase. An arrow's shaft and head are one silhouette, so no line separates them.

## Depth

Depth is drawn the way the stock icons draw it, inside the same palette:

- A raised shape (arrows, the plus, the stop sign, cases and folders) has a light inner edge at the top left and a darker, usually dithered, inner edge at the bottom right. White paper only gets the darker edge.
- A sunken area (a screen, a picture, a selection) has the two edges reversed.
- A part lying on top of another (paper in the folder, the roof over the wall, the cross on the stop sign) casts a dithered gray shadow one pixel down and to the right onto what lies below. Shadows never fall outside the icon, so the transparent margin stays empty.

Edges and shadows are one pixel wide at 16 and 24 px and two at 32 and 48 px. Parts too thin to carry both edges stay plain. These effects are added by the generator and do not appear in the SVG sources.
