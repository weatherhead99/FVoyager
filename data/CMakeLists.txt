# Desktop integration on Linux and other freedesktop systems: the menu entry
# and the application icon in the hicolor theme. The icon sources are in
# icons/ (fvoyager.svg; fvoyager-small.svg is the simpler drawing used for
# 16 and 32 px). Windows and macOS get the icon from the executable instead.

if(UNIX AND NOT APPLE)
  install(FILES fvoyager.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)

  install(FILES icons/fvoyager.svg
    DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)

  foreach(_size IN ITEMS 16 32 48 64 128 256 512)
    install(FILES icons/fvoyager-${_size}.png
      DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_size}x${_size}/apps
      RENAME fvoyager.png)
  endforeach()
endif()
