# Conan profiles and lockfiles

FVoyager's Conan builds each have a profile and a lockfile here. The
Linux viewer uses distro packages and needs neither.

| Build | Profile | Lockfile | Compiler (CI) |
|---|---|---|---|
| Windows x86_64 | `windows-msvc` | `windows-msvc.lock` | MSVC 19.44 (`windows-2022`) |
| macOS, Apple silicon | `macos-armv8` | `macos-armv8.lock` | Apple Clang 17 and SDK 15.5, Xcode 16.4 (`macos-15`) |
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

DIPlib and wcslib come from our own recipes (`conan_dep_recipes/`), so they
are exported into the Conan cache first. Then, from the repository root, on
Windows:

```bash
python3 packaging/conan/deps.py export
```

```bash
conan install . --build=missing -pr:a packaging/conan/windows-msvc --lockfile=packaging/conan/windows-msvc.lock
```

and on macOS or for the portable server the same with `macos-armv8` or
`linux-portable-server`. `-pr:a` applies the profile to
the build context too, where Qt is also built for its tools (moc), and
needs C++20 as well. `docs/BUILDING.md` has the rest of each build.

## Prebuilt dependencies

CI and the packaging jobs don't build the dependencies: they download them.
`deps.py` names each profile's set of binary packages by a key, a hash of
every package reference (with its recipe revision) and package ID in the
graph, so the key changes exactly when a binary would. The
[Conan dependencies](../../.github/workflows/conan-deps.yml) workflow builds
a set whose key is new, and publishes it as `PROFILE-KEY.tgz` (a `conan cache
save` archive), with `PROFILE-KEY.txt` listing its packages, on the
`conan-deps` prerelease. CI calls it as its first job, on every push to
`main` and every pull request: when nothing changed, each of its jobs only
computes the key and finds the asset; when a change alters the
dependencies, they are built once, on that branch, and every later run
fetches them. It can also be run by hand (*Run workflow*, with `force` to
rebuild what is there). Runs on `main` also delete each profile's assets
with another key.

The tag has no digits on purpose: the version comes from the last tag that
has some (`git describe --match *[0-9]*`).

Before saving, `deps.py build` runs the test packages of FVoyager's own
recipes with the same profile, then prunes the Conan cache: sources, build
trees, downloaded archives and temporary files (`conan cache clean`), and
saves every recipe of the graph with the binaries it uses, and the binaries
it skips on the host (a library only a shared library links still decides
that library's package ID), without sources.
Restored, `conan install --build=never` needs nothing from ConanCenter. The
Windows archive is about 150 MiB (from a 19.7 GiB cache before pruning).

The jobs that build FVoyager run `deps.py fetch`, which downloads their
profile's archive and restores it (`conan cache restore`), then `conan
install --build=never`: a binary that doesn't match fails at once, and
`conan graph explain` says which setting or option differs. Pull requests
from forks can't publish (their token is read-only): there the archive may
be missing, and the job warns and builds the dependencies from source. So
does the *Packages* workflow, for a commit whose dependencies never went
through CI.

Locally, the same commands work with any Conan home:

```bash
python3 packaging/conan/deps.py key linux-portable-server
```

```bash
python3 packaging/conan/deps.py fetch windows-msvc --repo weatherhead99/FVoyager
```

`build` prunes the whole Conan cache it runs in, so give it a Conan home of
its own (`CONAN_HOME`). Arguments after `--` go to Conan and take part in
the key, e.g. `-- -s:a compiler.version=21` with another Xcode.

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

On macOS the profile also names the SDK (`os.sdk_version`), and the script
checks it: a package built against a newer SDK can use functions an older
macOS lacks (`pipe2`, for one, which SDK 27.2 declares), and Conan's
package ID does not record the SDK unless the profile names it. Keep the SDK
no newer than the macOS the build runs on.

Locally, with another compiler (say a newer Xcode), override the versions on
the command line, e.g. `-s:a compiler.version=21 -s:a os.sdk_version=26.5`. The lockfile still
applies; the binaries are then your own, not CI's.

## Updating a lockfile

After changing `conanfile.py`'s requirements, a profile, or a recipe in
`conan_dep_recipes/`, update the lockfiles. Any machine will do, since this
resolves versions but builds nothing:

```bash
python3 packaging/conan/deps.py lock
```

What is already locked stays as it is; only what changed is resolved
afresh, and entries nothing uses any more are dropped. So bumping Qt in
`conanfile.py` moves Qt, and whatever new requirements it brings, and
nothing else. To move packages to ConanCenter's newest version and recipe
revision that `conanfile.py` allows, name them; to re-resolve everything,
use `--all`:

```bash
python3 packaging/conan/deps.py lock --refresh "openssl/*"
```

```bash
python3 packaging/conan/deps.py lock --all
```

Give profile names to update only those lockfiles. Then push: CI's
dependency job builds the sets whose keys changed, starting from the newest
published set for each profile, so only the moved packages and those that
depend on them are built (a Qt bump still costs Qt). The archives keep every
other package's binary.

A new version of one of our own recipes (DIPlib) goes in its
`conandata.yml` (with the patches it needs): `conanfile.py` requires the
last version listed there, and `deps.py export` exports every one listed.

The recipes in `conan_dep_recipes/` are kept with LF line endings
(`.gitattributes`): a recipe revision is a hash of its files, so a Windows
checkout with CRLF would no longer match the lockfile.

Conan itself is pinned in `requirements.txt` (`pip install -r
packaging/conan/requirements.txt`), which every workflow installs: a new
Conan can change how package IDs are computed, and with them every key.
