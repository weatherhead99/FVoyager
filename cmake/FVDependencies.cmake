# Locates every third-party dependency and exposes each one under a stable
# fv::<name> target, so the rest of the build never cares whether it came from
# a distro package (Linux), Conan (Windows) or FetchContent.
#
#   fv::diplib  fv::cfitsio  fv::hdf5  fv::zmq  fv::cppzmq  fv::protobuf  fv::tomlplusplus  fv::exprtk
#   fv::pybind11  Qwt via fv::qwt  (Qt and Python are used directly as Qt6::* and Python::Python)

include(FetchContent)
find_package(PkgConfig QUIET)
if(NOT PkgConfig_FOUND AND NOT WIN32)
  message(STATUS "FVoyager: pkg-config not found; falling back to plain header/library search")
endif()

# fv_collect_missing_link_files(<target> <out-var>)
# Walks <target>'s link interface (recursing into other targets) and returns
# every absolute library path that does not exist on disk. Package configs
# often bake in absolute paths to *their* dependencies (e.g. cfitsio exports
# /usr/lib64/libcurl.so); if that dependency's -devel package is missing, the
# failure would otherwise only surface at link time as "No rule to make target".
function(fv_collect_missing_link_files target out)
  set(missing "")
  set(pending ${target})
  set(visited "")
  while(pending)
    list(POP_FRONT pending current)
    if(current IN_LIST visited)
      continue()
    endif()
    list(APPEND visited ${current})
    get_target_property(aliased ${current} ALIASED_TARGET)
    if(aliased)
      list(APPEND pending ${aliased})
      continue()
    endif()
    set(entries "")
    foreach(prop INTERFACE_LINK_LIBRARIES IMPORTED_LOCATION)
      get_target_property(value ${current} ${prop})
      if(value)
        list(APPEND entries ${value})
      endif()
    endforeach()
    foreach(entry IN LISTS entries)
      if(entry MATCHES "\\$<")          # generator expression: can't evaluate here
        continue()
      elseif(TARGET ${entry})
        list(APPEND pending ${entry})
      elseif(IS_ABSOLUTE "${entry}" AND NOT EXISTS "${entry}")
        list(APPEND missing "${entry}")
      endif()
    endforeach()
  endwhile()
  list(REMOVE_DUPLICATES missing)
  set(${out} "${missing}" PARENT_SCOPE)
endfunction()

# fv_dependency_target(<name> CANDIDATES <target>...)
# Creates fv::<name> linking the first candidate target that exists, after
# checking that every library file it would pull in is actually installed.
function(fv_dependency_target name)
  cmake_parse_arguments(ARG "" "" "CANDIDATES" ${ARGN})
  foreach(candidate IN LISTS ARG_CANDIDATES)
    if(TARGET ${candidate})
      fv_collect_missing_link_files(${candidate} missing)
      if(missing)
        list(JOIN missing "\n    " missing_text)
        set(hint "")
        if(missing MATCHES "libcurl")
          string(APPEND hint "\nlibcurl's development files are missing: install libcurl-devel "
                             "(openSUSE/Fedora) or libcurl4-openssl-dev (Debian/Ubuntu).")
        endif()
        message(FATAL_ERROR
          "FVoyager: '${name}' was found as ${candidate}, but it links against files that do not exist:\n"
          "    ${missing_text}\n"
          "Install the development package that provides them, then re-run CMake.${hint}")
      endif()
      add_library(fv_dep_${name} INTERFACE)
      target_link_libraries(fv_dep_${name} INTERFACE ${candidate})
      add_library(fv::${name} ALIAS fv_dep_${name})
      message(STATUS "FVoyager: ${name} -> ${candidate}")
      return()
    endif()
  endforeach()
  message(FATAL_ERROR
    "FVoyager: no usable target found for '${name}' (tried: ${ARG_CANDIDATES}).\n"
    "Install the development package, or on Windows run 'conan install' first (see docs/BUILDING.md).")
