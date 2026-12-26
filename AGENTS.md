# FVoyager: notes for coding agents

FVoyager is a C++20 viewer for scientific detector images, built on Qt 6, Qwt
and DIPlib, and meant as a successor to SAOImage ds9. It opens FITS
(multi-extension, gzip- and tile-compressed, cubes), HDF5, MATLAB v7.3
MAT-files, NumPy `.npy` and Archon `.raw` frames. It shows images from
Python and Jupyter over a ZeroMQ/Protobuf API, and connects over SSH to
`fvoyager-server`, a headless server that runs where the data is.

`README.md` is written by people for people. The detail lives in `docs/`:

| Read | When |
|---|---|
| [docs/DESIGN.md](docs/DESIGN.md) | Before changing behaviour or architecture. It holds the current status, the milestones, and the "as written" notes on each one |
| [docs/manual/](docs/manual/) and [docs/python/guide.md](docs/python/guide.md) | For what the viewer and the Python client do from a user's side: options, panels, menus, plugins, profiles, the `fvoyager` Python API. One page per topic, listed in [docs/index.md](docs/index.md) |
| [docs/BUILDING.md](docs/BUILDING.md) | For dependencies, the Linux, container and Windows builds, and how versions come from git tags |

Keep these up to date when you change what they describe. User-visible
behaviour goes in the matching page of the manual (`docs/manual/`, a new
page added to the table of contents in `docs/index.md`; Python in
`docs/python/guide.md`), and design and status go in `docs/DESIGN.md`.
The manual is built with Sphinx (MyST Markdown), with the C++ API from
Doxygen through Breathe and the Python API from docstrings: `pip install
-r docs/requirements.txt`, then `sphinx-build -b html docs
docs/_build/html`. Leave `README.md` to its human authors unless asked.

## Layout

```
cmake/        FindQwt, dependency resolution (fv::* targets), protobuf helper
proto/        Remote API schema (Protobuf)
src/core/     fvcore — data model, I/O, processing, API (no Qt Widgets)
src/ui/       fvui — Qwt canvas and widgets
src/app/      fvoyager executable
src/server/   fvoyager-server, the headless server (no GUI)
plugins/      bundled plugins (cut lines, histogram, FFT, tables, plot,
              overscan, SpaceNavigator, CCD regions, Archon), loaded at run time
python/       fvoyager Python client package (+ its tests)
tests/        ctest tests
data/         desktop entry and icons (sources in data/icons)
docs/         design document, user guide, build guide
```

## Build and test (Linux)

```bash
cmake --preset linux-release
cmake --build --preset linux-release
ctest --preset linux-release
```

Python client tests start the built `fvoyager-test-server` themselves:

```bash
python3 -m venv .venv && .venv/bin/pip install -e "./python[test]"
.venv/bin/python -m pytest python/tests
```

`fvoyager --version` and `fvoyager --self-test` check that every dependency is
wired up, and need no display. For Windows (Conan) and container builds, see
[docs/BUILDING.md](docs/BUILDING.md).
