# Packages made with CPack from the install tree (docs/BUILDING.md,
# "Packages"). Include this last, after every install() rule:
#
#   cmake --build --preset <preset> --target package     (or: cpack in the build folder)
#
# Default generators: NSIS (setup .exe) and ZIP (portable) on Windows,
# DragNDrop (.dmg) on macOS, TGZ on Linux; pass -G to cpack for others.
# Flatpak and conda packages are not made by CPack: they build from source
# with their own recipes beside this file, and use the same install rules.

install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/README.md"
  DESTINATION "${CMAKE_INSTALL_DOCDIR}")

set(CPACK_PACKAGE_NAME "FVoyager")
set(CPACK_PACKAGE_VENDOR "Dan Weatherill")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_HOMEPAGE_URL "${PROJECT_HOMEPAGE_URL}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "FVoyager")
set(CPACK_PACKAGE_EXECUTABLES "fvoyager" "FVoyager")   # Start menu shortcut (NSIS)
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_CHECKSUM SHA256)
set(CPACK_STRIP_FILES ON)

if(WIN32)
  set(CPACK_GENERATOR "NSIS;ZIP")
elseif(APPLE)
  set(CPACK_GENERATOR "DragNDrop")
else()
  set(CPACK_GENERATOR "TGZ")
endif()

# A source tarball (cpack --config CPackSourceConfig.cmake): the tracked
# sources, without build trees and local tool state.
set(CPACK_SOURCE_GENERATOR "TGZ")
set(CPACK_SOURCE_PACKAGE_FILE_NAME "fvoyager-${FV_VERSION}")
set(CPACK_SOURCE_IGNORE_FILES
  "/\\\\.git/" "/build/" "/\\\\.venv/" "/\\\\.claude/" "/docs/_build/" "/__pycache__/" "\\\\.pyc$")

include(CPack)
