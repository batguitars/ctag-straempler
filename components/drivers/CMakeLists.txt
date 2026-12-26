file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS "./include"
        REQUIRES ulp ui driver esp_driver_gpio esp_driver_i2s esp_driver_sdmmc esp_driver_sdspi sdmmc fatfs vfs esp_timer)

# a card that stops is started again below the file system (storage.c, card_retry.c)
foreach(fn sdmmc_read_sectors sdmmc_write_sectors)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${fn}" "-u __wrap_${fn}")
endforeach()

set(ulp_app_name ulp_${COMPONENT_NAME})

set(ulp_s_sources ulp/spi-bb.S)

set(ulp_exp_dep_srcs "spi_per.c")

ulp_embed_binary(${ulp_app_name} ${ulp_s_sources} ${ulp_exp_dep_srcs})



