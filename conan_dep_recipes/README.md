# Conan recipes for FVoyager's dependencies

Recipes for libraries that FVoyager needs but ConanCenter does not have.
With a recipe, the Windows and macOS (Conan) builds can take the library
from the Conan cache, or from a prebuilt cache archive or server, instead of
compiling it in every build tree with CMake's `FetchContent`.

| Recipe | Version | Status |
|---|---|---|
| [`diplib/`](diplib/) | 3.6.1 | Builds and passes its test package on Linux (gcc 16: shared, and static with and without OpenMP), Windows (MSVC 19.44 from Visual Studio 2022 Build Tools, shared, with the Visual Studio and Ninja generators) and macOS (Apple Clang 21 on Apple silicon, `os.version=14.0`, shared). Required by `conanfile.py` (Windows, macOS and the portable server) |
| [`wcslib/`](wcslib/) | 8.10 | Builds and passes its test package on Linux (gcc 16 under the portable server profile, static and shared). Not yet built with MSVC or Apple Clang. Required by `conanfile.py` (Windows, macOS and the portable server) |

Each recipe follows ConanCenter's layout: `conanfile.py`, `conandata.yml`
(the source tarball and its sha256 for each version, and the patches),
`patches/` (if any), and a `test_package/` that `conan create` builds and
runs. wcslib also ships a `CMakeLists.txt` of its own (below).

## Building a recipe

From the repository root, with the same settings as FVoyager's own
`conan install` (see `docs/BUILDING.md`):

```bash
conan create conan_dep_recipes/diplib --version=3.6.1 --build=missing -s:a build_type=Release -s:a compiler.cppstd=20
```

This puts `diplib/3.6.1` in the local Conan cache and then builds and runs
`test_package`. Add the same platform flags as FVoyager's build (on macOS
`-s:a os.version=14.0` and the Ninja generator), or the package will not
match the one FVoyager's `conan install` looks for. wcslib likewise, here
with the portable server's profile (static; add `-o "wcslib/*:shared=True"`
for the shared library):

```bash
conan create conan_dep_recipes/wcslib --version=8.10 --build=missing -pr:a packaging/conan/linux-portable-server
```

To only put the recipe in the cache, so that a later
`conan install . --build=missing` builds it when needed:

```bash
conan export conan_dep_recipes/diplib --version=3.6.1
```

`python3 packaging/conan/deps.py export` exports every recipe here, each
version its `conandata.yml` lists, so CI needs no change for a new recipe.

## DIPlib

The recipe builds DIPlib much as `cmake/FVDependencies.cmake` does with
`FV_DIPLIB_PROVIDER=FETCH`: without PyDIP, DIPviewer, DIPjavaio, DIPimage
or DIPlib's unit tests, with DIPlib's bundled PocketFFT rather than FFTW
(GPL), and with the same `/EHa` patch for MSVC
(`patches/3.6.1-0001-eha-cxx-only.patch`, the diff form of
`cmake/patches/diplib_eha_cxx_only.cmake`: keep the two in step). Unlike
the `FetchContent` build, it leaves out DIPlib's file formats by default
(see below).

**CMake config:** consumers get DIPlib through the `DIPlibConfig.cmake`
that CMakeDeps writes, with the target `DIPlib::DIP`, the names DIPlib's own
config uses. So `find_package(DIPlib 3.5 CONFIG)` in `FVDependencies.cmake`
finds the Conan package with no change to FVoyager's CMake. The recipe's
`package_info()` repeats DIPlib's public compile definitions
(`DIP_CONFIG_HAS_PRETTY_FUNCTION` except on MSVC,
`DIP_CONFIG_ENABLE_STACK_TRACE`, and `DIP_CONFIG_DIP_IS_STATIC` for a
static build), and `test_package` refuses to compile if they don't match
the package's options. If DIPlib's `src/CMakeLists.txt` gains a public
definition in a new version, `package_info()` has to follow.

DIPlib's own config file, which it installs for a shared build, is left out
of the package. It knows nothing of Conan's dependency graph, so with it
CMake never heard of llvm-openmp (macOS), and programs linking DIPlib
couldn't find `libomp.dylib` outside Conan's run environment. With the
generated config, llvm-openmp's library folder reaches the rpaths of
whatever links `DIPlib::DIP` (see "On macOS").

**Shared** is the default, for the viewer builds.

