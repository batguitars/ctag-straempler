file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS "./include"
        REQUIRES esp_http_client mbedtls esp_timer fatfs json util ui wifi testharness worm)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-variable -Wno-unused-function)

# hardware AES in short pieces (aes_chunks.c); -u: kept although only the linker refers to it
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_aes_crypt_ctr" "-u__wrap_esp_aes_crypt_ctr")
