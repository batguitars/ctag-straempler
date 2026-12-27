# CTAG Strämpler simulator: the firmware's UI built for the desktop (Linux, SDL2).
#
#   cmake -S sim -B sim/build && cmake --build sim/build -j
#   sim/build/straempler-sim
#
# FatFS and cJSON are taken from ESP-IDF (IDF_PATH), so the simulator uses the same
# versions as the firmware. See sim/README.md.
cmake_minimum_required(VERSION 3.16)
project(straempler_sim C CXX)

set(FW ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(IDF_PATH "$ENV{IDF_PATH}" CACHE PATH "ESP-IDF v5.5 (FatFS and cJSON are taken from it)")
if(NOT EXISTS "${IDF_PATH}/components/fatfs/src/ff.c")
    message(FATAL_ERROR "ESP-IDF not found: set IDF_PATH (environment or -DIDF_PATH=...) to ESP-IDF v5.5")
endif()

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()
option(SIM_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" ON)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
find_package(Threads REQUIRED)

# ---- the firmware's configuration: sdkconfig (or sdkconfig.defaults) -> sdkconfig_gen.h
set(GEN ${CMAKE_BINARY_DIR}/gen)
set(SIM_SDKCONFIG "" CACHE FILEPATH "the firmware configuration to use (default: sdkconfig, else sdkconfig.defaults)")
if(SIM_SDKCONFIG)
    set(SDKCONFIG ${SIM_SDKCONFIG})
elseif(EXISTS ${FW}/sdkconfig)
    set(SDKCONFIG ${FW}/sdkconfig)
else()
    set(SDKCONFIG ${FW}/sdkconfig.defaults)
endif()
add_custom_command(OUTPUT ${GEN}/sdkconfig_gen.h
    COMMAND ${CMAKE_COMMAND} -DIN=${SDKCONFIG} -DOUT=${GEN}/sdkconfig_gen.h
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/sdkconfig_to_header.cmake
    DEPENDS ${SDKCONFIG} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/sdkconfig_to_header.cmake
    COMMENT "Generating sdkconfig_gen.h from ${SDKCONFIG}")
add_custom_target(sdkconfig_gen DEPENDS ${GEN}/sdkconfig_gen.h)

execute_process(COMMAND git describe --always --dirty WORKING_DIRECTORY ${FW}
                OUTPUT_VARIABLE STRAMPLER_FW OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
set(STRAMPLER_FW "${STRAMPLER_FW}-sim")
configure_file(${FW}/strampler_version.h.in ${GEN}/strampler_version.h @ONLY)

# ---- firmware sources, compiled unchanged
set(TFTLIB ${FW}/components/tft/ESP32_TFT_library/components/tft)
file(GLOB FW_SRCS
    ${FW}/main/main.c
    ${FW}/components/ui/ui.c
    ${FW}/components/menu/*.c
    ${FW}/components/util/*.c
    ${FW}/components/helix/*.c
    ${FW}/components/audio/*.c               # the audio engine; its I2S/ADC/GPIO are in src/audio_sim.c
    ${FW}/components/drivers/card_retry.c
    ${FW}/components/testharness/th_cmd.c    # test harness commands, as on the module's console
    ${FW}/components/testharness/th_state.c
    ${FW}/components/testharness/th_fb.c
    ${FW}/components/testharness/th_io.c     # trigger/CV inputs and audio recording, as on the module
    ${FW}/components/testharness/th_sd.c     # the card's speed while the voices play (sdbench)
    ${FW}/components/testharness/th_deck.c
    ${FW}/components/testharness/th_tape.c   # a tape beside the voices (tapebench)
    ${FW}/components/testharness/th_file.c   # get/put: files to and from the card
    ${FW}/components/display/*.c             # copy of the screen, screensaver
    ${FW}/components/freesound/freesound.c   # over src/http_client_sim.c (curl)
    ${FW}/components/rest-api/rest-api.c     # over src/http_server_sim.c (127.0.0.1)
    ${FW}/components/qrcode/qrcodegen.c      # About's QR code
    ${FW}/components/game/*.c                # the easter egg
    ${TFTLIB}/*.c)
list(FILTER FW_SRCS EXCLUDE REGEX ".*/tftspi\\.c$")   # replaced by src/tft_sim.c

set(IDF_SRCS
    ${IDF_PATH}/components/fatfs/src/ff.c
    ${IDF_PATH}/components/fatfs/src/ffunicode.c
    ${IDF_PATH}/components/json/cJSON/cJSON.c)

file(GLOB SIM_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c)

# the web page, embedded as ESP-IDF's EMBED_TXTFILES does: a NUL-terminated array named
# _binary_index_html_start (regenerated when the page changes)
set(INDEX_HTML ${FW}/components/rest-api/html/index.html)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${INDEX_HTML})
file(READ ${INDEX_HTML} INDEX_HEX HEX)
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," INDEX_HEX "${INDEX_HEX}")
file(WRITE ${GEN}/index_html.c
    "/* generated from components/rest-api/html/index.html by sim/CMakeLists.txt */\n"
    "const char index_html_sim[] __asm__(\"_binary_index_html_start\") = { ${INDEX_HEX} 0x00 };\n")
list(APPEND SIM_SRCS ${GEN}/index_html.c)

# the Macro Osc voice engine (components/macro_osc): Plaits and stmlib (C++), as in its
# CMakeLists.txt: TEST, their warnings off; its own wrapper checked
set(MO ${FW}/components/macro_osc)
file(GLOB_RECURSE MO_THIRD_PARTY ${MO}/third_party/plaits/*.cc)
list(APPEND MO_THIRD_PARTY ${MO}/third_party/stmlib/dsp/units.cc ${MO}/third_party/stmlib/utils/random.cc)
set(MO_SRCS ${MO}/macro_osc.cc ${MO}/reverb.cc)
set_source_files_properties(${MO_THIRD_PARTY} PROPERTIES COMPILE_OPTIONS "-w;-include;cstdio")
# (stmlib's STATIC_ASSERT leaves unused typedefs in the headers it includes)
set_source_files_properties(${MO_SRCS} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wno-unused-parameter;-Wno-unused-local-typedefs")

# the WORM voice (components/worm): its speech cores as in its CMakeLists.txt
set(WORM ${FW}/components/worm)
set(WT ${WORM}/third_party)
file(GLOB WORM_THIRD_PARTY ${WT}/*.c ${WT}/english2phoneme/*.c ${WT}/rsynth_2005/*.c ${WT}/rsynth-2.0-port/*.c)
set(WORM_SRCS ${WORM}/worm.c ${WORM}/worm_two.c ${WORM}/worm_voice.c)
# (a library: its headers, audio.h and others, must not hide the firmware's)
add_library(worm STATIC ${WORM_THIRD_PARTY} ${WORM_SRCS})
target_include_directories(worm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${GEN} ${WORM}/include ${WT} ${WT}/rsynth-2.0-port ${WT}/LPC
    ${IDF_PATH}/components/esp_rom/esp32/include)
target_compile_definitions(worm PRIVATE STRAEMPLER_SIM=1)
add_dependencies(worm sdkconfig_gen)
set_source_files_properties(${WORM_THIRD_PARTY} PROPERTIES COMPILE_OPTIONS
    "-w;-std=gnu99;-fgnu89-inline;-fcommon;-fsingle-precision-constant;-fsigned-char;-fpermissive;-include;string.h")
set_source_files_properties(${WORM_SRCS} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
if(SIM_SANITIZE)    # chips' arithmetic on purpose, and packed tables
    set_property(SOURCE ${WORM_THIRD_PARTY} APPEND PROPERTY COMPILE_OPTIONS
        -fno-sanitize=shift,signed-integer-overflow,alignment)
    target_compile_options(worm PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

add_executable(straempler-sim ${SIM_SRCS} ${FW_SRCS} ${IDF_SRCS} ${MO_THIRD_PARTY} ${MO_SRCS})
target_link_libraries(straempler-sim PRIVATE worm -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/worm_state.ld)
set_property(SOURCE ${MO_THIRD_PARTY} ${MO_SRCS} APPEND PROPERTY COMPILE_DEFINITIONS TEST)
add_dependencies(straempler-sim sdkconfig_gen)
set_property(TARGET straempler-sim PROPERTY C_STANDARD 11)
set_property(TARGET straempler-sim PROPERTY C_EXTENSIONS ON)

target_include_directories(straempler-sim PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include      # FreeRTOS / ESP-IDF stand-ins come first
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${GEN}
    ${FW}/main
    ${FW}/components/ui/include
    ${FW}/components/menu/include
    ${FW}/components/util/include
    ${FW}/components/audio/include
    ${FW}/components/drivers/include
    ${FW}/components/testharness/include
    ${FW}/components/macro_osc/include
    ${FW}/components/worm/include
    ${FW}/components/ableton_link/include    # (implementation: src/link_sim.c)
    ${FW}/components/macro_osc/third_party
    ${FW}/components/display/include
    ${FW}/components/freesound/include
    ${FW}/components/rest-api/include
    ${FW}/components/qrcode/include
    ${FW}/components/game/include
    ${FW}/components/wifi/include
    ${FW}/components/helix
    ${FW}/components/helix/include
    ${TFTLIB}
    ${IDF_PATH}/components/fatfs/src
    ${IDF_PATH}/components/json/cJSON
    ${IDF_PATH}/components/esp_rom/esp32/include)   # esp32/rom/tjpgd.h (implementation: src/rom_sim.c)

# firmware code: as lenient as the firmware build; simulator code: strict
set_source_files_properties(${FW_SRCS} ${IDF_SRCS} PROPERTIES COMPILE_OPTIONS
    "-w;-include;${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h")
# as in components/helix/CMakeLists.txt: MIPS selects helix's plain C arithmetic
file(GLOB HELIX_SRCS ${FW}/components/helix/*.c)
set_source_files_properties(${HELIX_SRCS} PROPERTIES COMPILE_DEFINITIONS MIPS COMPILE_OPTIONS -fwrapv)
# helix shifts negative values left on purpose (fixed point); GCC defines that as two's
# complement arithmetic ("GCC does not use the latitude given in C99 and C11 only to treat
# certain aspects of signed '<<' as undefined"), so only that check is off for it
if(SIM_SANITIZE)
    set_property(SOURCE ${HELIX_SRCS} APPEND PROPERTY COMPILE_OPTIONS -fno-sanitize=shift)
    # Plaits' 6-op FM (dx_units.h) shifts negative values left in the same way
    set_property(SOURCE ${MO_THIRD_PARTY} APPEND PROPERTY COMPILE_OPTIONS -fno-sanitize=shift)
endif()
# the test harness's hooks in the audio engine (testharness.h) are on in the simulator
target_compile_definitions(straempler-sim PRIVATE STRAEMPLER_SIM=1)
set_source_files_properties(${SIM_SRCS} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wno-unused-parameter")

# /sdcard paths go to the SD card image (src/sdcard_sim.c)
target_link_options(straempler-sim PRIVATE
    -Wl,--wrap=fopen,--wrap=stat,--wrap=mkdir,--wrap=remove,--wrap=unlink,--wrap=rename
    -Wl,--wrap=opendir,--wrap=readdir,--wrap=closedir
    # as in the firmware: the TFT library's drawing passes through components/display
    -Wl,--wrap=drawPixel,--wrap=send_data,--wrap=TFT_pushColorRep)

if(SIM_SANITIZE)
    target_compile_options(straempler-sim PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(straempler-sim PRIVATE -fsanitize=address,undefined)
endif()

find_package(ZLIB REQUIRED)
target_link_libraries(straempler-sim PRIVATE PkgConfig::SDL2 ZLIB::ZLIB Threads::Threads m)

# unit tests (ctest --test-dir sim/build)
enable_testing()
add_executable(resample-test tests/resample_test.c ${FW}/components/util/resample.c)
target_include_directories(resample-test PRIVATE ${FW}/components/util/include)
target_compile_options(resample-test PRIVATE -Wall -Wextra)
if(SIM_SANITIZE)
    target_compile_options(resample-test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(resample-test PRIVATE -fsanitize=address,undefined)
endif()
target_link_libraries(resample-test PRIVATE m)
add_test(NAME resample COMMAND resample-test)
add_executable(asteroids-test tests/asteroids_test.c ${FW}/components/game/asteroids.c)
target_include_directories(asteroids-test PRIVATE ${FW}/components/game/include)
target_compile_options(asteroids-test PRIVATE -Wall -Wextra -O1)     # 2 million steps: twice as fast
if(SIM_SANITIZE)
    target_compile_options(asteroids-test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(asteroids-test PRIVATE -fsanitize=address,undefined)
endif()
target_link_libraries(asteroids-test PRIVATE m)
add_test(NAME asteroids COMMAND asteroids-test)
add_executable(game-sound-test tests/game_sound_test.c ${FW}/components/audio/game_sound.c)
target_include_directories(game-sound-test PRIVATE ${FW}/components/audio/include)
target_compile_options(game-sound-test PRIVATE -Wall -Wextra)
if(SIM_SANITIZE)
    target_compile_options(game-sound-test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(game-sound-test PRIVATE -fsanitize=address,undefined)
endif()
target_link_libraries(game-sound-test PRIVATE m)
add_test(NAME game-sound COMMAND game-sound-test)

# the clock at a CV jack, the note values
add_executable(net-in-test tests/net_in_test.c ${FW}/components/audio/net_in.c)
target_include_directories(net-in-test PRIVATE ${FW}/components/audio/include)
target_compile_options(net-in-test PRIVATE -Wall -Wextra -O1 -fsanitize=address)
target_link_options(net-in-test PRIVATE -fsanitize=address)
target_link_libraries(net-in-test PRIVATE m)
add_test(NAME net-in COMMAND net-in-test)

add_executable(tempo-test tests/tempo_test.c ${FW}/components/audio/tempo.c)
target_include_directories(tempo-test PRIVATE ${FW}/components/audio/include)
target_compile_options(tempo-test PRIVATE -Wall -Wextra -O1)
if(SIM_SANITIZE)
    target_compile_options(tempo-test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(tempo-test PRIVATE -fsanitize=address,undefined)
endif()
target_link_libraries(tempo-test PRIVATE m)
add_test(NAME tempo COMMAND tempo-test)

# the WORM's cores: a word struck again while it sounds; Play: Once
add_executable(worm-test tests/worm_test.c)
target_include_directories(worm-test PRIVATE ${WORM}/include)
target_compile_options(worm-test PRIVATE -Wall -Wextra -O1)
target_link_libraries(worm-test PRIVATE worm -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/worm_state.ld m)
if(SIM_SANITIZE)
    target_link_options(worm-test PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME worm COMMAND worm-test)
add_test(NAME worm-once COMMAND worm-test once)
add_test(NAME worm-sound COMMAND worm-test sound)

# both voice engines with random settings, triggers and texts
add_executable(worm-fuzz tests/worm_fuzz.c)
target_include_directories(worm-fuzz PRIVATE ${WORM}/include)
target_compile_options(worm-fuzz PRIVATE -Wall -Wextra -O1)
target_link_libraries(worm-fuzz PRIVATE worm -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/worm_state.ld m)
add_executable(macro-osc-fuzz tests/macro_osc_fuzz.cc ${MO}/macro_osc.cc ${MO}/reverb.cc ${MO_THIRD_PARTY})
add_dependencies(macro-osc-fuzz sdkconfig_gen)
target_include_directories(macro-osc-fuzz PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include ${GEN} ${MO}/include ${MO}/third_party)
target_compile_options(macro-osc-fuzz PRIVATE -O1)
target_link_libraries(macro-osc-fuzz PRIVATE m)
if(SIM_SANITIZE)
    target_link_options(worm-fuzz PRIVATE -fsanitize=address,undefined)
    target_compile_options(macro-osc-fuzz PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(macro-osc-fuzz PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME worm-fuzz COMMAND worm-fuzz 1 40000)
add_test(NAME macro-osc-fuzz COMMAND macro-osc-fuzz 5 60000)
add_test(NAME macro-osc-sound COMMAND macro-osc-fuzz sound)

# the LFOs, and the beats they follow
add_executable(lfo-test tests/lfo_test.c ${FW}/components/audio/lfo.c ${FW}/components/audio/tempo.c)
target_include_directories(lfo-test PRIVATE tests/stubs ${FW}/components/audio/include)
target_compile_options(lfo-test PRIVATE -Wall -Wextra -O1)
if(SIM_SANITIZE)
    target_compile_options(lfo-test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(lfo-test PRIVATE -fsanitize=address,undefined)
endif()
target_link_libraries(lfo-test PRIVATE m)
add_test(NAME lfo COMMAND lfo-test)

# the reverb switched on again
add_executable(reverb-test tests/reverb_test.cc ${FW}/components/macro_osc/reverb.cc
    ${FW}/components/macro_osc/third_party/stmlib/dsp/units.cc)
target_include_directories(reverb-test PRIVATE tests/stubs ${FW}/components/macro_osc/include ${FW}/components/macro_osc/third_party)
target_link_libraries(reverb-test PRIVATE m)
add_test(NAME reverb COMMAND reverb-test)

# the sampler's loops and envelope, the card a file in memory (tests/stubs, before the
# simulator's own FreeRTOS and FatFS)
set(AU ${FW}/components/audio)
add_executable(sampler-test tests/sampler_test.c ${AU}/fill_buffer.c ${AU}/modulation.c ${AU}/adsr.c ${AU}/envelope.c ${AU}/audio_utils.c ${AU}/audio_luts.c)
target_include_directories(sampler-test PRIVATE tests/stubs ${AU}/include ${FW}/components/drivers/include ${FW}/components/util/include)
set_property(TARGET sampler-test PROPERTY C_STANDARD 11)
set_property(TARGET sampler-test PROPERTY C_EXTENSIONS ON)
target_compile_options(sampler-test PRIVATE -w -include esp_attr.h)
target_link_libraries(sampler-test PRIVATE m)
add_test(NAME sampler COMMAND sampler-test)

# the distortion's Mix
add_executable(dist-test tests/dist_test.c ${AU}/distortion.c)
add_dependencies(dist-test sdkconfig_gen)
target_include_directories(dist-test PRIVATE $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
set_property(TARGET dist-test PROPERTY C_STANDARD 11)
set_property(TARGET dist-test PROPERTY C_EXTENSIONS ON)
target_compile_options(dist-test PRIVATE -D_GNU_SOURCE -w -O1 -fsanitize=address -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_options(dist-test PRIVATE -fsanitize=address)
target_link_libraries(dist-test PRIVATE m)
add_test(NAME distortion COMMAND dist-test)

# the WORM's render task: the speed held to its core's time
add_executable(worm-core-test tests/worm_core_test.c)
add_dependencies(worm-core-test sdkconfig_gen)
target_include_directories(worm-core-test PRIVATE $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
set_property(TARGET worm-core-test PROPERTY C_STANDARD 11)
set_property(TARGET worm-core-test PROPERTY C_EXTENSIONS ON)
target_compile_options(worm-core-test PRIVATE -w -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_libraries(worm-core-test PRIVATE Threads::Threads m)
add_test(NAME worm-core COMMAND worm-core-test)

# the delay's line of 16 bits a side against floats
add_executable(delay-test tests/delay_test.c ${AU}/delay.c)
target_include_directories(delay-test PRIVATE tests/stubs ${AU}/include)
target_compile_options(delay-test PRIVATE -Wall -Wextra -O1)
if(SIM_SANITIZE)
    target_compile_options(delay-test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(delay-test PRIVATE -fsanitize=address,undefined)
endif()
target_link_libraries(delay-test PRIVATE m)
add_test(NAME delay COMMAND delay-test)

# presets: the settings saved and loaded again, old and damaged ones. The real menu.c, of which only
# what the presets need is linked: --gc-sections drops the pages (so no address sanitizer, which keeps all)
add_executable(preset-test tests/preset_test.c ${FW}/components/menu/menu_preset_data.c ${FW}/components/menu/menu.c
    ${FW}/components/menu/menu_matrix.c ${AU}/lfo.c ${AU}/envelope.c ${AU}/tempo.c ${AU}/audio_luts.c
    ${IDF_PATH}/components/json/cJSON/cJSON.c)
add_dependencies(preset-test sdkconfig_gen)
target_include_directories(preset-test PRIVATE $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
set_property(TARGET preset-test PROPERTY C_STANDARD 11)
set_property(TARGET preset-test PROPERTY C_EXTENSIONS ON)
target_compile_options(preset-test PRIVATE -w -O1 -ffunction-sections -fdata-sections -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_libraries(preset-test PRIVATE m -Wl,--gc-sections)
add_test(NAME preset COMMAND preset-test)

# the live waveforms leave core 0 some time
add_executable(scope-share-test tests/scope_share_test.c)
target_include_directories(scope-share-test PRIVATE ${FW}/components/menu/include)
set_property(TARGET scope-share-test PROPERTY C_STANDARD 11)
add_test(NAME scope-share COMMAND scope-share-test)
add_executable(read-ahead-test tests/read_ahead_test.c)
target_include_directories(read-ahead-test PRIVATE ${AU}/include)
set_property(TARGET read-ahead-test PROPERTY C_STANDARD 11)
add_test(NAME read-ahead COMMAND read-ahead-test)
add_executable(read-stage-test tests/read_stage_test.c ${AU}/sampler_fifo.c)
target_include_directories(read-stage-test PRIVATE ${AU}/include tests/stubs)
set_property(TARGET read-stage-test PROPERTY C_STANDARD 11)
add_test(NAME read-stage COMMAND read-stage-test)

# saving JSON files with the power cut at every step
add_executable(save-test tests/save_test.c ${FW}/components/util/list.c ${IDF_PATH}/components/json/cJSON/cJSON.c)
add_dependencies(save-test sdkconfig_gen)
target_include_directories(save-test PRIVATE $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
set_property(TARGET save-test PROPERTY C_STANDARD 11)
set_property(TARGET save-test PROPERTY C_EXTENSIONS ON)
target_compile_options(save-test PRIVATE -w -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_libraries(save-test PRIVATE Threads::Threads m)
add_test(NAME save COMMAND save-test)

# a card that stops giving data is started again
add_executable(card-test tests/card_test.c ${FW}/components/drivers/card_retry.c)
target_include_directories(card-test PRIVATE ${FW}/components/drivers/include tests/stubs)
set_property(TARGET card-test PROPERTY C_STANDARD 11)
add_test(NAME card COMMAND card-test)

# the tape's storage on a card image, the power cut at every write
add_executable(tape-test tests/tape_test.c ${AU}/tape.c ${FW}/components/util/fileio.c ${FW}/components/util/list.c
    src/sdcard_sim.c ${FW}/components/drivers/card_retry.c ${IDF_SRCS})
add_dependencies(tape-test sdkconfig_gen)
target_include_directories(tape-test PRIVATE src $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
set_property(TARGET tape-test PROPERTY C_STANDARD 11)
set_property(TARGET tape-test PROPERTY C_EXTENSIONS ON)
target_compile_options(tape-test PRIVATE -D_GNU_SOURCE -w -O1 -fsanitize=address -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_options(tape-test PRIVATE -fsanitize=address -Wl,--wrap=ff_disk_write
    -Wl,--wrap=fopen,--wrap=stat,--wrap=mkdir,--wrap=remove,--wrap=unlink,--wrap=rename
    -Wl,--wrap=opendir,--wrap=readdir,--wrap=closedir)
target_link_libraries(tape-test PRIVATE Threads::Threads m)
add_test(NAME tape COMMAND tape-test)

# the tape's playing and recording: the test is the audio task
add_executable(deck-test tests/deck_test.c ${AU}/tape_deck.c ${AU}/tape.c ${AU}/wave.c ${FW}/components/util/fileio.c
    ${FW}/components/util/list.c src/sdcard_sim.c ${FW}/components/drivers/card_retry.c src/freertos_sim.c ${IDF_SRCS})
add_dependencies(deck-test sdkconfig_gen)
target_include_directories(deck-test PRIVATE src $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
set_property(TARGET deck-test PROPERTY C_STANDARD 11)
set_property(TARGET deck-test PROPERTY C_EXTENSIONS ON)
target_compile_options(deck-test PRIVATE -D_GNU_SOURCE "-DSAVE_LATEST=pdMS_TO_TICKS(4000)" -w -O1 -fsanitize=address -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_options(deck-test PRIVATE -fsanitize=address -Wl,--wrap=ff_disk_write,--wrap=ff_disk_read
    -Wl,--wrap=fopen,--wrap=stat,--wrap=mkdir,--wrap=remove,--wrap=unlink,--wrap=rename
    -Wl,--wrap=opendir,--wrap=readdir,--wrap=closedir)
target_link_libraries(deck-test PRIVATE Threads::Threads m)
add_test(NAME deck COMMAND deck-test)
add_test(NAME deck-parts COMMAND deck-test parts)
add_test(NAME deck-pairs COMMAND deck-test pairs)
add_test(NAME deck-sends COMMAND deck-test sends)

# the editor's slice player: the test is the audio task
add_executable(preview-test tests/preview_test.c ${AU}/preview.c src/sdcard_sim.c ${FW}/components/util/fileio.c ${FW}/components/util/list.c
    ${FW}/components/drivers/card_retry.c src/freertos_sim.c ${IDF_SRCS})
add_dependencies(preview-test sdkconfig_gen)
target_include_directories(preview-test PRIVATE src $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
set_property(TARGET preview-test PROPERTY C_STANDARD 11)
set_property(TARGET preview-test PROPERTY C_EXTENSIONS ON)
target_compile_options(preview-test PRIVATE -D_GNU_SOURCE -w -O1 -fsanitize=address -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_options(preview-test PRIVATE -fsanitize=address -Wl,--wrap=ff_disk_read
    -Wl,--wrap=fopen,--wrap=stat,--wrap=mkdir,--wrap=remove,--wrap=unlink,--wrap=rename
    -Wl,--wrap=opendir,--wrap=readdir,--wrap=closedir)
target_link_libraries(preview-test PRIVATE Threads::Threads m)
add_test(NAME preview COMMAND preview-test)

# characters, cut lines and the name entry's text (what is not used of the sources left out)
add_executable(text-test tests/text_test.c ${TFTLIB}/DefaultFont.c)
file(GLOB TEXT_FONTS ${TFTLIB}/*.c)
list(FILTER TEXT_FONTS EXCLUDE REGEX ".*/(tft|tftspi|DefaultFont)\\.c$")
target_sources(text-test PRIVATE ${TEXT_FONTS})
add_dependencies(text-test sdkconfig_gen)
target_include_directories(text-test PRIVATE $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
target_compile_definitions(text-test PRIVATE TFT_COLOR_BITS=16)
set_property(TARGET text-test PROPERTY C_STANDARD 11)
set_property(TARGET text-test PROPERTY C_EXTENSIONS ON)
target_compile_options(text-test PRIVATE -w -fsanitize=address -ffunction-sections -fdata-sections -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_options(text-test PRIVATE -fsanitize=address -Wl,--gc-sections)
target_link_libraries(text-test PRIVATE Threads::Threads m)
add_test(NAME text COMMAND text-test)

# MP3 files that are tagged, damaged or cut, and a full card
add_executable(mp3-test tests/mp3_test.c ${HELIX_SRCS} ${FW}/components/util/resample.c ${IDF_PATH}/components/json/cJSON/cJSON.c)
add_dependencies(mp3-test sdkconfig_gen)
target_include_directories(mp3-test PRIVATE $<TARGET_PROPERTY:straempler-sim,INCLUDE_DIRECTORIES>)
set_property(TARGET mp3-test PROPERTY C_STANDARD 11)
set_property(TARGET mp3-test PROPERTY C_EXTENSIONS ON)
target_compile_options(mp3-test PRIVATE -w -O1 -include ${CMAKE_CURRENT_SOURCE_DIR}/include/sim_compat.h)
target_link_libraries(mp3-test PRIVATE Threads::Threads m)
add_test(NAME mp3 COMMAND mp3-test ${FW}/tools/testharness/ci-card/POOL)

if(SIM_SANITIZE)
    foreach(t sampler-test save-test mp3-test)
        target_compile_options(${t} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(${t} PRIVATE -fsanitize=address,undefined)
    endforeach()
endif()
