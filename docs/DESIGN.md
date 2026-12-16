# FVoyager — Design

FVoyager is a C++ image viewer for scientific (primarily astronomical) data. It
opens FITS and HDF5 files, receives images from live coding environments
(Jupyter, the embedded Python console) over a language-neutral API, displays
multi-detector mosaics on a single canvas, and runs processing defined as
editable node graphs.

Status: milestones 1–4 written (milestone 4 except CURVE), plus the start of
the plugin SDK (milestone 9); milestone 5 (multi-file mosaics) is next. Open
items are listed at the end.

## 1. Goals and constraints

| Area | Decision |
|---|---|
| Platforms | Linux and Windows |
| GUI | Qt 6 + Qwt 6.x; colorbar/histogram UX modelled on pyqtgraph's `ImageView` |
| Image processing | DIPlib (`dip::Image` is the in-memory representation) |
| File formats | FITS (CFITSIO), HDF5 (HDF5 C/C++ API) |
| Remote API | ZeroMQ transport, Protobuf message schema — language neutral; Python client first |
| Python | Embedded CPython console (pybind11 + PyDIP), bundled interpreter by default, user environment optional |
| Window model | One main window, multiple frames; each frame is a canvas holding multiple image layers (mosaics) |
| Extensibility | C++ plugins for UI panels, canvas tools, processors, mosaic layouts |
| Processing | Directed acyclic node graphs, editable in a node-editor GUI, also usable from Python |
| Target scale | ZTF focal plane: 16 CCDs × ~6144×6160 px (~600 Mpix) |
| WCS | Not in scope for now |
| Build | CMake; Conan 2 on Windows (including Qt); distro packages on Linux where possible; DIPlib via FetchContent |

## 2. Architecture overview

```
 ┌──────────────────────────── fvoyager (app) ─────────────────────────────┐
 │  MainWindow · frame tabs/grid · docks · menus · plugin loading           │
 └───────────────┬──────────────────────────────────────────────────────────┘
                 │
 ┌───────────── fvui (Qt Widgets / Qwt) ─────────────────────────────────────┐
 │  CanvasView (QwtPlot)   HistogramLUTWidget   GradientEditor   Timeline    │
 │  PythonConsole          NodeEditor           Property panels (auto-UI)   │
 └───────────────┬──────────────────────────────────────────────────────────┘
                 │
 ┌───────────── fvcore (no widget dependency; QtCore only) ─────────────────┐
 │  ImageDocument · Frame · Layer · Levels/ColorMap · Tile pyramid renderer │
 │  I/O (FITS, HDF5, layout files) · Processing graph + executor            │
 │  API server (ZeroMQ + Protobuf) · Plugin host · Python bridge (pybind11) │
 └──────────────────────────────────────────────────────────────────────────┘
        ▲ plugins (shared libs, QPluginLoader)      ▲ python/fvoyager client
```

`fvcore` has no dependency on Qt Widgets so that graph execution, I/O and the
API server can run headless (tests, batch processing, a future server mode).

## 3. Data model

### ImageDocument
- `dip::Image` holding the native pixel type (uint16, int16, int32, float32,
  float64, complex). No conversion to float on load.
- Validity: NaN/Inf (float images) and an optional blank value (FITS BLANK
  after BSCALE/BZERO; later HDF5 fill values) mark "no data"; display and
  statistics ignore them. A separate mask image can be added if per-pixel
  masks (e.g. bad-pixel maps) are needed.
- Complex images are displayed as their modulus (`displayImage()`).
- Metadata store: ordered key/value/comment records (FITS cards, HDF5
  attributes, API-supplied metadata), typed accessors.
- Provenance: file path + HDU/dataset path, or remote channel name, or
  producing graph node — used for reload/refresh.
- Version counter, incremented on every data change (drives re-rendering and
  graph cache invalidation).

### Files
- `io::ImageFile` is what the window opens: a path, a list of entries
  (`FitsHduInfo`: FITS HDUs, or the arrays of other formats) and
  `readHeader` / `readImage` per entry. The HDU list, mosaics
  (`mosaicHdus`, `loadFitsMosaic`) and the remote API's view of the open
  file use only this interface.
- `io::openImageFile` picks the reader from the file's magic bytes, not
  its extension: `NpyFile` for NumPy `.npy`, `Hdf5File` for the HDF5
  signature (at 0 or after a user block, so MATLAB v7.3 MAT-files too),
  else `FitsFile` (CFITSIO also handles gzip-compressed FITS, so it is the
  fallback). Older MAT-files are recognised by their text header and
  refused with a hint to re-save with `-v7.3`.
- `NpyFile` parses the `.npy` header itself (versions 1–3) and decodes
  the data with the remote API's `ArrayCodec`, so dtype handling, byte
  swapping, Fortran order and orientation are shared with `fv.show()`;
  aligned native-order C arrays are read without a copy. xtensor's
  `xnpy` was considered and not used: it needs the element type at
  compile time, so the header would have to be parsed anyway, and it would
  add a dependency for what ArrayCodec already does. `.npz` (a zip of
  `.npy` files, one entry per array) is a natural next reader.
- `Hdf5File` (HDF5 C API) lists every dataset reachable by hard links as an
  entry named by its path; numeric datasets are images (any integer or
  float size, converted to native by HDF5, so float16 reads as float32),
  h5py/MATLAB complex compounds ({r, i} / {real, imag}) are complex and
  h5py's bool enum is binary. Other datasets are `FitsHduKind::Other`
  entries whose `kindName` says what they are. Orientation follows
  `.npy`: the last (fastest) dimension is x, row 0 at the bottom.
  `readHeader` gives type, shape, layout, chunks and filters, then the
  attributes; a numeric `_FillValue` (netCDF/CF) becomes the blank value
  (HDF5's own fill value is not used: h5py's default of 0 would blank
  real zeros).
- MATLAB v7.3: `MATLAB_class` decides what is an image (numeric and
  `logical`, the latter binary); `char`, `cell`, objects, `MATLAB_empty`
  and sparse groups are listed without image; struct groups are walked,
  so fields appear as `/s/field`; `#refs#` and `#subsystem#` are hidden.
  MATLAB writes dimensions reversed (column-major), so variables are
  transposed and flipped to show as `imagesc(A)` does: columns along x,
  row 1 at the top.
