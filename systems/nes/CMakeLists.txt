add_library(emu_system_nes STATIC
    Cartridge.cpp Cartridge.h
    Mapper.cpp Mapper.h Mappers.cpp
    Ppu.cpp Ppu.h
    Apu.cpp Apu.h
    Palette.cpp Palette.h
    NesDebugger.cpp NesDebugger.h
    NesSystem.cpp NesSystem.h)
target_link_libraries(emu_system_nes PUBLIC emu_core emu_cpu_6502)
target_include_directories(emu_system_nes PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
emu_set_warnings(emu_system_nes)
