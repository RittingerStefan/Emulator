add_library(emu_system_gb STATIC
    GbApu.h GbApu.cpp
    GbCartridge.h GbCartridge.cpp
    GbMapper.h GbMapper.cpp
    GbPpu.h GbPpu.cpp
    GbSystem.h GbSystem.cpp)
    target_link_libraries(emu_system_gb PUBLIC emu_core)
target_include_directories(emu_system_gb PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
emu_set_warnings(emu_system_gb)