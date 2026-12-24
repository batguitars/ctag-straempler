#pragma once
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

void initMP3Engine(QueueHandle_t);
bool decodeMP3File(const char *id);     // true: EV_DECODING_DONE follows; false: not started, no event
// a pool sound's RAW file exists but predates sample rate conversion: its MP3 is not
// 44.1 kHz and its JSN has no "raw_rate" (it plays at the wrong pitch until decoded again)
int mp3NeedsConversion(const char *id);

//void decodeMP3(unsigned char* inputData, unsigned int len, FILE* outfile);