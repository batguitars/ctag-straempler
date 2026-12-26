file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS "./include"
        REQUIRES json util tft audio rest-api wifi freesound display esp_timer fatfs macro_osc worm qrcode game ableton_link)

target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-function -Wno-implicit-fallthrough -Wno-unused-but-set-variable -Wno-unused-variable)

