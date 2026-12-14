add_executable(emu_tests
    core/StateTests.cpp
    core/RegistryTests.cpp
    systems/ConformanceTests.cpp)
target_link_libraries(emu_tests PRIVATE emu_core emu_systems Catch2::Catch2WithMain)
emu_set_warnings(emu_tests)

include(Catch)
catch_discover_tests(emu_tests)
