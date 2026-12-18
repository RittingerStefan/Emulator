add_library(emu_system_sms STATIC
    Vdp.cpp Vdp.h
    SmsDebugger.cpp SmsDebugger.h
    SmsSystem.cpp SmsSystem.h)
target_link_libraries(emu_system_sms PUBLIC emu_core emu_cpu_z80 emu_sound_sn76489)
target_include_directories(emu_system_sms PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
emu_set_warnings(emu_system_sms)
