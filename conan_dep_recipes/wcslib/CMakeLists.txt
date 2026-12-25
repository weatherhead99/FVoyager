# Builds wcslib's C library from its release tarball (unpacked into src/ next
# to this file) without wcslib's autotools configure, which does not work
# with MSVC. Exported with the Conan recipe (conanfile.py).
#
# What configure would otherwise decide:
# - The flex scanners: the release tarball carries the generated C sources
#   in C/flexed/, so flex is not needed.
# - wcsconfig.h: written below. It is installed, since fitshdr.h and
#   wcstrig.h include it, so it holds only what consumers may see.
# - HAVE_SINCOS and WCSLIB_TLS: private compile definitions.
# Left out: getwcstab.c (needs CFITSIO), the PGPLOT and Fortran parts, the
# utilities and the test programs.

cmake_minimum_required(VERSION 3.15)
project(wcslib LANGUAGES C)

include(CheckFunctionExists)
include(GNUInstallDirs)

if(NOT WCSLIB_VERSION)
  message(FATAL_ERROR "wcslib: set WCSLIB_VERSION (the release, e.g. 8.10)")
endif()

set(_src "${CMAKE_CURRENT_SOURCE_DIR}/src/C")
file(GLOB _sources "${_src}/*.c")
list(FILTER _sources EXCLUDE REGEX "/getwcstab\\.c$")
file(GLOB _flexed "${_src}/flexed/*.c")
if(NOT _flexed)
  message(FATAL_ERROR "wcslib: no flex-generated sources in ${_src}/flexed")
endif()
file(GLOB _headers "${_src}/*.h")

# wcsconfig.h, as configure writes it from wcsconfig.h.in. WCSLIB_INT64:
# long long is 64 bits on every platform this recipe builds for.
set(_config_dir "${CMAKE_CURRENT_BINARY_DIR}/config")
file(WRITE "${_config_dir}/wcsconfig.h.tmp"
"// wcsconfig.h for WCSLIB ${WCSLIB_VERSION}, written by the Conan recipe's
// CMakeLists.txt in place of configure.
#define HAVE_WCSLIB_VERSION
#define WCSLIB_VERSION ${WCSLIB_VERSION}
#define WCSLIB_INT64 long long int
")
configure_file("${_config_dir}/wcsconfig.h.tmp" "${_config_dir}/wcsconfig.h" COPYONLY)

add_library(wcs ${_sources} ${_flexed})
target_include_directories(wcs
  PRIVATE "${_src}" "${_config_dir}"
  INTERFACE "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

# sincos() (glibc): configure checks that it links. wcstrig.h declares it
# itself under HAVE_SINCOS, so it stays out of the installed wcsconfig.h:
# there it would redeclare glibc's sincos in every C++ file that includes
# wcstrig.h.
if(NOT WIN32)
  set(CMAKE_REQUIRED_LIBRARIES m)
endif()
check_function_exists(sincos WCSLIB_HAVE_SINCOS)
unset(CMAKE_REQUIRED_LIBRARIES)
if(WCSLIB_HAVE_SINCOS)
  target_compile_definitions(wcs PRIVATE HAVE_SINCOS)
endif()

if(MSVC)
  # Thread-local storage for wcsprintf.c, as configure picks it.
  # YY_NO_UNISTD_H: the flex scanners include <unistd.h> otherwise.
  # _CRT_DECLARE_NONSTDC_NAMES=0: the CRT's old POSIX names include wcsset(),
  # a wide-string function that clashes with wcslib's wcsset() in C. astropy
  # gets the same by defining __STDC__ when it builds wcslib on Windows.
  target_compile_definitions(wcs PRIVATE
    "WCSLIB_TLS=__declspec(thread)"
    YY_NO_UNISTD_H
    _CRT_SECURE_NO_WARNINGS
    _CRT_DECLARE_NONSTDC_NAMES=0)
else()
  target_compile_definitions(wcs PRIVATE "WCSLIB_TLS=__thread")
endif()

if(NOT WIN32)
  target_link_libraries(wcs PRIVATE m)
endif()

# wcslib's headers mark no exports: a DLL exports every function, so
# consumers call them as usual. Its data (wcs_errmsg[], prj_codes[], ...) is
# exported too, but cannot be reached without __declspec(dllimport), which
# the headers do not give.
set_target_properties(wcs PROPERTIES
  C_STANDARD 99
  WINDOWS_EXPORT_ALL_SYMBOLS ON
  VERSION ${WCSLIB_VERSION})
# libwcs.so.8, as configure names it.
string(REGEX MATCH "^[0-9]+" _major "${WCSLIB_VERSION}")
set_target_properties(wcs PROPERTIES SOVERSION ${_major})

install(TARGETS wcs
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(FILES ${_headers} "${_config_dir}/wcsconfig.h"
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/wcslib)
