add_executable(test_core_buildinfo test_core_buildinfo.cpp)
target_link_libraries(test_core_buildinfo PRIVATE fv::core fv::warnings)
add_test(NAME core.buildinfo COMMAND test_core_buildinfo)

# Image model, metadata, colour maps, stretches, levels, rendering.
add_executable(test_display test_display.cpp testing.h)
target_link_libraries(test_display PRIVATE fv::core fv::warnings)
add_test(NAME core.display COMMAND test_display)

# Pixel values, histograms and line profiles of frames.
add_executable(test_analysis test_analysis.cpp testing.h)
target_link_libraries(test_analysis PRIVATE fv::core fv::warnings)
add_test(NAME core.analysis COMMAND test_analysis)

# Fitting models to histograms (Ceres).
add_executable(test_fit test_fit.cpp testing.h)
target_link_libraries(test_fit PRIVATE fv::core fv::warnings)
add_test(NAME core.fit COMMAND test_fit)

# Fourier transforms of frames and series.
add_executable(test_fourier test_fourier.cpp testing.h)
target_link_libraries(test_fourier PRIVATE fv::core fv::warnings)
add_test(NAME core.fourier COMMAND test_fourier)

add_executable(test_series test_series.cpp testing.h)
target_link_libraries(test_series PRIVATE fv::core fv::warnings)
add_test(NAME core.series COMMAND test_series)

# Overscan (bias) models and subtraction.
add_executable(test_overscan test_overscan.cpp testing.h)
target_link_libraries(test_overscan PRIVATE fv::core fv::warnings)
add_test(NAME core.overscan COMMAND test_overscan)

# Trimming frames by regions (show only / cut off).
add_executable(test_pyramid test_pyramid.cpp testing.h)
target_link_libraries(test_pyramid PRIVATE fv::core fv::warnings)
add_test(NAME core.pyramid COMMAND test_pyramid)

add_executable(test_trim test_trim.cpp testing.h)
target_link_libraries(test_trim PRIVATE fv::core fv::warnings)
add_test(NAME core.trim COMMAND test_trim)

# Image Math: expressions over images (tokens, broadcasting, reductions, layers).
add_executable(test_math test_math.cpp testing.h)
target_link_libraries(test_math PRIVATE fv::core fv::warnings)
add_test(NAME core.math COMMAND test_math)

# Regions in ds9's shapes: bounds, layer transforms, which can be ROIs.
add_executable(test_region test_region.cpp testing.h)
target_link_libraries(test_region PRIVATE fv::core fv::warnings)
add_test(NAME core.region COMMAND test_region)

# ds9 region files: reading and writing, image, physical and sky coordinates.
add_executable(test_ds9_regions test_ds9_regions.cpp testing.h)
target_link_libraries(test_ds9_regions PRIVATE fv::core fv::warnings)
add_test(NAME core.ds9_regions COMMAND test_ds9_regions)

# Plugin logic in plain C++, compiled from the plugins' sources. Plugins belong
# to the viewer, so FV_BUILD_VIEWER=OFF (the headless and portable server
# builds) leaves these out with them.
if(FV_BUILD_VIEWER)
  # SpaceNavigator plugin: 3Dconnexion HID reports (Windows raw input), tested everywhere.
  add_executable(test_spacenav_hid test_spacenav_hid.cpp ${PROJECT_SOURCE_DIR}/plugins/spacenav/HidReports.cpp)
  target_include_directories(test_spacenav_hid PRIVATE ${PROJECT_SOURCE_DIR}/plugins/spacenav)
  target_link_libraries(test_spacenav_hid PRIVATE fv::warnings)
  add_test(NAME plugins.spacenav_hid COMMAND test_spacenav_hid)

  # CCD Regions plugin: the readout layout from prescan, image size, binning and corner.
  add_executable(test_ccd_layout test_ccd_layout.cpp testing.h ${PROJECT_SOURCE_DIR}/plugins/ccdregions/CcdLayout.cpp)
  target_include_directories(test_ccd_layout PRIVATE ${PROJECT_SOURCE_DIR}/plugins/ccdregions)
  target_link_libraries(test_ccd_layout PRIVATE fv::core fv::warnings)
  add_test(NAME plugins.ccd_layout COMMAND test_ccd_layout)

  # Archon plugin: .acf parsing, tap lines, the frame layout and tap extraction.
  add_executable(test_archon test_archon.cpp testing.h ${PROJECT_SOURCE_DIR}/plugins/archon/ArchonConfig.cpp)
  target_include_directories(test_archon PRIVATE ${PROJECT_SOURCE_DIR}/plugins/archon)
  target_link_libraries(test_archon PRIVATE fv::warnings)
  add_test(NAME plugins.archon COMMAND test_archon)