- The dataset list is flat for now; the planned dataset tree dock (§5)
  can be built on the same entries (their paths give the hierarchy).

### Tables
- `fv::TableReader` (`fv/core/Table.h`, no Qt) reads a table column by
  column, a range of rows at a time (`read(column, first, count)` →
  `ColumnBlock`: typed values, per-row offsets, null flags), so a viewer
  pages through catalogues of millions of rows without loading them.
  Values are held as int64, uint64, double, complex<double> or strings;
  cells may be arrays (`cellShape`, fastest first as FITS TDIM) or
  variable-length. `formatCell` and `columnAsDoubles` are shared by the
  Table plugin and Python.
- Entries that are tables have `tableRows`/`tableColumns` set
  (`isTable()`), listed with their size in the HDU list and no longer
  greyed out; `ImageFile::openTable(entry)` opens one. Readers outlive the
  `ImageFile`: FITS readers open their own CFITSIO handle; HDF5 readers
  share the file's handle (refcounted), not a second `H5Fopen` — HDF5
  shares an open dataset's state between handles of one file, so closing
  the handle that opened it first left variable-length reads through the
  other pointing at a closed file (a crash, covered by `core.table`).
- FITS (`io/FitsTable.cpp`): ASCII and binary tables, all TFORM types —
  logical, bit (X), signed/unsigned integers (TZERO conventions stay
  integer, other TSCAL/TZERO become float), float, complex, strings and
  string arrays (`rAw`), TDIM cells, variable-length P/Q arrays; TNULL
  marks nulls; TUNIT, TDISP, TCOMM are kept. Rows are numbered from 1 in
  the viewer, as in fv and CFITSIO (`firstRowNumber()`).
- HDF5: compound datasets of any rank (flattened to rows in C order) —
  h5py structured arrays, PyTables/pandas `table` format, astropy tables;
  members are columns, nested compounds flattened as `outer.inner`, array
  members are array cells, bool enums are bools, other enums show their
  names, {r, i} compounds are complex. 1-D string datasets are one-column
  tables. A one-member memory compound per column makes HDF5 read just
  that member. Rows numbered from 0. MATLAB files have no tables.
- Opening a file without images but with tables (a catalogue) no longer
  fails: the canvas stays empty, the first table is selected, and plugins
  get it through `PluginHost::entrySelected`.

### Frame and Layer
- A **Frame** is one canvas with its own coordinate system (e.g. focal-plane
  mm or reference pixels), view state, and one shared Levels + ColorMap.
- A **Layer** references an ImageDocument plus:
  - placement transform: offset, rotation, flip, pixel scale (affine);
  - visibility, z-order, opacity;
  - optional per-layer Levels override (for detectors with very different
    response).
- N-D images: a layer displays a 2-D slice; extra axes are driven by the
  timeline/slice controls.
- Cursor picking: frame coordinates → topmost visible layer → detector pixel
  coordinates → value. Cut lines and ROIs may cross layers.

### Mosaics: many files × many HDUs
Mosaics routinely span several files, each with several HDUs (DEIMOS
upgrade: 8 detectors × 2 outputs; LSST: 16 amplifier HDUs per CCD file,
9 CCDs per raft; ZTF raw: 16 files × 4 quadrants). The tool serves many
instruments, so **nothing instrument-specific lives in fvcore/fvui**.

**Layer sources.** A layer refers to its data by a `SourceRef`
(`{path, hdu}` for files; later `{channel}` for remote images or a graph
node), never by an open file. A shared `FitsFileCache` keeps a bounded
number of files open (LRU). Pixels are loaded on demand (later: background
threads feeding the tile pyramid), so a mosaic appears progressively.

**Assembling a mosaic** is two generic steps, each behind an interface in
fvcore with only instrument-neutral implementations there:

1. *Grouping* (`IExposureGrouper`): which (file, HDU) sources form one
   exposure. Built in: the user's explicit selection; all image HDUs of
   one file; files sharing a header keyword value (configurable keyword,
   e.g. EXPID/FRAMENO/OBSID); files matching a filename pattern with a
   capture group for the exposure id.
2. *Placement* (`ILayoutProvider`): a transform per source into frame
   coordinates (offset, flips, 90° rotations, scale; affine underneath).
   Built in: **DETSEC** (IRAF/NOAO convention: DETSEC vs. the data section
   gives offset and flips; covers a single LSST CCD, and any instrument whose
   DETSEC is already in mosaic coordinates) and a **grid** fallback (tiles
   in selection order, so anything can be viewed side by side).

**Instrument support** plugs in from outside the core, in two tiers:
- *Layout descriptions* (data, no code): JSON files in a layouts directory
  (shipped ones under `layouts/`, user ones in the config directory). Each
  names a grouping rule and placement rules keyed on header keywords, e.g.
  "CCD from CCDSLOT → offset table; amplifier within CCD from DETSEC".
  Most instruments should need only this.
- *Instrument plugins* (code, `ILayoutProvider`/`IExposureGrouper` in a
  shared library under `plugins/instruments/<name>/`) for anything a
  description cannot express. Until the plugin loader (milestone 9) exists
  they are separate static libraries registered by the app at start-up,
  so moving them to real plugins later changes no code in them.

Providers are tried in order of specificity: matching instrument layout →
DETSEC → grid. The chosen layout is shown in the Layers dock and can be
switched by the user.

