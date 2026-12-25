"""Conan 2 recipe for FVoyager's third-party dependencies.

Used on Windows and macOS, where every dependency (including Qt) comes from
Conan. On Linux, prefer distro packages and configure with the linux-* CMake
presets; this recipe is needed there only for the portable server (below).

Each build has a profile and a lockfile in packaging/conan/ (see the README
there): the profile pins every setting that picks a binary, and the lockfile
pins every dependency's version and recipe revision. DIPlib and wcslib are
not on ConanCenter: their recipes are in conan_dep_recipes/, exported into
the Conan cache first (packaging/conan/deps.py exports every one).

Windows (Visual Studio generator, multi-config):

    python packaging/conan/deps.py export
    conan install . --build=missing -pr:a packaging/conan/windows-msvc --lockfile=packaging/conan/windows-msvc.lock
    cmake --preset conan-default
    cmake --build --preset conan-release

macOS (Apple silicon, Ninja):

    python3 packaging/conan/deps.py export
    conan install . --build=missing -pr:a packaging/conan/macos-armv8 --lockfile=packaging/conan/macos-armv8.lock
    cmake --preset conan-release
    cmake --build --preset conan-release

Portable fvoyager-server for Linux hosts (no viewer, everything static, built
on an old glibc; see docs/BUILDING.md, "Portable fvoyager-server"):

    python3 packaging/conan/deps.py export
    conan install . --build=missing -pr:a packaging/conan/linux-portable-server --lockfile=packaging/conan/linux-portable-server.lock
    cmake --preset conan-release
    cmake --build --preset conan-release --target fvoyager-server

with_viewer=False leaves out Qwt and Qt's GUI modules and configures CMake
with FV_BUILD_VIEWER=OFF (fvcore and fvoyager-server only). With a static Qt
as well (the profile's *:shared=False), it also sets FV_CORE_STATIC=ON, so
fvcore is static and the server is one file (DIPlib and wcslib follow
*:shared=False); every other build keeps them shared.
"""

import os

import yaml

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.scm import Git


class FVoyagerRecipe(ConanFile):
    name = "fvoyager"
    package_type = "application"
    settings = "os", "compiler", "build_type", "arch"
    generators = "VirtualRunEnv"

    # with_viewer: the viewer (fvoyager, fvui, the plugins) and what only it
    # needs (Qwt, Qt's GUI modules). False builds fvcore and fvoyager-server.
    options = {"with_viewer": [True, False]}

    default_options = {
        "with_viewer": True,
        # Qt: shared, widgets only, no SQL drivers.
        "qt/*:shared": True,
        "qt/*:with_pq": False,
        "qt/*:with_odbc": False,
        "qt/*:with_mysql": False,
        "qt/*:with_sqlite3": False,
        # HDF5: C++ API is required.
        "hdf5/*:enable_cxx": True,
        # cfitsio: thread-safe, as files are read on worker threads (with
        # pthreads4w on Windows). Without it, reads take turns.
        "cfitsio/*:threadsafe": True,
    }

    def set_version(self):
        # The last git tag (vX.Y.Z); CMake works out the full version itself.
        try:
            tag = Git(self, self.recipe_folder).run("describe --tags --abbrev=0 --match *[0-9]*")
            self.version = tag.strip().lstrip("vV") or "0.0.0"
        except Exception:
            self.version = "0.0.0"

    def configure(self):
        if not self.options.with_viewer:
            # fvcore and the server use Qt Core only.
            self.options["qt"].gui = False
            self.options["qt"].widgets = False

    def requirements(self):
        # force=True: Qwt's recipe may default to a different Qt; everything
        # must link the same Qt 6.
        self.requires("qt/6.12.1", force=True)
        if self.options.with_viewer:
            self.requires("qwt/6.2.0")
            self.requires("freetype/2.15.0", force=True)
        self.requires("cfitsio/4.6.3")
        self.requires("hdf5/1.14.5")
        self.requires("zeromq/4.3.5")
        self.requires("cppzmq/4.10.0")
        self.requires("tomlplusplus/3.4.0")
        self.requires("cli11/2.4.2")
        self.requires("ceres-solver/2.2.0")
        self.requires("protobuf/5.27.0")
        # Not on ConanCenter: conan_dep_recipes/diplib, exported beforehand
        # (deps.py export), at the version its conandata.yml lists, so the
        # version is written in one place. cmake/FVDependencies.cmake finds
        # it through the DIPlibConfig.cmake that CMakeDeps writes
        # (FV_DIPLIB_PROVIDER=SYSTEM, set below).
        self.requires(self._own_recipe("diplib"))
        # Not on ConanCenter either: conan_dep_recipes/wcslib, likewise at the
        # version its conandata.yml lists. World coordinates from FITS
        # headers; found through the wcslib-config.cmake CMakeDeps writes
        # (target wcslib::wcslib, FV_WCSLIB=ON below).
        self.requires(self._own_recipe("wcslib"))

        #override
        self.requires("libffi/3.4.8", override=True)

        if self.settings.os == "Windows":
            self.requires("zlib/1.4")

    def _own_recipe(self, name):
        """name/version of one of our recipes in conan_dep_recipes/: the
        last version its conandata.yml lists."""
        path = os.path.join(self.recipe_folder, "conan_dep_recipes", name, "conandata.yml")
        with open(path, encoding="utf-8") as f:
            versions = list(yaml.safe_load(f)["sources"])
        return f"{name}/{versions[-1]}"

    def layout(self):
        cmake_layout(self)

    def generate(self):
        CMakeDeps(self).generate()
        toolchain = CMakeToolchain(self)
        toolchain.cache_variables["FV_BUILD_TESTS"] = True
        toolchain.cache_variables["FV_BUILD_VIEWER"] = bool(self.options.with_viewer)
        # DIPlib comes from Conan (our recipe, above): fail rather than
        # quietly build it from source if CMake does not find it.
        toolchain.cache_variables["FV_DIPLIB_PROVIDER"] = "SYSTEM"
        # wcslib comes from Conan (our recipe, above): fail rather than
        # quietly build without world coordinates if CMake does not find it.
        toolchain.cache_variables["FV_WCSLIB"] = "ON"
        # A static Qt (the portable server's *:shared=False) must be linked
        # once: fvcore is then static too (and DIPlib and wcslib, by the same
        # option).
        # Otherwise they stay shared, as usual.
        qt_static = not self.dependencies["qt"].options.shared
        toolchain.cache_variables["FV_CORE_STATIC"] = bool(qt_static and not self.options.with_viewer)
        if self.settings.os == "Windows" and self.options.with_viewer:
            # cmake/FVDeployQt.cmake copies Qt's DLLs and plugins next to
            # fvoyager.exe, so it never picks up another Qt from PATH.
            qt_bin = os.path.join(self.dependencies["qt"].package_folder, "bin")
            toolchain.cache_variables["FV_WINDEPLOYQT"] = os.path.join(qt_bin, "windeployqt.exe").replace("\\", "/")
        if self.settings.os == "Macos":
            # Everything comes from Conan: keep Homebrew's prefixes out of
            # CMake's searches, or find_package (FindQwt, wcslib...) can
            # quietly pick up its copies, which a bundle would then need.
            toolchain.cache_variables["CMAKE_IGNORE_PREFIX_PATH"] = "/opt/homebrew;/usr/local"
        toolchain.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()