endif()

# FITS reading; links CFITSIO directly to write its own test files.
add_executable(test_fits test_fits.cpp testing.h)
target_link_libraries(test_fits PRIVATE fv::core fv::cfitsio fv::warnings)
add_test(NAME core.fits COMMAND test_fits)

# NumPy .npy reading; writes its own test files byte by byte.
add_executable(test_npy test_npy.cpp testing.h)
target_link_libraries(test_npy PRIVATE fv::core fv::warnings)
add_test(NAME core.npy COMMAND test_npy)

# World coordinates from FITS headers (wcslib; without it, only the refusals).
add_executable(test_wcs test_wcs.cpp testing.h)
target_link_libraries(test_wcs PRIVATE fv::core fv::warnings)
add_test(NAME core.wcs COMMAND test_wcs)

# A frame's world coordinates: set by hand, profile, header WCS, mosaics.
add_executable(test_world test_world.cpp testing.h)
target_link_libraries(test_world PRIVATE fv::core fv::warnings)
add_test(NAME core.world COMMAND test_world)

add_executable(test_view_record test_view_record.cpp testing.h)
target_link_libraries(test_view_record PRIVATE fv::core fv::warnings)
add_test(NAME core.view_record COMMAND test_view_record)

add_executable(test_view_memory test_view_memory.cpp testing.h)
target_link_libraries(test_view_memory PRIVATE fv::core fv::warnings)
add_test(NAME core.view_memory COMMAND test_view_memory)

add_executable(test_colormap_file test_colormap_file.cpp testing.h)
target_link_libraries(test_colormap_file PRIVATE fv::core fv::warnings)
add_test(NAME core.colormap_file COMMAND test_colormap_file)

# Archon GUI .raw frames; writes its own test files byte by byte.
add_executable(test_archon_raw test_archon_raw.cpp testing.h)
target_link_libraries(test_archon_raw PRIVATE fv::core fv::warnings)
add_test(NAME core.archon_raw COMMAND test_archon_raw)

# HDF5 and MATLAB v7.3 reading; writes its own test files with HDF5.
add_executable(test_hdf5 test_hdf5.cpp testing.h)
target_link_libraries(test_hdf5 PRIVATE fv::core fv::hdf5 fv::warnings)
add_test(NAME core.hdf5 COMMAND test_hdf5)

# Tables: FITS binary/ASCII tables and HDF5 compound datasets; writes its own files.
add_executable(test_table test_table.cpp testing.h)
target_link_libraries(test_table PRIVATE fv::core fv::cfitsio fv::hdf5 fv::warnings)
add_test(NAME core.table COMMAND test_table)

# Frames, layouts and FITS mosaics; writes its own test files.
add_executable(test_mosaic test_mosaic.cpp testing.h)
target_link_libraries(test_mosaic PRIVATE fv::core fv::cfitsio fv::warnings)
add_test(NAME core.mosaic COMMAND test_mosaic)

# Remote API: array codec, connection files, targets, server <-> client.
# Uses ZeroMQ directly for raw-protocol checks, but never the generated
# Protobuf code (fvcore already contains it; see src/core/remote/ProtoConvert.h).
add_executable(test_remote test_remote.cpp testing.h)
target_link_libraries(test_remote PRIVATE fv::core fv::cppzmq fv::hdf5 fv::warnings)
add_test(NAME core.remote COMMAND test_remote)