endfunction()

# fv_any_target(<out-var> <target>...): TRUE if any of the targets exists.
function(fv_any_target out)
  foreach(candidate IN LISTS ARGN)
    if(TARGET ${candidate})
      set(${out} TRUE PARENT_SCOPE)
      return()
    endif()
  endforeach()
  set(${out} FALSE PARENT_SCOPE)
endfunction()

# A package's CMake config was found but defines none of the target names we
# know: list what it did define so the candidate list can be extended.
function(fv_report_unknown_targets package config_dir)
  get_directory_property(imported IMPORTED_TARGETS)
  message(STATUS "FVoyager: ${package} config in '${config_dir}' defines none of the "
                 "expected targets; imported targets so far: ${imported}. Trying other lookups.")
endfunction()

# fv_find_plain_library(<target> HEADER <h> NAMES <lib>... [PATH_SUFFIXES <dir>...])
# Last-resort lookup by header + library file, for packages without a CMake
# config and when pkg-config is unavailable. Creates IMPORTED target <target>.
function(fv_find_plain_library target)
  cmake_parse_arguments(ARG "" "HEADER" "NAMES;PATH_SUFFIXES" ${ARGN})
  if(TARGET ${target})
    return()
  endif()
  string(MAKE_C_IDENTIFIER "${target}" var)
  find_path(${var}_INCLUDE_DIR NAMES ${ARG_HEADER} PATH_SUFFIXES ${ARG_PATH_SUFFIXES})
  find_library(${var}_LIBRARY NAMES ${ARG_NAMES})
  if(${var}_INCLUDE_DIR AND ${var}_LIBRARY)
    add_library(${target} UNKNOWN IMPORTED)
    set_target_properties(${target} PROPERTIES
      IMPORTED_LOCATION "${${var}_LIBRARY}"
      INTERFACE_INCLUDE_DIRECTORIES "${${var}_INCLUDE_DIR}")
    message(STATUS "FVoyager: found ${ARG_HEADER} in ${${var}_INCLUDE_DIR}, library ${${var}_LIBRARY}")
  else()
    message(STATUS "FVoyager: plain lookup failed: ${ARG_HEADER} -> '${${var}_INCLUDE_DIR}', ${ARG_NAMES} -> '${${var}_LIBRARY}'")
  endif()
endfunction()

# --- Qt + Qwt ----------------------------------------------------------------

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)

find_package(Qwt 6.2 REQUIRED)   # config (Conan) or cmake/FindQwt.cmake (distro)
fv_dependency_target(qwt CANDIDATES Qwt::Qwt qwt::qwt)

# --- CFITSIO -----------------------------------------------------------------

# Upstream CFITSIO's CMake build exports CFITSIO::cfitsio; Conan generates
# cfitsio::cfitsio.
set(_fv_cfitsio_config_targets CFITSIO::cfitsio cfitsio::cfitsio CFITSIO::CFITSIO cfitsio)
find_package(cfitsio CONFIG QUIET)
fv_any_target(_fv_have_cfitsio ${_fv_cfitsio_config_targets})
if(cfitsio_FOUND AND NOT _fv_have_cfitsio)
  fv_report_unknown_targets(cfitsio "${cfitsio_DIR}")
endif()
if(NOT _fv_have_cfitsio AND PkgConfig_FOUND)
  pkg_check_modules(CFITSIO_PC QUIET IMPORTED_TARGET cfitsio)
endif()
if(NOT _fv_have_cfitsio AND NOT TARGET PkgConfig::CFITSIO_PC)
  fv_find_plain_library(fv_cfitsio_plain HEADER fitsio.h NAMES cfitsio PATH_SUFFIXES cfitsio)
endif()
fv_dependency_target(cfitsio CANDIDATES
  ${_fv_cfitsio_config_targets} PkgConfig::CFITSIO_PC fv_cfitsio_plain)

