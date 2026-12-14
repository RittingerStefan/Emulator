# Every emulated platform is registered here - adding a system is one line.
# See cmake/EmuSystems.cmake and the checklist in PLAN.md.

emu_add_system(testcard)
# emu_add_system(chip8)      # Phase 1
# emu_add_system(nes)        # Phase 2
# emu_add_system(sms)        # Phase 4
# emu_add_system(atari2600)  # Phase 5

emu_generate_system_list()
