# Desktop integration on Linux and other freedesktop systems: the menu entry,
# the AppStream metadata and the application icon in the hicolor theme, all
# named after the application ID (FV_APP_ID), as Flatpak and the desktop
# portal require. The icon sources are in icons/ (fvoyager.svg;
# fvoyager-small.svg is the simpler drawing used for 16 and 32 px). Windows
# and macOS get the icon from the executable or bundle instead.

if(UNIX AND NOT APPLE)
  configure_file(fvoyager.desktop.in "${CMAKE_CURRENT_BINARY_DIR}/${FV_APP_ID}.desktop" @ONLY)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${FV_APP_ID}.desktop"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

  # The release date: the build's (SOURCE_DATE_EPOCH, if set, for
  # reproducible builds).
  string(TIMESTAMP FV_RELEASE_DATE "%Y-%m-%d" UTC)
  configure_file("${PROJECT_SOURCE_DIR}/packaging/fvoyager.metainfo.xml.in"
                 "${CMAKE_CURRENT_BINARY_DIR}/${FV_APP_ID}.metainfo.xml" @ONLY)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/${FV_APP_ID}.metainfo.xml"
    DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

  # File types the shared MIME database lacks (.npy, MAT-files, compressed
  # FITS by name); packagers run update-mime-database after installing.
  install(FILES fvoyager-mime.xml
    DESTINATION ${CMAKE_INSTALL_DATADIR}/mime/packages
    RENAME ${FV_APP_ID}.xml)

  install(FILES icons/fvoyager.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
    RENAME ${FV_APP_ID}.svg)

  foreach(_size IN ITEMS 16 32 48 64 128 256 512)
    install(FILES icons/fvoyager-${_size}.png
      DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps
      RENAME ${FV_APP_ID}.png)
  endforeach()
endif()
