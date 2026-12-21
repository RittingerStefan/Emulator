# Reusable hardware components shared between systems (CPU cores, sound and video chips).
# Each one becomes its own library, e.g. emu_cpu_6502, linked by the systems that use it.

add_subdirectory(cpu/6502)
add_subdirectory(cpu/z80)
add_subdirectory(sound/sn76489)
add_subdirectory(io/m6532)
