import os

from conan import ConanFile
from conan.tools.build import can_run
from conan.tools.cmake import CMake, CMakeToolchain, cmake_layout


class DIPlibTestConan(ConanFile):
    settings = "os", "arch", "compiler", "build_type"
    # CMakeDeps writes DIPlibConfig.cmake, as for FVoyager's conanfile.py.
    generators = "CMakeDeps", "VirtualRunEnv"
    test_type = "explicit"

    def requirements(self):
        self.requires(self.tested_reference_str)

    def layout(self):
        cmake_layout(self)

    def generate(self):
        tc = CMakeToolchain(self)
        # The test fails if DIPlib was meant to have OpenMP but does not: the
        # recipe's own check can't see Conan's llvm-openmp (Apple Clang).
        if self.dependencies["diplib"].options.multithreading:
            tc.preprocessor_definitions["EXPECT_OPENMP"] = 1
        # ... and checks that DIPlib's public definitions arrived.
        if not self.dependencies["diplib"].options.shared:
            tc.preprocessor_definitions["EXPECT_STATIC"] = 1
        if self.dependencies["diplib"].options.stack_trace:
            tc.preprocessor_definitions["EXPECT_STACK_TRACE"] = 1
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()

    def test(self):
        if can_run(self):
            self.run(os.path.join(self.cpp.build.bindir, "test_package"), env="conanrun")
