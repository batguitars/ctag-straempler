/* Simulator: ESP32 ROM functions. The JPEG decoder is in the chip's ROM; the firmware only
 * shows BMP images, so JPEG is reported as unsupported. (Kept in its own file: tjpgd.h's
 * DWORD differs from FatFS's on a 64-bit host.) */
#include "esp32/rom/tjpgd.h"

JRESULT jd_prepare(JDEC *jd, UINT (*infunc)(JDEC *, BYTE *, UINT), void *pool, UINT sz_pool, void *dev)
{
    (void)jd; (void)infunc; (void)pool; (void)sz_pool; (void)dev;
    return JDR_FMT3;
}

JRESULT jd_decomp(JDEC *jd, UINT (*outfunc)(JDEC *, void *, JRECT *), BYTE scale)
{
    (void)jd; (void)outfunc; (void)scale;
    return JDR_FMT3;
}
