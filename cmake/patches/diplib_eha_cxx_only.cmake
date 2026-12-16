# PATCH_COMMAND script for DIPlib (run with the DIPlib source tree as the
# working directory).
#
# DIPlib's tools/compiler_flags.cmake does `add_definitions(/EHa)` for MSVC.
# add_definitions() applies non-define flags to every language, so with the
# Ninja generator /EHa also reaches rc.exe and the bundled libtiff's version
# resource fails with "RC1106: invalid option: /EHa". Restrict the flag to C
# and C++. The replacement is idempotent, so re-running the patch step is safe.

set(_file "tools/compiler_flags.cmake")
if(NOT EXISTS "${_file}")
  message(FATAL_ERROR "DIPlib patch: ${_file} not found in ${CMAKE_CURRENT_SOURCE_DIR}")
endif()

file(READ "${_file}" _content)
set(_old "add_definitions(/EHa)")
set(_new "add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:/EHa>)")

string(FIND "${_content}" "${_new}" _already)
if(NOT _already EQUAL -1)
  message(STATUS "DIPlib patch: /EHa already restricted to C/C++")
  return()
endif()

string(FIND "${_content}" "${_old}" _found)
if(_found EQUAL -1)
  message(FATAL_ERROR "DIPlib patch: '${_old}' not found in ${_file}; "
                      "the upstream file changed, so review or drop this patch")
endif()

string(REPLACE "${_old}" "${_new}" _content "${_content}")
file(WRITE "${_file}" "${_content}")
message(STATUS "DIPlib patch: restricted /EHa to C/C++ in ${_file}")
