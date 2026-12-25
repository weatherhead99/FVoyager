# Conan profiles and lockfiles

FVoyager's Conan builds each have a profile and a lockfile here. The
Linux viewer uses distro packages and needs neither.

| Build | Profile | Lockfile | Compiler (CI) |
|---|---|---|---|
| Windows x86_64 | `windows-msvc` | `windows-msvc.lock` | MSVC 19.44 (`windows-2022`) |
| macOS, Apple silicon | `macos-armv8` | `macos-armv8.lock` | Apple Clang 17, Xcode 16.4 (`macos-15`) |
| Portable `fvoyager-server`, Linux x86_64 | `linux-portable-server` | `linux-portable-server.lock` | GCC 14, gcc-toolset-14 (`manylinux_2_28` container) |

- **The profile** pins every setting that picks a binary: OS and its
  version, architecture, compiler and its version, C++ standard, runtime,
  build type. Nothing comes from `conan profile detect`, so the same inputs
  give the same package IDs on every run, and a cached binary keeps matching.
- **The lockfile** pins every dependency, including build tools, to an exact
  version and recipe revision. Without it, each `conan install` takes
  ConanCenter's newest recipe revision, which can change package IDs (and so
  miss the cache) with no change here. `conan install --lockfile=...` also
  refuses a requirement the lockfile doesn't have, so a `conanfile.py` edit
  without a new lockfile fails rather than resolving something new.

## Building

DIPlib comes from our own recipe (`conan_dep_recipes/diplib`), so it is
exported into the Conan cache first. Then, from the repository root, on
Windows:

```bash
conan export conan_dep_recipes/diplib --version=3.6.1
```

```bash
conan install . --build=missing -pr:a packaging/conan/windows-msvc --lockfile=packaging/conan/windows-msvc.lock
```

and on macOS or for the portable server the same with `macos-armv8` or
`linux-portable-server`. `-pr:a` applies the profile to
the build context too, where Qt is also built for its tools (moc), and
needs C++20 as well. `docs/BUILDING.md` has the rest of each build.

## The compiler

Each profile names the compiler its CI job uses (the table above; on
`macos-15`, CI selects Xcode 16.4 explicitly). Conan does not check
that the compiler it runs is the one the profile names. So
`check-compiler.sh` compares the profile with what `conan profile detect`
finds, and CI stops if they differ:

```bash
packaging/conan/check-compiler.sh packaging/conan/macos-armv8
```

When a runner image moves to a newer compiler, update the profile's
`compiler.version`, then the lockfile (below); the cache keys follow, and
the next CI run rebuilds the dependencies once.

Locally, with another compiler (say a newer Xcode), override the version on
the command line, e.g. `-s:a compiler.version=21`. The lockfile still
applies; the binaries are then your own, not CI's.

## Updating a lockfile

After changing `conanfile.py`'s requirements, a profile, or a recipe in
`conan_dep_recipes/`, create the lockfile again. Any machine will do, since
creating one resolves versions but builds nothing:

```bash
conan export conan_dep_recipes/diplib --version=3.6.1
```

```bash
conan lock create . -pr:a packaging/conan/windows-msvc --lockfile-out=packaging/conan/windows-msvc.lock
```

```bash
conan lock create . -pr:a packaging/conan/macos-armv8 --lockfile-out=packaging/conan/macos-armv8.lock
```

```bash
conan lock create . -pr:a packaging/conan/linux-portable-server --lockfile-out=packaging/conan/linux-portable-server.lock
```

This also picks up ConanCenter's newest recipe revisions, so expect the
next CI run to rebuild what changed. To move only some packages, edit
`conanfile.py` and use `conan lock create` with `--lockfile` pointing at the
old lockfile, which keeps the rest as they were.

The recipes in `conan_dep_recipes/` are kept with LF line endings
(`.gitattributes`): a recipe revision is a hash of its files, so a Windows
checkout with CRLF would no longer match the lockfile.

CI pins Conan itself (`conan==2.36.0` in `.github/workflows/ci.yml`): a new
Conan can change how package IDs are computed.
