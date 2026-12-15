include(GenerateExportHeader)

set(FV_CORE_GENERATED_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/include")
configure_file(version.h.in "${FV_CORE_GENERATED_INCLUDE}/fv/core/version.h" @ONLY)

add_library(fvcore SHARED
  include/fv/core/BuildInfo.h
  BuildInfo.cpp)
add_library(fv::core ALIAS fvcore)

generate_export_header(fvcore
  BASE_NAME FV_CORE
  EXPORT_FILE_NAME "${FV_CORE_GENERATED_INCLUDE}/fv/core/export.h")

target_include_directories(fvcore PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<BUILD_INTERFACE:${FV_CORE_GENERATED_INCLUDE}>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

# fvcore must never depend on Qt Widgets (headless graph execution, API server).
target_link_libraries(fvcore
  PUBLIC
    Qt6::Core
    fv::diplib
  PRIVATE
    fv::warnings
    fv::proto
    fv::cfitsio
    fv::hdf5
    fv::cppzmq
    fv::python_embed)

set_target_properties(fvcore PROPERTIES
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR})

install(TARGETS fvcore
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
