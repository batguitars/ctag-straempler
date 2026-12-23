file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
            INCLUDE_DIRS "./include"
            REQUIRES vfs fatfs util json drivers driver esp_driver_i2s esp_driver_gpio testharness macro_osc worm
            LDFRAGMENTS linker.lf)


