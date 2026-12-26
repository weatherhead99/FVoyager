# FVoyager — Design

FVoyager is a C++ image viewer for scientific (primarily astronomical) data. It
opens FITS and HDF5 files, receives images from live coding environments
(Jupyter, the embedded Python console) over a language-neutral API, displays
multi-detector mosaics on a single canvas, and runs processing defined as
editable node graphs.

Status (2026-12-25), by milestone (§11):

- **Written:** milestones 1–4 (4 except CURVE); the HDF5 loader with
  MATLAB v7.3 files (9); the plugin SDK (10) with the histogram, cut
  lines, FFT, tables, plot, overscan, SpaceNavigator, CCD regions and Archon
  plugins.
- **Mostly written:** milestone 5, the headless server. The resolution
  pyramid, remote tiles and geometry, analyses on the server, the
  viewer's File ▸ Connect to Server…, SSH tunnel and Servers dock, and
  `fvoyager-server` with its `--root` files are in. The tunnel to a real
  host is in use (since 2026-12-22 for a server's targets, their trims,
  turns and world settings kept in step both ways); browsing files there
  has not been tried.
- **Under way:** milestone 6, instrument profiles (§3). The viewer picks
  a profile for a file, places the detectors of one or several files on
  the focal plane in mm, groups an exposure's files (File ▸ Open Whole
  Exposure), gives CCD Regions each output's readout and saves the
  current settings as a profile. The DEIMOS DTU science CCDs are the
  first profile, tried on a real exposure. Left: the plugin parts, the
  server and Python, and instrument plugins.
- **Under way:** milestone 7, large files. The file cache, loading in the
  background, mosaics that fill in as they are read, and partial
  reads in the viewer are written; partial reads on the server are next.
- **Not started:** the embedded Python console (8) and the processing
  graph (11).

Written beside the milestones:
- World coordinates (§3): header WCS through wcslib, or a map set by hand
  (Image ▸ World Coordinates…), in the cursor readout and on the axes.
- Every opened file is a target (§8), like the images Python sends, and
  keeps its own trims, turns, world settings and levels. View ▸ Keep View
  carries the window's settings across for A/B viewing (§8).
- Several views in one window (§5): tiled, in tabs or detached, with
  locks and blinking.
- Image Math (§7): numpy-like expressions over targets.
- Settings in TOML files, environment variables and the command line
  (§10, Configuration), and memory of how each file was shown, plugins'
  settings and the panel layout (§5, Settings and memory between runs).
- Colour maps read from ds9, ImageJ, GMT, table and ParaView files; auto
  levels by percentiles, ZScale and σ-clipping; right-drag contrast/bias
  and window/level (§5); image export and ds9 region files (§12).
- The user guide, a Sphinx manual (`docs/index.md`) with Python and C++
  API references, built and published by CI.

The Windows CI job (MSVC, Conan) passes (2026-12-25, `77fc8ed`). Large
files in the GUI and the Python client have not been tried there by hand
yet. Open items are listed at the end.

Many sections below give the plan first and then "As written" notes;
where the two differ, the notes describe the code.

## 1. Goals and constraints

| Area | Decision |
|---|---|
| Platforms | Linux and Windows |
| GUI | Qt 6 + Qwt 6.x; colorbar/histogram UX modelled on pyqtgraph's `ImageView` |
| Image processing | DIPlib (`dip::Image` is the in-memory representation) |
| File formats | FITS (CFITSIO), HDF5 (HDF5 C/C++ API) |
| Remote API | ZeroMQ transport, Protobuf message schema — language neutral; Python client first |
| Python | Embedded CPython console (pybind11 + PyDIP), bundled interpreter by default, user environment optional — planned (§9); nothing links Python today, and the console will link it into the app, never into fvcore or the server |
| Window model | One main window with one or more views (§5); each view is a canvas holding multiple image layers (mosaics) |
| Extensibility | C++ plugins for UI panels, canvas tools, processors, mosaic layouts |
| Processing | Directed acyclic node graphs, editable in a node-editor GUI, also usable from Python |
| Target scale | ZTF focal plane: 16 CCDs × ~6144×6160 px (~600 Mpix) |
| WCS | FITS header WCS through wcslib (optional at build time), or a linear map from a profile or set by hand (§3) |
| Build | CMake; Conan 2 on Windows and macOS (including Qt, DIPlib and wcslib), with checked-in profiles and lockfiles (`packaging/conan/`); distro packages on Linux where possible, DIPlib via FetchContent there |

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
 │  API server (ZeroMQ + Protobuf) · Plugin host                            │
 └──────────────────────────────────────────────────────────────────────────┘
        ▲ plugins (shared libs, QPluginLoader)      ▲ python/fvoyager client
```

Not built yet: the Python console and bridge, the node editor and the
processing graph (milestones 8 and 11).

`fvcore` has no dependency on Qt Widgets so that graph execution, I/O and the
API server can run headless (tests, batch processing, `fvoyager-server`).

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
  (`ImageFileEntry`: FITS HDUs, or the arrays of other formats) and
  `readHeader` / `readImage` per entry. The HDU list, mosaics
  (`mosaicHdus`, `loadMosaic`) and the remote API's file requests
  (`list_hdus`, `read_header`, `open_file`) use only this interface.
- `io::openImageFile` picks the reader from the file's magic bytes, not
  its extension: `NpyFile` for NumPy `.npy`, `Hdf5File` for the HDF5
  signature (at 0 or after a user block, so MATLAB v7.3 MAT-files too),
  else `FitsFile` (CFITSIO also handles gzip-compressed FITS, so it is the
  fallback). Older MAT-files are recognised by their text header and
  refused with a hint to re-save with `-v7.3`. Archon GUI `.raw` frames
  have no magic bytes, so the extension decides: any `.raw` goes to
  `ArchonRawFile` (before FITS), which reads W and H from the name
  (`name_WxH_N.raw`, `_N` optional), takes 16 or 32 bits from the file size
  (W × H × 2 or × 4; anything else is refused with both sizes) and reads
  the buffer unflipped as uint16/uint32, little-endian: row 0 is the
  buffer's first line, FITS row 1 of the GUI's own FITS files, so the
  Archon plugin splits either the same way. The header shown is made up
  from the name. A `.raw` whose name has no size (the raw ADC captures,
  `*_raw.raw`) is refused with a message rather than passed to CFITSIO.
- `NpyFile` parses the `.npy` header itself (versions 1–3) and decodes
  the data with the remote API's `ArrayCodec`, so dtype handling, byte
  swapping, Fortran order and orientation are shared with `fv.show()`;
  aligned native-order C arrays are read without a copy. xtensor's
  `xnpy` was considered and not used: it needs the element type at
  compile time, so the header would have to be parsed anyway, and it would
  add a dependency for what ArrayCodec already does. `.npz` (a zip of
  `.npy` files, one entry per array) is a natural next reader.
- `Hdf5File` (HDF5 C API) lists the root `/` (objectPath "."), every group
  and every dataset reachable by hard links as entries named by their
  paths, in tree order (sorted by path parts: a group before what it
  holds, siblings by name) with `ImageFileEntry::parent` linking each to its
  group (2026-12-24; before, only datasets were entries). Groups are
  `Other` entries of kind "group" ("struct" for MATLAB structs) whose
  header is their attributes; numeric datasets are images (any integer or
  float size, converted to native by HDF5, so float16 reads as float32),
  h5py/MATLAB complex compounds ({r, i} / {real, imag}) are complex and
  h5py's bool enum is binary. Other datasets are `EntryKind::Other`
  entries whose `kindName` says what they are. Orientation follows
  `.npy`: the last (fastest) dimension is x, row 0 at the bottom.
  `readHeader` gives type, shape, layout, chunks and filters, then the
  attributes; a numeric `_FillValue` (netCDF/CF) becomes the blank value
  (HDF5's own fill value is not used: h5py's default of 0 would blank
  real zeros).
- MATLAB v7.3: `MATLAB_class` decides what is an image (numeric and
  `logical`, the latter binary); `char`, `cell`, objects, `MATLAB_empty`
  and sparse groups are listed without image; struct groups are entries
  with their fields under them (`/s/field`); MAT-files get no root entry; `#refs#` and `#subsystem#` are hidden.
  MATLAB writes dimensions reversed (column-major), so variables are
  transposed and flipped to show as `imagesc(A)` does: columns along x,
  row 1 at the top.
- Entries as a tree (2026-12-24): any format may nest its entries through
  `parent` (HDF5 and MATLAB do; FITS, `.npy` and Archon stay flat). The
  HDU panel draws the tree (each row its own name, the path as tooltip;
  expanded; flat with no decoration when nothing nests), and a header-only
  entry shows its header, for a file opened here and for a server's
  (`read_header`, in the background). Entries are numbered in tree
  order, so numbers follow the list; names are the stable handle:
  `ImageFile::findHdu` (exact, then ignoring case; the first of several),
  `open_file(hdu_name=…)`, `read_header` (`ReadHeaderRequest`: path, an
  index or a name; entry 0 by default; reply `HeaderReply`), and the
  window's records key an entry by its name when it is unique in the file
  (`entry:<name>`, else `hdu:<n>`). `HduInfo.parent` (optional
  field 12) carries the tree over the wire; Python's `HduList` looks
  entries up by index or name, lists a group's `children()` and prints
  the tree.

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

### World coordinates
Frame coordinates stay in *reference pixels*: ROIs snap to pixel edges, cut
lines sample one point per frame unit and layer turns keep pixel centres on
whole coordinates, so the canvas itself never switches to mm or degrees.
World coordinates are a map on top of the frame, from one of these
sources, the first that works winning:

1. **Set by hand**: Image ▸ World Coordinates…, or Python
   (`show(..., world=...)`, `target.set_world(...)`).
2. **Instrument profile** (milestone 6): detector slots in mm and each
   detector's pixel pitch. A profile can also ignore a file's header WCS
   or pick one of its alternates (`A`–`Z`).
3. **Header WCS**, read with wcslib.
4. None: pixels only.

A source that fails falls through to the next, with the reason shown in
the header panel and the status bar: a header WCS is *bad* when wcslib
cannot parse it, `wcsset` fails, or its matrix is singular.

- **Per layer:** `fv::Wcs` (`fv/core/Wcs.h`) wraps a wcslib `wcsprm`. It is
  built from a `Metadata` header (local FITS, decompressed tile headers and
  remote layers alike): the records are written back as 80-character
  cards, values that read as numbers or `T`/`F` as they are and the rest
  quoted, and handed to `wcspih`; `wcsfix` translates non-standard units;
  `wcsset` checks the result. Each alternate is its own `Wcs`. Pixel
  coordinates are FVoyager's (0-based, pixel (0, 0) is FITS (1, 1)); extra
  pixel axes of a cube take the plane. Sky projections and distortions
  work as wcslib supports them. Formats without a FITS header (HDF5,
  `.npy`, `.raw`) never have a header WCS.
- **Per frame:** an optional world map of frame coordinates. A single
  image takes its layer's WCS through the placement; a mosaic takes the
  profile's or a hand-set map (focal-plane mm), or the layers' own WCS when
  they agree (checked at their corners; a mismatch is reported).
  `LinearWorld` (scale and offset per axis, a unit and axis names) is what
  profiles and manual settings produce. `fv/core/World.h`: `WorldSettings`
  (manual and profile maps, whether to use the header, which alternate),
  `resolveWorld` over `WorldLayer`s (`fv::worldLayers(frame)`: name, header,
  placement, shown pixels) and the resulting `FrameWorld` (source,
  description, notes on sources passed over, axes, frame ↔ world, and
  `linearMap`/`axisAligned` for the canvas axes). Header WCS is used only
  if every layer with pixels has the chosen description and they agree:
  each layer's corners and centre, through its own WCS and back to the
  frame through the first layer's, land within half a frame pixel of
  where they are drawn. Layers without any WCS are passed over quietly; a
  bad one, a partial set or a mismatch leaves a note.
- **Display:** the cursor readout shows world coordinates whenever there
  are any (sky coordinates as sexagesimal RA/Dec). The axes are labelled
  in world units only when the frame's map is linear and axis-aligned (a
  focal plane in mm); otherwise they stay in pixels (a curved coordinate
  grid is later).
- **Remote:** `TargetInfo` says where the world map came from; a header WCS
  travels as its header cards, so the viewer runs wcslib itself. Regions
  and ROIs stay in frame pixels.
- **Dependency:** wcslib is optional at build time (`FV_HAVE_WCSLIB`);
  without it headers give no WCS and only hand-set or profile maps work.
  LGPL-3.0, linked as a shared library.

Order of work: (1) wcslib and `fv::Wcs` (written); (2) `LinearWorld`, the
order of sources and the frame's map (written); (3) cursor readout and axes
(written: `ImageView` resolves the world again only when the layers'
names, headers, placements (turns included), shown pixels or the world
settings change, emits `worldChanged`, appends `fv::formatWorld` to the
readout, and hands an axis-aligned map to `CanvasView::setAxesWorld`,
whose scale engine divides the *world* interval with Qwt's linear engine
and maps the ticks back, so ticks fall on round world values; View ▸ Axes
chooses world or pixels, saved as `view/worldAxes`; the readout's tooltip
gives the source and notes, and notes go to the status bar);
(4) setting it by hand, from Python and through the remote API (the
dialog is written: `WorldDialog` in the app edits a copy of the view's
`WorldSettings`, automatic with the header WCS on or off and its
description, or a `LinearWorld` given as unit, axis names, the size of a
frame pixel per axis and a reference frame pixel with its world
coordinates; "Start from Automatic" copies a linear automatic result in.
Its `WorldPreview` draws `fv::worldOutlines` — each layer's shown pixels,
edges included, traced through its placement and the world map, 16 points
a side so projections curve — with one world unit as long on both axes
when they share a unit, RA to the left, a dot on each layer's first pixel
and tooltips with each layer's extent. Apply sends the settings to the
view; Cancel puts back those it opened with. Python and the remote API
set them per target: §8, Target settings and Keep View);
then milestone 6, whose profiles place detectors in mm.

### Mosaics: many files × many HDUs
Mosaics routinely span several files, each with several HDUs (DEIMOS
upgrade: 8 detectors × 2 outputs; LSST: 16 amplifier HDUs per CCD file,
9 CCDs per raft; ZTF raw: 16 files × 4 quadrants). The tool serves many
instruments, so **nothing instrument-specific lives in fvcore/fvui**.

**Layer sources.** A layer refers to its data by a `SourceRef`
(`{path, hdu}` for files; later `{channel}` for remote images or a graph
node), never by an open file. A shared `io::FileCache` keeps a bounded
number of files open (LRU). Pixels are read on worker threads, so a large
mosaic is placed first and fills in layer by layer (§11, Milestone 7).

**Assembling a mosaic** is two generic steps, each behind an interface in
fvcore with only instrument-neutral implementations there:

1. *Grouping*: which (file, HDU) sources form one exposure. Written: the
   user's explicit selection; all image HDUs of one file; and a profile's
   `[group]`, files whose names match a glob and whose headers agree on
   chosen keywords (`ProfileGroup`). An interface for other rules
   (`IExposureGrouper`) is planned with instrument plugins.
2. *Placement* (`ILayoutProvider`): a transform per source into frame
   coordinates (offset, flips, 90° rotations, scale; affine underneath).
   Built in: **DETSEC** (IRAF/NOAO convention: DETSEC vs. the data section
   gives offset and flips; covers a single LSST CCD, and any instrument whose
   DETSEC is already in mosaic coordinates) and a **grid** fallback (tiles
   in selection order, so anything can be viewed side by side).

**Instrument support** plugs in from outside the core, in two tiers:
- *Layout descriptions* (data, no code): now the `layout` part of an
  instrument profile (below, Instrument profiles): a grouping rule and
  placement rules keyed on header keywords, e.g. "CCD from CCDSLOT →
  offset table; amplifier within CCD from DETSEC". Most instruments
  should need only this.
- *Instrument plugins* (code, `ILayoutProvider`/`IExposureGrouper` in a
  shared library under `plugins/instruments/<name>/`) for anything a
  description cannot express. The plugin loader exists (§7), but
  `PluginHost` has no call for registering layout providers or groupers
  yet (step 7 of Instrument profiles). Until then such code would be a
  static library registered by the app at start-up, written so that
  moving it to a plugin later changes no code in it.

Providers are tried in order of specificity: matching instrument profile →
DETSEC → grid. The chosen layout is shown in the Layers dock; Image ▸
Profile chooses another profile, or none.

**Opening.**
- *Simple mode* (File ▸ Open): one HDU at a time, HDU
  list, header panel of that HDU. Stays the default for single images.
- *Mosaic mode* (File ▸ Open Mosaic…, multi-file selection, or "Show all
  HDUs as mosaic" from simple mode): grouping + placement as above, one
  frame with many layers. Planned: saving a mosaic definition (sources +
  transforms) as JSON and reopening it, also from the remote API.
- From mosaic mode, double-clicking a layer opens that HDU in simple mode;
  in a target's mosaic (no HDUs to open) it shows that layer alone.

**Adding files as layers (written).** File ▸ Add Files as Layers… reads
other files' image HDUs into the mosaic of the file shown, e.g. to compare
two exposures or a frame and its dark; Open Mosaic… with several files
picked and Open Whole Exposure use the same loader (Instrument profiles,
"As written (step 5)").
- *Placement:* the profile, DETSEC or grid layout places the layers of
  all the files together. Not done: aligning files by world coordinates.
- *Names:* layer names start with what tells the files apart
  (`io::distinctNameParts`), so per-layer levels, turns and regions stay
  apart.
- *Memory:* the set of files is not remembered; reopening the first file
  opens it alone.

**Mosaic UI.**
- Layers dock: tree of file → HDU with visibility checkboxes and the layout
  in use. Right-click ▸ Show Only Selected Layers / Show All Layers sets
  every layer's visibility at once (`ImageView::setLayersVisible`, which
  fits the view); with exactly one layer visible in a mosaic not browsed
  by HDU (a target, a file in mosaic mode), Next/Previous Image HDU step
  through the layers (`MainWindow::stepsLayers`). `refreshRegions` drops
  regions tagged with a hidden layer (`Region::layer`), so header
  sections, CCD regions and Archon taps go with their layers. Right-click also flips or turns the selected layers (Image ▸
  Orientation does the same for a single image): `fv::orientLayer`
  (`fv/core/Frame.h`) applies a flip or quarter turn to `toFrame`,
  keeping the lower-left corner of the layer's whole image in place, so
  pixel centres stay on whole frame coordinates and a step and its
  inverse give back the same placement. `ImageView` keeps the turns per
  layer name and applies them to every frame it is given (`setFrame`,
  `updateFrame`; a frame handed back as shown, e.g. with new crops, is not
  turned twice), so other HDUs of a layout and target updates keep them
  until Reset Orientation. Opening a file, or closing the file on screen,
  forgets them (`forgetOrientation`), so one file's flips never land on
  the next file's layers of the same name. `layerTurn(i)` maps the given
  placement to the shown one; `MainWindow::refreshRegions` maps header sections of a layer
  through it (ROIs and client regions stay; plugin regions are computed
  from the turned frame). Targets keep the placements they were given;
  the turns are stored beside them as target settings, which Python and
  the remote API read and set (§8, Target settings and Keep View).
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

### Instrument profiles (milestone 6; steps 1–3 and 5 written)
A profile is everything FVoyager needs to know about one instrument to
open its files right the first time: where each detector sits, how its
headers are written, which world coordinates to use, and the settings
its files should start with. Per-file memory (§5) remembers what the
user changed on *one* file; a profile gives the starting point for
*every* file of an instrument, so a new file each night opens laid out,
trimmed, turned and with focal-plane coordinates. Profiles are data, not
code; code an instrument needs (an odd header syntax, a readout format)
comes from an instrument plugin that a profile names. This replaces the
"layout descriptions" tier above: a layout description is the `layout`
part of a profile.

**Format: TOML** (`*.toml`, `version = 1`; every part optional). Profiles
are written and read by people, so the format is chosen for that: TOML
has comments, no quoting of keys, one line per detector with inline
tables, and none of YAML's surprises (indentation, `no` read as false,
values that change type). It maps onto JSON's model (tables, arrays,
strings, numbers, booleans), so a profile is turned into a `QJsonObject`
once read and the rest of the code, plugins included, sees JSON as
before. Read with toml++ (header-only, MIT; the distro package on Linux,
Conan on Windows); Python reads the same files with `tomllib` (3.11+).
*Save Current Settings as Profile…* writes TOML too.

**Nesting by reference, not by depth.** An instrument is naturally a
tree (focal plane → detectors → outputs), and the same detector design
recurs (DEIMOS: 8 of one CCD; LSST: 189 CCDs of two designs, 16 outputs
each). The schema keeps that to two levels and joins them by name:
- `[detector_types.<name>]` describes one detector design once: its
  size, pitch, and its outputs as a table keyed by output name, each an
  inline table (readout corner, the pixels it covers, prescan and
  overscan).
- `[detectors]` places instances, one line each:
  `3 = { type = "<name>", x_mm = …, y_mm = …, turns = … }`.
- A design can live in its own file, `profiles/detectors/<name>.toml`,
  and be used by several profiles; one defined in the profile wins.
Everything is keyed by name, never an array of tables inside another
(`[[a.b]]` under `[[a]]`), which is the one TOML construct that is hard
to read and easy to get wrong. If profiles ever need more depth than
this, YAML would read better; nothing planned does.

**What a profile holds:**
- `id`, `name`, `description`.
- `match`: how a file is recognised: header keyword values (exact,
  glob or regular expression, e.g. `INSTRUME = DEIMOS*`), a file-name
  glob, the number of image HDUs, image sizes. Read from the headers
  already loaded when the file opens (primary and image HDUs), so
  matching costs nothing extra.
- `sections`: how section keywords are written: the syntax (`iraf`, the
  default: `[x0:x1,y0:y1]`, 1-based, inclusive; `numpy`:
  `[row0:row1:step,col0:col1:step]` with negative indices, as the
  DEIMOS-upgrade files write them; or a parser an instrument plugin
  registers), which keyword holds the data section, keywords to ignore
  (the DEIMOS DTU files' DETSEC and BIASSEC, wrong until fixed
  upstream), and fixed sections per detector when headers have none.
  Only `ignore` exists so far (`ProfileSections`). The loader copies it to
  `Layer::ignoredSections`, and everything that reads header sections goes
  by it: regions and trimming (`io::layerSectionRegions`), `DetsecLayout`
  and the Overscan plugin's detection. The DEIMOS DTU profile does not need the syntax, since its
  detector types give each output's pixels.
- `detector_types`: each detector design (above): size, pitch (µm),
  binning keyword, and its outputs with their readout corners, the
  pixels each covers, prescan and overscan.
- `layout`: the placement of each HDU (`ILayoutProvider`). A *key* names
  each source's detector and output (a header keyword such as `CCDSLOT`
  or `EXTNAME`, or the part of it a glob's `*` matches); the
  `detectors` table places each detector (its type, position in mm,
  quarter turns and flips); an output goes where its type says, or by
  DETSEC, or by a layout provider an instrument plugin registers
  (named). The frame stays in reference pixels (§3, World coordinates):
  `pitch_um` is one frame pixel, and positions in mm become frame
  offsets.
- `world`: the profile map (`WorldSettings::profile`): focal-plane mm
  from the layout's slots and pitch, with axis names; whether to use the
  header WCS, and which alternate. Falls through as in §3.
- `grouping` (several files): the keyword or file-name pattern that ties
  files into one exposure (`IExposureGrouper`), e.g. `FRAMENO`.
- `labels`: a short label for each layer of a mosaic, from a template
  on its headers (`layer = "{DTU_POS}{EXTNAME:AMP*}"`), drawn in each
  layer's outline instead of its full name.
- `defaults`: per-entry settings to start from, the same shape as a
  `ViewRecord`'s frame part: trims (e.g. DATASEC), turns, layers shown.
  Display defaults (stretch, colour map, auto-levels method) are allowed
  but kept few; the view itself is never in a profile.
- `plugins`: one object per plugin id, handed to that plugin as its
  starting settings for matching files, e.g. Archon's configuration (an
  `.acf` file next to the profile) so a frame opens already split into
  its taps. CCD Regions reads the outputs' prescan, overscan and corners
  from the detector types instead, so the geometry is written once.

