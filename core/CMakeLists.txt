add_library(emu_core STATIC
    src/SystemRegistry.cpp
    src/StateFile.cpp
    src/Util.cpp
    src/Rewind.cpp
    src/Debug.cpp)

target_include_directories(emu_core PUBLIC include)
target_compile_features(emu_core PUBLIC cxx_std_20)
emu_set_warnings(emu_core)
