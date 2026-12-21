option(EMU_FETCH_TEST_ROMS "Download third-party test ROM suites (not redistributed in this repository)" ON)
option(EMU_FETCH_6502_TESTS "Download Tom Harte's 6502 SingleStepTests (~1.1 GB)" OFF)
set(EMU_SST_65X02_DIR "" CACHE PATH "Checkout of github.com/SingleStepTests/65x02 (optional)")
option(EMU_FETCH_Z80_TESTS "Download the Z80 SingleStepTests (~1.4 GB)" OFF)
set(EMU_SST_Z80_DIR "" CACHE PATH "Checkout of github.com/SingleStepTests/z80 (optional)")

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
    components/cpuz80/SingleStepTests.cpp
    components/cpuz80/ZexTests.cpp
    components/cpuz80/Z80Tests.cpp
    components/sn76489/Sn76489Tests.cpp
    components/m6532/Mos6532Tests.cpp
    systems/nes/TestRomTests.cpp
    systems/sms/SmsTests.cpp
    systems/atari2600/TiaTests.cpp
    systems/atari2600/TiaAudioTests.cpp
    systems/atari2600/CartridgeTests.cpp
    systems/atari2600/A26SystemTests.cpp
    support/JsonCursor.h)
target_link_libraries(emu_tests PRIVATE emu_core emu_systems emu_system_chip8 emu_system_nes emu_system_sms emu_system_atari2600 emu_cpu_6502 emu_cpu_z80 emu_sound_sn76489 emu_io_m6532 Catch2::Catch2WithMain)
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

    # Z80 instruction exercisers ZEXDOC / ZEXALL (Frank Cringle, GPL-2.0), CP/M versions,
    # pinned to a fixed commit.
    set(dir ${CMAKE_BINARY_DIR}/testdata/z80)
    foreach(file zexdoc.com zexall.com)
        emu_download_test_file(
            https://raw.githubusercontent.com/agn453/ZEXALL/8f71d418bae69a476a5a0e5c6e122c8801b8d9f4/${file}
            ${dir} ${file})
    endforeach()
    target_compile_definitions(emu_tests PRIVATE EMU_Z80_TEST_DIR="${dir}")

    # ZEXALL for the Master System (Maxim's zexall-sms, GPL-2.0), release v0.21, checked by hash.
    # It also prints its results to the SDSC debug console, which the test reads.
    set(dir ${CMAKE_BINARY_DIR}/testdata/sms)
    emu_download_test_file(
        https://github.com/maxim-zhao/zexall-sms/releases/download/v0.21/ZEXALL-SMS-0.21.zip
        ${dir} zexall-sms-0.21.zip)
    file(SHA256 ${dir}/zexall-sms-0.21.zip hash)
    if(NOT hash STREQUAL "704e39402516fba832b923395c7579b617896e1f00d2f036696342ab4b5fde7c")
        message(FATAL_ERROR "${dir}/zexall-sms-0.21.zip does not have the expected SHA-256; delete it to download it again")
    endif()
    if(NOT EXISTS ${dir}/zexall.sms)
        file(ARCHIVE_EXTRACT INPUT ${dir}/zexall-sms-0.21.zip DESTINATION ${dir} PATTERNS zexall.sms)
    endif()
    target_compile_definitions(emu_tests PRIVATE EMU_SMS_TEST_ROM_DIR="${dir}")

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

if(EMU_FETCH_Z80_TESTS AND NOT EMU_SST_Z80_DIR)
    # SingleStepTests for the Z80 (MIT), pinned: 1,604 files, one per instruction form.
    set(commit ebe1875d48f374bcfd4b505d8eb8ee751568b5f7)
    set(root ${CMAKE_BINARY_DIR}/testdata/z80-sst)
    set(names "")
    foreach(i RANGE 255)
        math(EXPR hi "${i} / 16")
        math(EXPR lo "${i} % 16")
        string(SUBSTRING "0123456789abcdef" ${hi} 1 h)
        string(SUBSTRING "0123456789abcdef" ${lo} 1 l)
        set(op "${h}${l}")
        if(NOT op MATCHES "^(cb|dd|ed|fd)$")
            list(APPEND names "${op}" "dd ${op}" "fd ${op}")
        endif()
        list(APPEND names "cb ${op}" "dd cb __ ${op}" "fd cb __ ${op}")
        # ED: $40-$7F and the block instructions
        if((i GREATER_EQUAL 64 AND i LESS 128) OR op MATCHES "^[ab][0-38-b]$")
            list(APPEND names "ed ${op}")
        endif()
    endforeach()
    foreach(name IN LISTS names)
        string(REPLACE " " "%20" url_name "${name}")
        emu_download_test_file(
            https://raw.githubusercontent.com/SingleStepTests/z80/${commit}/v1/${url_name}.json
            ${root}/v1 "${name}.json")
    endforeach()
    set(EMU_SST_Z80_DIR ${root})
endif()
if(EMU_SST_Z80_DIR)
    target_compile_definitions(emu_tests PRIVATE EMU_SST_Z80_DIR="${EMU_SST_Z80_DIR}")
endif()

include(Catch)
catch_discover_tests(emu_tests)
