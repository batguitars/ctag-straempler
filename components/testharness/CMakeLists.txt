# The test harness is built only with CONFIG_STRAEMPLER_TEST_HARNESS (sdkconfig.test);
# without it the component has no sources and testharness.h's hooks expand to nothing.
# (The requirements must not depend on the config: ESP-IDF resolves them before it.)
set(srcs)
if(CONFIG_STRAEMPLER_TEST_HARNESS)
    set(srcs th_cmd.c th_state.c th_fb.c th_io.c th_uart.c th_sd.c th_tape.c th_deck.c th_file.c)
endif()
idf_component_register(SRCS ${srcs}
        INCLUDE_DIRS "./include"
        REQUIRES drivers ui menu util wifi json display esp_driver_uart vfs esp_timer fatfs macro_osc worm game ableton_link)
