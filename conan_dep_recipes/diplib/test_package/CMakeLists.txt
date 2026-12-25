cmake_minimum_required(VERSION 3.15)
project(test_package LANGUAGES CXX)

# The same call as cmake/FVDependencies.cmake (FV_DIPLIB_PROVIDER=AUTO/SYSTEM).
find_package(DIPlib 3.5 CONFIG REQUIRED)
message(STATUS "test_package: DIPlib ${DIPlib_VERSION} from ${DIPlib_DIR}")

add_executable(test_package test_package.cpp)
target_link_libraries(test_package PRIVATE DIPlib::DIP)
target_compile_features(test_package PRIVATE cxx_std_20)   # as FVoyager
