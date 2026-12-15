option(EMU_FETCH_TEST_ROMS "Download third-party test ROM suites (not redistributed in this repository)" ON)

add_executable(emu_tests
    core/StateTests.cpp
    core/RegistryTests.cpp
    systems/ConformanceTests.cpp
    systems/chip8/MachineTests.cpp
    systems/chip8/TestSuiteTests.cpp)
target_link_libraries(emu_tests PRIVATE emu_core emu_systems emu_system_chip8 Catch2::Catch2WithMain)
target_compile_definitions(emu_tests PRIVATE EMU_TEST_ROM_DIR="${CMAKE_CURRENT_SOURCE_DIR}/roms")
emu_set_warnings(emu_tests)
if(MSVC)
    target_compile_definitions(emu_tests PRIVATE _CRT_SECURE_NO_WARNINGS) # std::getenv
endif()

if(EMU_FETCH_TEST_ROMS)
    # Timendus' CHIP-8 test suite (GPL-3.0): downloaded into the build tree, never committed.
    FetchContent_Declare(chip8_test_suite
        URL https://github.com/Timendus/chip8-test-suite/archive/refs/tags/v4.3.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_MakeAvailable(chip8_test_suite)
    target_compile_definitions(emu_tests PRIVATE EMU_CHIP8_TEST_SUITE_DIR="${chip8_test_suite_SOURCE_DIR}/bin")
endif()

include(Catch)
catch_discover_tests(emu_tests)
