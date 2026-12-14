add_executable(emulator
    main.cpp
    App.cpp App.h
    AudioOutput.cpp AudioOutput.h
    InputMapper.cpp InputMapper.h)

target_link_libraries(emulator PRIVATE emu_core emu_systems SDL3::SDL3 imgui)
emu_set_warnings(emulator)

# A GUI application on Windows (no console window). Logs go to the debugger output.
set_target_properties(emulator PROPERTIES WIN32_EXECUTABLE ON)
