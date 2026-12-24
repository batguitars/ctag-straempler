#pragma once

#include <string.h>
#include "tft.h"

// text cut to w pixels, ".." at a cut end
static void fit_text(char *s, int w){
    if(TFT_getStringWidth(s) <= w) return;
    // each character adds its width and 1: the longest beginning that fits with ".." after it
    const int dots = TFT_getStringWidth("..");
    int n = 0, at = 0;
    for(; s[n]; n++){
        char c[2] = {s[n], 0};
        const int cw = TFT_getStringWidth(c) + 1;   // (0: a character the font does not have)
        if(at + cw + dots > w) break;
        at += cw;
    }
    if(n > 0 && s[n] == 0) n--;
    if(n == 0) n = 1;
    strcpy(s + n, "..");                // (needs two bytes more than the text)
}
