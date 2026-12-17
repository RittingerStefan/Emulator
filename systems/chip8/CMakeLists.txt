add_library(emu_system_chip8 STATIC
    Machine.cpp Machine.h
    Chip8Debugger.cpp Chip8Debugger.h
    Chip8System.cpp Chip8System.h)
target_link_libraries(emu_system_chip8 PUBLIC emu_core)
target_include_directories(emu_system_chip8 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
emu_set_warnings(emu_system_chip8)
