# FVoyager

Image viewer for FITS, HDF5 and live data from Python/Jupyter, built on Qt 6,
Qwt and DIPlib. See [docs/DESIGN.md](docs/DESIGN.md) for the architecture.

Status: milestones 1–4 (up to the Python client), plus plugins; milestone 5
(the headless server) mostly written. FVoyager opens FITS images
(including multi-extension, gzip- and tile-compressed files and cubes),
HDF5 files, MATLAB v7.3 MAT-files, NumPy `.npy` arrays and Archon GUI
`.raw` frames,
shows a file's HDUs side by side as a mosaic, and displays them with a
pyqtgraph-style histogram and colour-map panel. Python scripts and Jupyter
notebooks can show numpy arrays in a running viewer and read data and
regions back. Rectangular ROIs can be drawn, edited and measured, in the
viewer or from Python. Large images are drawn from a resolution pyramid
built in the background. `fvoyager-server` runs headless on the host
where the data is; the viewer connects to it over SSH (File ▸ Connect to
Server…) and pulls tiles for what is on screen, with histograms,
profiles and statistics computed on the server (milestone 5; tried
briefly on a real host). `--version` and
`--self-test` check that every dependency is wired up.

## Using it

```bash
fvoyager image.fits
fvoyager --name lab2 --no-remote image.fits   # viewer name; no Python API
fvoyager --list-plugins                        # which plugins load (and why not)
```

- **Open:** File ▸ Open, drag a file onto the window, or pass it on the
  command line. The first image HDU with 2-D data is shown. NumPy `.npy`
  files (`numpy.save`) open the same way and look as they do with
  `fv.show(a)`: the last axis is x, row 0 is at the bottom
  (`origin="lower"`), and further axes are planes. Any plain dtype works
  (bool, integers, float32/64, complex; either byte order, C or Fortran
  order); the header panel shows the dtype and shape. Archon GUI `.raw`
  frames (`name_WxH_N.raw`: no header, the size only in the name) open
  as uint16, or uint32 for HDR frames, oriented like the GUI's FITS files,
  so the Archon plugin splits them the same way.
- **HDF5 and MATLAB:** every dataset of an HDF5 file is listed in the
  **HDUs** panel by its path (`/entry/data`); numeric ones are images
  (oriented as `.npy` files), others (strings, references, records) show
  only their attributes. The header panel lists the dataset's type, shape,
  chunking and compression filters, then its attributes; a numeric
  `_FillValue` attribute marks no-data pixels. Datasets using filters
  outside the HDF5 library (Blosc, LZ4, bitshuffle) need the filter plugin
  and `HDF5_PLUGIN_PATH`. MATLAB MAT-files saved with `-v7.3` are HDF5
  inside and open the same way, with variables shown as `imagesc(A)`
  shows them (columns along x, row 1 at the top); `logical` arrays are
  masks, struct fields are listed as `/s/field`, and `char`, `cell` and
  sparse variables are listed without an image. Older (v5/v7) MAT-files
  are not HDF5 and are refused with a hint to re-save them with `-v7.3`.
- **HDUs:** files with several HDUs open the **HDUs** panel (View ▸ HDU List,
  Ctrl+E) listing every HDU with its EXTNAME, kind, size and pixel type.
  Click a row (or use the arrow keys) to display it; Ctrl+PgDown/Ctrl+PgUp
  step through the image HDUs. HDUs without pixels (tables, empty
  extensions) show their header instead. Switching between same-sized HDUs
  keeps the zoom and pan; levels are re-computed for each HDU.
- **Mosaics:** File ▸ Open Mosaic… (Ctrl+Shift+O), or View ▸ Show All HDUs
  as Mosaic (Ctrl+M) for the open file, places all its image HDUs on one
  canvas. Placement uses the DETSEC keywords (showing each HDU's DATASEC,
  flipped as needed); files without them are laid out as a grid. The
  **Layers** panel (Ctrl+L) shows the layout used and has a checkbox per
  layer; select a layer, or click it on the image, to see its header, and
  double-click it to open that HDU on its own. Right-click ▸ *Show Only
  Selected Layers* hides the others (and *Show All Layers* brings them
  back); with one layer shown, View ▸ Next/Previous Image HDU
  (Ctrl+PgDn/PgUp) steps through the layers. For a mosaic that is not a
  file's, such as a split Archon frame, double-clicking a layer shows it
  alone. A hidden layer's regions (header sections, CCD regions, Archon
  taps) are hidden with it. Levels are shared across
  layers unless *Auto levels per layer* is ticked. The status bar names the
  layer under the cursor. Ctrl+M again returns to single-HDU view.
