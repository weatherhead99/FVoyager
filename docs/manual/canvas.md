# The canvas and panels

Panning and zooming the image, the dock panels around it, cubes and the header.

## Canvas

Left-drag pans, the wheel zooms about the cursor, double-click
(or Ctrl+0) fits the image. The status bar shows the pixel under the cursor
as 0-based indices and 1-based FITS coordinates. The **Right drag**
choice in the status bar sets what dragging with the right mouse button
does (it's kept between runs):

- *Nothing* (the default).
- *Zoom*: drag right/up to zoom in or left/down to zoom out about the
  point where you pressed.
- *Contrast/bias*: ds9's contrast and bias, for those used to it. Drag
  left/right to move the colours along the values (bias) and up/down to
  squeeze or widen them (contrast); the levels stay where they are. See
  [Contrast and bias](levels.md#contrast-and-bias).
- *Window/level*: the same gesture changes the levels instead. See
  [Window/level drag](levels.md#windowlevel-drag).

In both colour modes Shift makes the drag finer, Esc puts the colours
back as they were before the drag, the status bar shows the values while
you drag, and a right double-click resets (contrast 1 and bias 0.5, or
auto levels). **Box zoom** (the *Box zoom* button beside the Right drag
choice, Tools ▸ Box Zoom, or Z) works in every mode: drag a
box on the image to zoom so it fills the canvas (pixels stay square, so
the tighter side fits), or click to zoom in 2×; it then turns itself off,
so dragging pans again. Esc cancels it. Over an image from a [server](opening-data.md#servers), a value
the full-resolution pixels have not arrived for yet is shown as the
mean of the block it lies in, e.g. `≈1234.5 (mean of 4×4 pixels; zoom
in for the pixel's own)`; zoomed in, it is the pixel's own. (With another
[downsampling](#downsampling) method, it is what that makes of the block.)

## Downsampling

Zoomed out, one screen pixel stands for many image pixels. View ▸
*Downsampling* chooses what it shows:

- **Mean** (the default): their mean. Faithful to the overall look, but it
  smooths noise and dims single bright pixels.
- **Median**: hides hot pixels and cosmic rays. It is taken in steps, the
  median of 2×2 pixels, then of 2×2 of those, and so on, so it is close to
  the median of the whole block but not exactly that.
- **Maximum**: the brightest pixel, so stars, hot pixels and cosmic rays
  stay visible however far you zoom out. Noise looks brighter than it is.
- **Every nth Pixel**: one of the pixels, unchanged. The quickest, and it
  shows the noise at its full strength, but it skips the pixels between,
  and fine regular patterns can show up as false coarse ones.

The choice applies to all views and is kept between runs. It changes only
the zoomed-out picture (and exports of it): levels, histograms, statistics
and the pixels seen at 1:1 or closer stay the same. For very large files
[read in parts](opening-data.md), the coarsest views (each pixel standing
for 32×32 or more) always show every nth pixel. It has no effect when the
resolution pyramid is turned off in the [settings](settings.md).

## Exporting the image

File ▸ Export ▸ *Image…* (Ctrl+Shift+E) saves the image as the canvas shows
it, with its levels, colour map and orientation:

- **Area:** the *Visible area*, or the *Whole image* (every visible
  layer).
- **Zoom** sets the size in file pixels per image pixel; *Size* shows the
  result and can be typed instead. The visible area starts at its screen
  size, the whole image at 1:1. At most 16,384 pixels per side.
- The image is drawn again at that size, from the pyramid level that suits
  it, rather than copied from the screen, so a large or zoomed-out export
  is as sharp as the data allow. Tiles not yet ready are waited for, with a
  progress dialog (Cancel stops); for a server's image they are fetched
  first.
- **Overlays:** regions, ROIs, cut lines, CCD regions and other plugins'
  drawings, as shown. *Scale overlays with the image* draws them as on a
  magnified screen, so lines keep their weight on a large export;
  unticked they keep their screen sizes.
- **Colour bar:** the colour map to the right of the image, with ticks in
  data values placed by the levels and stretch shown. It grows with the
  export like the overlays, and widens the file by its own width.
- **Axes:** ticks, labels and titles below and to the left of the image,
  as the canvas shows them: in world units when the canvas axes are (an
  axis-aligned world map, Image ▸ World Coordinates), otherwise in pixels.
  They grow with the export like the colour bar, and the file grows by
  the room they need; *Size* still gives the image's own size.
- **Scale bar:** a white bar of a round length, about a fifth of the
  image's width, in its lower left corner: in arcseconds, arcminutes or
  degrees with a celestial WCS (measured across the middle of the
  exported area), in the unit of a world map that has one (e.g. mm from
  an instrument profile), otherwise in pixels.
- **Formats:** by the file's extension: PNG, JPEG, TIFF and WebP (where
  Qt can write them), or PDF, which holds the image as pixels at 300 dpi
  with the overlays as vector lines.

File ▸ Export ▸ *Copy Image* (Ctrl+Shift+C) copies the visible area, as shown, to
the clipboard.

From Python, `viewer.export_image(...)` does the same (see the Python
guide).

## Menus

- **File:** opening files (Open, Open Mosaic, Open as Targets, Add Files
  as Layers, Open Whole Exposure), Connect to Server, *Export* (the image
  as a file or to the clipboard), Settings.
- **View:** Zoom to Fit, *Axes*, Keep View and its parts, *Panels* (every
  panel, grouped: image, regions, data, analysis, devices; and folding
  the dock areas), *Diagnostics*.
- **Image:** what is shown: the mosaic and the HDUs, Swap with Previous,
  *Orientation*, World Coordinates, *Profile*, Duplicate Target.
- **Region:** drawing ROIs and their shape; importing and exporting ds9
  region files.
- **Tools:** Box Zoom, Levels from Box, Image Math, and the plugins'
  tools.
- **Window:** [several views](views.md): New View, Close View, Next and
  Previous View, Detach View, *Arrange*, *Blink*, *Lock*.

## Panels

Docks on the left are tabbed along the edge, and those at
the bottom (header, ROIs and plugin panels) below the image. Click the
current tab of a dock area to fold the whole area down to its tabs and
give the image the room; click any of its tabs (or open one of its
panels from View ▸ Panels) to bring it back. View ▸ Panels also folds the
left, bottom or right area, or *Collapse All Panels* (Ctrl+Shift+F) all
of them at once; a panel on its own folds to its title bar, which
unfolds it when clicked. *Reset Panel Layout* puts every panel back in
its starting place — docked, undone from floating or dragging — and
keeps the open ones open. The window's size and place and which panels
are open, and where, are kept between runs. By default the viewer
starts with every dock area folded, so even a small screen shows the
image: panels that open when a file does (HDUs, Layers, Header…) appear
as tabs, and a click on one unfolds its area; a panel opened from the
View ▸ Panels opens unfolded. A panel's entry there or its shortcut (Ctrl+E,
Ctrl+R, Ctrl+T…) closes it only when it is in front: one open behind
another panel's tab, or in a folded area, is brought to the front
instead, so the shortcut always shows it first. Untick File ▸ Settings ▸ *Start with the
panels folded* to have them open as they were left. *Reset Panel
Layout* folds them again too.

## Cubes

A plane slider appears under the canvas; levels are kept when
changing plane.

## Header

View ▸ Panels ▸ Header (Ctrl+H).
