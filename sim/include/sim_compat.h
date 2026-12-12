/* Simulator: force-included into the firmware sources. Declares newlib extras that
 * glibc lacks (implemented in sim/src/compat.c). */
#pragma once
char *itoa(int value, char *str, int base);
char *utoa(unsigned value, char *str, int base);
/* the firmware's sources get esp_log.h through ESP-IDF headers; some rely on that */
#include "esp_log.h"