- **Orientation:** right-click layers in the Layers panel (select several
  with Ctrl or Shift), or use View ▸ Orientation for a single image, to
  *Flip Horizontally*, *Flip Vertically* or *Rotate 90° Left/Right*. A layer
  turns about the lower-left corner of its box; its header sections go
  with it, and the cursor readout still gives the layer's own pixels. The
  turns are kept per layer name — other HDUs of the same layout and
  updates of a target keep them — until *Reset Orientation*, or until a
  file is opened or the shown file is closed.
- **World coordinates:** a FITS header's WCS (read with wcslib, if
  FVoyager was built with it) adds world coordinates to the cursor
  readout: RA and Dec as sexagesimal, other axes with their units (e.g.
  `FOCX 0.135 mm`). A mosaic uses its layers' WCS only when they all have
  one and agree to half a pixel. When the world coordinates run along the
  axes (a linear WCS such as a focal plane in mm), the axes are labelled
  in world units; View ▸ Axes ▸ *Pixels* keeps them in pixels. A bad or
  inconsistent WCS is named in the status bar, and the readout's tooltip
  says where the world coordinates came from. View ▸ World Coordinates…
  chooses between the header WCS (and which of its descriptions) and a
  map set by hand: a unit, axis names, the size of a frame pixel and a
  reference point, e.g. "frame pixel (0, 0) is at (-61.4, 30.2) mm". A
  preview draws where each layer lands, with a dot on its first pixel,
  and updates as you type; Apply tries it on the image. Setting them from
  Python and from instrument profiles comes next.
- **Panels:** docks on the left are tabbed along the edge, and those at
  the bottom (header, ROIs and plugin panels) below the image. Click the
  current tab of a dock area to fold the whole area down to its tabs and
  give the image the room; click any of its tabs (or open one of its
  panels from the View menu) to bring it back. View ▸ Panels folds the
  left, bottom or right area, or *Collapse All Panels* (Ctrl+Shift+F) all
  of them at once; a panel on its own folds to its title bar, which
  unfolds it when clicked. *Reset Panel Layout* puts every panel back in
  its starting place — docked, undone from floating or dragging — and
  keeps the open ones open.
- **Canvas:** left-drag pans, the wheel zooms about the cursor, double-click
  (or Ctrl+0) fits the image. The status bar shows the pixel under the cursor
  as 0-based indices and 1-based FITS coordinates. The **Navigation** radio
  buttons in the status bar add a *Right-drag zoom* mode: hold the right
  button and drag right/up to zoom in or left/down to zoom out about the
  point where you pressed.
