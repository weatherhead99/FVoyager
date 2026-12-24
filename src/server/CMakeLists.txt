# fvoyager-server: the headless server (docs/DESIGN.md §8). fvcore only:
# no display, no Qt GUI modules.
add_executable(fvoyager-server main.cpp)
target_link_libraries(fvoyager-server PRIVATE fv::core fv::cli11 fv::warnings)
install(TARGETS fvoyager-server RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
