# Warning, MSVC object, sanitizer and coverage flags applied to FVoyager's own
# targets only (link fv::warnings).
# Third-party code (FetchContent, imported targets) is not affected.

add_library(fv_warnings INTERFACE)
add_library(fv::warnings ALIAS fv_warnings)

if(MSVC)
  # C4251/C4275: STL members/bases in exported classes. Harmless here, since
  # the app, plugins and libraries must all use the same compiler and runtime.
  target_compile_options(fv_warnings INTERFACE /W4 /permissive- /utf-8 /wd4251 /wd4275)
  # Template-heavy sources (ImageMathKernel.cpp instantiates every pixel type
  # combination) exceed COFF's default 2^16 section limit (error C1128).
  target_compile_options(fv_warnings INTERFACE /bigobj)
  if(FV_WARNINGS_AS_ERRORS)
    target_compile_options(fv_warnings INTERFACE /WX)
  endif()
else()
  target_compile_options(fv_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
  if(FV_WARNINGS_AS_ERRORS)
    target_compile_options(fv_warnings INTERFACE -Werror)
  endif()
endif()

if(WIN32)
  # windows.h (pulled in by ZeroMQ, HDF5, Python) otherwise defines min/max macros.
  target_compile_definitions(fv_warnings INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# --- Checked builds (GCC or Clang; see the linux-checks preset) --------------

option(FV_SANITIZE "Build with AddressSanitizer, UndefinedBehaviorSanitizer and libstdc++'s assertions" OFF)
option(FV_COVERAGE "Record which lines run, for gcovr" OFF)

if((FV_SANITIZE OR FV_COVERAGE) AND NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  message(FATAL_ERROR "FV_SANITIZE and FV_COVERAGE need GCC or Clang.")
endif()

if(FV_SANITIZE)
  # An error stops the program, so that a test cannot pass over it.
  set(_fv_sanitize -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_compile_options(fv_warnings INTERFACE ${_fv_sanitize} -fno-omit-frame-pointer)
  target_compile_definitions(fv_warnings INTERFACE _GLIBCXX_ASSERTIONS)
  target_link_options(fv_warnings INTERFACE ${_fv_sanitize})
endif()

if(FV_COVERAGE)
  # Atomic counters: the tests and the program use threads.
  target_compile_options(fv_warnings INTERFACE --coverage -fprofile-update=atomic)
  target_link_options(fv_warnings INTERFACE --coverage)
endif()
