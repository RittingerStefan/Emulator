option(EMU_FETCH_TEST_ROMS "Download third-party test ROM suites (not redistributed in this repository)" ON)
option(EMU_FETCH_6502_TESTS "Download Tom Harte's 6502 SingleStepTests (~1.1 GB)" OFF)
set(EMU_SST_65X02_DIR "" CACHE PATH "Checkout of github.com/SingleStepTests/65x02 (optional)")

add_executable(emu_tests
    core/StateTests.cpp
    core/RegistryTests.cpp
    core/RewindTests.cpp
    core/PngTests.cpp
    systems/ConformanceTests.cpp
    systems/chip8/MachineTests.cpp
    systems/chip8/TestSuiteTests.cpp
    components/cpu6502/SingleStepTests.cpp
    components/cpu6502/FunctionalTests.cpp
    components/cpu6502/InterruptTests.cpp
    systems/nes/TestRomTests.cpp
    support/JsonCursor.h)
target_link_libraries(emu_tests PRIVATE emu_core emu_systems emu_system_chip8 emu_system_nes emu_cpu_6502 Catch2::Catch2WithMain)
target_compile_definitions(emu_tests PRIVATE EMU_TEST_ROM_DIR="${CMAKE_CURRENT_SOURCE_DIR}/roms")
emu_set_warnings(emu_tests)
if(MSVC)
    target_compile_definitions(emu_tests PRIVATE _CRT_SECURE_NO_WARNINGS) # std::getenv, sscanf
endif()

# Downloads `url` to `dir/name` unless it is already there.
function(emu_download_test_file url dir name)
    if(NOT EXISTS ${dir}/${name})
        message(STATUS "Downloading ${name}")
        file(DOWNLOAD ${url} ${dir}/${name}.part STATUS status TLS_VERIFY ON)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE ${dir}/${name}.part)
            message(FATAL_ERROR "Download of ${url} failed: ${status}")
        endif()
        file(RENAME ${dir}/${name}.part ${dir}/${name})
    endif()
endfunction()

if(EMU_FETCH_TEST_ROMS)
    # Timendus' CHIP-8 test suite (GPL-3.0): downloaded into the build tree, never committed.
    FetchContent_Declare(chip8_test_suite
        URL https://github.com/Timendus/chip8-test-suite/archive/refs/tags/v4.3.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP ON)
    FetchContent_MakeAvailable(chip8_test_suite)
    target_compile_definitions(emu_tests PRIVATE EMU_CHIP8_TEST_SUITE_DIR="${chip8_test_suite_SOURCE_DIR}/bin")

    # 6502 programs, pinned to fixed commits:
    # Klaus Dormann's functional test (GPL-3.0) and kevtris' nestest with its reference log.
    set(dir ${CMAKE_BINARY_DIR}/testdata/6502)
    emu_download_test_file(
        https://raw.githubusercontent.com/Klaus2m5/6502_65C02_functional_tests/7954e2dbb49c469ea286070bf46cdd71aeb29e4b/bin_files/6502_functional_test.bin
        ${dir} 6502_functional_test.bin)
    foreach(file nestest.nes nestest.log)
        emu_download_test_file(
            https://raw.githubusercontent.com/christopherpow/nes-test-roms/95d8f621ae55cee0d09b91519a8989ae0e64753b/other/${file}
            ${dir} ${file})
    endforeach()
    target_compile_definitions(emu_tests PRIVATE EMU_6502_TEST_ROM_DIR="${dir}")

    # NES test ROMs (blargg and others; freely distributable, collected in christopherpow/nes-test-roms).
    set(dir ${CMAKE_BINARY_DIR}/testdata/nes-test-roms)
    set(EMU_NES_TEST_ROMS
        instr_test-v5/all_instrs.nes instr_misc/instr_misc.nes instr_timing/instr_timing.nes
        cpu_interrupts_v2/cpu_interrupts.nes cpu_dummy_reads/cpu_dummy_reads.nes
        cpu_dummy_writes/cpu_dummy_writes_oam.nes cpu_dummy_writes/cpu_dummy_writes_ppumem.nes
        cpu_exec_space/test_cpu_exec_space_ppuio.nes cpu_exec_space/test_cpu_exec_space_apu.nes
        ppu_vbl_nmi/ppu_vbl_nmi.nes ppu_open_bus/ppu_open_bus.nes ppu_read_buffer/test_ppu_read_buffer.nes
        oam_read/oam_read.nes oam_stress/oam_stress.nes
        apu_test/apu_test.nes apu_reset/4015_cleared.nes apu_reset/4017_timing.nes apu_reset/4017_written.nes
        apu_reset/irq_flag_cleared.nes apu_reset/len_ctrs_enabled.nes apu_reset/works_immediately.nes
        mmc3_test_2/rom_singles/1-clocking.nes mmc3_test_2/rom_singles/2-details.nes
        mmc3_test_2/rom_singles/3-A12_clocking.nes mmc3_test_2/rom_singles/4-scanline_timing.nes
        mmc3_test_2/rom_singles/5-MMC3.nes)
    foreach(rom IN LISTS EMU_NES_TEST_ROMS)
        get_filename_component(sub ${rom} DIRECTORY)
        get_filename_component(name ${rom} NAME)
        emu_download_test_file(
            https://raw.githubusercontent.com/christopherpow/nes-test-roms/95d8f621ae55cee0d09b91519a8989ae0e64753b/${rom}
            ${dir}/${sub} ${name})
    endforeach()
    target_compile_definitions(emu_tests PRIVATE EMU_NES_TEST_ROM_DIR="${dir}")
endif()

if(EMU_FETCH_6502_TESTS AND NOT EMU_SST_65X02_DIR)
    # Tom Harte's SingleStepTests (MIT), pinned: every NMOS opcode, plus the 2A03 variants of
    # the opcodes that differ (ADC/SBC and friends, because the 2A03 has no decimal mode).
    set(commit 2f6980a2d95757486c7bee24355c360e40e2a224)
    set(root ${CMAKE_BINARY_DIR}/testdata/65x02)
    foreach(i RANGE 255)
        math(EXPR hi "${i} / 16")
        math(EXPR lo "${i} % 16")
        string(SUBSTRING "0123456789abcdef" ${hi} 1 h)
        string(SUBSTRING "0123456789abcdef" ${lo} 1 l)
        emu_download_test_file(
            https://raw.githubusercontent.com/SingleStepTests/65x02/${commit}/6502/v1/${h}${l}.json
            ${root}/6502/v1 ${h}${l}.json)
    endforeach()
    foreach(op 61 65 69 6d 71 75 79 7d e1 e5 e9 ed f1 f5 f9 fd eb 63 67 6f 73 77 7b 7f e3 e7 ef f3 f7 fb ff)
        emu_download_test_file(
            https://raw.githubusercontent.com/SingleStepTests/65x02/${commit}/nes6502/v1/${op}.json
            ${root}/nes6502/v1 ${op}.json)
    endforeach()
    set(EMU_SST_65X02_DIR ${root})
endif()
if(EMU_SST_65X02_DIR)
    target_compile_definitions(emu_tests PRIVATE EMU_SST_65X02_DIR="${EMU_SST_65X02_DIR}")
endif()

include(Catch)
catch_discover_tests(emu_tests)
