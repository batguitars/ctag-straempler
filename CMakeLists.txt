# The following lines of boilerplate have to be in your project's CMakeLists
# in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.13)

# pull in idf specific items, config vars etc.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# build options for the firmware's own code, e.g. the audio engine's (audio.c,
# fill_buffer.h): idf.py -D STRAEMPLER_DEFS="PB_MAX_OCTAVES=3;SD_BUF_PSRAM=1" ...
# (ESP-IDF replaces CMAKE_C_FLAGS with its own, so -DCMAKE_C_FLAGS=... does not reach them)
if(DEFINED STRAEMPLER_DEFS)
    idf_build_set_property(COMPILE_DEFINITIONS "${STRAEMPLER_DEFS}" APPEND)
endif()

project(ctag-straempler)

# generate include definitions for hw + fw version
#execute_process(
#        COMMAND bash -c "git describe --tags --abbrev=4"
#        OUTPUT_VARIABLE STRAMPLER_FW)
#string(STRIP ${STRAMPLER_FW} STRAMPLER_FW)
set(STRAMPLER_FW ${PROJECT_VER}) # uses idf derived project version (also from git)
configure_file(${CMAKE_SOURCE_DIR}/strampler_version.h.in ${CMAKE_BINARY_DIR}/gen_include/strampler_version.h @ONLY)
idf_build_set_property(INCLUDE_DIRECTORIES ${CMAKE_BINARY_DIR}/gen_include APPEND)
