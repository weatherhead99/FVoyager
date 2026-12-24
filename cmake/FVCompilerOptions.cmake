# Warning and MSVC object flags applied to FVoyager's own targets only (link fv::warnings).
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
