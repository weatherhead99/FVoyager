"""Conan recipe for wcslib, the FITS World Coordinate System library.

wcslib is not on ConanCenter. This recipe lets FVoyager's Conan builds
(Windows, macOS and the Linux portable fvoyager-server) read world
coordinates from FITS headers. See conan_dep_recipes/README.md.

wcslib's own build is autotools, whose configure does not work with MSVC.
The recipe instead builds the C library with a small CMakeLists.txt shipped
beside this file, which writes the wcsconfig.h that configure would. The
release tarball carries the flex-generated parsers, so flex is not needed;
the PGPLOT and Fortran parts, the utilities, and getwcstab.c (which needs
CFITSIO) are left out.

Consumers get wcslib through the CMake config CMakeDeps writes
(wcslib-config.cmake, target wcslib::wcslib), and include its headers as
<wcslib/wcs.h>, as cmake/FVDependencies.cmake expects.
"""

import os

from conan import ConanFile
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout
from conan.tools.files import copy, get

required_conan_version = ">=2.0"


class WcslibConan(ConanFile):
    name = "wcslib"
    description = "Transformations between pixel and world coordinates in FITS headers"
    license = "LGPL-3.0-or-later"
    homepage = "https://www.atnf.csiro.au/computing/software/wcs/"
    topics = ("astronomy", "fits", "wcs", "world-coordinates")
    package_type = "library"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
        "fPIC": [True, False],
    }
    default_options = {
        "shared": True,
        "fPIC": True,
    }

    def export_sources(self):
        # The CMake build that stands in for configure; the tarball unpacks
        # into src/ beside it (layout() below).
        copy(self, "CMakeLists.txt", self.recipe_folder, self.export_sources_folder)

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")
        # A C library: the C++ settings do not change its binary.
        self.settings.rm_safe("compiler.libcxx")
        self.settings.rm_safe("compiler.cppstd")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)

    def generate(self):
        tc = CMakeToolchain(self)
        tc.cache_variables["WCSLIB_VERSION"] = str(self.version)
        tc.generate()

    def build(self):
        cmake = CMake(self)
        # The CMakeLists.txt sits one level above the unpacked tarball.
        cmake.configure(build_script_folder=os.path.join(self.source_folder, os.pardir))
        cmake.build()

    def package(self):
        copy(self, "COPYING*", self.source_folder, os.path.join(self.package_folder, "licenses"))
        CMake(self).install()

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "wcslib")
        self.cpp_info.set_property("cmake_target_name", "wcslib::wcslib")
        self.cpp_info.libs = ["wcs"]
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m"]
