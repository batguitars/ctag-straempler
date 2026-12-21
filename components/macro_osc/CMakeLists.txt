# Macro Osc: a macro-oscillator voice engine built on Emilie Gillet's open-source Plaits
# DSP code (MIT licence; see README.md and third_party/). The benchmark (`macroosc`
# harness command) only in the test builds. (The requirements must not depend on the
# config: ESP-IDF resolves them before it.)
file(GLOB_RECURSE plaits_srcs ${CMAKE_CURRENT_SOURCE_DIR}/third_party/plaits/*.cc)
set(third_party_srcs ${plaits_srcs}
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stmlib/dsp/units.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stmlib/utils/random.cc)
set(srcs ${third_party_srcs} macro_osc.cc reverb.cc)
if(CONFIG_STRAEMPLER_TEST_HARNESS)
    list(APPEND srcs macro_osc_bench.cc)
endif()
idf_component_register(SRCS ${srcs}
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "third_party"
        LDFRAGMENTS linker.lf
        REQUIRES esp_timer heap freertos log)
# TEST: stmlib's portable C instead of its ARM assembly (ssat, usat, vsqrt), and Plaits'
# user data (presets in the STM32's flash) left out. The third-party code's warnings are
# not ours to fix; macro_osc.cc's are.
target_compile_definitions(${COMPONENT_LIB} PRIVATE TEST)
set_source_files_properties(${third_party_srcs} PROPERTIES COMPILE_OPTIONS "-w;-include;cstdio")
# (stmlib's STATIC_ASSERT leaves unused typedefs in the headers it includes)
set_source_files_properties(macro_osc.cc macro_osc_bench.cc reverb.cc PROPERTIES COMPILE_OPTIONS "-Wno-unused-local-typedefs")
