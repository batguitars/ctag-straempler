file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS "./include"
        REQUIRES vfs util json esp_http_server freesound fatfs wifi worm audio
        )

# the web page; edit html/index.html: it is compressed and embedded at build time (_binary_index_html_gz_start)
idf_build_get_property(python PYTHON)
set(page ${CMAKE_CURRENT_LIST_DIR}/html/index.html)
set(page_gz ${CMAKE_CURRENT_BINARY_DIR}/index.html.gz)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${page})
execute_process(COMMAND ${python} ${CMAKE_CURRENT_LIST_DIR}/gzip_page.py ${page} ${page_gz} COMMAND_ERROR_IS_FATAL ANY)
target_add_binary_data(${COMPONENT_LIB} ${page_gz} BINARY)