An example, cut down from the shipped `profiles/deimos-dtu.toml` (one
DEIMOS science CCD per file from the upgrade's detector test units):
```toml
version = 1
id = "deimos-dtu"
name = "DEIMOS DTU (science CCD)"

[match.header]
INSTR = "DEIMOS_DTU"
FPTYPE = "SCI"

[sections]
ignore = ["DETSEC", "BIASSEC"]   # wrong in these files; not read by FVoyager yet

[detector_types.deimos-sci]      # one CCD design, used by every position
size = [2048, 4104]               # imaging pixels, x × y
pitch_um = 15

[detector_types.deimos-sci.outputs]   # keyed by output name
F = { corner = "bottom-left",  columns = [0, 1023],    serial_prescan = 50 }
E = { corner = "bottom-right", columns = [1024, 2047], serial_prescan = 50 }

[layout]
detector = "{DTU_POS}"                                  # primary header
output = "{EXTNAME:AMP*}"         # AMPE, AMPF: E and F
exclude = ["ARCHON_RAW"]
columns_reversed = "TAPLR"                           # T: stored prescan last
rows_reversed = { keyword = "TOP_UP", is = false }   # F: stored upside down
pitch_um = 15                     # one frame pixel (the reference pitch)

[layout.detectors]                # one line per detector: lower-left corner in mm
1 = { type = "deimos-sci", x_mm = -63.82, y_mm = 0.24,  turns = 2 }
5 = { type = "deimos-sci", x_mm = 33.11,  y_mm = -61.8, turns = 0 }

[world]
names = ["x", "y"]
use_header = false
```

**Where profiles live.** Shipped ones under `profiles/` in the install
(next to the plugins); the user's in the app's data folder under
`profiles/`, read at start-up and watched like colour maps (§5). A user
profile with a shipped one's `id` replaces it. A profile that fails to
read is skipped and listed with the reason (Image ▸ Profile ▸ *Profile
Problems*). The
library is `fv::ProfileLibrary` in fvcore (toml++ and Qt Core, no GUI), so
`fvoyager-server` uses the profiles on its own host for its files.

**Choosing one.**
- On open, every profile is tried against the file; the most specific
  match wins (more conditions met; a file-name or keyword match beats
  size alone), a tie is reported in the status bar. No match: the
  built-in DETSEC then grid layouts, as now.
- The profile in use is shown in the status bar and the Layers dock;
  Image ▸ Profile lists the matching ones, *Other Profiles* and *None*.
  The choice is kept in the file's memory (§5), so it sticks.
- Precedence, lowest first: built-in defaults → profile → the file's
  memory → what the user does now. World coordinates keep §3's order
  (hand-set → profile → header).
- *Save Current Settings as Profile…* writes a new user profile from the
  file shown: its trims, turns, world map, mosaic placements (as a
  detector table keyed by EXTNAME or HDU index) and the current plugins'
  settings, with a match on `INSTRUME` (or the file's name pattern)
  filled in for the user to check. Most profiles should start this way
  rather than be written by hand.

**Plugins** (planned: steps 4 and 7; none of these calls exist yet).
- `PluginHost::profile(plugin)` gives the plugin its part of the profile
  in use (as a `QJsonObject`, converted from TOML; empty when there is
  none) and
  `profileChanged()` when it changes; per-file memory still wins over it,
  so the pattern is: the file's own, else the profile's, else the last
  used (§5).
- Instrument plugins register what profiles name:
  `PluginHost::addLayoutProvider`, `addSectionSyntax`,
  `addExposureGrouper`, and profiles of their own (`addProfile`, e.g. one
  shipped inside the plugin). This is the "further `PluginHost::add…`
  calls" of §7.
- Archon: a profile that names a configuration (an `.acf` file next to
  the profile) makes the frame open
  split, the same as *Split again* (§7) but without a first split by
  hand.

**Remote and Python** (planned: step 6).
- The server matches its files against its own profiles; the viewer
  shows which one in the Servers dock. Plugin parts (CCD Regions, Archon)
  apply in the viewer; Archon's split stays viewer-side until its core
  (plain C++ already) moves to fvcore.
- `viewer.profiles()` lists them; `open(path, profile="deimos-dtu")`
  and `show(..., profile=...)` pick one; `target.info().profile` says
  which is in use.

**Open questions.**
- DEIMOS DTU: the focus CCDs (`FPTYPE = "FCS"`) are not described yet,
  and a whole focal plane is several DTU files, one per CCD (step 5).
- Display defaults in profiles (colour map, stretch, auto-levels method):
  useful per instrument, but they overlap the user's own preferences.
- A profile editor in the GUI, or only *Save Current Settings as
  Profile…* and a text editor.
- Very large focal planes (LSST's 189 CCDs): one line per detector is
  fine to read; generating them (rafts × slots) belongs in an instrument
  plugin rather than in the format.
- Detector rotations other than quarter turns (a tilted CCD): the
  placement is affine underneath, but the canvas draws layers axis-aligned
  in pixels.

**Order of work:**
1. `fv::Profile` (read from TOML) and `fv::ProfileLibrary` (folders, matching,
   precedence by specificity) in fvcore, with unit tests on synthetic
   headers. (Written.)
2. Placement from a profile: `ProfileLayout`, the world map from the
   detector table, and a shipped DEIMOS DTU profile; tests on synthetic
   DTU headers. (The `numpy` section syntax is dropped for now: the DTU
   files' sections are being fixed upstream, and the profile places
   outputs from its detector types instead.) (Written.)
3. The window: the profile on open, Image ▸ Profile, the status bar, the
   choice in the file's memory, defaults applied under per-file memory,
   *Save Current Settings as Profile…*. (Written.)
4. Plugin parts: `PluginHost::profile`, CCD Regions and Archon reading
   theirs. (Not written, except CCD Regions' readout: see "As written
   (step 3)".)
5. Several files: grouping from a profile, multi-selection in Open
   Mosaic…, *Add Files as Layers…* (above). (Written: see "As written
   (step 5)".)
6. Server and Python: the server's own library, `profiles()`,
   `profile=`. (Not started.)
7. Instrument plugins registering layout providers, section syntaxes,
   groupers and profiles. (Not started.)

As written (step 1):
- `fv/core/Profile.h`: `Profile::parse(text, source)` / `read(file)` read
  TOML with toml++ and keep the whole profile as a `QJsonObject`
  (`data()`, `part("layout")`); integers stay integers, dates and times
  become strings. `version = 1` is required; the id defaults to the
  file's stem and may hold letters, digits, `-`, `_` and `.`; the name
  defaults to the id. Errors are `std::runtime_error`s reading
  "file:line:column: what".
- `[match]` is checked when read; unknown conditions are errors, so a
  typo does not silently match everything. `header.<KEYWORD>` is a
  string (a `*`/`?` glob over the whole value, any case, trimmed),
  a number (FITS `D` exponents
  read) or a boolean (`T`/`F`); it holds if any header (primary or image
  HDU) does. `file` is a glob on the file name, `hdus` a count or
  `[lowest, highest]` of image HDUs, `size` the size of every image HDU.
  All must hold; the score adds 4 per keyword or file name, 2 for the
  HDU count, 1 for the size. A profile without conditions is only ever
  chosen by hand.
- `ProfileLibrary(folders)`: `*.toml` in each folder, in order (a later
  folder replaces by id; two files of one folder with one id: the first
  by name wins, the other is a problem). Shared detector types are
  `detectors/<name>.toml` (the type's table itself), copied into the
  profiles that name them unless they define their own; a profile naming
  a type found nowhere is left out with a problem. `best(input)` gives
  the highest score and whether another tied; `matches` lists all, best
  first, then by id. `userDirectory()` is `profiles` beside `colormaps`.
  Tested in `core.profile`.
- toml++ comes from the distro's `tomlplusplus-devel` on Linux (Fedora in
  the Containerfile and CI) and Conan's `tomlplusplus/3.4.0` on
  Windows; `fv::tomlplusplus` in `FVDependencies.cmake`, private to
  fvcore.

As written (step 2):
- `fv/core/ProfileLayout.h`: `ProfileLayout(profile)` is an
  `ILayoutProvider` named after the profile; it throws
  `std::runtime_error` ("<id>: layout.detectors.3: what") on a malformed
  layout or detector type, so step 3 can report it. Malformed layouts
  are not yet reported by `ProfileLibrary` itself.
- Naming each source: `detector` and `output` are each a template of
  keywords (`"{DTU_POS}"`, looked up in the source's own header, then the
  file's primary header, now passed in `LayoutInput::primary` by
  `loadMosaic`); `{KEYWORD:GLOB}` takes what the glob's `*` matches
  (`"{EXTNAME:AMP*}"`). `key` gives both from a template with two parts
  (`"{EXTNAME:CCD*_AMP*}"`). No regular expressions anywhere in a
  profile: globs and placeholders only (the earlier `pattern` and
  `{ regex = … }` forms are gone). A detector is found by its name in `[layout.detectors]`,
  else by number (`05` is `5`); an output by name, then in any case.
- Placing: each output's HDU is taken to be in readout order, so its
  first pixel after `serial_prescan` columns and `parallel_prescan` rows
  is the pixel at `corner` of the `columns` and `rows` it covers
  (defaults: the whole detector, bottom-left, no prescans); only those
  pixels are shown (the crop), so prescan and overscan do not overlap
  neighbours. A type without outputs is one HDU covering the whole
  detector. The detector is then turned (`turns` quarter turns
  anticlockwise) and its footprint's lower-left corner put at
  (`x_mm`, `y_mm`). A type of another pitch is scaled to the reference
  pitch; with the reference pitch, positions are rounded to whole frame
  pixels (at most half a pixel, 7.5 µm for DEIMOS) so images stay on the
  pixel grid. Binning is not handled yet.
- Storage direction: `columns_reversed` and `rows_reversed` (in
  `[layout]`, or per output) say an HDU stores that axis against readout
  order: a fixed true/false or a boolean header keyword (`"TAPLR"`, or
  `{ keyword = "TOP_UP", is = false, default = … }`). The DEIMOS test
  bench sets them per HDU and they differ from CCD to CCD (CCD 1: E
  `TAPLR = F`, F `T`, `TOP_UP = T`; CCD 5: E `T`, F `F`, `TOP_UP = F`), so
  the readout corners stay a property of the CCD type and the headers say
  how each HDU was stored. A keyword missing without a default keeps the
  profile from applying.
- The layout applies only if every source (not `exclude`d by EXTNAME) is
  named a known detector and output and holds the output's pixels;
  otherwise the next layout (DETSEC, then grid) is tried. Excluded
  sources (DEIMOS's `ARCHON_RAW`) go to the right of the focal plane.
- `profileWorld(profile)`: a `LinearWorld` in mm (or `unit = "um"`)
  with frame pixel centre k at (k + ½) × pitch, axis names from
  `world.names`, and `world.use_header`.
- `profiles/deimos-dtu.toml`: matches `INSTR = DEIMOS_DTU` and
  `FPTYPE = SCI` (the files' `DTU_FPTYPE` is a HIERARCH card); the CCD261-84 type (2048 × 4104 pixels of 15 µm,
  outputs F and E of 1024 columns with 50 prescan columns) and the eight
  positions from the output corners in the test bench's
  `deimos_wcs_vals.py` (bottom row as read, top row half a turn).
- Tested in `core.profile` (turns, offsets, scales, both key forms,
  errors, and the DEIMOS DTU profile on synthetic headers).

As written (step 3):
- Folders: the shipped `profiles/` is copied into the build tree and
  installed beside the executable's data (`share/fvoyager/profiles` on
  Linux, `profiles\` beside `fvoyager.exe` on Windows;
  `FV_PROFILE_RELATIVE_DIRS` in `FVPlugins.cmake`), then folders in
  `$FV_PROFILE_PATH`, then the user's. Read at start-up; the user's and
  `$FV_PROFILE_PATH` folders (and their `detectors/`) are watched, and a
  change reads them again and lays the shown mosaic out again. Problems
  are logged and listed under Image ▸ Profile ▸ *Profile Problems*.
- On *Show All HDUs as Mosaic* (and Open Mosaic…), the profile chosen
  for the file, else the best match, is put before the DETSEC and grid
  layouts. A malformed profile is skipped with the reason in the status
  bar; one whose layout does not fit says so, and its world map is not
  used. Matching reads the primary header and each image HDU's.
  Profiles only place mosaics so far: a file opened normally is not
  turned into one because a profile matches it.
- World: after a mosaic's record is applied, its `WorldSettings::profile`
  is the profile's map (none on single HDUs, so an HDU shown alone keeps
  pixel or header coordinates); `use_header` comes from the profile
  unless the entry's world settings were remembered. A map set by hand
  still wins (§3, World coordinates).
- Image ▸ Profile: *Automatic* (naming the best match), the matching profiles, *Other
  Profiles*, *None*, *Open Profile Folder*, *Reload Profiles*. The choice
  is kept in the file's memory as `FileMemory::profile` (an id, `""` for none, unset for automatic);
  choosing lays the mosaic out again and drops its remembered zoom.
  The status bar says "placed by profile <name>", and adds a note on a
  tie or a profile that is gone.
- Readout (ahead of step 4): `ProfileLayout` records each output's
  readout on its `Placement` and `loadMosaic` copies it to the layer, in
  two parts (`Geometry.h`). `fv::ScanOrder` applies to any detector: the
  stored corner holding the first pixel read, from the storage-direction
  flags, and the fast axis (`fast_axis` in the profile, x by default).
  `fv::CcdSections` is for CCDs only: the prescans and image area. A layer
  can have the first without the second, as Archon's taps do. Both carry
  over to Overscan's corrected image and, when the size is unchanged, to
  Image Math's result; like `ignoredSections`, they are not sent over the
  remote API. CCD Regions uses them for that layer in place
  of its own corner and sizes, so DTU outputs stored in different
  directions get their regions right, and lists them whether or not CCD
  regions are enabled (that switch is for the panel's own settings); the corner box for those rows is
  disabled. An HDU shown alone gets the same readout
  (from `ProfileLayout::placement`, set by `MainWindow::entryFrame`), shown
  as stored. *Use the instrument profile's readout* (`use_profile`, on by
  default, saved with the other settings) turns this off to set them by
  hand. This is the geometry part of step 4 without
  `PluginHost::profile`.
- *Trim to Image Area* (Image ▸ Profile, on by default;
  `FileMemory::untrimmed`): off, `ProfileLayout::setTrimmed(false)` shows
  each output whole. Within a detector its outputs' column and row
  ranges are bands; each band grows by the most any of its outputs
  stores beyond its image area before and after it, later bands move
  along, and the detector grows by the total. On the focal plane,
  detectors in order of their x (and y) origin move along by the most
  the detectors at earlier origins grew, so detectors that did not
  overlap still do not. The placement keeps each output's turn and
  readout (CCD Regions still works), but is not to scale: the profile's
  world map is dropped while untrimmed.
- Defaults: `[defaults]` holds `trims` (`{ only = R }` / `{ without = R }`),
  `turns` (layer glob → `flip_h`, `flip_v`, `left`, `right`, or a list of
  them; the longest matching glob wins) and `hidden` (layer globs);
  `fv::ProfileDefaults` reads it and makes a ViewRecord for the layers
  shown. The window uses it only for a file entry (an HDU or the mosaic)
  that has no record yet, filling what the record leaves unset, so what
  is remembered for the file always wins; choosing another profile does
  not reapply defaults to entries already seen. No display defaults
  (stretch, colour map) for now: they overlap the user's preferences.
- *Save Current Settings as Profile…* (Image ▸ Profile;
  `SaveProfileDialog`): name and id, what it matches (the profile in
  use's `[match]`, `INSTRUME`/`INSTR`/`DETECTOR` from the primary header,
  a glob of the file name with digit runs as `*`, or nothing), and what
  it keeps: the profile in use's layout, detector types, sections, group
  and world copied whole; the trims, turns and hidden layers shown as
  `[defaults]`; a world map set by hand on the mosaic as `world.scale` and
  `world.offset` (new: a fixed map, used with or without a layout, and
  kept on mosaics the layout does not place). Without a layout it ends
  with a comment listing the image HDUs. `fv::draftProfile` builds the
  JSON and `Profile::toToml` writes it (keys sorted, small tables
  inline); the dialog reads the text back before writing, asks before
  replacing a file, then the window reloads profiles and chooses it.
  Converting a DETSEC or grid mosaic into detectors is left out.

As written (step 5):
- Templates and globs: profiles use no regular expressions. `detector`,
  `output` and `key` are templates (`{KEYWORD}`, `{KEYWORD:GLOB}`
  taking what `*` matches); `match.header` values are globs, numbers or
  booleans (`{ regex = … }` is gone).
- `io::loadMosaic(files, providers)` reads the image HDUs of several
  files into one frame; each HDU's layout input carries its own file's
  primary header, so the profile places all eight DTU files by
  `DTU_POS` with no change. Layer names start with
  `io::distinctNameParts` of the file names (the part between the
  prefix and suffix all names share, cut back to word breaks): "5
  AMPE".
- `ProfileGroup` (`[group] files = "<glob>", same = [keywords]`): the
  files in the shown file's folder whose names match the glob (default:
  FITS files) and whose primary headers agree on every `same` keyword.
  Only matching names have their headers read; the window keeps the
  headers for the session by path, size and time. Symlinks are never
  resolved, so a file in a git-annex (or any symlinked) folder keeps its
  link's name and folder, which is what the glob and the layer names go
  by; a link is read through to its target, and a broken one (content
  not fetched) is skipped. KDE resolves links on the way in: its file
  dialog returns the target (Qt's `DontResolveSymlinks` only matters on
  Windows). `MainWindow::chooseImageFiles` uses the desktop's dialog for
  Open as Targets… and Add Files as Layers…, and Qt's own for Open… and
  Open Mosaic…, which carry a checkbox (§5, Several views, step 1);
  for a path outside the folder the user was browsing, it uses the
  link in that folder that leads to the same file (one folder listing;
  the path as given if none does); a Dolphin drop puts the target in
  `text/uri-list`, so drops read KDE's `application/x-kde4-urilist`
  first. Dropping several files opens them as one mosaic.
- File ▸ Open Mosaic… takes several files; File ▸ *Add Files as Layers…*
  and *Open Whole Exposure* add to the mosaic of the file target shown,
  which holds all its files (`Target::mosaicFiles`, §8). Double-clicking
  a layer shows that entry alone. The added files are not remembered
  between runs, and `open_file` (server and Python) takes one file at a
  time.

As written (layer outlines and labels, asked for 2026-12-24): the user
wanted to see which layer each part of a mosaic came from, without the
full (file-prefixed) layer names crowding the canvas.
- `HeaderTemplate` (`ProfileLayout.h`): the template parser and
  expansion `[layout]` used privately, now public and shared; it throws
  `std::invalid_argument` and `ProfileLayout` adds where.
- `ProfileLabels::of(profile)` reads `[labels] layer = "<template>"`
  (only `layer` so far); `layerLabel(header, primary)` fills it from a
  layer's header, then its file's primary header, nullopt when a keyword
  is missing. A malformed `[labels]` is a note in the status bar, and the
  mosaic is still shown. The shipped `deimos-dtu` profile labels outputs
  `5E`, `5F`, …. `draftProfile` copies `[labels]` with the rest of the
  base profile.
- `io::layerOutlineRegions(frame, labels)`: one rectangle per visible
  layer of a frame of two or more, round `shownPixels()` through
  `toFrame`, named `kLayerOutlinesName` ("Layers") with source
  `kLayerOutlinesSource`, so they are one row of the Regions panel,
  hidden until ticked (visibility and style are remembered by name like
  any row). `Region` gains `label` (what the canvas draws, `name` still
  being the row) and `centreLabel` (centred in the part of the rectangle
  on screen; left out when it does not fit). ds9 export writes the label.
- `Layer::label` holds it (empty: the name). `showMosaic` fills it from
  the profile in use (whether or not it placed the layers); `MainWindow`
  builds the outlines from the frame as shown
  in `refreshRegions` (after turns, so they are not turned again) and
  again after trimming changes crops (`updateLayerOutlines`, through
  `RegionList::replaceRegions`, which keeps the other rows' original
  styles). Without labels a layer shows its name. The outline row offers
  no Show Only / Trim Off, and it does not by itself open the Regions
  dock.
- Remote API: `ArrayHeader.label` (field 11), in `LayerData` and
  `LayerInfo`, so a client's labels reach the target's layers and come
  back in data and geometry replies, and a viewer mirroring a server's
  target shows them. The Overscan plugin's corrected copy keeps them.
  Python: `Layer.label`, `LayerGeometry.label`, and `show()`/`stream()`
  `labels={layer name: label}` (naming a layer not given is a
  ValueError). Not yet: labels from a profile on `fvoyager-server`
  (the server does not read profiles), and showing the outlines from
  Python (the Layers row is the window's).

## 4. Rendering

Pipeline per layer: 2-D slice → levels (min/max, percentile, z-scale, manual)
→ stretch (linear, log, sqrt, asinh) → colour map LUT → ARGB tiles.

- **Tile pyramid:** each layer builds a multi-resolution pyramid of tiles in
  background threads. Redraw renders only visible tiles at the level matching
  the current zoom, so cost scales with screen size, not data size. Full-res
  RGBA for a ZTF mosaic would be ~2.4 GB; this is never materialised.
- **The pyramid holds data, not colours** (`fv/core/Pyramid.h`, no Qt):
  level 0 is the layer itself, level n+1 halves level n in each direction,
  down to one tile; tiles are 256² and addressed by (level, plane, tx, ty).
  Levels ≥ 1 are float32 (≈ ⅓ of the data size extra) and record which
  pixels are blank (all inputs NaN/BLANK). Changing levels, stretch or
  colour map re-colours only the tiles on screen and never rebuilds or
  refetches the pyramid. A layer's pyramid covers only its shown part
  (its crop: DATASEC, *Show Only*, *Trim Off*), so coarse pixels at a crop
  edge never average in what is cut off, such as overscan. The canvas
  reads tiles through `fv::TileSource` (`readyTile` never waits; `request`
  asks for the rest, which arrive later), so `fvoyager-server` tiles can
  stand in for the local pyramid in milestone 5.
- **Downsampling is a choice, not a constant.** A `Downsampler` makes
  level n+1 (or a tile of it) from level n, is named, takes parameters,
  and is found in a registry, so plugins can add methods. Pyramids are
  cached per (layer, plane, method + parameters); switching method builds
  a new one in the background while the old one stays on screen. Level 0
  is always the exact data, so the choice changes only zoomed-out views.
  The default is a setting, overridden per frame (View menu, and
  `set_view(downsample=...)` from Python). **So far only `mean` exists**
  (the `Downsampler` interface and registry are in place, with no choice
  in the UI or API yet); the other methods are wanted and are added as
  further registry entries:

  | Method | Status | Cost | Good for |
  |---|---|---|---|
  | `mean` (default) | written | cheap; exact from level n | faithful look and statistics zoomed out; ignores NaN/BLANK |
  | `median` | planned | 2×2 median of level n is cheap but only approximates the median of the 2ⁿ×2ⁿ block; the exact block median is computed from level 0 at O(N) per level | robust to hot pixels and cosmic rays |
  | `decimate` | planned | cheapest | speed; aliases on noisy data |
  | `max` | planned | cheap; exact from level n | keeping single bright pixels (stars, cosmic rays) visible; brightens noise |
  | `wavelet` | planned | lifting DWT, a few operations per pixel per level | see below |

- **Wavelets** (as in JPEG 2000: LeGall 5/3, lossless on integers, or
  CDF 9/7): the low-pass band (LL) of each level, scaled back to data
  units, is that level's image. The detail bands (LH, HL, HH) are what
  makes it different from the other methods: level n is rebuilt exactly
  from level n+1 plus its details, so a full wavelet pyramid is the size
  of the data (not ⅓ more), and a remote viewer that zooms in fetches only
  the details, which compress well. The filters reach across tile edges
  (tiles are computed with a margin of the filter length, symmetric
  extension at the image edges), and blank pixels are filled (local mean)
  before the transform and masked again after it. The first version uses
  only the LL bands, like any other method; progressive transfer of
  details is a milestone 5 option (`get_tiles` with `refine=true`).
- Coloured tiles are cached (LRU with a memory budget) and invalidated by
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
- The sidebar histograms (data, detail and stretched) read a **decimated**
  pyramid level: every 2ⁿ-th pixel of each visible layer, one factor for
  all, the smallest that keeps about 4 Mpixel (`sampledViews`; strided
  views of the data, nothing stored; images up to ~2048² are read whole).
  Not the `mean` levels: averaging halves the noise spread per level and
  removes hot pixels, so histograms and levels set from them would be too
  narrow. Percentile auto levels already sample ~1 Mpixel on a grid;
  Min/Max levels, ROI statistics and the Histogram plugin use every pixel.
- Live streams: if frames arrive faster than they can be rendered,
  intermediate frames are dropped (latest wins).

## 5. UI

One main window with one or more views (tiled, in tabs or detached), with
linked zoom/pan and blinking between them (below, Several views in one
window).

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
  description, style and visibility, in ds9's shapes (`RegionShape`):
  rectangle (turned by `angle` about its centre: ds9's box), circle,
  ellipse, polygon, point (a marker of ds9's kinds, in screen pixels),
  line (arrowheads at either end), text (the name, turned by `angle`) and
  vector (start, length, angle, arrowhead). An unrotated rectangle
  (`isAxisRectangle()`), a circle or an ellipse (`isRoiShape()`) can be
  an ROI; only the rectangle can be a trim or an overscan region. The
  other shapes are annotations, drawn and listed but not measured, and
  Convert to ROI is off for them (Show Only and Trim Off for all but
  rectangles). Every shape keeps xMin..yMax as its bounding box (`updateBounds`,
  the factories `Region::circle`, `ellipse`, ...), so code that only looks
  at extents keeps working. `transformed()` (layer turns, mosaic
  placement) maps each shape's own geometry: points, centres, and sizes
  and angles through the map's linear part (exact for turns, flips and
  even scales). Cut lines are the cut-line plugin's own overlay, not
  Regions. Sources: FITS header sections
  (`fv::io::headerSectionRegions`: every parsable `*SEC` keyword; DATASEC,
  BIASSEC, TRIMSEC on by default, DETSEC/CCDSEC/AMPSEC off and dashed since
  they are in other frames), interactive ROIs (rectangular Regions with
  source "roi", plus handles and statistics; milestone 4 notes; round
  ones in §12), regions
  added by plugins (CCD Regions, §7) and ROIs set over the remote API.
  Region files (ds9 `.reg`): `fv/core/Ds9Regions.h` reads and writes them
  (below). Drawn by
  `RegionOverlayItem` above the image layer (other shapes as screen-space
  paths; markers, arrowheads and text keep their screen size; angles
  through the scale maps, so flips turn them); listed in
  the Regions dock (`RegionList`), which remembers visibility by name across
  HDUs. DETSEC also drives mosaic placement (milestone 3).
  `RegionStyle`: outline colour, `LineStyle` (Default = dashed if
  `dashed`, else solid; Solid, Dashed, Dotted, DashDot), `lineWidth`
  (0 = 1.5 px), and `fill` (RGBA; alpha is the opacity, 0 = none, drawn
  under all outlines). `dashed` keeps its own meaning — "in another
  coordinate frame", which also rules out trimming — so a dash pattern the
  user picks never changes what a region can be used for. The right-click
  Line Style / Line Width / Fill menus (`fv::ui::addRegionStyleMenus`) are
  shared by the Regions dock, which keeps the choices by name as overrides
  of each region's own style (*Default Style* drops them), and the ROI
  panel. ROI styles live with the ROI in the store
  (`TargetStore::setRoiStyle` replaces one; `setRoi` — moves, Python —
  keeps the colour, line style, width and fill where it is given the
  defaults; a new ROI without a colour gets the one of `roiColors()` the
  others use least). An ROI's histogram has no colour of its own: the
  Histogram panel reads the ROI's and changes it with
  `PluginHost::setRoiColor`. ROI panel ▸ Copy to All Images: `TargetStore::copyRoiToAll`
  copies one ROI, unchanged in frame coordinates, to every other
  target, replacing ROIs of that name; a dry run first
  lists those that were elsewhere so the window can ask. On the wire: `Region.line_style`, `line_width`, `fill_rgba`.
- **Dropped: a data-space colour strip** along the data histogram's value
  axis (colour(v) = colormap(stretch(norm(v)))). The stretched histogram,
  drawn in the colour map's colours beside the gradient bar, already shows
  how the data map to colours with the stretch applied.
- **Timeline** at the bottom for N-D data (planned): plot of the slice
  axis with a draggable position marker. For now a slider picks the plane.
- **ROI** and **Menu** buttons, ROI profile plot below the image.
- Difference from pyqtgraph: optional physical axes on the canvas.

### Auto levels: more methods, ROIs and a box (written)

Before: `fv::autoLevels(views, AutoLevelMode)` knows `MinMax` and
`Percentile` (fixed at 0.5–99.5 %, from a grid sample of ~1 Mpixel over
the visible layers). *Auto* and *Min/Max* are one-off buttons; a new HDU,
file or plane reset always uses the percentiles. Python's
`set_display(auto_levels=…)` takes `"percentile"` or `"minmax"`.

**Methods** (fvcore, `Display.h`). `autoLevels` takes an `AutoLevels`
value instead of the bare mode: the method and its parameters.

- *Percentile*, with the low/high percent chosen: 99.5 % (default, i.e.
  0.5–99.5), 99, 98, 95, 90 (as ds9's menu) or a custom pair.
- *ZScale*, the IRAF/ds9 algorithm: a grid sample of ~1000 valid pixels,
  sorted; a line fitted to value against rank with iterative ±2.5σ
  rejection (at most 5 passes, stopping if more than half are rejected);
  levels median ∓ the slope ÷ contrast over the ranks either side,
  clamped to the sample's range; contrast 0.25 by default. Like ds9,
  ZScale only sets the limits: the stretch stays separate.
- *σ-clipped*: median ± k·σ, σ from iterated 3σ clipping about the
  median (until stable, at most 10 passes); k = 3 by default. Meant for
  bias, dark and flat frames, where hot pixels and cosmic rays spoil
  min/max and the percentiles.
- *Min/Max* as now.

All use the same sampling as now (the budget shared across layers in
proportion to their size) and return low < high. Unit tests on synthetic
images: a ramp (each method's exact answer), Gaussian noise with
outliers (ZScale and σ-clipped ignore them), a flat field with hot
pixels.

**Choosing the method.** The *Auto* button gets a drop-down arrow with
the methods (percentiles as a submenu with *Custom…*); choosing one
applies it and makes it *the* auto method, saved in the settings
(`levels/autoMethod`). Every automatic reset (new file or HDU, per-layer
levels, overviews of remote layers arriving) then uses it, not always the
percentiles. *Min/Max* stays a separate one-off button. Per-file memory
already keeps the levels themselves; the method is a preference.

**Levels from an ROI.** Right-click an ROI (ROIs panel or canvas) ▸ *Set
Levels from ROI*: the current auto method over only the pixels inside
it, in each visible layer it covers (`layerPixelsInside`, as ROI
statistics do), as sub-views of the layers' planes. It applies once and
does not follow later edits of the ROI. With per-layer levels, only the
layers it covers change.

**Levels from a box.** A one-shot canvas tool like box zoom: the *Box*
button beside *Auto* / *Min/Max*, or **B**. Drag a box; the levels are
set from the pixels inside with the current method, and the tool turns
itself off (Esc cancels; a click without a box does nothing). The canvas's
box gesture is shared: `CanvasView` keeps one rubber band with a purpose
(zoom or levels) and emits `boxPicked(QRectF frameRect)` for the levels
one, which `ImageView` handles like an ROI.

**Remote layers.** An ROI or box can only use the pixels already loaded:
the most detailed pyramid level held for that area, as the readout
does. Block means smooth the noise, so ZScale and σ-clipped levels from
an overview come out narrower; the status bar says when levels came
from a coarser level. Whole-image auto levels are unchanged (overviews).

**Python and the remote API.** `DisplayCommand.autoLevels` takes
`"zscale"` and `"sigma"` too, with optional `percent=(low, high)` and
`sigma=k` (new `DisplayCommand` fields, sent only when set), and
`levels_roi="<roi name>"` restricts it to an ROI. The server answers for
its own targets the same way.

**Order of work:**
1. The methods in fvcore with their tests.
2. The *Auto* drop-down, the saved method and its use in every reset.
3. Python and the remote API.
4. *Set Levels from ROI*.
5. The box tool, sharing the box zoom gesture.

Then the manual's levels page and the Python guide.

As written (step 1):
- `AutoLevelMode` gains `ZScale` and `SigmaClip`, with names `"zscale"`
  and `"sigma"` (`autoLevelModeName`, `autoLevelModeFromName`,
  `allAutoLevelModes`). `AutoLevels` holds the mode with `lowPercent`,
  `highPercent`, `contrast` (0.25) and `sigma` (3). The old
  `autoLevels(views, mode, low, high)` stays as a shorthand.
- ZScale follows IRAF: ~1000 grid samples, rejection of residuals beyond
  2.5σ grown by 1 % of the samples, levels median − c·slope and
  median + (n − c − 1)·slope (c the 0-based middle rank), clamped to the
  samples' range; fewer than half the samples left gives min/max.
- σ-clipping: σ is the standard deviation of the kept samples, clipped at
  3σ about the median until nothing more is rejected (at most 10
  passes); levels clamped to the samples' range.
- Tested in `core.display` ("auto level methods"): a ramp (percentiles
  and ZScale's exact answer at several contrasts), noise with 2 % hot
  pixels (the 99.5th percentile lands on them; ZScale and σ-clipping do
  not), a flat field with hot pixels, empty and one-pixel planes.

As written (step 2):
- The method lives in `HistogramLUTWidget::autoMethod()` /
  `setAutoMethod()`, shared by every view (plugin panels too) and saved as
  `levels/autoMethod`, `levels/lowPercent`, `levels/highPercent`,
  `levels/zscaleContrast` and `levels/clipSigma`. Min/Max is never saved
  as the method: it stays the separate button.
- The *Auto* button is a menu button: a click applies the method, the
  arrow opens *Percentiles* (0.1–99.9, 0.25–99.75, 0.5–99.5, 1–99, 2–98,
  5–95 %, *Custom…*), *ZScale*, *σ-clipped*, *ZScale Contrast…* and
  *σ-Clipped Width…*, the method in use ticked. Percentiles are named by
  their range rather than ds9's central fraction (ds9's "99 %" is
  0.5–99.5 here). The tooltip names the method in use.
- `autoLevelsRequested` carries an `AutoLevels`; the plane and per-layer
  resets and the redo when remote overviews arrive use the saved method.
  `ImageView::applyAutoLevels(mode)` (the remote API) takes the saved
  parameters with the requested mode, until step 3 sends its own.

As written (step 3):
- `SetDisplayRequest` gains `percent_low`, `percent_high`, `contrast` and
  `sigma` (optional; `DisplayCommand` likewise), and `auto_levels` takes
  any `autoLevelModeName`. Unset parameters take `AutoLevels`' defaults,
  not the viewer's saved method, so a script gets the same levels
  everywhere. A parameter without `auto_levels`, or of another method,
  and out-of-range values are refused.
- `TargetDisplay.autoLevels` is an optional `AutoLevels` (it was a mode
  defaulting to percentile, which the viewer read as "nothing asked", so
  a script's explicit percentiles were ignored); manual levels clear it.
- Python: `set_display(auto_levels=…, percent=(low, high), contrast=…,
  sigma=…)`. Tested in `test_remote` ("target store") and the client's
  `test_display_errors`.
- `levels_roi` waits for step 4.

As written (step 4):
- `fv::viewsInside(frame, planes, rect, &coarse)` (Analysis.h): crops of
  each layer's plane inside a frame rectangle, one per layer (invalid
  where hidden or outside), no copy. A plane smaller than the layer is
  taken as a pyramid level (power-of-two factor from the sizes) and the
  area widened to its whole cells; `coarse` says so. `layerPixelsInside`
  now works for remote layers too (by size). Tested in `core.analysis`.
- `ImageView::applyAutoLevelsInside(rect, method)`: from the crops of its
  own views (full resolution, or a remote layer's overview); with
  per-layer levels only the covered layers change; false if nothing
  valid is covered.
- *Set Levels from ROI* is in the ROIs panel's right-click menu only:
  the canvas's right button belongs to the navigation modes. The status
  bar says when an overview was used ("zoom in and set them again"); the
  most detailed loaded level is not used yet.
- `SetDisplayRequest.levels_roi` (with `auto_levels`; the ROI must exist
  on the target) is kept in `TargetDisplay.levelsRoi`; the viewer falls
  back to the whole image if that ROI has gone. Tested in `test_remote`
  and the client's `test_display_errors`.

As written (step 5):
- The key is **B**, not L: L already opens the Cut Line plugin. The
  tool is Tools ▸ Levels from Box (B) and the checkable *Box* button
  beside *Auto* / *Min/Max*, in every view's levels panel (plugin panels
  included); both follow `CanvasView::boxLevelsToolChanged`.
- `CanvasView` keeps box zoom's flag and adds `boxLevelsTool_`; the two,
  the ROI tool and plugin tools exclude each other, and they share the
  rubber band, Esc and the double-click guard. A box smaller than 5 px is
  a click and picks nothing; a larger one emits `boxPicked(frameRect)`.
- `ImageView` passes it to `applyAutoLevelsInside` with the saved Auto
  method and emits `boxLevelsApplied(applied, coarse)`; the main window
  shows it in the status bar (no valid pixels, or from the overview).

### Colour maps: loading, saving and your own (written)
Before this, the colour maps were the built-in presets (grey, viridis,
inferno, magma, plasma, thermal, flame, bipolar, each also reversed as
`_r`), picked from the gradient bar's right-click menu and editable there
by their stops. A map could be neither read from a file nor saved, there
was no place for one's own, and the remote API's `colormap` took preset
names only.

No library is needed. The C++ colour map libraries (tinycolormap,
cppcolormap) only bundle built-in maps and read no files; the formats
worth reading are small text or byte formats, and `fv::ColorMap` (sorted
RGBA stops, piecewise linear) represents all of them exactly, or as
closely as the source allows.

**Reading** (`fv::readColorMap(path)` in fvcore, Qt Core only; throws
`std::invalid_argument` saying what is wrong). The format is chosen by
extension, else by content:
- ds9 / SAOimage `.sao`: text starting with `PSEUDOCOLOR`; RED, GREEN,
  BLUE (and optional ALPHA) sections of `(position, level)` pairs, each
  channel piecewise linear on its own: the stops are the union of the
  channels' positions.
- ds9 / XImtool `.lut`: one `r g b [a]` line per entry, values 0–1.
- Plain tables (`.txt`, `.csv`, `.tsv`, `.dat`): N rows of 3 or 4
  numbers, separated by spaces, commas or tabs; 0–1, or 0–255 when any
  value is above 1. Comments (`#`) and a header line are skipped. Covers
  Crameri's Scientific colour maps, colorcet, maps exported from
  matplotlib and ImageJ's text LUTs.
- ImageJ / Fiji binary `.lut`: 768 bytes (256 reds, greens, blues), or 800
  with a 32-byte header.
- GMT `.cpt`: `z0 r g b z1 r g b` lines (RGB 0–255; `r/g/b` and `-`
  separators as GMT writes them), positions rescaled from the z range to
  0–1; the B, F and N lines (below, above, NaN) are noted and ignored,
  since levels set the range. HSV and named colours: not read (error).
- ParaView JSON: `[{"Name", "ColorSpace", "RGBPoints": [x, r, g, b, …],
  "Points": [x, alpha, …]}]`, x rescaled to 0–1. ParaView XML (the same
  in `<ColorMap><Point x= r= g= b= o=/>`) through QXmlStreamReader, later
  if wanted.
A table of many entries would make as many stops, too many to edit in the
gradient bar: stops are thinned to the fewest that reproduce every entry
within one colour level (8-bit), by a Douglas–Peucker pass over (position,
r, g, b, a). The name is the file's own (`Name`, a .cpt's comment) or the
file name without extension.

**Saving** (`fv::writeColorMap(map, path)`): ParaView JSON, as above, one
map per file, with alpha in `Points`. Stops map onto `RGBPoints` one to
one, so nothing is lost and ParaView can open what FVoyager saves. The
same format is the native one for the library below.

**One's own maps** (`fv::ColorMapLibrary` in fvcore): the presets plus the
maps in a folder, `AppDataLocation/colormaps/` (`*.json`; as written, any
format the readers know), read at
start-up and again when the folder changes (QFileSystemWatcher in the
app). A map's name is its file's `Name`; a name that is a preset's, or
another map's, gets the file name instead, and presets always win. Every
map also exists reversed as `<name>_r`. Lookups by name go through the
library, so own maps work wherever presets do:
- the gradient bar's right-click menu: the presets, then *My Colour Maps*
  (with swatches), then *Load Colour Map…* (any format above: applies it,
  and offers to keep it in the folder), *Save Colour Map…* (the map shown:
  into the folder under a name asked for, or to a file chosen) and *Open
  Colour Map Folder*;
- the remote API and Python: `colormap` takes any library name
  (`set_display(colormap="lajolla")`); `colormaps()` lists them
  (presets first). A headless server uses its own host's folder.
- per-file memory and records: a map that is a library map unchanged is
  kept by name, as presets are now; otherwise by its stops, so a record
  still shows the right colours when the folder's map was edited or
  removed since.

Not planned: GIMP `.ggr` gradients (rarely used for data), HSV
interpolation (stops are interpolated in RGB, as now), and editing a
library map in place (save it again under the same name to replace it).

Order of work: (1) readers, writer and thinning in fvcore with unit tests
on small files of each format; (2) `ColorMapLibrary` and name lookups
(remote API, `ViewMemory`, the window); (3) the gradient bar's menu and
the folder watcher; (4) Python's `colormaps()` and docs.

As written (step 1):
- `fv/core/ColorMapFile.h`: `readColorMap(path)`, `parseColorMap(bytes,
  fileName)`, `colorMapJson(map)`, `writeColorMap(map, path)` (QSaveFile)
  and `thinColorStops(stops, tolerance = 1)`; tested by
  `core.colormap_file`. Numbers are read in the C locale.
- Tables, ImageJ LUTs and `.cpt` files are thinned (Douglas–Peucker,
  within one level in every channel, both stops of a step kept); `.sao`
  and ParaView maps keep their stops as given. A `.cpt`'s name is its file
  name.
- Tables: an index column first is recognised by a header naming it, or by
  a first column counting 0, 1, 2… while the fourth is not constant (a
  grey RGBA table, where red also counts up, keeps its alpha). Comments
  start with `#`, `%`, `!` or `//`.
- `.sao`: words other than the channel names and pairs (`gamma`) are
  skipped, not applied.
- ParaView: positions already within 0–1 are kept (as FVoyager saves
  them), others are rescaled to 0–1; alpha points at the colour points'
  positions are paired with them (so steps survive), others are
  interpolated onto the union of positions. `ColorSpace` other than RGB
  (Diverging, Lab) is read but interpolated in RGB. The saved file also
  has `"Creator": "FVoyager"`.
- `.cpt`: `r g b`, `r/g/b` or a grey level; HSV and CMYK models, `h-s-v`
  colours and colour names are refused with a message saying so.
- Unknown extensions: JSON, then `PSEUDOCOLOR`, then an ImageJ binary,
  then a table, then a `.cpt`. Files over 8 MB are refused.

As written (step 2):
- `fv::ColorMapLibrary` (`ColorMapLibrary.h`; tested in
  `core.colormap_file`): the presets plus the folder's maps (files with
  an extension the readers know: `.json`, `.sao`, `.lut`, `.cpt`, `.txt`,
  `.csv`, `.tsv`, `.dat`; others are left alone), read in file-name
  order when made (a missing folder is an empty one).
  `find(name)` (presets first, `<name>_r` reversed), `names()`,
  `ownNames()`, `fileOf()`, `save(map, name)` (replaces a map of that
  name in its file; a new one gets a file named after it, `-2`, `-3`…
  when the name is taken by a file it does not know) and `problems()`
  (files not read, or whose map has no free name).
- Own names may not be a preset's or end in `_r`; a file whose `Name` is
  either, or taken, is named by its file name, and is left out (a problem)
  when that is no better.
- The folder is `GenericDataLocation/FVoyager/FVoyager/colormaps`
  (`defaultDirectory()`): on Linux next to `views/`, and the same for
  `fvoyager-server`, which sets no application name.
- `ColorMapLibrary::shared()` / `setShared()` hold the library the process
  resolves names with (a `shared_ptr` swapped under a mutex, so the remote
  API's thread can look names up); `namedColorMap(name)` asks it. The
  viewer (`MainWindow`) and `fvoyager-server` load the folder at start-up
  and log files they could not take in; the remote API's `colormap` and
  the window's `applyRemoteDisplay` resolve names through it.
- Per-file memory is unchanged: a preset is kept by name, any other map,
  own maps included, by its name and stops, so a remembered file keeps its
  colours when the folder's map is edited or removed.

As written (step 3):
- The gradient bar's right-click menu: *Reverse*, the presets, a *My
  Colour Maps* submenu (swatches; *Open Colour Map Folder* at its foot),
  then *Load Colour Map…*, *Save to My Colour Maps…* and *Export Colour
  Map…* (the design's *Save* split in two: into the folder by name, or
  to a file chosen). The map shown is checked. Every gradient bar has it,
  plugin panels' included.
- Load applies the map, then asks whether to keep it; keeping, and Save,
  ask for a name (a preset's or one ending in `_r` is refused, an own
  map's is replaced after asking) and save through a copy of the shared
  library, which then replaces it. The map shown takes the saved name.
  The last folder used is `colormaps/lastDirectory` in QSettings.
- The viewer creates the folder at start-up and watches it and each file
  in it (QFileSystemWatcher, gathered for 300 ms), reading the
  library again on any change; files it cannot take in are logged.

As written (step 4):
- `list_color_maps` (proto `ListColorMapsRequest` → `ColorMapList`:
  `presets`, `own`) is answered by `RemoteServer` itself from
  `ColorMapLibrary::shared()`, not through `RemoteApi`, like `hello`; on
  a server it lists that host's folder. `RemoteClient::colorMaps()`
  returns `ColorMapNames`; tested in `test_remote` ("colour maps over the
  server").
- Python: `Viewer.colormaps(own=False)` (presets, then one's own; `own=True`:
  only one's own); `set_display`'s docstring names them.

### Right-drag contrast/bias and window/level (steps 1–3 written)
Asked for on 2026-12-24: ds9's "right-drag to change the colours" gesture.
It comes as two more right-button navigation modes, beside *Right-drag
zoom*. Both use the same gesture: horizontal moves the colours along the
values (bias) and vertical squeezes or widens them (contrast). They differ
in what they change.

How a pixel is coloured now (§4, `renderPlane`): the value is scaled so
`low` → 0 and `high` → 1 and clipped (levels), the stretch `f` (linear,
sqrt, log, asinh) maps that to `s` in [0, 1], and `s` picks the colour,
through one 4096-entry table that folds in the stretch.

- **Contrast/bias (ds9's behaviour).** A new colour-map transform between
  the stretch and the colour map: `index = (s − bias) · contrast + 0.5`,
  clipped to [0, 1], defaults contrast 1, bias 0.5 (no change). The
  levels stay where they are, and the colours slide and squeeze under
  them. Like ds9, contrast below 1 leaves the map's ends unused.
- **Window/level.** The same drag works out a contrast and bias, and turns
  them into new levels instead: the ends of the colour map lie at
  `s₀ = bias − 0.5/contrast` and `s₁ = bias + 0.5/contrast`; through the
  inverse stretch `t₀ = f⁻¹(s₀)`, `t₁ = f⁻¹(s₁)`; then, from the levels at
  the press, `low′ = low + t₀ · (high − low)` and
  `high′ = low + t₁ · (high − low)`. Contrast/bias is never stored.

How the two compare:
- With a linear stretch they show the same picture. With sqrt, log or
  asinh the same values land on the map's two ends, but the colours in
  between are spread differently: contrast/bias squeezes the map along a
  fixed stretch curve, while window/level redraws the curve between the
  new levels.
- Contrast/bias uses part of the 4096-entry table: at contrast 10 about
  410 entries cover the screen, so a colour step is `(high − low)/410`
  and fine structure in 16- or 32-bit detector data can band.
  Window/level narrows in data units and keeps the whole table.
- Values beyond the start levels: contrast/bias clips them at the
  levels first, so with contrast below 1 they keep the colour of the
  levels' ends. Window/level widens the levels, so they get colours of
  their own. Inside the start levels, a linear stretch gives the same
  picture either way.
- Window/level is ordinary levels: the histogram markers follow the
  drag, Python reads and sets them, and auto levels or Box Levels
  replace them. Contrast/bias stays on top of whatever the levels are,
  as in ds9, and is invisible on the histogram.

Decisions (proposed defaults):
- **Modes.** `NavigationMode` gains `RightDragContrast` ("Right-drag
  contrast/bias", ds9) and `RightDragLevels` ("Right-drag window/level").
  Left-drag still pans and the wheel still zooms in every mode. Four radio
  buttons are too many for the status bar, so the selector becomes a
  combo box "Right drag:" with *Nothing* (today's Wheel zoom), *Zoom*,
  *Contrast/bias*, *Window/level*. The choice is saved (`canvas/rightDrag`;
  today the mode isn't saved). The context menu stays suppressed while
  the right button belongs to a mode.
- **Mapping.** Relative to the press, so a click without moving changes
  nothing (ds9 maps the cursor's absolute position instead). Dragging the
  canvas's full width changes bias by 1, rightwards raising it (the
  colours move to higher values, so the image darkens, as in ds9).
  Contrast changes by a factor of `exp(k · Δy)`, upwards raising it, with
  `k` such that the canvas's full height is a factor of 10; contrast is
  kept within [0.05, 50]. Shift slows the drag to a tenth. Window/level
  starts from contrast 1, bias 0.5 at each press, so it begins at the
  press levels; contrast/bias starts from the stored values.
- **Feedback.** While dragging, the status bar shows `contrast 1.80,
  bias 0.42`, or `low 1180, high 1420 (level 1300, window 240)`. Esc
  cancels the drag and puts back the values from the press. The cursor is
  a size-all arrow, as for right-drag zoom.
- **Inverse stretches** (for window/level), extended past [0, 1] so
  contrast below 1 and biases near the edges work: linear `t = s`; sqrt
  `t = s²`, `−s²` below 0; log `t = (10^(s · log₁₀(a + 1)) − 1)/a`,
  which is defined for every `s` (it tends to `−1/a` as `s` falls, so a
  very low contrast can't push `low` far below the press levels); asinh
  `t = sinh(s · asinh(k))/k`. `a` and `k` are `kLogExponent` and
  `kAsinhSoftening` in `Display.cpp`.
- **Window/level with per-layer levels** (mosaics): the drag changes the
  levels of the layer under the press point, or the current layer if
  there is none; with shared levels, all of them. `ImageView::setLevels`
  can't be used for the per-layer case, since it folds per-layer levels
  back into shared ones; it needs a `setLayerLevels(i, levels)` that
  keeps them. Otherwise a move behaves like dragging the histogram's
  level markers: manual levels win over pending auto levels, and remote
  viewers see the change.
- **Live updates while dragging.** The image redraws on each move, through
  `scheduleRender()` as now.
  - Window/level: the histogram panel's level markers follow the drag
    when levels are shared. With per-layer levels they don't, because the
    panel shows the shared levels (as today, for any per-layer change).
    The histogram itself doesn't change, since the data hasn't. The
    stretched histogram, if shown, is redrawn from a sample on each move
    and exactly on release, as during a marker drag. That needs a flag
    for a canvas drag: today `render()` asks `lut_->levelsDragging()`,
    which is false for a drag on the canvas, so every move would redo the
    exact stretched histogram.
  - Contrast/bias: the levels and both histograms stay as they are; the
    panel's gradient bar and the canvas colour bar redraw with the new
    transform on each move.
- **Contrast/bias storage.** `DisplaySettings` gains `colorContrast = 1`
  and `colorBias = 0.5` (named so as not to clash with ZScale's
  `contrast`), shared by all layers of a frame like the colour map and
  stretch. They're folded into the table in `renderPlane`, so drawing
  costs nothing more. The histogram panel's gradient, the canvas colour
  bar and exported colour bars draw the map with the same transform, so
  they match the image. Saved per file with the colour map
  (`ViewRecord`/`ViewMemory`), carried by Keep View with the colour map,
  and kept when the colour map is changed. *Reset Contrast/Bias* in the
  histogram panel (and a double right-click in that mode) puts back 1
  and 0.5.
- **Remote API and Python** (contrast/bias only; window/level is levels):
  `SetDisplayRequest` and the display state gain `color_contrast` and
  `color_bias`; `set_display(color_contrast=…, color_bias=…)` and the
  display state report them.

Steps:
1. Core: `inverseStretch(Stretch, s)` with the extensions above;
   `contrastBiasLevels(Levels press, Stretch, contrast, bias)`;
   `DisplaySettings` contrast/bias in `renderPlane` and the colour bar
   drawing. Tests: inverse stretches round trip; contrast 1, bias 0.5
   leaves levels and rendering unchanged; with a linear stretch, a frame
   rendered with some contrast/bias matches one rendered at the levels
   `contrastBiasLevels` gives (up to table rounding), which ties the two
   modes together.
2. Canvas: the two modes in `CanvasView` (press, move, release, Esc,
   readout), the "Right drag:" selector and its setting, the layer under
   the press for per-layer levels, *Reset Contrast/Bias*.
3. Saving per file and Keep View; remote API, Python and their tests.
4. Docs: the manual's canvas page (navigation) and levels page
   (contrast/bias versus levels, the banding note), the Python guide.

As written (step 1, 2026-12-24):
- `Display.h`: `inverseStretch(Stretch, s)` (unclamped, extended as
  above), `applyContrastBias(s, contrast, bias)` with
  `kDefaultColorContrast` = 1 and `kDefaultColorBias` = 0.5 (a contrast
  of zero or less, or not finite, counts as 1), and
  `contrastBiasLevels(start, stretch, contrast, bias)`, which returns
  `start` for the defaults, flat levels, a bad contrast or a result that
  isn't finite and ordered.
- `DisplaySettings` (`Render.h`) has `colorContrast` and `colorBias`;
  `renderPlane` folds them into its table, and `displayColorAt(settings,
  s)` gives the same colour for drawing elsewhere. The canvas colour bar
  (and so exported ones) and the "colour map's low end" canvas
  background use it. Nothing sets the fields yet, so nothing looks
  different.
- Left for step 2: the histogram panel's coloured stretched histogram
  (`GradientEditor` colours bins with the bare map, and needs the
  contrast and bias passed in); the gradient editor itself keeps showing
  the bare map, since its stops are edited in map positions.
- Tests in `core.display`: "contrast and bias" (the transform, inverse
  stretches round-tripping and increasing past [0, 1], levels from known
  drags, the ends matching for every stretch, extreme drags finite) and
  "contrast/bias rendering" (a ramp rendered both ways agrees within 2
  per channel inside the start levels, for grey and viridis).

As written (step 2, 2026-12-24):
- `NavigationMode` gained `RightDragContrast` and `RightDragLevels`
  (`isColorDragMode()`). `CanvasView` reports the gesture only:
  `colorDragStarted(frame point)`, `colorDragged(bias added, contrast
  factor)` built up move by move (Shift: a tenth of each move, so
  pressing it mid-drag doesn't jump), `colorDragFinished`,
  `colorDragCancelled` (Esc, or the mode changed) and
  `colorResetRequested` (a right double-click; other modes keep
  double-click = fit). The press is taken after plugin tools have had
  it, as right-drag zoom's is; the wheel and other buttons are ignored
  during the drag, and the context menu is suppressed in both modes.
- `ImageView` applies it (`startColorDrag`, `moveColorDrag`,
  `endColorDrag`, `resetColorDrag`): contrast/bias through the new
  `setContrastBias()` / `resetContrastBias()` (contrast clamped to
  [0.05, 50]); window/level from the press levels with
  `contrastBiasLevels`, writing the shared levels (and the panel's
  markers) or, with per-layer levels, the pressed layer's, or every
  layer's from its own press levels when pressed outside all layers. No
  `setLayerLevels()` was needed: the drag writes `layerLevels_`
  directly. Esc restores the press values. `render()` samples the
  stretched histogram during a window/level drag and the release redoes
  it exactly. A right double-click resets contrast/bias, or applies auto
  levels in window/level mode. `colorDragInfo(text)` feeds the status
  bar's message area.
- The histogram panel has `setContrastBias()`: the stretched histogram's
  coloured bins follow it (`GradientEditor::setContrastBias`), and a
  *C/B* reset button shows while it isn't 1 and 0.5. The gradient bar
  shows the bare map.
- The status bar's Navigation radio buttons became a "Right drag:"
  combo box (*Nothing*, *Zoom*, *Contrast/bias*, *Window/level*), saved
  as `canvas/rightDrag` (`none`, `zoom`, `contrast`, `levels`). The FFT
  panel's views follow it as before.
- Shown in the histogram panel (2026-12-24, asked for after step 2): the
  stretched histogram draws dashed lines at `s₀`/`s₁` and hatches beyond
  them, and its ▲/▼ count the bins whose colour index is clipped to an
  end as well as the samples beyond the levels; the data histogram has
  dashed markers at `contrastBiasLevels(levels, stretch, contrast,
  bias)` where those fall inside the levels; the reset button sits
  beside the stretch selector and reads `C 1.80  B 0.42`.
- Step 3 as written: `fv::ContrastBias {contrast, bias}` in `Display.h`;
  `ViewRecord::contrastBias` (optional), saved as `"contrastBias": [c, b]`
  (refused unless `c > 0`), kept when the file changed like the colour
  map, and part of Keep View's *Stretch and Colour Map*. MainWindow
  captures it from `DisplaySettings` and applies it with
  `ImageView::setContrastBias`. `SetDisplayRequest` fields 12/13
  (`color_contrast`, `color_bias`), `DisplayCommand`/`TargetDisplay`
  `colorContrast`/`colorBias`; the store refuses contrast ≤ 0 or
  non-finite values, and either one alone keeps the other. Python:
  `set_display(color_contrast=…, color_bias=…)` and
  `set_contrast_bias(contrast=1, bias=0.5)`. There is no display
  read-back in the API yet, for these or the other display settings.
- Dragging the dashed markers (asked for with the panel display):
  `HistogramLUTWidget` drag states `EndLow`/`EndHigh`, grabbed on a
  visible marker or with Shift on a level edge (level edges win
  otherwise, so a marker next to an edge needs Shift). The dragged end
  is `s = applyStretch(stretch, clamp((v − low)/span, 0, 1))`, the other
  stays; contrast = 1/(s₁ − s₀), bias = (s₀ + s₁)/2, with s₁ − s₀ ≥ 1/50
  (the view's highest contrast). `contrastBiasChanged(c, b)` goes to
  `ImageView::setContrastBias`. Ends inside the levels only, so this
  never lowers contrast below 1.
- Bias from the panel (asked for after the marker drag): a shaded
  `QwtPlotZoneItem` between the dashed markers, shown while at least one
  end is inside the levels (when both are outside it would cover the
  band and take its levels drag). Dragging inside it (`EndBoth`, or
  Shift inside the band) sets bias = bias at press + s(cursor) − s(press),
  contrast unchanged. Contrast/bias has its own colour, cyan
  `(0, 190, 230)`, for the markers, the region and the stretched
  histogram's lines and hatching, apart from the levels' orange.
- Manual: canvas.md (the Right drag choice) and levels.md ("Window/level
  drag", "Contrast and bias").

### Keep View
View ▸ Keep View carries the window's view, plane, levels, stretch and
colour map, layers shown, trims, orientation and world settings (each a
part that can be left out) to the next HDU, mosaic layer or target, for
A/B viewing; Image ▸ Swap with Previous blinks between the last two. See
§8, Target settings and Keep View.

### Settings and memory between runs (written)
Before this, what FVoyager kept between runs was uneven: preferences under
ad-hoc QSettings keys, five plugins writing their own, and nothing about
*what was shown* or the window's layout.

Two kinds of thing are kept, in two places:

**Preferences** (few, small, global).
- The application's: the choices in File ▸ Settings are in
  `fvoyager.toml` (§10, Configuration; before that in QSettings). State
  the window keeps for itself (`view/keep`, `view/worldAxes`,
  `canvas/rightDrag`, `roi/shape`, `views/…`, `export/…`, `levels/…`)
  stays in QSettings.
- Each plugin gets its own group through the SDK:
  `PluginHost::settings(plugin)` returns a `PluginSettings` (`value`,
  `setValue`, `remove`, `keys`) scoped to `plugins/<plugin id>/`, so
  plugins never see or clash with each other's keys and need no QSettings
  of their own. The host is shared, so it is handed the plugin
  (`*this`): `PluginManager` tells the host each plugin's id from its
  metadata before `initialize`. QVariant values, as QSettings. The four
  plugins that save today move to it, reading their old keys once and
  removing them.
- The window's layout and geometry (`saveState`, `saveGeometry`) are saved
  on quit and restored at start-up, under `window/…`. View ▸ Panels ▸ Reset Panel Layout
  goes back to the default, as now.

**Memory of what was shown** (many entries, keyed by file): a store of its
own, `fv::ViewMemory` in fvcore (Qt Core's JSON; headless and testable).
- **Where:** one JSON file per remembered data file in the application's
  data directory (`QStandardPaths::AppDataLocation`/`views/`), named by a
  hash of the file's canonical path. It holds the path, the file's size
  and modification time when last shown, the time it was last shown, and
  one `ViewRecord` per entry, by the window's record keys (`hdu:<n>`,
  `entry:<name>`, `mosaic`).
- **What:** a whole `ViewRecord` (view, plane, levels, stretch and colour
  map, layers shown, and `FrameSettings`). Levels and layers go by layer
  name, as in the records now.
- **When:** written when the window leaves an entry (`leaveShown`), when the
  file closes and on quit; read when a file opens, filling the window's
  records for it, so returning to an entry after a restart is like
  returning to it within a run (Keep View applies as usual).
- **A changed file** (other size or modification time): its trims, turns
  and world settings still apply (they describe the instrument, and parts
  that no longer fit are dropped as with Keep View: §8), but its view,
  plane and levels are dropped; the status bar says so.
- **Pruning:** at most 1000 files or 1 year since last shown (oldest go
  first), checked at start-up. A remembered file that cannot be found is
  kept (it may be on a disk not mounted now) until the year is up. Settings ▸ *Remember how files were shown*
  (on by default) turns it off, and *Forget All* empties the store. Paths
  are kept on this computer only.
- **Plugins** keep their own per-file memory in the same store, through
  the SDK: `PluginHost::memory(plugin)` returns a `PluginMemory` with
  `value(key, scope)`, `setValue(key, QJsonValue, scope)` and
  `remove(key, scope)`, where `scope` is `Entry` (the HDU or mosaic on
  screen) or `File` (the whole file). It is kept in the file's JSON under
  `plugins/<plugin id>/` (`file` and one object per entry key), so it is
  pruned and forgotten with the file. `available()` is false while no
  local file is shown (a remote target) or memory is off; the host's
  `shownEntryChanged()` signal says when the `Entry` scope changes, so a
  plugin reloads then. The usual pattern: per-file memory when there is
  some, else the plugin's global settings (CCD Regions: the geometry
  saved for this file, else the last one used). A changed file keeps its
  plugin memory; `PluginMemory::fileChanged()` tells the plugin, which
  decides.
- **Not remembered:** remote targets. Their names are chosen by scripts and
  reused for unrelated data from one run to the next; a script that wants
  settings back sets them (`set_trims`, `set_world`, ...), and a server's
  targets keep theirs on the server for as long as it runs. Nor files on a
  server (they would need the server's own store; later, if wanted).
- **Many files of one instrument** (a new file each night) are not served
  by per-file memory: instrument profiles (milestone 6) give default trims,
  turns, world map and layout for every file they match, and per-file
  memory then only holds what the user changed.

Order of work: (1) JSON for `ViewRecord` and `FrameSettings`, and
`ViewMemory` (load, save, prune, forget) with a unit test; (2) the window
reading and writing it, the Settings dialog options; (3) `PluginSettings`
and `PluginMemory` in the SDK, the four plugins moved to their settings
and CCD Regions to per-file memory; (4) the window layout. Open question:
whether the view should be kept when only the window's size changed
between runs (it is: the record holds the rectangle shown, which the
canvas fits to the window as for a record within a run).

As written (steps 1–2):
- `fv::ViewMemory` (core, `ViewMemory.h`) with `core.view_memory`. Files
  are named by the SHA-1 of the canonical path and written atomically
  (QSaveFile); a file that cannot be found is kept until its year is up.
- The window holds a file's records in its `FileState`, one per path,
  loaded from `ViewMemory` on first use, so opening a file again works
  like coming back to it within a run. They are written, with what is on
  screen, whenever the window leaves one of the file's entries
  (`rememberEntry`) and on quit (`rememberAll`).
- A changed file: the status bar says its view and levels were not
  restored.
- Settings ▸ Memory: *Remember how files were shown* (`files.remember_views`;
  off reads and writes nothing, and leaves the store as it is), the count
  of files remembered and *Forget All* (asks first; also drops this run's
  records of the open files). The store is pruned just after start-up.

As written (step 3):
- `fv/ui/plugin/PluginSettings.h`: `PluginSettings` (`value`, `setValue`,
  `contains`, `remove`, `keys`, `adoptGroup`) and `PluginMemory`
  (`available`, `value`, `setValue`, `remove`, `fileChanged`). Writers are
  const: they change QSettings or the host's memory, not the object.
  `PluginHost::settings(*this)` and `memory(*this)` hand them out; instead
  of a `Plugin::id()`, which would change the plugin interface's layout,
  `PluginManager` calls `PluginHost::registerPlugin(plugin, id)` before
  `initialize`, and the host looks the plugin up. Asking for a plugin the
  host was not told of throws `std::logic_error`.
- `PluginMemory` reads and writes the plugins' part of the shown file's
  `FileState` through four new `Backend` functions; it is saved with the file's records.
  `shownEntryChanged()` follows each `enterShown`, closing the file, Forget
  All, and turning memory on or off.
- Archon and CCD Regions already saved under `plugins/<id>/`, so their
  keys carry over as they are; SpaceNavigator (`spacenav/…`) and FFT
  (`fft/showSecond`) adopt their old groups on first start.
- CCD Regions keeps its settings (as its remote `get` gives them, without
  the layers) per file in the `File` scope. A change is saved both as the
  last used and for the open file; on `shownEntryChanged` it takes the
  file's own, else the last used, without saving either.
- Targets plugins make from a file entry: `PluginHost::showTarget(command,
  TargetMemory::OfShown)` ties the target to the entry shown (or to the
  entry a target shown was made from), until the file closes or the
  target goes. While it is shown, `PluginMemory::entry()` is
  `"<entry>/<target>"` (e.g. `hdu:0/archon`): the Entry scope is the
  target's own, the File scope the file's. (A Python client replacing such
  a target keeps the tie; rare, not handled.)
- Archon remembers each split in the file's memory (File scope,
  `splits/<entry>`: configuration text, origin and options). With *Split
  again* (a preference, on by default) the first time an entry is shown
  after the file opens, a frame split before is split again with them;
  going back to the frame afterwards shows the frame.
- CCD Regions keeps its settings in the Entry scope on such a target (the
  taps are other images than the frame), else in the File scope.

As written (step 4):
- `window/geometry` (`saveGeometry`) is restored in the constructor,
  before `show()`; `window/state` (`saveState(kLayoutVersion)`) once the
  event loop runs, just after the default layout for *Reset Panel
  Layout* is taken, so plugin docks (loaded in the constructor) are
  placed too. Bumping `kLayoutVersion` makes `restoreState` refuse old
  layouts.
- Both are saved in the destructor, after the file's memory and before
  plugins shut down, with folded dock areas unfolded first. Runs where the
  event loop never ran (`--list-plugins`) save nothing.
- Docks the saved layout does not know (a new plugin) keep their default
  places.

### Several views in one window (written)
*Planned and written 2026-12-24.* The plan comes first; "As written" below
says what was built and where it differs. Like ds9's frames: more than one image
view in a window, each showing its own image, e.g. `flat1`, `flat2` and
`math (flat1)` together, or two exposures blinked. Flexible in how the
views are arranged, and switchable at any time; a view can also be detached into a window of
its own.

**Arrangements** (Window ▸ Arrange; per window, remembered between runs; with one view either shows just it):
- *Tiled:* all views in a grid, the grid chosen from the count and the
  area's shape, or forced to one row or one column. Splitters between
  them can be dragged; *Even Out* resets them.
- *Tabs:* one view at a time with a tab per view along the top. *Blink*
  (Window ▸ Blink, B is taken: Ctrl+Shift+B) steps through the views on
  a timer (0.5 s by default, set in the Blink submenu); any key or click
  stops it. Tabs can be dragged into a new order, which blinking follows.
No MDI sub-windows (decided 2026-12-24): free-floating views go to
their own top-level windows instead.

**Detached views.** Window ▸ Detach View (or a view's caption button)
moves the view into a top-level window of its own, e.g. on a second
screen; *Attach* (its caption button, Window ▸ Attach View, or closing
that window) puts it back into the area, in the arrangement in force.
- A detached window holds just the view and its caption: no menus or
  panels. Clicking it makes it the current view, and the main window's
  panels, menus and shortcuts act on it, as for any view (shortcuts are
  window-wide on both: the detached window forwards its key presses to
  the main window's actions).
- Its size, position and screen are remembered per view name for as
  long as the view lives, and in the settings for the next detach.
- Quitting from the main window closes detached windows; closing a
  detached window attaches its view rather than closing it.
- Locks, blink and the Python API treat detached views like the others;
  Blink steps through attached views only.

All arrangements hold the same view objects: switching arrangement, or
detaching, reparents the views' widgets (plain `QWidget`s; the canvas
has no OpenGL context to lose) into a grid of splitters, a tab bar over
a `QStackedWidget`, or a top-level window. A view's zoom, pan and
settings survive the move.

**Views.**
- A view shows one image: a target (§8), and so, after step 1 below,
  any opened file. Its own state: what it shows and its history (Swap
  with Previous, Ctrl+B, blinks within a view as now), Keep View and its
  parts, the canvas (zoom, pan, crosshair), the active canvas tool. Per
  image state (levels, colour map, trims, turns, world, ROIs, regions)
  stays with the image, as target settings and records do today, so two
  views of one image share it, and a change in one shows in both.
- *The current view* is the one last clicked or focused, marked by a
  thin highlight-coloured border (no border with one view). Every panel
  follows it: histogram and levels, HDU list, Layers, Header, Regions,
  ROIs, Targets (the shown target is marked per view: bold for the
  current view's, a view number for the others), and plugins.
  Shortcuts and menus act on it.
- *Names:* views are numbered `1`, `2`, … in creation order; a view can
  be renamed. In Tiled, and when detached, each view has a small caption (its
  name and image, e.g. `2 · flat2`) with a close button; in Tabs the tab
  is the caption.
- *Making views:* Window ▸ New View (Ctrl+Shift+N; a copy of the current
  view, same image and zoom), *Show in New View* on a target's or an
  HDU's right-click menu, dragging a target from the Targets panel or a
  file from the desktop onto the area's edge (onto a view: shown in
  that view). Opening a file (File ▸ Open, a drop) shows it in the
  current view, as today.
- *Closing:* Window ▸ Close View (Ctrl+W, a view's caption button). The
  last view cannot be closed. Closing a view does not close its image:
  targets stay in the Targets panel.
- *Between runs:* the arrangement, the lock settings and the blink
  interval are kept. Views are not: like targets, the window starts with
  one view (a session file that restores views and targets could come
  later).

**Linking** (Window ▸ Lock, ds9's Lock menu; each a checkable entry, all
views or none):
- *Pan and Zoom*, in pixels or in world coordinates (a submenu: Off /
  Pixels / World). World needs every view to have world coordinates;
  views without them do not follow, with a note in the status bar.
- *Crosshair* (the cursor position marked in every view; in world
  coordinates when Pan and Zoom is World).
- *Levels* (the numbers), *Colours* (colour map, stretch, contrast/bias),
  and *Plane* (cube slice).
- Locks apply as the current view changes, and to a view when it joins.
  Keep View (§8) is the one-view version for paging, and works per view
  beside locks.

**Panels and plugins.** `PluginHost` keeps one host for the window;
`imageView()`, `canvas()`, `frame()` and the rest answer for the current
view, and a new signal `currentViewChanged()` comes before the usual
`dataChanged()` / `roisChanged()`, which the host re-emits for the current
view only. Existing plugins then follow the current view without change;
a plugin that wants every view (a crosshair readout of all views) can
list them with a new `views()`. Canvas tools (cut lines, ROIs) are
installed on every view and act where they are used; a cut line belongs
to the image it was drawn on.

**Python and the remote API.**
- `v.views()` lists views: name, image shown, whether current.
  `v.new_view(target=None)`, `v.close_view(name)`, `v.show_in(view,
  target)`, `v.current_view`; `v.arrange("tiled" | "tabs")`,
  `v.detach(view, on=True)`, `v.lock(pan="world", levels=True, …)`, `v.blink(on, interval)`.
- `v.show(..., view="2")` shows the target there as well as storing it;
  without `view`, as today (the current view).
- Events gain a `view` field (cursor, clicks, ROI changes), empty for
  events not about a view.
- A new `views` request with one message per action; the viewer
  answers it, `fvoyager-server` answers "unsupported" (it has no window).

**Steps.**
1. **Every opened file a target** (§8, Files as targets). With views,
   the window's one special open file stops making sense: two views
   could not each show a file. So it goes first: File ▸ Open makes (or
   replaces) a target that holds its `ImageFile`s; the HDU list, tables,
   header-only entries, Python names and per-file memory belong to the
   target; *Add to Targets* becomes *Duplicate*. A big change to
   `MainWindow`, but the targets-from-files work (Ctrl+M, HDU list, Open
   Whole Exposure on targets) has done much of it.
2. **A view object:** `ImageView` plus the per-view state now in
   `MainWindow` (what is shown, history, Keep View, tool) moves into
   `View`; the window holds a list with one entry and a current one.
   No change a user sees.
3. **The view area:** the three arrangements and detaching, New / Close / Next /
   Previous View, captions, the current-view border, panels and the
   plugin host following the current view, drag and drop of targets.
4. **Linking and blink.**
5. **Python and the remote API.**

*As written (steps 1–5):*
- **Step 1, every opened file a target (2026-12-24).** There is no
  special open file any more. File ▸ Open / Open Mosaic, a drop and a
  start-up argument all go through `MainWindow::openFiles(paths,
  asMosaic, replace)` (`src/app/MainWindowFiles.cpp`), which makes a file
  target named after the file's stem ("stem +N files" for several);
  opening a file already open shows its target again. The open dialog
  has a remembered checkbox (QSettings `open/asTarget`), "Open as a new
  target, keeping what is open"; unchecked (and for a drop, by the
  *Dropped files* setting), the file target in the current view is
  closed afterwards unless another view shows it, so memory stays flat.
  The dialog is Qt's own, since native ones take no extra widgets.
  - Per file path (a mosaic's first file) `FileState` holds the entry
    records ("hdu:N", "entry:EXTNAME" when unique, "mosaic"), plugins'
    memory, the profile chosen by hand, the untrimmed flag and a lazily
    opened `ImageFile` for plugins and profiles. It is loaded from
    `ViewMemory` on first use and saved as entries are left
    (`rememberEntry`, skipping untouched records) and on quit
    (`rememberAll`). Switching entries of a file target
    (`reloadFileTarget`) behaves as the old open file did: each entry
    loads its own settings unless Keep View carries them, same-sized
    entries keep zoom and pan, and Swap with Previous returns to the
    previous entry (`previousEntry_`).
  - A file with no image (only tables) is a target with an empty frame;
    `showFileWithoutImage` shows its HDU list, header and Table plugin
    (a server's: its HDU list and header, from the server).
    `TargetStore::entryToOpen` is the one rule for what a file opens as,
    for the window, file targets, clients and `fvoyager-server`: the entry
    named, else all its images as one frame (not for File ▸ Open), else
    its default image, else its first table.
    Plugins reach the shown target's file through `pluginFile`, and
    `checkPluginFile` sends `notifyFileChanged` when it changes.
  - Image ▸ *Add to Targets* became *Duplicate Target* (Ctrl+Shift+T);
    *Set Python Name…* and the "(file)" list entry are gone, since
    Python reaches files by their target names. Any number of views can
    show one file target (`releaseFileFromOtherViews` is gone).
  - In fvcore the window-frame hooks went: `TargetStore`'s
    `WindowFrameSource`, `windowFrame()`, `fileRegions()` and the file's
    ROIs and regions, with their branches in `targets()`, `data`,
    `viewOf`, `setView`, frame settings, regions and math. `ViewInfo`'s
    `file` field is reserved (field 3), and Python's `WindowView` has no
    `file`.
- **Arrangements:** Tiled and Tabs only (no Single, decided 2026-12-24:
  with several views, one at a time is what Tabs is); both are greyed
  out with fewer than two views in the main window, where either shows
  just the one view (no captions, no tab bar). Detached views as planned.
- **Code:** `ViewArea`/`ViewPane` (`src/app/ViewArea.*`, tested in
  `ui.view_area`) arrange `ImageView`s and hold one levels panel stack
  (`ImageView::takeLevelsPanel`). `MainWindow` keeps its members about
  what is shown (shownKey_, trims_, baseRegions_, …) for the current
  view and swaps them with the others' `ViewState` on a switch
  (`MainWindowViews.cpp`: `exchangeViewState`, `viewSwitched`,
  `refreshShownPanels`); signals from views act only for the current one
  (`connectView`). The store's displayed target follows the current view
  (`RemoteController::adoptDisplayed`); other views showing a target get
  its new frames (`targetDataChanged`). `PluginHost::setImageView` moves
  plugins' canvas tools to the current canvas and emits
  `currentViewChanged`; a click is `PluginHost::canvasClicked`.
- **Two HDUs side by side:** a target shows one image, so views of one
  target show the same HDU (decided 2026-12-24; per-view entries would
  make a target's image depend on the view asking). The HDU list's
  right-click ▸ *Show in New View* makes that entry its own target in a
  new view.
- **Views of one target** share levels, stretch, colour map and
  contrast/bias live (`syncDisplay` applies them to views whose
  `ViewState::target` is the current one, whatever the levels and
  colours locks), unless Lock ▸ *Same Target: Levels and Colours*
  (`ViewLocks::sameTarget`, proto `ViewLocks.same_target` field 6,
  optional, unset = on; QSettings `views/lockSameTarget`) is off: then
  each view of it keeps its own, as views of different targets do.
- **Python:** `show(..., view="2")` makes that view current first, so only
  it shows the target; `TargetChanged.view` (field 3) names the current
  view on DISPLAYED (`RemoteController::setCurrentViewSource`), and
  Python's `Event.view` carries it.
- **Plugin overlays on every view:** `CanvasTool::snapshot(target)` gives a
  copy that only draws what belongs to that target
  (`CanvasView::addOverlay`, owned and drawn by the canvas, no input).
  Every view but the current one gets a fresh one when the current view
  changes and whenever a tool redraws (`CanvasTool::redrawn`,
  `Backend::otherViews`). The cut-line plugin implements it; its lines
  are drawn without handles there.
- **Plugins and targets that are not shown** *(2026-12-26)*:
  `PluginHost::targets()`, `shownTarget()` and `target(name)` give any open
  target as it would be shown (`TargetStore::frameAsShown`: trims and turns
  applied) with its plane and ROIs. `targetStamp(name)` changes with the
  content, so a plugin measures again only what changed on
  `targetsChanged()`. Cut lines and histograms can be kept to chosen
  targets this way (`fv::ui::TargetPicker`), at the same pixel coordinates
  in each: no matching by detector pixel, decided for consistency. A closed
  target keeps its last curve. Following the view is the default. Python
  cannot choose the targets yet.
- **Not yet:** restoring views between runs (which targets they showed
  would mean reopening files: a session, left for a decision), and
  `PluginHost::views()` for plugins that want every view.
- **Remote API:** `ViewsRequest` (Request 39) with one action per message,
  `ViewsReply` (Reply 30); `TargetStore::setViewsHandler`, Unsupported on
  the server. Python: `views()`, `new_view()`, `close_view()`,
  `show_in()`, `set_current_view()`, `arrange()`, `detach()`,
  `rename_view()`, `lock()`, `blink()` (`WindowView`, `WindowViews`).

**Menus.** The View menu has grown to 25 entries plus plugin panels, and
the File menu mixes files, targets, export and regions. Reorganised
before views add a menu of their own (as step 0, a small change on its
own; the manual's menu paths change with it):

| Menu | Holds |
|---|---|
| **File** | Open…, Open Mosaic…, Open as Targets…, Add Files as Layers…, Open Whole Exposure; Connect to Server…; *Export* ▸ Image…, Copy Image; Settings…; Quit |
| **Image** (new) | what is shown: Show All HDUs as Mosaic (Ctrl+M), Next / Previous Image HDU, Swap with Previous; *Orientation* ▸; World Coordinates…; *Profile* ▸; Duplicate Target (was Add to Targets) |
| **Region** (new) | Draw ROI, *ROI Shape* ▸; Import Regions…, Export Regions…, Remove Added Regions |
| **Tools** | canvas tools and plugins' tools (Box Zoom, Levels from Box, Draw Cut Line, …), Image Math |
| **View** | Zoom to Fit; *Axes* ▸; Keep View, *Keep View Parts* ▸; *Panels* ▸ (every panel's entry, grouped: image (HDU List, Layers, Header), regions (Regions, ROIs, Cut Lines, CCD Regions), data (Targets, Servers, Image Math, Table), plugins; then the collapse entries and Reset Panel Layout); *Diagnostics* ▸ Show Pyramid Tiles |
| **Window** (new, with step 3) | New View, Close View, Next / Previous View; Detach / Attach View; *Arrange* ▸ Tiled, Tabs (Grid, One Row, One Column, Even Out); *Blink* ▸; *Lock* ▸ |
| **Help** | Plugins…, About |

Every shortcut stays as it is, so moving entries into submenus costs
nothing for keyboard use. Plugins keep `addToolAction` (Tools) and
`addDock` (View ▸ Panels, in a group the plugin names: a new optional
`group` argument, "plugins" by default).

*Menus as written (steps 0 and 3):* as the table. The menu bar is File,
View, Image, Region, Tools, Window, Help. Plugins name their panel's group with `ui::PanelGroup` (Image,
Regions, Data, Analysis, Devices) in a new `PluginHost::addDock`
overload; the old one means Analysis. Cut Lines and CCD Regions are in
Regions, Table in Data, Archon and SpaceNavigator in Devices; a group's
title shows once a panel joins it. Image Math stays in Tools as well as
under Data. Box Zoom moved from View to Tools; *Keep View Parts* is now
*Keep View &Parts* and Export Regions *&Export Regions…*, to avoid
duplicate mnemonics.

### Docks
HDU List (HDF5 and MATLAB files as a tree), Layers, Header, Regions, ROIs,
Targets, Servers, Image Math and the plugins' panels. Planned: the Python
console and the node editor.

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
- Nodes whose ports follow a parameter: Image Math (§7) has one input
  port per label in its expression, and its recipes are node types; its
  expression is edited with the same `ExpressionEdit` as in the panel.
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
  relative to the executable: the build tree's `../lib/fvoyager/plugins`,
  then the install's `<LIBDIR>/fvoyager/plugins`, `plugins` on Windows.
  The install-relative paths (plugins, profiles, and the RPATHs of the
  executables and plugins) are worked out at configure time from
  GNUInstallDirs' full paths (`fv_relative_dir` in the top
  `CMakeLists.txt`), not assumed to be `../lib`, so any layout works: a
  multiarch or absolute `LIBDIR`, or a deeper `BINDIR`. They stay
  relative, so an install can be moved. "The executable" is
  the real file with symlinks followed (`PluginManager::executableDir()`,
  also used for the shipped profiles), so a link such as
  `~/.local/bin/fvoyager` into a build tree finds them. The first plugin
  with a given id wins. Libraries are never unloaded.
- **Dock areas** (`src/app/DockAreas.h`): the window tabs its docks by
  area at start-up (left: tabs along the West edge; bottom: header, ROIs,
  plugins) and snapshots `saveState()` once shown; View ▸ Panels ▸ Reset
  Panel Layout restores that snapshot and re-shows the docks that were
  open. `DockAreas` folds an area KDevelop-style: a click (press and
  release without a drag) on the current tab of a dock area's tab bar —
  the QTabBars QMainWindow makes, watched as they are polished and mapped
  to docks by title — hides the content of every open dock there, swaps
  the title bars of tabbed docks for empty widgets (the tab strip stands
  in) or makes a lone dock's title vertical on the sides, and
  `resizeDocks` shrinks the area; a click on any tab, a lone dock's title
  or its View menu entry unfolds it at the remembered sizes. A dock shown
  by the program into a folded area is folded too; one moved or floated
  out is unfolded and forgotten.
- **PluginHost** (`fv/ui/plugin/PluginHost.h`): what is shown (frame,
  plane, visible rectangle, ROIs, a display name) with signals
  (`dataChanged`, `displayChanged`, `viewChanged`, `roisChanged`,
  `cursorMoved`), and places to add things: `addDock` (listed in View ▸ Panels,
  tabbed with the ROIs dock at the bottom or the HDU dock on the left), `addToolAction` (Tools menu and
  toolbar), `addCanvasTool`, `addRemoteMethod`. The shown target's file and the
  entry picked in its HDU list: `file()` (an `io::ImageFile`; null when the
  target did not come from a file here), `selectedEntry()`, with `fileChanged` and
  `entrySelected(entry)` (emitted for every pick, images and tables).
- **Targets from plugins:** `showTarget(ShowCommand)`, `setTargetDisplay`,
  `displayTarget`, `closeTarget`, `hasTarget` go through the same target
  store as the remote API, so a plugin's output gets the viewer's levels,
  stretch, colour-map and ROI tools and is readable from Python.
  `ShowCommand::display = false` adds or updates a target without putting
  it on screen (the FFT plugin keeps `fft.*` current this way and only
  shows one when asked).
- **Data series:** a plugin publishes 1-D data (`fv::Series` in the core) with `addSeries(id, title, section, fetch)` — fetched
  lazily — and `notifySeriesChanged(id)`; others list them (`seriesList`,
  `seriesListChanged`), read them (`series(id)`) and follow them
  (`seriesChanged`). `requestSeries(id)` asks whichever plugin handles
  `seriesRequested` (the FFT plugin) to act on one, returning false if none
  does. The cut-line plugin publishes `cutline:<name>`, the histogram
  plugin `histogram`, Overscan its profile, and the Table plugin a column.
  A `Series` has a title, two quantities (name and unit), values, and
  positions of one of three kinds: a start and a step, a list in any order,
  or the edges of bins. It may have errors of both, points to leave out, and
  details of each point (which exposures it came from). The numbers are
  shared doubles that are not changed once made; `SeriesValues::image()`
  gives the same memory as a `dip::Image`. What needs equal steps asks with
  `equalStep()` or `equalSamples()`: the FFT panel refuses a series without
  them.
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
- **Plot navigation:** `fv::ui::PlotNavigator` gives a plot (every `SeriesPlot` has one) the
  image's wheel zoom (Ctrl, Shift: one axis) and the
  levels histogram's mouse handling (right-drag zoom about the press point,
  per axis; left-drag scroll; right-click menu with Reset Zoom; double-click
  reset), working through the scale maps so log axes zoom evenly. A
  rubber-band mode (box zoom with a Zoom Back history, right-drag scroll)
  is chosen from the same menu; the mode is global and saved
  (`plots/navigation` in QSettings).
- **Bundled plugins** (`plugins/`, `fv_add_plugin()` in
  `cmake/FVPlugins.cmake`, `FV_BUILD_PLUGINS`): *cutline*, *histogram*,
  *fft*, *table*, *overscan*, *spacenav*, *ccdregions* and *archon*,
  written against the SDK only. Measurements live in fvcore
  (`fv/core/Analysis.h`: `frameValues`, `valueHistogram`, `autoBinCount`,
  `lineProfile`; `fv/core/Fourier.h`: `frameRaster` resamples a frame or an
  area of it onto the frame pixel grid, `fft2D`/`fft1D` wrap DIPlib's FFT
  with mean subtraction, windows and a centred zero frequency) so the
  remote API and later processors can share them.
- **Power spectra and autocorrelation** (`frameSpectral` for frames,
  `seriesSpectral` for series, both over one `estimate()` in
  `Fourier.cpp`): the two-sided PSD, normalised to integrate to the
  variance, or the autocovariance, from one periodogram or by
  Welch's method (Bartlett's is that without window or overlap),
  combining the segments by mean or median. The PSD
  divides |FFT|² by the sum of the squared window over the pixels with
  data, so gaps do not lower it. The autocovariance is the inverse
  transform of the zero-padded PSD (1.5 segments, so lags to half a
  segment do not wrap) divided by the same for the window and the mask of
  pixels with data, which makes each value the mean over its pairs. The
  median is taken of the segments' power and corrected for its bias as in
  SciPy; the autocovariance with a median is the transform of that PSD.
  `frameSpectral` reads one row of segments at a time through
  `frameRaster`, so an average has no size limit. A server computes it
  itself (`get_spectral`, `FrameServer::spectral`) and sends one segment's
  size, which must be within the raster limit (8 M values). Segments run
  on up to 8 threads and are added in order, so results do not depend on
  the machine: about 4 to 8 s for 48 M pixels with half overlap. The
  viewer waits 20 s for a server, so a larger mosaic there may need
  no overlap or an ROI. Python:
  `Viewer.psd()`/`autocorrelation()` through the panel,
  `Target.psd()`/`autocorrelation()` without a window. DIPlib 3.6.1
  swaps the highest positive and negative frequencies of a real image
  along an odd-sized axis; `transform()` in `Fourier.cpp` gives it complex
  input there.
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
- **Plot plugin** (`plugins/plot`, P): curves of 1-D data (`fv::Series`)
  over one another in a `fv::ui::SeriesPlot`, with a list to show, rename,
  colour, style and remove them. `PluginHost::plotSeries(series)` adds one
  (`plotRequested`; false without the plugin): the Table panel's *Plot…*
  sends columns this way. The series the others offer (`seriesList`) are
  listed as well, unticked, under the `section` each was added with, but
  only those their own panel has made (`setSeriesMade`): Histogram and
  Overscan compute when asked, which FFT and Python use, and ticking a curve
  must not be what creates it. One ticked stays listed while it has no data. One is
  read when it is ticked, and again on `seriesChanged` while the panel is
  visible; *Keep Copy* makes a curve that does not follow. A plugin whose own
  panel is hidden must still announce changes and compute when asked.
- **One plot widget:** every plugin panel with a plot of 1-D data (Plot,
  Cut Lines, Histogram and its Fit dialog, Overscan, FFT) draws it with
  `fv::ui::SeriesPlot`, in `fvui`, and keeps to itself only what is its own:
  its controls, markers, the fit range, the point marked on the image. The
  widget has lines, steps, points, crosses and sticks with error bars, linear
  or logarithmic axes, `PlotNavigator`'s navigation, a legend,
  `pointHovered` with a ring drawn over the canvas (`setPointTracking`), and
  `text()` and `saveCsv()` for copying and CSV. Lines are thinned to the first, lowest,
  highest and last point per column of pixels, points to one per pixel.
  What cannot be shown is said (`note()`). A curve marked `selected` is
  thicker and on top while others are shown; *Grey Others*
  (`greyOthersAction()`, one choice for every plot, saved as
  `plots/greyOthers`) draws the rest in grey, except those marked `alone`,
  such as a fit. While their dock can be seen (`visibilityChanged`: a
  floating one can, one behind another tab cannot), Histogram and Cut Lines
  grey the same ROIs and lines on the image
  (`CanvasView::setGreyRois`, `Tool::setStandOut`); only the drawing
  changes, not their colours.
- **One list of curves:** `fv::ui::CurveList` (swatches, colours, selecting
  several, Delete) is the list in Plot, Cut Lines and Histogram; each fills
  it with its own entries. Of several selected lines or histograms one is the
  main one (`mainItem()`), for what only one can have: handles on the image,
  the line below the plot, a fit.
- **Several histograms:** the panel keeps a result for each source counted
  (the image, the view, each ROI) and recomputes only those out of date
  that are plotted or the main one, so panning does not count the whole image
  again. Each made is offered as `histogram:<source>`; `histogram` is the
  main one, for FFT and Python, never listed by Plot. Deleting one leaves its ROI
  alone. *Density* divides by every pixel counted, those outside the range
  included, and the bin width; it is only how counts are shown, so fits and
  Python's `counts` stay counts.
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
  The axis swizzle is from published report layouts; the Windows path has
  been checked with a real device. Settings in QSettings `plugins/spacenav/…`; `spacenav.get` /
  `spacenav.set` remote methods (`backend` is `spacenavd` or `rawinput`).
- **Trimming by regions** (not a plugin; `fv/core/Trim.h`): Regions panel ▸
  *Show Only* / *Trim Off* set the layers' crops — the same mechanism a
  DETSEC mosaic uses to hide overscan — so pixels stay in the data.
  `applyTrims` runs a list of steps (`Trim{mode, region name}`) from the
  layers' crops as shown before trimming: Show Only crops a layer to the
  bounding box of the named regions on it; Trim Off cuts the region off the
  edge it touches, keeping the larger part (`trimOff`; impossible inside
  the image). Header regions of a mosaic carry their `Region::layer`, so
  each layer is trimmed by its own section, not a neighbour's section that
  overlaps its hidden pixels; frame-wide regions (ROIs) are clipped to what
  each layer showed. The steps are kept per target (§8, Target settings and
  Keep View) and per file entry (§5). MainWindow re-applies
  them whenever regions are refreshed (new HDU, mosaic, target, ROI moved),
  and remembers the untrimmed crops per document so re-trimming starts from
  them. Python reads and sets them with `trims()` and `set_trims()`.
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
  `measured/<i>`, `rejected/<i>` per layer. Its "auto" region is the
  header's BIASSEC, else the CCD Regions plugin's "serial overscan", else
  another overscan-like header section; "region:<name>" picks any region
  a plugin added, and its "image area" stands in for a missing DATASEC.
- **CCD Regions plugin** (`plugins/ccdregions`): the layout is plain C++
  (`CcdLayout.h`, unit-tested in `tests/test_ccd_layout.cpp`): from the
  serial/parallel prescan, image columns × rows and binning along the
  image's x and y (physical pixels, divided and rounded down) and the
  readout corner, count from
  that corner along x (serial prescan, image, serial overscan = the rest)
  and y (parallel prescan, image, parallel overscan = the rest); serial
  regions span the image rows, parallel ones the image columns. With the
  serial register along y (`serialAlongY`, `serial_axis="y"`) the same is
  done on the transposed image — width and height, x/y binning swapped,
  the bottom-right and top-left corners exchanged — and the sections are
  swapped back. The panel
  computes this per layer of the frame shown (corner per layer name,
  default one for all, in each layer's own pixels; the table shows and
  takes each layer's corner as it appears on the canvas, mapped through
  `toFrame` by `shownCorner`/`ownCorner`), on `dataChanged` and setting changes, and hands
  the regions — in frame coordinates, `layer` set for mosaics, source
  "ccd", or "profile" for a readout from an instrument profile — to the window with `PluginHost::setPluginRegions("ccdregions",
  …)`, only when they changed. The host API: plugins own lists of regions
  per owner name; `MainWindow::refreshRegions` appends them to the header
  sections and ROIs of whatever is shown (files and targets), so trims and
  the region list treat them like header sections, and emits
  `roisChanged`; `PluginHost::pluginRegions()` reads them all back.
  Settings persist in QSettings (`plugins/ccdregions`). Python:
  `call_plugin("ccdregions", "get"|"set")` → `Viewer.ccd_regions`.
- **Archon plugin** (`plugins/archon`): splits a frame saved by the Archon
  GUI (all taps of the controller in one image, no header saying where)
  into one layer per tap, from the controller configuration. The core is
  plain C++ (`ArchonConfig.h`, no Qt or DIPlib; `tests/test_archon.cpp`):
  `parseAcf` reads the INI file (keys upper-cased, quotes and whitespace
  stripped, lines before a section header count as [CONFIG] so pasted
  lines work); `readConfig` takes `TAPLINES`/`TAPLINEn` (`ADnd`, n 1–16,
  or `AMnd`, n 1–72; d = L or R: each line starts at the left or right
  edge of the tap's block; gain, offset), `PIXELCOUNT`, `LINECOUNT`,
  `FRAMEMODE` (0 top, 1 bottom, 2 split) and `SAMPLEMODE` (1 = HDR) from
  [CONFIG] only — the [MODE_*] sections are camerad's, which the Archon
  GUI does not use. `frameLayout` puts the taps side by side in tap order,
  `PIXELCOUNT` wide. "Top" is the start of the Archon's frame buffer,
  which the Archon GUI saves as FITS row 1 (`saveFITS` writes the buffer
  from its start, unflipped) and draws at the top of its window (its
  `ImageWidget` paints buffer row 0 on screen row 0). FITS viewers,
  FVoyager included, show row 1 at the bottom, so the frame appears
  upside down compared with the GUI. Top mode therefore writes each tap's
  first line at FITS row 1 and works up, bottom mode starts at the last
  row, and split mode puts the first half of the taps (rounded up) in the
  row from FITS row 1, filled upwards, and the rest in the row above,
  filled from the last row down. On DEIMOS, TAPLINE0 (AM37L) is the
  top-left block as the instrument team sees it in the Archon GUI, which
  is the bottom left in FITS. (The first version read "top" as the top of
  a FITS display and so had every mode upside down; in split mode that
  put the first-half taps' names on the second half's pixels. The frames
  alone cannot tell, since both halves start at the outer edges and taps
  of the same direction look alike: the Archon GUI's source settled it.) Checked on frames of a real DEIMOS detector taken with this
  configuration (16-bit and HDR): split into taps in readout order, all 16
  show the same profile — 50 prescan pixels, 1024 image columns, 20
  overscan pixels — which a wrong L/R assignment would mirror for half of
  them. Top and bottom modes follow the same reading of "top" but have not
  been seen in a file yet. `checkFrame`
  compares the frame's size and pixel type with the configuration; a size
  mismatch is refused, a type mismatch noted. `extractBlock` copies a tap
  out in readout order (pixel (0, 0) read first), and `placement` puts it
  back where it was (flips in `toFrame`) or, with *Flip taps to readout
  order*, unflipped in the same block; *Archon GUI orientation* then
  composes either with a turn of the whole frame upside down
  (`flipFrameY`: d → −d, ty → H − 1 − ty), so the result looks as the
  Archon GUI shows it rather than as FITS viewers do. Since every tap's own pixels start
  with the first pixel read, CCD Regions with corner bottom-left fits all
  taps in both modes, with no hand-off between the plugins. HDR words
  (`SAMPLEMODE` = 1; 32-bit unsigned, a 16-bit quotient and the remainder
  scaled to a 16-bit fraction, as STA describes it) become float32 in
  16-bit units, word / 65536 (checked on an HDR file: the low halves spread
  evenly over 0–65535 and the values have smooth noise with no steps at
  whole numbers; on the real HDR frame the bias levels equal the 16-bit
  frame's). The panel (`Archon.cpp`) shows the configuration's taps,
  splits the image shown (or the frame split last while its result is
  shown) into the target `archon` (layout "explicit"; headers `ARCHTAP`,
  `TAPINDEX`, `TAPGAIN`, `TAPOFFS`, `TAPBLOCK`, `TAPFLIPX`/`Y`, `ARCHHDR`,
  `ARCHSRC`) and redoes the split when an option changes. *Show taps as
  regions* sends one region per tap (owner and source "archon"): each
  layer of the split target through its `toFrame`, or each tap block of a
  single frame of the configuration's size, which trims like any region. Settings and
  the last configuration text persist in QSettings (`plugins/archon`).
  Python: `call_plugin("archon", "get"|"set"|"split")` → `Viewer.archon`,
  `archon_split`. The GUI's `.raw` frames open through `ArchonRawFile`
  (§3) and split like its FITS files. Not yet: the raw ADC captures, and
  the DAQ-side files where taps are already separate HDUs.
- **Histogram fitting** (designed 2026-12-23; steps 1–4 written).
  Fitting a model to the Histogram plugin's bins, first for read noise
  (σ of a bias frame's Gaussian, or of a bias difference's /√2) and
  photon-counting data, later for any distribution and, longer term, a
  function typed in.
  - **Library: [Ceres Solver](http://ceres-solver.org)** (BSD-3):
    nonlinear least squares with parameter bounds, fixed parameters
    (`SubsetManifold`), automatic derivatives for models written in C++,
    numeric ones for typed-in functions, and errors from
    `ceres::Covariance`. ConanCenter's `ceres-solver` on Windows, the
    distro's package on Linux (it needs Eigen). Considered: Minuit2
    (LGPL; MINOS asymmetric errors, the physics standard, but not on
    ConanCenter and seldom packaged alone: kept in mind if asymmetric
    errors are wanted for low-count fits), GSL (GPL), dlib and NLopt
    (no errors), Eigen's LevenbergMarquardt (no bounds).
  - **Core (`fv/core/Fit.h`, fvcore, no GUI):** a model registry. A model
    has an id and name, named parameters (with their units relative to
    the data: counts, data units, none), its density as one C++ template
    (so Ceres differentiates it), and a guess of the starting values from
    the bins in range (moments, peak height). First models: Gaussian
    (amplitude, μ, σ); Gaussian plus a constant or a linear background;
    two Gaussians; Poisson with a gain and offset (data = gain·k +
    offset: photon counting, conversion gain from the peaks); gamma
    (amplitude, shape k, scale θ, offset); log-normal; Lorentzian. More
    are a template each.
  - **Fit statistic:** Poisson likelihood by default (the Cash statistic,
    written to Ceres as deviance residuals, sign(m − n)·√(2(m − n +
    n ln(n/m))), whose squares sum to it), right for the few counts in a
    histogram's tails; weighted least squares (χ², σ = √max(n, 1)) as an
    option. The model is evaluated at the bin centres × the bin width, or
    integrated over each bin (Simpson over a few points) for wide bins.
    The fit uses the bins of the plotted histogram, non-cumulative, in
    the fit range; a log count axis only changes the plot.
  - **Parameters:** each has a starting value (guessed, or typed), may be
    fixed, and may have a lower and upper bound. Results: value ± error
    (from the covariance, scaled by √(χ²/ndf) for least squares), the
    statistic per degree of freedom, the number of iterations, whether it
    converged and why not. Derived values per model (FWHM = 2.3548 σ for
    a Gaussian; the gain for Poisson).
  - **Later: a function typed in,** e.g. `a*exp(-(x-m)^2/(2*s^2)) + b`:
    read with ExprTk (as Image Math), its free symbols other than `x`
    become parameters, fitted with numeric derivatives. Fits that are not
    of a histogram (a cut line's profile, an FFT's spectrum) can use the
    same core later.
  - **UI: a Fit dialog,** so the Histogram panel stays small. The panel
    gets a *Fit…* button, a one-line result under the plot (e.g. "Gaussian:
    σ = 4.12 ± 0.03 ADU, χ²/ndf = 1.04"), the fitted curve over the bins
    and the fit range shaded. The dialog is non-modal, one per Histogram
    panel, and follows it (source, plane, bins):
    - model and statistic drop-downs; *Fit* and *Auto refit* (refits
      whenever the histogram changes, e.g. while an ROI is dragged);
    - the fit range: *Pick Range* then two clicks, left and right of the
      peak, on the dialog's plot or the panel's; the edges can be dragged
      afterwards, typed in, or set from the display levels;
    - its own larger plot of the range: bins, the starting curve (dashed)
      and the fit, with residuals ((n − m)/√m) below;
    - a parameter table, one row per parameter: start value, *Fixed*,
      lower and upper bound, result and error; *Guess* refills the start
      values from the data in range; a result can be copied into the start
      values to refine a fit;
    - the results (statistic, ndf, iterations, convergence, derived
      values), *Copy* (tab-separated) and *Export…* (CSV with the curve).
    The model, statistic, range and parameter settings are saved with the
    plugin's settings and per-file memory (§5, plugin memory).
  - **Python and the remote API:** `viewer.histogram(..., fit="gauss",
    fit_range=(lo, hi), params={"sigma": {"value": 3, "fixed": True},
    "mu": {"min": 0}}, statistic="poisson")` returns the bins with a
    `HistogramFit` (values, errors, covariance, statistic, ndf,
    converged, the fitted curve); `fit_models()` lists the models and
    their parameters. Through `call_plugin` as the histogram is now.
  - **Order of work:** 1. Ceres in the build (Linux, Containerfile, CI,
    Conan) and the core fitter, tested on synthetic Gaussian and Poisson
    histograms with known answers, fixed parameters and bounds; 2. the
    dialog with range picking and the parameter table, the panel's curve
    and summary; 3. the other models; 4. Python and the remote API;
    5. later, typed-in functions; 6. later, several named fits on one
    histogram (see the open items).

  As written (step 1):
  - Build: `find_package(Ceres CONFIG)` (`Ceres::ceres`, as `fv::ceres`),
    linked privately into fvcore; the distro's package on Linux
    (BUILDING.md; `ceres-solver-devel` on Fedora in the Containerfile and
    CI) and `ceres-solver/2.2.0` in `conanfile.py`. Needs Ceres ≥ 2.1 (manifolds).
  - `fv/core/Fit.h`: `fitModels()` (nine models: `gauss`, `gauss_const`,
    `gauss_linear`, `gauss2`, `poisson`, `poisson_gauss`, `gamma`,
    `lognormal`, `lorentz`), each parameter with a label, unit kind and the
    model's own bounds (areas ≥ 0, widths > 0); `guessFit`,
    `fitHistogram`, `fitDensity`. Areas are the counts under the peak, not
    its height. The linear background's slope is about μ, so the
    background is the level under the peak. `poisson` is for whole-number
    data (its density at a bin's centre is the probability of that count);
    `poisson_gauss` sums the Gaussians of k = 0 … λ + 10√λ + 10 counts.
  - One `DynamicAutoDiffCostFunction` with a residual per bin; fixed
    parameters through `SubsetManifold`, bounds through Ceres's own; a
    start value outside its bounds is moved inside. Errors from
    `ceres::Covariance` (dense SVD, dropping directions the data do not
    fix), scaled by χ²/ndf for least squares. `lgamma` of a Jet uses our
    own digamma for its derivative (gamma's shape).
  - Tests (`core.fit`): exact and Poisson-noisy Gaussians (errors near
    σ/√N), ranges, fixed parameters, bounds, backgrounds, two Gaussians,
    Poisson, photon counting, gamma, log-normal, Lorentzian, and the
    errors thrown.

  As written (step 2):
  - The panel keeps the fit (`FitSettings`: model, statistic, integrate,
    auto refit, range, and parameter specs by model then name) and the
    result; `Panel::runFit` fits the histogram shown (refused for a
    cumulative one) and draws the curve (not autoscaled, so its tails do
    not stretch a log axis) and a summary line. A parameter fixed with no
    value is held at its guess. Without Auto refit a changed histogram
    marks the fit out of date.
  - `FitDialog` (non-modal, one per panel, hidden on close) edits those
    settings through the panel and redraws on its signals, so the two
    plots and the dialog stay in step. `RangeOverlay` (`FitRange.h`) draws
    the range on either plot and handles Pick Range and edge drags; it is
    an event filter installed after the plot's `PlotNavigator`, so it sees
    clicks first and passes the rest on. The panel shows the range only
    while a fit is shown, the dialog is open or a pick is under way.
  - Saved: model, statistic, integrate and auto refit in the plugin's
    settings (`fit/…`); everything, as JSON, under `fit` in the file's
    entry memory, recalled when the entry is shown again.
  - Residuals use the same bin expectation as the fit (centre or Simpson).
    Derived values are shown without errors.

  As written (step 3): nothing to do; step 1 already wrote the gamma,
  log-normal and Lorentzian models with the rest.

  As written (step 4):
  - The plugin's `histogram.get` takes `fit` (a model id, true to refit,
    false or null to clear), `fit_range` ((low, high), "levels" or null),
    `params` ({name: number or {value, fixed, lower/min, upper/max}},
    replacing the model's specs; unknown names are refused, naming the
    model's), `statistic`, `integrate` and `auto_refit`, all checked before
    anything changes. A fit is run on the histogram for the new settings
    (computed first), and shown on the panel as from the dialog.
  - The reply carries `fit` (model, names, and values, errors, fixed and
    start by name, derived, statistic, statistic value, ndf, bins, range,
    iterations, converged, message; unknown numbers as null) or
    `fit_error`, with arrays `fit_x`, `fit_y` (the curve, counts per bin)
    and `fit_covariance` (row-major in `names` order). `histogram.models`
    lists the models and parameters (unit kinds as names).
  - Python: `Histogram.fit` (`HistogramFit`, indexable by name, with
    `reduced`), `Histogram.fit_error`, `Viewer.fit_models()` (`FitModel`,
    `FitParameter`). Tested against the test server's stand-in plugin.
    Fits of a server target's histogram (`Target.histogram`) are not
    offered yet: the fit runs in the viewer's plugin.
- **Image Math** (steps 1–4 written; the design first, then "As written"
  notes per step). Quick arithmetic on images already
  open, without Python: the user types a numpy-like expression over
  targets, by name, and gets a new target, e.g. `flat1 - flat2`,
  `archon**2`, `where(raw > 6e4, nan, raw)`, or `raw - mean(raw, axis=1)`
  (subtract each row's mean). Revised on 2026-12-24 after Files as
  targets (§8), layer labels and target settings: see "Since the first
  design" at the end of this item. Decided against: the embedded interpreter (too heavy
  for arithmetic, and it points at a separate console window), translating
  the expression into whole-image DIPlib calls (a temporary image per
  operation and a full parser of our own), muparser (smaller and
  per-pixel only; ExprTk is richer and generally faster) and xtensor (its
  fusion happens at C++ compile time, so a run-time expression would still
  need our own parser and temporaries; its element type is fixed at
  compile time; less threading than DIPlib — worth revisiting for
  hand-written processing code, milestone 11). The design:
  - **Element-wise kernel: [ExprTk](https://www.partow.net/programming/exprtk/)**
    (MIT, single header). The expression compiles once and runs in one
    pass over the output pixels with no full-size temporaries; rows are
    split across threads, one compiled copy per thread (ExprTk objects
    are not shared between threads). ExprTk's slow compile stays inside
    one translation unit (in fvcore: see "Where it runs"). Its scalar language comes for free:
    `sqrt`, `log`, `abs`, `clamp`, comparisons, `if`, user functions we
    register.
  - **Reductions hoisted by a pre-pass.** ExprTk works pixel by pixel, so
    a pre-pass over its lexer finds calls to known reductions (`mean`,
    `median`, `percentile`, `sum`, `min`, `max`, and NaN-skipping
    `nan…` forms) with an `axis=` argument. Their arguments are
    evaluated first — recursively, so `mean(A**2, axis=1)` works — and
    reduced with DIPlib projections (multithreaded; a mask skips NaN).
    Each call is replaced by a placeholder variable (`__r0`, …) bound to
    the small result: H × 1, 1 × W or a scalar.
  - **numpy broadcasting.** Every operand, including the reduction
    results, is bound as a scalar ExprTk variable and set for each output
    pixel through numpy-style strides, stride 0 along a broadcast
    dimension. Shapes are compared from the right; size 1 or a missing
    dimension stretches; planes of a cube are a third dimension. A shape
    that does not broadcast is an error naming both shapes.
  - **numpy-like surface.** The pre-pass rewrites what differs: `**` →
    `^`, `&` `|` `~` → `and` `or` `not`, `where(c, a, b)` → `if(c, a,
    b)`, `nan`/`inf` constants, and the named arguments of the
    reductions it handles itself. ExprTk's error positions map back to
    what the user typed.
  - **Axes** follow numpy (`axis=1` reduces along each row, one value per
    row; `axis=0` one value per column), with `axis="x"`/`"y"` aliases,
    since DIPlib's x/y order is the reverse of numpy's.
  - **Mosaics** run per layer; a single-layer operand or a number applies
    to every layer, so `raw - mean(raw, axis=1)` on a split Archon frame
    removes each tap's own row means. Layers are matched by name, then by
    label, then by position (see below).
  - **Output:** always a new target, never the inputs changed in place
    (also for one input, `image**2`); float32 by default (float64 as an
    option), computed in double; integer images are converted on read;
    NaN means no data, as elsewhere. Optionally recomputed when an operand
    changes, so `raw - dark` follows a live stream from Python.
    - *Its name* (decided 2026-12-24): given, or by default `math (flat1)`
      after the first input's image, the word first so it shows when
      that name is a long file name. Python's `v.math()` replaces a
      target of that name, as `show()` does; the panel's *Run* takes the
      next free one (`math (flat1) (2)`, `TargetStore::freeName`) unless
      a name was typed, so a quick expression never silently replaces
      an earlier result.
    - *Not an input's name:* writing the result over one of its inputs is
      refused. Its pixels are needed while computing, recomputing on
      change would set itself off, a target made from files would lose
      its files (HDU list, Ctrl+M, reloading), and it cannot be undone.
      Close the input and rename the result instead; an explicit
      "replace the input" could come later if wanted.
  - **Since the first design** (Files as targets, profiles' `[labels]`,
    target settings, the server's `open_file`):
    - *Operands are names, or labels bound to them* (both, so not the
      old choice of one or the other). Files are targets (*Open…*, *Open as
      Targets…*, `open_file`) and can be renamed
      (`flat1`, `bias2`), so a quick expression reads as the user named
      things; a reusable one uses generic labels (below). Names resolve as
      Python's `v.frame(name)` does (`TargetStore::pullFrame`): any
      target. Names that are not
      identifiers or clash with a function (`flat_001 (2)`,
      `mef[AMPB]`, `b0124_ccd5 +7 files`, `max`) go in backquotes:
      `` `mef[AMPB]` - bias1 ``; the pre-pass replaces every name with a
      placeholder variable, as it does for reductions.
    - *Inputs and their labels.* An expression's free identifiers are its
      **inputs**; `ImageMath::inputs(expression)` lists them (with
      `name.KEYWORD` references under their input). Each input is bound
      to an image: explicitly (`A → flat1`), or implicitly when the
      identifier is a target's name; an explicit binding wins, and an
      unbound input is an error naming it. So `(A - B) / 2` with
      `A → flat1, B → flat2` and `(flat1 - flat2) / 2` give the same
      result. Labels are what make an expression reusable:
      - *Node graph (§6):* an Image Math node has one input port per
        input, named by its label, and the ports follow the expression as
        it is edited (QtNodes' dynamic ports). A wire binds the port; the
        image's metadata travels with it, so `A.EXPTIME` reads the
        header of whatever is wired into `A`. Names typed directly are
        source nodes of those targets, made when an expression is pasted
        into the graph.
      - *Recipes:* an expression with its labels, a line of description
        per label and per recipe, and the output type, saved by name
        (QSettings now, a `.fvmath` JSON file to share later). The panel
        runs one by binding its labels; it becomes a node type in the
        graph; Python runs one by name. E.g. "PTC difference" =
        `A - B` with *A: first flat*, *B: second flat*.
      - *Python and the request:* `v.math("(A - B) / 2", name="half",
        A="flat1", B="flat2")`; bindings are keyword arguments, and the
        `math` request carries them as a map.
      - *Stored with the result:* `Target::expression` and its bindings.
        Renaming a target rewrites a binding, or a name typed directly
        in the expression, so recomputing still finds it.
    - *Header values from the start*: `flat1.EXPTIME`, a number per layer,
      looked up as `HeaderTemplate` does (the layer's header, then its
      file's primary header); a missing or non-numeric keyword is an error
      naming it. Photon transfer wants them (`flat1 / flat1.EXPTIME`), and
      the pre-pass treats them like names.
    - *Layer matching*: by name, then by `Layer::label`, then by position
      when the counts and sizes agree. Names already agree for the usual
      cases (a file's EXTNAMEs; several files of an exposure are named by
      what tells them apart, "5 AMPE", the same in every exposure of a
      consistent naming); labels from a profile (`5E`) are stable per
      detector when names are not. Layers missing from an operand are
      left out of the result, with a note naming them.
    - *What the result carries*: the first operand's layers' placement (as
      given, before turns), headers and labels; its target settings
      (trims, turns, world with the profile's map), since orientation and
      trimming now live there rather than in the placement; and copies of
      its ROIs, so `roi.stats()` on `flat1 - flat2` needs no new ROI
      (what the gain plugin does). The window's record of it (levels,
      colour map) does not carry: the result's values differ.
      `Target::expression` says where it came from: `list_targets` gives
      source `math:<expression>`, the Targets panel's tooltip the same.
    - *Recomputing* when an operand changes now includes a file target
      reloaded in place (Ctrl+M, Open Whole Exposure), whose geometry may
      change: the layers are matched again, and a mismatch keeps the old
      result with a note. Renaming an operand rewrites the stored
      expression; closing one stops recomputing, keeping the result.
    - *Where it runs*: in fvcore (`fv::ImageMath`, with ExprTk in one
      translation unit), behind a new remote request (`math`: expression,
      output name, element type; a minor protocol addition) that
      `TargetStore` answers. So the viewer and `fvoyager-server` both
      offer it, Python calls `v.math("flat1 - flat2", name="diff")` on
      either, and the gain plugin calls fvcore directly. The panel is the
      viewer's own (Tools ▸ *Image Math…*), not a plugin. A server's
      targets (mirrors) hold only tiles here, so math on them runs on
      their server when every operand is on it; mixing a server's targets
      with local ones is refused at first (fetching whole frames would
      be the later answer).
  - **Expression editor** (`fv::ui::ExpressionEdit`, in fvui, so the
    Histogram's typed fit functions (§7, Fits) and later table row
    filters use it too):
    - *Widget:* `QPlainTextEdit` with a `QSyntaxHighlighter` and a
      `QCompleter` popup: no new dependency. QScintilla was considered:
      it has highlighting, autocompletion lists, call tips, error
      indicators and brace matching built in, but it is GPL v3 (or
      commercial), which would bind the BSD-3 viewer's binaries to the
      GPL. KTextEditor (LGPL) brings much of KDE Frameworks, a burden on
      Windows and macOS. KSyntaxHighlighting (MIT) is light but suited
      to whole languages from XML definitions; for a one-line language
      whose tokens fvcore already knows, an own highlighter is smaller.
      [QCodeEditor](https://github.com/Megaxela/QCodeEditor) (MIT) is
      the model to borrow from, not a dependency: it does what is wanted
      here with a `QTextEdit`, a highlighter and a `QCompleter`, but it is
      Qt 5 only and unmaintained since 2020, and its details fall short
      (below). Its useful patterns: bracket and current-line marks as
      `ExtraSelection`s refreshed on `cursorPositionChanged`; the
      completer attached with `setWidget`, the editor leaving Enter, Tab
      and Escape to the popup while it shows (`event->ignore()`), and the
      popup refreshed only when the prefix changes; closing brackets
      inserted with the opening one, and typing a closer over the
      inserted one steps over it.
    - *One lexer:* fvcore's pre-pass exposes its tokens
      (`ImageMath::tokens(expression)`: kind and span: number, operator,
      function, reduction, input, header reference, string, error), so
      the highlighter, the completion context and the evaluation never
      disagree. Inputs are coloured by state: bound to a target, bound
      by label, unbound.
    - *Completion,* by context at the cursor: identifiers complete to
      target names, labels in use, functions (with their signature,
      `mean(x, axis=…)`) and constants; after a backquote, any target
      name; after `name.`, the header keywords of that input's layers
      (their union, with a value from the first layer as a hint). The
      popup shows each entry's kind and a line of help (a target's
      layers and size). Inside a call, a tooltip shows the signature
      with the current argument in bold.
    - *Checking as you type:* debounced, on a worker thread: the
      expression is parsed and its inputs resolved without computing,
      giving either an error, underlined at its position (a wavy line,
      `QTextCharFormat::WaveUnderline`) with the message under the
      field, or what the result will be: "2 layers, 2048 × 4096,
      float32".
    - *Brackets,* better than QCodeEditor's: matched from the lexer's
      tokens, so brackets inside a backquoted name or a string are
      skipped (it scans raw characters and cannot match quotes). With the
      cursor beside `(`, `)`, `[` or `]`, both ends are marked; an
      unmatched one is marked in the error colour. Typing an opener adds
      its closer unless the next character is part of a word; typing a
      closer over the one added steps over it; Backspace between an empty
      pair removes both. Backquotes and quotes pair the same way.
    - *Completion details:* the popup opens after one character of an
      identifier (not two: names are short, `A`), after a backquote and
      after `name.`, and with Ctrl+Space; it filters as you type,
      case-insensitively, and accepting replaces only the identifier
      being typed (QCodeEditor replaces the whole word under the cursor),
      adding `(` after a function and placing the cursor inside. Tab and
      Enter accept, Escape closes.
    - *Look:* colours from the application palette (light and dark), not
      a style file; the field is one line high and grows with its text,
      without a line-number gutter.
    - *Keys:* Enter runs; Shift+Enter adds a line (ExprTk allows several
      statements and `var d := A - B;` locals, for later); Up/Down at the
      first/last line step through the history; Ctrl+Space opens
      completion; F1 shows the function reference.
  - **Panel** (Tools ▸ *Image Math…*, a dock like the other panels): the
    expression editor; under it, an **inputs** table that follows the
    expression, one row per input: its label, what it is bound to (a
    combo of the targets, preset when the label is a target's name) and
    the recipe's description; the output name and type; *Run*, and
    *Recompute when inputs change*. Beside it, the history and the
    recipes (save the current expression as one, with its labels; pick
    one to fill the editor and the inputs table). The result is shown
    when computed, as Duplicate Target does. A "Python (numpy)" mode could
    be added if the embedded interpreter (milestone 8) arrives.
  - **Steps:** (1) fvcore engine: lexer and pre-pass, inputs, bindings,
    reductions, broadcasting, per-layer matching, ExprTk evaluation;
    tests. (2) `TargetStore` math (result settings, ROIs, `expression`),
    the `math` request, Python `v.math`, tests against the test server.
    (3) `ExpressionEdit` and the panel with inputs, history and
    recipes. (4) Recomputing on change and on rename. The node (§6)
    follows with the graph.
  - **As written, step 1** (2026-12-24): `fv/core/ImageMath.h`
    (`fv::math`): `tokenize` (never throws; brackets carry their
    partner's index, for matching in the editor), `functions()` and
    `constants()` for completion, `inputs`, `plan` and `evaluate` with a
    `Resolver` (name → `Operand`: a frame, and optionally how to get a
    layer's primary header; unset, it is read from the layer's source
    file). ExprTk sits alone in `ImageMathKernel.cpp` (about a minute
    and 1.4 GB to compile, with its string, I/O, vector and loop-control
    features switched off), fetched at tag 0.0.3 unless an `exprtk.hpp`
    is installed (`fv::exprtk`; a module in the Flatpak manifest).
    - The expression is parsed by a small recursive-descent parser into a
      tree, and each kernel's ExprTk text is emitted fully bracketed, so
      ExprTk's precedence never matters. Python's `%` and `//` are
      emitted as such (the sign of the divisor), `**` and `^` are both
      powers, `where` is ExprTk's `if`, `min`/`max` with two values or
      more are pixel by pixel, otherwise reductions.
    - Differences from numpy, deliberate: `&`, `|` and `~` are logical
      and bind below comparisons (`A > 1 & B < 2` works without
      brackets); reductions keep the reduced axis with size 1 (numpy's
      `keepdims=True`), so `raw - mean(raw, axis=1)` subtracts each
      row's mean; `round` takes halves away from zero. Axes are numpy's,
      counted on the argument's own dimensions (2 for an image, 3 for a
      cube), with `'x'`, `'y'` and `'plane'`.
    - ExprTk folds a literal `0 * x` (and `0 / x`) to 0, which is wrong
      where x is NaN, whatever its compile options say; numbers are
      therefore passed as variables, never as literals.
    - Reductions are computed in fvcore's own code (numpy's linear
      interpolation for percentiles and medians, `ddof` for `std` and
      `var`), not DIPlib projections: one thread per reduction for now.
      Kernels run on several threads, by rows, each with its own
      compiled copy; each operand's row is read in its native type into
      a row of doubles (the blank value becomes NaN), so there are no
      full-size temporaries except a reduction's argument. On 16
      threads, 4096 × 4096 uint16: `flat1 - flat2` 45 ms, with `where`
      45 ms, `flat1 - median(flat1, axis=1)` 290 ms.
    - Complex images are read as their modulus (the display image), for
      now. The result's header is the reference layer's without
      BSCALE, BZERO, BLANK and BITPIX, with a HISTORY card giving the
      expression; a layer's crop and readout carry over only when the
      result has the layer's size. Tests in `tests/test_math.cpp`.
  - **As written, step 2** (2026-12-24): `RemoteApi::math(MathCommand)`
    → `MathOutcome` (the result's `TargetSummary`, the inputs' targets,
    the reference, notes, summary), the `math` request (`MathRequest`:
    expression, target, bindings map, `float64`, `check_only`; reply
    `MathReply`; field 37/28, no protocol version change: older servers
    answer Unsupported). `TargetStore::math` resolves inputs as
    `pullFrame` does and computes
    on the calling thread (in the viewer, the GUI thread: a 16-layer
    exposure blocks the window for a moment). The result copies the
    reference target's settings and ROIs, clears any file it replaced, and keeps
    `Target::expression` and `bindings`; `showFrame` clears them, so a
    target shown anew is no longer a result. A `MathError` becomes
    BadRequest with the expression and a caret line under the place.
    The viewer's store marks the result's regions and the target list for
    its flush. Python: `Viewer.math` (labels as keywords or `bindings=`,
    a `Target` as a binding's value too; notes as `MathWarning`),
    `Viewer.check_math` → `MathCheck`. Tests: `python/tests/test_math.py`
    against the test server.
  - **As written, step 3** (2026-12-24): `fv::ui::ExpressionEdit`
    (fvui, `QPlainTextEdit`): a `QSyntaxHighlighter` over `math::tokenize`
    (palette-aware colours, inputs by `InputState`), bracket partners and
    the error as `ExtraSelection`s, a `QCompleter` with a two-column popup
    (name, detail) whose list depends on the context (names, functions and
    constants; any name after a backquote; header keywords after
    `name.` through `setKeywordSource`), functions inserted with their
    brackets and the cursor inside, a signature tooltip, auto-pairing
    with step-over and pair-deleting Backspace, a height of one to six
    lines; Enter, Shift+Enter, Up/Down, Ctrl+Space and F1 as planned.
    `src/app/ImageMathPanel`: checks 200 ms after a change (`inputs`,
    then `plan`, on the GUI thread: no pixels are computed), an inputs
    table (label, a combo of images, description), the result's name
    (placeholder `math (first)`; Run takes `freeName` of it when empty)
    and type, a Recipes menu (recipes as JSON and the last 50 expressions
    in `QSettings` `imageMath/recipes` and `imageMath/history`, Save,
    Delete, History, Function Reference as a non-modal dialog built from
    `math::functions()`). Its `Host` gives the resolver, the images, a
    free name and the run (`RemoteController::math`), so it is tested
    without a window. The dock sits in the bottom area with ROIs, Tools ▸
    *Image Math* and View, Ctrl+Shift+M. Tests: `ui.expression_edit` and
    `ui.image_math_panel`, offscreen with synthetic keys. Manual page:
    `docs/manual/image-math.md`.
  - **As written, step 4** (2026-12-24): `Target` gained `float64`,
    `inputs` (the plan's names), `recompute` and `mathNote`;
    `MathCommand::recompute` (`MathRequest.recompute = 6`, Python
    `math(recompute=True)`). `TargetStore::showFrame` calls
    `inputChanged`, which recomputes every result with recompute on that
    lists the target among its inputs; `installResult` (shared by
    `math`, `startMath` and recomputing) sets the result's fields before
    announcing it, so chains follow. Recomputing plans on the host
    thread (an input gone or no longer fitting keeps the old result with
    `mathNote`), snapshots the inputs' frames (pixels shared: documents
    are not changed in place), evaluates through a `TaskRunner`
    (`setTaskRunner(key, job)`: unset, at once on the calling thread, as
    on `fvoyager-server`; the viewer gives one `ui::LatestTask` per key,
    `run:<name>` and `recompute:<name>`, latest wins), and installs on
    the host thread unless the result's expression or bindings changed
    meanwhile. A recomputed result keeps its settings, ROIs, display and
    view. `startMath` is `math` through the runner (the panel's Run).
    Loops are refused when recompute is turned on (`reaches`: through
    results that recompute); renaming rewrites the expression with
    `math::renameInput` (backquoted by `math::quoteName`), or the
    binding, or adds a binding when the new name cannot be written or
    clashes with a label; closing an input turns recompute off with a
    note. The protected `mathChanged` hook lets the viewer refresh its
    targets list (⟳, a greyed entry with the note in its tooltip; the
    right-click menu toggles recompute, recomputes now, and loads the
    result into the panel). Not done: `math` requests still compute on the host thread (a request needs its reply). Tests: "math
    recompute" in `test_remote.cpp`, `test_math_recompute` in Python.
  - **One layer at a time** (2026-12-24, asked after step 4; as written):
    - *A layer selector:* `flat1['AMPE']` (or `"…"`) picks one layer by
      its name, else its profile label. Tokens `SelectOpen`/`SelectClose`
      (partnered like brackets; a header may follow `]`); `Node::layer`,
      and `Input::layers` lists the layers picked. `bind` makes one
      one-layer operand per (input, layer) after the inputs
      (`Node::operand`), placed as the layer was, with the input's
      primary header; an input used only through selectors takes no part
      in choosing the reference or matching layers. `Plan::names` stays
      one per input, so recomputing and renames see `flat1`. No match is
      an error at the selector listing the layers (with labels). The
      editor pairs `[` after a name as `['']`, opens the layers
      (`setLayerSource`), steps over `]`, and matches `[ ]` as brackets.
    - *Image ▸ Duplicate Target:* a copy of what it shows under a
      new name (`TargetStore::freeName` without a file, so nothing is
      replaced), keeping its file, entry and files (`flat_001[AMPE]`
      for a file target showing one HDU).
    - *Layers panel ▸ Add Layer(s) to Targets:* each layer of what is
      shown as a target, placed where it was (so ROIs copied from the
      mosaic fit), linked to its file and HDU when the layer has one
      (`SourceRef`); the window's look is captured once
      (`captureShownLook`) and only the last one is shown.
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
- A target is shown in the current view, or in the one `view=` names (§5,
  Several views); views and targets are separate, so any number of
  targets are held whatever is on screen.

### Files as targets
*Written; then taken further the same day: every opened file is now a
target, and the separate "open file" this plan keeps beside the targets is
gone (end of this section, and §5, Several views, step 1). Read "the open
file" below as history: what it had (HDU list, per-file memory, plugin
access) belongs to file targets, "Add to Targets" is now Image ▸ Duplicate
Target, and Set Python Name… was dropped.*

Asked for on 2026-12-24, as the first step towards a gain / photon
transfer plugin (§12), which needs two flats and two biases open at once,
and towards Image Math (§7), whose operands are other images. At the time
the window held one file: *Add Files as Layers…* merged other files into its
mosaic, and a file's Python name (*Set Python Name…*) was dropped when
another file opened. Targets, though, can be many: the store holds any
number of named frames, the targets list switches between them, and
ROIs, plugins, Keep View and Python work on them. So a file can become a
target: its frame goes into the store, under a name, and stays there
while other files are opened. This gives several images *held*, which is
what arithmetic and the gain plugin need; showing several at once is
Several views in one window (§5).

**What the user does.**
- **Add to Targets** (the file's entry in the targets list, right-click;
  and File ▸ *Add to Targets*, Ctrl+Shift+T, beside Ctrl+T for the
  Targets panel; not "keep", which View ▸ *Keep View* uses): the frame on
  screen (the HDU
  shown, or the mosaic) becomes a target, and the window shows it. The
  file stays the open file underneath, so its HDU list still works; a
  different HDU or the mosaic can be added as another target.
- **Open as Targets…** (File menu): several files picked in
  the dialog, each opened as its own target, the way the window would
  show it (its default image or, with several image HDUs, its mosaic,
  placed by its profile). The window shows the last one. The open file
  doesn't change.
- **Rename…** (a target's entry, right-click): a name for Python and
  Image Math, e.g. `flat1`, `bias2`. Python's own targets can be renamed
  too.
- *Close Target* frees it. Closing or replacing the open file doesn't
  touch targets made from it.
- **Dropping files.** Today one dropped file replaces the open file and
  several become one mosaic replacing it. A setting (File ▸ Settings,
  *Dropped files*: `files.dropped`) chooses between *Open, replacing
  the open file* (`open`, the default: as now) and *Add to targets*
  (`targets`: each dropped file becomes its own target, as with *Open as
  Targets…*, and the window shows the last one; the open file stays).
  Holding Ctrl while dropping does the other one for that drop, so
  neither choice locks the other out; the status bar says which was
  done (e.g. "Added 3 files to targets (Ctrl: open instead)"). Ctrl
  only changes the drag's proposed action to copy, which the window
  accepts either way. Several files as one mosaic stay on File ▸ *Open
  Mosaic…* (and *Open Whole Exposure*) when dropping adds targets.

**Names.** The file's name without its extensions (`.fits`, `.fz`,
`.gz`), with the HDU's EXTNAME when one HDU of a multi-HDU file is added
(`flat_001[AMPE]`); the first free of `name`, `name (2)`, … unless the
same file and entry is added again, which replaces it (as
`TargetStore::openFile` does now). A profile could name them later (a
template in `[labels]`, e.g. `target = "{OBSTYPE}{SEQNUM}"`).

**What a target made from a file carries.**
- *The frame as shown*: layers sharing the documents' pixels (no copy;
  the memory is held until the target is closed), placement, turns,
  crops, profile labels (`Layer::label`) and `Target::file` /
  `fileHdu`, so the targets list and `list_targets` say where it came
  from (source `file:<path>`, as server files already do).
- *Its settings*: trims, turns and world (`Target::settings`, with the
  profile's map in `WorldSettings::profile`, which clients never set),
  and the window's record of the entry (view, plane, levels, display
  settings, contrast/bias) as the target's record, so it looks the
  same. ROIs and added regions are copied into the target; the file
  keeps its own.
- *Header sections* come from the layers' headers as for any target
  (`frameSectionRegions`); CCD Regions and the other plugins see it like
  any target. Per-file plugin memory doesn't follow (as with Python's
  targets); the plugins' targets made from the entry (`TargetMemory`)
  stay with the file.
- *Not* its HDU list: a target is one frame. To look at another HDU,
  use the file, or add that HDU too.

**Opening without showing first** (*Open as Targets…*, Python) loads
the file as `showMosaic` would, profile included: the loading part of
`showMosaic` (profile choice, `ProfileLayout`, labels, `profileWorld`,
`loadMosaic`) moves into a function both use, returning the frame,
the profile world and notes. A profile's `[defaults]` (trims, turns,
hidden layers) apply as for a file's first showing; the file's own
memory, if it has any, is not read (a target starts afresh, like a
script's).

**Remembering.** Targets are not remembered between runs, as now. The
viewer could later offer to reopen those files at start (they know their
files), and remember a renamed target's name per file.

**Remote API and Python.** No protocol change. The viewer starts
answering `open_file` from its own disk, through the same loader, so
`v.open_file("flat1.fits", name="flat1")` works on a viewer as it does
on `fvoyager-server` (which keeps its `--root` folders and its plain
loader, without profiles, until servers read profiles). A client of the
viewer already holds the connection key and runs as the user, so any
path the user can read is allowed (`~` expanded, relative paths from the
viewer's working folder). Renaming from Python (`Target.rename()`) would
need a request; left for later unless the gain plugin wants it.

**Steps.**
1. Core: `TargetStore::addFileFrame(name, frame, file, hdu, settings,
   rois, regions)` (or `showFrame` plus setters) and `renameTarget(old, new)`
   (an event, so the window and mirrors follow; refused if the new name
   is taken). Tests in `test_remote`.
2. Window: *Add to Targets*, *Rename…*, the targets list's sources,
   records moved with a rename; the loader split out of `showMosaic`;
   *Open as Targets…*; the *Dropped files* setting and Ctrl on a drop.
   Manual: a section in Opening data, and the setting in Settings.
3. Viewer `open_file` from Python through the loader; Python tests
   against the test server stay as they are (it serves roots), plus one
   for the viewer's path rules if the test server can mimic them.

Image Math then takes target names as operands (`flat1 - flat2`), which
settles its open choice (§7) in favour of names over slots.

**As written** (2026-12-24, all three steps).
- Core: `TargetStore::addFileFrame(name, frame, FileTarget, display)`
  (`FileTarget`: file, hdu, settings, ROIs, regions; ROIs are forced to
  the ROI source), `renameTarget(from, to)` (NotFound, BadRequest for an
  empty or taken name; clients see Removed, Added and Displayed) and
  `freeName(base, file, hdu)`, which returns the existing name for the
  same file and entry. `io::fileStem` strips a compression suffix, then a
  format extension, and `distinctNameParts` uses it too.
- Window: `placedFrame()` undoes the window's turns
  (`layerTurn(i)⁻¹ × toFrame`) and restores the crops from before
  trimming, since the target gets those back as settings; the window's
  record (settings cleared) goes into `records_` under the target's key
  before the store shows it, so it enters looking the same.
  `loadMosaic()` is the loading half of `showMosaic`, and
  `addFileAsTarget()` uses it for *Open as Targets…*, drops and Python.
  A target made from a file has the title "name (target from file)" and
  its file and HDU as its tooltip. `nextTargetNote_` carries the status
  message past the queued flush that shows the target. Renaming moves the
  target's record, memory and the window's keys
  (`RemoteController::targetRenamed`); a name equal to the file's Python
  name is refused.
- Dropping: `AppSettings::dropAddsTargets` (`files.dropped`), in a
  new *Files* group in Settings; Ctrl inverts it for one drop.
- One implementation: `TargetStore` holds `openFile`, `readHeader` and
  `listHdus` for the viewer and the headless server. The viewer's store
  overrides only `resolveFile` (any file, instead of the roots) and
  `loadFile` (through the window's loader, with profiles).
- Python: the viewer's store gets a file opener from the window, so
  `open_file` and `list_hdus` read any file (`~` expanded, relative to
  the viewer's working folder) and load as the window does, profile
  included. A name is the file's stem (`flat1`) where the server uses
  the file name (`flat1.fits`). No test drives the window (it needs a
  display); checked by hand against an offscreen viewer: names, entries,
  reloading, and the errors for missing files, folders and entries.
- Follow-up the same day: a target made from files also does what the
  open file does with them, as server files' targets (mirrors) already
  did. `Target::mosaicFiles` (also in `FileTarget`) holds all the files of
  a mosaic of several, kept while one entry is shown; `file` is the file
  of the entry shown. `shownFileTarget()` is the target on screen when it
  came from files here. Ctrl+M, the HDU list (`fileListing()`, cached by
  path), stepping HDUs, *Open Whole Exposure* and *Add Files as Layers…*
  all go through `reloadFileTarget(name, paths, hdu, entryFile)`. That
  leaves the target (its settings into the store, its record into
  `records_`), drops the record's view and layer visibility, loads with
  `loadForTarget()`, keeps the target's trims, turns, world settings,
  ROIs and regions (the profile's map follows the new placement; the
  profile's trims and turns fill only what the target lacks), and shows
  it again entered afresh (`reenterTarget_`). Ctrl+M to one HDU takes
  the layer shown alone, else the first, by its `SourceRef`. The panel
  says "name (8 files, 16 layers)", with the files in the tooltip, and
  the open file's entry shows "+N files" when files were added to it.
  The GUI says *Targets* instead of *Remote Targets*.

**Every opened file a target: done** (2026-12-24, as step 1 of the
several-views work in §5, where the details are). File ▸ Open makes a
file target that holds its files' entries, per-file memory and plugin
access; *Add to Targets* became *Duplicate Target*, and the file's
Python name went.

### Target settings and Keep View
*Written (steps 1–3 below); what differs from this plan is listed at
the end of the section.* Before this, trims, layer turns and world settings lived in the window
(`MainWindow::trims_`, `ImageView::turns_`, `ImageView::worldSettings_`):
they carried over to whatever was shown next, and neither Python nor the
remote API could reach them. What else carried over was uneven: paging HDUs
of a file kept zoom and pan when the sizes matched but worked levels out
again and went back to plane 0; switching to a target fitted the view, worked
levels out again and applied the display settings a client set; stretch
and colour map stayed unless a client set them. The rule now is:
every shown thing (a target, or an entry of a file) keeps its
own settings, and **Keep View** decides whether moving to another one
loads its settings or carries the window's along. Carrying them along is
what quick A/B comparison needs: two exposures, two amplifiers or a
before/after pair at the same zoom, levels and trims.

**What is kept per target.**
- `remote::Target` gains `FrameSettings settings` beside `display` and
  `pendingView`: `std::optional<std::vector<Trim>> trims`,
  `std::optional<std::map<std::string, Affine2D>> turns` (linear part per
  layer name, flips and quarter turns only) and
  `std::optional<WorldSettings> world`. Unset means "never set": the
  window's current value stays when the target is shown (as with
  `TargetDisplay`).
- The viewer also remembers, per target, the last view (centre, zoom),
  plane, levels (per layer name when levels are per layer) and layer
  visibility it showed, so returning to a target puts them back. These
  stay in the viewer (`MainWindow`), not in `TargetStore`: they are the
  window's record of what the user looked at, while `display` and
  `pendingView` remain what clients asked for.
- A file keeps the same record per entry (HDU, dataset, or the whole file
  as a mosaic); these are also kept between runs (§5, Settings and memory
  between runs).
- Every change made in the GUI (a trim, a turn, the World Coordinates
  dialog, levels, zoom) is written back to the shown target's record, so
  `get_frame_settings` and `view()` always describe what is on screen.

**Keep View in the GUI.**
- View ▸ *Keep View* is a checkable action, also on the toolbar, with a
  shortcut. View ▸ *Keep View Parts* is a submenu of checkable parts:
  - *View* (centre and zoom),
  - *Plane*,
  - *Levels* (the numbers, per layer name with per-layer levels),
  - *Stretch and colour map*,
  - *Layers shown* (visibility by layer name),
  - *Trims*,
  - *Orientation* (turns by layer name),
  - *World coordinates*,
  
  plus *All* and *None*. All parts are checked by default. The action and
  the parts are saved in QSettings (`view/keep`, `view/keepParts`). Keep
  View is off by default.
- **Keep View off:** moving to another entry or target loads its record.
  Parts it has never had fall back to today's behaviour: the view is kept
  when the geometry matches (`TargetStore::sameGeometry`, same-sized HDUs)
  and fitted otherwise; plane 0; levels worked out again; stretch, colour
  map, trims, turns and world settings stay as the window has them (and
  are then written to the new record).
- **Keep View on:** for each checked part the window's value carries over,
  replacing that part of the new target's record. Unchecked parts load
  from the record as with Keep View off. Each part carries over only where
  it can apply:
  - *View*: only when the geometry matches; otherwise the view is fitted
    and the status bar says why.
  - *Plane*: only if the new target has that many planes; else plane 0.
  - *Levels*: the numbers, so A and B are compared on the same scale;
    per-layer levels match by layer name, and layers without a match
    get auto levels.
  - *Layers shown*, *Orientation*: by layer name; other layers are as the
    record has them.
  - *Trims*: by region name, through `fv::applyTrims`; a layer without
    the region keeps its crop and gets a note, as now.
  - *World coordinates*: the settings carry over, not the result. A map
    set by hand applies as it is; "use the header" reads the new target's
    own header (and alternate), so a header WCS is never copied from one
    image to another.
- Keep View applies wherever the window moves on: Next/Previous Image HDU,
  the HDU list, Show All HDUs as Mosaic and back, the targets list, and a
  new target a client shows. It does not apply to updates of the shown
  target (a `show()` to the same name, a stream), which already keep
  everything.
- When parts carried over, the status bar names them ("Kept: view,
  levels, trims"), followed by any part that could not apply.
- **Swap with Previous** (View menu, a shortcut) goes back to the entry
  or target shown before, so pressing it twice blinks A and B.
  Together with Keep View this is the A/B workflow.

**Scripts and Keep View.** A setting from the API for the target on screen
applies at once and, with Keep View on, carries on from there like a GUI
change. For a target not on screen it is stored in the target's record; if
Keep View is on when the user moves to that target, the window's checked
parts replace it, and the status bar says so ("Keep View replaced
trims, world set by a client"). So with Keep View on, the window wins.
`ViewReply` gains `keep_view` and `keep_parts` so a script can see that
this will happen; scripts cannot switch Keep View (it is the user's
choice).

**Remote API.**
- `SetFrameSettingsRequest {target; optional trims; optional turns;
  optional world}`, each field replacing that part when present (an
  empty list clears trims or turns). Trims are `Trim {mode: SHOW_ONLY |
  REMOVE; region}`; turns are `LayerTurn {layer; a, b, c, d}`, checked to
  be flips or quarter turns (entries −1, 0 or 1, axis-aligned); world is
  `WorldSettings {optional LinearWorld manual; bool use_header; string
  header_alt}` (a profile's map comes from instrument profiles, not from
  clients). Applies to the window if the target is on screen, else kept
  for when it is shown, like `SetViewRequest`.
- `GetFrameSettingsRequest {target}`. Both reply with `FrameSettings`:
  the stored parts plus the resolved world (`source`, `description`,
  `notes`, `axes`) and the trim notes of the last application.
- `TargetInfo.world_source` ("", "manual", "profile", "header").
- `TargetChanged.SETTINGS`, sent when a target's settings change from the
  GUI or another client, so a script can follow the user's trims and
  turns.
- **Headless server:** `TargetStore` keeps and returns `FrameSettings` and
  resolves the world itself (wcslib is in fvcore), but draws nothing. A
  viewer mirroring a server target takes them from the server, follows
  its Settings events, and sends back what changes on its side.
  Analyses already receive the viewer's crops in `FrameQuery`, so trims
  need nothing new there. `get_data` still returns whole layers: trims and
  turns are how a target is shown, not a change to its pixels.

**Python** (`Target` methods; `Viewer` ones act on what is shown):
- `set_world(manual=None, *, use_header=True, alt="")`, where `manual` is
  a `LinearWorld(scale, offset, unit, names)` (world = scale × pixel +
  offset per axis); `LinearWorld.at(pixel, world, scale, unit, names)`
  builds one from a reference pixel as the dialog does. `world()` returns
  a `World`: the settings and the resolved source, description, notes and
  axes.
- `set_trims([("only", "DATASEC"), ("without", "BIASSEC")])`, `trims()`.
- `orient(step, layers=None)` with `step` in "flip_h", "flip_v", "left",
  "right"; `reset_orientation(layers=None)`; `orientation()` (turns by
  layer name). `orient` composes with the stored turn and sends the
  result; `set_turns({layer: step or matrix})` replaces them all.
  Turns are keyed by layer name, `"#i"` for an unnamed layer i.
- `frame_settings()` returns all of it as `FrameSettings` (trims, turns,
  world, trim notes); each setter replaces only its part and returns it.
  `v.on("settings", ...)` follows changes, and `TargetInfo.world_source`
  says where a target's world comes from.
- `show(..., world=..., trims=..., turns=...)` sends the data and then
  the settings, so a new target appears with them.
- `View.keep_view`, `View.keep_parts`.

**Order of work** (1–4 done):
1. `FrameSettings` in `TargetStore`, the proto messages, server side and
   `test_remote` cases (headless first, no GUI).
2. The viewer: per-target and per-entry records in `MainWindow`, write-back
   from the GUI, applying a client's settings when shown; Keep View
   with its parts and Swap with Previous.
3. The Python client and `python/tests`.
4. The user guide (now `docs/manual/`), and the
   milestone 4 notes on switching targets.

**As written** (where it differs from or adds to the plan above):
- Core: `fv::ViewRecord` and `fv::keepView` (`ViewRecord.h`, tested by
  `test_view_record`) hold a record and carry the checked parts of the
  window's record into the next one, reporting what was kept, what could
  not be and which client settings were replaced. `TargetStore` checks
  settings (`validateSettings`), drops identity turns, and works out the
  world and trim notes on a turned and trimmed copy of the frame
  (`describeSettings`). The settings of the shown target go through a `WindowSettings` hook, which the app fills.
- `MainWindow` keys records `target:<name>`, and a file target's entries
  `hdu:<n>`, `entry:<name>` and `mosaic` in its file's own records; `leaveShown()` captures the record of what is on
  screen and `enterShown()` loads or keeps one. Shortcuts: Keep View
  Ctrl+K, Swap with Previous Ctrl+B.
- With Keep View off, returning to an entry or target restores its own
  view and levels; entries never shown yet behave as before.
- Keep View also covers stepping single layers of a mosaic
  (Ctrl+PageUp/Down): with *View* checked the view moves by the offset
  between same-sized layers, so the same part of the next layer stays on
  screen; other sizes are fitted. The other parts belong to the whole
  frame and need nothing there.
- Levels, stretch or colour map a client sets on a target not on screen
  clear those parts of the window's record for it, so the client's values
  win when it is next shown (Keep View on still carries the window's).
- Mirrors of a server's targets: the viewer fetches the server's settings
  when it opens a mirror and on each Settings event from the server, and
  applies them like a client's (on screen at once, else stored for the
  mirror). Any Settings change of the mirror here (the window, a local
  client, Keep View) sends the parts that differ from the server's to it;
  an unset part on the server counts as the default (no trims, no turns,
  the header's world). Nothing is sent before the first fetch, nor to a
  server too old to answer it; a refused send fetches the server's again.
- `ViewReply.keep_view` / `keep_parts` come from `TargetStore::setKeepView`,
  which the window calls when Keep View or its parts change; the parts
  use the ids of `fv::keepPartId` ("view", "plane", "levels",
  "stretch_color", "layers", "trims", "orientation", "world").

Remembering records between runs (keyed by file path and entry) is a
separate step, designed in §5 (Settings and memory between runs): file
entries are remembered there, targets are not.

### Viewers, discovery and remote hosts
- **One viewer per machine** is the usual case; **several viewers** are
  supported: each gets a name (default `fvoyager`, then `fvoyager-2`, …,
  or set with `--name`) and its own ephemeral ports. Fixed ports are not
  offered; the connection file says which are in use.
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
  — one way written, one planned:
  1. *SSH tunnel* (default, nothing exposed): `fv.connect(ssh="user@host")`
     reads the remote connection file over SSH and forwards the ports.
  2. *Direct, encrypted* (planned; today any non-loopback bind is
     refused): the viewer started with a `--listen 0.0.0.0` option (or a
     given interface) uses ZeroMQ **CURVE** (encryption + public-key
     authentication). Its public key goes in the connection file; clients
     authorise with keys listed in `~/.config/FVoyager/authorized_keys`.
     Unauthenticated non-local binding is refused.
- Every request carries the connection's auth key even on localhost, so
  another user on a shared machine cannot drive your viewer.

### Headless server: viewing data that lives on another host
The usual remote case above has the *viewer* as the server, so a script on
a cluster needs a tunnel back to the desktop and the data has to be pushed
whole. `fvoyager-server` turns this round: a viewer-less process on the
host where the data is, which the desktop viewer connects to and pulls
from.

- **What it holds:** targets shown into it by scripts on that host
  (`fv.connect()` there finds it through its connection file, like a viewer,
  so notebooks do not change; the targets outlive viewer connections), and
  files on its disk opened on the viewer's request (FITS, HDF5, MAT,
  `.npy`, with the same readers as the viewer; a file's HDUs or mosaic
  become a target with source `file:<path>`). It grows out of
  `fvoyager-test-server` (a `TargetStore` behind a `RemoteServer`): Qt Core
  only, no display needed. Started by hand (or `tmux`, `nohup`,
  `systemd --user`) with `fvoyager-server [--name N] [--root DIR]…`.
  Where nothing can be installed, a portable static binary is copied there
  (§10, Packaging).
- **Ports:** the same three sockets as a viewer, bound to 127.0.0.1. A
  viewer pulling needs two of them — *command* (requests, and tiles in the
  replies) and *events* (a target was added or changed, so refetch) — while
  *data* takes pushes from processes on the server's own host and is not
  forwarded. Both go through one `ssh -N -L … -L …` process, as
  `fv.connect(ssh=...)` does now. CURVE (direct connections) stays a
  separate item.
- **Connecting** (File ▸ Connect to Server…): a host as `ssh` knows it
  (`~/.ssh/config` handles users, keys and jump hosts); the viewer lists
  the servers in that host's runtime dir over SSH (`ssh.py`'s logic, in C++
  over `QProcess`), forwards the ports and talks through `RemoteClient`.
  SSH runs with `BatchMode=yes`, so keys or an agent are needed. A Server
  dock lists its targets and browses its `--root` directories (default:
  home; paths are resolved and must stay inside a root). Several servers
  at once. A dropped tunnel is reopened and the server's targets come back
  (see the milestone 5 notes).
- **Pulling, not copying:** a frame from a server has the full geometry up
  front (layers, `toFrame` transforms, sizes, dtype, headers: `get_geometry`;
  regions: `get_regions`), and pixels on demand:
  - `get_tiles(target, layer, plane, level, tiles, downsample)`:
    fixed-size tiles of a resolution pyramid (level 0 = full resolution,
    each level halves; the method as in §4).
    The viewer asks for the tiles covering the view at the level matching
    the zoom, draws the coarser level it already has meanwhile, drops
    requests that have scrolled off (generation number), and keeps an LRU
    tile cache. The first request is the whole layer at a level of about
    one screen, which serves as the overview.
  - The server builds levels lazily per layer and plane and keeps them
    within a memory budget. This is the core of milestone 7's tile pyramid
    brought forward (levels, tile addressing, downsampling); the local
    canvas draws remote tiles the same way, so big local files only need
    a local tile source in milestone 7.
  - Whatever needs all the data is computed on the server: histograms
    (`get_histogram`), ROI and area statistics (`get_area_stats`, which
    takes the viewer's layer visibility and crops; `get_roi_stats` for
    ROIs stored on the server), and cut-line profiles (`get_profile`).
    The cursor readout asks nothing of the server: zoomed in, it reads the
    cached level-0 tile; zoomed out, it shows the mean of the pixel's block
    from the finest level at hand, marked "≈… (mean of N×N pixels)". A
    `get_pixel` request per mouse move was planned and dropped: zooming in
    gives the pixel's own value, and the readout would lag by a round trip. Plugins that need full-resolution
    pixels (FFT, Table, Overscan) pull a capped cut-out of what they use
    (`get_raster`, at most 8 M pixels); running them on the server waits
    for the processing graph.
  - `target_changed` events invalidate that target's tiles and refetch the
    visible ones; a stream is followed at most every 100 ms (latest wins).
- **Security** is unchanged: loopback binds, the 0600 connection file with
  its auth key (read over SSH), and SSH's own authentication.
- New messages are additions to `fvoyager.v1` (Hello negotiates them). A
  GUI viewer could answer the same pull requests, but that is not a goal.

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
Written: the ZeroMQ client (Jupyter, scripts), pure Python over the remote
protocol. Its objects are `Viewer` and `Target` (`v.frame(name)`), whose
`data()`, `layers()`, `header()`, `regions()` and `roi()` read back.

Planned with the embedded console (milestone 8): the same API with an
**in-process backend**, giving zero-copy numpy views of `dip::Image`
buffers, with `with layer.edit():` to refresh on exit; and running a
processor by name on a layer (milestone 11).

Connecting and reading back:

```python
import fvoyager as fv
v = fv.connect()                      # the local viewer (connection file)
v = fv.connect(name="fvoyager-2")     # one of several viewers
v = fv.connect(ssh="me@desktop")      # remote viewer via SSH tunnel
v.show(arr, name="dark")              # create or update in place
for r in v.frame("dark").regions():   # header sections and ROIs
    print(r.name, r.bounds, r.layer)
cut = v.frame("dark").roi("box1").data()   # numpy array of the ROI pixels
v.on("regions_changed", callback)     # events, on a background thread
```

### Quick interface (written 2026-12-24)
The original use, getting arrays to and from a console, deserves less
ceremony than `v = fv.connect(); v.frame("dark").data()`. As matplotlib
has `pyplot` beside its objects, `fvoyager.quick` (re-exported from the
package) has module-level functions over a **current viewer**:
`show(a, name=None, start=False)`, `get(name=None)`, `open(path)`,
`header(name=None, layer="")`, `levels(...)`, `rois()`, `roi()`,
`targets()`, `close()`, plus `viewer()`, `use(v)`, `start()` and a
`connect()` that makes its viewer current. Decisions:
- The first call connects to the newest local viewer, never to a headless
  server unless `connect("NAME")` chose it (`window` in the connection
  file tells them apart; `connect()` without a name falls back to a
  server when no viewer runs). With none running,
  `show(..., start=True)` (or `start="/path/to/fvoyager"`) starts one:
  `$FVOYAGER`, else `fvoyager` on PATH, detached (it outlives Python),
  waited for by the pid in its connection file. Without `start`, the
  error says how to start one.
- `show()` without a name reuses the last name `show()` used ("image"
  at first), so repeated `fv.show(a)` updates one target.
- `get()`, `header()` and `roi()` default to what the current view
  shows and return plain types; for a mosaic they return a
  {layer name: …} dict, which their docstrings and annotations say.
- `header()` returns `Header`, a list of (key, value, comment) that also
  answers `h["KEY"]`, `get`, `keys`. It uses `Target.header()`, a
  get_data request with `header_only` set (GetDataRequest field 4): the
  reply has each layer's name, metadata and placement, no dtype or shape,
  and an empty buffer frame per layer.
- `fv.open` is left out of `__all__`, so `from fvoyager import *` keeps
  the builtin. Views stay in the full interface: they are for the person
  at the window.

### Command line and `[entry]` names (written 2026-12-24)
- `fvoyager [options] [file ...]`; `--help` (and `--version`,
  `--self-test`) need no display. Several files open as one target each
  (`openFile(f, asMosaic=false, replace=false)`), `--mosaic` as one
  mosaic.
- **`file[entry]`**, as ds9 and ginga: `io::splitEntrySuffix` splits a
  trailing `[2]`, `[AMPE]`, `['AMPE']` or `[/entry/data]` off a name;
  `io::parseEntrySpec` does so only when the whole text is not an
  existing file. Used by the window's `openFiles`, the viewer's
  `openFileForClient` and `TargetStore::openFile` (server), so Python's
  `open_file("f.fits[1]")` works everywhere. No ds9 extras (`[EXTNAME,
  ver]`, image sections, `[bin …]`).
- **Hand-off:** with files and none of `--new-window`, `--no-remote`,
  `--mosaic`, `--list-plugins`, `main` looks for the newest running
  viewer (`window` true in its connection file; `--name`
  picks one) before starting Qt, sends the files in one `open_in_window`
  request (absolute paths, `[entry]` kept) and exits: 0, or 1 if a file
  does not exist, which `main` checks and prints itself. The viewer's
  network thread acknowledges the request before the window hears of it,
  so a slow file or a busy window never delays the reply, and that thread
  touches no disk. The window then opens each file as at start-up
  (`openFile(f, asMosaic=false, replace=false)`: in the background, its
  default image, else its first table) and shows any error itself. No
  answer within 3 s therefore means the viewer is gone or hung, and a
  window starts. `fvoyager-server` has no window and answers
  `UNSUPPORTED`. Python's `open_file` is separate: it waits for the
  target. No D-Bus: the connection files already work
  on every platform. The viewer window is not raised (focus-stealing
  rules on Wayland would stop it anyway).

### Embedded interpreter
- **Not built yet; nothing links Python (2026-12-24).** Until then fvcore
  linked libpython and pybind11's headers for one thing only, a
  "Python (build)" line in `--version`, which tied every binary, the
  server's included, to the build's Python minor version. Both were
  removed. When the console is built, Python is linked into the app (or a
  console plugin), never into fvcore: `fvoyager-server` stays free of
  libpython, so one build runs on many Linux distributions. Running Python
  on the server (scripts or PyDIP next to the data) is not a goal.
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
  provides Qt 6, Qwt, cfitsio, hdf5, zeromq + cppzmq and protobuf (pybind11
  and the bundled CPython join them with the console, §9). Qt is built
  through Conan (slow first build). Each Conan build has a checked-in
  profile and lockfile (`packaging/conan/`), and its dependencies are
  built once per change, by the *Conan dependencies* workflow (CI's first
  job, `workflow_call`), into a
  `conan cache save` archive on the `conan-deps` prerelease, keyed by a
  hash of the graph's package references and IDs
  (`packaging/conan/deps.py`). CI and the packaging jobs restore it and
  install with `--build=never`; only a fork's pull request, which cannot
  publish, builds them from source. A changed set is built starting from
  the newest published one, so a bump rebuilds only the packages it moves
  and those that depend on them. `deps.py lock` updates the lockfiles
  keeping what is locked; the Conan version is pinned once
  (`packaging/conan/requirements.txt`) and DIPlib's in its
  `conandata.yml`. Release
  assets rather than the Actions cache: they don't expire and don't count
  against its 10 GB.
- **macOS:** Conan as on Windows, for every build (not Homebrew, even
  where it is installed: `conanfile.py` keeps its prefixes out of CMake's
  searches). Apple silicon only; deployment target from Conan's
  `os.version`. Apple's libc++ lacks floating-point `std::from_chars`, so
  `src/core/ParseNumber.h` falls back to `strtod_l` in the C locale.
  Stage 1 (build, ctest and the Python client tests in CI, Linux layout in
  the build tree) is written and not yet run on a Mac; next are an `.app` bundle with `macdeployqt` and the libraries it
  needs, an ad-hoc signature and a `.dmg`
  checked in CI (`otool -L`, `--self-test`), then trackpad, Retina and
  menu checks on a real Mac, and Developer ID signing and notarization.
- **Linux:** distro packages where possible (Qt 6, Qwt for Qt 6, cfitsio,
  hdf5, zeromq, cppzmq, protobuf). `cmake/FindQwt.cmake` is needed
  because Qwt ships no CMake config.
- **DIPlib:** selected by `FV_DIPLIB_PROVIDER` — `AUTO` (installed package,
  e.g. openSUSE's, if ≥ `FV_DIPLIB_MIN_VERSION`, else `FetchContent`, as
  in CI on Fedora, which installs no DIPlib package),
  `SYSTEM` (installed only) or `FETCH` (always from source). Windows,
  macOS and the portable server get it from Conan, built by FVoyager's own recipe in
  `conan_dep_recipes/diplib/`, and `conanfile.py` sets `SYSTEM` so that a
  missing package fails rather than falling back to source. Consumers get
  the `DIPlibConfig.cmake` CMakeDeps writes, under DIPlib's own names
  (`DIPlib::DIP`), so the CMake is the same as for a distro package. DIPlib's own config is left out of
  the package because it hides llvm-openmp (macOS) from Conan's graph; with
  the generated one, programs linking DIPlib get an rpath to `libomp.dylib`.
  The plan is to prebuild it with the other Conan dependencies, so that CI
  stops compiling DIPlib.
  The recipe also builds it static (`shared=False`, and without OpenMP)
  for the portable server, and leaves out DIPlib's bundled file formats (TIFF, JPEG, PNG,
  ICS, zlib) by default, because a static DIPlib can't use them. FVoyager
  reads none of those formats through DIPlib yet. When it wants TIFF, the
  likely route is reading it with ConanCenter's (or the distro's) libtiff
  and handing the pixels to DIPlib (`conan_dep_recipes/README.md`).
  PyDIP must be built against the same DIPlib as the app: with a distro
  DIPlib that means the distro's PyDIP package, if it has one.
- **pybind11 and CPython:** not dependencies until the embedded console is
  built (§9). The removed setup took pybind11 through an
  `AUTO`/`SYSTEM`/`FETCH` switch as for DIPlib, used only its headers, and
  linked `Python::Python` directly, since some distro packages do not
  define `pybind11::embed`; the console can start from that.
- **QtNodes:** `FetchContent` unless packaged.
- **toml++** (instrument profiles, §3): header-only; the distro package
  on Linux (`tomlplusplus-devel`), Conan's `tomlplusplus` on
  Windows. No `FetchContent` fallback: Windows dependencies come from
  Conan wherever ConanCenter has them.
- **CLI11** (command lines, below): header-only; an installed CLI11
  (its CMake config: `cli11-devel` on openSUSE, Conan's `cli11` on
  Windows and macOS), else `FetchContent` of `FV_CLI11_GIT_TAG`.
- **ExprTk** (Image Math, §7): one header; an installed `exprtk.hpp`, else
  `FetchContent` of `FV_EXPRTK_GIT_TAG`.
- **Ceres Solver** (histogram fitting, §7): the distro package
  on Linux (with Eigen), Conan's `ceres-solver` on Windows.
- **wcslib** (optional, `FV_WCSLIB` `AUTO`/`ON`/`OFF`): the distro
  package on Linux (`wcslib-devel`, found through pkg-config). ConanCenter
  has no wcslib recipe, so Windows, macOS and the portable server get it
  from FVoyager's own, `conan_dep_recipes/wcslib/` (wcslib 8.10), and
  `conanfile.py` sets `FV_WCSLIB=ON` so that a missing package fails the
  configure. The recipe builds the C library with a small CMake file of its
  own in place of autotools `configure` (which does not work with MSVC):
  the release tarball includes the flex-generated parsers, so no flex is
  needed, and the CMake file writes `wcsconfig.h`. Consumers get
  `wcslib-config.cmake` and `wcslib::wcslib` from CMakeDeps, and include
  `<wcslib/wcs.h>` as with the distro packages. Shared by default, which
  keeps the LGPL-3.0 terms simple; static (LGPL-3.0, like the static Qt)
  in the portable server. A wcslib DLL exports its functions but not,
  usably, its data (the headers have no `dllimport`), so fvcore uses no
  wcslib data such as `wcs_errmsg[]`. Built and tested on Linux, static
  and shared; not yet built with MSVC or Apple Clang. Without wcslib
  `FV_HAVE_WCSLIB` is off and FITS headers give no world coordinates.

### Configuration

`fvoyager` and `fvoyager-server` read their settings in layers, later
winning: defaults, system-wide TOML files, the user's TOML file, a
`--config FILE` (or `$FVOYAGER_CONFIG` / `$FVOYAGER_SERVER_CONFIG`),
environment variables, the command line. The files are `fvoyager.toml`
and `server.toml` in the platform's configuration folders:

| | System-wide (lowest first) | User |
|---|---|---|
| Linux | `/etc/fvoyager`, then `$XDG_CONFIG_DIRS/fvoyager` (default `/etc/xdg`), least important first | `$XDG_CONFIG_HOME/fvoyager` (`~/.config/fvoyager`) |
| Windows | `%PROGRAMDATA%\FVoyager` | `%APPDATA%\FVoyager` (roaming: preferences follow the user) |
| macOS | `/Library/Application Support/FVoyager` | `~/Library/Application Support/FVoyager` |

As written: `fv::config` in fvcore (`fv/core/Config.h`, on toml++) holds
a program's keys (`Schema`: dotted TOML name, type, default, choices or
range, one line of help), reads the layers, and records each value's
`Origin` (`--print-config` prints them, as valid TOML). A key's variable
is the prefix and the key in capitals, dots as underscores
(`FVOYAGER_FILES_MEMORY_MB`, `FVOYAGER_SERVER_FILES_MEMORY_MB`); lists
are split on the path separator or written as a TOML array. Unknown keys,
values of the wrong type and files that do not parse are reported and
skipped, not fatal; the same mistakes on the command line exit with code
2. Command lines are parsed with CLI11 (`fv/core/ConfigCli.h`,
header-only, so only the programs link it): `--config`, `--set
KEY=VALUE` and `--print-config` for both, options with a key
(`--name`, `--root`, `--open-files`…) mapped onto it, and `--help`
followed by the keys, their variables and the files searched. CLI11's
own config-file support is not used: its precedence puts files above the
environment.

The viewer's keys are the preferences of File ▸ Settings
(`src/app/AppConfig.cpp`); state the program keeps for itself (window
layout, last folder, locks, the open dialog's checkbox, per-file view
memory) stays in QSettings. The dialog writes the user's file
(`Config::saveUser`): other keys are kept, comments are not (toml++
does not keep them), and a value equal to what the defaults and
system files give is removed rather than written, so a later system-wide
change reaches the user. Keys set by `--config`, a variable or the
command line are greyed out in the dialog with the source in the
tooltip, and not written. Preferences of earlier versions are moved from
QSettings into `fvoyager.toml` on the first start (only if the file does
not exist yet), then removed from QSettings. Qt's own options
(`-platform`, `-style`…) are taken out before CLI11 parses the rest and
given to QApplication.

### Packaging
Released as many ways as feasible, in this order of priority: Flatpak,
AppImage, a Windows installer, a macOS `.dmg`, a conda package, and a
portable Windows `.zip`. CPack makes whatever it can (NSIS and ZIP on
Windows, DragNDrop on macOS, AppImage, archives); Flatpak and conda build
from source with their own recipes, through the same install rules.
Decisions (2026-12-24): licence BSD-3-Clause (`LICENSE`); application ID
`io.github.weatherhead99.FVoyager` (`FV_APP_ID`); NSIS for the Windows
installer; AppImages built with Conan on an old-glibc (manylinux) base.
Everything packaging-specific lives in `packaging/`.
- **Stage 0 (as written, 2026-12-24):** `LICENSE`; the desktop entry
  (`data/fvoyager.desktop.in`), hicolor icons and AppStream metainfo
  (`packaging/fvoyager.metainfo.xml.in`) installed under the app ID, which
  is also the Wayland/portal desktop file name; `packaging/FVPackaging.cmake`
  (CPack metadata, licence and README in the doc folder, default generators,
  a source package); `packaging/icons/fvoyager.ico` and `.icns`, packed from
  the PNGs by `make_platform_icons.py`, not used yet. Settings stay under the
  organisation name "FVoyager".
- **Flatpak (as written, 2026-12-24, not yet built; the first CI runs stopped
  at Eigen, which refuses in-source builds, so every CMake module now has
  `builddir: true`):**
  `packaging/flatpak/io.github.weatherhead99.FVoyager.yml` on
  `org.kde.Platform` 6.10 (Qt). Built
  as modules, each a git source pinned to its release tag and commit:
  Eigen 3.4.0, toml++ 3.4.0, cfitsio 4.6.3, HDF5 1.14.5
  (C and C++, zlib), libzmq 4.3.5, cppzmq 4.10.0, Abseil 20240722.1 and
  Protobuf 29.3, Ceres 2.2.0 (miniglog), DIPlib 3.6.1; Qwt 6.3.0 from its
  SourceForge tarball (qmake; `qwtconfig.pri` edited for the prefix and to
  skip the designer plugin). FVoyager is built from the checkout with
  `FV_DIPLIB_PROVIDER=SYSTEM`, no tests and,
  for now, no wcslib. `CMAKE_POLICY_VERSION_MINIMUM=3.5` in the environment
  lets CMake 4 configure the older CMake lists. Permissions: Wayland with
  X11 fallback, DRI, IPC, network, host files (neighbouring files are read
  without a portal grant), the SSH agent. CI: the *Packages* workflow
  (`.github/workflows/packages.yml`; release tags `vX.Y.Z` only, no
  pre-releases, and by hand) builds it in Flathub's KDE 6.10 container and keeps
  the bundle. The header-only ExprTk 0.0.3 and CLI11 2.7.2 are modules too. Open: whether the runtime has an `ssh` client for server
  connections (otherwise one must be built in, or `flatpak-spawn --host`
  used); wcslib; screenshots in the AppStream file for Flathub; a raise to
  a newer KDE runtime.
- **Next (paused 2026-12-24):** AppImage (Conan on manylinux, the libraries
  bundled with `qt_generate_deploy_app_script` or `file(GET_RUNTIME_DEPENDENCIES)`,
  since CPack's AppImage generator, CMake ≥ 4.2, gathers none itself); the
  Windows installer (NSIS with the icon and the non-Qt DLLs bundled, the
  executable's icon); the macOS app bundle (plugins and profiles inside it,
  `macdeployqt`, ad-hoc signing, DragNDrop); conda (a recipe on
  conda-forge's packages); a release workflow that attaches them all to a
  GitHub release on a `v*` tag. (Packages no longer carry libpython:
  nothing links it since 2026-12-24, §9.)
- **Portable `fvoyager-server` (as written, 2026-12-24, not yet run):**
  one static binary for Linux hosts such as cluster nodes, copied there
  with nothing to install; Linux x86_64 only, since the Windows and macOS
  packages of the whole app carry their own (shared) server. Oldest hosts
  wanted: Ubuntu 22.04 (glibc 2.35) and Debian 12 (2.36). Built in
  `quay.io/pypa/manylinux_2_28_x86_64` (glibc 2.28, gcc-toolset, whose
  libstdc++ links its newer parts into the binary), so RHEL/Rocky 8 work
  too. Dependencies from the usual `conanfile.py` with the profile
  `packaging/conan/linux-portable-server`: `*:shared=False` and the
  recipe option `with_viewer=False` (Conan's `with_` convention, default
  `True`), which drops Qwt and the freetype pin, builds Qt without GUI or
  Widgets, and sets CMake's `FV_BUILD_VIEWER=OFF`. That option leaves out
  fvui, the app, the plugins and their tests and finds Qt Core only;
  fvcore and DIPlib stay shared. Because Qt is static, the recipe also
  sets `FV_CORE_STATIC=ON` (an error with the viewer on, whose plugins
  link a shared fvcore), which makes fvcore (`FV_CORE_STATIC_DEFINE`) and a
  source-built DIPlib static, so a static Qt Core is linked once and the
  server is one file. A headless build on distro packages keeps shared
  libraries like any other. DIPlib
  without OpenMP (libgomp is missing on many hosts). *Since:* DIPlib
  comes from FVoyager's Conan recipe, static by the profile's
  `*:shared=False` and with `diplib/*:multithreading=False`, and the
  profile names gcc-toolset-14 and has a lockfile
  (`packaging/conan/`). wcslib comes from FVoyager's Conan recipe too, static
  likewise, so the server gives header WCS; Qt builds with
  `qt/*:compiler.cppstd=gnu20`, since GCC's strict C++20 turns off the
  `__int128` Qt needs. `fvoyager-server`
  gained `--self-test` and lists its libraries in `--version`. CI: the
  *Packages* workflow builds and tests it, checks the binary needs at
  most `GLIBC_2.28` and `GLIBCXX_3.4.25` and links only the C and C++
  runtimes, keeps a `.tar.gz`, and runs `--version` and `--self-test` on
  bare `ubuntu:22.04`, `debian:12` and `rockylinux:8`. Rejected: building
  on Ubuntu 22.04 (no margin, and still every library to bundle), fully
  static musl (untested for DIPlib and HDF5, slow allocator), AppImage
  (needs FUSE, aimed at desktops). Open: whether Conan's static Qt Core
  builds as configured; DIPlib's OpenMP, if server-side
  computation ever needs it (libgomp linked statically).

### Repository layout
```
CMakeLists.txt
conanfile.py
LICENSE
cmake/                FindQwt.cmake, FVPlugins.cmake, helpers
packaging/            CPack setup, AppStream template, platform icons, package recipes
docs/                 DESIGN.md, BUILDING.md, the manual (Sphinx: index.md, manual/, python/, developer/)
proto/fvoyager/v1/    fvoyager.proto (remote API schema)
src/core/             fvcore: document, frame, pyramid, render, io, remote API
src/ui/               fvui: canvas, histogram/LUT, gradient, plugin SDK
src/app/              main window, server connections, application entry point
src/server/           fvoyager-server (headless, fvcore only)
plugins/              cutline, histogram, fft, table, plot, overscan, spacenav, ccdregions, archon
profiles/             shipped instrument profiles (TOML)
python/src/fvoyager/  Python client package (tests, tools, examples beside it)
tests/                ctest tests, fvoyager-test-server
```
Planned and not there yet: the processing graph and the embedded Python
console (fvcore/fvui), a node editor, and instrument plugins (milestone 6).

## 11. Milestones

1. Build skeleton: CMake + Conan + FindQwt, empty app, CI on Linux and Windows.
   *(Written; CI in `.github/workflows/ci.yml`.)*
2. Core model + FITS loading + single-layer canvas with pyqtgraph-style
   histogram/gradient. *(Written.)*
3. Mosaics of one file: Frame/Layer model and multi-layer canvas;
   `SourceRef`; DETSEC and grid placement; File ▸ Open Mosaic… and "Show
   all HDUs as mosaic"; Layers dock, per-layer cursor readout, header and
   regions; shared/per-layer levels. Target: a single LSST CCD (16 HDUs).
   *(Written; formerly "3a".)*
4. **ZeroMQ API + Python client** (Jupyter workflow, §8–9): show/stream
   arrays to named targets, read back regions, ROIs and layer data, events;
   several viewers, connection files, SSH tunnels and CURVE for remote
   hosts. Moved forward: the Python/ZMQ integration is the priority.
   *(Written, except CURVE: see the notes. ROIs added.)*
5. **Headless server and remote viewing** (§8, Headless server):
   `fvoyager-server` on the host where the data is holds targets shown by
   scripts there and opens files from its disk; the viewer connects over an
   SSH tunnel (command and events ports) and pulls pyramid tiles for what
   is on screen, with histograms, statistics and profiles computed on the
   server. Brings the core of milestone 7's tile pyramid
   forward. Target: a full-resolution ZTF or DEIMOS file on a cluster,
   browsed interactively from a laptop. *(Mostly written: the pyramid
   with `mean` downsampling, computed in the background; remote tiles and
   geometry; the viewer side (Connect to Server, SSH tunnel, Servers dock);
   histograms, profiles, cut-outs and area statistics on the server;
   `fvoyager-server` serving targets and `--root` files, one HDU at a time
   or as a mosaic; the same from the Python client; reopening a dropped
   tunnel. Left: trying the target data at full scale on a remote host. See the notes.)*
   *Before milestone 6:* world coordinates (§3): header WCS through
   wcslib, a linear map from a profile or set by hand, shown in the cursor
   readout and on the axes. *(Written in the viewer, with the hand-set
   dialog, and per target from Python and through the remote API.)*
6. Multi-file mosaics: grouping/placement registry; instrument
   profiles (§3, Instrument profiles), which hold the layout descriptions; multi-file Open Mosaic…; instrument plugin directory;
   save/load mosaic definitions; File ▸ Add Files as Layers… (§3,
   Mosaics). Target: DEIMOS upgrade (8 detectors × 2
   outputs). *(Formerly "3b", then 5.)* The DEIMOS DTU test files' DETSEC
   and BIASSEC are wrong and are being fixed upstream; the DEIMOS DTU
   profile places outputs from its detector types and does not use them,
   and the core parser lists them greyed out with the reason
   (`io::unreadableHeaderSections`). *(Profiles steps 1–3 and 5 written:
   the format, the library, placement and world coordinates, the window,
   and several files at once. Left: the plugin parts, the server and
   Python, instrument plugins (§3, steps 4, 6 and 7), and saving mosaic
   definitions.)*
7. Tile pyramid for local files, a file cache, background loading and
   partial reads, so large mosaics (ZTF, DEIMOS at full resolution) stay
   interactive. *(Formerly "3c", then 6. The pyramid came with milestone
   5. The file cache, loading off the GUI thread, mosaics that fill
   in and partial reads in the viewer are written; partial reads on the
   server are left. See "Milestone 7" below.)*
8. Embedded Python console + PyDIP.
9. HDF5 loader and dataset browser. *(Mostly written: the loader, with
   MATLAB v7.3 MAT-files; the HDU list shows the file as a tree, groups
   with their attributes, and tables open in the Table plugin. Large
   datasets are read in parts in the viewer, milestone 7 step 4.)*
10. Plugin SDK; histogram and cut-line plugins. *(Started early, after
   milestone 4: SDK, loader, cut lines and histogram written, then the
   FFT, Table, Overscan, SpaceNavigator, CCD Regions and Archon plugins; see §7. Instrument,
   layout and processor plugin kinds follow with milestones 6 and 11.)*
11. Processing graph core + executor; node editor UI. Overscan
   subtraction becomes a node here.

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
  pass. Each replot redraws the visible tiles of the pyramid level that
  matches the zoom (milestone 5 notes), so this stays cheap for zoomed-out
  large images. File ▸ Settings… can still switch back to the snapshot
  panner (`CanvasView::setLivePanning`).
- User preferences are edited in `SettingsDialog`, which holds them as
  `fv::app::AppSettings`; since milestone 7 they are kept in
  `fvoyager.toml` (§10, Configuration), before that in QSettings.
- The HDU list dock (`fv::ui::HduList`) switches HDUs; milestone 3 added
  mosaic mode, with several HDUs as layers of one frame. Files stay open
  through `io::FileCache` (milestone 7).
- Rendering (`fv::renderPlane`) folds stretch + colour map into a 4096-entry
  table. It first coloured one full-resolution ARGB image per view; since
  milestone 5 it colours pyramid tiles, only those on screen.
- `fvcore`/`fvui` are built with hidden symbol visibility on Linux too, so a
  missing export macro fails the Linux build instead of only Windows.
- CFITSIO takes narrow paths: non-ANSI file names on Windows will need
  attention (short path names or a wide-char open) before release.

### Milestone 3 implementation notes
- Core: `Affine2D`/`PixelRect`/`Bounds` (Geometry.h), `Frame`/`Layer`/
  `SourceRef` (Frame.h), `ILayoutProvider` with `DetsecLayout` and
  `GridLayout` plus `autoLayout` (Layout.h), and `io::loadMosaic` /
  `io::frameSectionRegions` (Mosaic.h). Simple mode is
  `Frame::single(document)`: one code path for both modes.
- DETSEC placement shows only DATASEC pixels (crop), so overscan/prescan
  never overlap neighbouring outputs. Binning (DETSEC longer than DATASEC)
  scales the layer.
- Each layer is drawn by an `ImageLayerItem` through layer→frame→screen
  `QTransform`s (`flipY = false`: image row = data row), visible pixels
  only. Originally every layer was re-rendered whole on a level change;
  since milestone 5 only the visible pyramid tiles are.
- Statistics, histograms and auto levels cover the visible layers
  (multi-plane overloads in Display.h); per-layer auto levels are an option,
  and dragging the shared levels switches it off.
- Regions in a mosaic are grouped by name in the Regions dock (one row
  toggles e.g. every DATASEC). Regions that belong to a layer (header
  sections, CCD regions, Archon tap outlines) hide with it; ROIs and other
  frame-wide regions stay.
- All of a mosaic's HDUs were read up front, on the GUI thread; milestone 7
  changed that (a file cache, background loading, partial reads).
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
  the user's own choices survive updates. Files opened in the window are
  targets like any other (§8, Files as targets), each keeping its record
  (view, plane, levels, display settings, trims, turns, world; see §8,
  Target settings and Keep View). Closing the shown target falls back to
  the newest remaining one. Requests with an empty name read the
  displayed target, so Python can always fetch what is on screen.
- Python client (`python/fvoyager`): pure Python (numpy, pyzmq, protobuf);
  committed `_pb2`, generated by a pinned protoc (29.0 from grpcio-tools
  1.71.0, `python/tools/generate_proto.py`) rather than whichever protoc is
  installed, since Python protobuf refuses generated code newer than its
  runtime; ctest `python.proto_current` fails when it no longer matches the
  `.proto` (compares the embedded descriptor, so any protoc can check it);
  zero-copy send and receive;
  tests run against `fvoyager-test-server` (a `TargetStore` behind a
  `RemoteServer`, from `tests/`).
- ROIs (rectangles here; circles and ellipses came later, §12): an ROI is a `Region` with source `"roi"`
  (`fv/core/Roi.h`), snapped to whole pixels (edges on half-integers; a
  pixel is inside when its centre is; a box thinner than a pixel becomes
  the pixel holding its centre). They are kept per target (across `show`
  updates) and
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
  reset by `fit`) and applied once when it is shown. `get_data` and `get_roi_data` take an optional plane
  and then return 2-D arrays.
- Not done yet: CURVE for direct non-local connections (a non-loopback bind
  is refused; use `connect(ssh=...)`) and polygon ROIs.

### Milestone 7: the file cache and loading in the background
**Measured first** (2026-12-24, a 16-HDU 2048 × 4096 int16 FITS file,
256 MB, warm page cache): opening it uncompressed takes 0.1 s, the whole
mosaic included, so plain local FITS is not the problem. Compressed is:
the same file gzipped took 1.3 s, and one HDU of it 2.0 s, because cfitsio
decompresses the whole file on open and the window opened it twice (once
to find the entry, once to load it), and again on every HDU switch. Cold
or network disks and whole exposures of many files add to that.

Steps:
1. **`io::FileCache`** (written): a process-wide set of open
   `ImageFile`s, keyed by path, reopened when the size or modification
   time changes, least recently used closed beyond 16 files or about
   1 GiB held decompressed (`estimatedBytes`: a gzipped FITS file's HDU
   sizes; other files read from disk as asked and count 0). Readers of
   one file take turns through a `Lease` (a recursive per-file lock, as
   cfitsio and HDF5 handles are not thread-safe; the same thread may
   lease a file twice); files in use are never closed under a reader.
   Limits: File ▸ Settings ▸ Files, *Keep open* and *Memory for open
   files* (`files.open`, `files.memory_mb` in `fvoyager.toml`), and
   `fvoyager-server --open-files N --open-files-memory MB`.
   Used by the window's loading (`openFiles`, `loadForTarget`,
   `fileListing`, profiles' primary headers, Open Whole Exposure), the
   viewer's and the server's `open_file`, `read_header` and
   `list_hdus`, and Image Math's header lookups. Plugins' own handle
   (`FileState::handle`, held as long as the file is shown) is still a
   separate open. Result on the gzipped file: the first HDU 1.0 s, every
   later one, or the whole mosaic, 0.06–0.16 s. Tested in
   `core.file_cache` (reuse, changed files, limits, six threads).
2. **Loading off the GUI thread** (written): File ▸ Open, Open as
   Targets, drops, files on the command line, HDU switches (the HDU
   list, Ctrl+PgUp/PgDn, Swap), Ctrl+M, double-clicking a layer, Open
   Whole Exposure, Add Files as Layers and changing the profile all read
   on a worker; the window stays responsive, the status bar says
   "Loading …" with the busy cursor. As written: `MainWindow::loadTarget`
   is static and touches nothing of the window; what it needs (the
   profile library, each file's profile chosen by hand and Show Outputs
   Whole) is copied into a `LoadContext` first, on the GUI thread.
   `startLoad(key, what, work, done)` runs `work` on the window's own
   `QThreadPool` (two threads; destroyed with the window, which waits
   for running loads) and posts `done` back to the GUI thread, where
   names, memory, Keep View and showing happen as before
   (`finishReload` for reloads). A load with the same key supersedes an
   earlier one, whose result is dropped: `target:<name>` for reloads, so
   pressing Ctrl+PgDn five times quickly lands on the fifth HDU only
   (`pendingEntry_` lets stepping go on from the entry still loading),
   and `open` for opening in place of the current file, so only the last
   of several quick drops lands. Opening as new targets is never
   superseded. Results are checked again on arrival (a target closed
   meanwhile is skipped; the file it replaces is only closed if it is
   still there). Python's `open_file` stays synchronous (its reply needs
   the target), as does Show in New View; Open Whole Exposure still
   finds the exposure's other files (their primary headers, cached) on
   the GUI thread before loading them in the background. Thread safety: HDF5 as
   distributions build it is not thread-safe, so every call into it
   holds one process-wide recursive lock (taken by `QuietErrors`, which
   starts each entry point, and by `Id` when closing); cfitsio is locked
   the same way only when `fits_is_reentrant()` is 0 (`LibraryGuard`;
   openSUSE's is reentrant, the Flatpak builds it with
   `-DUSE_PTHREADS=ON`, and `conanfile.py` sets `cfitsio/*:threadsafe`,
   with pthreads4w on Windows; `fvoyager --version` says which). Measured on the gzipped
   256 MB file opened at start-up: 93 Python requests answered during the
   2 s load, the slowest in 28 ms. Tested: `core.hdf5` "threads" (three
   threads reading two files 200 times each); the window's side by hand
   in a virtual display.
3. **Mosaics that appear progressively** (written): a mosaic of any
   format with 32 MB of pixels or more (from each entry's axes and pixel
   type) is placed from its headers first, shown at once with its
   outlines and header sections, and drawn layer by layer as the pixels
   arrive. As written: `fv::io::planMosaic` lays the layers out from
   their headers and listed sizes (`ImageFileEntry::axes`, which must be
   the size a read gives) with placeholder `fv::PendingPixels` (a `RemotePixels` of the
   planned size and header, whose tile source has no tiles; `Layer::pending()`),
   and `fv::io::readPlannedLayers` reads them, one thread per file (up to
   four), calling back per layer and stopping once cancelled.
   `loadTarget(..., plan)` plans when it is worth it; the load's work
   then delivers the placed target early through its `LoadSink` (the
   `done` step runs as for any load: names, memory, showing) and goes on
   reading on the same worker, posting the layers read to the window at
   most every 200 ms. `TargetStore::fillPending` swaps the documents in
   for the pending layers of every target holding them (matched by the
   placeholder's pointer, so a copy made meanwhile fills too) through
   `showFrame`; when none holds them any more (closed, replaced,
   superseded) the read is cancelled, as it is when a later load with
   the same key starts or the window closes. `ImageView` keeps the
   pyramids of layers whose document is unchanged across these updates
   and makes its auto levels again from what has arrived until every
   layer is there (the user's own levels win); levels of a mosaic still
   being read are not remembered for it. A request that needs the pixels
   (Python's `data()`, ROI data and statistics, Image Math, histograms
   and profiles through `pullFrame`) reads the layers still pending
   itself (`TargetStore::resolvePixels`) rather than answer with some of
   them. Gzipped files gain little: cfitsio unpacks the whole file when
   opening it, before any layer can be placed; tile-compressed (`.fz`)
   and plain files on slow disks gain most. Measured on a 16-HDU
   tile-compressed file (2048 × 4096 int16 each, 119 MB): the placed
   mosaic shows at once and fills in over about a second, where it
   showed nothing until all was read before. Tested: `core.mosaic`
   "FITS mosaic planned, then read" (the plan matches the full load,
   each layer read once, cancelling); the window by hand in a virtual
   display (levels as layers arrive, quick switches back and forth,
   Python reading mid-load, quitting mid-load).
   HDF5 files, MAT-files, `.npy` and Archon frames are placed first the
   same way (since 2026-12-26; FITS only before). HDF5 reads take turns
   under the HDF5 lock unless a thread-safe HDF5 is used. HDF5 files
   mostly hold one large dataset, so step 4 matters
   more for them.
   The load hands the window its files' entries with the frame
   (`LoadedTarget::listings`): the reader holds each file until its last
   layer is read, so a window that opened it again for its HDU list
   would wait for all of them.
   A ring (`fv::ui::LoadingRing`, a child widget of the canvas, so its
   turning never redraws the image) shows that something is read.
   `ImageView` counts its own frame's pending layers; the window only
   tells each view whether anything is read and whether it is for that
   view (`ImageView::setReading`), which also ends the ring when a read
   fails part way and leaves layers pending. While layers are awaited the
   sidebar histograms use 250,000 samples instead of 4 million, because
   they are made again for every batch on the GUI thread.
4. **Partial reads (viewer done; the server next).** Images too large
   to hold comfortably are read in parts from disk as they are looked
   at. Decided with the user: read in parts above 20 % of physical
   memory, read whole at most 50 % (both settings, `files.read_in_parts`
   and `files.whole_read_limit`, in % of memory); operations that need
   every pixel read whole up to that limit and are refused beyond it;
   the overview is a quick strided sample first, exact averages after;
   the viewer first, `fvoyager-server` as the next step. As written:
   - `ImageFile::canReadRegion` / `readRegion(hdu, plane, x0, y0, w, h,
     step, float*)`: a rectangle of one plane as float, every `step`-th
     pixel, blanks and non-finite values as NaN. FITS through
     `fits_read_subset` (not for files cfitsio unpacks whole: gzip,
     compress, bzip2, found from their magic bytes), HDF5 through a
     strided hyperslab (`_FillValue` as NaN; not MATLAB, complex or
     compound). Other formats read whole as before.
   - `fv::io::FilePixels` (`fv/core/io/FilePixels.h`), a `RemotePixels`
     of the image's size, type and header. Its tile source reads level-0
     tiles on demand; coarse levels come first from strided reads
     (sampled) and are replaced by averages of the finer level as those
     are read, down to level 4 (`kExactLevels`); coarser levels stay
     sampled. Tiles go through the pyramid's shared tile cache and
     workers, now in the internal `src/core/TileCache.h` shared by
     `Pyramid` and `FilePixels`.
   - Its frame server answers from the file: cut-outs, ROI statistics,
     profiles (the line's bounding box) and histograms; a histogram over
     more than 64 MB of floats streams through the file in strips (a
     first pass for the range, a second for the counts). `readWhole`
     reads it whole within the limit, else throws with the image's size.
   - `ReadLimits` (current percentages; `partsAbove`, `wholeLimit` in
     bytes from `physicalMemory()`), set from the settings;
     `readsInParts(file, hdu)` decides per image.
   - The window makes `FilePixels` layers when an entry reads in parts,
     also within mosaics (planned like step 3, the in-parts layers
     swapped in, the rest read). `TargetStore` serves `geometry()` from
     the header, ROI data and statistics from the file, and `data()`
     through `readWhole` (refused as a bad request beyond the limit);
     Image Math reads such operands whole the same way.
   - `FilePixels::tile` makes a pyramid tile for the remote API's
     `tiles()` (and so Python's `pyramid_level()`) from the file, now, on
     the request's thread: level 0 in the image's own type, levels up to
     `kExactLevels` downsampled from full resolution by the requested
     method over the layer's shown pixels, coarser ones strided samples.
   - A mosaic with layers read in parts is planned from the listing for
     any format (`planMosaic`), so HDF5 mosaics keep
     to the limits too; `readPlannedLayers` refuses a layer whose read
     size differs from the listed one rather than misplace it.
   - Of `openFiles` calls running side by side (new targets, e.g.
     `fvoyager a.fits b.fits`), only the one started last is shown when
     it lands (`openSerial_`), whichever is read first.
   Limits: profiles read the line's bounding box, so a long diagonal may
   hit the limit; the FFT plugin reads the area it transforms (within the
   limit) and Overscan leaves layers read in parts out; downsampling
   methods with a margin see no data beyond each tile's edge in
   `FilePixels::tile`; while a mosaic's remaining layers are read
   (step 3) the file is leased to that read, so tiles of the same file
   wait for it. Measured on an 8192² float32 image (256 MB) with the
   limits set low: opens at once, the first picture is the sample;
   `data()` 0.28 s; the whole-image histogram streamed in 0.99 s and
   matched numpy exactly. Tested: `core.file_pixels` (region reads from
   FITS and HDF5 with stride, plane, blanks; tiles at levels 0 and 2,
   cut-outs, ROI statistics, histogram totals, whole reads and the
   refusal, API tiles at levels 0 and 1 over a crop, an HDF5 mosaic
   planned and read; `core.config` ranges of decimal keys); by hand in a virtual display and from Python (FITS, HDF5,
   a 16-HDU mosaic read in parts, the refusals).
   Next: the same for `fvoyager-server`, whose pyramid and tile path are
   shared, so most of this carries over.

### Milestone 5 implementation notes (so far: the pyramid, remote tiles, the viewer side)
- `fv::Pyramid` (`fv/core/Pyramid.h`): built from a `PlaneView` plus an
  owner that keeps its data alive. Level sizes halve, rounding up, until
  both sides fit in one 256² tile. Level 0 tiles are views of the plane
  (native type and blank value, `cropView`); tiles of higher levels are
  float32 with NaN for no data, computed on first use from the level below
  (recursively; a `Downsampler` gets the finer pixels with its margin, NaN
  outside the image) and kept in one process-wide LRU cache for all
  pyramids (512 MB by default, `Pyramid::setCacheBudget`). Evicted tiles
  are recomputed. Thread-safe.
- Background computation: `Pyramid` is the first `TileSource`. Requested
  tiles go to one detached pool of worker threads for all pyramids (cores
  − 1, 1 to 8); each `request` replaces that pyramid's queued jobs (so one
  pyramid serves one canvas item), jobs hold a weak pointer and are skipped
  once the image is gone, and `onReady` runs on the worker. A tile of
  level n computes the level n − 1 tiles under it on the same worker if
  they are missing, so different tiles of a view are built in parallel.
  The cache and pool are never destroyed, so workers can still be busy as
  the process exits.
- `ImageLayerItem::draw` (GUI thread) never computes a tile: it colours
  the ready tiles of the wanted level, draws the nearest coarser ready
  tile under each missing one, and requests the missing ones nearest the
  middle of the view first (an empty request cancels once all are there).
  Arrivals are posted to the GUI thread and coalesced into one replot per
  30 ms. View ▸ Diagnostics ▸ Show Pyramid Tiles outlines missing tiles dashed, with “…”.
- `ImageView` keeps one pyramid per layer for the current plane, built on
  the first render from the layer's shown part and rebuilt when the crop or
  plane changes. `CanvasLayer` carries the pyramid, its origin in the
  layer and the display settings instead of a rendered image.
- `ImageLayerItem::draw` uses the coarsest level whose pixels are at most
  one screen pixel (`levelFor`), colours the visible tiles with
  `renderPlane` into one `QCache` shared by all layers and views (keyed by
  item and a generation that `setSource` bumps, so stale tiles age out; so
  panning re-colours nothing) and draws each tile with the layer
  transform, nearest-neighbour, clipped to the crop. Checked for seams at
  tile edges on levels 0–3 and for overscan bleed at crop edges.
- File ▸ Settings… ▸ Image Pyramid sets both budgets
  (`pyramid.memory_mb`, default 512, and `pyramid.colored_tiles_mb`, default
  256) and can turn the pyramid off (`pyramid.enabled`,
  `ImageView::setPyramidEnabled`, applied to every view at once): every
  view then draws level 0 at any zoom (each screen pixel shows one data
  pixel, nearest-neighbour, so zoomed out it aliases, as before the
  pyramid) and the sidebar histograms read every pixel. View ▸ Diagnostics ▸ Show Pyramid Tiles outlines the drawn tiles with their
  level and index (not saved). `python/examples/pyramid_demo.py` shows a
  2048² test image (zone plate, one-pixel checkerboard, hot pixels) and
  zooms through its four levels.
- Timings for a 12000 × 12000 float32 plane (Xvfb): the first fitted view
  computed the coarse levels in its paint, 0.36 s, before they moved to
  the workers; now no paint takes more than ≈ 16 ms, and a 16000² plane
  (256 Mpix) is complete at level 4 within ≈ 1 s of being sent from
  Python, the transfer included. Later paints take 2–6 ms; a
  level change paints in 2.5 ms instead of re-colouring 144 Mpix (≈ 0.4 s
  before). With the sidebar histograms read from a decimated level (factor
  8 here, 2.25 Mpixel), a whole level change takes ≈ 25 ms instead of
  ≈ 0.9 s (≈ 1.25 s before the pyramid).
- Thread safety: ThreadSanitizer finds no races in `test_pyramid`, which
  has a stress test (six threads requesting overlapping tiles, reading
  them synchronously and dropping pyramids with work queued, under an
  eight-tile cache), nor in `test_remote`. The UI callback only copies a
  `shared_ptr` on the worker and posts to the GUI thread. libzmq is not
  instrumented, so its I/O thread's hand-offs are reported as races;
  `tests/tsan.supp` hides reports with a libzmq frame. A TSan build:
  `-DCMAKE_CXX_FLAGS=-fsanitize=thread` (and the linker flags) in a
  separate build directory, then
  `TSAN_OPTIONS=suppressions=tests/tsan.supp ctest`.
- Remote tiles, protocol: `get_geometry` returns every layer's header
  without pixels (numpy shape, dtype of the displayed values, metadata,
  transform, crop), its shown rectangle, its blank value and the tile size.
  `get_tiles` names a layer (empty: the only one), plane, level, up to 64
  tiles and a method (empty: `mean`) and returns one array per tile: level
  0 in the layer's dtype, higher levels `<f4` with NaN for no data. The
  pyramid covers the shown rectangle, as the local one does, and every
  source takes its level sizes from `TileSource::levelSizes`, so remote
  tiles line up with local ones. Old servers answer `UNSUPPORTED`.
- Remote tiles, server: `RemoteApi::geometry`/`tiles` default to
  `UNSUPPORTED`; `TargetStore` implements them for its targets. It keeps one pyramid per document, version, plane, shown
  rectangle and method, holding its own reference to the pixels (an update
  cannot free them under it), and drops it when no target
  holds that document any more (checked on show, close and each tile
  request). Tiles are computed on the host thread for now, so a burst of
  coarse tiles delays other requests; moving them to the worker pool is a
  later step.
- Remote tiles, client: `TileFetcher` is one background thread with its
  own `RemoteClient` (the viewer sets a 20 s timeout), shared by all of a server's
  `RemoteTileSource`s, with an LRU cache (256 MB by default). It sends
  batches of up to 16 tiles of one layer and level, most wanted first, and
  calls the source's `onReady` once per batch. A failed request is kept
  as `lastError()` and not retried until the canvas asks again; the
  client is recreated after an error, so a late reply cannot be mistaken
  for the next one. `RemoteTileSource` is a `TileSource`, so
  `ImageLayerItem` draws it unchanged; dropping a source cancels its queue
  and frees its tiles.
- Viewer side: `fv::Layer` has an optional `remote` (`fv::RemotePixels`:
  sizes, header, the rectangle its tiles cover, and a new tile source per
  caller and plane) instead of a document; `Frame` bounds, hit tests and
  plane counts count such layers; `TargetStore::data` skips them, and the
  analyses go to the server (below). A server's target
  is shown as a remote target of the window's own store named
  `host:server/target` (`local:` on this computer) through
  `TargetStore::showFrame`, so the Targets list, switching, views,
  ROIs and trims work unchanged; its layers are
  `remote::RemoteLayerPixels` over one `TileFetcher` per connection.
- `ImageView` draws a remote layer from its tile source, placed at the
  server's shown rectangle and clipped to the local crop (so trims work and
  keep the fetched tiles: sources are kept while the layer's pixels and
  plane are the same). Histograms and auto levels use the coarsest level
  (one tile, through a second source so the canvas's requests do not
  cancel it): a mean level, so the display panel's histogram is narrower
  than the data's (the Histogram plugin's is exact). Auto levels computed before it arrives are
  redone when it does, unless levels were set meanwhile. The cursor readout
  shows values from level-0 tiles once they are loaded (zoomed in), else
  "… (zoom in for values)".
- `ServerConnection` (app): lists servers on this computer
  (`listViewers`) or on a host by running `ssh -o BatchMode=yes host sh -c
  '…'` with the script of `python/src/fvoyager/ssh.py`; connects directly
  or through `ssh -N -L` for the command and event ports (local ports from
  `RemoteClient::freeLocalPort`, ready when `hello()` answers, ≤ 15 s);
  polls events every 200 ms. An updated target refetches its geometry
  (coalesced, 100 ms) and its tiles as they are drawn; a removed one closes
  its mirror. When the fetcher times out, the Servers dock marks
  a server "(not answering)" until requests work again, or
  "(disconnected)" when ssh exits. Listing and connecting run as a
  `ServerJob` (the window stays responsive; the server shows as
  "(connecting…)"; deleting the job cancels it and stops its ssh). Connect to Server remembers ten hosts.
- Checked in the GUI against `fvoyager-test-server` on this computer: an
  8000 × 6000 float image (fit, zoom to level 0, values), a two-layer
  grid mosaic, a cube's planes, an update on the server (redrawn with the
  view and levels kept), a target closed there, Disconnect, and the server
  killed while shown (coarser tiles stay, then "not answering"). The SSH
  path works against a real headless host (checked by the user,
  2026-12-17).
- Remote analyses: the viewer has only tiles of a server's layers, so
  `frameHistogram` (the Histogram plugin's computation, now in the core),
  `lineProfile`, `frameRaster` and `roiStats` hand a frame with remote
  layers to its `fv::FrameServer` (`RemotePixels::server()`); plugins and
  the ROI panel call them as before. The requests (`get_histogram`,
  `get_profile`, `get_raster`, `get_area_stats`) carry a `FrameQuery`:
  target, plane, area and one `LayerState` (name, visible, crop) per layer
  with pixels, so the viewer's hidden layers and trims apply on the server.
  `TargetStore` copies the frame, applies the states (`BadRequest` if the
  names or count differ: the target changed) and runs the same core
  functions, so results are identical to local ones (`test_remote`
  compares them). Rasters are `<f8` and refused above 8 M pixels (64 MB):
  the FFT of a whole 8000 × 6000 image says so, its view or an ROI works.
  The viewer sends them through `remote::RemoteQueries`, a third
  connection per server (20 s timeout, one request at a time from any
  thread); after a timeout further requests fail at once for 5 s, so a
  dead server does not block the window on every redraw. The Histogram,
  FFT and Cut Lines plugins run them through `fv::ui::LatestTask` (off the
  GUI thread; only the latest request's result is shown). Each costs a
  round trip, so live ROI statistics while dragging are left out for remote targets
  (they update when the drag ends), while cut lines still update as they
  are dragged. Errors (an old server's `UNSUPPORTED`, a timeout) show in
  the plugin's status line and the status bar. Checked in the GUI against
  the test server: a 48 M pixel histogram, a 7200-sample profile across
  the image, the FFT of a mosaic, and ROI statistics across two layers.
- `fvoyager-server [--name N] [--root DIR]… [--runtime-dir DIR]
  [--open-files N] [--open-files-memory MB]` (each also a key of
  `server.toml` and a variable: §10, Configuration)
  (`src/server`, fvcore only): a `TargetStore` behind a `RemoteServer`,
  serving until SIGINT/SIGTERM; roots default to home. `list_files` and
  `open_file` (UNSUPPORTED without roots) resolve paths (links followed)
  and refuse any outside a root; listings put directories first and leave
  out dot-files. An opened file becomes a target with source
  `file:<path>`; opening it again reloads it. The Servers dock shows a
  "Files" branch per server, lists a directory when first expanded and
  opens a file on double-click. Tested in `test_remote`; not yet tried in
  the GUI against a remote host.
- A server file's entries: `list_hdus` returns a file's entries (FITS
  HDUs, HDF5 datasets, MAT variables) as the HDU list shows them, and which
  of them `open_file` without an entry places as one frame; a file target's
  `TargetInfo.hdu` says which entry it shows (unset: several). In the
  Servers dock a file expands to its entries, and double-clicking one opens
  only that entry. A mirror of a file target lists the file's entries in
  the HDU list (bold: the one shown; none selected for the mosaic):
  picking an image entry, Next/Previous HDU, or Show All HDUs as Mosaic
  reopen the target on the server under the same name, and the update
  event brings the new geometry. A header-only entry shows its header
  (`read_header`); a table's rows are not shown yet, only its header. Not
  yet tried in the GUI.
- Python client: `Viewer.list_files`, `list_hdus` and `open_file`;
  `Target.geometry` (`LayerGeometry` with the pyramid's level sizes,
  `fv.level_sizes`, the same halving as `TileSource::levelSizes`),
  `tiles` (batches of 64 per request) and `pyramid_level` (a whole level
  as one array, e.g. an overview); `Target.histogram`, `profile`, `raster`
  and `area_stats` send a `FrameQuery` (`visible=[names]` hides the other
  layers; areas are a `Region`, an `Roi` or pixels). `TargetInfo.hdu` is
  passed on. `fvoyager-test-server --root DIR` serves files to the tests
  (`python/tests/test_server_access.py`).
- Reopening a dropped tunnel (`ServerConnection`): the tunnel's ssh runs
  with keep-alives (`ServerAliveInterval=15`, `ServerAliveCountMax=3`), so
  a link that dies silently (a laptop asleep, a dropped VPN) ends it within
  ~45 s. When ssh exits, the tunnel is reopened on the *same local ports*,
  after 1, 2, 5, 10, 30 s and then every minute until it works or the user
  disconnects; the ZeroMQ sockets of the connection (targets and events,
  tiles, analyses) reconnect to those ports by themselves. The Servers dock
  shows "(reconnecting…)" with the reason and the next try. If the tunnel
  comes up but nothing answers within 15 s, the host's servers are listed
  again: a server of the same name that is a new process (restarted: other
  ports and key) gets the tunnel to its new ports and new connections.
  Once back, the dock lists the server's targets again, and since events
  were missed each mirror is checked: its settings are fetched again, and
  its frame only if the target's `revision` (`TargetInfo.revision`, which
  changes with every show or update) differs from the one it was fetched
  at, so unchanged mirrors keep their tiles and the view stays drawn (a new
  frame starts with no tiles). After a server restart, or from a server
  too old to give revisions, every mirror is fetched again. A mirror whose
  target is gone is closed with a note. A
  connection on this computer (no tunnel) is not reopened: a restarted
  local server needs Connect to Server again. Tried against a real host
  (2026-12-22): dropped tunnels come back, and unchanged mirrors stay
  drawn.
- The cursor readout over a server's image shows the level-0 value when
  that tile is cached, else the block mean from the finest cached level,
  marked as such; no request per mouse move (`get_pixel` was dropped).

## 12. Open items

- **Right-drag contrast/bias and window/level** (asked for 2026-12-24):
  designed (§5, "Right-drag contrast/bias and window/level"); steps 1
  (the core maths and rendering), 2 (the canvas modes) and 3 (saved per
  file, Keep View, Python) written, with the histogram panel's markers
  shown and draggable. Left: a display read-back in the remote API.
- Nice to have (asked for 2026-12-23, not designed yet):
  - **Start with the panels out of the way:** done. Settings ▸ *Start
    with the panels folded* (on by default, `panels.start_folded`):
    `DockAreas::foldAll()` after the saved layout is restored and after
    *Reset Panel Layout* folds every area with open docks, and marks empty
    ones to fold once the program first opens a dock there (a View-menu
    toggle clears the mark, so a panel asked for opens unfolded).
  - **Fitting in the Histogram plugin:** written (§7, "Histogram
    fitting"): Ceres Solver, a model registry in the core, a
    Fit dialog opened from the panel, Python. Left: typed-in functions
    and several named fits.
  - **Several named fits on one histogram (future):** for Fe-55 and
    similar analyses, where one histogram holds several peaks (Kα, Kβ,
    the escape peaks, the noise peak at zero) each fitted on its own
    range, possibly with a different model. Each fit gets a name ("Kα",
    "noise"), its own model, range, statistic and parameter specs; the
    Fit dialog lists them (add, rename, duplicate, remove, fit one or
    all) and edits the one chosen; the panel draws every fit in its own
    colour with its range shaded and labelled, and the summary line lists
    them. Results can be combined, e.g. the gain from the Kα centre
    (1620 e⁻ for Fe-55 in silicon) or the ratio of two centres, perhaps as
    derived values written as expressions over named results (with the
    typed-in functions' ExprTk). Saved per file as a list of named
    `FitSettings`; Python: `histogram(fits={"Ka": {...}, "noise":
    {...}})` returning results by name. A later step could fit peaks
    jointly, sharing parameters (one gain and offset across all lines).
  - **ROI statistics:** done. `fv::RoiStats` gains `madStd` (mad ×
    1.4826, shown as σ MAD in the panel instead of the MAD), `skewness`
    and `kurtosis` (population, excess; NaN for constant data). The
    protocol carries skewness and kurtosis as `optional` fields (NaN from
    older servers); `madStd` is derived from `mad` on the client. Python:
    `RoiStats.mad` stays unscaled, with `mad_std`, `skew`, `kurtosis`.
  - **A gain plugin (photon transfer, roughly):** needs several files
    open at once (§8, Files as targets, done) and is simpler with
    Image Math (§7) for the differences. Pick an area (an ROI) on
    two flats of the same level and two biases; gain K = (mean₁ + mean₂ −
    2·bias) / (var(flat₁ − flat₂) − var(bias₁ − bias₂)) e⁻/ADU, read noise
    = K·σ(bias₁ − bias₂)/√2. With one flat only, mean / variance (fixed
    pattern noise inflates the variance). Results per layer of a mosaic,
    from targets or files, and from Python.
  - **More DIPlib-based plugins:** contours (iso-level lines drawn over the
    image, levels from the display levels or listed), image moments of an
    ROI (centroid, second moments, size, ellipticity and angle; DIPlib's
    measurement features), perhaps a radial profile and FWHM of a star.
  - **An overview panel:** the whole image small (from the pyramid's
    coarsest level, so it is cheap and works for server targets), with the
    visible area outlined; drag or click the outline to pan, wheel to
    zoom; it follows levels, colour map and orientation (as ginga's pan
    window).
  - **Exporting the rendered image:** File ▸ Export ▸ *Image…* saves what
    the canvas shows, as PNG, JPEG, TIFF, or SVG/PDF for papers: the
    visible area or the whole image, at screen size or a chosen size or
    scale (re-rendered from the data, not a screenshot, so a large image
    is not limited to the window), with or without the overlays (ROIs,
    regions, cut lines, grid, CCD regions), the colour bar and a scale
    bar or axes in world units. Also *Copy Image* to the clipboard, and
    from Python (`viewer.export_image(path, ...)`, or the image as an RGB
    array). Plugin plots (histogram, cut lines, FFT) get the same through
    Qwt's `QwtPlotRenderer`.

    As written (step 1):
    - `CanvasView::renderExport(painter, target, options, wait)` draws an
      area (the view, or `layersBounds()`, now public) over any target
      rectangle with frame → target scale maps, so `ImageLayerItem::draw`
      picks the pyramid level for the export's size. It draws in pieces
      of 2048 px (each piece's tiles fit in the tile cache) into an
      offscreen image; `ImageLayerItem::lastDrawComplete()` says whether
      every wanted tile was ready, and if not `wait` pumps the event loop
      (25 ms) and the piece is drawn again, so tiles requested by the draw
      arrive. The screen canvas's updates are off meanwhile, since its
      redraws would replace the tile requests. Overlays (every other
      plot item but the placeholder) are drawn with the painter after
      `scale(k)`, k the export's zoom over the screen's, so they look as on
      a magnified screen; k = 1 keeps screen sizes.
    - `ExportImageDialog` (File ▸ Export ▸ *Image…*): area, zoom or size
      (≤ 16,384 px a side, ≤ 200 Mpx), overlays and their scaling
      (remembered), format by extension: raster through `QImageWriter`
      (TIFF and WebP when the plugins are there; JPEG at quality 95), PDF
      through `QPdfWriter` at 300 dpi with the image as pixels and
      overlays as vectors. A progress dialog waits for tiles, with Cancel.
      *Copy Image* renders the visible area at canvas size.
  - As written (step 2, part 1):
    - Colour bar: `ExportOptions::colorBar` (the image's
      `DisplaySettings`) adds a strip on the right, `colorBarWidth()` wide,
      that `renderExport` draws after the image: the colour map as a ramp,
      ticks from Qwt's linear scale engine at data values placed through
      the stretch (crowded ones skipped, as with a log stretch), text in
      black or white by the background. It scales like the overlays, from
      the export's height against the canvas's. A *Colour bar* box in the
      dialog (remembered).
    - Python: the window registers the remote method `canvas.export`
      (`remoteExport` in `ExportImageDialog.cpp`, beside the shared
      `renderExportImage` / `writeExport` the dialog also uses), reached
      through `call_plugin` without a protocol change. It waits for tiles
      in a nested event loop with a time limit, refuses a second export
      while one is drawn, and replies with the file's bytes, or raw RGBA
      rows, as one uint8 array. `Viewer.export_image()` writes the file
      locally (so it works over SSH) or returns bytes or an array; its
      request waits for the export's timeout. Other remote requests can
      run during the wait (the event loop is the GUI's): one that changes
      the image changes what is drawn from then on.
  - As written (step 2, part 2):
    - `renderExport` now takes the image's own rectangle, and
      `exportMargins(options, imageSize)` says how much room the colour
      bar (right) and axes (left, bottom, and the end labels' overhang at
      the top and right) need around it; the app sizes the device as the
      image grown by those (`exportOutputSize`), so *Size* and Python's
      `width`/`height` stay the image's. The colour bar spans the image's
      height. Colour bar, axes and scale bar share one scale, the image's
      height against the canvas's (clamped 0.5–32, 1 with *Scale overlays*
      off).
    - Axes (`ExportOptions::axes`): drawn with `QwtScaleDraw`s divided by
      the canvas's own scale engines and labelled by its own scale draws,
      so they match the screen: world units for an axis-aligned world
      (`WorldScaleEngine`/`WorldScaleDraw`), else pixels; the canvas's
      axis titles; ink black or white by the background, a frame round the
      image.
    - Scale bar (`ExportOptions::scaleBar`, a `CanvasView::ScaleBar` of
      units per frame unit): `ImageView::exportScaleBar(area)` gives the
      angle across one frame unit in x at the area's centre for a
      celestial world (haversine; the bar picks ″, ′ or °), the x scale of
      an axis-aligned world with a unit, else px. A round 1/2/5 length
      near a fifth of the image's width, white and outlined in black, in
      the lower left corner.
    - The dialog (*Axes*, *Scale bar*, remembered) and `remoteExport` now
      take the `ImageView`; Python's `export_image(axes=, scale_bar=)`.
    - Not yet: SVG (needs Qt Svg), plugin plots, a world grid for rotated
      or celestial maps (the axes stay in pixels there, as on screen).
  - **Exporting other data in more formats** (ds9 `.reg` files written,
    see below; the rest wanted): regions and ROIs to ds9 `.reg` (and
    reading them back), CRTF, and
    astropy-regions-compatible files, in pixel or world coordinates; cut
    lines and profiles, histograms, fits, ROI statistics and tables to
    CSV, TSV, FITS binary tables, ECSV (astropy, with units), HDF5 and
    `.npy`; one export dialog choosing format and columns, shared by the
    plugins through the plugin SDK, so each plugin offers its data rather
    than writing files itself. With `.reg` support come ds9's `text` and
    `vector` (arrow) regions as region types: read from ds9 files, added
    from Python (`add_regions`, e.g. to mark a hot column or a ghost),
    drawn with the other overlays and so in exported images. Full
    annotation (styling, callouts, figure layout) is left to external tools
    working on an exported image.

    Decided (2026-12-23), for ds9 `.reg`: every ds9 shape (box with
    rotation, circle, ellipse, polygon, point, line, text, vector), in
    stages; ROI statistics and trimming stay rectangles, the other shapes
    are annotations. The `.reg` parser and writer are our own (no C/C++
    library for the format is packaged: ds9's is lex/yacc inside ds9,
    CIAO's `cxcregion` ships with CIAO, astropy-regions and pyregion are
    Python). Coordinates: `image` (and `physical`, as image unless the
    header has LTM/LTV) and the image's own celestial system through the
    header WCS (`FrameWorld`, wcslib), `fk5` and `icrs` taken as one
    (they differ by ~20 mas). Not yet: `fk4`, `galactic` and `ecliptic`
    regions on an image whose WCS is in another system are refused with
    a message naming the system. **Later, when real use needs it:**
    ERFA (`liberfa`, BSD, the IAU SOFA routines; packaged by Debian and
    Fedora) for FK4↔FK5, FK5↔ICRS, ICRS↔galactic and ecliptic, behind an
    `AUTO`/`SYSTEM`/`FETCH` switch like DIPlib's. Sky images are not the
    focus yet, so this waits. Celestial regions also need wcslib, which
    the Windows and macOS (Conan) builds lack.

    As written (2026-12-24): stage 1 (the shapes, drawn, through the API
    and Python) and stage 2 (the files) are in.
    - `readDs9Regions` / `writeDs9Regions` (`fv/core/Ds9Regions.h`, no
      Qt): our own line parser for format 4.x (`;`-separated shapes,
      `# text(...)`-style commented shapes, `global` defaults, `+`/`-`
      prefixes ignored), the properties text, tag, color, width, dash,
      fill, font, textangle, point, line and vector; skipped lines come
      back as warnings naming the line. Files are written as format 4.1:
      a label as `text={...}`, a hidden label's name as `tag={...}`,
      colours by ds9 name or `#rrggbb`.
    - `Ds9Coordinates` places a file on a frame: `imageToFrame` (a single
      image's placement, turns included, so `image` is its own pixels
      from 1; identity for a mosaic), `physicalToImage` from LTM/LTV
      (`ds9PhysicalToImage`), and the `FrameWorld` for sky systems.
    - Sky regions: positions go through the header WCS; a centred shape
      is built in local offsets (degrees west and north) and mapped
      through the WCS's local Jacobian at its centre (central
      differences of 1″), so rotation, scale and parity (east left or
      right, where ds9's angles turn the other way) come out as ds9
      draws them. Sizes are exact at the centre for conformal
      projections. `Wcs::celestialSystem()` gives ds9's name for the
      header's system (from wcslib's lngtyp, RADESYS and EQUINOX);
      another system is refused, as decided.
    - Boxes are mapped as boxes (centre, sides, angle), not through
      `transformed()`'s axis-aligned path, and a box turned by a
      multiple of 90° is made unrotated, so it can be an ROI.
    - The window: Region ▸ Import Regions…, Export Regions… (asks image or
      sky when there is a sky WCS; writes the visible rows of the
      Regions dock) and Remove Added Regions. Imported regions are
      "added" regions with source "ds9", kept like Python's
      (`TargetStore::addRegions`), in the target's `remoteRegions`. Opened
      files are targets, so `add_regions` works on them too.
    - Python: `Viewer.load_regions` / `save_regions` call the window's
      `regions.import_ds9` / `regions.export_ds9` JSON methods (like
      `canvas.export`), with the file read and written on the client;
      skipped lines are a `RegionFileWarning`. The test server answers
      those two with the same reader and writer.
    - Tests: `core.ds9_regions` (shapes, properties, bad lines, physical,
      a turned image, round trips; with wcslib, a TAN header in both
      parities and its round trips) and `test_region_files`.
    - Not yet: drawing annotation shapes in the viewer (only ROIs are
      drawn: rectangles, circles and ellipses); CRTF and astropy-regions files; the shared data-export dialog.
  - **Circular and elliptical ROIs (as written, 2026-12-24, not yet
    built or tried in the app):** Region ▸ ROI Shape (also the arrow on the
    toolbar's Draw ROI button; remembered as `roi/shape`) picks rectangle,
    circle or ellipse for the ROI tool. A circle is dragged from its
    centre, an ellipse by its bounding box (angle 0); handles are a
    circle's rim (four squares, or anywhere on it), and an ellipse's
    axis ends (`RegionOverlayItem::roiHandles`, shared with the canvas's
    hit test): the first axis's ends set its length and turn it, the
    second's only its length. Moves go in whole pixels. Decisions:
    - A pixel is inside when its centre is (`Region::contains`, as for
      rectangles and as ds9 does), not by area.
    - `snappedToPixels` puts a round ROI's centre and radii on half
      pixels (at least 0.5), so the pixels inside are symmetric about a
      pixel or a pixel corner.
    - Statistics (`roiStats`) and the histogram's values (`frameValues`)
      walk the bounding box and skip pixels outside
      (`forEachPixelInside` in `Roi.h`). Cut-outs (`roiData`, Python
      `data()`) stay the bounding box; Python's `Roi.mask()` works out
      the inside on the client from the region and each cut-out's
      transform, so the protocol is unchanged. `Region.pixels` is the
      range of the pixel centres inside.
    - Levels from an ROI (`viewsInside`) and the FFT's raster use the
      bounding box; the Overscan plugin, Show Only and Trim Off take
      rectangles only (the overscan's ROI list skips round ones).
    - Drawn circles and ellipses are ROIs: there is no tool for round
      annotations; imported ones can be converted from the Regions panel.
    - Polygon ROIs, and a mask on the wire, are not done.
  - **Radial cut lines (wanted, 2026-12-24):** a profile out from a
    centre, for PSFs, halos and vignetting, in the cut-line plugin.
    How it averages is to be decided: in full annuli (azimuthal mean,
    median or sum per radius bin), in a sector (a wedge between two
    angles), or along a ray with a width as straight cut lines have;
    circular or elliptical annuli (following an elliptical region); bin
    width and sub-pixel handling (pixel centres, or splitting a pixel
    across bins by area); and where the centre comes from (a click, a
    circle region, or a centroid near the click). The reply to Python
    would give radius, value and error (spread or counts per bin).
  - **Editing keyboard shortcuts (asked for 2026-12-26):** a dialog that
    lists every action, plugins' included, with its shortcut, to change,
    clear or reset, and warns when two actions want the same keys. Today
    each is set where its action is made, by `setShortcut`. Needs a list
    of actions with stable names, which `PluginHost::addToolAction` would
    take part in; only the changed ones are kept, in the config file. Keys
    that canvas tools read themselves (Ctrl while drawing, Delete) are not
    actions; whether they can be changed is to be decided.
  - **1-D plots as objects of their own (asked for 2026-12-26, to be
    discussed before it is designed).** Four wishes that belong together:
    - *Several histograms in one panel,* to compare HDUs, targets or ROIs
      side by side. The panel has one source and one curve now. To decide:
      curves over one another, or small plots in a grid with linked axes,
      or both; the same bins for all, so that counts compare; counts or
      density; which one a fit applies to. *(Written, 2026-12-26: whether a
      curve follows what is shown or stays with a target.)*
    - *Drawing many cut lines at once:* *(one on every layer written,
      2026-12-26.)* A line with `everyLayer` is one object: its copies are
      placed anew from it whenever it or the frame changes
      (`sameScanPlace`, `scanMap` in `Frame.h`), counted from the first
      pixel read where the layer has a `ScanOrder`, else from its pixel
      (0, 0). Each is sampled on its own layer alone, the others hidden, so
      it cannot read a neighbour. The copies have the line's colour, or
      one each with `layerColors`. Still to do: offsets between the curves,
      their mean and spread; copies at a pitch on one image; the scan order
      of layers on a server, which the protocol does not carry.
    - *One type for 1-D data and one plot panel for it,* in place of what
      the histogram, cut-line, FFT and overscan panels each have. The start
      is `fv::Series` (§7), which plugins offer to each other *(written:
      units, any x, errors, bins, points to leave out)*. It is still to
      gain where it came from.
      **Uneven x is part of the type from the start** (2026-12-26), as
      photon transfer curves are to be kept and exchanged this way:
      variance against mean signal, at whatever levels were taken, with
      errors in both, in no particular order, with points to leave out
      (saturated ones) and what each came from (which pair of exposures,
      which amplifier). So x is either a start and a step or a list of values,
      and says which. Whatever needs equal steps asks: the FFT panel
      refuses these (resampling only if asked). The plot needs points
      with error bars beside lines, and logarithmic axes both ways; fits
      need a model of y against x with errors, not only of binned counts.
      **It must keep what the panels do now:** the point on the image that
      follows the cursor over a cut line's plot, live updates while a line
      is dragged, histogram fits and their range, levels. So a series needs
      a way back to its source: from x to a place on the image, asked of
      whoever made it.
    - *Plotting 1-D data from files:* table columns *(written: the Plot
      plugin)*, 1-D FITS images and 1-D HDF5 datasets. A server's tables
      are still to do, thinned there.

    Python would get the same: showing arrays as plots, and reading back
    what is plotted. Suggested order: the type and the panel, tried first
    on table columns, where there is nothing to lose; then the cut lines
    and the histogram moved to it; then several histograms and many cut
    lines.
  - **Compositing several images (big, future):** layers from different
    files or targets drawn over one another, each with its own levels,
    colour map, opacity and blend mode (over, add, screen, multiply,
    difference), aligned by pixel offset or by world coordinates
    (reprojected); RGB composites from three bands (as ds9's RGB frames,
    with linked or separate levels); per-layer masks (show only where a
    condition holds). Builds on several views in one window and the
    layer list; rendering would move toward the GPU (OpenGL or QRhi) for
    speed. Exporting the composite follows the rendered-image export.
- Plugins: export the SDK as a CMake package (`find_package(FVoyager)`) for
  out-of-tree plugins; cut-line drawing/editing from Python. (Saving
  plugin settings between runs: designed in §5, Settings and memory
  between runs.)
- Image Math (§7, written): fetching whole frames of a server's targets to
  mix them with local ones; `math` requests off the host thread; the node
  for the processing graph.
- Tables: sorting (needs a whole column and a row permutation), row
  filters (expressions), structured NumPy `.npy`
  arrays and `.npz`, HDF5 column-per-dataset groups (Vaex, pandas
  `fixed`), units from astropy's HDF5 metadata; `show_table` from Python
  does not move the HDU list selection.
- Colour maps (§5): ParaView XML files are not read yet (export JSON from
  ParaView instead).
- Auto levels (§5): for a remote layer, an ROI or box uses its overview
  rather than the most detailed level already loaded.
- Trimming: saving trimmed data.
- Instrument profiles (§3; steps 1, 2, 3 and 5 written: the viewer
  picks a profile, places detectors from one or several files, groups
  an exposure's files, gives CCD Regions the readout, applies a
  profile's defaults and saves the current settings as one; the plugin
  parts, the server and Python are next), and their open questions: the
  DEIMOS DTU focus CCDs, display defaults, an
  editor, tilted detectors.
- Several views in one window (§5, written): restoring the views between
  runs; `PluginHost::views()`.
- Large files (§11, Milestone 7): partial reads on `fvoyager-server`.
- Several files: remembering the files added as targets between runs;
  renaming targets from Python; profiles on `fvoyager-server` for its
  `open_file`.
- Archon: the GUI's raw ADC captures (`*_raw.raw`, RAWSAMPLES × lines of 16-bit
  samples); camerad's [MODE_*]
  sections; files from the downstream DAQ (taps as separate HDUs, HDR
  already float32).
- Overscan: pixel-based overscan detection when the header has no
  BIASSEC; parallel and serial overscan together (2-D bias); sigma
  clipping within each row; spline models; running off the GUI thread for
  large mosaics; overscan as a processing-graph node.
- Headless server: compressing tiles in transit (lz4 or zstd, negotiated
  in Hello; until then `ssh -C`); a disk cache for pyramid levels; starting
  a server from the viewer when none is running; interactive SSH
  authentication (passwords, OTP) via `SSH_ASKPASS`; Windows hosts as
  servers.
- Zarr (later): keep the ZMQ protocol for control, events and server-side
  analyses (Zarr has no RPC and no change notifications), but add a
  read-only HTTP endpoint that presents each server target as a virtual
  OME-Zarr store: one array per pyramid level (`multiscales` metadata),
  chunks built lazily from the existing pyramid, through the same SSH
  tunnel. That gives Python (`zarr`, `xarray`, `dask`) and other tools
  (napari, neuroglancer) access to server tiles without our client code.
  Frame geometry (`toFrame`, mosaics, crops) goes in attributes and only
  our viewer understands it. Costs: an HTTP server and Zarr v3 metadata on
  the server, codecs (zstd/blosc), and auth over the tunnel. Meanwhile,
  keep the pyramid's level and tile addressing compatible with OME-Zarr
  (unchecked so far). Separately, Zarr as an input format (local and
  `--root` files) that reads an existing multiscale pyramid rather than
  building one.
- Remote access protocols (considered 2026-12-23, not designed yet). The
  readers open local paths only (`fits_open_file`, `H5Fopen`,
  `std::ifstream`), so both need a
  byte-range layer, or a `RemotePixels` source, beneath them:
  - **xrootd** (`root://`): through XRootD's `XrdCl` client. A CFITSIO
    driver registered for `root://` (CFITSIO's own "root" driver speaks
    ROOT's old `rootd`, not xrootd, as far as we know) covers FITS, `.fz`
    and gzip; HDF5 and MAT-files need an HDF5 VFD on `XrdCl::File` (no
    maintained one known); npy and Archon need a read-at-offset
    interface instead of `ifstream`. The viewer reads only very large
    images in parts so far (milestone 7, step 4), so most HDUs would be
    fetched whole over the WAN, little better than copying the file; the
    useful first step is `fvoyager-server` reading `root://` near
    the data (e.g. a `root://` `--root`) and sending tiles as now. To try
    before writing code: the XRootD POSIX preload library, an `xrootdfs`
    mount, or XrdHttp's HTTPS through CFITSIO's `https://` (which, we
    believe, downloads the whole file). Costs: auth by tokens, Kerberos or
    X.509 rather than SSH keys; no Conan recipe known, so Linux and macOS
    first. Gain: data at HEP-style sites without running anything there.
  - **Tiled** (Bluesky's HTTP data server; **asked for 2026-12-26,** for
    pixels and metadata): its tree of nodes maps to the
    HDU and dataset list (or the Servers dock's browser), array structure
    plus block reads to a `TiledPixels : RemotePixels` with its own
    `TileSource` beside `RemoteTileSource`, and tables, sent as Arrow, to
    the Table plugin. It has no pyramid as far as we know: strided slices
    (`::4,::4`) give `decimate`-style overviews per level. Histograms and
    profiles would be computed in the viewer from tiles. Costs: an HTTP
    client (libcurl is already a dependency), JSON, API-key or OIDC
    login, a browsing dock. If Tiled's Zarr-compatible endpoints suit
    (check against the version targeted), Zarr as an input format above
    covers the array access and a native client adds browsing and login.
    Meanwhile, from Python: read with `tiled.client`, then
    `viewer.show()` (worth a line in the Python guide). Gain: detector
    and beamline data already served by Tiled, over HTTPS through
    firewalls and facility logins.
    Checked 2026-12-26 (Tiled 0.2.25): `/api/v1/metadata`, `search`,
    `array/block`, `array/full` with a slice, and `table/partition`; it
    also serves arrays at `/zarr/v2` and `/zarr/v3`, and new data over a
    WebSocket (`/api/v1/stream`), which could show frames as they are
    taken. Metadata goes to the Header panel and to profile matching.
  - **Similar services, suggested 2026-12-26** (none designed; most useful
    here first):
    - *SAMP,* the Virtual Observatory's messaging between desktop programs
      (ds9, TOPCAT, Aladin, astropy): not a data server, but small and
      expected of a ds9 successor. `image.load.fits` and
      `table.load.votable` open what another program sends;
      `coord.pointAt.sky` and `table.highlight.row` link a catalogue to the
      image both ways. XML-RPC over HTTP through a hub on the same machine.
    - *Plain HTTPS and S3 files,* read by byte range: public archives keep
      FITS there (MAST has HST and JWST in the bucket `stpubdata`), and
      astropy reads cut-outs from them this way. It is the byte-range layer
      above, so it comes with reading files in parts, and it would serve
      many archives with no code of their own.
    - *Virtual Observatory archives:* TAP to search, SIA2 and DataLink to
      find images, SODA to have the archive cut out the part wanted. The
      Keck Observatory Archive has TAP (`koa.ipac.caltech.edu/TAP`, public
      data only that way). Perhaps better from Python with PyVO or PyKOA
      and `viewer.show()` first, before a search panel here.
    - *EPICS areaDetector,* live detector images: NTNDArray over pvAccess,
      through the PVXS library (its licence to be checked). A live source
      rather than an archive: frames replace one another in a target.
    - *ASCOM Alpaca,* cameras over HTTP with a binary image format
      (ImageBytes): simple, but only for observatories that use it. INDI
      is its counterpart on Linux; not looked into.
    - *CARTA,* the radio-astronomy cube viewer's server: Protobuf over a
      WebSocket, tiles of 256 pixels, a published interface. Close to what
      `fvoyager-server` does, so little is gained unless a site already
      runs one. Its backend is GPL; only the protocol could be used.
    - *ParaView's `pvserver`: not suggested.* It sends rendered pictures or
      geometry, not pixel values, and its client must be ParaView's own
      code of a matching version.

    All but SAMP want the same thing underneath: a `RemotePixels` source
    that reads blocks and an HTTP client with credentials. Tiled would be
    the first user of both.
  - Order: Tiled first (try its Zarr endpoints against its own API); SAMP
    at any time, as it needs none of this; HTTPS and S3 with partial
    reads; xrootd as a server-side reader, which wants
    partial reads on the server; a direct viewer client later.
- **Data sources as plugins (asked for 2026-12-26, not designed yet):** each
  service above, and perhaps file formats, as a plugin that is built and
  installed only where it is wanted, so that its libraries burden nobody
  else. What is there: every format is already read through one interface
  (`io::ImageFile`), blocks from elsewhere through another
  (`RemotePixels`), and one function (`openImageFile`) picks the reader. A
  registry in its place is the small part. To settle:
  - *Sources go in the core, not the window.* Plugins today are Qt Widgets
    code in `fvui`, but `fvoyager-server` needs the same formats and has no
    GUI. So a source plugin would link `fvcore` only, and anything with a
    panel (a service's browser, an archive's search form) would be a
    second, ordinary plugin on top of it.
  - *The portable server has the local file formats, all of them, and
    nothing else* (decided 2026-12-26). It is for old cluster-like hosts
    where a full build cannot be deployed, to get pixels from files stored
    there to a viewer elsewhere. So FITS, HDF5 (with MAT-files), NumPy and
    Archon are compiled in, as now, and any later reader of local files
    must build statically too; services and other network sources (Tiled,
    archives, S3, `root://`) are left out. It is static (`FV_CORE_STATIC`)
    and loads no plugins. A `fvoyager-server` from a full build could load
    source plugins as the viewer does.
  - *What a source says about itself:* the files or addresses it takes
    (magic bytes or a check, extensions, `tiled://…`), and the order when
    two could; whether it reads in parts; whether it has metadata,
    tables, a tree to browse, new data as it comes; how it signs in.
    Credentials are the application's job, once, not each plugin's.
  - *A shared HTTP layer in the core* (byte ranges, sign-in, a cache), so
    that Tiled, HTTPS/S3 and archives do not each bring their own.
  - *No format is special.* Mosaics and headers do not depend on FITS:
    `loadMosaic` takes any `ImageFile`, and headers are `Metadata` for
    every format. DETSEC, BIASSEC and the WCS keywords are conventions
    read from `Metadata`, so an HDF5 file with those attributes gets them
    too. What is left of FITS outside its reader: CFITSIO's version and
    check in `BuildInfo.cpp`.
  - *The local formats ship by default,* in every package, FITS and HDF5
    included; a build may leave HDF5 out.
  - *Missing plugins* must say so: opening a file or address that a known
    plugin would read names it.
  - *Building:* a CMake option for each source, off unless its library is
    found or asked for; in the Conan recipes, optional too. Packages could
    ship them separately. Plugins built elsewhere need the SDK package
    (*Plugins* above) and a stable interface, so not before a release.
  - *Python as well:* where a service has a good Python client (PyKOA,
    PyVO, `tiled.client`), a plugin written in Python would need no C++
    library at all. That waits for the embedded interpreter (§9); until
    then a script with `viewer.show()` does it.

  - *Writing (to be left possible, 2026-12-26; not wanted yet):* a format
    may also write, so that histograms, cut lines, tables, spectra and
    images made here (Image Math, overscan, trimming, processors) can be
    saved as FITS or HDF5. Data can only be saved as CSV now, by the
    histogram, its fits and the Table plugin, each with code of its own.
    What that asks of the interface now:
    - A writer beside the reader (`ImageFile` stays read-only), which a
      format registers if it has one, saying what it can hold: images of
      which pixel types, tables, several entries, metadata. Export dialogs
      list what the installed formats offer for the data at hand. CSV
      becomes one of them, for tables.
    - One neutral thing to write: entries, each an image or a table (the
      1-D plot type above is a table with units), with `Metadata`. The
      format maps it: a histogram is a FITS binary table or an HDF5
      dataset per column.
    - Metadata that is still true: a processed image keeps the source's
      header less what no longer holds (BSCALE, sections and WCS after a
      trim or turn), plus HISTORY of what was done.
    - New files only, at first: written beside the target name and renamed
      when complete, never into a file that is open or was the source.
      Adding to a file or changing one is a separate question.
    - The viewer writes on its own machine. The servers stay read-only,
      the portable one too, whatever its formats could do; data that is on
      a server is fetched to be saved, with its size shown first.

  Suggested order: the FITS names and the one FITS test out of the shared
  code; the registry, with today's formats behind it; the HTTP layer;
  Tiled as the first source plugin, which tests the interface with
  something that is not a file.
- Remote API: CURVE encryption + `authorized_keys` for direct remote
  connections; polygon ROIs; ship the Python client on PyPI.
  The SSH tunnel to a real host is in use (first tried 2026-12-17; in
  use for a server's targets and their settings since 2026-12-22).
- Bundled Python on Linux: distro builds may prefer the system Python; decide
  the default per platform.
- Bundled CPython source on Windows (Conan `cpython` recipe vs the official
  embeddable distribution).
- Pyramid: building the first overview of a very large image could be
  spread over the workers further (one coarse tile is still built by one
  worker); an exact (every-pixel) histogram on
  demand, and doing the same sampling in the Histogram plugin; the `median`,
  `decimate`, `max` and `wavelet` downsamplers and the choice of method in
  the View menu and `set_view(downsample=...)`.
- Pyramid downsampling (§4): which wavelet first (5/3 or 9/7); window
  size for `median` beyond the 2ⁿ block (a 3×3-overlap median is more
  robust but larger); whether the histogram should use the chosen method's
  level or always `mean`; per-layer rather than per-frame choice.
- Python node execution model in graphs (GIL contention with the console).
- PyDIP (milestone 8) adds DIPlib's bundled copy of pybind11 via
  `add_subdirectory`, which would clash with a separate pybind11 for the
  console (installed or fetched; the old `FV_PYBIND11_PROVIDER` switch was
  removed with the unused Python link, 2026-12-24).
  Resolve by using DIPlib's copy, or by patching/pre-defining the targets,
  before work on milestone 8 starts.
- wcslib on Windows and macOS: FVoyager's own Conan recipe
  (`conan_dep_recipes/wcslib/`, §10) has been built only on Linux so far;
  the first MSVC and Apple Clang builds are still to come.
