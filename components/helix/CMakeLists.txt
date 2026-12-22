file(GLOB SRC_FILES *.c)

idf_component_register(SRCS ${SRC_FILES}
        INCLUDE_DIRS "./include"
        REQUIRES )

target_compile_definitions(${COMPONENT_LIB} PRIVATE MIPS)
# -fwrapv: a damaged MP3 makes the fixed point sums overflow; they wrap round (noise)
target_compile_options(${COMPONENT_LIB} PRIVATE -fwrapv -mlongcalls -Wno-unused-variable -Wno-unused-but-set-variable -Wno-strict-aliasing)
