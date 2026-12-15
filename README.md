# FVoyager

Image viewer for FITS, HDF5 and live data from Python/Jupyter, built on Qt 6,
Qwt and DIPlib. See [docs/DESIGN.md](docs/DESIGN.md) for the architecture.

Status: milestone 3 (mosaics of one file). FVoyager opens FITS images
(including multi-extension, gzip- and tile-compressed files and cubes),
shows a file's HDUs side by side as a mosaic, and displays them with a
pyqtgraph-style histogram and colour-map panel. Next: the ZeroMQ API and
Python client (milestone 4). `--version` and `--self-test`
check that every dependency is wired up.

## Using it

```bash
fvoyager image.fits
```

- **Open:** File ▸ Open, drag a file onto the window, or pass it on the
  command line. The first image HDU with 2-D data is shown.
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
  double-click it to open that HDU on its own. Levels are shared across
  layers unless *Auto levels per layer* is ticked. The status bar names the
  layer under the cursor. Ctrl+M again returns to single-HDU view.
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
  drawn dashed. Your choices are kept when switching HDUs; right-click for
  Show all / Hide all.
- **Settings:** File ▸ Settings… (Ctrl+,). *Live panning* (on by default)
  redraws the image while you drag; turn it off if panning very large
  zoomed-out images feels sluggish, and the view is moved as a snapshot and
  redrawn on release instead. Settings are saved between runs.
- **Levels:** drag the yellow lines on the histogram to set the low/high
  levels, or the band between them to move both. *Auto* uses the
  0.5–99.5 percentiles, *Min/Max* the data range. The stretch (linear,
  sqrt, log, asinh) is chosen below the histogram.
- **Colour map:** drag the markers beside the gradient to move colour stops,
  click the bar to add one, double-click a marker to change its colour,
  right-click a marker to remove it, right-click elsewhere for presets
  (grey, viridis, inferno, magma, plasma, thermal, flame, bipolar).
- **Stretched histogram:** right of the gradient bar is a histogram of the
  pixel values *after* the levels and stretch, on the same axis as the bar,
  so each bin sits beside the colour those pixels get. Changing the stretch
  or levels updates it. ▲/▼ give the percentage of pixels clipped above the
  high level or below the low level. The *Stretched histogram* checkbox
  under the stretch selector shows or hides it.
- **Cubes:** a plane slider appears under the canvas; levels are kept when
  changing plane.
- **Header:** View ▸ Header (Ctrl+H).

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

Run:

```bash
./build/linux-release/bin/fvoyager
```

If Qwt is installed somewhere unusual, pass `-DQWT_ROOT=/path/to/qwt`.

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

```bash
cmake --build --preset conan-release
```

Run tests with the Conan runtime environment so Qt and other DLLs are found:

```bat
build\generators\conanrun.bat && ctest --preset conan-release
```

## Layout

```
cmake/        FindQwt, dependency resolution (fv::* targets), protobuf helper
proto/        Remote API schema (Protobuf)
src/core/     fvcore — data model, I/O, processing, API (no Qt Widgets)
src/ui/       fvui — Qwt canvas and widgets
src/app/      fvoyager executable
tests/        ctest tests
docs/         Design document
```
