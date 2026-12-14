add_executable(emu-headless headless/main.cpp)
target_link_libraries(emu-headless PRIVATE emu_core emu_systems)
emu_set_warnings(emu-headless)
