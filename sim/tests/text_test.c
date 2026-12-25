// Text on the display: the font index (tft.c), cutting a long line (textfit.h) and the name
// entry's two lines (textentry.c), against plain versions of each. The firmware's sources;
// what they draw goes nowhere but into the lines counted here.
#include <stdlib.h>
#define DWORD tjpgd_DWORD       // (tjpgd.h's and FatFS's differ on a PC)
#include "../../components/tft/ESP32_TFT_library/components/tft/tft.c"
#undef DWORD
#include "textfit.h"

int _width = 320, _height = 240;    // (tftspi.c's)
static int title_y;                  // (textentry.c's)
static int lines_y[8], n_lines, last_x;
static void t_print(char *s, int x, int y)
{
    if (y == title_y) return;           // (the count of characters)
    if (n_lines == 0 || y != lines_y[n_lines - 1]) lines_y[n_lines++ & 7] = y;
    last_x = x + TFT_getStringWidth(s);
    TFT_X = last_x + 1;
}
static void t_rect(int x, int y, int w, int h, color_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
#define TFT_print t_print
#define TFT_fillRect t_rect
#define TFT_drawRect t_rect
#include "../../components/menu/textentry.c"
#undef TFT_print

static int failed;
static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok   " : "FAIL ", what);
    if (!ok) failed++;
}

// the character looked for from the font's start; its place, 0: none
static int look(const uint8_t *f, int c)
{
    int p = 4;
    while (f[p] != 0xFF) {
        if (f[p] == c) return p;
        const int w = f[p + 2], h = f[p + 3];
        p += 6 + (w ? (w * h - 1) / 8 + 1 : 0);
    }
    return 0;
}
static int plain_width(const char *s)
{
    int n = 0;
    for (; *s; s++) {
        const int p = look(cfont.font, (uint8_t)*s);
        if (!p) continue;
        const int off = (int8_t)cfont.font[p + 4], w = cfont.font[p + 2] + (off > 0 ? off : 0);   // (as far as it reaches)
        n += (w > cfont.font[p + 5] ? w : cfont.font[p + 5]) + 1;
    }
    return n - 1;
}
static void plain_fit(char *s, int w)
{
    if (plain_width(s) <= w) return;
    for (int n = strlen(s) - 1; n > 0; n--) {
        strcpy(s + n, "..");
        if (plain_width(s) <= w) return;
    }
}

int main(void)
{
    static const uint8_t fonts[] = {DEFAULT_FONT, UBUNTU16_FONT, DEJAVU24_FONT, DEJAVU18_FONT, COMIC24_FONT, MINYA24_FONT, TOONEY32_FONT, DEF_SMALL_FONT};
    char msg[160], a[80], b[80];
    int bad = 0, seen = 0;
    srand(1);
    for (int round = 0; round < 3; round++)         // (more fonts than indexes: some are found again)
        for (size_t i = 0; i < sizeof(fonts); i++) {
            TFT_setFont(fonts[i], NULL);
            if (cfont.x_size) continue;
            for (int c = 1; c < 256; c++) {
                const int p = look(cfont.font, c);
                const int r = getCharPtr(c);
                seen += r;
                if (r != (p != 0) || (r && (fontChar.dataPtr != p + 6 || fontChar.charCode != c || fontChar.width != cfont.font[p + 2]))) bad++;
            }
        }
    snprintf(msg, sizeof(msg), "%d characters found where a search of the font finds them, %d not", seen, bad);
    check(seen > 1000 && bad == 0, msg);

    bad = 0;
    for (int k = 0; k < 3000; k++) {
        TFT_setFont(fonts[k % 3], NULL);
        const int len = 1 + rand() % 64, w = 20 + rand() % 300;
        for (int i = 0; i < len; i++) a[i] = k % 7 ? 32 + rand() % 95 : 1 + rand() % 255;
        a[len] = 0;
        strcpy(b, a);
        fit_text(a, w);
        plain_fit(b, w);
        if (strcmp(a, b) != 0) bad++;
    }
    snprintf(msg, sizeof(msg), "3000 lines cut as character by character: %d otherwise", bad);
    check(bad == 0, msg);

    static char name[80];
    text = name;
    title_y = -100;
    int over = 0, wide = 0, cut = 0;
    for (int k = 0; k < 20000; k++) {
        len = 40 + rand() % 25;
        for (int i = 0; i < len; i++) text[i] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"[rand() % 62];
        text[len] = 0;
        n_lines = 0;
        draw_text();
        if (n_lines > 2) over++;
        if (last_x > _width) wide++;
        TFT_setFont(UBUNTU16_FONT, NULL);
        cut += plain_width(text) > 2 * (_width - 14);
    }
    snprintf(msg, sizeof(msg), "20000 names of 40 to 64 characters (%d cut): %d on three lines, %d too wide", cut, over, wide);
    check(over == 0 && wide == 0, msg);
    printf("%d failed\n", failed);
    return failed != 0;
}
