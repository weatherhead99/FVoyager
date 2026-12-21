add_executable(fvoyager
  main.cpp
  DockAreas.h
  DockAreas.cpp
  MainWindow.h
  MainWindow.cpp
  RemoteController.h
  RemoteController.cpp
  ServerConnection.h
  ServerConnection.cpp
  ServerPanel.h
  ServerPanel.cpp
  SettingsDialog.h
  SettingsDialog.cpp
  WorldDialog.h
  WorldDialog.cpp)

# Console subsystem on Windows for now so --version / --self-test print and
# debug output is visible. Switch to WIN32_EXECUTABLE when packaging.
set_target_properties(fvoyager PROPERTIES AUTOMOC ON)

target_link_libraries(fvoyager PRIVATE fv::ui fv::warnings)

install(TARGETS fvoyager RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
