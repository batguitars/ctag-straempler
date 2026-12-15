# Macro Osc: a macro-oscillator voice engine built on Emilie Gillet's open-source Plaits
# DSP code (MIT licence; see README.md and third_party/). For now only the test builds
# compile it, for the benchmark (`macroosc` harness command): the release firmware does
# not grow until it is wired in as an engine. (The requirements must not depend on the
# config: ESP-IDF resolves them before it.)
set(srcs)
if(CONFIG_STRAEMPLER_TEST_HARNESS)
    file(GLOB_RECURSE plaits_srcs ${CMAKE_CURRENT_SOURCE_DIR}/third_party/plaits/*.cc)
    set(srcs ${plaits_srcs}
        third_party/stmlib/dsp/units.cc
        third_party/stmlib/utils/random.cc
        macro_osc_bench.cc)
endif()
idf_component_register(SRCS ${srcs}
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "third_party"
        REQUIRES esp_timer heap freertos)
if(srcs)
    # TEST: stmlib's portable C instead of its ARM assembly (ssat, usat, vsqrt), and
    # Plaits' user data (presets in the STM32's flash) left out. Third-party code: its
    # warnings are not ours to fix.
    target_compile_definitions(${COMPONENT_LIB} PRIVATE TEST)
    target_compile_options(${COMPONENT_LIB} PRIVATE -w -include cstdio)
endif()