**Opening.**
- *Simple mode* (File ▸ Open, today's behaviour): one HDU at a time, HDU
  list, header panel of that HDU. Stays the default for single images.
- *Mosaic mode* (File ▸ Open Mosaic…, multi-file selection, or "Show all
  HDUs as mosaic" from simple mode): grouping + placement as above, one
  frame with many layers. A mosaic definition (sources + transforms) can be
  saved as JSON and reopened; the remote API will create the same thing.
- From mosaic mode, double-clicking a layer opens that HDU in simple mode.

**Mosaic UI.**
- Layers dock: tree of file → HDU with visibility checkboxes and the layout
  in use.
- Header panel: header of the layer under the cursor or selected in the
  Layers dock.
- Cursor readout: file, HDU, pixel within that HDU (0-based and FITS) and
  value, via frame → topmost visible layer → layer pixel.
- Regions: per-layer header regions (DATASEC, BIASSEC, …) drawn in frame
  coordinates through the layer transform (`Region` gains a layer id).
- Levels: shared across the frame by default (computed from a sample of
  all layers); optional per-layer auto levels.
- No overscan/bias correction at display time: the Overscan plugin (§7)
  makes a corrected copy as a target; a processing-graph node later.

## 4. Rendering

Pipeline per layer: 2-D slice → levels (min/max, percentile, z-scale, manual)
→ stretch (linear, log, sqrt, asinh) → colour map LUT → ARGB tiles.

- **Tile pyramid:** each layer builds a multi-resolution pyramid of tiles in
  background threads. Redraw renders only visible tiles at the level matching
  the current zoom, so cost scales with screen size, not data size. Full-res
  RGBA for a ZTF mosaic would be ~2.4 GB; this is never materialised.
- Rendered tiles are cached (LRU with a memory budget) and invalidated by
  level/colormap/data changes.
- `dip::ImageDisplay` and `dip::ApplyColorMap` are used where they fit
  (slicing, complex-to-real modes, range computation); custom stretches are
  added on top.
- Drawing: a custom `QwtPlotItem` (`ImageLayerItem`) draws cached tiles with
  the layer transform (nearest-neighbour when zoomed in). `QwtPlotSpectrogram`
  is **not** used — its per-pixel `QwtRasterData::value()` model does not scale
  to this data size.
- Qwt provides axes (optional, on by default for mosaics), zoomer, panner,
  picker and overlay items.
- Histograms/auto-levels use a coarse pyramid level for interactivity; exact
  statistics on demand.
- Live streams: if frames arrive faster than they can be rendered,
  intermediate frames are dropped (latest wins).

## 5. UI

One main window with multiple frames (tabs and/or a grid), with linked
zoom/pan and blink between frames.

### pyqtgraph-style image view
Modelled on `pg.ImageView` / `pg.show()`:
- **HistogramLUTWidget** on the right: vertical histogram (log count axis),
  draggable level region with end handles, auto-level button.
- **GradientEditor** next to it: vertical gradient bar with draggable colour
  stops; click to add, double-click to edit colour, right-click for presets
  (viridis, inferno, magma, plasma, thermal, grey, …). Custom `QWidget`.
  Its vertical axis is the colour-map coordinate t ∈ [0, 1], i.e. *after*
  the stretch, so the bar itself does not change with the stretch.
- **Stretched histogram** (beyond pyqtgraph, which has no stretch): drawn
  right of the gradient stops on the same t axis — the histogram of
  t = stretch((v − low)/(high − low)) for pixels inside the levels, from a
  ≤250k-pixel sample (`fv::computeStretchedHistogram`), with the fractions
  clipped below/above the levels shown as ▼/▲ percentages rather than as
  end-bin spikes. Shows where pixels land on the colour map and what the
  stretch does.
- **Regions** (overlays): `fv::Region` (fvcore, no GUI types) is a shape in
  image data coordinates (pixel centres at integers) with name, source,
  description, style and visibility. Rectangles only for now; polygons,
  circles, lines (cut lines) and points later. Sources: FITS header sections
  (`fv::io::headerSectionRegions`: every parsable `*SEC` keyword; DATASEC,
  BIASSEC, TRIMSEC on by default, DETSEC/CCDSEC/AMPSEC off and dashed since
  they are in other frames). Later: interactive ROIs (whose shapes are
  Regions plus handles and statistics), the remote API and region files
  (ds9 .reg). Drawn by `RegionOverlayItem` above the image layer; listed in
  the Regions dock (`RegionList`), which remembers visibility by name across
  HDUs. DETSEC also drives mosaic placement (milestone 3).
- **Planned: data-space colour strip.** A thin strip along the value axis
  of the data histogram showing colour(v) = colormap(stretch(norm(v))), so
  the data histogram also shows the effective mapping including the stretch
  (with a non-linear stretch the gradient bar and the data histogram's level
  range no longer correspond linearly). Complements the stretched histogram;
  not yet implemented.
- **Timeline** at the bottom for N-D data: plot of the slice axis with a
  draggable position marker.
- **ROI** and **Menu** buttons, ROI profile plot below the image.
- Difference from pyqtgraph: optional physical axes on the canvas.

### Docks
Header / attribute viewer, HDF5 dataset tree, layer list, pixel table, Python
console, node editor, plugin panels.

## 6. Processing as node graphs

### Model (fvcore, no GUI dependency)
- A **Graph** is a DAG of **Nodes** connected via typed **Ports**.
- Port types: `Image`, `Mask`, `Scalar`, `Table`, `Region` (ROI/line),
  `ImageList` (for mosaics).
- Node kinds:
  - **Source**: file, frame layer, remote channel, constant.
  - **Processor**: wraps an `IProcessor` (DIPlib operations, plugin
    processors, Python functions).
  - **Sink**: display to frame/layer, export to file, publish over the API.
  - **Map**: applies a sub-graph to each element of an `ImageList`
    (e.g. bias-subtract all 16 CCDs in parallel).
- Parameters are described by a schema (name, type, range, default, docs).
  The same schema drives the node property panel, plugin auto-UI, the API and
  Python keyword arguments.
- Serialisation: JSON (`.fvgraph`), versioned.

### Execution
- Pull-based, topological; independent branches run in parallel on a thread
  pool.
- Per-node output cache keyed by (node parameters, input versions); only the
  dirty downstream part re-runs after a change.
- Cache memory budget with eviction; nodes can be pinned.
- Live mode: a source change (e.g. new frame on a remote channel) re-runs the
  affected sub-graph automatically.
- Python nodes acquire the GIL and run on the Python worker thread.

### Editor (fvui)
- Node editor widget based on **QtNodes** (paceholder/nodeeditor, BSD-3,
  Qt 6 support) unless it proves limiting, in which case a custom
  `QGraphicsScene` editor.
- Inline thumbnails on image ports, per-node run time and status, property
  panel from the parameter schema.
- Graphs can be built, edited and executed from Python as well
  (`fv.graph(...)`), and from the remote API.

## 7. Plugins

`fvcore` + `fvui` are shared libraries shipped with headers (the plugin
SDK). Plugins are shared libraries (CMake `MODULE`) loaded at start-up with
`QPluginLoader`.

- **One interface**, `fv::ui::Plugin` (`fv/ui/plugin/Plugin.h`, IID
  `org.fvoyager.Plugin/1`): `initialize(PluginHost&)` and `shutdown()`. A
  plugin registers whatever it provides through the host instead of
  implementing one interface per kind; processors, layout providers and
  image sources will become further `PluginHost::add…` calls.
- **Metadata** (the JSON file named in `Q_PLUGIN_METADATA`): `id`, `name`,
  `version`, `description`, `apiVersion`. The loader reads it without
  loading the code and refuses a wrong IID, an `apiVersion` other than
  `fv::ui::kPluginApiVersion` (1), a missing or duplicate id. Failures are
  logged and listed in Help ▸ Plugins…; `fvoyager --list-plugins` prints
  them (exit 1 if any failed).
- **Search path:** `$FV_PLUGIN_PATH` (':'-separated; ';' on Windows), then
  relative to the executable: `../lib/fvoyager/plugins` (build tree and
  installs; `../lib64/…` too), `plugins` on Windows. The first plugin with
  a given id wins. Libraries are never unloaded.
- **PluginHost** (`fv/ui/plugin/PluginHost.h`): what is shown (frame,
  plane, visible rectangle, ROIs, a display name) with signals
  (`dataChanged`, `displayChanged`, `viewChanged`, `roisChanged`,
  `cursorMoved`), and places to add things: `addDock` (listed in View,
  tabbed with the ROIs dock at the bottom), `addToolAction` (Tools menu and
  toolbar), `addCanvasTool`, `addRemoteMethod`. The open file and the
  entry picked in its HDU list: `file()` (an `io::ImageFile`, also while a
  remote target is shown), `selectedEntry()`, with `fileChanged` and
  `entrySelected(entry)` (emitted for every pick, images and tables).
- **Targets from plugins:** `showTarget(ShowCommand)`, `setTargetDisplay`,
  `displayTarget`, `closeTarget`, `hasTarget` go through the same target
  store as the remote API, so a plugin's output gets the viewer's levels,
  stretch, colour-map and ROI tools and is readable from Python.
  `ShowCommand::display = false` adds or updates a target without putting
  it on screen (the FFT plugin keeps `fft.*` current this way and only
  shows one when asked).
- **Data series:** a plugin publishes 1-D data (`DataSeries`: title, axis
  labels, equally spaced x, y) with `addSeries(id, title, fetch)` — fetched
  lazily — and `notifySeriesChanged(id)`; others list them (`seriesList`,
  `seriesListChanged`), read them (`series(id)`) and follow them
  (`seriesChanged`). `requestSeries(id)` asks whichever plugin handles
  `seriesRequested` (the FFT plugin) to act on one, returning false if none
  does. The cut-line plugin publishes `cutline:<name>`, the histogram
  plugin `histogram`.
- **Canvas tools** (`fv::ui::CanvasTool`): mouse/key handlers and an overlay
  `draw` in frame coordinates. At most one tool is *active* (it gets
  presses on empty canvas; activating it ends the ROI tool and vice versa).
  Press order: the active tool, then Shift+drag ROI drawing, then the other
  tools (so existing cut lines stay editable), then ROI editing and panning.
  Esc cancels a tool's drag; the wheel is blocked during one.
- **Remote methods:** `call_plugin {plugin, method, params_json}` →
  `PluginReply {result_json, arrays}` (named arrays, as `get_data`);
  plugin `""` method `list` lists plugins and their methods. Without a
  handler (test server, headless) the request is `UNSUPPORTED`.
- **Plot navigation:** `fv::ui::PlotNavigator` gives any QwtPlot the
  levels histogram's mouse handling (right-drag zoom about the press point,
  per axis; left-drag scroll; right-click menu with Reset Zoom; double-click
  reset), working through the scale maps so log axes zoom evenly. A
  rubber-band mode (box zoom with a Zoom Back history, right-drag scroll)
  is chosen from the same menu; the mode is global and saved
  (`plots/navigation` in QSettings).
- **Bundled plugins** (`plugins/`, `fv_add_plugin()` in
  `cmake/FVPlugins.cmake`, `FV_BUILD_PLUGINS`): *cutline*, *histogram*,
  *fft* and *table*, written against the SDK only. Measurements live in fvcore
  (`fv/core/Analysis.h`: `frameValues`, `valueHistogram`, `autoBinCount`,
  `lineProfile`; `fv/core/Fourier.h`: `frameRaster` resamples a frame or an
  area of it onto the frame pixel grid, `fft2D`/`fft1D` wrap DIPlib's FFT
  with mean subtraction, windows and a centred zero frequency) so the
  remote API and later processors can share them.
- **Table plugin** (`plugins/table`, T): picking a table in the HDU list
  shows it in the Table dock (raised automatically). A `QTableView` over
  `TableModel`, which reads 256-row blocks per column on demand and keeps
  up to 2048 of them (LRU), so only what is on screen is read; Qt's int
  row index limits the view to 2^31 − 1 rows (said in the title). Column
  headers show name and unit, tooltips type, shape, TNULL and TFORM/TDISP;
  array cells show their first elements, the tooltip more; nulls are
  greyed. Column filter by name words, Go to row, Copy (selection as TSV
  with full round-trip precision), Export… (CSV of the columns shown, in
  their order, streamed with progress). The current cell's column, if
  numeric, is the `table` data series (FFT of Column). Python:
  `call_plugin("table", "get"|"info"|"show")` → `Viewer.table(columns,
  start, stop, entry)`, `table_info`, `show_table`; numeric columns come as
  arrays (rows × cell), with `mask/<name>` arrays where there are nulls
  (numpy masked arrays), strings and variable-length cells as JSON.
- **SpaceNavigator plugin** (`plugins/spacenav`): a `Source` (motion /
  button signals in spacenavd's axis convention) feeds the panel. Unix:
  `Connection` reads
  spacenavd's protocol v0 from its Unix socket with a plain POSIX socket
  and `QSocketNotifier` (no libspnav, X11 or QtNetwork; events are eight
  native ints: type 0 motion x y z rx ry rz period, 1/2 button press /
  release). Retries every 2 s while the daemon is away. Motion is rate
  control: the latest deflection, past a dead zone and through a
  |n|^1.5 curve, moves the view rect of the `CanvasView` under the pointer
  (else the main one) on a 60 Hz timer that runs only while the cap is
  deflected — pan in view widths per second, zoom exponentially about the
  centre. Ignored while another application is active (spacenavd sends to
  every client). Windows: `RawInputSource` registers for raw input
  (usage page 1, usage 8 multi-axis controller, foreground only, with
  device-change notifications) and parses 3Dconnexion's HID reports in
  `HidReports.cpp` (Qt-free, unit-tested on every platform): report 1
  translation (or all six axes in a 13-byte report), 2 rotation, 3 the
  button mask, as little-endian int16 swizzled to x, −z, y. The settings'
  `enabled` is the "read the device directly" toggle (unregisters with
  `RIDEV_REMOVE`). 3DxWare also sees the device; it is detected by
  process name (`3Dx*.exe`) and the panel explains how to turn its
  per-application FVoyager profile off — its `.xml` cfg files are not
  written, since the driver moves profiles it did not create to `BAK`.
  The axis swizzle is from published report layouts and untested on real
  hardware. Settings in QSettings `spacenav/*`; `spacenav.get` /
  `spacenav.set` remote methods (`backend` is `spacenavd` or `rawinput`).
- **Trimming by regions** (not a plugin; `fv/core/Trim.h`): Regions ▸
  *Show Only* / *Trim Off* set the layers' crops — the same mechanism a
  DETSEC mosaic uses to hide overscan — so pixels stay in the data.
  `applyTrims` runs a list of steps (`Trim{mode, region name}`) from the
  layers' crops as shown before trimming: Show Only crops a layer to the
  bounding box of the named regions on it; Trim Off cuts the region off the
  edge it touches, keeping the larger part (`trimOff`; impossible inside
  the image). Header regions of a mosaic carry their `Region::layer`, so
  each layer is trimmed by its own section, not a neighbour's section that
  overlaps its hidden pixels; frame-wide regions (ROIs) are clipped to what
  each layer showed. MainWindow keeps the steps for the session, re-applies
  them whenever regions are refreshed (new HDU, mosaic, target, ROI moved),
  and remembers the untrimmed crops per document so re-trimming starts from
  them. Not yet in the remote API.
- **Overscan plugin** (`plugins/overscan`, O): the algorithms are in
  fvcore (`fv/core/Overscan.h`: `fitOverscan` gives an `OverscanModel` —
  the per-line median/mean of the overscan after skipping `skip` lines
  next to the data, then a constant, the per-line values (gaps
  interpolated, the nearest end beyond the overscan) or a least-squares
  Chebyshev fit (Householder QR, iterative rejection at `clipSigma` ×
  1.4826 MAD); `subtractOverscan` returns float32 for ≤16-bit and float32
  input, float64 otherwise). The plugin works per layer of the frame shown
  (a mosaic's amplifiers each use their own BIASSEC and DATASEC; an ROI is
  mapped into each layer's pixels through its placement) and keeps a copy
  of its input frame and ROIs, so showing its own target
  `overscan.corrected` (same placements and crops, layout "explicit") does
  not feed back. Its overscan profile is the `overscan:profile` series.
  Python: `call_plugin("overscan", "get"|"show")` → `Viewer.overscan`,
  `show_overscan`; arrays `corrected/<i>`, `model/<i>`, `lines/<i>`,
  `measured/<i>`, `rejected/<i>` per layer.
- On Windows plugins must be built with the same compiler, Qt and DIPlib as
  the application. The SDK is not yet exported as a CMake package for
  out-of-tree plugins (see §12).

## 8. Remote API

The language-neutral way for Python (and later other languages) to send
images to viewers and get results back. Built in milestone 4.

### Sockets and message flow
Each viewer binds three ZeroMQ sockets:

| Socket | Pattern | Use |
|---|---|---|
| command | `ROUTER` (client: `DEALER`) | request/reply: show, set levels, list frames, get regions, get data, run processors, … |
| data | `PULL` (client: `PUSH`) | one-way image streaming (camera feeds, live processing); **latest wins** per target: if frames arrive faster than they are shown, older ones are dropped |
| events | `PUB` (client: `SUB`) | notifications: frame/layer added or changed, regions/ROIs changed, cursor (throttled), processor results ready |

- **Schema:** Protobuf (`proto/fvoyager/v1/*.proto`) defines every message
  header — the language-neutral contract. A `Hello` handshake exchanges
  protocol versions; unknown fields are ignored (proto3), so minor
  additions do not break old clients.
- **Arrays** travel as multipart messages `[header][buffer]…`: the header
  gives dtype, shape, strides, byte order, metadata and target; buffers are
  raw bytes, never Protobuf-encoded, and are sent zero-copy on both sides
  where possible. Several arrays (e.g. a mosaic's layers) go in one message
  with one buffer each.
- **Both directions:** the same array encoding is used for replies, so
  Python can read back layer data, ROI contents and processor outputs.
  Regions and ROIs come back as structured messages (shape, bounds
  in frame and layer coordinates, name, source, style).
- **Threading in the app:** a server thread owns the sockets and decodes
  messages, building `dip::Image`s off the GUI thread; commands are then
  applied on the GUI thread via queued calls; replies go back through the
  server thread. The UI never blocks on the network.

### Targets
- `show(arr, name="dark")` targets a named frame: it is created on first
  use and updated in place afterwards, keeping view state, levels and colour
  map (latest-wins for streams). A named frame with several layers is a
  mosaic: arrays are placed by an explicit transform per layer or by the
  grid/DETSEC layouts (FITS-like headers can be sent as metadata).
- Until multiple frames per window exist, a named target maps to the
  window's frame (simple mode for one array, mosaic for several);
  the API already carries frame and layer names so clients do not change.

### Viewers, discovery and remote hosts
- **One viewer per machine** is the usual case; **several viewers** are
  supported: each gets a name (default `fvoyager`, then `fvoyager-2`, …,
  or set with `--name`) and its own ports (ephemeral by default, or fixed
  with `--port`).
- **Connection files**, like Jupyter's: on start a viewer writes
  `<runtime dir>/viewer-<name>.json` (ports, host, protocol version, pid,
  auth key) readable only by the user, and removes it on exit. Runtime dir:
  `$XDG_RUNTIME_DIR/fvoyager` on Linux, `%LOCALAPPDATA%\FVoyager\runtime`
  on Windows, `$FVOYAGER_RUNTIME_DIR` if set.
  `fv.connect()` picks the only viewer, or the named one, or the most
  recently started; stale files (dead pid) are ignored and cleaned up.
- **Local** viewers bind `tcp://127.0.0.1` only (ZeroMQ `ipc://` is not
  reliable on Windows).
- **Remote hosts** (viewer on a desktop, kernel on a cluster or vice versa)
  — two supported ways:
  1. *SSH tunnel* (default, nothing exposed): `fv.connect(ssh="user@host")`
     reads the remote connection file over SSH and forwards the ports.
  2. *Direct, encrypted:* the viewer started with `--listen 0.0.0.0` (or a
     given interface) uses ZeroMQ **CURVE** (encryption + public-key
     authentication). Its public key goes in the connection file; clients
     authorise with keys listed in `~/.config/FVoyager/authorized_keys`.
     Unauthenticated non-local binding is refused.
- Every request carries the connection's auth key even on localhost, so
  another user on a shared machine cannot drive your viewer.

### Exposed operations (grouped)
- Session: hello, list viewers' frames/layers, close.
- Data: show/update arrays (command or stream), get layer data (current
  plane or whole cube), set metadata.
- Display: levels (manual/auto mode), stretch, colour map, view (centre,
  zoom, fit, plane; read back with the visible area), navigation.
- Regions/ROIs: list, get (ROIs with cut-outs and statistics), add/update/remove from
  Python (e.g. draw a box computed in a notebook), events on change.
- Processing (later milestones): run a processor on a layer or ROI, run a
  graph; results returned as arrays or shown as new layers.
- Shared memory for same-host transfers stays deferred (localhost TCP
  ≈ 1–2 s for a full ZTF mosaic is acceptable).

## 9. Python

### Client package `fvoyager` (pip-installable)
One API with two backends:

```python
import fvoyager as fv
f = fv.frame("fp")
f.show(arr, layer="ccd07", transform=...)
img = f.layers["ccd07"].data       # numpy array
img -= bias
f.layers["ccd07"].refresh()
fv.run("median", layer="ccd07", size=5)
```

- **In-process backend** (embedded console): zero-copy numpy views of
  `dip::Image` buffers; `with layer.edit():` auto-refreshes on exit.
- **ZeroMQ backend** (Jupyter, scripts): same API over the remote protocol.

Connecting and reading back (ZeroMQ backend):

```python
v = fv.connect()                      # the local viewer (connection file)
v = fv.connect(name="fvoyager-2")     # one of several viewers
v = fv.connect(ssh="me@desktop")      # remote viewer via SSH tunnel
v.show(arr, name="dark")              # create or update in place
for r in v.frame("dark").regions():   # header sections and ROIs
    print(r.name, r.bounds, r.layer)
cut = v.frame("dark").roi("box1").data()   # numpy array of the ROI pixels
v.on("regions_changed", callback)     # events, on a background thread
```

### Embedded interpreter
- CPython embedded via pybind11; **PyDIP** built from the same DIPlib source
  so `dip` works on the same images in the console.
- Interpreter runs on a dedicated thread; the UI never blocks on the GIL.
- Console widget: native Qt REPL (history, multi-line input, jedi completion
  when available, variable browser).
- Not embedding qtconsole (would load PyQt = a second Qt in-process). An
  in-process Jupyter kernel (so Jupyter Lab/qtconsole can attach to the app's
  interpreter) is a later option.
- Interpreter selection: **bundled Python by default**, setting to point at a
  user environment (venv/conda) — must match the build's Python minor version
  and numpy ABI.
- Accepted trade-off: crashing user code (C extensions) can take down the app.

## 10. Build and dependencies

- CMake (≥ 3.25), C++20. CMake files use plain `find_package`; they never
  call Conan directly.
- **Windows:** Conan 2 (`conanfile.py`, `CMakeDeps` + `CMakeToolchain`)
  provides Qt 6, Qwt, cfitsio, hdf5, zeromq + cppzmq, protobuf, pybind11, and
  the bundled CPython. Qt is built through Conan (slow first build; use a
  shared Conan cache / binary remote).
- **Linux:** distro packages where possible (Qt 6, Qwt for Qt 6, cfitsio,
  hdf5, zeromq, cppzmq, protobuf, pybind11). `cmake/FindQwt.cmake` is needed
  because Qwt ships no CMake config.
- **DIPlib:** selected by `FV_DIPLIB_PROVIDER` — `AUTO` (installed package,
  e.g. openSUSE's, if ≥ `FV_DIPLIB_MIN_VERSION`, else `FetchContent`),
  `SYSTEM` (installed only) or `FETCH` (always from source). Windows uses
  `FetchContent` until a Conan recipe for DIPlib exists (planned follow-up).
  PyDIP must be built against the same DIPlib as the app: with a distro
  DIPlib that means the distro's PyDIP package, if it has one.
- **QtNodes:** `FetchContent` unless packaged.

### Proposed repository layout
```
CMakeLists.txt
conanfile.py
cmake/            FindQwt.cmake, helpers
docs/             DESIGN.md
proto/            fvoyager.proto
src/core/         fvcore: document, frame, render, io, graph, api, python, plugin
src/ui/           fvui: canvas, histogram/LUT, gradient, console, node editor
src/app/          main window, application entry point
plugins/          histogram, cutline, ztf-layout, …
python/fvoyager/  Python client package
tests/
```

## 11. Milestones

1. Build skeleton: CMake + Conan + FindQwt, empty app, CI on Linux and Windows.
2. Core model + FITS loading + single-layer canvas with pyqtgraph-style
   histogram/gradient.
3. Mosaics of one file: Frame/Layer model and multi-layer canvas;
   `SourceRef`; DETSEC and grid placement; File ▸ Open Mosaic… and "Show
   all HDUs as mosaic"; Layers dock, per-layer cursor readout, header and
   regions; shared/per-layer levels. Target: a single LSST CCD (16 HDUs).
   *(Written; formerly "3a".)*
4. **ZeroMQ API + Python client** (Jupyter workflow, §8–9): show/stream
   arrays to named targets, read back regions, ROIs and layer data, events;
   several viewers, connection files, SSH tunnels and CURVE for remote
   hosts. Moved forward: the Python/ZMQ integration is the priority.
   *(Written, except CURVE: see the notes. Rectangular ROIs added.)*
5. Multi-file mosaics: grouping/placement registry; JSON layout
   descriptions; multi-file Open Mosaic…; instrument plugin directory;
   save/load mosaic definitions. Target: DEIMOS upgrade (8 detectors × 2
   outputs). *(Formerly "3b".)* The DEIMOS-upgrade test data write their
   sections numpy-style, `[row0:row1:step,col0:col1:step]` (1-based,
   inclusive), with negative indices for the mirrored amplifier and no
   DATASEC (DETSEC holds the data section in amplifier pixels); the AMPF
   values look off by one and its BIASSEC malformed. Read them through an
   instrument plugin, not the core parser; until then such keywords are
   listed greyed out with the reason (`io::unreadableHeaderSections`).
6. Tile pyramid, `FitsFileCache` and background loading, so large mosaics
   (ZTF, DEIMOS at full resolution) stay interactive. *(Formerly "3c".)*
7. Embedded Python console + PyDIP.
8. HDF5 loader and dataset browser. *(Loader written, with MATLAB v7.3
   MAT-files; datasets are listed flat in the HDU list. The tree dock
   and partial reads of large datasets remain.)*
9. Plugin SDK; histogram and cut-line plugins. *(Started early, after
   milestone 4: SDK, loader, cut lines and histogram written; see §7.
   Instrument, layout and processor plugin kinds follow with milestones 5
   and 10.)*
10. Processing graph core + executor; node editor UI.

### Milestone 2 implementation notes
- `fv::io::FitsFile` wraps CFITSIO directly (not CCfits) and reads pixels
  straight into the `dip::Image` buffer, in the native type. Headers are
  read raw (`fits_hdr2str`); for tile-compressed HDUs we translate the table
  header into the uncompressed image header ourselves
  (`uncompressedImageHeader`), because CFITSIO's `fits_convert_hdr2str`
  fails when BSCALE/BZERO precede ZIMAGE (as in LSST test-stand files).
- Panning is our own (CanvasView event filter), not `QwtPlotPanner`: the
  panner drags a snapshot of the canvas and only redraws on release. Ours
  updates the axes on every move and coalesces replots to one per event-loop
  pass. Each replot redraws the visible image region; for zoomed-out large
  images that is a full-image downscale per frame, which milestone 6's tile
  pyramid makes cheap. Until then File ▸ Settings… can switch back to the
  snapshot panner (`CanvasView::setLivePanning`).
- User preferences live in `fv::app::AppSettings` (QSettings, organisation
  and application "FVoyager"), edited in `SettingsDialog`.
- The main window keeps the `FitsFile` open while it is shown; the HDU list
  dock (`fv::ui::HduList`) switches HDUs; milestone 3 added mosaic mode, with
  several HDUs as layers of one frame.
- Rendering (`fv::renderPlane`) folds stretch + colour map into a 4096-entry
  table; one full-resolution ARGB image per view. Level dragging re-renders
  the whole plane (coalesced per event-loop pass); on very large detectors
  this is the main thing milestone 6's tile pyramid fixes.
- `fvcore`/`fvui` are built with hidden symbol visibility on Linux too, so a
  missing export macro fails the Linux build instead of only Windows.
- CFITSIO takes narrow paths: non-ANSI file names on Windows will need
  attention (short path names or a wide-char open) before release.

### Milestone 3 implementation notes
- Core: `Affine2D`/`PixelRect`/`Bounds` (Geometry.h), `Frame`/`Layer`/
  `SourceRef` (Frame.h), `ILayoutProvider` with `DetsecLayout` and
  `GridLayout` plus `autoLayout` (Layout.h), and `io::loadFitsMosaic` /
  `io::frameSectionRegions` (FitsMosaic.h). Simple mode is
  `Frame::single(document)`: one code path for both modes.
- DETSEC placement shows only DATASEC pixels (crop), so overscan/prescan
  never overlap neighbouring outputs. Binning (DETSEC longer than DATASEC)
  scales the layer.
- Each layer is rendered to its own ARGB image (`flipY = false`: image row
  = data row) and drawn by an `ImageLayerItem` through layer→frame→screen
  `QTransform`s, visible pixels only. All layers are re-rendered on a level
  change; fine for a CCD (18 Mpix), milestone 6's pyramid fixes larger
  frames.
- Statistics, histograms and auto levels cover the visible layers
  (multi-plane overloads in Display.h); per-layer auto levels are an option,
  and dragging the shared levels switches it off.
- Regions in a mosaic are grouped by name in the Regions dock (one row
  toggles e.g. every DATASEC). Regions of hidden layers stay visible.
- All of a file's HDUs are read up front (no `FitsFileCache` yet); lazy and
  background loading come with milestone 6.
- Checked against the LSST E2V test file: 16 segments tile 4096 × 4004
  exactly (no gaps or overlaps).

### Milestone 4 implementation notes
- Core (`src/core/remote`, no Qt): `ArrayCodec` (numpy typestr/shape/
  strides/byte order/origin ↔ `dip::Image`; zero-copy when the buffer is
  native, aligned and C-contiguous), `ConnectionFile` (name choice, atomic
  publish via link/rename, stale-pid cleanup, 0600 files), `RemoteApi` (the
  operations as plain C++ commands), `TargetStore` (headless targets: frames
  built with the mosaic layouts, display settings, remote regions),
  `RemoteServer` and `RemoteClient`.
- Protobuf and ZeroMQ types stay inside fvcore (`ProtoConvert.h` is
  private). Linking the generated code into a second binary would register
  the descriptors twice with a shared libprotobuf, so tests and tools use
  `RemoteClient` instead.
- `RemoteServer` threading: one thread owns all sockets; RemoteApi calls go
  to the host thread through a `Dispatcher` (the app: queued calls on the Qt
  main thread); replies and events come back through a mutex-protected
  outbox plus an inproc wake socket. The data socket keeps only the newest
  pending frame per target while one is being shown (latest wins). Tasks
  still queued when the server is destroyed are skipped.
- The app (`RemoteController`) extends `TargetStore` to note what changed and
  coalesces updates into one redraw per event-loop pass. The window shows
  the most recently shown target (simple or multi-layer); updates keep view
  and levels unless the geometry changes or `reset_view`/`reset_levels`.
  Stretch/colour map/levels are applied only when set through the API, so
  the user's own choices survive updates. The open file stays open behind
  remote targets and is the first entry of the targets list; picking it
  restores its HDU or mosaic, display settings, plane and view (saved when a
  target took the window). Opening a file hands the window back to files
  until the next `show()`. Closing the shown target falls back to the
  newest remaining target, then to the file; closing the shown file falls
  back to the newest target. Requests for the displayed target (empty name)
  read the shown file when no target is displayed (`get_data`,
  `get_regions`; `TargetStore::setWindowFrameSource`), so Python can always
  fetch what is on screen. The user can give the open file a name (targets
  list ▸ Set Python Name…); requests for that name read it even while it is
  hidden, and `list_targets` includes it with source "file". A target of
  the same name wins. The name is dropped when another file is opened.
- Python client (`python/fvoyager`): pure Python (numpy, pyzmq, protobuf);
  committed `_pb2` generated by protoc 29.3; zero-copy send and receive;
  tests run against `fvoyager-test-server` (a `TargetStore` behind a
  `RemoteServer`, from `tests/`).
- ROIs (rectangles so far): an ROI is a `Region` with source `"roi"`
  (`fv/core/Roi.h`), snapped to whole pixels (edges on half-integers; a
  pixel is inside when its centre is; a box thinner than a pixel becomes
  the pixel holding its centre). They are kept per target (across `show`
  updates) or for the open file (dropped when another file opens), and
  listed with the target's regions. Statistics (`roiStats`) cover the
  visible layers on one plane: pixels, count (finite, not BLANK), sum,
  mean, median, population std, MAD (unscaled), min, max (NaN when count is 0). Cut-outs
  (`roiData`) are one array per covered layer, all planes, placed by a
  shifted `toFrame`. Protocol: `set_roi` (auto-names `roiN`, keeps an
  existing ROI's colour unless one is given; replies with the ROI),
  `remove_roi` (empty name: all), `get_roi_data`, `get_roi_stats`; every
  change sends `regions_changed`. UI: `CanvasView` draws (R tool or
  Shift+drag), selects, moves and resizes ROIs with 8 handles;
  `RoiPanel` (bottom dock) shows the statistics, live while dragging boxes
  up to 4 Mpixel.
- View control: `get_view`/`set_view` (centre in frame coordinates, zoom in
  screen pixels per image pixel, fit, plane). For what is on screen they go
  to the canvas (`TargetStore::WindowView`; the app flushes pending updates
  first, so a view set right after `show` applies to that target). For a
  target not on screen the view is kept (`Target::pendingView`, merged, and
  reset by `fit`) and applied once when it is shown. A file that is not on
  screen has no view. `get_data` and `get_roi_data` take an optional plane
  and then return 2-D arrays.
- Not done yet: CURVE for direct non-local connections (a non-loopback bind
  is refused; use `connect(ssh=...)`) and other ROI shapes (ellipse,
  polygon, line cuts).

## 12. Open items

- Plugins: export the SDK as a CMake package (`find_package(FVoyager)`) for
  out-of-tree plugins; cut-line drawing/editing from Python; plugin
  settings saved between runs.
- Tables: sorting (needs a whole column and a row permutation), row
  filters (expressions), column-vs-column plots, structured NumPy `.npy`
  arrays and `.npz`, HDF5 column-per-dataset groups (Vaex, pandas
  `fixed`), units from astropy's HDF5 metadata; `show_table` from Python
  does not move the HDU list selection.

- Trimming: from Python (a target's trim steps); saving trimmed data;
  remembering steps between runs.
- Overscan: pixel-based overscan detection when the header has no
  BIASSEC; parallel and serial overscan together (2-D bias); sigma
  clipping within each row; spline models; running off the GUI thread for
  large mosaics; overscan as a processing-graph node.

- Remote API: CURVE encryption + `authorized_keys` for direct remote
  connections; non-rectangular ROIs; ship the Python client on PyPI.
  The SSH tunnel (`connect(ssh=...)`) is untested so far (no SSH server in
  the development sandbox).
- Data-space colour strip beside the data histogram (see §5, pyqtgraph-style
  image view): requested follow-up to the stretched histogram.

- Verify the ConanCenter Qwt recipe builds against the Conan Qt; otherwise
  build Qwt via FetchContent.
- Bundled Python on Linux: distro builds may prefer the system Python; decide
  the default per platform.
- Bundled CPython source on Windows (Conan `cpython` recipe vs the official
  embeddable distribution).
- Downsampling method for the pyramid (mean vs. max vs. decimation; possibly
  selectable, since max preserves point sources).
- Python node execution model in graphs (GIL contention with the console).
- PyDIP (milestone 7) adds DIPlib's bundled copy of pybind11 via
  `add_subdirectory`, which will clash with the pybind11 that FVoyager fetches.
  Resolve by using DIPlib's copy, or by patching/pre-defining the targets.
- Conan package versions in `conanfile.py` are pinned from memory; confirm
  them against ConanCenter on the first Windows build.
