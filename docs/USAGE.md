# Using FVoyager

How to run the viewer, what it opens and shows, and how to drive it from
Python. For building it see [BUILDING.md](BUILDING.md); for the
architecture see [DESIGN.md](DESIGN.md).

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
  extensions) show their header instead. Each HDU is shown as you last
  left it (zoom and pan, levels, colour map, flips, trims); one not shown
  before keeps the zoom and pan of a same-sized HDU, with its own levels.
  To carry the current settings along instead, use Keep View (below).
- **Mosaics:** File ▸ Open Mosaic… (Ctrl+Shift+O), or View ▸ Show All HDUs
  as Mosaic (Ctrl+M) for the open file, places all its image HDUs on one
  canvas; select several files there to place all their HDUs together,
  or add files to the open file's mosaic with File ▸ *Add Files as
  Layers…*. File ▸ *Open Whole Exposure* adds the other files of the open
  file's exposure, found in its folder by its profile's `[group]`. Layers
  from several files are named by what tells the files apart ("5 AMPE").
  Dropping several files on the window opens them as one mosaic too.
  Symlinks (e.g. into a git-annex store) keep their own names and folder,
  whether opened from the dialog or dropped from a file manager.
  Placement uses the DETSEC keywords (showing each HDU's DATASEC,
  flipped as needed); files without them are laid out as a grid. The
  **Layers** panel (Ctrl+L) shows the layout used and has a checkbox per
  layer; select a layer, or click it on the image, to see its header, and
  double-click it to open that HDU on its own. Right-click ▸ *Show Only
  Selected Layers* hides the others (and *Show All Layers* brings them
  back); with one layer shown, View ▸ Next/Previous Image HDU
  (Ctrl+PgDn/PgUp) steps through the layers (keeping the zoom and pan
  with Keep View on, when the layers are the same size). For a mosaic that is not a
  file's, such as a split Archon frame, double-clicking a layer shows it
  alone. A hidden layer's regions (header sections, CCD regions, Archon
  taps) are hidden with it. Levels are shared across
  layers unless *Auto levels per layer* is ticked. The status bar names the
  layer under the cursor. Ctrl+M again returns to single-HDU view.
- **Instrument profiles:** a profile describes one instrument's files:
  where each detector and output sits in the focal plane, so a mosaic is
  placed and given focal-plane coordinates in mm. The one that best
  matches the file's headers and name places its mosaic, and the status
  bar names it ("placed by profile …"); if it does not fit the file, the
  DETSEC or grid layout is used and the status bar says so. View ▸
  Profile lists the profiles that match the open file and *Other
  Profiles*, plus *Automatic* and *None*; a choice is remembered with the
  file and lays the mosaic out again. A profile shows each output's
  image area where it sits on the focal plane; untick View ▸ Profile ▸
  *Trim to Image Area* to see the outputs whole, prescans and overscans
  too, still turned as on the focal plane but spread apart so none
  overlaps. Spread out, the mosaic is no longer to scale, so it has no mm
  coordinates. The choice is remembered with the file. Profiles are TOML files: shipped
  ones (DEIMOS DTU science CCDs, `deimos-dtu`) and your own in
  `~/.local/share/FVoyager/FVoyager/profiles` on Linux (View ▸ Profile ▸
  *Open Profile Folder*), plus folders in `$FV_PROFILE_PATH`. Yours
  replace shipped ones with the same `id`, and are read again when you
  save them, laying the shown mosaic out again. Profiles that could not
  be read are listed under View ▸ Profile ▸ *Profile Problems*. The
  format is described under *Writing an instrument profile*, below.
- **Orientation:** right-click layers in the Layers panel (select several
  with Ctrl or Shift), or use View ▸ Orientation for a single image, to
  *Flip Horizontally*, *Flip Vertically* or *Rotate 90° Left/Right*. A layer
  turns about the lower-left corner of its box; its header sections go
  with it, and the cursor readout still gives the layer's own pixels. The
  turns are kept per layer name and per HDU, mosaic or target (updates of
  a target keep them), and remembered with the file (see *Memory*), until
  *Reset Orientation*. Keep View carries them to other HDUs.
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
  and updates as you type; Apply tries it on the image. From Python:
  `set_world()` (below). A mosaic placed by an instrument profile has
  the profile's focal-plane map; one set by hand still wins over it.
- **Keep View:** View ▸ Keep View (Ctrl+K) carries the window's settings
  along as you page HDUs, step mosaic layers or switch targets, for A/B
  comparisons, instead of showing each as you last left it. View ▸ *Keep
  View Parts* picks what is carried: *View (Centre and Zoom)* (only
  between images of the same size), *Plane*, *Levels*, *Stretch and
  Colour Map*, *Layers Shown*, *Trims*, *Orientation* and *World
  Coordinates*, or *All* / *None*. Trims, layers and flips go by region and layer name; a part
  that does not fit the next image is left out, and the status bar says
  what was kept. View ▸ Swap with Previous (Ctrl+B) jumps back to the
  previous HDU or target, so pressing it again blinks between the two.
  Keep View and its parts are saved between runs.
