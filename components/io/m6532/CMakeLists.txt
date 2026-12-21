# MOS 6532 RIOT (RAM, I/O ports, interval timer). Used by the Atari 2600.
add_library(emu_io_m6532 STATIC
    include/emu/io/Mos6532.h
    src/Mos6532.cpp)
target_include_directories(emu_io_m6532 PUBLIC include)
target_link_libraries(emu_io_m6532 PUBLIC emu_core)
emu_set_warnings(emu_io_m6532)
