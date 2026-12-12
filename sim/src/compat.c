/* Simulator: newlib functions the firmware uses that glibc does not have. */
#include <stdlib.h>
#include "sim_compat.h"

char *utoa(unsigned value, char *str, int base)
{
    char tmp[34];
    int i = 0;
    if (base < 2 || base > 36) { str[0] = '\0'; return str; }
    do {
        int d = value % base;
        tmp[i++] = (char)(d < 10 ? '0' + d : 'a' + d - 10);
        value /= base;
    } while (value);
    int j = 0;
    while (i) str[j++] = tmp[--i];
    str[j] = '\0';
    return str;
}

char *itoa(int value, char *str, int base)
{
    if (value < 0 && base == 10) {
        str[0] = '-';
        utoa(-(unsigned)value, str + 1, base);
        return str;
    }
    return utoa((unsigned)value, str, base);
}
