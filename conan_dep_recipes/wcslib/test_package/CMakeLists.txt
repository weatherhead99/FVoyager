cmake_minimum_required(VERSION 3.15)
project(test_package LANGUAGES CXX)

# The first call cmake/FVDependencies.cmake makes for wcslib.
find_package(wcslib CONFIG REQUIRED)

# C++, as FVoyager's fvcore uses wcslib.
add_executable(test_package test_package.cpp)
target_link_libraries(test_package PRIVATE wcslib::wcslib)
target_compile_features(test_package PRIVATE cxx_std_20)   # as FVoyager
