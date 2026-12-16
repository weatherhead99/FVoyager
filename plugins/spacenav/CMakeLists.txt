# Linux and macOS: spacenavd's Unix socket. Windows: raw input (HID), so
# that 3Dconnexion's driver is not needed (and can be left in charge).
set(sources SpaceNav.h SpaceNav.cpp HidReports.h HidReports.cpp spacenav.json)
if(WIN32)
  fv_add_plugin(spacenav SOURCES ${sources} RawInput.h RawInput.cpp LIBRARIES user32)
else()
  fv_add_plugin(spacenav SOURCES ${sources})
endif()
