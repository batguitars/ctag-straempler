file(GLOB SRC_FILES
        ESP32_TFT_library/components/tft/*.c
        ESP32_TFT_library/components/spidriver/*.c
        )

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS ESP32_TFT_library/components/tft ESP32_TFT_library/components/spidriver
        REQUIRES driver esp_driver_gpio esp_driver_spi esp_rom esp_timer)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-function -Wno-unused-but-set-variable -Wno-unused-variable
        # third-party library: keep v5's stricter checks from failing the build
        -Wno-format -Wno-error
        -include ${CMAKE_CURRENT_LIST_DIR}/idf5_compat.h)