# --- wcslib (optional) -------------------------------------------------------
# World coordinates from FITS headers (docs/DESIGN.md §3). FV_WCSLIB: AUTO
# (use it if found), ON (fail without it), OFF (never). Without it,
# FV_HAVE_WCSLIB is off and headers give no WCS.

set(FV_WCSLIB AUTO CACHE STRING "Use wcslib for FITS header WCS: AUTO, ON or OFF")
set_property(CACHE FV_WCSLIB PROPERTY STRINGS AUTO ON OFF)
set(FV_HAVE_WCSLIB OFF)
if(NOT FV_WCSLIB STREQUAL "OFF")
  set(_fv_wcslib_config_targets wcslib::wcslib wcslib::wcs wcslib)
  find_package(wcslib CONFIG QUIET)
  fv_any_target(_fv_have_wcslib ${_fv_wcslib_config_targets})
  if(NOT _fv_have_wcslib AND PkgConfig_FOUND)
    pkg_check_modules(WCSLIB_PC QUIET IMPORTED_TARGET wcslib)
  endif()
  if(NOT _fv_have_wcslib AND NOT TARGET PkgConfig::WCSLIB_PC)
    fv_find_plain_library(fv_wcslib_plain HEADER wcslib/wcs.h NAMES wcs wcslib)
  endif()
  fv_any_target(_fv_found_wcslib ${_fv_wcslib_config_targets} PkgConfig::WCSLIB_PC fv_wcslib_plain)
  if(_fv_found_wcslib)
    fv_dependency_target(wcslib CANDIDATES
      ${_fv_wcslib_config_targets} PkgConfig::WCSLIB_PC fv_wcslib_plain)
    set(FV_HAVE_WCSLIB ON)
  elseif(FV_WCSLIB STREQUAL "ON")
    message(FATAL_ERROR "FVoyager: FV_WCSLIB=ON but wcslib was not found. Install wcslib-devel "
                        "(openSUSE/Fedora) or wcslib-dev (Debian/Ubuntu), or set FV_WCSLIB=AUTO.")
  else()
    message(STATUS "FVoyager: wcslib not found; FITS headers will give no world coordinates")
  endif()
endif()

# --- toml++ (header-only) ----------------------------------------------------
# Instrument profiles (docs/DESIGN.md §3). Upstream's CMake config and Conan
# both define tomlplusplus::tomlplusplus; the distro package
# (tomlplusplus-devel) installs that config and a pkg-config file.
set(_fv_toml_config_targets tomlplusplus::tomlplusplus)
find_package(tomlplusplus CONFIG QUIET)
fv_any_target(_fv_have_toml ${_fv_toml_config_targets})
if(NOT _fv_have_toml AND PkgConfig_FOUND)
  pkg_check_modules(TOMLPP_PC QUIET IMPORTED_TARGET tomlplusplus)