- **Regions:** the **Regions** panel (View ▸ Regions, Ctrl+R) lists the
  image sections found in the header (any `*SEC` keyword such as DATASEC,
  BIASSEC, TRIMSEC, DETSEC) with a checkbox each to outline it on the image.
  Sections in this image's own pixels are shown by default; DETSEC, CCDSEC
  and AMPSEC refer to other coordinate frames, so they start hidden and are
  drawn dashed. `*SEC` keywords written in a non-standard form (e.g.
  numpy-style `[2:4105:1,51:1074:1]`) are listed greyed out; hover over
  them for the reason they are not drawn. Your choices are kept when
  switching HDUs; right-click for Show all / Hide all. Double-click a row
  (or right-click ▸ *Colour…*) to change its colour; right-click ▸ *Line
  Style* (solid, dashed, dotted, dash-dot), *Line Width* and *Fill* (none,
  the line's colour or any colour, with an *Opacity*) style its outline
  and shade it. Choices are kept by name across HDUs (*Default Style*
  undoes them); ROIs keep theirs with the ROI. Right-click a
  row ▸ *Convert to ROI* to measure that section in the **ROIs** panel (and
  from Python). In a mosaic a row
  holds one section per layer and becomes one ROI each (`DATASEC_1`,
  `DATASEC_2`, …). Dashed sections are converted where they are drawn,
  i.e. in this image's pixels.
- **Trimming:** right-click a row of the Regions panel ▸ *Show Only “…”* to
  show just that region (e.g. DATASEC, or DETSEC in a DETSEC mosaic: no
  prescan or overscan), or ▸ *Trim Off “…”* to cut it off the edge of the
  image (e.g. BIASSEC; a region in the middle cannot be cut off). In a
  mosaic every layer is trimmed by its own section; ROIs work too (an ROI
  shown only follows it as you move it). Steps add up (trim off BIASSEC,
  then a prescan); *Show Only* starts afresh, picking an item again undoes
  it, and *Undo Trimming* undoes all. Trimming only hides pixels (cursor,
  statistics, FFT and histogram of the whole image follow it; the data and
  the Overscan plugin still use them), and it is kept while switching HDUs,
  mosaics and targets, e.g. the overscan-corrected image. Trimmed rows are
  marked in the panel. Regions in another frame (dashed) cannot be used.
- **ROIs:** press **R** (Tools ▸ Draw ROI, or the toolbar button) and drag,
  or Shift+left-drag at any time, to draw a rectangle. Edges snap to whole
  pixels; a pixel counts when its centre is inside. Click an ROI to select
  it, then drag inside to move it or drag a handle to resize it; Esc
  cancels a drag, Delete removes the selected ROI. The **ROIs** panel
  (View ▸ ROIs, Ctrl+Shift+R) lists each ROI's position, size and
  statistics of the visible layers on the current plane (N, mean, median,
  std, MAD, min, max, sum; NaN and BLANK pixels are skipped), updating live
  while you drag. Right-click a row to rename, recolour, restyle (line
  style, width, fill and opacity), delete or copy it (copied as
  tab-separated text), or to delete all; double-click its name to change
  its colour (also from the Regions panel). Python sees the colour and
  style (`roi.set_style(line_style="dotted", fill=True, opacity=0.3)`;
  moving an ROI keeps them). ROIs belong to the target or file
  shown and are dropped when another file is opened. Right-click ▸ *Copy
  to All Images* (or *Copy All ROIs to All Images*) puts an ROI on every
  other open image — the file and each target, such as the
  overscan-corrected one — at the same place, so switching between them
  keeps it there; ROIs of the same name are replaced, after asking if
  they were somewhere else. It is a copy: moving it later moves only the
  one on the image shown.
- **Cut lines** (plugin): press **L** (Tools ▸ Draw Cut Line) and drag to
  draw a line; hold **Ctrl** to keep it horizontal or vertical. Ends snap to
  pixel centres. The **Cut Lines** panel plots the values along every line
  against the distance from its start; *Width* averages an odd number of
  pixels across the line (shown as a dashed band) using the *Mean* or
  *Median*. The list beside the plot has an *Image* and a *Plot* checkbox
  per line to hide it on the image or drop its profile from the plot
  (right-click for all at once); double-click a name or right-click ▸
  *Colour…* to recolour it on both. Click a line to select it, drag an end to move it or the line
  to shift it (Ctrl constrains these too), Delete removes it. Hovering the
  plot marks the matching point on the image. Lines stay when another
  image is shown and are re-measured on it.
- **Histogram** (plugin): press **H** (Tools ▸ Histogram). Count the
  *Whole image*, the *Visible area* or an ROI. Bins: *Auto* by the
  Freedman–Diaconis (default), Scott, Doane, Entropy, Sturges, Rice or √N
  rule (hover over each for when it suits; *Entropy* follows Watts & Crow,
  [arXiv:2210.02848](https://arxiv.org/abs/2210.02848), with bin width
  e^h/n^(1/M) from the data's differential entropy h, in whole steps for
  integer data; *M* is set beside it, default 2: below 2 Poisson noise
  shows, above 3 the shape is lost), *One per integer* (a bin centred on
  each integer, to inspect individual pixel values), a *Fixed count* or a
  *Fixed width*. Integer and width bins are merged into whole multiples
  if they would need more than 100,000 bins (the status line says so).
  Range: *Data range*, the *Display levels* (marked by dashed lines) or
  *Manual*; *Log* count axis; *Cumulative*. *Export…* saves CSV, *Copy* puts tab-separated text on the clipboard. It follows
  the image, plane, levels, view and ROIs as they change.
- **FFT** (plugin): press **F** (Tools ▸ FFT). Transforms the *Whole
  image*, the *Visible area* or an ROI (2-D, on the frame's pixel grid;
  gaps and NaN are filled with the mean), or a cut line's profile or the
  histogram (1-D) — also from *FFT of …* in the Cut Lines list, the cut-line
  and histogram plots' right-click menus. Shown as *Magnitude & phase*
  (default; magnitude on a log stretch) or *Real & imaginary*, with zero
  frequency in the centre of the 2-D images. Untick *Phase* (*Imaginary*) to hide
  the second image or plot and give the magnitude the whole panel; the
  choice is remembered. *Subtract mean* (default on)
  and a Hann or Hamming *Window* reduce the zero-frequency spike and edge
  leakage. 2-D results are also targets `fft.magnitude` / `fft.phase` (or
  `fft.real` / `fft.imag`), listed in Remote Targets; *Show … in Viewer*
  puts one in the main window with the usual levels, stretch and colour-map
  tools. Their headers give the frequency axes (CRPIX/CDELT in cycles per
  pixel). The panel's images pan and zoom like the main view and follow
  its *Navigation* choice in the status bar. It follows the data, ROI or line as they change (*Auto update*).
- **Overscan** (plugin): press **O** (Tools ▸ Overscan). Subtracts the
  bias measured in the overscan from every layer of the image shown. The
  overscan is *Detected* from each layer's header (BIASSEC, else the CCD
  Regions panel's *BIASSEC (CCD)*, else another overscan-like `*SEC`
  section), a header section or CCD region picked by name, or an ROI
  drawn over it. *One value*, *Per row/column*, or *Polynomial* (a
  Chebyshev fit of the chosen *Degree* to the per-row values, leaving out
  rows more than *Clip* robust σ off the fit); *Median* or *Mean*. *Skip*
  ignores that many overscan columns (rows, for a per-column model) next
  to the data, where CTI trails spill into the overscan; the side is taken
  from DATASEC (else the image centre), so prescans and amplifiers read
  out the other way skip the right edge. *Auto* models per row when the
  overscan is taller than wide. The plot shows the per-row overscan level,
  rejected rows and the model subtracted; the corrected image is the target
  `overscan.corrected` (*Show Corrected*), placed like the original and
  with BIASSUB/BIASLVL added to its headers. The profile is also a data
  series for the FFT panel.
- **CCD Regions** (plugin; Tools ▸ CCD Regions): regions for a CCD's
  readout layout when the header has no (or wrong) sections. Give the
  serial and parallel *Prescan*, the *Image area* (light-sensitive
  columns × rows) and the *Binning* along the image's x and y (counts are
  physical pixels, divided by the binning), which way the *Serial
  register* runs — along x, or along y for files that store the detector
  transposed — and the *Readout corner* — where the amplifier is in the
  image's own pixels (FITS pixel 1,1 at the bottom left); a mosaic's
  layers each get a corner in the table, which gives it as it appears on
  the canvas, so a layer flipped or turned shows it moved (and choosing
  one there means the corner as shown).
  Whatever is left of each layer is the serial and parallel overscan.
  The *image area*, *serial prescan*, *serial overscan*, *parallel
  prescan* and *parallel overscan* join the region list like header
  sections (*Show Only*, *Trim Off*), with *DATASEC (CCD)* and *BIASSEC
  (CCD)* equivalents (hidden at first), which the Overscan panel uses
  when the header has no DATASEC or BIASSEC. The settings are remembered.
  Python: `viewer.ccd_regions(serial_prescan=50, columns=2048, rows=4096,
  corner="bottom-right")`.
