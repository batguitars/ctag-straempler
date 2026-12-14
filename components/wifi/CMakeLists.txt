file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS "./include"
        REQUIRES nvs_flash esp_wifi esp_netif esp_timer mdns util esp_app_format)
