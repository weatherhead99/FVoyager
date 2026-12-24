add_executable(fvoyager
  main.cpp
  DockAreas.h
  DockAreas.cpp
  MainWindow.h
  MainWindow.cpp
  MainWindowViews.cpp
  MainWindowFiles.cpp
  RemoteController.h
  RemoteController.cpp
  ServerConnection.h
  ServerConnection.cpp
  ServerPanel.h
  ServerPanel.cpp
  ExportImageDialog.h
  ExportImageDialog.cpp
  SaveProfileDialog.h
  SaveProfileDialog.cpp
  AppConfig.h
  AppConfig.cpp
  SettingsDialog.h
  SettingsDialog.cpp
  WorldDialog.h
  WorldDialog.cpp
  ImageMathPanel.h
  ImageMathPanel.cpp
  ViewArea.h
  ViewArea.cpp)

# Console subsystem on Windows for now so --version / --self-test print and
# debug output is visible. Switch to WIN32_EXECUTABLE when packaging.
set_target_properties(fvoyager PROPERTIES AUTOMOC ON)

target_link_libraries(fvoyager PRIVATE fv::ui fv::cli11 fv::warnings)

# The window icon, built into the executable so it shows on every platform.
qt_add_resources(fvoyager "app_icons"
  PREFIX "/icons"
  BASE "${PROJECT_SOURCE_DIR}/data/icons"
  FILES
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-16.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-32.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-48.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-64.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-128.png"
    "${PROJECT_SOURCE_DIR}/data/icons/fvoyager-256.png")

install(TARGETS fvoyager RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

# Shipped instrument profiles, beside the executable's data (FVPlugins.cmake).
target_compile_definitions(fvoyager PRIVATE FV_PROFILE_RELATIVE_DIRS="${FV_PROFILE_RELATIVE_DIRS}"
                                            FV_APP_ID="${FV_APP_ID}")
add_custom_target(fvoyager_profiles ALL
  COMMAND "${CMAKE_COMMAND}" -E copy_directory "${PROJECT_SOURCE_DIR}/profiles" "${FV_PROFILE_BUILD_DIR}"
  COMMENT "Copying instrument profiles"
  VERBATIM)
add_dependencies(fvoyager fvoyager_profiles)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/profiles/"
  DESTINATION "${FV_PROFILE_INSTALL_DIR}"
  FILES_MATCHING PATTERN "*.toml")
