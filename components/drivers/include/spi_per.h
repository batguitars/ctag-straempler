#pragma once

void initSpiPer(QueueHandle_t queueui);

// sends a 16 bit word ((register << 9) | data) to the WM8731 codec through the ULP, which
// owns its SPI lines; waits until it is sent. 0 on success, -1 if the ULP did not take it.
int spiPerCodecWrite(uint16_t word);
// sends the codec's whole setup again, as at start-up (reset, master, clocks, power, paths,
// levels), through the ULP; waits until it is sent (a few ms). 0 on success, -1 if not.
int spiPerCodecSetup(void);
