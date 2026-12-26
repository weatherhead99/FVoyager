include(GenerateExportHeader)

set(FV_CORE_GENERATED_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/include")
configure_file(version.h.in "${FV_CORE_GENERATED_INCLUDE}/fv/core/version.h" @ONLY)

# Shared, as the viewer's plugins need; static only with FV_CORE_STATIC (the
# portable server), so a static Qt Core is never linked twice.
if(FV_CORE_STATIC)
  set(_fv_core_type STATIC)
else()
  set(_fv_core_type SHARED)
endif()
add_library(fvcore ${_fv_core_type}
  include/fv/core/BuildInfo.h
  include/fv/core/ColorMap.h
  include/fv/core/ColorMapFile.h
  include/fv/core/ColorMapLibrary.h
  include/fv/core/Config.h
  include/fv/core/ConfigCli.h
  include/fv/core/Profile.h
  include/fv/core/ProfileLayout.h
  include/fv/core/Display.h
  include/fv/core/Frame.h
  include/fv/core/Geometry.h
  include/fv/core/ImageDocument.h
  include/fv/core/ImageMath.h
  include/fv/core/ImagePlane.h
  include/fv/core/Layout.h
  include/fv/core/Metadata.h
  include/fv/core/Ds9Regions.h
  include/fv/core/Region.h
  include/fv/core/Render.h
  include/fv/core/Roi.h
  include/fv/core/Series.h
  include/fv/core/Table.h
  include/fv/core/Trim.h
  include/fv/core/Wcs.h
  include/fv/core/ViewMemory.h
  include/fv/core/ViewRecord.h
  include/fv/core/World.h
  include/fv/core/Analysis.h
  include/fv/core/Fit.h
  include/fv/core/Fourier.h
  include/fv/core/FrameServer.h
  include/fv/core/Overscan.h
  include/fv/core/Pyramid.h
  include/fv/core/TileSource.h
  include/fv/core/io/ArchonRawFile.h
  include/fv/core/io/FileCache.h
  include/fv/core/io/FilePixels.h
  include/fv/core/io/FitsFile.h
  include/fv/core/io/Hdf5File.h
  include/fv/core/io/HeaderSections.h
  include/fv/core/io/ImageFile.h
  include/fv/core/io/Mosaic.h
  include/fv/core/io/NpyFile.h
  include/fv/core/remote/ArrayCodec.h
  include/fv/core/remote/ConnectionFile.h
  include/fv/core/remote/RemoteApi.h
  include/fv/core/remote/RemoteClient.h
  include/fv/core/remote/RemoteServer.h
  include/fv/core/remote/RemoteTileSource.h
  include/fv/core/remote/TargetStore.h
  PlaneAccess.h
  BuildInfo.cpp
  ColorMap.cpp
  ColorMapFile.cpp
  ColorMapLibrary.cpp
  Config.cpp
  Profile.cpp
  ProfileLayout.cpp
  Display.cpp
  Frame.cpp
  ImageDocument.cpp
  ImageMath.cpp
  ImageMathKernel.cpp
  ImageMathKernel.h
  ImagePlane.cpp
  Layout.cpp
  Metadata.cpp
  Ds9Regions.cpp
  Region.cpp
  Render.cpp
  Roi.cpp
  Table.cpp
  Trim.cpp
  Wcs.cpp
  ViewMemory.cpp
  ViewRecord.cpp
  World.cpp
  Analysis.cpp
  Fit.cpp
  Fourier.cpp
  Series.cpp
  Overscan.cpp
  Pyramid.cpp
  io/ArchonRawFile.cpp
  io/FitsCommon.h
  io/FileCache.cpp
  io/FilePixels.cpp
  io/FitsFile.cpp
  io/FitsTable.cpp
  io/Hdf5File.cpp
  io/HeaderSections.cpp
  io/ImageFile.cpp
  io/Mosaic.cpp
  io/NpyFile.cpp
  remote/ArrayCodec.cpp
  remote/ConnectionFile.cpp
  remote/ProtoConvert.cpp
  remote/ProtoConvert.h
  remote/RemoteClient.cpp
  remote/RemoteServer.cpp
  remote/RemoteTileSource.cpp
  remote/TargetStore.cpp)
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
    fv::tomlplusplus
    fv::exprtk
    fv::ceres)
if(FV_HAVE_WCSLIB)
  target_link_libraries(fvcore PRIVATE fv::wcslib)
  target_compile_definitions(fvcore PRIVATE FV_HAVE_WCSLIB=1)
endif()

if(FV_SANITIZE)
  # Protobuf's headers lay out messages differently under AddressSanitizer
  # than the installed library, built without it, expects. So the sources
  # that include them (and the generated code) do without that one check.
  set_source_files_properties(BuildInfo.cpp remote/ProtoConvert.cpp remote/RemoteClient.cpp remote/RemoteServer.cpp
    PROPERTIES COMPILE_OPTIONS -fno-sanitize=address)
endif()

# Hidden by default, as on Windows: a missing FV_CORE_EXPORT then fails the
# Linux build too, instead of only surfacing on Windows.
set_target_properties(fvcore PROPERTIES
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR}
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)

if(NOT FV_CORE_STATIC)
  install(TARGETS fvcore
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
else()
  # Static: FV_CORE_EXPORT must expand to nothing, in fvcore and its users;
  # nothing to install, the server holds it all.
  target_compile_definitions(fvcore PUBLIC FV_CORE_STATIC_DEFINE)
endif()
