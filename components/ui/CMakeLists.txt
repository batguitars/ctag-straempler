file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS "./include"
        REQUIRES drivers util tft freesound esp_timer driver esp_driver_gpio display testharness game)