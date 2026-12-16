# Windows only: run windeployqt so fvoyager.exe finds its own Qt.
#
# Without this, Qt's DLLs are not next to the executable and Windows takes
# whichever Qt6Core.dll comes first on PATH (MiKTeX, Anaconda, ... ship
# their own), which fails with "entry point not found" when versions differ.
#
#   build tree : after fvoyager and the plugins are built, Qt's DLLs and
#                plugins (platforms/, styles/, ...) are copied into bin/.
#   install    : the same is done in <prefix>/bin on `cmake --install`,
#                so CPack packages are self-contained.
#
# FV_WINDEPLOYQT is set by conanfile.py; otherwise windeployqt is searched
# for next to Qt's moc. Include this after all targets have been added.

if(NOT WIN32)
  return()
endif()

option(FV_DEPLOY_QT "Copy Qt runtime DLLs and plugins next to fvoyager.exe (windeployqt)" ON)
if(NOT FV_DEPLOY_QT)
  return()
endif()

set(_fv_qt_bin_hints "")
if(TARGET Qt6::moc)
  get_target_property(_fv_moc Qt6::moc IMPORTED_LOCATION)
  if(_fv_moc)
    get_filename_component(_fv_moc_dir "${_fv_moc}" DIRECTORY)
    list(APPEND _fv_qt_bin_hints "${_fv_moc_dir}")
  endif()
endif()
find_program(FV_WINDEPLOYQT NAMES windeployqt6 windeployqt
  HINTS ${_fv_qt_bin_hints}
  DOC "windeployqt executable used to deploy Qt next to fvoyager.exe")

if(NOT FV_WINDEPLOYQT)
  message(WARNING "FVoyager: windeployqt not found; Qt DLLs will not be copied next to "
                  "fvoyager.exe. Set FV_WINDEPLOYQT, or FV_DEPLOY_QT=OFF to silence this.")
  return()
endif()
message(STATUS "FVoyager: deploying Qt with ${FV_WINDEPLOYQT}")

# The VC++ runtime and translations are left to the installer / system.
set(_fv_deployqt_args --no-translations --no-compiler-runtime --verbose 0)

# Plugins are deployed too, in case one uses a Qt module the app does not.
get_property(_fv_plugin_targets GLOBAL PROPERTY FV_PLUGIN_TARGETS)

# --- Build tree ---------------------------------------------------------------
set(_fv_deploy_binaries "$<TARGET_FILE:fvoyager>")
foreach(_t IN LISTS _fv_plugin_targets)
  list(APPEND _fv_deploy_binaries "$<TARGET_FILE:${_t}>")
endforeach()

set(_fv_deploy_stamp "${CMAKE_BINARY_DIR}/CMakeFiles/fv_deploy_qt.stamp")
add_custom_command(
  OUTPUT "${_fv_deploy_stamp}"
  COMMAND "${FV_WINDEPLOYQT}" ${_fv_deployqt_args}
          --dir "$<TARGET_FILE_DIR:fvoyager>" ${_fv_deploy_binaries}
  COMMAND "${CMAKE_COMMAND}" -E touch "${_fv_deploy_stamp}"
  DEPENDS ${_fv_deploy_binaries}
  COMMENT "Deploying Qt runtime next to fvoyager.exe (windeployqt)"
  VERBATIM)
add_custom_target(fv_deploy_qt ALL DEPENDS "${_fv_deploy_stamp}")

# --- Install tree -------------------------------------------------------------
set(_fv_install_plugins "")
foreach(_t IN LISTS _fv_plugin_targets)
  list(APPEND _fv_install_plugins "${FV_PLUGIN_INSTALL_DIR}/$<TARGET_FILE_NAME:${_t}>")
endforeach()

install(CODE "
  set(_bindir \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}\")
  set(_bins \"\${_bindir}/$<TARGET_FILE_NAME:fvoyager>\")
  foreach(_p IN ITEMS ${_fv_install_plugins})
    list(APPEND _bins \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/\${_p}\")
  endforeach()
  message(STATUS \"Deploying Qt runtime into \${_bindir}\")
  execute_process(
    COMMAND \"${FV_WINDEPLOYQT}\" ${_fv_deployqt_args} --dir \"\${_bindir}\" \${_bins}
    RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR \"windeployqt failed (\${_rc})\")
  endif()
")
