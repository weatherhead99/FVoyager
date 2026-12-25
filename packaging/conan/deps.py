#!/usr/bin/env python3
"""Prebuilt Conan dependencies for FVoyager, kept as release assets.

Every Conan build (a profile in packaging/conan, with its lockfile) needs a
fixed set of binary packages. This script names that set by a key, builds
it once into an archive (`conan cache save`), and restores the archive
elsewhere (`conan cache restore`), so CI and the packaging jobs never build
Qt and the rest from source. The archives are assets of one prerelease of
the repository, tagged `conan-deps`; see packaging/conan/README.md and
.github/workflows/conan-deps.yml.

    deps.py key     PROFILE [-- CONAN_ARGS...]
    deps.py build   PROFILE --out DIR [-- CONAN_ARGS...]
    deps.py fetch   PROFILE --repo OWNER/NAME [-- CONAN_ARGS...]

PROFILE is a name in packaging/conan (windows-msvc, macos-armv8,
linux-portable-server); its lockfile is PROFILE.lock. CONAN_ARGS are passed
to every conan command that resolves the graph (e.g. `-s:a
compiler.version=21` locally), and so take part in the key.

key    prints the key: a hash of every package reference (with its recipe
       revision) and package ID in the graph. It changes exactly when a
       binary would: compiler, settings, options, a recipe revision.
build  builds the graph's packages (conan install --build=missing), runs
       the test packages of FVoyager's own recipes, prunes the Conan cache
       (sources, build trees, downloads, temporary files) and saves every
       recipe of the graph, the binaries it uses, and the host binaries it
       skips (they decide other packages' IDs), without sources, to
       DIR/PROFILE-KEY.tgz: restored, `conan install --build=never` needs
       nothing from ConanCenter.
fetch  downloads PROFILE-KEY.tgz from the repository's conan-deps release
       and restores it into the Conan cache. Prints whether it was found.

In GitHub Actions, each command also writes key=, asset= (and for fetch,
found=) to $GITHUB_OUTPUT. FVoyager's own recipes (conan_dep_recipes/) are
exported first, every time.
"""

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.request
from pathlib import Path

import yaml  # installed with Conan

ROOT = Path(__file__).resolve().parents[2]
PROFILES = ROOT / "packaging" / "conan"
RECIPES = ROOT / "conan_dep_recipes"
TAG = "conan-deps"


def conan(*args, capture=False):
    exe = shutil.which("conan")
    if not exe:
        sys.exit("conan not found on PATH")
    cmd = [exe, *map(str, args)]
    print("+ " + " ".join(cmd), file=sys.stderr, flush=True)
    if capture:
        return subprocess.run(cmd, check=True, stdout=subprocess.PIPE, text=True).stdout
    subprocess.run(cmd, check=True)
    return None


def export_recipes():
    """conan export each of FVoyager's own recipes, every version it lists."""
    for conandata in sorted(RECIPES.glob("*/conandata.yml")):
        versions = yaml.safe_load(conandata.read_text())["sources"]
        for version in versions:
            conan("export", conandata.parent, f"--version={version}")


def own_references():
    """name/version of each of FVoyager's own recipes."""
    refs = []
    for conandata in sorted(RECIPES.glob("*/conandata.yml")):
        for version in yaml.safe_load(conandata.read_text())["sources"]:
            refs.append((conandata.parent, f"{conandata.parent.name}/{version}"))
    return refs


def graph_args(profile, extra):
    p = PROFILES / profile
    lock = PROFILES / f"{profile}.lock"
    if not p.is_file() or not lock.is_file():
        sys.exit(f"no profile {p} or lockfile {lock}")
    return [f"-pr:a={p}", f"--lockfile={lock}", *extra]


def compute_key(profile, extra):
    graph = json.loads(conan("graph", "info", ROOT, *graph_args(profile, extra),
                             "--format=json", capture=True))
    # One line per package: a tool used by several packages (ninja, meson,
    # msys2...) is a node of its own for each of them.
    entries = sorted({
        f"{node['ref']}:{node['package_id']}"
        for node in graph["graph"]["nodes"].values()
        if node.get("recipe") != "Consumer"
    })
    digest = hashlib.sha256("\n".join(entries).encode()).hexdigest()[:16]
    return digest, entries


