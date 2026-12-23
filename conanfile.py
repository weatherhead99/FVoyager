"""Conan 2 recipe for FVoyager's third-party dependencies.

Used on Windows and macOS, where every dependency (including Qt) comes from
Conan. On Linux, prefer distro packages and configure with the linux-* CMake
presets; this recipe is not needed there.

Windows (Visual Studio generator, multi-config):

    conan profile detect
    conan install . --build=missing -s:a build_type=Release -s:a compiler.cppstd=20
    cmake --preset conan-default
    cmake --build --preset conan-release

macOS (Apple silicon, Ninja; os.version is the deployment target):

    conan profile detect
    conan install . --build=missing -s:a build_type=Release -s:a compiler.cppstd=20 \
        -s:a os.version=14.0 -c tools.cmake.cmaketoolchain:generator=Ninja \
        -c:h "cpython/*:tools.build:defines=['CONFIG_64=1']"
    cmake --preset conan-release
    cmake --build --preset conan-release

DIPlib is fetched by CMake (FetchContent) until a Conan recipe exists for it.
On macOS the embedded Python is Conan's cpython (generate() points FindPython
at it); shipping it inside an app bundle is still to come (milestone 8).
"""

import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.scm import Git


class FVoyagerRecipe(ConanFile):
    name = "fvoyager"
    package_type = "application"
    settings = "os", "compiler", "build_type", "arch"
    generators = "VirtualRunEnv"

    default_options = {
        # Qt: shared, widgets only, no SQL drivers.
        "qt/*:shared": True,
        "qt/*:with_pq": False,
        "qt/*:with_odbc": False,
        "qt/*:with_mysql": False,
        "qt/*:with_sqlite3": False,
        # HDF5: C++ API is required.
        "hdf5/*:enable_cxx": True,
        "cpython/*:shared" : True
    }

    def set_version(self):
        # The last git tag (vX.Y.Z); CMake works out the full version itself.
        try:
            tag = Git(self, self.recipe_folder).run("describe --tags --abbrev=0 --match *[0-9]*")
            self.version = tag.strip().lstrip("vV") or "0.0.0"
        except Exception:
            self.version = "0.0.0"

    def requirements(self):
        # force=True: Qwt's recipe may default to a different Qt; everything
        # must link the same Qt 6.
        self.requires("qt/6.12.1", force=True)
        self.requires("qwt/6.2.0")
        self.requires("cfitsio/4.6.3")
        self.requires("hdf5/1.14.5")
        self.requires("zeromq/4.3.5")
        self.requires("cppzmq/4.10.0")
        self.requires("tomlplusplus/3.4.0")
        self.requires("ceres-solver/2.2.0")
        self.requires("protobuf/5.27.0")
        self.requires("pybind11/2.13.6")
        self.requires("cpython/3.12.7")
        
        #override
        self.requires("freetype/2.15.0", force=True)
        self.requires("libffi/3.4.8", override=True)

        if self.settings.os == "Windows":
            self.requires("zlib/1.4")
        if self.settings.os == "Macos":
            # cpython's recipe pins mpdecimal 2.5.0 on macOS, but bytereef.org
            # no longer serves 2.5.0. 2.5.1 renamed the CONFIG_64 macro of its
            # header to MPD_CONFIG_64, and CPython 3.12's _decimal.c still
            # tests CONFIG_64, which its configure defines on Linux but not on
            # macOS (there it says UNIVERSAL): so the macOS conan install also
            # passes -c:h "cpython/*:tools.build:defines=['CONFIG_64=1']"
            # (arm64, so 64-bit), and CI checks that _decimal imports.
            self.requires("mpdecimal/2.5.1", override=True)

        
    def layout(self):
        cmake_layout(self)

    def generate(self):
        CMakeDeps(self).generate()
        toolchain = CMakeToolchain(self)
        toolchain.cache_variables["FV_BUILD_TESTS"] = True
        if self.settings.os == "Windows":
            # cmake/FVDeployQt.cmake copies Qt's DLLs and plugins next to
            # fvoyager.exe, so it never picks up another Qt from PATH.
            qt_bin = os.path.join(self.dependencies["qt"].package_folder, "bin")
            toolchain.cache_variables["FV_WINDEPLOYQT"] = os.path.join(qt_bin, "windeployqt.exe").replace("\\", "/")
        if self.settings.os == "Macos":
            # Everything comes from Conan: keep Homebrew's prefixes out of
            # CMake's searches, or find_package (FindQwt, wcslib, Python...)
            # can quietly pick up its copies, which a bundle would then need.
            toolchain.cache_variables["CMAKE_IGNORE_PREFIX_PATH"] = "/opt/homebrew;/usr/local"
            # Embed Conan's Python, not a framework (Xcode's 3.9, python.org's)
            # that FindPython would otherwise look for first.
            toolchain.cache_variables["Python_ROOT_DIR"] = self.dependencies["cpython"].package_folder
            toolchain.cache_variables["Python_FIND_FRAMEWORK"] = "NEVER"
        toolchain.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()
