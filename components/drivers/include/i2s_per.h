#pragma once

void init_i2s();
// the format bits v4.1 and v5.5 set differently (i2s_per.c); -1: keep
void i2sPerSetFormatBits(const int bits[4]);
void i2sPerGetFormatBits(int bits[4]);