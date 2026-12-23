# The WORM's speech cores (README.md) as a voice engine
set(tp ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
file(GLOB worm_srcs ${tp}/*.c ${tp}/english2phoneme/*.c ${tp}/rsynth_2005/*.c ${tp}/rsynth-2.0-port/*.c)
set(srcs ${worm_srcs} worm.c worm_two.c worm_voice.c)
if(CONFIG_STRAEMPLER_TEST_HARNESS)
    list(APPEND srcs worm_bench.c)
endif()
idf_component_register(SRCS ${srcs}
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "third_party" "third_party/rsynth-2.0-port" "third_party/LPC"
        LDFRAGMENTS linker.lf
        REQUIRES heap freertos esp_hw_support esp_timer log)
# As its Makefile: gnu99, float constants, signed char, common symbols. The third-party
# code's warnings are not ours to fix; worm.c's are.
set_source_files_properties(${worm_srcs} PROPERTIES COMPILE_OPTIONS
    "-w;-std=gnu99;-fgnu89-inline;-fcommon;-fsingle-precision-constant;-fsigned-char;-fpermissive;-include;string.h")
