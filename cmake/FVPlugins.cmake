# Where plugins are built and installed, and fv_add_plugin() to build one
# (docs/DESIGN.md §7). The application looks for plugins relative to its
# executable (FV_PLUGIN_RELATIVE_DIRS, '|'-separated) and in $FV_PLUGIN_PATH.

if(WIN32)
  # DLLs in plugins/ beside fvoyager.exe, so fvui.dll and the third-party DLLs
  # resolve. A multi-config generator (Visual Studio, as Conan's
  # conan-default uses) puts the executable in bin/<Config>/; without a
  # generator expression it would also append <Config> after plugins/, out
  # of the executable's reach, so name the folder per configuration here.
  get_property(fv_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
  if(fv_multi_config)
    set(FV_PLUGIN_BUILD_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/plugins")
  else()
    set(FV_PLUGIN_BUILD_DIR "${CMAKE_BINARY_DIR}/bin/plugins")
  endif()
  set(FV_PLUGIN_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/plugins")
  set(FV_PLUGIN_RELATIVE_DIRS "plugins")
  set(FV_PLUGIN_TO_LIB ".")   # no RPATH on Windows: DLLs are found beside the executable
else()
  set(FV_PLUGIN_BUILD_DIR "${CMAKE_BINARY_DIR}/lib/fvoyager/plugins")
  set(FV_PLUGIN_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/fvoyager/plugins")
  # From the executable's folder: the build tree, then the install tree
  # (fv_relative_dir: any GNUInstallDirs layout).
  fv_relative_dir(fv_build_rel "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" "${FV_PLUGIN_BUILD_DIR}")
  fv_relative_dir(fv_install_rel "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_LIBDIR}/fvoyager/plugins")
  set(FV_PLUGIN_RELATIVE_DIRS "${fv_build_rel}|${fv_install_rel}")
  # From the installed plugins back to fvcore and fvui (lib64/fvoyager/plugins -> lib64).
  fv_relative_dir(FV_PLUGIN_TO_LIB "${CMAKE_INSTALL_FULL_LIBDIR}/fvoyager/plugins" "${CMAKE_INSTALL_FULL_LIBDIR}")
endif()

# Shipped instrument profiles (profiles/*.toml, docs/DESIGN.md §3): copied
# into the build tree and installed where the application finds them
# relative to its executable (FV_PROFILE_RELATIVE_DIRS, '|'-separated).
if(WIN32)
  if(fv_multi_config)
    set(FV_PROFILE_BUILD_DIR "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/profiles")
  else()
    set(FV_PROFILE_BUILD_DIR "${CMAKE_BINARY_DIR}/bin/profiles")
  endif()
  set(FV_PROFILE_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/profiles")
  set(FV_PROFILE_RELATIVE_DIRS "profiles")
else()
  set(FV_PROFILE_BUILD_DIR "${CMAKE_BINARY_DIR}/share/fvoyager/profiles")
  set(FV_PROFILE_INSTALL_DIR "${CMAKE_INSTALL_DATADIR}/fvoyager/profiles")
  # The build tree, then the install tree; the first that exists is used.
  fv_relative_dir(fv_build_rel "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}" "${FV_PROFILE_BUILD_DIR}")
  fv_relative_dir(fv_install_rel "${CMAKE_INSTALL_FULL_BINDIR}" "${CMAKE_INSTALL_FULL_DATADIR}/fvoyager/profiles")
  set(FV_PROFILE_RELATIVE_DIRS "${fv_build_rel}|${fv_install_rel}")
endif()

# fv_add_plugin(<name> SOURCES <files...> [LIBRARIES <targets...>])
# Builds a plugin library linked to fv::ui. The sources must include the
# class with Q_PLUGIN_METADATA and its JSON file.
function(fv_add_plugin name)
  cmake_parse_arguments(ARG "" "" "SOURCES;LIBRARIES" ${ARGN})
  set(target "fvplugin_${name}")
  add_library(${target} MODULE ${ARG_SOURCES})
  set_target_properties(${target} PROPERTIES
    AUTOMOC ON
    OUTPUT_NAME "fv_${name}"
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${FV_PLUGIN_BUILD_DIR}"
    RUNTIME_OUTPUT_DIRECTORY "${FV_PLUGIN_BUILD_DIR}"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    INSTALL_RPATH "${FV_RPATH_ORIGIN}/${FV_PLUGIN_TO_LIB}")
  target_link_libraries(${target} PRIVATE fv::ui fv::warnings ${ARG_LIBRARIES})
  install(TARGETS ${target}
    LIBRARY DESTINATION "${FV_PLUGIN_INSTALL_DIR}"
    RUNTIME DESTINATION "${FV_PLUGIN_INSTALL_DIR}")
  set_property(GLOBAL APPEND PROPERTY FV_PLUGIN_TARGETS ${target})
endfunction()
