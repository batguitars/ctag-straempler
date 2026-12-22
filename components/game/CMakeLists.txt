idf_component_register(SRCS asteroids.c game.c
        INCLUDE_DIRS "./include"
        REQUIRES audio display tft esp_timer heap)
