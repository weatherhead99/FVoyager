# Locates every third-party dependency and exposes each one under a stable
# fv::<name> target, so the rest of the build never cares whether it came from
# a distro package (Linux), Conan (Windows) or FetchContent.
#
#   fv::diplib  fv::cfitsio  fv::hdf5  fv::zmq  fv::cppzmq  fv::protobuf
#   fv::python_embed  Qwt via fv::qwt  (Qt is used directly as Qt6::*)

include(FetchContent)
find_package(PkgConfig QUIET)

# fv_dependency_target(<name> CANDIDATES <target>...)
# Creates fv::<name> linking the first candidate target that exists.
function(fv_dependency_target name)
  cmake_parse_arguments(ARG "" "" "CANDIDATES" ${ARGN})
  foreach(candidate IN LISTS ARG_CANDIDATES)
    if(TARGET ${candidate})
      add_library(fv_dep_${name} INTERFACE)
      target_link_libraries(fv_dep_${name} INTERFACE ${candidate})
      add_library(fv::${name} ALIAS fv_dep_${name})
      message(STATUS "FVoyager: ${name} -> ${candidate}")
      return()
    endif()
  endforeach()
  message(FATAL_ERROR
    "FVoyager: no usable target found for '${name}' (tried: ${ARG_CANDIDATES}).\n"
    "Install the development package, or on Windows run 'conan install' first (see README.md).")
endfunction()

# --- Qt + Qwt ----------------------------------------------------------------

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)

find_package(Qwt 6.2 REQUIRED)   # config (Conan) or cmake/FindQwt.cmake (distro)
fv_dependency_target(qwt CANDIDATES Qwt::Qwt qwt::qwt)

# --- CFITSIO -----------------------------------------------------------------

find_package(cfitsio CONFIG QUIET)
if(NOT cfitsio_FOUND AND PkgConfig_FOUND)
  pkg_check_modules(CFITSIO_PC QUIET IMPORTED_TARGET cfitsio)
endif()
fv_dependency_target(cfitsio CANDIDATES cfitsio::cfitsio CFITSIO::CFITSIO cfitsio PkgConfig::CFITSIO_PC)

# --- HDF5 (C and C++ APIs) ---------------------------------------------------

find_package(HDF5 REQUIRED COMPONENTS C CXX)
fv_dependency_target(hdf5_c   CANDIDATES hdf5::hdf5     hdf5::hdf5-shared     hdf5-shared     HDF5::C   HDF5::HDF5)
fv_dependency_target(hdf5_cpp CANDIDATES hdf5::hdf5_cpp hdf5::hdf5_cpp-shared hdf5_cpp-shared HDF5::CXX HDF5::HDF5)
add_library(fv_dep_hdf5 INTERFACE)
target_link_libraries(fv_dep_hdf5 INTERFACE fv::hdf5_cpp fv::hdf5_c)
add_library(fv::hdf5 ALIAS fv_dep_hdf5)

# --- ZeroMQ + cppzmq ---------------------------------------------------------

find_package(ZeroMQ CONFIG QUIET)
if(NOT ZeroMQ_FOUND AND PkgConfig_FOUND)
  pkg_check_modules(LIBZMQ_PC QUIET IMPORTED_TARGET libzmq)
endif()
fv_dependency_target(zmq CANDIDATES libzmq libzmq-static ZeroMQ::libzmq PkgConfig::LIBZMQ_PC)

# cppzmq is header-only. Its CMake config needs libzmq's CMake config, which
# several distros omit, so fall back to the bare header, then to fetching it.
find_package(cppzmq CONFIG QUIET)
add_library(fv_dep_cppzmq INTERFACE)
if(TARGET cppzmq)
  target_link_libraries(fv_dep_cppzmq INTERFACE cppzmq)
elseif(TARGET cppzmq-static)
  target_link_libraries(fv_dep_cppzmq INTERFACE cppzmq-static)
else()
  find_path(FV_CPPZMQ_INCLUDE_DIR zmq.hpp)
  if(NOT FV_CPPZMQ_INCLUDE_DIR)
    FetchContent_Declare(cppzmq
      GIT_REPOSITORY https://github.com/zeromq/cppzmq.git
      GIT_TAG v4.10.0
      GIT_SHALLOW TRUE
      SOURCE_SUBDIR do-not-configure)   # headers only, skip its CMakeLists
    FetchContent_MakeAvailable(cppzmq)
    set(FV_CPPZMQ_INCLUDE_DIR "${cppzmq_SOURCE_DIR}")
  endif()
  target_include_directories(fv_dep_cppzmq SYSTEM INTERFACE "${FV_CPPZMQ_INCLUDE_DIR}")
endif()
target_link_libraries(fv_dep_cppzmq INTERFACE fv::zmq)
add_library(fv::cppzmq ALIAS fv_dep_cppzmq)

# --- Protobuf ----------------------------------------------------------------

find_package(Protobuf CONFIG QUIET)
if(NOT Protobuf_FOUND)
  find_package(Protobuf REQUIRED)
endif()
fv_dependency_target(protobuf CANDIDATES protobuf::libprotobuf)
if(NOT TARGET protobuf::protoc)
  message(FATAL_ERROR "FVoyager: found libprotobuf but not the protoc compiler (protobuf::protoc).")
endif()

# --- Python (embedded) + pybind11 --------------------------------------------
# Milestone 1 only compiles against Python; the bundled interpreter arrives in
# milestone 6.

find_package(Python 3.10 REQUIRED COMPONENTS Interpreter Development.Embed)

FetchContent_Declare(pybind11
  GIT_REPOSITORY https://github.com/pybind/pybind11.git
  GIT_TAG v2.13.6
  GIT_SHALLOW TRUE
  SYSTEM
  FIND_PACKAGE_ARGS CONFIG)
FetchContent_MakeAvailable(pybind11)
fv_dependency_target(python_embed CANDIDATES pybind11::embed)

# --- DIPlib ------------------------------------------------------------------
# Uses an installed DIPlib (DIPlibConfig.cmake) if present, otherwise builds it
# from source. A Conan recipe for DIPlib is a planned follow-up.

set(FV_DIPLIB_GIT_TAG "3.6.1" CACHE STRING "DIPlib git tag to fetch when no installed DIPlib is found")

set(DIP_SHARED_LIBRARY  ON  CACHE BOOL "Build DIPlib as a shared library")
set(DIP_BUILD_PYDIP     OFF CACHE BOOL "PyDIP (enabled in milestone 6)")
set(DIP_BUILD_DIPVIEWER OFF CACHE BOOL "DIPviewer (not used)")
set(DIP_BUILD_JAVAIO    OFF CACHE BOOL "DIPjavaio (not used)")
set(DIP_BUILD_DIPIMAGE  OFF CACHE BOOL "DIPimage MATLAB toolbox (not used)")
set(DIP_ENABLE_DOCTEST  OFF CACHE BOOL "DIPlib unit tests")

# Older third-party CMakeLists may declare cmake_minimum_required < 3.5,
# which CMake 4 rejects outright.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

FetchContent_Declare(DIPlib
  GIT_REPOSITORY https://github.com/DIPlib/diplib.git
  GIT_TAG ${FV_DIPLIB_GIT_TAG}
  GIT_SHALLOW TRUE
  SYSTEM
  FIND_PACKAGE_ARGS CONFIG)
FetchContent_MakeAvailable(DIPlib)
fv_dependency_target(diplib CANDIDATES DIPlib::DIP DIP)
