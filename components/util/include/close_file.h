// Closing a file that was written, when the card fails for a moment: FatFS then keeps the file locked, and it
// could not be opened, removed or written again until the next start. So it is tried again, for half a second.
#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <unistd.h>
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define CLOSE_TRIES 10
#define CLOSE_WAIT pdMS_TO_TICKS(50)

// FR_OK: all of it is on the card (if every write before was)
static inline FRESULT close_file(FIL *f)
{
    FRESULT fr = f_close(f);
    for (int i = 0; i < CLOSE_TRIES && fr != FR_OK && fr != FR_INVALID_OBJECT; i++)
    {
        vTaskDelay(CLOSE_WAIT);
        fr = f_close(f);
    }
    return fr;
}

// The same for stdio's: its fclose gives the file up whatever happens, so the writing has to be over before
static inline bool close_stream(FILE *f)
{
    bool ok = fflush(f) == 0;
    for (int i = 0; i < CLOSE_TRIES && fsync(fileno(f)) != 0 && errno == EIO; i++) vTaskDelay(CLOSE_WAIT);
    return fclose(f) == 0 && ok;
}