# Viewer tests: fvui and the app (FV_BUILD_VIEWER=OFF leaves them out).
if(FV_BUILD_VIEWER)
  # fv::ui::LatestTask (analyses of a server's target off the GUI thread).
  add_executable(test_latest_task test_latest_task.cpp testing.h)
  target_link_libraries(test_latest_task PRIVATE fv::ui fv::warnings)
  add_test(NAME ui.latest_task COMMAND test_latest_task)

  # fv::ui::ExpressionEdit (the Image Math panel's editor), offscreen.
  add_executable(test_expression_edit test_expression_edit.cpp testing.h)
  target_link_libraries(test_expression_edit PRIVATE fv::ui fv::warnings)
  add_test(NAME ui.expression_edit COMMAND test_expression_edit)
  set_tests_properties(ui.expression_edit PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # fv::ui::LoadingRing and when an ImageView shows it, offscreen.
  add_executable(test_loading_ring test_loading_ring.cpp testing.h)
  target_link_libraries(test_loading_ring PRIVATE fv::ui fv::core fv::warnings)
  add_test(NAME ui.loading_ring COMMAND test_loading_ring)
  set_tests_properties(ui.loading_ring PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # fv::ui::HduList: the HDU panel's tree, offscreen.
  add_executable(test_hdu_list test_hdu_list.cpp testing.h)
  target_link_libraries(test_hdu_list PRIVATE fv::ui fv::warnings)
  add_test(NAME ui.hdu_list COMMAND test_hdu_list)
  set_tests_properties(ui.hdu_list PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # The Image Math panel, built from the app's source, offscreen.
  add_executable(test_image_math_panel test_image_math_panel.cpp testing.h
                 ${PROJECT_SOURCE_DIR}/src/app/ImageMathPanel.h ${PROJECT_SOURCE_DIR}/src/app/ImageMathPanel.cpp)
  set_target_properties(test_image_math_panel PROPERTIES AUTOMOC ON)
  target_include_directories(test_image_math_panel PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
  target_link_libraries(test_image_math_panel PRIVATE fv::ui fv::core fv::warnings)
  add_test(NAME ui.image_math_panel COMMAND test_image_math_panel)
  set_tests_properties(ui.image_math_panel PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # The plot of 1-D data, and the panels that use it, built from the plugins' sources; offscreen.
  add_executable(test_series_plot test_series_plot.cpp testing.h)
  target_link_libraries(test_series_plot PRIVATE fv::ui fv::core fv::warnings)
  add_executable(test_plot_panel test_plot_panel.cpp testing.h
                 ${PROJECT_SOURCE_DIR}/plugins/plot/Plot.h ${PROJECT_SOURCE_DIR}/plugins/plot/Plot.cpp)
  target_include_directories(test_plot_panel PRIVATE ${PROJECT_SOURCE_DIR}/plugins/plot)
  set(table_dir ${PROJECT_SOURCE_DIR}/plugins/table)
  add_executable(test_table_plot test_table_plot.cpp testing.h ${table_dir}/Table.h ${table_dir}/Table.cpp
                 ${table_dir}/TableModel.h ${table_dir}/TableModel.cpp ${table_dir}/PlotDialog.h ${table_dir}/PlotDialog.cpp)
  target_include_directories(test_table_plot PRIVATE ${table_dir})
  target_link_libraries(test_table_plot PRIVATE fv::cfitsio)
  foreach(name plot_panel table_plot)
    set_target_properties(test_${name} PROPERTIES AUTOMOC ON)
    target_link_libraries(test_${name} PRIVATE fv::ui fv::core fv::warnings)
  endforeach()
  add_test(NAME ui.series_plot COMMAND test_series_plot)
  add_test(NAME plugins.plot_panel COMMAND test_plot_panel)
  add_test(NAME plugins.table_plot COMMAND test_table_plot)
  # Plot beside the plugins it follows, as built.
  add_executable(test_plot_sources test_plot_sources.cpp testing.h)
  target_link_libraries(test_plot_sources PRIVATE fv::ui fv::core fv::warnings)
  add_test(NAME plugins.plot_sources
           COMMAND test_plot_sources $<TARGET_FILE:fvplugin_plot> $<TARGET_FILE:fvplugin_histogram>
                   $<TARGET_FILE:fvplugin_cutline> $<TARGET_FILE:fvplugin_overscan>)
  set_tests_properties(ui.series_plot plugins.plot_panel plugins.table_plot plugins.plot_sources
                       PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  # The plugins' panels with plots, built from the plugins'
  # sources, in a small window with a PluginHost (panel_fixture.h), offscreen.
  function(fv_panel_test name plugin)
    set(dir "${PROJECT_SOURCE_DIR}/plugins/${plugin}")
    list(TRANSFORM ARGN PREPEND "${dir}/")
    add_executable(test_${name} test_${name}.cpp testing.h panel_fixture.h ${ARGN})
    set_target_properties(test_${name} PROPERTIES AUTOMOC ON CXX_VISIBILITY_PRESET hidden)   # as the plugins
    target_include_directories(test_${name} PRIVATE "${dir}")
    target_link_libraries(test_${name} PRIVATE fv::ui fv::core fv::warnings)
    add_test(NAME plugins.${name} COMMAND test_${name})
    set_tests_properties(plugins.${name} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  endfunction()
  fv_panel_test(cutline_panel cutline CutLine.h CutLine.cpp)
  fv_panel_test(histogram_panel histogram Histogram.h Histogram.cpp FitDialog.h FitDialog.cpp FitRange.h FitRange.cpp)
  fv_panel_test(overscan_panel overscan OverscanPlugin.h OverscanPlugin.cpp)
  fv_panel_test(fft_panel fft Fft.h Fft.cpp)

  # The view area (several views in one window), built from the app's source, offscreen.
  add_executable(test_view_area test_view_area.cpp testing.h
                 ${PROJECT_SOURCE_DIR}/src/app/ViewArea.h ${PROJECT_SOURCE_DIR}/src/app/ViewArea.cpp)
  set_target_properties(test_view_area PROPERTIES AUTOMOC ON)
  target_include_directories(test_view_area PRIVATE ${PROJECT_SOURCE_DIR}/src/app)
  target_link_libraries(test_view_area PRIVATE fv::ui fv::core fv::warnings)
  add_test(NAME ui.view_area COMMAND test_view_area)
  set_tests_properties(ui.view_area PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Headless server the Python client tests run against.
add_executable(fvoyager-test-server remote_test_server.cpp)
target_link_libraries(fvoyager-test-server PRIVATE fv::core fv::warnings)

# The Python client's committed protobuf code matches the .proto (any protoc
# version will do; see cmake/FVCheckPythonProto.cmake).
add_test(NAME python.proto_current
  COMMAND "${CMAKE_COMMAND}"
          "-DPROTOC=$<TARGET_FILE:protobuf::protoc>"
          "-DPROTO_DIR=${PROJECT_SOURCE_DIR}/proto"
          "-DPROTO=${PROJECT_SOURCE_DIR}/proto/fvoyager/v1/fvoyager.proto"
          "-DPB2=${PROJECT_SOURCE_DIR}/python/src/fvoyager/_proto/fvoyager_pb2.py"
          "-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/proto_current"
          -P "${PROJECT_SOURCE_DIR}/cmake/FVCheckPythonProto.cmake")

# Smoke tests of the binaries; none needs a display.
add_test(NAME server.version COMMAND fvoyager-server --version)
add_test(NAME server.selftest COMMAND fvoyager-server --self-test)
if(FV_BUILD_VIEWER)
  add_test(NAME app.version COMMAND fvoyager --version)
  add_test(NAME app.selftest COMMAND fvoyager --self-test)

  # The bundled plugins load and initialise (needs a Qt platform: offscreen).
  if(FV_BUILD_PLUGINS)
    add_test(NAME app.plugins COMMAND fvoyager --list-plugins)
    set_tests_properties(app.plugins PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
      PASS_REGULAR_EXPRESSION "loaded cutline.*\nloaded histogram"
      FAIL_REGULAR_EXPRESSION "FAILED")
  endif()
endif()

add_executable(test_profile test_profile.cpp testing.h)
target_link_libraries(test_profile PRIVATE fv::core fv::warnings)
target_compile_definitions(test_profile PRIVATE FV_PROFILES_DIR="${PROJECT_SOURCE_DIR}/profiles")
add_test(NAME core.profile COMMAND test_profile)

# Locale-independent number parsing, with the strtod_l fallback that Apple's
# libc++ needs forced on (src/core/ParseNumber.h is internal to fvcore).
add_executable(test_parse_number test_parse_number.cpp testing.h)
target_include_directories(test_parse_number PRIVATE "${PROJECT_SOURCE_DIR}/src/core")
target_link_libraries(test_parse_number PRIVATE fv::warnings)
add_test(NAME core.parse_number COMMAND test_parse_number)

# The shared cache of open files (io::FileCache).
add_executable(test_file_cache test_file_cache.cpp testing.h)
target_link_libraries(test_file_cache PRIVATE fv::core fv::warnings)
add_test(NAME core.file_cache COMMAND test_file_cache)

add_executable(test_config test_config.cpp testing.h)
target_link_libraries(test_config PRIVATE fv::core fv::tomlplusplus fv::warnings)
add_test(NAME core.config COMMAND test_config)

# Images read in parts from disk (FITS and HDF5 regions, FilePixels).
add_executable(test_file_pixels test_file_pixels.cpp testing.h)
target_link_libraries(test_file_pixels PRIVATE fv::core fv::cfitsio fv::hdf5 fv::warnings)
add_test(NAME core.file_pixels COMMAND test_file_pixels)
