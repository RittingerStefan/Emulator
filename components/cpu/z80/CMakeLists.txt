# Zilog Z80 CPU core (header-only template) + disassembler. Used by the Sega Master System and
# Game Gear.
add_library(emu_cpu_z80 STATIC
    include/emu/cpu/Z80.h
    include/emu/cpu/Z80Disassembler.h
    src/Z80Disassembler.cpp)
target_include_directories(emu_cpu_z80 PUBLIC include)
target_compile_features(emu_cpu_z80 PUBLIC cxx_std_20)
emu_set_warnings(emu_cpu_z80)