- **Memory:** a file opened again comes back as you left it: each HDU and
  its mosaic with their zoom and pan, plane, levels, stretch and colour
  map, layers shown, trims, flips and world coordinates. If the file has
  changed since (another size or modification time), its trims, flips and
  world coordinates still apply but the view and levels start afresh, and
  the status bar says so. Files are recognised by their path, so a copy or
  a moved file starts afresh too. File ▸ Settings ▸ *Memory* turns this off
  (*Remember how files were shown*), shows how many files are remembered
  and has *Forget All*. Up to 1000 files are kept, each for a year after it
  was last shown. Targets from Python and files on a server are not
  remembered.
- **Panels:** docks on the left are tabbed along the edge, and those at
  the bottom (header, ROIs and plugin panels) below the image. Click the
  current tab of a dock area to fold the whole area down to its tabs and
  give the image the room; click any of its tabs (or open one of its
  panels from the View menu) to bring it back. View ▸ Panels folds the
  left, bottom or right area, or *Collapse All Panels* (Ctrl+Shift+F) all
  of them at once; a panel on its own folds to its title bar, which
  unfolds it when clicked. *Reset Panel Layout* puts every panel back in
  its starting place — docked, undone from floating or dragging — and
  keeps the open ones open. The window's size and place and which panels
  are open, and where, are kept between runs (folded areas open
  unfolded).
