add_executable(test_core_buildinfo test_core_buildinfo.cpp)
target_link_libraries(test_core_buildinfo PRIVATE fv::core fv::warnings)
add_test(NAME core.buildinfo COMMAND test_core_buildinfo)

# Smoke tests of the application binary; neither needs a display.
add_test(NAME app.version COMMAND fvoyager --version)
add_test(NAME app.selftest COMMAND fvoyager --self-test)
