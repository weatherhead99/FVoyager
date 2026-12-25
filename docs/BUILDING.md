# Building FVoyager

Building on Linux from distro packages or in a container, on Windows with
Conan, and how versions are set. Commands are run from the top of the
repository.

## Building on Linux (distro packages)

Requirements: CMake ≥ 3.25, Ninja, a C++20 compiler, and development packages
for Qt 6 (Widgets), Qwt for Qt 6, CFITSIO, HDF5 (C and C++), ZeroMQ and
Protobuf. DIPlib, cppzmq, ExprTk (one header) and CLI11 (headers) are downloaded and built
automatically if they are not installed (see below for choosing where DIPlib
comes from explicitly). Python 3 (≥ 3.10) is needed only for the Python
client and its tests; the C++ build does not use it.

openSUSE Tumbleweed (Ceres Solver, `libceres-devel`, is in the
`science` project's repository, so add that first):

```bash
sudo zypper addrepo --refresh https://download.opensuse.org/repositories/science/openSUSE_Tumbleweed/science.repo
sudo zypper --gpg-auto-import-keys refresh
sudo zypper install cmake ninja gcc-c++ pkg-config qt6-base-devel qwt6-qt6-devel cfitsio-devel libcurl-devel hdf5-devel wcslib-devel tomlplusplus-devel libceres-devel zeromq-devel cppzmq-devel protobuf-devel
```

Fedora (what CI and the `Containerfile` use, Fedora 45; everything is in
the main repositories):

```bash
sudo dnf install cmake ninja-build gcc-c++ pkgconf-pkg-config qt6-qtbase-devel qwt-qt6-devel cfitsio-devel libcurl-devel hdf5-devel wcslib-devel tomlplusplus-devel ceres-solver-devel zeromq-devel cppzmq-devel protobuf-devel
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
find it under `build/`, or at `$FVOYAGER_TEST_SERVER`, and are skipped when
there is none). CI runs them in both jobs after `ctest`, with the server named
so that a missing one fails the job:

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

To have the build on your `PATH` without installing it, link it into a
folder on the `PATH`; FVoyager follows the link to find its plugins and
instrument profiles in the build tree, so each rebuild takes effect at once:

```bash
ln -sf "$PWD/build/linux-release/bin/fvoyager" ~/.local/bin/fvoyager
```

If Qwt is installed somewhere unusual, pass `-DQWT_ROOT=/path/to/qwt`.

On a headless machine, `-DFV_BUILD_VIEWER=OFF` builds only `fvcore`,
`fvoyager-server` and their tests: Qt Core is the only Qt module needed,
and Qwt is not looked for. `fvcore` and DIPlib stay shared libraries;
`-DFV_CORE_STATIC=ON` (which needs the viewer off) makes them static, for
a server built against static dependencies, as the portable build below
does.

### Building in a container (podman)

The `Containerfile` builds, installs and tests FVoyager on Fedora 45 with
the same packages as above, without touching the host:

```bash
podman build -t fvoyager .
```

Add `--build-arg PYTHON_TESTS=1` to run the Python client tests too, or
`--build-arg CMAKE_ARGS=-DFV_WARNINGS_AS_ERRORS=ON` to fail on warnings.
To copy the installed program (`bin/`, `lib64/`) to `./out` instead, for
running on a Fedora 45 host with the same libraries:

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

The configure log states which one was used. CI (Fedora) installs no DIPlib
package, so it builds DIPlib from source. To use a distribution's DIPlib
instead, install its development package (on openSUSE, `zypper search
diplib` shows the exact name) and, to make sure it is never silently
rebuilt:

```bash
cmake --fresh --preset linux-release -DFV_DIPLIB_PROVIDER=SYSTEM
```

DIPlib installed outside the standard prefixes is found with
`-DCMAKE_PREFIX_PATH=<prefix>` or `-DDIPlib_DIR=<prefix>/lib64/cmake/DIPlib`.

A DIPlib built from source is installed with FVoyager by `cmake --install`.
Its own install rules put `libDIP.so` in `lib/` whatever the platform's
library folder is, so FVoyager also installs it in its own (`lib64/` on
openSUSE and Fedora), where the installed programs look; the copy in
`lib/` (and DIPlib's headers and CMake files) can be ignored.

The Conan builds (Windows, macOS and the portable server) get DIPlib from
FVoyager's own recipe, since ConanCenter has none: it is in
`conan_dep_recipes/diplib/`, and `conanfile.py` sets `FV_DIPLIB_PROVIDER` to
`SYSTEM` there. See `conan_dep_recipes/README.md` for building it on its own.

### wcslib

wcslib gives world coordinates from FITS headers. It is optional:
`FV_WCSLIB` is `AUTO` (use it if found), `ON` (configure fails without it)
or `OFF`. On Linux it comes from the distro package (`wcslib-devel` or
`wcslib-dev`). ConanCenter has no wcslib either, so the Conan builds take
it from FVoyager's own recipe, `conan_dep_recipes/wcslib/`, which builds
wcslib's C library with CMake (its own autotools build does not work with
MSVC); `conanfile.py` sets `FV_WCSLIB=ON` there.

## Building on Windows (Conan)

Requirements: Visual Studio 2022, CMake ≥ 3.25, Python 3.10+ for Conan and the
Python client, and Conan 2 (`pip install conan`).
All C++ dependencies, including Qt, are built by Conan. The first build of Qt
takes a long time; set `CONAN_HOME` to a short path such as `C:\c` to avoid
path-length failures.

```bash
python packaging/conan/deps.py export
```

```bash
conan install . --build=missing -pr:a packaging/conan/windows-msvc --lockfile=packaging/conan/windows-msvc.lock
```

DIPlib and wcslib come from FVoyager's own recipes, so they are exported
into the Conan cache first (`deps.py export` exports each of our recipes,
at the version its `conandata.yml` lists). The profile pins the compiler (Visual Studio 2022 17.14), C++20
and Release, and the lockfile every dependency's version; with a different
Visual Studio, add e.g. `-s:a compiler.version=193`. See
[packaging/conan/README.md](../packaging/conan/README.md) for both, for
how to update a lockfile, and for the prebuilt dependencies CI uses, which
you can fetch instead of building them (`packaging/conan/deps.py fetch`).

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

## Building on macOS (Conan)

As on Windows, every dependency, Qt included, is built by Conan; Homebrew is
not used, even where it is installed. Requirements: Xcode or its Command
Line Tools (Apple clang), CMake ≥ 3.25, Python 3.10+ for Conan and the
Python client, and Conan 2 and Ninja (`pip install conan ninja`). Builds are
for Apple silicon (arm64). The first build of Qt takes a long time.

```bash
python3 packaging/conan/deps.py export
```

```bash
conan install . --build=missing -pr:a packaging/conan/macos-armv8 --lockfile=packaging/conan/macos-armv8.lock
```

The profile pins the compiler and SDK to Xcode 16.4's (Apple clang 17, macOS
SDK 15.5), which CI uses; with another Xcode, add its versions, e.g. `-s:a
compiler.version=21 -s:a os.sdk_version=26.5` (`xcrun --show-sdk-version`
gives the SDK's). Use an SDK no newer than the macOS you build on: Conan's
dependencies take what the SDK declares, and can then call functions the
running macOS lacks. It
also sets the deployment target (`os.version=14.0`, the oldest macOS the
build runs on) and the Ninja generator. `conanfile.py` keeps Homebrew's prefixes (`/opt/homebrew`,
`/usr/local`) out of CMake's searches, so nothing of Homebrew's is linked.

```bash
cmake --preset conan-release
```

```bash
cmake --build --preset conan-release
```

```bash
source build/Release/generators/conanrun.sh && ctest --preset conan-release
```

The build tree has the Linux layout (`bin/`, `lib/fvoyager/plugins`); there
is no `.app` bundle yet. For the Python client tests, install
the client into a virtual environment of an ordinary Python (not Conan's)
and point `FVOYAGER_TEST_SERVER` at `build/Release/bin/fvoyager-test-server`.

## Checks

Beside the tests, CI's *Checks* job looks for mistakes in four ways. Each
can be run here too.

**Sanitizers and coverage.** The `linux-checks` preset builds FVoyager's own
code with AddressSanitizer, UndefinedBehaviorSanitizer and libstdc++'s
assertions, which stop a program at a memory error, undefined behaviour or an
out-of-range index, and counts the lines that run. It is several times slower
than a release build, so use it for testing only:

```bash
cmake --preset linux-checks && cmake --build --preset linux-checks
```

```bash
LSAN_OPTIONS=suppressions=$PWD/tests/lsan.supp QT_QPA_PLATFORM=offscreen ctest --preset linux-checks
```

The few sources that use Protobuf directly are built without AddressSanitizer,
which changes how its headers lay out messages. `tests/lsan.supp` names the leaks inside libraries that are not ours to fix.
Building DIPlib is most of the first build; an installed one can be used
instead (above). The coverage report, after the tests (needs `gcovr`):

```bash
mkdir -p coverage && gcovr -f src/ -f plugins/ --html-details coverage/index.html
```

CI shows the totals in the run's summary and keeps the report as the
*coverage* artifact. No minimum is asked for.

**clang-tidy** reads the C++ code for likely bugs, with the checks chosen in
`.clang-tidy`. It needs the `linux-checks` build, for the compiler flags and
the generated files. In a pull request CI checks only the sources it changes:

```bash
run-clang-tidy -quiet -p build/linux-checks 'src/core/Trim[.]cpp$'
```

**ruff** does the same for the Python code (settings in
`python/pyproject.toml`):

```bash
.venv/bin/pip install -e "./python[checks]"
```

```bash
.venv/bin/ruff check python
```

## Building the manual

The manual (`docs/`) is written in Markdown and built with Sphinx and MyST;
the C++ API pages come from Doxygen through Breathe, and the Python API
pages from the `fvoyager` package's docstrings. Install the tools, and
doxygen from your distribution (`zypper install doxygen` on openSUSE,
`dnf install doxygen` on Fedora), then build:

```bash
python3 -m venv .venv-docs && .venv-docs/bin/pip install -r docs/requirements.txt
```

```bash
.venv-docs/bin/sphinx-build -b html docs docs/_build/html
```

Open `docs/_build/html/index.html`. Without doxygen the C++ API pages are
empty. From a CMake build configured with `-DFV_BUILD_DOCS=ON`, `cmake
--build <dir> --target docs` does the same into `<dir>/docs/html`. The
*Docs* CI workflow builds it on every push and publishes it to GitHub
Pages from `main` (Settings ▸ Pages ▸ Source: *GitHub Actions*).

## Packages

Everything for packaging is in `packaging/`: the CPack setup
(`FVPackaging.cmake`), the AppStream metadata template, the Windows and
macOS icons (`icons/`, made from `data/icons` by `make_platform_icons.py`),
and the recipes for the formats CPack does not make. The application ID is
`io.github.weatherhead99.FVoyager` (`FV_APP_ID`): the desktop entry, icon,
AppStream file and MIME types (`share/mime/packages/`, from
`data/fvoyager-mime.xml`) are installed under that name. The MIME file adds
the types the shared database lacks: NumPy `.npy` (`application/x-npy`, by
name and by its magic bytes), MATLAB MAT-files (`application/x-matlab-data`)
and compressed FITS by name (`*.fits.gz`, `*.fits.fz`, as
`application/fits`); FITS and HDF5 are in the shared database already.
Native packages run `update-mime-database` after installing; Flatpak exports
the file itself.

From a configured build, CPack packs the install tree:

```bash
cmake --build --preset linux-release --target package
```

The defaults are a setup `.exe` (NSIS) and a portable `.zip` on Windows, a
`.dmg` on macOS and a `.tar.gz` on Linux, each with a `.sha256` beside it;
`cpack -G <generator>` in the build folder picks another. `cpack --config
CPackSourceConfig.cmake` makes a source tarball. Making these packages
self-contained (the Qt and other libraries inside them), and the Flatpak,
AppImage, macOS app bundle and conda package, are being added one at a time
(`docs/DESIGN.md` §10, "Packaging").

### Portable fvoyager-server

One static `fvoyager-server` binary to copy onto Linux hosts such as
cluster nodes, with nothing to install there: it runs on Ubuntu 22.04,
Debian 12, RHEL/Rocky 8 and anything newer (x86_64). The *Packages*
workflow builds it (job `portable-server`) and runs it on bare images of
those distributions. To build it yourself, in the same image as CI
(podman, from the repository root):

```bash
podman run --rm -it -v "$PWD":/src:Z -w /src quay.io/pypa/manylinux_2_28_x86_64 bash
```

Then, inside it:

```bash
/opt/python/cp312-cp312/bin/python -m venv /opt/conan && /opt/conan/bin/pip install -r packaging/conan/requirements.txt ninja && export PATH=/opt/conan/bin:$PATH
```

```bash
python packaging/conan/deps.py export && conan install . --build=missing -pr:a packaging/conan/linux-portable-server --lockfile=packaging/conan/linux-portable-server.lock
```

```bash
cmake --preset conan-release && cmake --build --preset conan-release && ctest --preset conan-release
```

The binary is `build/Release/bin/fvoyager-server`. How it works:

- The image is manylinux_2_28 (AlmaLinux 8, glibc 2.28), so the binary
  needs no newer glibc than that. Its gcc-toolset compiler links the parts
  of libstdc++ newer than the system's into the binary, and the rest comes
  from the host's `libstdc++.so.6`, which every distribution has.
- The profile `packaging/conan/linux-portable-server` builds every Conan
  dependency static, DIPlib and wcslib included, with the recipe's `with_viewer=False`:
  no Qwt, and Qt without GUI or Widgets. The recipe passes
  `FV_BUILD_VIEWER=OFF` to CMake, and, since Qt is static,
  `FV_CORE_STATIC=ON`, which makes `fvcore` static too (every other build
  keeps it and DIPlib shared). It names the image's compiler (gcc-toolset-14)
  and comes with a lockfile, as for Windows and macOS.
- DIPlib is built without OpenMP (`diplib/*:multithreading=False` in the
  profile), since `libgomp` is missing on many hosts; `fvcore` builds its
  tiles on its own threads.
- wcslib (LGPL-3.0) is linked in statically, from FVoyager's own recipe,
  so files on the server give world coordinates from their headers. Qt
  (LGPL-3.0) is static there too.
- Qt is built with `compiler.cppstd=gnu20` (in the profile): on GCC it
  needs `__int128`, which strict `-std=c++20` turns off.

The first build compiles Qt Core and the other libraries and takes a while;
Conan keeps them in its cache (`~/.conan2`, lost with the container unless
you mount it).

### Flatpak

`packaging/flatpak/io.github.weatherhead99.FVoyager.yml` builds FVoyager
from this checkout on the KDE runtime, which brings Qt; the other libraries
are built as modules from pinned release tags. With `flatpak-builder`
installed, from the repository root:

```bash
flatpak install --user flathub org.kde.Sdk//6.10 org.kde.Platform//6.10
```

```bash
flatpak-builder --user --install --force-clean build/flatpak packaging/flatpak/io.github.weatherhead99.FVoyager.yml
```

```bash
flatpak run io.github.weatherhead99.FVoyager
```

The first build takes a while (HDF5, Protobuf, Ceres and DIPlib among
others); later ones reuse the modules from `.flatpak-builder/`. The app gets
host file access (opening a file also reads its neighbours), the network
(the Python API and server connections) and the SSH agent. The *Packages*
workflow builds it in CI and keeps the `.flatpak` bundle as an artifact:
`flatpak install --user FVoyager.flatpak` installs it. It runs only for
release tags `vX.Y.Z` (not pre-release tags such as `v1.0.0-alpha`) and
when started by hand (Actions ▸ Packages ▸ Run workflow), e.g. to try a
change to `packaging/`.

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
