"""Conan recipe for DIPlib, built the way FVoyager's FetchContent build does.

DIPlib is not on ConanCenter. This recipe lets FVoyager's Conan builds take
DIPlib from the Conan cache (or a prebuilt archive) instead of compiling it
in every build tree. See conan_dep_recipes/README.md.

Consumers get DIPlib through the CMake config CMakeDeps writes, under the
names DIPlib's own uses (DIPlibConfig.cmake, target DIPlib::DIP), so
FVoyager's find_package(DIPlib CONFIG) works unchanged. package_info()
repeats DIPlib's public compile definitions for it. DIPlib's own config is
left out of the package: it knows nothing of Conan's dependency graph, so it
would hide llvm-openmp (macOS) from whatever links DIPlib.

Shared is the default, for the viewer builds. Static (shared=False) is for
the Linux portable fvoyager-server, and leaves out DIPlib's bundled
file-format libraries (see validate()).
"""

import os

from conan import ConanFile
from conan.errors import ConanException, ConanInvalidConfiguration
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout
from conan.tools.files import apply_conandata_patches, copy, export_conandata_patches, get, rmdir

required_conan_version = ">=2.0"

# DIPlib's file formats, each from a copy of the library bundled with DIPlib:
# option -> (DIPlib CMake switch, folder under dependencies/).
_FILE_FORMATS = {
    "with_zlib": ("DIP_ENABLE_ZLIB", "zlib"),
    "with_jpeg": ("DIP_ENABLE_JPEG", "libjpeg"),
    "with_tiff": ("DIP_ENABLE_TIFF", "libtiff"),
    "with_png": ("DIP_ENABLE_PNG", "libspng"),
    "with_ics": ("DIP_ENABLE_ICS", "libics"),
}


