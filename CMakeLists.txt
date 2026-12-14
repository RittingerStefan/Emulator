cmake_minimum_required(VERSION 3.24)

project(Emulator
    VERSION 0.1.0
    DESCRIPTION "Multi-platform retro emulator"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Put every executable / DLL next to each other so the frontend finds SDL3.dll on Windows.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

option(EMU_BUILD_FRONTEND "Build the SDL3 + ImGui frontend" ON)
option(EMU_BUILD_TESTS    "Build unit tests"                ON)
option(EMU_BUILD_TOOLS    "Build command-line tools"        ON)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)
include(EmuWarnings)
include(EmuSystems)
include(Dependencies)

add_subdirectory(core)
add_subdirectory(components)
add_subdirectory(systems)

if(EMU_BUILD_FRONTEND)
    add_subdirectory(frontend)
endif()

if(EMU_BUILD_TOOLS)
    add_subdirectory(tools)
endif()

if(EMU_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
