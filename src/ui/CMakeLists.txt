include(GenerateExportHeader)

set(FV_UI_GENERATED_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/include")

add_library(fvui SHARED
  include/fv/ui/BuildInfo.h
  include/fv/ui/CanvasView.h
  include/fv/ui/ExpressionEdit.h
  include/fv/ui/GradientEditor.h
  include/fv/ui/HduList.h
  include/fv/ui/HistogramLUTWidget.h
  include/fv/ui/ImageLayerItem.h
  include/fv/ui/ImageView.h
  include/fv/ui/LayerPanel.h
  include/fv/ui/LoadingRing.h
  include/fv/ui/MetadataTable.h
  include/fv/ui/RegionList.h
  include/fv/ui/RegionOverlayItem.h
  include/fv/ui/RegionStyleMenu.h
  include/fv/ui/RoiPanel.h
  include/fv/ui/CurveList.h
  include/fv/ui/PlotNavigator.h
  include/fv/ui/SeriesPlot.h
  include/fv/ui/TargetPicker.h
  include/fv/ui/plugin/CanvasTool.h
  include/fv/ui/plugin/LatestTask.h
  include/fv/ui/plugin/Plugin.h
  include/fv/ui/plugin/PluginHost.h
  include/fv/ui/plugin/PluginManager.h
  include/fv/ui/plugin/PluginSettings.h
  BuildInfo.cpp
  CanvasView.cpp
  ExpressionEdit.cpp
  GradientEditor.cpp
  HduList.cpp
  HistogramLUTWidget.cpp
  ImageLayerItem.cpp
  ImageView.cpp
  LayerPanel.cpp
  LoadingRing.cpp
  MetadataTable.cpp
  RegionList.cpp
  RegionOverlayItem.cpp
  RegionStyleMenu.cpp
  RoiPanel.cpp
  CurveList.cpp
  PlotNavigator.cpp
  SeriesPlot.cpp
  TargetPicker.cpp
  plugin/CanvasTool.cpp
  plugin/LatestTask.cpp
  plugin/PluginHost.cpp
  plugin/PluginManager.cpp)
add_library(fv::ui ALIAS fvui)

set_target_properties(fvui PROPERTIES
  AUTOMOC ON
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR}
  CXX_VISIBILITY_PRESET hidden
  VISIBILITY_INLINES_HIDDEN ON)

generate_export_header(fvui
  BASE_NAME FV_UI
  EXPORT_FILE_NAME "${FV_UI_GENERATED_INCLUDE}/fv/ui/export.h")

target_include_directories(fvui PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<BUILD_INTERFACE:${FV_UI_GENERATED_INCLUDE}>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

target_compile_definitions(fvui PRIVATE FV_PLUGIN_RELATIVE_DIRS="${FV_PLUGIN_RELATIVE_DIRS}")

target_link_libraries(fvui
  PUBLIC
    fv::core
    Qt6::Widgets
    fv::qwt
  PRIVATE
    fv::warnings)

install(TARGETS fvui
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
