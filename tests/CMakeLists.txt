add_executable(test_core_buildinfo test_core_buildinfo.cpp)
target_link_libraries(test_core_buildinfo PRIVATE fv::core fv::warnings)
add_test(NAME core.buildinfo COMMAND test_core_buildinfo)

# Image model, metadata, colour maps, stretches, levels, rendering.
add_executable(test_display test_display.cpp testing.h)
target_link_libraries(test_display PRIVATE fv::core fv::warnings)
add_test(NAME core.display COMMAND test_display)

# FITS reading; links CFITSIO directly to write its own test files.
add_executable(test_fits test_fits.cpp testing.h)
target_link_libraries(test_fits PRIVATE fv::core fv::cfitsio fv::warnings)
add_test(NAME core.fits COMMAND test_fits)

# Frames, layouts and FITS mosaics; writes its own test files.
add_executable(test_mosaic test_mosaic.cpp testing.h)
target_link_libraries(test_mosaic PRIVATE fv::core fv::cfitsio fv::warnings)
add_test(NAME core.mosaic COMMAND test_mosaic)

# Smoke tests of the application binary; neither needs a display.
add_test(NAME app.version COMMAND fvoyager --version)
add_test(NAME app.selftest COMMAND fvoyager --self-test)
