idf_component_register(SRCS display.c screensaver.c
        INCLUDE_DIRS "./include"
        REQUIRES tft ui esp_timer)

# Every pixel the TFT library draws goes through display.c (copy of the screen, holding
# the menus off the panel while the screensaver shows). --wrap redirects tft.c's calls of
# the low-level functions in tftspi.c (a submodule, unchanged); -u makes the linker take
# display.c's wrappers from the archive.
foreach(fn drawPixel send_data TFT_pushColorRep)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=${fn}" "-u __wrap_${fn}")
endforeach()
