# Every emulated platform is registered here - adding a system is one line.
# See cmake/EmuSystems.cmake and the checklist in PLAN.md.

emu_add_system(testcard)
emu_add_system(chip8)
emu_add_system(nes)
emu_add_system(sms)          # Master System + Game Gear
emu_add_system(atari2600)    # Atari 2600 (VCS)
emu_add_system(gb)

emu_generate_system_list()