- **Archon** (plugin; Tools ▸ Archon Taps): splits a frame saved by the
  Archon GUI — one image of all CCD outputs, with nothing in the header
  saying where they are — into one layer per tap. *Open .acf…* (or
  *Paste…* the [CONFIG] lines) of the configuration the frame was taken
  with; the panel lists its taps (`TAPLINEn`: channel, which way each line
  is read, gain and offset) and the frame they make (`PIXELCOUNT` ×
  `LINECOUNT` per tap, side by side in tap order; `FRAMEMODE` 2 puts the
  first half of the taps in a row from FITS row 1, filled upwards, and the
  second half in the row above, filled from the last row down — the
  Archon's "top" is the start of its buffer, which the Archon GUI saves as
  FITS row 1 and draws at the top of its window). Show the
  frame on its own and press *Split Image*: the target **archon** gets a
  layer per tap, named after it (e.g. `AM37L`), each holding the tap's
  pixels in readout order (pixel (0, 0) read first) with the tap's
  details in its header (`ARCHTAP`, `TAPGAIN`, `TAPOFFS`, `TAPBLOCK`, …).
  The layers are placed where the taps were, so the detectors look as
  recorded, or with *Flip taps to readout order* unflipped in the same
  places. *Archon GUI orientation* turns the result upside down to match
  the Archon GUI, which draws the first line of its buffer (FITS row 1) at
  the top, where ds9, ginga and FVoyager draw row 1 at the bottom; only
  the layers' placement changes, not their pixels or headers. Either way, CCD Regions with readout corner *Bottom left* finds
  every tap's prescan and overscan (its table shows where that corner
  ends up for each tap), and the Overscan panel then corrects each tap.
  *Show taps as regions* outlines every tap: the layers of the split
  result, or the tap blocks of an unsplit frame of the configuration's
  size, where Regions ▸ *Show Only* views a single tap. HDR frames (`SAMPLEMODE` = 1: 32-bit words of a 16-bit value
  and a 16-bit fraction) are rescaled to 16-bit units as float32 unless
  *Rescale HDR* is unticked. A frame whose size does not match the
  configuration is refused. Only [CONFIG] is read (the Archon GUI ignores
  the [MODE_*] sections, which are camerad's). Python:
  `viewer.archon(acf="deimos.acf", regions=True)`, `viewer.archon_split()`.
- **SpaceNavigator** (plugin): a 3Dconnexion 6-DoF mouse pans and zooms.
  On Linux and macOS it goes through
  [spacenavd](http://spacenav.sourceforge.net) — no libspnav or X11
  needed; FVoyager connects to spacenavd's socket (`/var/run/spnav.sock`,
  or `FV_SPNAV_SOCKET`) and reconnects if the daemon restarts. On Windows
  it reads the device directly (raw input), so 3Dconnexion's driver is not
  needed; *Read the device directly* in the panel turns that off. If
  3DxWare is also running, both would act on the cap: the panel says so,
  and the fix is in 3DxWare's own settings — with FVoyager in front, open
  the 3Dconnexion settings (it shows FVoyager's per-application profile)
  and turn off pan/zoom and rotation there, or untick *Read the device
  directly* to leave the device to 3DxWare. (FVoyager does not write
  3DxWare's profile files: the driver owns them and sets aside ones it did
  not make.) The Windows path has been tried with a real device. Push the cap sideways or forward/back to pan (the
  deflection sets the speed), lift it / press it down to zoom out / in (or
  twist it, if chosen); the left button fits the image, the right one zooms
  to 1:1. It drives the image under the pointer (the main view, or e.g. an
  FFT panel image) and only while FVoyager is the active application.
  Tools ▸ SpaceNavigator sets speeds, dead zone, tilt-to-pan, inversions
  and button actions (saved between runs) and shows the live axes. Python:
  `call_plugin("spacenav", "get")` / `("spacenav", "set", pan_speed=2, …)`.
: right-drag zooms
  about the point you pressed (drag right / up to zoom in on the x / y
  axis, left / down to zoom out), left-drag scrolls; double-click, or
  right-click without dragging ▸ *Reset Zoom*, shows everything again. A
  zoomed plot keeps its range as the data update. Prefer drawing a box?
  Right-click ▸ *Rubber-Band Zoom*: then left-drag a box to zoom into it (a
  thin box zooms one axis), right-drag scrolls, and right-click ▸ *Zoom
  Back* undoes a box. The choice applies to all these plots and is saved.
- **Plugins:** Help ▸ Plugins… lists the plugins found, their versions and
  any loading errors. Extra plugin directories go in `FV_PLUGIN_PATH`.
- **Settings:** File ▸ Settings… (Ctrl+,). *Live panning* (on by default)
  redraws the image while you drag; turn it off if panning very large
  zoomed-out images feels sluggish, and the view is moved as a snapshot and
  redrawn on release instead. *Background* is what shows around the image
  and through NaN / blank pixels: a chosen *Colour* (black by default) or
  the *Colour map's low end* (so reversed grey gives a white canvas); it
  applies to plugin panels such as FFT too. Settings are saved between runs.
- **Levels:** drag the yellow lines on the histogram to set the low/high
  levels, or the band between them to move both. *Auto* uses the
  0.5–99.5 percentiles, *Min/Max* the data range. The stretch (linear,
  sqrt, log, asinh) is chosen below the histogram. The *Log* button next
  to *Auto* / *Min/Max* switches both histograms between log counts (the
  default) and linear counts. Right-click the histogram's value axis for
  *Scientific notation* (labels like `1.25e4`), which keeps the axis narrow.
- **Zooming the levels histogram:** right-drag on it to zoom the value axis
  about the pointer (drag up to zoom in, down to zoom out) for finer level
  placement; when you let go it is recomputed with full resolution over the
  zoomed range. While zoomed, left-drag outside the level band to pan.
  Right-click (without dragging) → *Reset zoom* returns to the full range.
- **Colour map:** drag the markers beside the gradient to move colour stops,
  click the bar to add one, double-click a marker to change its colour,
  right-click a marker to remove it, right-click elsewhere for presets
  (grey, viridis, inferno, magma, plasma, thermal, flame, bipolar) and
  *Reverse*. The **⇅** button below the bar also reverses the map, e.g.
  for the astronomy convention of brighter values drawn darker (grey
  reversed; `colormap="grey_r"` from Python, any preset + `_r`). Set
  File ▸ Settings ▸ *Background* to the colour map's low end to have the
  area around the image follow.
- **Stretched histogram:** right of the gradient bar is a histogram of the
  pixel values *after* the levels and stretch, on the same axis as the bar,
  so each bin sits beside the colour those pixels get. Changing the stretch
  or levels updates it (from a pixel sample while dragging the levels, then
  from every pixel when you let go). ▲/▼ give the percentage of pixels clipped above the
  high level or below the low level. The *Stretched histogram* checkbox
  under the stretch selector shows or hides it.
- **Cubes:** a plane slider appears under the canvas; levels are kept when
  changing plane.
- **Header:** View ▸ Header (Ctrl+H).

## From Python

```bash
pip install ./python          # numpy, pyzmq, protobuf
```

```python
import numpy as np
import fvoyager as fv

v = fv.connect()                           # the viewer running on this machine
dark = v.show(np.random.normal(size=(512, 512)), "dark")
dark.set_display(stretch="asinh", colormap="viridis")  # "grey_r": reversed grey
v.show({"amp0": a0, "amp1": a1}, "ccd")    # several arrays: a mosaic (grid, or
                                           # DETSEC from metadata=...)
for r in v.frame("ccd").regions():         # header sections and added regions
    print(r.name, r.bounds)
v.frame("dark").add_regions(fv.Region.from_pixels("star", 100, 120, 200, 220))
img = v.frame("dark").data()               # numpy array back
img = v.frame().data()                     # whatever is on screen, opened files too
raw = v.frame("raw").data()                # an opened file you named "raw" (see below)
roi = v.frame().add_roi(100, 149, 200, 239) # pixels x 100–149, y 200–239
print(roi.pixels, roi.size, roi.bounds)    # (100, 149, 200, 239) (50, 40) edges
print(roi.stats().mean)                    # also count, median, std, mad, min, max, sum
cut = roi.data()                           # numpy cut-out ({layer: array} for mosaics)
for r in v.frame().rois():                 # ROIs drawn in the viewer too
    print(r.name, r.pixels)
v.frame().roi("roi1").move_to(0, 9, 0, 9)  # or .remove(); v.frame().clear_rois()
v.frame().set_view(center=(512, 300), zoom=4)  # pan/zoom the window; fit=True
print(v.frame().view())                    # centre, zoom, visible bounds, plane
cube = v.frame("cube")
cube.set_view(plane=10)                    # show plane 10 of a cube
img = cube.data(plane=cube.view().plane)   # just the plane on screen (2-D)
ccd = v.frame("ccd")
ccd.set_trims([("only", "DATASEC")])       # as Regions ▸ Show Only; "without" removes
ccd.orient("flip_h", ["amp1"])             # "flip_v", "left", "right"; all layers if none
ccd.set_world(fv.LinearWorld.at((0, 0), (-61.4, 30.2), 0.015, "mm", ("FX", "FY")))
print(ccd.world().source, ccd.trims(), ccd.orientation())
v.show(data, "raw", trims=[("only", "DATASEC")], world=fv.WorldSettings(alt="B"))
h = v.histogram(source="roi1", bins=100)   # the Histogram panel's data (and settings)
# plt.stairs(h.counts, h.edges) plots it; also h.below, h.above, h.total, ...
s = v.fft(source="roi1", window="hann")    # complex spectrum: s.values, s.fx, s.fy
# s.magnitude, s.phase; source="cutline:cut1" or "histogram" gives s.frequency
info, arrays = v.call_plugin("cutline", "get")   # any plugin method: JSON + arrays
v.on("updated", lambda e: print(e.target)) # events, on a background thread
for frame in camera:                       # live data: newer frames replace
    v.stream(frame, "camera")              # older ones the viewer has not shown
```

- Arrays are `(rows, columns)` with row 0 at the **bottom** (FITS convention,
  like matplotlib's `origin="lower"`); pass `origin="upper"` for top-down
  images. Any integer, float32/64, complex or bool dtype, either byte order.
- `show()` to an existing name updates it in place, keeping zoom, pan and
  levels. The window shows the most recently shown target; the **Remote
  Targets** panel (Ctrl+T) lists them all, click one to show it. An open
  FITS file stays open behind them, listed first as *name.fits (file)*:
  click it to go back to it with the HDU (or mosaic), levels and zoom you
  had. Right-click an entry to close the file or a target (closing a target
  also tells connected Python clients). Right-click the file ▸ *Set Python
  Name…* to reach it from Python by that name, even while a target is
  shown: `v.frame("raw").data()`, and `v.targets()` lists it with
  `source="file"`. Files are read-only from Python, and a target shown
  under the same name takes precedence.
- ROIs use the same 0-based, bottom-up pixel indices; `pixels` is
  inclusive. `Region.bounds` are pixel edges (`x0 - 0.5` … `x1 + 0.5`). Adding
  an ROI with an existing name moves it. Drawing, moving or deleting an ROI
  in the viewer sends a regions event for that target
  (`v.on("regions_changed", ...)`), as do changes made from Python.
- `set_view()` uses the same pixel coordinates; `zoom` is screen pixels per
  image pixel (1 = one to one). Values left out are kept. It changes the
  window when that target is on screen; otherwise the view is kept and
  applied when the target is next shown. `data(plane=n)` and
  `roi.data(plane=n)` return one plane of a cube instead of all of them.
- Trims, layer turns and world coordinates belong to each target and
  survive `show()` updates: `set_trims()`, `orient()` / `set_turns()` /
  `reset_orientation()` and `set_world()` (a `LinearWorld` set by hand;
  `use_header=False` ignores the header WCS, `alt="B"` picks an alternate
  one). Each replaces only its own part and returns the target's
  `FrameSettings`; `frame_settings()`, `world()`, `trims()` and
  `orientation()` read them back, and `v.on("settings", ...)` reports
  changes, made in the viewer too. Turns are keyed by layer name (`"#0"`
  for an unnamed layer). They apply at once when the target is on screen,
  otherwise when it is next shown. With **View ▸ Keep View** (Ctrl+K) on,
  switching keeps the window's settings instead and writes them to the
  target shown; *Keep View Parts* picks which, and **Swap with Previous**
  (Ctrl+B) blinks between the last two. `view().keep_view` and
  `view().keep_parts` tell a script whether that will happen.
- Several viewers: each gets a name (`fvoyager`, `fvoyager-2`, … or
  `--name`); `fv.connect("fvoyager-2")` picks one, `fv.list_viewers()` lists
  them. The status bar shows this viewer's name.
- Another machine: `fv.connect(ssh="me@desktop")` tunnels through SSH (needs
  key-based login). Viewers only listen on 127.0.0.1, and every request
  carries a per-viewer key from a user-only file, so other users cannot
  drive your viewer.
- `histogram(**settings)` returns what the Histogram panel plots for the
  window's current image and plane; settings given (`source` = "image",
  "view" or an ROI name, `bins` = a count or a rule: "auto"/"fd", "scott",
  "doane", "entropy", "sturges", "rice", "sqrt" or "integer"; `bin_width` = fixed-width
  bins; `entropy_m` = M of the entropy rule (1–10); `range` = "data", "levels" or "manual", `low`/`high`, `log`,
  `cumulative`) change the panel first; `h.bin_rule`, `h.bin_width` and
  `h.widened` report the bins used. `v.plugins()` lists the plugins and the methods
  `call_plugin()` reaches; `cutline.get` returns the drawn lines and their
  profiles (`<name>.distance`, `.value`, `.x`, `.y`).
- `fft(**settings)` returns the FFT panel's transform as a `Spectrum`:
  complex `values` (unnormalised, zero frequency at index `n // 2`), with
  `fx`/`fy` (2-D, cycles per image pixel) or `frequency` (1-D, cycles per
  unit of the series' x axis). Settings: `source` ("image", "view", an ROI
  name, "cutline:<name>" or "histogram"), `form` ("polar" / "cartesian",
  the panel display and target names), `window` ("none", "hann",
  "hamming"), `subtract_mean`. The 2-D result is also readable as
  `v.frame("fft.magnitude").data()` etc.
- `overscan(**settings)` returns the Overscan panel's correction as an
  `Overscan` with one `OverscanLayer` per layer: the corrected `image`, the
  `lines` / `measured` / `rejected` profile, the `model` subtracted per
  row (or column; `bias()` broadcasts it), `level`, `rms` and Chebyshev
  `coefficients`. Settings: `region` ("auto", a header keyword or an ROI
  name), `method` ("constant", "line" — or "row" / "column" — or
  "polynomial"), `statistic` ("median" / "mean"), `axis` ("auto", "rows",
  "columns"), `skip`, `order`, `clip_sigma`. `show_overscan(...)` also
  shows the corrected image and the panel.
- File ▸ Settings… can turn the API off.

## Building on Linux (distro packages)

Requirements: CMake ≥ 3.25, Ninja, a C++20 compiler, and development packages
for Qt 6 (Widgets), Qwt for Qt 6, CFITSIO, HDF5 (C and C++), ZeroMQ, Protobuf
and Python 3 (≥ 3.10). DIPlib, pybind11 and cppzmq are downloaded and built
automatically if they are not installed (see below for choosing DIPlib's
source explicitly).

openSUSE Tumbleweed:

```bash
sudo zypper install cmake ninja gcc-c++ pkg-config qt6-base-devel qwt6-qt6-devel cfitsio-devel hdf5-devel zeromq-devel cppzmq-devel protobuf-devel python3-devel
```

Configure, build, test:

```bash
cmake --preset linux-release
```

```bash
cmake --build --preset linux-release
```

```bash
ctest --preset linux-release
```

Python client tests (start the built `fvoyager-test-server` themselves; they
find it under `build/`):

```bash
python3 -m venv .venv && .venv/bin/pip install -e "./python[test]"
```

```bash
.venv/bin/python -m pytest python/tests
```

Run:

```bash
./build/linux-release/bin/fvoyager
```

If Qwt is installed somewhere unusual, pass `-DQWT_ROOT=/path/to/qwt`.

### Building in a container (podman)

The `Containerfile` builds, installs and tests FVoyager on openSUSE
Tumbleweed with the same packages as above, without touching the host:

```bash
podman build -t fvoyager .
```

Add `--build-arg PYTHON_TESTS=1` to run the Python client tests too, or
`--build-arg CMAKE_ARGS=-DFV_WARNINGS_AS_ERRORS=ON` to fail on warnings.
To copy the installed program (`bin/`, `lib64/`) to `./out` instead, for
running on an openSUSE host with the same libraries:

```bash
podman build --target artifacts -o out .
```

```bash
./out/bin/fvoyager
```

To run the GUI from the image on a Wayland desktop (use `-e DISPLAY -v
/tmp/.X11-unix:/tmp/.X11-unix` for X11), with the current directory mounted
for files (SELinux labelling is turned off so the container can reach the
display socket):

```bash
podman run --rm -it --userns=keep-id --security-opt label=disable -e WAYLAND_DISPLAY -e XDG_RUNTIME_DIR=/tmp/xdg -v $XDG_RUNTIME_DIR/$WAYLAND_DISPLAY:/tmp/xdg/$WAYLAND_DISPLAY -e QT_QPA_PLATFORM=wayland -v "$PWD":/data -w /data fvoyager fvoyager
```

The Python API inside the container is only reachable from the container
(viewers listen on 127.0.0.1).

### DIPlib: distro package or built from source

`FV_DIPLIB_PROVIDER` controls where DIPlib comes from:

| Value | Behaviour |
|---|---|
| `AUTO` (default) | Use an installed DIPlib ≥ `FV_DIPLIB_MIN_VERSION` (3.5) if found, otherwise build `FV_DIPLIB_GIT_TAG` (3.6.1) from source |
| `SYSTEM` | Installed DIPlib only; configure fails if it is missing |
| `FETCH` | Always build from source, even if DIPlib is installed |

The configure log states which one was used. To use the openSUSE package,
install its development package (`zypper search diplib` shows the exact name)
and, to make sure it is never silently rebuilt:

```bash
cmake --fresh --preset linux-release -DFV_DIPLIB_PROVIDER=SYSTEM
```

DIPlib installed outside the standard prefixes is found with
`-DCMAKE_PREFIX_PATH=<prefix>` or `-DDIPlib_DIR=<prefix>/lib64/cmake/DIPlib`.

## Building on Windows (Conan)

Requirements: Visual Studio 2022, CMake ≥ 3.25, Python 3.10+ (also used as the
embedded interpreter's headers for now), and Conan 2 (`pip install conan`).
All C++ dependencies, including Qt, are built by Conan. The first build of Qt
takes a long time; set `CONAN_HOME` to a short path such as `C:\c` to avoid
path-length failures.

```bash
conan profile detect
```

```bash
conan install . --build=missing -s build_type=Release -s compiler.cppstd=20
```

```bash
cmake --preset conan-default
```

(With a Ninja profile, `tools.cmake.cmaketoolchain:generator=Ninja`, the
configure preset is `conan-release` and the build goes to `build\Release`.)

```bash
cmake --build --preset conan-release
```

The build runs `windeployqt` (`cmake/FVDeployQt.cmake`), which copies Qt's
DLLs and plugins next to `fvoyager.exe`, so the app starts from the build tree
even when another Qt (MiKTeX, Anaconda, ...) is on `PATH`. `cmake --install`
does the same in the install prefix. Set `-DFV_DEPLOY_QT=OFF` to skip it.

Run tests with the Conan runtime environment so the remaining Conan DLLs are
found. From PowerShell (the script is under `build\generators` or
`build\Release\generators`, depending on the generator):

```powershell
. .\build\Release\generators\conanrun.ps1; ctest --preset conan-release
```

## Versions

Versions come from git tags: tag a release `vX.Y.Z` (`git tag -a v0.2.0
-m "FVoyager 0.2.0"`). The viewer (`cmake/FVGitVersion.cmake`, at
configure time) and the Python package (setuptools-scm, at install time)
then both report `X.Y.Z` on that commit, `X.Y.Z.postN+g<hash>` N commits
after it, with `.dYYYYMMDD` added for uncommitted changes. Before the first
tag the version is `0.0.postN+g<hash>`. A `git archive` tarball keeps its
version in `.git_archival.txt`; `-DFV_VERSION=…` overrides it for
packaging. A shallow clone without tags gets `0.0.post…`: fetch the tags
(`git fetch --tags`, or `fetch-depth: 0` in CI).

## Layout

```
cmake/        FindQwt, dependency resolution (fv::* targets), protobuf helper
proto/        Remote API schema (Protobuf)
src/core/     fvcore — data model, I/O, processing, API (no Qt Widgets)
src/ui/       fvui — Qwt canvas and widgets
src/app/      fvoyager executable
src/server/   fvoyager-server, the headless server (no GUI)
plugins/      bundled plugins (cut lines, histogram, FFT, tables, overscan,
              SpaceNavigator, CCD regions, Archon), loaded at run time
python/       fvoyager Python client package (+ its tests)
tests/        ctest tests
docs/         Design document
```
