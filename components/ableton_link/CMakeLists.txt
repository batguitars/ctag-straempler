# Ableton Link (link/, four small changes: link/VERSION.txt) and what the firmware uses of it (link_sync.cpp)
idf_component_register(SRCS link_sync.cpp
        INCLUDE_DIRS "include"
        REQUIRES audio
        PRIV_REQUIRES lwip esp_wifi esp_netif esp_timer freertos log heap)
# its thread beside WiFi's, away from the audio task
target_compile_definitions(${COMPONENT_LIB} PRIVATE LINK_ESP_TASK_CORE_ID=0 LINK_ESP_TASK_PRIO=12)
target_compile_options(${COMPONENT_LIB} PRIVATE -std=gnu++17 -fexceptions -Wno-multichar)
set(LINK_USE_BUNDLED_ASIO OFF)
include(${CMAKE_CURRENT_LIST_DIR}/link/AbletonLinkConfig.cmake)
target_link_libraries(${COMPONENT_LIB} PRIVATE Ableton::Link)
# lwIP shows it the packets as they come (include/link_hook.h)
idf_component_get_property(lwip lwip COMPONENT_LIB)
target_compile_definitions(${lwip} PRIVATE "ESP_IDF_LWIP_HOOK_FILENAME=\"link_hook.h\"")
target_include_directories(${lwip} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/include)
