#[=======================================================================[.rst:
FindQwt
-------

Finds a Qwt 6.x installation built against Qt 6. Qwt is built with qmake and
does not ship a CMake package, so distro installs need this module. (When a
Conan- or vcpkg-generated ``qwt-config.cmake`` exists and
``CMAKE_FIND_PACKAGE_PREFER_CONFIG`` is set, that config is used instead.)

Hints
^^^^^

``QWT_ROOT`` (CMake or environment variable)
  Qwt install prefix, e.g. ``/usr/local/qwt-6.3.0`` or ``C:/Qwt-6.3.0``.

Result variables
^^^^^^^^^^^^^^^^

``Qwt_FOUND``, ``Qwt_VERSION``, ``Qwt_INCLUDE_DIR``, ``Qwt_LIBRARY``

Imported target
^^^^^^^^^^^^^^^

``Qwt::Qwt``
#]=======================================================================]

# Qt6-specific locations first: several distros install Qt5 and Qt6 builds of
# Qwt side by side and the generic "qwt" directory is often the Qt5 one.
set(_qwt_include_suffixes
  qt6/qwt qt6/qwt6 qwt6-qt6 qwt-qt6
  include/qt6/qwt include/qt6/qwt6 include/qwt6-qt6 include/qwt-qt6
  include lib/qwt.framework/Headers
  qwt6 qwt include/qwt6 include/qwt)
set(_qwt_library_names qwt-qt6 qwt6-qt6 qwt)
set(_qwt_library_names_debug qwt-qt6d qwt6-qt6d qwtd)

file(GLOB _qwt_local_prefixes LIST_DIRECTORIES true "/usr/local/qwt-6*" "C:/Qwt-6*")

find_path(Qwt_INCLUDE_DIR
  NAMES qwt_global.h
  HINTS ${QWT_ROOT} ENV QWT_ROOT ${_qwt_local_prefixes}
  PATH_SUFFIXES ${_qwt_include_suffixes})

find_library(Qwt_LIBRARY_RELEASE
  NAMES ${_qwt_library_names}
  HINTS ${QWT_ROOT} ENV QWT_ROOT ${_qwt_local_prefixes}
  PATH_SUFFIXES lib lib64)

find_library(Qwt_LIBRARY_DEBUG
  NAMES ${_qwt_library_names_debug}
  HINTS ${QWT_ROOT} ENV QWT_ROOT ${_qwt_local_prefixes}
  PATH_SUFFIXES lib lib64)

include(SelectLibraryConfigurations)
select_library_configurations(Qwt)

if(Qwt_INCLUDE_DIR AND EXISTS "${Qwt_INCLUDE_DIR}/qwt_global.h")
  file(STRINGS "${Qwt_INCLUDE_DIR}/qwt_global.h" _qwt_version_line
       REGEX "define[ \t]+QWT_VERSION_STR")
  if(_qwt_version_line MATCHES "\"([0-9]+\\.[0-9]+\\.[0-9]+)")
    set(Qwt_VERSION "${CMAKE_MATCH_1}")
  endif()
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Qwt
  REQUIRED_VARS Qwt_LIBRARY Qwt_INCLUDE_DIR
  VERSION_VAR Qwt_VERSION)

if(Qwt_FOUND AND NOT TARGET Qwt::Qwt)
  find_package(Qt6 REQUIRED COMPONENTS Widgets)
  add_library(Qwt::Qwt UNKNOWN IMPORTED)
  set_target_properties(Qwt::Qwt PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${Qwt_INCLUDE_DIR}"
    INTERFACE_LINK_LIBRARIES Qt6::Widgets)
  if(Qwt_LIBRARY_RELEASE)
    set_property(TARGET Qwt::Qwt APPEND PROPERTY IMPORTED_CONFIGURATIONS RELEASE)
    set_target_properties(Qwt::Qwt PROPERTIES IMPORTED_LOCATION_RELEASE "${Qwt_LIBRARY_RELEASE}")
  endif()
  if(Qwt_LIBRARY_DEBUG)
    set_property(TARGET Qwt::Qwt APPEND PROPERTY IMPORTED_CONFIGURATIONS DEBUG)
    set_target_properties(Qwt::Qwt PROPERTIES IMPORTED_LOCATION_DEBUG "${Qwt_LIBRARY_DEBUG}")
  endif()
  if(NOT Qwt_LIBRARY_RELEASE AND NOT Qwt_LIBRARY_DEBUG)
    set_target_properties(Qwt::Qwt PROPERTIES IMPORTED_LOCATION "${Qwt_LIBRARY}")
  endif()
  if(WIN32)
    # Qwt is a DLL by default on Windows; its headers need QWT_DLL to import symbols.
    set_property(TARGET Qwt::Qwt APPEND PROPERTY INTERFACE_COMPILE_DEFINITIONS QWT_DLL)
  endif()
endif()

mark_as_advanced(Qwt_INCLUDE_DIR Qwt_LIBRARY_RELEASE Qwt_LIBRARY_DEBUG)
