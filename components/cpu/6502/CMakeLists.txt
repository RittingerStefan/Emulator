# MOS 6502 CPU core (header-only template) + disassembler. Used by the NES (2A03) and,
# later, the Atari 2600 (6507).
add_library(emu_cpu_6502 STATIC
    include/emu/cpu/Mos6502.h
    include/emu/cpu/Mos6502Opcodes.h
    include/emu/cpu/Mos6502Disassembler.h
    src/Mos6502Disassembler.cpp)
target_include_directories(emu_cpu_6502 PUBLIC include)
target_compile_features(emu_cpu_6502 PUBLIC cxx_std_20)
emu_set_warnings(emu_cpu_6502)