**Static** (`shared=False`) is for the portable `fvoyager-server` on Linux,
whose profile builds everything static. `package_info()` also names the
libraries a static `libDIP` needs (OpenMP's runtime, `pthread`, `m`). The
portable server builds DIPlib without OpenMP (`multithreading=False`),
since `libgomp` is missing on many hosts. Windows has no use for the static
build and it is not tested there; on macOS the recipe refuses it.

Options (`-o diplib/*:<option>=<value>`):

| Option | Default | Meaning |
|---|---|---|
| `shared` | `True` | Shared or static library (above). `fPIC` (default `True`) applies to a static build outside Windows |
| `multithreading` | `True` | OpenMP. If it is on and DIPlib was built without OpenMP, the build fails (GCC, MSVC) or `test_package` does (macOS), rather than DIPlib quietly running on one thread. On macOS see below |
| `stack_trace` | `True` | `DIP_ENABLE_STACK_TRACE`: DIPlib exceptions carry the functions they passed through |
| `with_zlib`, `with_jpeg`, `with_tiff`, `with_png`, `with_ics` | `False` | DIPlib's file readers and writers, each from a copy of the library bundled with DIPlib and compiled into `libDIP`. Only with `shared=True`: DIPlib does not install the bundled libraries, so a static `libDIP` would leave them unresolved, and the recipe refuses the combination |

The bundled file-format libraries, when on, are compiled into a shared
`libDIP` with hidden symbols, so they do not clash with Conan's own zlib
(checked with `nm -D` on Linux). Their licences are copied into the
package's `licenses/` folder, as are those of Eigen and PocketFFT, which
are always compiled in. libics is LGPL-2.1.

### Reading TIFF and other formats later

FVoyager will want to open TIFF (and maybe PNG and JPEG) images. The
static build can't take DIPlib's bundled copies as they stand, and the
shared build would carry its own zlib alongside Conan's. Two ways to
get there:

- **FVoyager reads the format itself** with ConanCenter's `libtiff` (and
  the distro's on Linux), as it already does FITS with cfitsio, and hands
  the pixels to DIPlib. This works with either DIPlib build and keeps one
  copy of each library. It's the likely choice.
- **DIPlib links ConanCenter's libraries** instead of its bundled copies.
  That needs a patch to DIPlib's `src/CMakeLists.txt`, which always builds
  the bundled ones (`add_subdirectory(dependencies/...)`), and the recipe
  then requires `libtiff`, `libjpeg`, `zlib` and so on.

### On Windows

- **OpenMP:** MSVC's OpenMP 2.0 (`/openmp`), so `DIP.dll` needs `vcomp140.dll` from the Visual C++ runtime.
- **Parallel build jobs:** with the Visual Studio generator, DIPlib's own `/MP` compiles on every core, whatever `tools.build:jobs` says. Ninja respects it.
- **Expected warnings:** under Ninja, every C++ file gives `D9025: overriding '/EHs' with '/EHa'` (CMake's default `/EHsc`, then DIPlib's `/EHa`). It is harmless.
- **Line endings:** `.gitattributes` keeps the patch files LF, since Git for Windows checks text out as CRLF by default.

### On macOS

- **OpenMP:** Apple Clang has no OpenMP runtime of its own, so the recipe requires ConanCenter's `llvm-openmp`, 20.x or 21.x. Apple Clang 21 calls `__kmpc_dispatch_deinit`, which libomp 18 lacks.
- **libomp is shared:** `libDIP.dylib` links `@rpath/libomp.dylib`. A static libomp would sit inside `libDIP.dylib` and be re-exported from it, so it could clash with any other OpenMP runtime in the process. LLVM OpenMP's licence is copied into the package's `licenses/`.
- **Finding libomp:** neither `libDIP.dylib` nor `libomp.dylib` has an rpath of its own. The CMakeDeps config gives whatever links `DIPlib::DIP` rpaths to both DIPlib's and llvm-openmp's `lib` folders, so build-tree programs and `ctest` find `libomp.dylib` without Conan's run environment. That's tested: `test_package` runs from a plain `env -i` shell. The rpaths point into the Conan cache, though, so FVoyager's macOS app still has to ship `libomp.dylib` next to `libDIP.dylib`, with an rpath to them, when it is bundled.
- **Deprecation:** ConanCenter marks `llvm-openmp` 20.1.6 as deprecated, recommending the compiler's own OpenMP, which Apple Clang does not have. Homebrew's libomp or a self-built one would be no better for a reproducible build, so the recipe keeps `llvm-openmp`.
- **No static build:** `shared=False` is refused, since only the Linux portable server needs it.

### A new DIPlib version

1. Add the version to `conandata.yml`: the GitHub tarball URL, its sha256
   (`curl -sL <url> | sha256sum`), and the patches for that version.
2. Check that each patch still applies. If upstream fixed the problem,
   drop the patch.
3. Run `conan create` as above, and update `FV_DIPLIB_GIT_TAG` in
   `cmake/FVDependencies.cmake` to the same version (the Linux build's
   source fallback).
4. Update the lockfiles (`python3 packaging/conan/deps.py lock`).
   `conanfile.py` requires the last version listed in `conandata.yml`, and
   `deps.py export` exports every version listed, so nothing else names it.
   Once no lockfile uses the old version, remove it from `conandata.yml`.

## wcslib

[wcslib](https://www.atnf.csiro.au/computing/software/wcs/) (LGPL-3.0)
converts between pixel and world coordinates as FITS headers describe
them; `fv::Wcs` (`src/core/Wcs.cpp`) uses it. The recipe takes the release
tarball from ATNF.

**No configure:** wcslib's own build is autotools, whose `configure` does
not work with MSVC. The recipe builds the C library with its own
[`CMakeLists.txt`](wcslib/CMakeLists.txt), exported with it, which compiles
`C/*.c` and does what `configure` would:

- The header parsers (`wcspih`, `wcsbth`, `wcsulex`, `wcsutrn`, `fitshdr`)
  are flex scanners, and the release tarball carries the generated C
  files in `C/flexed/`, so flex is not needed.
- It writes `wcsconfig.h` (`WCSLIB_VERSION`, `WCSLIB_INT64`), which is
  installed, since `fitshdr.h` and `wcstrig.h` include it.
- `HAVE_SINCOS` (if `sincos()` links, as on glibc) and `WCSLIB_TLS`
  (`__thread`, or `__declspec(thread)` with MSVC) are private compile
  definitions. `HAVE_SINCOS` stays out of `wcsconfig.h` because
  `wcstrig.h` then declares `sincos()` itself, which would clash with
  glibc's in C++.
- With MSVC, as astropy does when it builds wcslib from bare sources:
  `YY_NO_UNISTD_H` (the scanners include `<unistd.h>` otherwise),
  `_CRT_SECURE_NO_WARNINGS`, and `_CRT_DECLARE_NONSTDC_NAMES=0`, which
  hides the CRT's old name `wcsset()` (a wide-string function) that clashes
  with wcslib's `wcsset()` in C. astropy defines `__STDC__` for the same.
- Left out, as in wcslib's own `libwcs`: `getwcstab.c` (it needs CFITSIO),
  the PGPLOT and Fortran parts, the utilities and the test programs.
  `getwcstab.h` and `wcslib.h` (which includes it, and so `fitsio.h`) are
  still installed with the other headers.

**Headers and CMake:** the headers go to `include/wcslib/`, so they are
included as `<wcslib/wcs.h>`, as `src/core` does and as with the distro
packages. CMakeDeps writes `wcslib-config.cmake` with the target
`wcslib::wcslib`, which `cmake/FVDependencies.cmake` looks for first. The
library is `libwcs` (`wcs.lib`/`wcs.dll` on Windows), with `libm` on Linux.
wcslib's `COPYING` and `COPYING.LESSER` go to `licenses/`.

Options: `shared` (default `True`) and `fPIC` (default `True`, for a static
build outside Windows), as for DIPlib. The portable server's profile makes
it static (`*:shared=False`); LGPL-3.0 code linked statically, as Qt is
there. As a C library its package ID ignores `compiler.cppstd` and
`compiler.libcxx`.

**On Windows:** wcslib's headers mark nothing for export, so a shared
build exports every symbol (`WINDOWS_EXPORT_ALL_SYMBOLS`). Functions work
as usual, but data such as `wcs_errmsg[]` or `prj_codes[]` cannot be
reached from outside the DLL without `__declspec(dllimport)`, which the
headers don't give; fvcore uses none. Also, a C or C++ file that includes
`<wcslib/wcs.h>` under MSVC must define `_CRT_DECLARE_NONSTDC_NAMES` as 0
before its first `#include`, as `src/core/Wcs.cpp` does: the CRT's
`wcsset()` and wcslib's are both `extern "C"`, so they clash in C++ too
(error C2733). The recipe doesn't pass the definition on to its consumers,
because it also hides names that HDF5's and Ceres's headers use (`off_t`,
`j0`).

`test_package` (C++, as fvcore) parses a small TAN header with `wcspih`,
runs `wcsfix` and `wcsset`, checks that the reference pixel lands on the
reference value, converts two pixels to sky and back with `wcsp2s` and
`wcss2p`, and checks wcslib's `sincosd`.

### A new wcslib version

1. Add the version to `conandata.yml`: the tarball URL under
   `https://www.atnf.csiro.au/computing/software/wcs/wcslib-releases/`
   and its sha256 (`curl -sL <url> | sha256sum`).
2. Check that `C/flexed/` still has a generated file for each `C/*.l`,
   and whether `wcsconfig.h.in` or `configure.ac` gained anything the
   library needs (compare with `CMakeLists.txt`).
3. Run `conan create` as above, then update the lockfiles
   (`python3 packaging/conan/deps.py lock`). `conanfile.py` requires the
   last version listed in `conandata.yml`, so nothing else names it. Once
   no lockfile uses the old version, remove it from `conandata.yml`.
