file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS "./include"
        REQUIRES vfs util json esp_http_server freesound fatfs wifi worm audio
        # the web page; edit html/index.html, it is embedded at build time
        EMBED_TXTFILES html/index.html)