endif()
if(NOT _fv_have_toml AND NOT TARGET PkgConfig::TOMLPP_PC)
  find_path(FV_TOMLPP_INCLUDE_DIR toml++/toml.hpp)
  if(FV_TOMLPP_INCLUDE_DIR)
    add_library(fv_tomlplusplus_plain INTERFACE IMPORTED)
    set_target_properties(fv_tomlplusplus_plain PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${FV_TOMLPP_INCLUDE_DIR}")
  else()
    message(FATAL_ERROR "FVoyager: toml++ not found. Install tomlplusplus-devel (openSUSE), "
                        "or on Windows run 'conan install' first (see docs/BUILDING.md).")
  endif()
endif()
fv_dependency_target(tomlplusplus CANDIDATES
  ${_fv_toml_config_targets} PkgConfig::TOMLPP_PC fv_tomlplusplus_plain)

# --- ExprTk (one header) -----------------------------------------------------
# Image Math's per-pixel expressions (docs/DESIGN.md §7). Few distros package
# it: an installed exprtk.hpp (Conan's exprtk, or a distro's) is used if
# found, else the header is fetched at a pinned tag.
set(FV_EXPRTK_GIT_TAG 0.0.3 CACHE STRING "ExprTk tag fetched when not installed")
find_path(FV_EXPRTK_INCLUDE_DIR exprtk.hpp)
if(NOT FV_EXPRTK_INCLUDE_DIR)
  FetchContent_Declare(exprtk
    GIT_REPOSITORY https://github.com/ArashPartow/exprtk.git
    GIT_TAG ${FV_EXPRTK_GIT_TAG}
    GIT_SHALLOW TRUE
    SOURCE_SUBDIR do-not-configure)   # the header only
  FetchContent_MakeAvailable(exprtk)
  set(FV_EXPRTK_INCLUDE_DIR "${exprtk_SOURCE_DIR}" CACHE PATH "Directory of exprtk.hpp" FORCE)
endif()
add_library(fv_dep_exprtk INTERFACE)
target_include_directories(fv_dep_exprtk SYSTEM INTERFACE "${FV_EXPRTK_INCLUDE_DIR}")
add_library(fv::exprtk ALIAS fv_dep_exprtk)

# --- Ceres Solver ------------------------------------------------------------
# Histogram fitting (docs/DESIGN.md §7). Upstream's CMake config (the distro
# package, libceres-devel on openSUSE) and Conan's ceres-solver both
# define Ceres::ceres; it brings Eigen with it.
find_package(Ceres CONFIG QUIET)
if(NOT TARGET Ceres::ceres AND NOT TARGET ceres)
  message(FATAL_ERROR "FVoyager: Ceres Solver not found. Install libceres-devel (openSUSE, from the science repository), "
                      "or on Windows run 'conan install' first (see docs/BUILDING.md).")
endif()
fv_dependency_target(ceres CANDIDATES Ceres::ceres ceres)

# --- HDF5 (C and C++ APIs) ---------------------------------------------------

find_package(HDF5 REQUIRED COMPONENTS C CXX)
fv_dependency_target(hdf5_c   CANDIDATES hdf5::hdf5     hdf5::hdf5-shared     hdf5-shared     HDF5::C   HDF5::HDF5)
fv_dependency_target(hdf5_cpp CANDIDATES hdf5::hdf5_cpp hdf5::hdf5_cpp-shared hdf5_cpp-shared HDF5::CXX HDF5::HDF5)
add_library(fv_dep_hdf5 INTERFACE)
target_link_libraries(fv_dep_hdf5 INTERFACE fv::hdf5_cpp fv::hdf5_c)
add_library(fv::hdf5 ALIAS fv_dep_hdf5)

# --- ZeroMQ + cppzmq ---------------------------------------------------------

set(_fv_zmq_config_targets libzmq libzmq-static ZeroMQ::libzmq)
find_package(ZeroMQ CONFIG QUIET)
fv_any_target(_fv_have_zmq ${_fv_zmq_config_targets})
if(ZeroMQ_FOUND AND NOT _fv_have_zmq)
  fv_report_unknown_targets(ZeroMQ "${ZeroMQ_DIR}")
endif()
if(NOT _fv_have_zmq AND PkgConfig_FOUND)
  pkg_check_modules(LIBZMQ_PC QUIET IMPORTED_TARGET libzmq)
endif()
if(NOT _fv_have_zmq AND NOT TARGET PkgConfig::LIBZMQ_PC)
  fv_find_plain_library(fv_zmq_plain HEADER zmq.h NAMES zmq libzmq)
endif()
fv_dependency_target(zmq CANDIDATES
  ${_fv_zmq_config_targets} PkgConfig::LIBZMQ_PC fv_zmq_plain)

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
# milestone 8.

find_package(Python 3.10 REQUIRED COMPONENTS Interpreter Development.Embed)

# Make pybind11 use the Python found above. Left to itself, pybind11 2.x
# runs its own older search (FindPythonLibsNew) from `python3` on PATH,
# which can be another version than FindPython's (it prefers the newest):
# with python3 -> 3.13 and 3.14 installed, the build got 3.13's include
# directory, without Python.h when only 3.14's headers are installed.
set(PYBIND11_FINDPYTHON ON)

# FV_PYBIND11_PROVIDER selects where pybind11 comes from, as for DIPlib below:
#   AUTO   - installed pybind11 (distro package, Conan) if found, else fetch it
#   SYSTEM - installed pybind11 only; fail if not found
#   FETCH  - always fetch the pinned version, ignoring any install
# An installed pybind11 is located through its pybind11Config.cmake; use
# CMAKE_PREFIX_PATH or pybind11_DIR for non-standard prefixes.
set(FV_PYBIND11_PROVIDER "AUTO" CACHE STRING "Where pybind11 comes from: AUTO, SYSTEM or FETCH")
set_property(CACHE FV_PYBIND11_PROVIDER PROPERTY STRINGS AUTO SYSTEM FETCH)
set(FV_PYBIND11_MIN_VERSION "2.13" CACHE STRING "Minimum installed pybind11 version accepted (AUTO/SYSTEM)")
set(FV_PYBIND11_GIT_TAG "v2.13.6" CACHE STRING "pybind11 git tag fetched (AUTO fallback/FETCH)")

string(TOUPPER "${FV_PYBIND11_PROVIDER}" _fv_pybind11_provider)
if(NOT _fv_pybind11_provider MATCHES "^(AUTO|SYSTEM|FETCH)$")
  message(FATAL_ERROR "FV_PYBIND11_PROVIDER must be AUTO, SYSTEM or FETCH (got '${FV_PYBIND11_PROVIDER}')")
endif()

if(_fv_pybind11_provider STREQUAL "SYSTEM")
  find_package(pybind11 ${FV_PYBIND11_MIN_VERSION} CONFIG REQUIRED)
elseif(_fv_pybind11_provider STREQUAL "AUTO")
  find_package(pybind11 ${FV_PYBIND11_MIN_VERSION} CONFIG QUIET)
endif()

if(pybind11_FOUND)
  message(STATUS "FVoyager: using installed pybind11 ${pybind11_VERSION} from ${pybind11_DIR}")
else()
  if(_fv_pybind11_provider STREQUAL "AUTO")
    message(STATUS "FVoyager: no installed pybind11 >= ${FV_PYBIND11_MIN_VERSION} found; "
                   "fetching pybind11 ${FV_PYBIND11_GIT_TAG}")
  else()
    message(STATUS "FVoyager: fetching pybind11 ${FV_PYBIND11_GIT_TAG} (FV_PYBIND11_PROVIDER=FETCH)")
  endif()
  # No FIND_PACKAGE_ARGS: the installed-package decision was made above.
  FetchContent_Declare(pybind11
    GIT_REPOSITORY https://github.com/pybind/pybind11.git
    GIT_TAG ${FV_PYBIND11_GIT_TAG}
    GIT_SHALLOW TRUE
    SYSTEM)
  FetchContent_MakeAvailable(pybind11)
endif()

# Only pybind11's headers: targets that need libpython link Python::Python
# themselves. pybind11::embed would be the two together, but some distro
# packages don't seem to define pybind11::embed for some reason.
fv_dependency_target(pybind11 CANDIDATES pybind11::headers pybind11::pybind11)

# --- DIPlib ------------------------------------------------------------------
# FV_DIPLIB_PROVIDER selects where DIPlib comes from:
#   AUTO   - installed DIPlib (e.g. distro package) if found, else build from source
#   SYSTEM - installed DIPlib only; fail if not found
#   FETCH  - always build the pinned version from source, ignoring any install
# An installed DIPlib is located through its DIPlibConfig.cmake (target
# DIPlib::DIP); use CMAKE_PREFIX_PATH or DIPlib_DIR for non-standard prefixes.
# A Conan recipe for DIPlib is a planned follow-up.

set(FV_DIPLIB_PROVIDER "AUTO" CACHE STRING "Where DIPlib comes from: AUTO, SYSTEM or FETCH")
set_property(CACHE FV_DIPLIB_PROVIDER PROPERTY STRINGS AUTO SYSTEM FETCH)
set(FV_DIPLIB_MIN_VERSION "3.5" CACHE STRING "Minimum installed DIPlib version accepted (AUTO/SYSTEM)")
set(FV_DIPLIB_GIT_TAG "3.6.1" CACHE STRING "DIPlib git tag built from source (AUTO fallback/FETCH)")

string(TOUPPER "${FV_DIPLIB_PROVIDER}" _fv_diplib_provider)
if(NOT _fv_diplib_provider MATCHES "^(AUTO|SYSTEM|FETCH)$")
  message(FATAL_ERROR "FV_DIPLIB_PROVIDER must be AUTO, SYSTEM or FETCH (got '${FV_DIPLIB_PROVIDER}')")
endif()

if(_fv_diplib_provider STREQUAL "SYSTEM")
  find_package(DIPlib ${FV_DIPLIB_MIN_VERSION} CONFIG REQUIRED)
elseif(_fv_diplib_provider STREQUAL "AUTO")
  find_package(DIPlib ${FV_DIPLIB_MIN_VERSION} CONFIG QUIET)
endif()

if(TARGET DIPlib::DIP)
  message(STATUS "FVoyager: using installed DIPlib ${DIPlib_VERSION} from ${DIPlib_DIR}")
else()
  if(_fv_diplib_provider STREQUAL "AUTO")
    message(STATUS "FVoyager: no installed DIPlib >= ${FV_DIPLIB_MIN_VERSION} found; "
                   "building DIPlib ${FV_DIPLIB_GIT_TAG} from source")
  else()
    message(STATUS "FVoyager: building DIPlib ${FV_DIPLIB_GIT_TAG} from source (FV_DIPLIB_PROVIDER=FETCH)")
  endif()

  set(DIP_SHARED_LIBRARY  ON  CACHE BOOL "Build DIPlib as a shared library")
  set(DIP_BUILD_PYDIP     OFF CACHE BOOL "PyDIP (enabled in milestone 8)")
  set(DIP_BUILD_DIPVIEWER OFF CACHE BOOL "DIPviewer (not used)")
  set(DIP_BUILD_JAVAIO    OFF CACHE BOOL "DIPjavaio (not used)")
  set(DIP_BUILD_DIPIMAGE  OFF CACHE BOOL "DIPimage MATLAB toolbox (not used)")
  set(DIP_ENABLE_DOCTEST  OFF CACHE BOOL "DIPlib unit tests")

  # Older third-party CMakeLists may declare cmake_minimum_required < 3.5,
  # which CMake 4 rejects outright.
  set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

  # No FIND_PACKAGE_ARGS: the installed-package decision was made above.
  # PATCH_COMMAND: DIPlib's add_definitions(/EHa) leaks into rc.exe under
  # Ninja (RC1106); the script limits it to C/C++. See the script for details.
  FetchContent_Declare(DIPlib
    GIT_REPOSITORY https://github.com/DIPlib/diplib.git
    GIT_TAG ${FV_DIPLIB_GIT_TAG}
    GIT_SHALLOW TRUE
    PATCH_COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_LIST_DIR}/patches/diplib_eha_cxx_only.cmake
    SYSTEM)
  FetchContent_MakeAvailable(DIPlib)
  # DIPlib installs its library to a fixed lib/ (bin/ on Windows), not
  # GNUInstallDirs' LIBDIR (lib64/ on some distributions), where FVoyager's
  # libraries are and where their RPATHs look. Install it there as well.
  if(NOT WIN32)
    install(TARGETS DIP LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}")
  endif()
endif()

fv_dependency_target(diplib CANDIDATES DIPlib::DIP DIP)