def output(**values):
    """Print key=value lines, and add them to $GITHUB_OUTPUT if set."""
    lines = [f"{k}={v}" for k, v in values.items()]
    print("\n".join(lines))
    gh = os.environ.get("GITHUB_OUTPUT")
    if gh:
        with open(gh, "a", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")


def asset_name(profile, key):
    return f"{profile}-{key}.tgz"


def cmd_key(args):
    export_recipes()
    key, _ = compute_key(args.profile, args.conan_args)
    output(key=key, asset=asset_name(args.profile, key))


def cmd_build(args):
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    export_recipes()
    key, entries = compute_key(args.profile, args.conan_args)
    asset = asset_name(args.profile, key)

    with tempfile.TemporaryDirectory() as tmp:
        graph = Path(tmp) / "graph.json"
        conan("install", ROOT, *graph_args(args.profile, args.conan_args),
              "--build=missing", "--format=json", f"--out-file={graph}")

        # Each of our own recipes builds and passes its test package with
        # the same settings, before its binary is published.
        for folder, ref in own_references():
            if ref.split("/")[0] in {e.split("/")[0] for e in entries}:
                conan("test", folder / "test_package", ref,
                      *graph_args(args.profile, args.conan_args))

        # Binaries the install skipped (libraries only a shared library
        # links, such as Qt's harfbuzz) still decide the package IDs of
        # those that use them: Conan takes the ID of the compatible binary
        # it finds (on ConanCenter, e.g. built with C++14), and offline,
        # finding none, falls back to another ID, and the package using it
        # (Qt) gets an ID that doesn't exist. So fetch the host's skipped
        # binaries and keep them too. One that ConanCenter doesn't have
        # makes no difference offline, and is left out.
        nodes = json.loads(graph.read_text())["graph"]["nodes"].values()
        skipped = sorted({f"{n['ref']}:{n['package_id']}" for n in nodes
                          if n.get("context") == "host" and n.get("binary") == "Skip"})
        extra_lists = []
        for i, pattern in enumerate(skipped):
            try:
                conan("download", pattern, "-r", "conancenter")
            except subprocess.CalledProcessError:
                print(f"{pattern}: not on ConanCenter, left out", file=sys.stderr)
                continue
            listed = Path(tmp) / f"skipped-{i}.json"
            conan("list", f"{pattern}#*", "--format=json", f"--out-file={listed}")
            extra_lists.append(listed)

        # Prune: keep only the built packages. Sources, build trees,
        # downloaded archives and temporary files make the cache several
        # times larger and are not needed to use the packages.
        conan("cache", "clean", "*", "--source", "--build", "--download",
              "--temp", "--backup-sources")

        # Every recipe of the graph, and the binaries it uses. The recipes
        # of packages whose binaries are skipped (tools, and libraries only
        # others link) are needed too: without them, conan install looks
        # them up on ConanCenter, and the archive would not work offline.
        used = Path(tmp) / "used.json"
        conan("list", f"--graph={graph}", "--graph-recipes=*",
              "--graph-binaries=build", "--graph-binaries=cache",
              "--graph-binaries=download", "--format=json", f"--out-file={used}")
        pkglist = Path(tmp) / "pkglist.json"
        conan("pkglist", "merge", *(f"--list={p}" for p in [used, *extra_lists]),
              "--format=json", f"--out-file={pkglist}")
        conan("cache", "save", f"--list={pkglist}", "--no-source",
              f"--file={out / asset}")

    (out / f"{args.profile}-{key}.txt").write_text("\n".join(entries) + "\n")
    size = (out / asset).stat().st_size
    print(f"{asset}: {size / 2**20:.0f} MiB", file=sys.stderr)
    output(key=key, asset=asset)


def cmd_fetch(args):
    export_recipes()
    key, _ = compute_key(args.profile, args.conan_args)
    asset = asset_name(args.profile, key)
    url = f"https://github.com/{args.repo}/releases/download/{TAG}/{asset}"
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / asset
        print(f"Downloading {url}", file=sys.stderr, flush=True)
        try:
            with urllib.request.urlopen(url) as r, open(path, "wb") as f:
                shutil.copyfileobj(r, f, 1 << 20)
        except urllib.error.HTTPError as e:
            if e.code != 404:
                raise
            print(f"::warning::No prebuilt Conan dependencies for {args.profile} "
                  f"({asset}): they are built from source in this run. CI's "
                  f"Conan dependencies job publishes them, except for pull "
                  f"requests from forks.")
            output(key=key, asset=asset, found="false")
            return
        conan("cache", "restore", path)
    output(key=key, asset=asset, found="true")


def main():
    argv = sys.argv[1:]
    conan_args = []
    if "--" in argv:
        i = argv.index("--")
        argv, conan_args = argv[:i], argv[i + 1:]

    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("key")
    p.add_argument("profile")
    p.set_defaults(func=cmd_key)
    p = sub.add_parser("build")
    p.add_argument("profile")
    p.add_argument("--out", required=True)
    p.set_defaults(func=cmd_build)
    p = sub.add_parser("fetch")
    p.add_argument("profile")
    p.add_argument("--repo", required=True)
    p.set_defaults(func=cmd_fetch)
    args = parser.parse_args(argv)
    args.conan_args = conan_args
    args.func(args)


if __name__ == "__main__":
    main()
