# The canvas and panels

Panning and zooming the image, the dock panels around it, cubes and the header.

## Canvas

Left-drag pans, the wheel zooms about the cursor, double-click
(or Ctrl+0) fits the image. The status bar shows the pixel under the cursor
as 0-based indices and 1-based FITS coordinates. The **Navigation** radio
buttons in the status bar add a *Right-drag zoom* mode: hold the right
button and drag right/up to zoom in or left/down to zoom out about the
point where you pressed. **Box zoom** (the *Box zoom* button beside the
Navigation buttons, View ▸ Box Zoom, or Z) works in either mode: drag a
box on the image to zoom so it fills the canvas (pixels stay square, so
the tighter side fits), or click to zoom in 2×; it then turns itself off,
so dragging pans again. Esc cancels it. Over an image from a [server](opening-data.md#servers), a value
the full-resolution pixels have not arrived for yet is shown as the
mean of the block it lies in, e.g. `≈1234.5 (mean of 4×4 pixels; zoom
in for the pixel's own)`; zoomed in, it is the pixel's own.

## Panels

Docks on the left are tabbed along the edge, and those at
the bottom (header, ROIs and plugin panels) below the image. Click the
current tab of a dock area to fold the whole area down to its tabs and
give the image the room; click any of its tabs (or open one of its
panels from the View menu) to bring it back. View ▸ Panels folds the
left, bottom or right area, or *Collapse All Panels* (Ctrl+Shift+F) all
of them at once; a panel on its own folds to its title bar, which
unfolds it when clicked. *Reset Panel Layout* puts every panel back in
its starting place — docked, undone from floating or dragging — and
keeps the open ones open. The window's size and place and which panels
are open, and where, are kept between runs. By default the viewer
starts with every dock area folded, so even a small screen shows the
image: panels that open when a file does (HDUs, Layers, Header…) appear
as tabs, and a click on one unfolds its area; a panel opened from the
View menu opens unfolded. Untick File ▸ Settings ▸ *Start with the
panels folded* to have them open as they were left. *Reset Panel
Layout* folds them again too.

## Cubes

A plane slider appears under the canvas; levels are kept when
changing plane.

## Header

View ▸ Header (Ctrl+H).