class DIPlibConan(ConanFile):
    name = "diplib"
    description = "Quantitative image analysis library"
    license = "Apache-2.0"
    homepage = "https://diplib.org"
    topics = ("image-processing", "image-analysis")
    package_type = "library"
    settings = "os", "arch", "compiler", "build_type"
    options = {
        "shared": [True, False],
        "fPIC": [True, False],
        "multithreading": [True, False],   # OpenMP
        "stack_trace": [True, False],      # DIP_ENABLE_STACK_TRACE
        # DIPlib's own file readers and writers (see _FILE_FORMATS). Off:
        # FVoyager reads none of these formats through DIPlib yet.
        "with_zlib": [True, False],
        "with_jpeg": [True, False],
        "with_tiff": [True, False],
        "with_png": [True, False],
        "with_ics": [True, False],
    }
    default_options = {
        "shared": True,
        "fPIC": True,
        "multithreading": True,
        "stack_trace": True,
        "with_zlib": False,
        "with_jpeg": False,
        "with_tiff": False,
        "with_png": False,
        "with_ics": False,
    }

    def export_sources(self):
        export_conandata_patches(self)

    def config_options(self):
        if self.settings.os == "Windows":
            del self.options.fPIC

    def configure(self):
        if self.options.shared:
            self.options.rm_safe("fPIC")

    def layout(self):
        cmake_layout(self, src_folder="src")

    def requirements(self):
        # Apple Clang has no OpenMP of its own. Apple Clang 21 emits calls to
        # __kmpc_dispatch_deinit, which libomp 18 lacks: take 20 or newer.
        # Shared: one libomp.dylib for the whole process. Static, its runtime
        # would sit inside libDIP and be re-exported from it, ready to clash
        # with any other OpenMP runtime. FVoyager's macOS app has to ship
        # libomp.dylib (with an rpath to it) next to libDIP.dylib.
        if self.options.multithreading and self.settings.compiler == "apple-clang":
            self.requires("llvm-openmp/[>=20 <22]", options={"shared": True})

    def validate(self):
        if self.settings.compiler.get_safe("cppstd"):
            check_min_cppstd(self, 14)
        if self.options.with_png and not self.options.with_zlib:
            raise ConanInvalidConfiguration("diplib: with_png needs with_zlib")
        if not self.options.shared and self.settings.os == "Macos":
            # Only the Linux portable server is built static; on macOS a static
            # libDIP would also need a static OpenMP runtime.
            raise ConanInvalidConfiguration("diplib: shared=False is not supported on macOS")
        if not self.options.shared:
            on = [opt for opt in _FILE_FORMATS if self.options.get_safe(opt)]
            if on:
                # DIPlib links its bundled copies of these libraries into a
                # shared libDIP, but does not install them, so a static libDIP
                # would leave them unresolved for whatever links it.
                raise ConanInvalidConfiguration(
                    f"diplib: {', '.join(on)} need shared=True (DIPlib does not "
                    "install its bundled file-format libraries for a static build)")

    def source(self):
        get(self, **self.conan_data["sources"][self.version], strip_root=True)
        apply_conandata_patches(self)

    def generate(self):
        tc = CMakeToolchain(self)
        on_off = lambda v: "ON" if v else "OFF"
        tc.cache_variables.update({
            "DIP_SHARED_LIBRARY": on_off(self.options.shared),
            "DIP_BUILD_PYDIP": "OFF",
            "DIP_BUILD_DIPVIEWER": "OFF",
            "DIP_BUILD_JAVAIO": "OFF",
            "DIP_BUILD_DIPIMAGE": "OFF",
            "DIP_FIND_FREEGLUT": "OFF",
            "DIP_FIND_GLFW": "OFF",
            "DIP_ENABLE_DOCTEST": "OFF",
            "DIP_ENABLE_ASSERT": "OFF",
            "DIP_ENABLE_FFTW": "OFF",       # GPL; DIPlib's bundled PocketFFT instead
            "DIP_ENABLE_FREETYPE": "OFF",
            "DIP_ENABLE_STACK_TRACE": on_off(self.options.stack_trace),
            "DIP_ENABLE_MULTITHREADING": on_off(self.options.multithreading),
            # The bundled third-party CMakeLists declare old minimum versions,
            # which CMake 4 rejects.
            "CMAKE_POLICY_VERSION_MINIMUM": "3.5",
        })
        for opt, (switch, _) in _FILE_FORMATS.items():
            tc.cache_variables[switch] = on_off(self.options.get_safe(opt))
        # Keep the build from picking up whatever the build machine has
        # installed: these only feed the parts switched off above. (DIPlib
        # looks for JNI, FreeGLUT and GLFW only once Java, DIP_FIND_FREEGLUT
        # or DIP_FIND_GLFW say so, so they need no entry here.)
        for pkg in ("Java", "OpenGL", "Python", "Matlab", "FFTW3", "Freetype"):
            tc.cache_variables[f"CMAKE_DISABLE_FIND_PACKAGE_{pkg}"] = "ON"
        if not self.options.multithreading:
            tc.cache_variables["CMAKE_DISABLE_FIND_PACKAGE_OpenMP"] = "ON"
        tc.generate()
        if self.options.multithreading and self.settings.compiler == "apple-clang":
            CMakeDeps(self).generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()
        # The check below reads CMakeCache.txt, so it only works for the
        # compiler's own OpenMP. With Apple Clang, DIPlib finds Conan's
        # llvm-openmp through CMakeDeps (target OpenMP::OpenMP), which puts no
        # OpenMP_* entry in the cache; there, test_package checks instead that
        # DIPlib reports "with OpenMP".
        if self.options.multithreading and self.settings.compiler != "apple-clang":
            # DIPlib quietly builds without threads when OpenMP is not found.
            cache = os.path.join(self.build_folder, "CMakeCache.txt")
            with open(cache, encoding="utf-8") as f:
                found = any(line.startswith("OpenMP_CXX_FLAGS:") and line.split("=", 1)[1].strip()
                            for line in f)
            if not found:
                raise ConanException(
                    "diplib: multithreading=True but CMake found no OpenMP for C++ "
                    "(use -o diplib/*:multithreading=False to build without it)")

    def package(self):
        licenses = os.path.join(self.package_folder, "licenses")
        copy(self, "LICENSE.txt", self.source_folder, licenses)
        # The bundled code compiled into libDIP: Eigen (headers) and PocketFFT
        # always, and the file-format libraries that are on. libjpeg's licence
        # is in its README; libics is LGPL.
        bundled = ["eigen3", "pocketfft"] + [
            folder for opt, (_, folder) in _FILE_FORMATS.items() if self.options.get_safe(opt)]
        for folder in bundled:
            src = os.path.join(self.source_folder, "dependencies", folder)
            for pattern in ("LICENSE*", "GNU_LICENSE") + (("README",) if folder == "libjpeg" else ()):
                copy(self, pattern, src, os.path.join(licenses, folder))
        if self.options.multithreading and self.settings.compiler == "apple-clang":
            # libDIP needs libomp.dylib, so whatever ships libDIP ships libomp,
            # and its licence comes along.
            omp = self.dependencies["llvm-openmp"]
            copy(self, "*", os.path.join(omp.package_folder, "licenses"),
                 os.path.join(licenses, "llvm-openmp"))
        cmake = CMake(self)
        cmake.install()
        rmdir(self, os.path.join(self.package_folder, "share"))
        # DIPlib's own CMake config (shared builds only) knows nothing of
        # Conan's dependency graph, so it would hide llvm-openmp from consumers.
        # Consumers use the config CMakeDeps writes instead.
        rmdir(self, os.path.join(self.package_folder, "lib", "cmake"))

    def package_info(self):
        self.cpp_info.set_property("cmake_file_name", "DIPlib")
        self.cpp_info.set_property("cmake_target_name", "DIPlib::DIP")
        self.cpp_info.libs = ["DIP"]

        # DIPlib's PUBLIC compile definitions (src/CMakeLists.txt), which
        # DIPlib's own config file would give its target: they reach consumers
        # through the config CMakeDeps writes. Keep in step with new DIPlib
        # versions. DIP_CONFIG_ALWAYS_128_PRNG is off by default. (DIPlib's
        # PUBLIC compile features only ask for C++14, which every Conan profile
        # here exceeds.)
        if self.settings.compiler != "msvc":
            self.cpp_info.defines.append("DIP_CONFIG_HAS_PRETTY_FUNCTION")
        if self.options.stack_trace:
            self.cpp_info.defines.append("DIP_CONFIG_ENABLE_STACK_TRACE")

        if self.options.shared:
            # libDIP links its own dependencies (OpenMP); Conan's graph carries
            # llvm-openmp to consumers on macOS.
            return

        self.cpp_info.defines.append("DIP_CONFIG_DIP_IS_STATIC")
        if self.settings.os in ("Linux", "FreeBSD"):
            self.cpp_info.system_libs = ["m", "pthread"]
        # OpenMP, which libDIP linked privately when shared, is now the
        # consumer's to link. MSVC's /openmp objects name vcomp.lib themselves.
        # (validate() refuses a static build on macOS.)
        if self.options.multithreading and self.settings.compiler == "gcc":
            self.cpp_info.system_libs.append("gomp")
        elif self.options.multithreading and self.settings.compiler == "clang":
            self.cpp_info.system_libs.append("omp")
