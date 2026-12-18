# SN76489 sound chip (Sega variant). Used by the Master System and Game Gear; later
# SG-1000, ColecoVision, BBC Micro ...
add_library(emu_sound_sn76489 STATIC
    include/emu/sound/Sn76489.h
    src/Sn76489.cpp)
target_include_directories(emu_sound_sn76489 PUBLIC include)
target_link_libraries(emu_sound_sn76489 PUBLIC emu_core)
emu_set_warnings(emu_sound_sn76489)