- **Canvas:** left-drag pans, the wheel zooms about the cursor, double-click
  (or Ctrl+0) fits the image. The status bar shows the pixel under the cursor
  as 0-based indices and 1-based FITS coordinates. The **Navigation** radio
  buttons in the status bar add a *Right-drag zoom* mode: hold the right
  button and drag right/up to zoom in or left/down to zoom out about the
  point where you pressed. **Box zoom** (the *Box zoom* button beside the
  Navigation buttons, View ▸ Box Zoom, or Z) works in either mode: drag a
  box on the image to zoom so it fills the canvas (pixels stay square, so
  the tighter side fits), or click to zoom in 2×; it then turns itself off,
  so dragging pans again. Esc cancels it. Over an image from a server (below), a value
  the full-resolution pixels have not arrived for yet is shown as the
  mean of the block it lies in, e.g. `≈1234.5 (mean of 4×4 pixels; zoom
  in for the pixel's own)`; zoomed in, it is the pixel's own.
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
  tab-separated text), or to delete all. Right-click ▸ *Set Levels from
  ROI* sets the levels from only that ROI's pixels with the *Auto*
  button's method (once: moving the ROI later leaves them; with per-layer
  levels only the layers it covers change). Double-click its name to change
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
  leakage. An area over 64 million pixels (a large mosaic's *Whole image*)
  is refused: the panel then says why in place of the spectrum; pick the
  *Visible area* or an ROI, or show one layer. 2-D results are also targets `fft.magnitude` / `fft.phase` (or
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
  readout layout when the header has no (or wrong) sections. *Enable CCD
  regions* adds them to the region list, where other panels such as
  Overscan use them; to hide them from view but keep them, untick them in
  the Regions panel instead. Give the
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
  Layers placed by an instrument profile take their corner, prescans and
  image area from the profile instead (their corner can't be changed in
  the table; binning still comes from the panel). An HDU shown on its own
  gets its readout from the file's profile too. While every layer shown
  takes its readout from a profile, the panel shows the profile's
  prescans, image area and corner greyed out. Untick *Use the
  instrument profile's readout* to set them by hand; the choice is
  remembered with the file like the other settings.
  The *image area*, *serial prescan*, *serial overscan*, *parallel
  prescan* and *parallel overscan* join the region list like header
  sections (*Show Only*, *Trim Off*), with *DATASEC (CCD)* and *BIASSEC
  (CCD)* equivalents (hidden at first), which the Overscan panel uses
  when the header has no DATASEC or BIASSEC. The settings are remembered
  per file (and, for a split Archon frame, for its taps), so a file opened
  again gets its own geometry back; a file with none gets the last one
  used. With *Remember how files were shown* off, only the last one used
  is kept.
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
  Each split is remembered with the file: with *Split again* ticked (the
  default), a frame split before is split again with the same
  configuration and options the first time it is shown after the file is
  opened, and the panel says so; going back to the raw frame afterwards
  shows it unsplit.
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
  applies to plugin panels such as FFT too. *Colour the stretched
  histogram with the colour map* (on by default) fills the histogram
  beside each colour bar with the colours it maps to. *Memory* is
  described above. Settings are saved between runs.
- **Levels:** drag the yellow lines on the histogram to set the low/high
  levels, or the band between them to move both. *Min/Max* uses the data
  range. *Auto* uses the auto-levels method chosen from its arrow:
  *Percentiles* (0.5–99.5 % by default; 0.1–99.9 to 5–95 %, or
  *Custom…*), *ZScale* (as in ds9 and IRAF, good for sky images with
  bright stars; *ZScale Contrast…* sets its contrast, 0.25 by default,
  larger narrows the levels) or *σ-clipped* (the median ± 3σ after
  clipping outliers, good for bias, dark and flat frames with hot pixels
  or cosmic rays; *σ-Clipped Width…* sets the 3). The method chosen is
  used for every view and whenever levels are set automatically (a new
  file, HDU or plane reset, per-layer levels), and is kept between runs;
  the *Auto* button's tooltip names it. *Box* (or View ▸ Levels from
  Box, B) sets the levels from part of the image: drag a box on it and
  the levels come from the pixels inside, with the Auto method; the tool
  then turns itself off, so dragging pans again (Esc cancels, a click
  does nothing). For a lasting area, right-click an ROI in the ROIs panel
  ▸ *Set Levels from ROI*. Over a server's image, before its full
  resolution has arrived, the status bar says the levels came from the
  overview. The stretch (linear,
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
  reversed; `colormap="grey_r"` from Python, any map's name + `_r`).
  **Your own colour maps:** the same menu's *Load Colour Map…* reads ds9
  (`.sao`, `.lut`), ImageJ (`.lut`, binary or text), GMT (`.cpt`, RGB),
  ParaView (`.json`) files and plain tables of r g b (a) per line
  (`.txt`, `.csv`: 0–1 or 0–255, as Crameri's Scientific colour maps,
  colorcet and maps exported from matplotlib come), applies the map and
  offers to keep it. *Save to My Colour Maps…* keeps the map shown, edits
  included, under a name; *My Colour Maps* lists them, and they work by
  name wherever presets do, from Python too. They are saved as ParaView
  JSON files in a folder (*My Colour Maps ▸ Open Colour Map Folder*; on
  Linux `~/.local/share/FVoyager/FVoyager/colormaps`). Files of any of
  the formats above can also be copied there, and are named by their file
  name (a ParaView file by its own `Name`); files added, edited or removed
  show up straight away. *Export Colour Map…* saves the
  map shown as a ParaView JSON file anywhere, which ParaView opens too.
  Names of presets, and names ending in `_r`, cannot be used. Set
  File ▸ Settings ▸ *Background* to the colour map's low end to have the
  area around the image follow.
- **Stretched histogram:** right of the gradient bar is a histogram of the
  pixel values *after* the levels and stretch, on the same axis as the bar,
  so each bin sits beside the colour those pixels get. Changing the stretch
  or levels updates it (from a pixel sample while dragging the levels, then
  from every pixel when you let go). Each bin is filled with the colour
  those pixels get (File ▸ Settings ▸ Canvas turns that off for a plain
  fill). ▲/▼ give the percentage of pixels clipped above the
  high level or below the low level. The *Stretched histogram* checkbox
  under the stretch selector shows or hides it.
- **Cubes:** a plane slider appears under the canvas; levels are kept when
  changing plane.
- **Header:** View ▸ Header (Ctrl+H).
- **Servers** (data on another computer): run `fvoyager-server` on the
  computer where the data is, e.g. in `tmux` or with `nohup`:
  `fvoyager-server --name lab --root /data` (`--root` may be given more
  than once; the default is your home folder). In the viewer, File ▸
  Connect to Server… takes a *Host* as `ssh` knows it (`user@host`, or a
  Host from `~/.ssh/config`, jump hosts included; key or agent login is
  needed), *Find Servers* lists what runs there, and *Connect* opens the
  **Servers** panel (View ▸ Servers). It lists the server's targets and
  the files under its roots: double-click a target to show it, a file to
  open it there (or one HDU of it). Only the tiles you look at are sent,
  at the resolution shown. Scripts on that computer use `fv.connect()` as
  with a local viewer, and their targets appear in the panel. Trims, flips
  and world coordinates of a server's target are kept in step both ways:
  set them from a script there or in the viewer. If the connection drops
  (sleep, a network change), the panel shows *(reconnecting…)* and the
  viewer reconnects by itself, also to a server that was restarted with
  the same name; images that did not change stay drawn. Several servers
  can be connected at once.

### Writing an instrument profile

A profile is a TOML file, one per instrument or mode, in your profile
folder (View ▸ Profile ▸ *Open Profile Folder*). The shipped
`profiles/deimos-dtu.toml` is a complete example. Every section but the
first lines is optional.

Wherever a profile matches text, it uses **globs**: `*` matches any run
of characters, `?` one character, and case is ignored. There are no
regular expressions.

```toml
version = 1                      # required
id = "deimos-dtu"                # default: the file's name; yours replace shipped ones with the same id
name = "DEIMOS DTU (science CCD)"
description = "One science CCD per file"
```

**`[match]`: which files it is for.** Every condition given must hold;
the best-scoring profile is chosen automatically (View ▸ Profile can
override it). Without `[match]` a profile is only chosen by hand.

```toml
[match]
header = { INSTR = "DEIMOS_DTU", FPTYPE = "SCI" }   # glob, number or true/false; any header may hold it
file = "DTU_DT-*.fits"           # glob on the file name
hdus = [2, 16]                   # number of image HDUs, or [lowest, highest]
size = [1094, 4124]              # every image HDU's width and height
```

**`[detector_types.<name>]`: a detector design,** written once and used
by each detector of that design. Types can also live in their own files,
`detectors/<name>.toml` in a profile folder, and be shared by profiles.

```toml
[detector_types.deimos-sci]
size = [2048, 4104]              # imaging pixels (no prescan or overscan)
pitch_um = 15

[detector_types.deimos-sci.outputs]   # one HDU per output; leave out for one HDU per detector
F = { corner = "bottom-left",  columns = [0, 1023],    serial_prescan = 50 }
E = { corner = "bottom-right", columns = [1024, 2047], serial_prescan = 50 }
```

An output's `corner` is where its amplifier is, in the detector's own
frame; `columns` and `rows` (default: all) are the imaging pixels it
reads; `serial_prescan` and `parallel_prescan` (default 0) come before
them in its HDU. Whatever is left of the HDU is overscan.

**`[layout]`: which HDU is which, and where each detector goes.**

```toml
[layout]
detector = "{DTU_POS}"           # names the detector, from a header keyword
output = "{EXTNAME:AMP*}"        # names the output: the part of EXTNAME that * matches
exclude = ["ARCHON_RAW"]         # EXTNAME globs of HDUs that are not detector outputs
columns_reversed = "TAPLR"       # the HDU stores its lines backwards (prescan last)
rows_reversed = { keyword = "TOP_UP", is = false }   # ... or its rows backwards
pitch_um = 15                    # one frame pixel (default: the types' pitch)

[layout.detectors]               # lower-left corner in mm, and quarter turns anticlockwise
1 = { type = "deimos-sci", x_mm = -63.82, y_mm = 0.24, turns = 2 }
5 = { type = "deimos-sci", x_mm = 33.11, y_mm = -61.8, turns = 0 }
```

- **Templates** (`detector`, `output`, `key`) are text with
  placeholders: `{KEYWORD}` is a header keyword's value (the HDU's own
  header first, then the file's primary header), and `{KEYWORD:GLOB}` is
  the part of it the glob's `*` matches. `key = "{EXTNAME:CCD*_AMP*}"`
  names both the detector and the output at once, from two parts. A
  detector is found by its name in `[layout.detectors]`, or by number
  (`05` is `5`).
- **`columns_reversed` / `rows_reversed`** say an HDU is stored against
  readout order: `true`, `false`, a header keyword holding T or F, or
  `{ keyword, is, default }` (reversed when the keyword equals `is`;
  `default` when it is missing). They can also be given per output.
- If any HDU (not excluded) can't be named, or doesn't hold its output's
  pixels, the profile doesn't apply and the DETSEC or grid layout is
  used instead; the status bar says so.

**`[world]`: coordinates.** A profile that places detectors gives
focal-plane coordinates in mm.

```toml
[world]
names = ["x", "y"]               # axis names
unit = "mm"                      # or "um"
use_header = false               # ignore the header's WCS
```

**`[group]`: which files belong together** (File ▸ *Open Whole
Exposure*). The open file's folder is searched for the other files of its
exposure: files whose names match `files` (a glob; default: any FITS
file) and whose primary headers agree with the open file's on every
keyword in `same`. Only the matching files' primary headers are read.

```toml
[group]
files = "DTU_DT-SCI_*.fits"
same = ["SEQNUM"]
```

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
dark.set_display(auto_levels="zscale")       # or "sigma" (sigma=3), "minmax",
dark.set_display(auto_levels="percentile", percent=(1, 99))   # contrast= for zscale
dark.set_display(auto_levels="zscale", levels_roi="roi1")      # from that ROI's pixels
v.colormaps()                              # the names colormap= takes: presets, then your own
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
