# FVoyager

Image viewer for FITS, HDF5 and live data from Python/Jupyter, built on Qt 6,
Qwt and DIPlib. See [docs/DESIGN.md](docs/DESIGN.md) for the architecture.

Status: milestone 1 (build skeleton). The app opens an empty canvas; `--version`
and `--self-test` check that every dependency is wired up.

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
