add_library(emu_system_atari2600 STATIC
    Tia.cpp Tia.h
    TiaAudio.cpp TiaAudio.h
    A26Cartridge.cpp A26Cartridge.h
    A26Debugger.cpp A26Debugger.h
    Atari2600System.cpp Atari2600System.h)
target_link_libraries(emu_system_atari2600 PUBLIC emu_core emu_cpu_6502 emu_io_m6532)
target_include_directories(emu_system_atari2600 PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
emu_set_warnings(emu_system_atari2600)
