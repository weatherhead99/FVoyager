include(GenerateExportHeader)

set(FV_UI_GENERATED_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/include")

add_library(fvui SHARED
  include/fv/ui/BuildInfo.h
  include/fv/ui/CanvasView.h
  BuildInfo.cpp
  CanvasView.cpp)
add_library(fv::ui ALIAS fvui)

set_target_properties(fvui PROPERTIES
  AUTOMOC ON
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR})

generate_export_header(fvui
  BASE_NAME FV_UI
  EXPORT_FILE_NAME "${FV_UI_GENERATED_INCLUDE}/fv/ui/export.h")

target_include_directories(fvui PUBLIC
  "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<BUILD_INTERFACE:${FV_UI_GENERATED_INCLUDE}>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")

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
