# FVoyager — Design

FVoyager is a C++ image viewer for scientific (primarily astronomical) data. It
opens FITS and HDF5 files, receives images from live coding environments
(Jupyter, the embedded Python console) over a language-neutral API, displays
multi-detector mosaics on a single canvas, and runs processing defined as
editable node graphs.

Status: milestone 1 builds and runs on Linux; milestone 2 (FITS loading,
single-image view, histogram/colour-map panel) written. Open items are listed
at the end.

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

### Mosaic layouts
JSON files mapping (file pattern, HDU/dataset) → layer name + transform.
ZTF (16 CCDs × 4 quadrant HDUs in raw files) is the first shipped layout.
Plugins may contribute layouts.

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
  HDUs. In milestone 3 DETSEC also drives mosaic placement.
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

`fvcore` + `fvui` are shared libraries shipped with headers and a CMake
package config (the plugin SDK). Plugins are shared libraries loaded with
`QPluginLoader` implementing versioned interfaces:

| Interface | Purpose |
|---|---|
| `IPanelPlugin` | Dock widget; receives a context (current frame, cursor, selection signals) |
| `ICanvasTool` | Interactive canvas tools: cut lines, ROIs, markers; draws overlays, receives mouse events |
| `IProcessor` | `dip::Image`(s) in → out, with a parameter schema; becomes a graph node and API/Python callable |
| `ILayoutProvider` | Mosaic layout definitions |
| `IImageSource` | Additional file formats / data sources |

- The histogram and cut-line tools are implemented as plugins to dogfood the
  API.
- An API version is checked at load time. On Windows plugins must be built
  with the same compiler, Qt and DIPlib as the application (SDK requirement).

## 8. Remote API

- Transport: **ZeroMQ**.
  - `ROUTER` socket for request/reply commands.
  - `PUB` socket for events (cursor, ROI changes, frame/layer changes,
    graph results).
  - Bind `tcp://127.0.0.1:<port>` by default (ZeroMQ `ipc://` is not reliable
    on Windows). Remote kernels connect via SSH tunnel.
- Schema: **Protobuf** (`proto/fvoyager.proto`) defines every message header.
  This file is the language-neutral contract.
- Images: multipart message `[header][pixel buffer]`; header carries dtype,
  shape, strides, byte order, metadata, target frame/layer, transform. Pixel
  data is never Protobuf-encoded.
- Named channels: `show(arr, frame=..., layer=...)` replaces data in place and
  preserves view state, levels and colour map.
- Discovery & auth: on start the app writes a connection file (port, token)
  into a per-user runtime directory; clients find it automatically. Every
  request carries the token.
- Exposed operations: frames/layers CRUD, data get/set, levels/colormap,
  view state, run processors, build/run graphs, event subscription.
- Shared memory for same-host transfers is deferred (localhost TCP ≈ 1–2 s
  for a full ZTF mosaic is acceptable).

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
3. Tile pyramid renderer; multi-layer frames; ZTF layout.
4. HDF5 loader and dataset browser.
5. ZeroMQ API + Python client (Jupyter workflow).
6. Embedded Python console + PyDIP.
7. Plugin SDK; histogram and cut-line plugins.
8. Processing graph core + executor; node editor UI.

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
  images that is a full-image downscale per frame, which milestone 3's tile
  pyramid makes cheap. Until then File ▸ Settings… can switch back to the
  snapshot panner (`CanvasView::setLivePanning`).
- User preferences live in `fv::app::AppSettings` (QSettings, organisation
  and application "FVoyager"), edited in `SettingsDialog`.
- The main window keeps the `FitsFile` open while it is shown; the HDU list
  dock (`fv::ui::HduList`) switches HDUs. Milestone 3 replaces this with
  loading several HDUs as layers of one frame.
- Rendering (`fv::renderPlane`) folds stretch + colour map into a 4096-entry
  table; one full-resolution ARGB image per view. Level dragging re-renders
  the whole plane (coalesced per event-loop pass); on very large detectors
  this is the main thing milestone 3's tile pyramid fixes.
- `fvcore`/`fvui` are built with hidden symbol visibility on Linux too, so a
  missing export macro fails the Linux build instead of only Windows.
- CFITSIO takes narrow paths: non-ANSI file names on Windows will need
  attention (short path names or a wide-char open) before release.

## 12. Open items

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
- PyDIP (milestone 6) adds DIPlib's bundled copy of pybind11 via
  `add_subdirectory`, which will clash with the pybind11 that FVoyager fetches.
  Resolve by using DIPlib's copy, or by patching/pre-defining the targets.
- Conan package versions in `conanfile.py` are pinned from memory; confirm
  them against ConanCenter on the first Windows build.
