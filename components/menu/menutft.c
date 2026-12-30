#include "menu.h"
#include "distortion.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>
#include <ctype.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "tft.h"
#include "string_tools.h"
#include "macro_osc.h"
#include "worm.h"
#include "menutft.h"
#include "textfit.h"
#include "freesound.h"
#include "rest-api.h"
#include "fileio.h"
#include "menu_items.h"
#include "fixed.h"
#include "audio_luts.h"
#include "audio_luts.h"
#include "list.h"

// the list (print_name_list) on the screen as last drawn, for a turn to redraw only the rows
// that change; anything else that clears the menu area, and any press, forgets it
static struct {
    bool valid;
    const char *const *names;
    int count, first, sel, foot;
    bool title;
} shown_list;

void menuTFTListForget(void){ shown_list.valid = false; }

static void menu_clear(color_t c){
    shown_list.valid = false;
    TFT_fillWindow(c);
}

#include "freertos/timers.h"
#include "freertos/task.h"
#include "strampler_version.h"
#include "recorder.h"
#include "wifi.h"
#include "sysinfo.h"
#include <stdarg.h>
#include "ff.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "menu_playview.h"
#include "tempo.h"
#include <math.h>
#include "qrcodegen.h"
#include "vfilter.h"
#include "fast_math.h"

//definitions for element highlighting and selection
int _cur_row = 0, _cur_el = -1;
list_t *_bbox_list = NULL;

//definitions for general menu elements

static vec2d_t adsrStartPoint;
static vec2d_t curAdsrPoints[4];
static vec2d_t prevAdsrPoints[4];


//Menu printing functions
//-------------------------------------------------------------------------------------------------------
// rows with no effect now, drawn dim (still selectable): for one item list only, so no other
// page picks the mask up
static const char *const *dim_items;
static uint32_t dim_rows;
static const color_t dim_colour = {80, 80, 80};

void menuTFTSetDimRows(const char *const *items, uint32_t rows){
    dim_items = items;
    dim_rows = rows;
}

static int dimmed(const char *const *items, int row){
    return items == dim_items && row >= 0 && row < 32 && (dim_rows >> row & 1);
}

void menuTFTPrintMenu(const char *const *items, const int* n_items){
    int y = 0, x = 4;
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;
    menu_clear(_bg);
    int i;
    _cur_row = 0;
    for(i = 0; i < *n_items; i++){
        _fg = dimmed(items, i) ? dim_colour : TFT_LIGHTGREY;
        TFT_print((char *)items[i], x, 3 + (TFT_getfontheight() + 3) *_cur_row);
        _cur_row++;
    }
    _fg = TFT_LIGHTGREY;
}

void menuTFTPrintMenuH(const char *const *items, const int* n_items){
    int x = 4, w = 0;
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    menu_clear(TFT_BLACK);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    for(int i=0; i < *n_items; i++){
        w = TFT_getStringWidth((char*)items[i]);
        TFT_print((char *)items[i], x, 4);
        x += w + 8;
    }
}

void menuTFTPrintMenuHSpaced(const char *const *items, const int* n_items){
    int x1 = 0, x2 = 4, w = 0, y = 4;
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    menu_clear(TFT_BLACK);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    int x_incr = _width / *n_items;
    for(int i=0; i < *n_items; i++){
        w = TFT_getStringWidth((char *)items[i]);
        int x_offset = (x_incr/2) -  w/2;
        TFT_print((char *)items[i], x1 + x_offset, y);
        x1 += x_incr;
    }    
}

// The main tabs: boxes from x = 1, each its text's width + MAIN_TAB_PAD, so the six tabs end
// at x = 244, clear of the clock (which starts at x = 251, see menuTFTPrintTime).
#define MAIN_TAB_PAD 5
void menuTFTPrintMainMenus(){
    int x = 3, w = 0;
    _fg = TFT_WHITE;
	_bg = (color_t){ 64, 64, 64 };
    TFT_setFont(DEFAULT_FONT, NULL);
	TFT_fillRect(0, 0, _width-1, TFT_getfontheight()+8, _bg);
    TFT_X = 0;
    for(int i=0; i < n_main_menus; i++){
        w = TFT_getStringWidth((char*)main_menus[i]);
        TFT_print((char *)main_menus[i], x, 4);
        x += w + MAIN_TAB_PAD;
    }
}

// More > About, three pages (turning the encoder goes round): the module, the system, the
// web page's address as a QR code.
// full: clear first (a new page); otherwise (once a second, for uptime, memory and signal)
// only lines whose text changed are cleared and written again, so nothing flickers.
#define ABOUT_LINES 12
EXT_RAM_BSS_ATTR static char about_last[ABOUT_LINES][48];
static int about_idx, about_count;  // lines drawn now, and in the last drawing

static void about_line(const char *fmt, ...)
{
    char line[48];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    int i = about_idx++;
    if (i < ABOUT_LINES) {
        if (strcmp(about_last[i], line) == 0) {   // unchanged: skip, but keep the position
            TFT_Y += dispWin.y1;   // as TFT_print(line, 4, TFT_Y) would: y is relative to the window
            return;
        }
        strcpy(about_last[i], line);
    }
    TFT_fillRect(0, TFT_Y, _width, TFT_getfontheight() + 4, TFT_BLACK);
    TFT_print(line, 4, TFT_Y);
}

static int count_jsn(const char *dir)
{
    FF_DIR d;
    FILINFO fi;
    int n = 0;
    if (f_opendir(&d, dir) != FR_OK) return -1;
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        size_t l = strlen(fi.fname);
        if (!(fi.fattrib & AM_DIR) && l > 4 && strcasecmp(fi.fname + l - 4, ".JSN") == 0) n++;
    }
    f_closedir(&d);
    return n;
}

static void fmt_bytes(char *buf, size_t n, uint64_t b)
{
    if (b >= 1000ULL * 1000 * 1000) snprintf(buf, n, "%.1f GB", b / 1e9);
    else snprintf(buf, n, "%.0f MB", b / 1e6);
}

// About page 2's card figures: f_getfree may scan the whole FAT (seconds on a large card when
// its free count is not recorded) and the counts read two folders, so a task of its own does
// it and the once-a-second refresh shows the result. The figures stay for the next visit.
typedef struct { char card[56]; int n_pool, n_usr; } card_info_t;
static card_info_t card_info;
static volatile bool card_ready, card_busy;

static void card_scan_task(void *arg)
{
    (void)arg;
    card_info_t ci = {0};   // zeroed: the string's last byte stays 0 even if read mid-copy
    FATFS *fs;
    DWORD free_cl;
    if (f_getfree("", &free_cl, &fs) == FR_OK) {
#if FF_MAX_SS != FF_MIN_SS
        uint64_t cl = (uint64_t)fs->csize * fs->ssize;
#else
        uint64_t cl = (uint64_t)fs->csize * FF_MAX_SS;
#endif
        char a[16], b[16];
        fmt_bytes(a, sizeof(a), free_cl * cl);
        fmt_bytes(b, sizeof(b), (uint64_t)(fs->n_fatent - 2) * cl);
        const uint64_t real = cardTooSmall(fs);
        if (real) {
            fmt_bytes(a, sizeof(a), real);
            snprintf(ci.card, sizeof(ci.card), "Card: %s, set up as %s!", a, b);
        } else snprintf(ci.card, sizeof(ci.card), "Card: %s of %s free", a, b);
    } else {
        snprintf(ci.card, sizeof(ci.card), "Card: not readable");
    }
    ci.n_pool = count_jsn("/POOL");
    ci.n_usr = count_jsn("/USR");
    card_ready = false;     // the menu reads card_info only while card_ready
    __sync_synchronize();   // the copy stays between the two flag writes (the menu runs on the other core)
    card_info = ci;
    __sync_synchronize();
    card_ready = true;
    card_busy = false;
    vTaskDelete(NULL);
}

static void card_scan_start(void)
{
    if (card_busy) return;
    card_busy = true;
    if (xTaskCreate(card_scan_task, "about_card", 4096, NULL, 2, NULL) != pdPASS) card_busy = false;
}

// About's third page: the web page's address as a QR code, to open it on a phone
static void about_qr(bool full)
{
    static char shown[24];
    char ip[16], url[24] = "";
    if (wifiGetIP(ip, sizeof(ip))) snprintf(url, sizeof(url), "http://%s", ip);
    if (!full && strcmp(url, shown) == 0) return;       // once a second: only when it changed
    snprintf(shown, sizeof(shown), "%s", url);
    menu_clear(TFT_BLACK);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    if (!url[0]) {
        TFT_print("WiFi: not connected", 4, 4);
        _fg = TFT_LIGHTGREY;
        TFT_print("The web page needs the network", 4, 4 + 2 * (TFT_getfontheight() + 3));
        _fg = TFT_WHITE;
        return;
    }
    // "http://" and up to 15 characters fit version 2 (25 modules) at medium error correction
    uint8_t qr[qrcodegen_BUFFER_LEN_FOR_VERSION(3)], tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(3)];
    if (!qrcodegen_encodeText(url, tmp, qr, qrcodegen_Ecc_MEDIUM, 1, 3, qrcodegen_Mask_AUTO, true)) {
        TFT_print(url, 4, 4);
        return;
    }
    const int n = qrcodegen_getSize(qr);
    const int top = TFT_getfontheight() + 10;
    // the window's height below the title, less a line for the address under the code
    const int room = (_height - (TFT_getfontheight() + 9)) - top - (TFT_getfontheight() + 4);
    const int scale = room / (n + 4);                                   // a quiet zone of 2 modules each side
    const int side = scale * (n + 4), x0 = (_width - side) / 2;
    TFT_print("Scan to open the web page:", CENTER, 4);
    TFT_fillRect(x0, top, side, side, TFT_WHITE);
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (qrcodegen_getModule(qr, x, y))
                TFT_fillRect(x0 + (x + 2) * scale, top + (y + 2) * scale, scale, scale, TFT_BLACK);
    _fg = TFT_LIGHTGREY;
    TFT_print(url, CENTER, top + side + 2);
    _fg = TFT_WHITE;
}

void menuTFTPrintAbout(int page, bool full){
    if (page == 2) {
        TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
        about_qr(full);
        return;
    }
    // the card's figures change rarely and take a moment: read on a new page only
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    if (full) {
        menu_clear(TFT_BLACK);
        memset(about_last, 0, sizeof(about_last));
    }
    about_idx = 0;
    _fg = TFT_WHITE;
	_bg = TFT_BLACK;
    TFT_Y = 4;
    if (page == 0) {
        about_line("Version: %s", STRAMPLER_FW_VERSION);
        TFT_Y += TFT_getfontheight();
        about_line("Forestcaver");
        TFT_Y += TFT_getfontheight();
        char ip[16];
        int rssi;
        uint8_t mac[6];
        if (wifiGetIP(ip, sizeof(ip))) {
            about_line("Web: http://%s", ip);   // at most 27 characters
            about_line("or http://ctag-modular.local");
            char ssid[33];
            if (sysinfoSSID(ssid, sizeof(ssid))) about_line("WiFi: %s", ssid);
            if (sysinfoRSSI(&rssi)) about_line("Signal: %d dBm", rssi);
        } else {
            about_line("WiFi: not connected");
        }
        if (sysinfoMAC(mac))
            about_line("MAC %02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        _fg = TFT_LIGHTGREY;
        about_line("Turn for system info and a QR code");
    } else {
        if (full) card_scan_start();
        about_line("Built %s", sysinfoBuildDate());
        if (card_ready) {
            about_line("%s", card_info.card);
            about_line("Sounds: %d Freesound, %d own", card_info.n_pool < 0 ? 0 : card_info.n_pool,
                       card_info.n_usr < 0 ? 0 : card_info.n_usr);
        } else {
            about_line("Card: reading...");
            about_line("Sounds: counting...");
        }
        size_t ifree, imin, pfree;
        sysinfoMemory(&ifree, &imin, &pfree);
        about_line("RAM %u KB free (lowest %u)", (unsigned)(ifree / 1024), (unsigned)(imin / 1024));
        about_line("PSRAM %.1f MB free", pfree / (1024.0 * 1024.0));
        int64_t up = esp_timer_get_time() / 1000000;
        if (up >= 86400) about_line("Up %d d %02d:%02d:%02d", (int)(up / 86400), (int)(up / 3600 % 24),
                                    (int)(up / 60 % 60), (int)(up % 60));
        else about_line("Up %02d:%02d:%02d", (int)(up / 3600), (int)(up / 60 % 60), (int)(up % 60));
        about_line("Last start: %s", sysinfoResetReason());
        int st = freesoundLastStatus();
        if (!freesoundHasToken()) about_line("Freesound: no API key");
        else if (st == 0) about_line("Freesound: key set, unused");
        else if (st == 200) about_line("Freesound: key set, last OK");
        else if (st < 0) about_line("Freesound: no connection");
        else about_line("Freesound: last HTTP %d", st);
        _fg = TFT_LIGHTGREY;
        about_line("Turn back");
    }
    // fewer lines than last time (WiFi lost, say): the old last lines would stay on the screen
    if (!full && about_idx != about_count) {
        menuTFTPrintAbout(page, true);
        return;
    }
    about_count = about_idx;
}

// The Voice page: its values, then (from row VOICE_FIRST_SUB) the pages it opens, below a
// line in a gap of VOICE_SUB_GAP pixels (a whole row until the Macro Osc row, 2026-12)
#define VOICE_FIRST_SUB 9
#define VOICE_SUB_GAP 6

// the top of row i: a pixel closer than on the other pages, so that the 14 rows fit
static int voice_row_y(int i){
    return (TFT_getfontheight() + 2) * i + (i >= VOICE_FIRST_SUB ? VOICE_SUB_GAP : 0);
}

void menuTFTPrintVoiceMenu(){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    int x = 4;
    _bg = TFT_BLACK;
    menu_clear(_bg);
    int i;
    _cur_row = 0;
    _fg = TFT_LIGHTGREY;
    for(i=0; i<n_voice_menus; i++){
        if(i == VOICE_FIRST_SUB)
            TFT_drawFastHLine(2, voice_row_y(i) - VOICE_SUB_GAP / 2 + 1, _width - 2, TFT_WHITE);
        TFT_print((char *)voice_menus[i], x, 3 + voice_row_y(i));
        _cur_row++;
    }
    _fg = TFT_LIGHTGREY;
}

#define ADSR_LOWER 11            // the curve, below the page's six rows
void menuTFTPrintADSRMenu(){
    menuTFTPrintMenu(adsr_menus, &n_adsr_menus);
    TFT_drawRect(16, TFT_getfontheight() * 7 + ADSR_LOWER, _width - 32, (TFT_getfontheight() * 8) + 8 , TFT_WHITE);
}

void menuTFTPrintPlaymodeMenu(){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width, _height);
    
    _bg = TFT_BLACK;
    menu_clear(_bg);
    int i, x = 4;
    _cur_row = 0;
    _fg = TFT_LIGHTGREY;
    for(i=0; i<n_playmode_menus; i++){
        TFT_print((char *)playmode_menus[i], x, 3 + (TFT_getfontheight() + 3) *_cur_row);
        _cur_row++;
    }

    TFT_drawRect(4, (TFT_getfontheight() * 8) + 12, _width - 8, PLAYVIEW_H + 6, TFT_WHITE);     // (menuTFTPrintPlaymodeIndicators or ...Slice)
}

// at the right edge of rows that scroll: where the shown ones are among all; nothing where all are shown
#define SCROLL_BAR_W 3              // the lists' frames end before it
static void scroll_bar(int top, int h, int first, int shown, int count){
    if(count <= shown || shown <= 0) return;
    const int x = _width - SCROLL_BAR_W, len = h * shown / count > 8 ? h * shown / count : 8;
    const int y = (h - len) * first / (count - shown);
    const color_t track = {48, 48, 48};
    if(y > 0) TFT_fillRect(x, top, SCROLL_BAR_W, y, track);
    TFT_fillRect(x, top + y, SCROLL_BAR_W, len, TFT_LIGHTGREY);
    if(y + len < h) TFT_fillRect(x, top + y + len, SCROLL_BAR_W, h - y - len, track);
}

// the matrix page: MATRIX_SHOWN of its rows, from mtx_first on
#define MATRIX_ROW_H (TFT_getfontheight() + 6)
#define MATRIX_TOP (TFT_getfontheight() * 2 + 18)
static int mtx_first, mtx_n;
static const uint8_t *mtx_rows;
#define MATRIX_ON_PAGE (mtx_n - mtx_first < MATRIX_SHOWN ? mtx_n - mtx_first : MATRIX_SHOWN)

// row is to be seen. true: the rows moved for it, the page is to be drawn again
bool menuTFTMatrixShow(int row, const uint8_t *rows, int n){
    const int was = mtx_first;
    mtx_rows = rows;
    mtx_n = n;
    if(mtx_first > n - MATRIX_SHOWN) mtx_first = n > MATRIX_SHOWN ? n - MATRIX_SHOWN : 0;     // (rows went)
    if(row < mtx_first) mtx_first = row;
    if(row >= mtx_first + MATRIX_SHOWN) mtx_first = row - MATRIX_SHOWN + 1;
    return mtx_first != was;
}

void menuTFTPrintMatrixMenu(const matrix_ui_row_t *matrix){
    TFT_setclipwin(0,TFT_getfontheight()+8, _width-1, _height);
    TFT_saveClipWin();

    
    _bg = TFT_BLACK;
    menu_clear(_bg);
    int x_inc = _width/3;
    int w = 0;
    int x = 0;
    char tmp[15];
    _cur_row = 1;
    _fg = TFT_LIGHTGREY;

    //Draw top row
    for(int i = 0; i < n_cv_matrix_items; i++){
        w = TFT_getStringWidth((char*)cv_matrix_items[i]);
        TFT_setclipwin(x,TFT_getfontheight()+9, x + x_inc, _height);
        //menu_clear(TFT_RED);
        TFT_print((char *)cv_matrix_items[i], CENTER, 4);
        x+= x_inc;
        TFT_resetclipwin();
    }

    TFT_restoreClipWin();
    TFT_drawFastHLine(0, TFT_getfontheight()+8, _width, TFT_WHITE);
    const int v_len = TFT_getfontheight() + 8 + MATRIX_ROW_H * MATRIX_SHOWN;
    TFT_drawFastVLine(x_inc, 1, v_len, TFT_WHITE);
    TFT_drawFastVLine(x_inc * 2, 1, v_len, TFT_WHITE);

    //Draw horizontal lines
    TFT_setclipwin(0, MATRIX_TOP, _width - 1, _height);
    for(int k = 1; k <= MATRIX_SHOWN; k++) TFT_drawFastHLine(0, MATRIX_ROW_H * k - 2, _width - SCROLL_BAR_W, TFT_WHITE);
    scroll_bar(0, MATRIX_ROW_H * MATRIX_SHOWN - 2, mtx_first, MATRIX_SHOWN, mtx_n);
    
    TFT_restoreClipWin();
    TFT_setclipwin(0, MATRIX_TOP, x_inc, _height);
    for(int k = 0; k < MATRIX_ON_PAGE; k++)
    {
        const int i = mtx_first + k, src = matrix[mtx_rows[i]].src;
        // (a source's further rows: grey, and without its bar)
        _fg = i > 0 && matrix[mtx_rows[i - 1]].src == src ? dim_colour : TFT_LIGHTGREY;
        if(src < CV_JACKS) snprintf(tmp, sizeof(tmp), "CV %d", src + 1);
        else if(src < MTX_ENVS) snprintf(tmp, sizeof(tmp), "LFO %d", (src - CV_JACKS + 1) % 100);
        else snprintf(tmp, sizeof(tmp), "Env %d", (src - MTX_ENVS + 1) % 100);
        TFT_print(tmp, src < CV_JACKS ? 23 : 17, 3 + MATRIX_ROW_H * k);
    }
    _fg = TFT_LIGHTGREY;

}

void menuTFTPrintSettings(const cJSON *data){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height); 
    const char* hidden_items[] = {"passwd", "apikey"};
    const int n_hidden_items = sizeof(hidden_items) / sizeof(hidden_items[0]);
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    char buf[33];
    int x = 4, cnt = 0;
    cJSON *val = NULL;
    if(data != NULL){
        _cur_row = 0;
        val = cJSON_GetObjectItemCaseSensitive(data, "ssid");
        TFT_print(cJSON_IsString(val) ? val->valuestring : "", x + _width/2, 3 + (TFT_getfontheight() + 3) *_cur_row);
        _cur_row++;
        for(int i = 0; i < n_hidden_items; i++)
        {
            val = cJSON_GetObjectItemCaseSensitive(data, hidden_items[i]);
            snprintf(buf, sizeof(buf), "%s", cJSON_IsString(val) ? val->valuestring : "");
            hideString(buf, sizeof(buf), 22);
            TFT_print(buf, x + _width/2, 3 + (TFT_getfontheight() + 3) *_cur_row);
            _cur_row++;
        }
    }
}



void menuTFTPrintUserFileMenu(){
    int x = 0, w = 0;
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    menu_clear(TFT_BLACK);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 3;
    // the number address first: names like ctag-modular.local do not resolve on every network
    const int lh = TFT_getfontheight() + 3;
    char ip[16], line[48];
    TFT_print("Upload your sounds on the web page:", 3, 4);
    if (wifiGetIP(ip, sizeof(ip))) {
        snprintf(line, sizeof(line), "http://%s", ip);
        _fg = TFT_CYAN;
        TFT_print(line, 3, 4 + 2 * lh);
        _fg = TFT_LIGHTGREY;
        TFT_print("or http://ctag-modular.local", 3, 4 + 3 * lh);
    } else {
        _fg = TFT_RED;
        TFT_print("WiFi: not connected", 3, 4 + 2 * lh);
    }
    _fg = TFT_DARKGREY;
    TFT_print("Hold the button to go back", 3, 4 + 5 * lh);
    _fg = TFT_WHITE;
    (void)x;
}


void menuTFTPrintPresetLayout(){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    _bg = TFT_BLACK;
    
    int y = TFT_getfontheight() + 8;
    TFT_drawFastHLine(0, (2*y) + 2, _width, TFT_WHITE);
}

void menuTFTPrintPresetList(cJSON* bank, print_ids_t action){
    TFT_setclipwin(0, 3* TFT_getfontheight() + 32, _width-1, _height);
    if(action == PRINT_CLEAR) menu_clear(TFT_BLACK);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 3;
    int x = 4;
    int x_incr = _width / 3;
    int y_start = 0;
    int y = 8 + TFT_getfontheight();

    cJSON* element = NULL;
    cJSON* val;
    int i = 0;

    char bn[32];

    if(bank != NULL){
        cJSON_ArrayForEach(element, bank){
            if(cJSON_IsObject(element)){
                if(i > cJSON_GetArraySize(bank)){
                    return;
                }

                val = cJSON_GetObjectItemCaseSensitive(element, "presetName");
                snprintf(bn, sizeof(bn), "%s", cJSON_IsString(val) ? val->valuestring : "");
                if(i < 10) TFT_print(bn, x, y_start + 3 + (TFT_getfontheight() + 3) * i);
                if(i >= 10 && i < 20) TFT_print(bn, x + x_incr, y_start + 3 + (TFT_getfontheight() + 3) * (i - 10));
                if(i >= 20 && i < 30) TFT_print(bn, x + 2*x_incr, y_start + 3 + (TFT_getfontheight() + 3) * (i - 20));

                i++;
            }
        }
    } 


}

void menuTFTPrintBankList(list_t* list, print_ids_t action){
    TFT_setclipwin(0, 3* TFT_getfontheight() + 32, _width-1, _height);
    if(action == PRINT_CLEAR) menu_clear(TFT_BLACK);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 3;
    int x = 4;
    int x_incr = _width / 3;
    int y_start = 0;
    int y = 8 + TFT_getfontheight();

    char* bn;
    
    if(list != NULL){
        if(list->count != 0){
            for(int i = 0; i < list->count; i++)
            {
                bn = (char*)list_get_item(list, i)->value;
                if(i < 10) TFT_print(bn, x, y_start + 3 + (TFT_getfontheight() + 3) * i);
                if(i >= 10 && i < 20) TFT_print(bn, x + x_incr, y_start + 3 + (TFT_getfontheight() + 3) * (i - 10));
                if(i >= 20 && i < 30) TFT_print(bn, x + 2*x_incr, y_start + 3 + (TFT_getfontheight() + 3) * (i - 20));
                
            }         
        }
    }
}
//-------------------------------------------------------------------------------------------------------




//Selecting menu item functions
//-------------------------------------------------------------------------------------------------------
void menuTFTSelectMenuItem(int* activeSlot, int selected, const char *const *items, const int* n_items){
    int h = 0, y = 0;
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    h = TFT_getfontheight();
    for(int i = 0;i < *n_items; i++){
        _bg = TFT_BLACK;
        if(i== *activeSlot){
            if(selected == 1){
                _bg = TFT_RED;
            }else{
                _bg = TFT_CYAN;
            }
        }
        TFT_drawRect(2, y, TFT_getStringWidth((char*)items[i]) + 4, h + 3 , _bg);
        y += h + 3;
    }
}

void menuTFTSelectMenuItemH(int* activeSlot, int selected, const char *const *items, const int* n_items){
    int x = 0, w = 0;
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    for(int i=0;i<*n_items;i++){
        _bg = TFT_BLACK;
        if(i== *activeSlot){
            if(selected == 1){
                _bg = TFT_RED;
            }else{
                _bg = TFT_CYAN;
            }
        }
        w = TFT_getStringWidth((char*)items[i]);
        TFT_drawRect(x, 0, w+8, TFT_getfontheight()+8, _bg);
        x += w + 8;
    }
}

void menuTFTSelectMenuItemHSpaced(int* activeSlot, int selected, const char *const *items, const int* n_items){
    int x1 = 0, x2 = 0, w = 0, x_incr = _width / *n_items, x_offset = 0;
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    //ESP_LOGI("UI", "Slot: %d, Selected: %d", *activeSlot, selected);
    for(int i=0;i<*n_items;i++){
        _bg = TFT_BLACK;
        if(i== *activeSlot){
            if(selected == 1){
                _bg = TFT_RED;
            }else{
                _bg = TFT_CYAN;
            }
        }
        w = TFT_getStringWidth((char*)items[i]);
        x_offset = (x_incr/2) -  (w/2) - 4;
        TFT_drawRect(x1 + x_offset, 0, w+8, TFT_getfontheight()+8, _bg);
        x1 += x_incr;   
    }  
}

void menuTFTSelectMainMenu(int active, int select){
    int x = 1, w = 0;
    TFT_resetclipwin();
    for(int i=0;i<n_main_menus;i++){
        _bg = (color_t){ 64, 64, 64 };
        if(i==active){
            if(select == 1){
                _bg = TFT_RED;
            }else{
                _bg = TFT_CYAN;
            }
        }
        w = TFT_getStringWidth((char*)main_menus[i]);
        TFT_drawRect(x, 0, w + MAIN_TAB_PAD, TFT_getfontheight()+8, _bg);
        x += w + MAIN_TAB_PAD;
    }
}

void menuTFTSelectVoiceMenu(int active, int select){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    const int h = TFT_getfontheight();
    for(int i=0;i<n_voice_menus;i++){
        _bg = TFT_BLACK;
        if(i==active){
            if(select == 1){
                _bg = TFT_RED;
            }else{
                _bg = TFT_CYAN;
            }
        }
        TFT_drawRect(2, voice_row_y(i) + 1, TFT_getStringWidth((char*)voice_menus[i]) + 4, h + 2, _bg);
    }
}

void menuTFTSelectMatrixItem(int active, int select, int column){
    int h = TFT_getfontheight(), y = 0;
    int x_incr = _width/3;
    int x_mod = 3;
    int x_offset = 0;
    TFT_setclipwin(0, MATRIX_TOP, _width - 1, _height);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    
    for(int k = 0; k < 3; k++)
    {
        x_offset = x_incr * k;
        y = 0;
        for(int i = mtx_first; i < mtx_first + MATRIX_SHOWN; i++){
            _bg = TFT_BLACK;
            if(i==active && k == column){
                if(select == 1){
                    _bg = TFT_RED;
                }else{
                    _bg = TFT_CYAN;
                }  
            }
            TFT_drawRect(x_offset + 2, y, x_incr - x_mod, h + 4 , _bg);
            y += MATRIX_ROW_H;
        }   

    }
    
}

void menuTFTSelectPreset(int* activeSlot, cJSON* rootArray, int selected){

    int h = 0, y = 0;
    TFT_setclipwin(0, 3* TFT_getfontheight() + 32, _width-1, _height);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    int x_incr = _width/3;
    h = TFT_getfontheight();
    char* bn;

    cJSON* element = NULL;

    //ESP_LOGI("menuTFTSelectPreset", "cJSON Array Size: %d", cJSON_GetArraySize(rootArray));
    int i = 0;
    if(rootArray != NULL){
        cJSON_ArrayForEach(element, rootArray){
            _bg = TFT_BLACK;
            if(i==*activeSlot){
                //ESP_LOGI("menuTFTSelectPresetBank", "i == activeSlot: %d | Value: %s", i, (char*)list_get_item(list, i)->value);
                if(selected) _bg = TFT_CYAN;
            }
            if(cJSON_IsObject(element) && element != NULL){
                cJSON *pn = cJSON_GetObjectItemCaseSensitive(element, "presetName");
                bn = cJSON_IsString(pn) ? pn->valuestring : "";
                //if(i == *activeSlot)ESP_LOGI("menuTFT", "Presetname: %s", bn);
                if(i == 0 || i == 10 || i == 20 || i == 30) y = 0;
                
                if(i < 10) TFT_drawRect(2, y, TFT_getStringWidth(bn) + 4, h + 3 , _bg);
                if(i >= 10 && i < 20) TFT_drawRect(2 + x_incr, y, TFT_getStringWidth(bn) + 4, h + 3 , _bg);
                if(i >= 20 && i < 30) TFT_drawRect(2 + 2*x_incr, y , TFT_getStringWidth(bn) + 4, h + 3 , _bg);
                y += h + 3;
            }
            i++;
        }
    }
}

void menuTFTSelectPresetBank(int* activeSlot, list_t* list, int selected){
    int h = 0, y = 0;
    TFT_setclipwin(0, 3* TFT_getfontheight() + 32, _width-1, _height);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 0;
    int x_incr = _width/3;
    h = TFT_getfontheight();
    char* bn;
    for(int i=0;list != NULL && i<list->count;i++){
        _bg = TFT_BLACK;
        if(i==*activeSlot){
            //ESP_LOGI("menuTFTSelectPresetBank", "i == activeSlot: %d | Value: %s", i, (char*)list_get_item(list, i)->value);
            if(selected) _bg = TFT_CYAN;
        }

        bn = (char*)list_get_item(list, i)->value;
        if(i == 0 || i == 10 || i == 20 || i == 30) y = 0;
        
        if(i < 10) TFT_drawRect(2, y, TFT_getStringWidth(bn) + 4, h + 3 , _bg);
        if(i >= 10 && i < 20) TFT_drawRect(2 + x_incr, y, TFT_getStringWidth(bn) + 4, h + 3 , _bg);
        if(i >= 20 && i < 30) TFT_drawRect(2 + 2*x_incr, y , TFT_getStringWidth(bn) + 4, h + 3 , _bg);
        y += h + 3;
    }  
}
//-------------------------------------------------------------------------------------------------------




//Print parameter values
//-------------------------------------------------------------------------------------------------------
// one line: its place cleared up to x_end, then the text. Line by line, as a list moves, this
// is a blink of a few ms each; clearing the whole area first and drawing every row after it
// shows as a flash. (Drawing over the old text leaves bits of it: the font fills only each
// character's own box.)
static void print_over(const char *text, int x, int y, int x_end){
    TFT_fillRect(x, y, x_end - x, TFT_getfontheight(), _bg);
    TFT_print((char *)text, x, y);
}

// ---- long lines scroll: a line too long for its place is shown cut (fit_text) and, while it
// stays on the screen, moves a character at a time to its end and starts again. Any turn or
// press stops them all (menuTFTScrollStop); a page that redraws such a line starts it again.
#define SCROLLERS 6
#define SCROLL_STEP_US 200000       // a character
#define SCROLL_HOLD_US 1200000      // at the start and the end
typedef struct {
    bool on;
    char text[100];
    int x1, y1, w, h;               // its box on the screen
    color_t fg, bg;
    int k;                          // the characters left out at the start
    int64_t next;
} scroller_t;
EXT_RAM_BSS_ATTR static scroller_t scrollers[SCROLLERS];

// prints text from character k on, cut to the box (no ".."), the box cleared first
static void scroll_draw(scroller_t *s){
    const dispWin_t keep = dispWin;
    const color_t fg = _fg, bg = _bg;
    TFT_setclipwin(s->x1, s->y1, s->x1 + s->w - 1, s->y1 + s->h - 1);
    _fg = s->fg;
    _bg = s->bg;
    print_over(s->text + s->k, 0, 0, s->w);
    dispWin = keep;
    _fg = fg;
    _bg = bg;
}

// slot's line: text at x, y (in the clip window now set), w pixels wide; nothing if it fits
static void scroll_add(int slot, const char *text, int x, int y, int w){
    scroller_t *s = &scrollers[slot];
    if(s->on && strcmp(s->text, text) == 0 && s->x1 == dispWin.x1 + x && s->y1 == dispWin.y1 + y && s->w == w){
        if(s->k) scroll_draw(s);        // drawn again (cut) by its page: where it had got to
        return;
    }
    s->on = false;
    if(TFT_getStringWidth((char *)text) <= w) return;
    snprintf(s->text, sizeof(s->text), "%s", text);
    s->x1 = dispWin.x1 + x;
    s->y1 = dispWin.y1 + y;
    s->w = w;
    s->h = TFT_getfontheight();
    s->fg = _fg;
    s->bg = _bg;
    s->k = 0;
    s->next = esp_timer_get_time() + SCROLL_HOLD_US;
    s->on = true;
}

void menuTFTScrollStop(void){
    for(int i = 0; i < SCROLLERS; i++) scrollers[i].on = false;
}

bool menuTFTScrolling(void){
    for(int i = 0; i < SCROLLERS; i++) if(scrollers[i].on) return true;
    return false;
}

void menuTFTScrollTick(void){
    const int64_t now = esp_timer_get_time();
    for(int i = 0; i < SCROLLERS; i++){
        scroller_t *s = &scrollers[i];
        if(!s->on || now < s->next) continue;
        if(TFT_getStringWidth(s->text + s->k) <= s->w){         // at the end: from the start again
            s->k = 0;
            s->next = now + SCROLL_HOLD_US;
        }else{
            s->k++;
            while(((unsigned char)s->text[s->k] & 0xC0) == 0x80) s->k++;   // (a whole UTF-8 character)
            s->next = now + (TFT_getStringWidth(s->text + s->k) <= s->w ? SCROLL_HOLD_US : SCROLL_STEP_US);
        }
        scroll_draw(s);
    }
}

// Playback Speed moves in steps of about a tenth of a percent (16 of 16384)
static void speed_text(char *buf, size_t n, int speed){
    const int tenths = (abs(speed) * 1000 + 8192) / 16384;
    snprintf(buf, n, "%s%d.%d %%", tenths == 0 ? "" : speed < 0 ? "-" : "+", tenths / 10, tenths % 10);
}

// a row's value; the title at the right of row 0 stays
static void value_at(int row, int y, const char *text){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;
    const int x = _width / 2;
    TFT_fillRect(x, y, row ? _width - x : 64, TFT_getfontheight(), _bg);
    TFT_print((char *)text, x, y);
}

static void value_row(int row, const char *text){
    value_at(row, 3 + (TFT_getfontheight() + 3) * row, text);
}

void menuTFTPrintRowValue(int row, const char *text){ value_row(row, text); }

static void pan_text(char *buf, size_t n, int pan){      // Q2.14
    pan >>= SCALE_8;
    if(pan == 0) snprintf(buf, n, "C");
    else snprintf(buf, n, "%d%c", abs(pan), pan < 0 ? 'L' : 'R');
}

// a send's value; with its effect off nothing is heard of it: said behind the value
static void send_text(char *buf, size_t n, int send, const char *effect, bool on){
    if(send > 0 && !on) snprintf(buf, n, "%d %% (%s off)", send, effect);
    else snprintf(buf, n, "%d %%", send);
}

// the Voice page's values, in the order of voice_menus: one (r: its SID), or PRINT_ALL
void menuTFTPrintVoiceValues(const param_data_t* data, int vid, const effect_data_t *fx, int r){
    static const uint8_t items[VOICE_FIRST_SUB] = {SID_VOLUME, SID_PAN, SID_PITCH, SID_PITCH_CV_ACTIVE, SID_PBSPEED,
                                                   SID_DELAY_SEND, SID_REVERB_SEND, SID_CHORUS_SEND, SID_TRIG_TYPE};
    char tmp[24];
    for(int i = 0; i < VOICE_FIRST_SUB; i++){
        if(r != PRINT_ALL && r != items[i]) continue;
        switch(items[i]){
            case SID_VOLUME: snprintf(tmp, sizeof(tmp), "%d %%", data->volume); break;
            case SID_PAN: pan_text(tmp, sizeof(tmp), data->pan); break;
            case SID_PITCH: snprintf(tmp, sizeof(tmp), "%d st", data->pitch - 12); break;
            case SID_PITCH_CV_ACTIVE:
                snprintf(tmp, sizeof(tmp), "%s", pitch_cv_items[data->pitch_cv_active < PITCH_CV_MODES ? data->pitch_cv_active : 0]);
                break;
            case SID_PBSPEED: speed_text(tmp, sizeof(tmp), data->playback_speed); break;
            case SID_DELAY_SEND: send_text(tmp, sizeof(tmp), data->delay_send, "Delay", fx->delay.is_active); break;
            case SID_REVERB_SEND: send_text(tmp, sizeof(tmp), fx->reverb.send[vid], "Reverb", fx->reverb.is_active); break;
            case SID_CHORUS_SEND: send_text(tmp, sizeof(tmp), fx->chorus.send[vid], "Chorus", fx->chorus.is_active); break;
            default: snprintf(tmp, sizeof(tmp), "%s", trig_items[data->trig_mode_latch ? 1 : 0]);
        }
        value_at(i, 3 + voice_row_y(i), tmp);
    }
}

// the Voice page's first row below the line: what the voice plays, a sample by its name
void menuTFTPrintVoiceSound(int vid, int source){
    char name[PLAYVIEW_NAME_SZ + 2] = "";       // (fit_text)
    if(source == VOICE_SOURCE_SAMPLE) playViewNameNow(vid, name, PLAYVIEW_NAME_SZ);
    if(!name[0]) snprintf(name, sizeof(name), "%s%s", source_items[source < VOICE_SOURCES ? source : 0], source == VOICE_SOURCE_SAMPLE ? " (none)" : "");
    const int x = _width / 2, h = TFT_getfontheight(), y = 3 + voice_row_y(VOICE_FIRST_SUB);
    TFT_setclipwin(0, h + 9, _width - 1, _height);
    _bg = TFT_BLACK;
    TFT_fillRect(x, y, _width - x, h, _bg);
    fit_text(name, _width - x - 4);
    _fg = TFT_LIGHTGREY;
    TFT_print(name, x, y);
}

// Voice > Source > Sound, with a sample
void menuTFTPrintSourceSound(int vid){
    char name[PLAYVIEW_NAME_SZ + 2];
    playViewNameNow(vid, name, PLAYVIEW_NAME_SZ);
    menuTFTPrintValueFit(1, name[0] ? name : "(none)");
}

// the envelope on the voice's Volume, in the row of its page
void menuTFTPrintVoiceEnvelope(const char *name){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;
    TFT_print((char *)name, _width / 2, 3 + voice_row_y(VOICE_FIRST_SUB + 2));
}

// Voice > Macro Osc: one row (its SID_...) or PRINT_ALL
void menuTFTPrintMacroValues(macro_osc_data_t* data, int r){
    char tmp[24];
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;
    int first = r, last = r;
    if(r == PRINT_ALL){
        first = SID_SOURCE;
        last = SID_MO_AUX;
    }
    if(first < SID_SOURCE || last > SID_MO_AUX) return;
    for(int sid = first; sid <= last; sid++){
        int row = sid - SID_SOURCE;
        switch(sid){
            case SID_SOURCE:
                snprintf(tmp, sizeof(tmp), "%s", source_items[data->source < VOICE_SOURCES ? data->source : 0]);
                break;
            case SID_MO_MODEL:
                snprintf(tmp, sizeof(tmp), "%s", macro_osc_model_name(data->model));
                break;
            case SID_MO_HARMONICS: snprintf(tmp, sizeof(tmp), "%d %%", data->harmonics); break;
            case SID_MO_TIMBRE: snprintf(tmp, sizeof(tmp), "%d %%", data->timbre); break;
            case SID_MO_MORPH: snprintf(tmp, sizeof(tmp), "%d %%", data->morph); break;
            case SID_MO_DECAY: snprintf(tmp, sizeof(tmp), "%d %%", data->decay); break;
            case SID_MO_LPG_COLOUR: snprintf(tmp, sizeof(tmp), "%d %%", data->lpg_colour); break;
            case SID_MO_LPG:
                snprintf(tmp, sizeof(tmp), "%s", toggle_items[data->lpg ? 1 : 0]);
                break;
            case SID_MO_AUX:
                snprintf(tmp, sizeof(tmp), "%s", aux_items[data->aux ? 1 : 0]);
                break;
            default:
                continue;
        }
        if(r != PRINT_ALL) menuTFTFlush(row, &_bg);
        _fg = dimmed(macro_menus, row) ? dim_colour : TFT_LIGHTGREY;
        TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * row);
    }
    _fg = TFT_LIGHTGREY;
}

// the page with the WORM: one row (SID_SOURCE, SID_WORM_...) or PRINT_ALL; two: the other voice is one too
void menuTFTPrintWormValues(const param_data_t* data, int r, bool two){
    const worm_data_t *w = &data->worm;
    char tmp[24];
    for(int row = 0; row < n_worm_menus; row++){
        const int sid = row == 0 ? SID_SOURCE : SID_WORM_MODE + row - 1;
        if(sid == SID_WORM_TEXT) continue;      // (menuTFTPrintValueFit)
        if(r != PRINT_ALL && r != sid) continue;
        switch(sid){
            case SID_SOURCE: snprintf(tmp, sizeof(tmp), "%s", source_items[VOICE_SOURCE_WORM]); break;
            case SID_WORM_ONCE: snprintf(tmp, sizeof(tmp), "%s", worm_play_items[w->once && worm_plays_once(w->mode)]); break;
            case SID_WORM_MODE: snprintf(tmp, sizeof(tmp), "%s", worm_mode_name(w->mode)); break;
            case SID_WORM_SPEED: {      // in octaves too: what a volt of Pitch CV moves
                const int steps = w->speed - WORM_SPEED_NORMAL, c = abs(steps) * 5;
                const char *sign = steps < 0 ? "-" : steps > 0 ? "+" : "";
                const float speed = exp2f(steps / 20.0f), max = worm_max_speed(w->mode, two);
                if(two && speed > max && max < worm_max_speed(w->mode, false)){
                    snprintf(tmp, sizeof(tmp), "%d %% (2 WORMs)", (int)(100.0f * max + 0.5f));
                    break;
                }
                char oct[8];
                if(c % 100) snprintf(oct, sizeof(oct), "%s%d.%02d", sign, (c / 100) % 10, c % 100);
                else snprintf(oct, sizeof(oct), "%s%d", sign, (c / 100) % 10);
                snprintf(tmp, sizeof(tmp), "%d %% (%s oct)", (int)(100.0f * exp2f(steps / 20.0f) + 0.5f), oct);
                break;
            }
            default: snprintf(tmp, sizeof(tmp), "%d %%", sid == SID_WORM_X ? w->x : sid == SID_WORM_Y ? w->y : w->z); break;
        }
        TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
        _bg = TFT_BLACK;
        menuTFTFlush(row, &_bg);
        _fg = dimmed(worm_menus, row) ? dim_colour : TFT_LIGHTGREY;
        TFT_print(tmp, _width / 2, 3 + (TFT_getfontheight() + 3) * row);
    }
    _fg = TFT_LIGHTGREY;
}

// a text as a page's value at row: as much of it as there is room for
void menuTFTPrintValueFit(int row, const char *text){
    char s[48];
    snprintf(s, sizeof(s), "%s", text);
    for(int n = strlen(s); n > 2 && TFT_getStringWidth(s) > _width - _width / 2 - 4; n--) strcpy(s + n - 2, "..");
    menuTFTPrintValueAt(row, s);
}

// Voice > Source > Values: a title, the chosen value in words, a bar for each one
#define WORM_BARS_H 120
static int wormBarsTop(void){ return 3 + 3 * (TFT_getfontheight() + 3); }

void menuTFTWormValuesPage(const char *title){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    menu_clear(TFT_BLACK);
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    TFT_print((char *)title, 4, 3);
    TFT_drawFastHLine(0, wormBarsTop() + WORM_BARS_H, _width, TFT_DARKGREY);
    _fg = TFT_LIGHTGREY;
}

void menuTFTWormValueText(const char *name, const char *value, int selected){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    const int y = 3 + TFT_getfontheight() + 6;
    TFT_fillRect(0, y, _width, TFT_getfontheight(), TFT_BLACK);
    _bg = TFT_BLACK;
    _fg = selected ? TFT_YELLOW : TFT_LIGHTGREY;
    TFT_print((char *)name, 4, y);
    TFT_print((char *)value, _width / 2, y);
    _fg = TFT_LIGHTGREY;
}

// bar i of n, value 0..100; current: a mark under it too (240 bars are a pixel wide each)
void menuTFTWormBar(int i, int n, int value, int current, int selected){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    const int pitch = _width / n > 40 ? 40 : _width / n, w = pitch > 2 ? pitch - 1 : pitch;
    const int x = (_width - n * pitch) / 2 + i * pitch, top = wormBarsTop(), h = 1 + value * (WORM_BARS_H - 1) / 100;
    if(h < WORM_BARS_H) TFT_fillRect(x, top, w, WORM_BARS_H - h, TFT_BLACK);
    TFT_fillRect(x, top + WORM_BARS_H - h, w, h, !current ? TFT_DARKGREEN : selected ? TFT_YELLOW : TFT_GREEN);
    TFT_fillRect(x, top + WORM_BARS_H + 2, w, 4, !current ? TFT_BLACK : selected ? TFT_YELLOW : TFT_WHITE);
}

// a page's value at row (in the right half), its old value cleared
void menuTFTPrintValueAt(int row, const char *text){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;
    menuTFTFlush(row, &_bg);
    TFT_print((char *)text, _width / 2, 3 + (TFT_getfontheight() + 3) * row);
}

// Voice > Distortion: one value, or PRINT_ALL
void menuTFTPrintDistortionValues(param_data_t* data, int r){
    const int items[] = {SID_DIST_ACTIVE, SID_DIST, SID_DIST_MIX, SID_DIST_LEVEL, SID_DIST_BITS, SID_DIST_SNAP};
    char tmp[16];
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;
    for(int i = 0; i < 6; i++){
        if(r != PRINT_ALL && r != items[i]) continue;
        if(i == 0) snprintf(tmp, sizeof(tmp), "%s", dist_items[data->dist_type < DIST_TYPES ? data->dist_type : 0]);
        else if(i == 1 && data->dist_type == DIST_CRUSH){      // Crush: Drive is its sample rate
            const float hz = dist_crush_rate(data->dist_drive, data->dist_snap);
            if(hz >= 1000.0f) snprintf(tmp, sizeof(tmp), "%.*f kHz", hz >= 9995.0f ? 1 : 2, hz / 1000.0f);
            else snprintf(tmp, sizeof(tmp), "%.0f Hz", hz);
        }
        else if(i == 1) snprintf(tmp, sizeof(tmp), "%.2f", dist_gain(data->dist_drive));
        else if(i == 2) snprintf(tmp, sizeof(tmp), "%d %%", data->dist_mix);
        else if(i == 3) snprintf(tmp, sizeof(tmp), "%s", toggle_items[data->dist_level]);
        else if(i == 4 && data->dist_bits == 0) snprintf(tmp, sizeof(tmp), "with Drive");
        else if(i == 4) snprintf(tmp, sizeof(tmp), "%d", data->dist_bits);
        else snprintf(tmp, sizeof(tmp), "%s", toggle_items[data->dist_snap]);
        if(r != PRINT_ALL) menuTFTFlush(i, &_bg);
        TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * i);
    }
}

// the filter page's row of a setting (row 4: Slope, Width or Morph, by the type)
static int filter_row(int sid){
    switch(sid){
        case SID_FILTER_ACTIVE: return 0;
        case SID_FLT_TYPE: return 1;
        case SID_BASE: return 2;
        case SID_Q: return 3;
        case SID_FLT_SLOPE: case SID_WIDTH: case SID_FLT_MORPH: return 4;
        case SID_FLT_TRACK: return 5;
        default: return -1;
    }
}

// row 4's setting for the type
int filterShapeSid(const filter_data_t *d){
    return d->type == VF_BP || d->type == VF_NOTCH ? SID_WIDTH : d->type == VF_MORPH ? SID_FLT_MORPH : SID_FLT_SLOPE;
}

void menuTFTCutoffText(int cutoff, char *t, size_t n){
    const float hz = poti_vals[cutoff < 512 ? cutoff : 511];
    if(hz < 1000.0f) snprintf(t, n, "%.0f Hz", hz);
    else snprintf(t, n, "%.2f kHz", hz / 1000.0f);
}

static void filter_text(const filter_data_t *d, int sid, char *t, size_t n){
    switch(sid){
        case SID_FILTER_ACTIVE: snprintf(t, n, "%s", toggle_items[d->is_active]); break;
        case SID_FLT_TYPE: snprintf(t, n, "%s", filter_type_items[d->type < VF_TYPES ? d->type : 0]); break;
        case SID_BASE: menuTFTCutoffText(d->cutoff, t, n); break;
        case SID_Q: snprintf(t, n, d->res >= 100 ? "%d %% (sings)" : "%d %%", d->res); break;
        case SID_FLT_SLOPE: snprintf(t, n, "%s", d->slope24 ? "24 dB/oct" : "12 dB/oct"); break;
        case SID_WIDTH: snprintf(t, n, "%.1f oct", d->width / 10.0f); break;
        case SID_FLT_MORPH:
            if(d->morph == 0) snprintf(t, n, "Low-pass");
            else if(d->morph == 50) snprintf(t, n, "Band-pass");
            else if(d->morph == 100) snprintf(t, n, "High-pass");
            else snprintf(t, n, "%d %% %s", d->morph, d->morph < 50 ? "LP-BP" : "BP-HP");
            break;
        case SID_FLT_TRACK: snprintf(t, n, "%d %%", d->track); break;
        default: t[0] = 0; break;
    }
}

void menuTFTPrintFilterValues(filter_data_t* data, int r){
    char tmp[24];
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;
    if(r == PRINT_ALL){
        const int sids[] = {SID_FILTER_ACTIVE, SID_FLT_TYPE, SID_BASE, SID_Q, filterShapeSid(data), SID_FLT_TRACK};
        for(int i = 0; i < 6; i++){
            filter_text(data, sids[i], tmp, sizeof(tmp));
            menuTFTFlush(i, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * i);
        }
        return;
    }
    const int row = filter_row(r);
    if(row < 0) return;
    filter_text(data, r, tmp, sizeof(tmp));
    menuTFTFlush(row, &_bg);
    TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * row);
}

// The filter's response under the rows: 20 Hz to 20 kHz across, +24 to -36 dB down, the
// curve from the settings (vfilter_response_db), a dot at the cutoff the audio uses now (its
// CVs and Track). Drawn column by column, only the columns that changed: no flashing.
#define FG_W 320
#define FG_TOP 6                    // rows below the last menu row
#define FG_LABELS 14                // the frequency labels' strip at the bottom
#define FG_DB_TOP 24.0f
#define FG_DB_RANGE 60.0f
// the graph's arrays in PSRAM (EXT_RAM_BSS_ATTR): the internal RAM is short
EXT_RAM_BSS_ATTR static int16_t fg_y[FG_W];   // the curve's top per column, -1: not drawn
static int fg_dot = -1, fg_dot_y = 0;
static bool fg_on_shown;

EXT_RAM_BSS_ATTR static float fg_t[FG_W];     // each column's tan (vfilter_tan), worked out once
static bool fg_t_done;

static int fg_top(void){ return 3 + (TFT_getfontheight() + 3) * 6 + FG_TOP; }
static int fg_height(void){ return _height - (TFT_getfontheight() + 9) - fg_top() - FG_LABELS; }
static float fg_hz(int x){ return 20.0f * powf(1000.0f, (float)x / (FG_W - 1)); }
static int fg_x(float hz){ return (int)lroundf(logf(hz / 20.0f) / logf(1000.0f) * (FG_W - 1)); }

static int fg_gx[3], fg_gy[4];       // the grid: 100 Hz, 1 kHz, 10 kHz; +12, 0, -12, -24 dB

static void fg_grid_place(int h){
    fg_gx[0] = fg_x(100.0f); fg_gx[1] = fg_x(1000.0f); fg_gx[2] = fg_x(10000.0f);
    for(int i = 0; i < 4; i++) fg_gy[i] = (int)((FG_DB_TOP - (12 - 12 * i)) / FG_DB_RANGE * (h - 1));
}



static void fg_column(int x, int y, int h, bool on){
    const color_t line = on ? (color_t){0, 220, 255} : (color_t){130, 130, 130};
    const color_t fill = on ? (color_t){0, 55, 75} : (color_t){45, 45, 45};
    const color_t grid = {60, 60, 60}, grid_in = on ? (color_t){20, 90, 110} : (color_t){70, 70, 70};
    const int top = fg_top();
    const bool gcol = x == fg_gx[0] || x == fg_gx[1] || x == fg_gx[2];   // a vertical grid line
    if(y > 0) TFT_drawFastVLine(x, top, y, gcol ? grid : TFT_BLACK);
    if(y < h) TFT_drawFastVLine(x, top + y, h - y, gcol ? grid_in : fill);
    if(!gcol)
        for(int i = 0; i < 4; i++)
            if(fg_gy[i] >= 0 && fg_gy[i] < h) TFT_drawPixel(x, top + fg_gy[i], fg_gy[i] < y ? grid : grid_in, 1);
    if(y >= 0 && y < h) TFT_drawFastVLine(x, top + y, y + 2 <= h ? 2 : 1, line);
}

void menuTFTFilterGraph(const filter_data_t *d, float live_hz, bool all){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    const int h = fg_height(), top = fg_top();
    if(h < 20) return;
    if(all){
        fg_grid_place(h);
        for(int x = 0; x < FG_W; x++) fg_y[x] = -1;
        fg_dot = -1;
        TFT_fillRect(0, top, FG_W, h + FG_LABELS, TFT_BLACK);
        _fg = (color_t){110, 110, 110};
        _bg = TFT_BLACK;
        const char *labels[] = {"100", "1k", "10k"};
        const float hzs[] = {100.0f, 1000.0f, 10000.0f};
        for(int i = 0; i < 3; i++)
            TFT_print((char *)labels[i], fg_x(hzs[i]) - TFT_getStringWidth((char *)labels[i]) / 2, top + h + 1);
        _fg = TFT_LIGHTGREY;
    }
    const vfilter_params_t p = {d->type, d->slope24, poti_vals[d->cutoff < 512 ? d->cutoff : 511],
                                d->res * 0.01f, d->width * 0.1f, d->morph * 0.01f};
    const bool on = d->is_active;
    const bool recolour = all || on != fg_on_shown;
    fg_on_shown = on;
    if(!fg_t_done){
        for(int x = 0; x < FG_W; x++) fg_t[x] = vfilter_tan(fg_hz(x));
        fg_t_done = true;
    }
    EXT_RAM_BSS_ATTR static float mag2[FG_W];
    vfilter_response_mag2(&p, fg_t, mag2, FG_W);
    const float y_per_db = (h - 1) / FG_DB_RANGE;
    for(int x = 0; x < FG_W; x++){
        const float db = 3.0103f * fast_log2f(mag2[x] > 1e-12f ? mag2[x] : 1e-12f);   // 10 log10
        int y = (int)((FG_DB_TOP - db) * y_per_db + 0.5f);
        y = y < 0 ? 0 : y > h ? h : y;
        if(!recolour && y == fg_y[x]) continue;
        fg_column(x, y, h, on);
        fg_y[x] = y;
    }
    // the dot: where the cutoff is now (its old place drawn again first)
    if(!(live_hz > 0.0f)) live_hz = p.hz;   // (the voice not played since: the cutoff as set)
    int dx = fg_x(live_hz);
    if(dx >= FG_W) dx = FG_W - 1;
    const int dy = dx >= 0 ? fg_y[dx] : 0;
    if(dx != fg_dot || dy != fg_dot_y || recolour){
        if(fg_dot >= 0)
            for(int x = fg_dot - 3; x <= fg_dot + 3; x++)
                if(x >= 0 && x < FG_W && fg_y[x] >= 0) fg_column(x, fg_y[x], h, on);
        if(dx >= 0 && on){
            int cy = dy < 3 ? 3 : dy > h - 4 ? h - 4 : dy;
            TFT_fillCircle(dx, top + cy, 3, (color_t){255, 210, 0});
        }
        fg_dot = on ? dx : -1;
        fg_dot_y = dy;
    }
}

void menuTFTPrintPlaymodeValues(play_state_data_t *data, int r){
    int y = 2;      // (Source and Sound are above)
    char tmp[16];   // must hold the longest playmode name ("Single Shot" = 12 incl. NUL)
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;

    uint16_t scaledStart = (uint16_t) menuTFTScaleToRange(data->start, 800, 100);
    uint16_t scaledLStart = (uint16_t) menuTFTScaleToRange(data->loop_start, 800, 100);
    uint16_t scaledLEnd = (uint16_t) menuTFTScaleToRange(data->loop_end, 800,100);
    uint16_t scaledLPos = (uint16_t) menuTFTScaleToRange(data->loop_position, 800, 100);

    switch (r)
    {
        case SID_MODE:
            snprintf(tmp, sizeof(tmp), "%s", playmode_modes[data->mode]);
            menuTFTFlush(2, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 2);

            if(data->mode == SINGLE){
                snprintf(tmp, sizeof(tmp), "%d %%", scaledLStart);
                menuTFTFlush(4, &_bg);
                TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 4);
                
                snprintf(tmp, sizeof(tmp), "%d %%", scaledLPos);
                menuTFTFlush(6, &_bg);
                TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 6); 
            }
            break;
        case SID_START:

            snprintf(tmp, sizeof(tmp), "%d %%", scaledStart);
            menuTFTFlushValue(data->start, 3, playmode_conditions, &playmode_cond_size, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 3);

            if(data->mode == SINGLE){
                snprintf(tmp, sizeof(tmp), "%d %%", scaledLStart);
                menuTFTFlushValue(data->loop_start, 4, playmode_conditions, &playmode_cond_size, &_bg);
                TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 4);

                snprintf(tmp, sizeof(tmp), "%d %%", scaledLPos);
                menuTFTFlushValue(data->loop_position, 6, playmode_conditions, &playmode_cond_size, &_bg);
                TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 6); 
            }
            break;
        case SID_LSTART:
            snprintf(tmp, sizeof(tmp), "%d %%", scaledLStart);
            menuTFTFlushValue(data->loop_start, 4, playmode_conditions, &playmode_cond_size, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 4);
            
            snprintf(tmp, sizeof(tmp), "%d %%", scaledLPos);
            menuTFTFlushValue(data->loop_position, 6, playmode_conditions, &playmode_cond_size, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 6); 

            if(data->mode == SINGLE){
                snprintf(tmp, sizeof(tmp), "%d %%", scaledStart);
                menuTFTFlushValue(data->start, 3, playmode_conditions, &playmode_cond_size, &_bg);
                TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 3);
            } 
            break;
        case SID_LEND:
            snprintf(tmp, sizeof(tmp), "%d %%", scaledLEnd);
            menuTFTFlushValue(data->loop_end, 5, playmode_conditions, &playmode_cond_size, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 5);
            break;
        
        case SID_LPOSITION: ;
            //Reprint LoopStart/LoopEnd/LoopPosition
            snprintf(tmp, sizeof(tmp), "%d %%", scaledLStart);
            menuTFTFlushValue(data->loop_start, 4, playmode_conditions, &playmode_cond_size, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 4);

            snprintf(tmp, sizeof(tmp), "%d %%", scaledLEnd);
            menuTFTFlushValue(data->loop_end, 5, playmode_conditions, &playmode_cond_size, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 5);
            
            snprintf(tmp, sizeof(tmp), "%d %%", scaledLPos);
            menuTFTFlushValue(data->loop_position, 6, playmode_conditions, &playmode_cond_size, &_bg);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 6); 

            if(data->mode == SINGLE){
                snprintf(tmp, sizeof(tmp), "%d %%", scaledStart);
                menuTFTFlushValue(data->start, 3, playmode_conditions, &playmode_cond_size, &_bg);
                TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * 3);
            }   
            break;

        case PRINT_ALL:

            snprintf(tmp, sizeof(tmp), "%s", playmode_modes[data->mode]);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * y); 
            y++;

            snprintf(tmp, sizeof(tmp), "%d %%", scaledStart);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * y);
            y++;

            snprintf(tmp, sizeof(tmp), "%d %%", scaledLStart);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * y);
            y++;

            snprintf(tmp, sizeof(tmp), "%d %%", scaledLEnd);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * y);
            y++;
   
            snprintf(tmp, sizeof(tmp), "%d %%", scaledLPos);
            TFT_print(tmp, _width/2, 3 + (TFT_getfontheight() + 3) * y);
            y++;

        default:
            break;
    }    
}

// a row's amount, or PRINT_ALL
void menuTFTPrintMatrixAmount(const matrix_ui_row_t* matrix, int r){
    const int w = _width / 3;
    char tmp[24];
    TFT_setclipwin(w, MATRIX_TOP, w * 2, _height);
    _bg = TFT_BLACK;
    for(int k = 0; k < MATRIX_ON_PAGE; k++){
        const int i = mtx_rows[mtx_first + k], y = 3 + MATRIX_ROW_H * k;
        if(r != PRINT_ALL && r != mtx_first + k) continue;
        _fg = i < 2 ? dim_colour : TFT_WHITE;
        if(i < 2) snprintf(tmp, sizeof(tmp), "in Voice");           // CV 1 and 2: Pitch CV's, set in Voice > Pitch CV
        else if(matrix[i].dst == MTX_NONE || matrix[i].dst == MTX_CLOCK) snprintf(tmp, sizeof(tmp), "---");
        else snprintf(tmp, sizeof(tmp), "%d %%", matrix[i].amt);
        if(r != PRINT_ALL) TFT_fillRect(4, y, w - 6, TFT_getfontheight(), _bg);
        TFT_print(tmp, CENTER, y);
    }
    _fg = TFT_WHITE;
}

void menuTFTPrintMatrixDestination(const matrix_ui_row_t* matrix){
    const int w = _width / 3;
    TFT_setclipwin(w * 2, MATRIX_TOP, w * 3, _height);
    _bg = TFT_BLACK;
    for(int k = 0; k < MATRIX_ON_PAGE; k++){
        const int i = mtx_rows[mtx_first + k];
        _fg = i < 2 ? dim_colour : TFT_WHITE;                       // CV 1 and 2: set in Voice
        TFT_print((char *)matrix_parameter_items[matrix[i].dst], CENTER, 3 + MATRIX_ROW_H * k);
    }
    _fg = TFT_WHITE;
}

// Effects > Delay: one value (r: its row), or PRINT_ALL
void menuTFTPrintDelayValues(const delay_data_t* data, float bpm, const int *sends, int r){
    char tmp[32];
    const int played = tempo_note_played(data->note, bpm, 1500.0f);     // (the longest Time)
    for(int i = 0; i < n_delay_menus; i++){
        if(r != PRINT_ALL && r != i) continue;
        switch(i){
            case 0: snprintf(tmp, sizeof(tmp), "%s", toggle_items[data->is_active ? 1 : 0]); break;
            case 1: snprintf(tmp, sizeof(tmp), "%s", delay_mode_items[data->mode]); break;
            case 2: snprintf(tmp, sizeof(tmp), "%d ms", data->note ? (int)(tempo_note_ms(played, bpm) + 0.5f) : data->time); break;
            case 3:
                if(played == data->note) snprintf(tmp, sizeof(tmp), "%s", tempo_note_name(data->note));
                else snprintf(tmp, sizeof(tmp), "%s (as %s)", tempo_note_name(data->note), tempo_note_name(played));
                break;
            case 4: pan_text(tmp, sizeof(tmp), (data->pan - 64) * (1 << SCALE_8)); break;
            case 5: snprintf(tmp, sizeof(tmp), "%d %%", data->feedback); break;
            case 6: snprintf(tmp, sizeof(tmp), "%d %%", data->volume); break;
            default: snprintf(tmp, sizeof(tmp), "%d %%", sends[i - 7]);
        }
        value_row(i, tmp);
    }
}

// Effects > External In: one value (r: its row), or PRINT_ALL
void menuTFTPrintExtInValues(const effect_data_t *fx, int r){
    const ext_in_data_t *data = &fx->extInData;
    char tmp[24];
    for(int i = 0; i < n_externel_in_menus; i++){
        if(r != PRINT_ALL && r != i) continue;
        switch(i){
            case 0: snprintf(tmp, sizeof(tmp), "%s", toggle_items[data->is_active ? 1 : 0]); break;
            case 1: snprintf(tmp, sizeof(tmp), "%d %%", data->volume); break;
            case 2: pan_text(tmp, sizeof(tmp), data->pan); break;
            case 3: send_text(tmp, sizeof(tmp), data->delay_send, "Delay", fx->delay.is_active); break;
            case 4: send_text(tmp, sizeof(tmp), fx->reverb.in_send, "Reverb", fx->reverb.is_active); break;
            default: send_text(tmp, sizeof(tmp), fx->chorus.in_send, "Chorus", fx->chorus.is_active);
        }
        value_row(i, tmp);
    }
}
//-------------------------------------------------------------------------------------------------------




//Additional UI
//-------------------------------------------------------------------------------------------------------
// The output went over full scale: CLIP in the clock's place on every page, until 2 s after the last time
static int64_t clip_until;

void menuTFTClipTick(void){
    static uint32_t seen;
    static bool lit;
    const uint32_t n = audioOutClips();
    const int64_t now = esp_timer_get_time();
    if(n != seen) clip_until = now + 2000000;
    seen = n;
    if(lit == (now < clip_until)) return;
    lit = !lit;
    menuTFTPrintTime();
}

// Top right corner, called once a second: the clock, or while a freesound download (from
// the menu or the web page) or a web upload runs its progress, then for a few seconds
// whether it worked.
void menuTFTPrintTime(void){
    static freesound_dl_state_t last_dl = FS_DL_IDLE;
    static int last_ul = UPLOAD_IDLE;
    static int hold_dl = 0, hold_ul = 0;    // seconds a result stays up
    char s[16];
    color_t fg = TFT_WHITE;
    freesound_dl_status_t st;
    int ul_state, ul_progress;

    freesoundGetDownloadStatus(&st);
    restAPIGetUploadStatus(&ul_state, &ul_progress);
    if(st.state != last_dl){
        if(st.state == FS_DL_DONE || st.state == FS_DL_FAILED) hold_dl = 5;
        last_dl = st.state;
    }
    if(ul_state != last_ul){
        if(ul_state == UPLOAD_DONE || ul_state == UPLOAD_FAILED) hold_ul = 5;
        last_ul = ul_state;
    }
    rec_status_t rec;
    recorder_get_status(&rec);
    if(rec.state == REC_RECORDING){
        snprintf(s, sizeof(s), "REC %lus", (unsigned long)(rec.frames / REC_SAMPLE_RATE));
        fg = TFT_RED;
    }else if(rec.state == REC_ARMED){
        snprintf(s, sizeof(s), "ARMED");
        fg = TFT_YELLOW;
    }else if(st.state == FS_DL_RUNNING){
        snprintf(s, sizeof(s), "DL %d%%", st.progress);
        fg = TFT_CYAN;
    }else if(ul_state == UPLOAD_RUNNING){
        snprintf(s, sizeof(s), "UL %d%%", ul_progress);
        fg = TFT_CYAN;
    }else if(hold_dl > 0){
        snprintf(s, sizeof(s), st.state == FS_DL_DONE ? "Saved" : "DL fail");
        fg = st.state == FS_DL_DONE ? TFT_GREEN : TFT_RED;
    }else if(hold_ul > 0){
        snprintf(s, sizeof(s), ul_state == UPLOAD_DONE ? "Saved" : "UL fail");
        fg = ul_state == UPLOAD_DONE ? TFT_GREEN : TFT_RED;
    }else{
        time_t time_now;
        time(&time_now);
        struct tm *tm_info = localtime(&time_now);     // TZ is set from the Timezone setting
        snprintf(s, sizeof(s), "%02d:%02d:%02d", tm_info->tm_hour, tm_info->tm_min, tm_info->tm_sec);
    }
    if(hold_dl > 0) hold_dl--;
    else if(hold_ul > 0) hold_ul--;
    TFT_saveClipWin();
    TFT_resetclipwin();
    _bg = (color_t){ 64, 64, 64 };
    // (while it records, in turns with the seconds)
    if(esp_timer_get_time() < clip_until && !(rec.state == REC_RECORDING && rec.frames / REC_SAMPLE_RATE % 2)){
        snprintf(s, sizeof(s), "CLIP");
        fg = TFT_WHITE;
        _bg = TFT_RED;
    }
    // clear the whole clock area: the status texts have different widths
    int w = TFT_getStringWidth("00:00:00");
    TFT_fillRect(_width - w - 6, 2, w + 6, TFT_getfontheight() + 4, _bg);
    _fg = fg;
    TFT_print(s, _width - TFT_getStringWidth(s) - 4, 4);
    _fg = TFT_WHITE;
    // the WiFi mark, between the tabs (to x = 244) and the clock: three bars, as many lit as
    // the signal is good; all dim when not connected
    char ip[16];
    int rssi = -100, bars = 0;
    if(wifiGetIP(ip, sizeof(ip))){
        bars = 1;
        if(sysinfoRSSI(&rssi)) bars = rssi >= -60 ? 3 : rssi >= -72 ? 2 : 1;
    }
    const int base = TFT_getfontheight() + 5;
    for(int i = 0; i < 3; i++){
        const int h = 3 + 3 * i;
        TFT_fillRect(245 + 2 * i, 4, 1, base - 4, (color_t){ 64, 64, 64 });
        TFT_fillRect(245 + 2 * i, base - h, 1, h, i < bars ? TFT_WHITE : (color_t){ 110, 110, 110 });
    }
    TFT_restoreClipWin();
}

void menuTFTPrintTimezone(const char *const *items, const int* n_items, const char *label){
    menuTFTPrintSettingValue(items, n_items, "Timezone", label);
}

// prints the value of the settings row called row (e.g. "Timezone") in the value column
void menuTFTPrintSettingValue(const char *const *items, const int* n_items, const char *row, const char *label){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height); 
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    char buf[32];
    int x = 4, cnt = 0;
    _cur_row = 0;
    for(int i = 0; i < *n_items; i++)
    {
        if(strcasecmp(items[i], row) == 0) _cur_row = i; 
    }
    menuTFTFlushValue(0, _cur_row, NULL, NULL, &_bg);
    snprintf(buf, sizeof(buf), "%s", label);
    if(dimmed(items, _cur_row)) _fg = dim_colour;
    TFT_print(buf, x + _width/2, 3 + (TFT_getfontheight() + 3) *_cur_row);
    _fg = TFT_WHITE;
}

// the sample's waveform with the start and the loop over it; all: not only what moved
void menuTFTPrintPlaymodeIndicators(int vid, const play_state_data_t* data, bool all){
    const int at[PLAYVIEW_MARKS] = {
        menuTFTScaleToWidth(data->start, 800, PLAYVIEW_COLS - 1),
        data->mode == SINGLE ? -1 : menuTFTScaleToWidth(data->loop_start, 800, PLAYVIEW_COLS - 1),
        menuTFTScaleToWidth(data->loop_end, 800, PLAYVIEW_COLS - 1),
    };
    playViewMarks(vid, TFT_getfontheight() * 9 + 24, at, all);
}

// Slice mode: Start and the loop fields have no effect (their values: none); the waveform shows the
// slices, the line below it how many and the one played last
void menuTFTPrintPlaymodeSlice(int vid, bool all){
    int n = 0, lit = -1;
    const int h = TFT_getfontheight(), y = h * 8 + 12 + PLAYVIEW_H + 8;
    char tmp[64];
    const bool drawn = playViewSlices(vid, h * 9 + 24, all, &n, &lit);
    if(!drawn) return;
    TFT_resetclipwin();
    TFT_setclipwin(0, h + 9, _width - 1, _height);
    _bg = TFT_BLACK;
    if(all){
        _fg = TFT_DARKGREY;
        for(int r = 3; r < 7; r++){
            menuTFTFlush(r, &_bg);
            TFT_print("-", _width/2, 3 + (h + 3) * r);
        }
    }
    if(n <= 1) snprintf(tmp, sizeof(tmp), "One slice. Add more in Rec > Edit");
    else if(lit < 0) snprintf(tmp, sizeof(tmp), "%d slices, set in Rec > Edit", n);
    else snprintf(tmp, sizeof(tmp), "Slice %d of %d, set in Rec > Edit", lit + 1, n);
    _fg = TFT_LIGHTGREY;
    TFT_fillRect(4, y, _width - 8, h, _bg);
    TFT_print(tmp, 10, y);
}

void menuTFTPrintADSRCurve(env_data_t* data){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    TFT_saveClipWin();

    //Window params
    const int x1 = 17;
    const int x2 = x1 + _width - 35;
    const int y1 = (TFT_getfontheight() * 9) + ADSR_LOWER;
    const int y2 = (y1 + TFT_getfontheight() * 8);
    const int width = x2 - x1;
    const int height = y2 - y1;
    TFT_setclipwin(x1, y1, x2, y2);

    //Update Points
    updateAttackPoint(curAdsrPoints, prevAdsrPoints, data, &adsrStartPoint,&width, &height);
    updateDecayPoint(curAdsrPoints, prevAdsrPoints, data, &adsrStartPoint, &width, &height);
    updateSustainPoint(curAdsrPoints, prevAdsrPoints, data, &width, &height);
    updateReleasePoint(curAdsrPoints, prevAdsrPoints, data, &width, &height);

    //Flush indicators
    printIndicatorPoints(prevAdsrPoints, &adsrStartPoint, 2, TFT_BLACK);
    //Reprint
    printIndicatorPoints(curAdsrPoints, &adsrStartPoint, 2, TFT_RED);

    TFT_restoreClipWin();
    updatePrevCurve(curAdsrPoints, prevAdsrPoints);
    
}

// a row's CV now, 0 to MATRIX_CV_W, at the right of its name; the line above marks the middle
void menuTFTPrintMatrixCV(int row, int w){
    if(row < mtx_first || row >= mtx_first + MATRIX_SHOWN) return;
    const int x = _width / 3 - 4 - MATRIX_CV_W, y = 6 + MATRIX_ROW_H * (row - mtx_first);
    TFT_setclipwin(0, MATRIX_TOP, _width / 3, _height);
    TFT_fillRect(x, y, w, 7, TFT_CYAN);
    TFT_fillRect(x + w, y, MATRIX_CV_W - w, 7, (color_t){48, 48, 48});
    TFT_fillRect(x + MATRIX_CV_W / 2, y - 2, 1, 2, TFT_LIGHTGREY);
}

void menuTFTPrintMatrixRowIndicator(int select, int row){
    TFT_setclipwin(0, MATRIX_TOP, _width / 3, _height);
    TFT_fillCircle(10, 9 + MATRIX_ROW_H * (row - mtx_first), 4, select ? TFT_RED : TFT_BLACK);
}

void menuTFTInitAdsrCurve(){

    //Init startpoint
    adsrStartPoint.x = 2;
    adsrStartPoint.y = 102;
    resetPrevCurve(prevAdsrPoints);
}

// the main menu's play screen: per voice its play mode and its sound's waveform, with the
// playhead (menu_playview.c)
// "Voice N" at the right of a voice page's first row. A changed value of that row clears the
// row's right half, so it is drawn again after it.
void menuTFTPrintVoiceTitle(int vid){
    char s[20];
    snprintf(s, sizeof(s), "Voice %d", vid + 1);
    menuTFTPrintPageTitle(s);
}

void menuTFTPrintPageTitle(const char *title){
    char *s = (char *)title;
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    TFT_print(s, _width - 6 - TFT_getStringWidth(s), 3);
    _fg = TFT_LIGHTGREY;
}

static void print_play_label(int v, const char *text){
    const int y = playViewLabelY(v), x = TFT_getStringWidth("Voice: 0") + 26;
    // (the line's old text cleared: "Mode: Single" and "Macro Osc" differ in width)
    TFT_fillRect(x, y, _width - x, TFT_getfontheight(), _bg);
    TFT_print((char *)text, x, y);
}

static void print_macro_label(int v, int source, const char *model){
    char buf[64];
    snprintf(buf, sizeof(buf), "%s: %s", source_items[source], model);
    scrollers[4 + v].on = false;
    print_play_label(v, buf);
    playViewSetMacro(v, model);
}

// the voice's sound and, at the right, its play mode
static void print_sample_label(int v, int mode){
    char name[PLAYVIEW_NAME_SZ + 2];
    const char *m = mode == SINGLE ? "Single" : playmode_modes[mode];   // short: room for the name
    const int x = TFT_getStringWidth("Voice: 0") + 26;
    playViewName(v, name, PLAYVIEW_NAME_SZ);
    if(!name[0]){                       // not known (yet), or no sound
        char buf[32];
        scrollers[4 + v].on = false;
        snprintf(buf, sizeof(buf), "Mode: %s", m);
        print_play_label(v, buf);
        return;
    }
    const int mx = _width - 9 - TFT_getStringWidth((char *)m);     // ends where the panel does
    char whole[PLAYVIEW_NAME_SZ + 2];
    snprintf(whole, sizeof(whole), "%s", name);
    fit_text(name, mx - 12 - x);
    print_play_label(v, name);
    _fg = TFT_LIGHTGREY;
    TFT_print((char *)m, mx, playViewLabelY(v));
    _fg = TFT_WHITE;
    scroll_add(4 + v, whole, x, playViewLabelY(v), mx - 12 - x);     // (drawn again where it had got to)
}

// a voice's sound changed while the play screen shows
void menuTFTUpdateSampleLabel(int v, const param_data_t *data){
    if(data->macro.source != VOICE_SOURCE_SAMPLE) return;
    TFT_saveClipWin();
    TFT_resetclipwin();
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    print_sample_label(v, data->play_state.mode);
    TFT_restoreClipWin();
}

// the model or mode a Macro Osc or WORM voice plays now, when a CV picked another than the one shown
void menuTFTUpdateMacroModel(int v){
    const char *engine = audioEngineName(v);
    const int source = strcmp(engine, source_items[VOICE_SOURCE_LINK]) == 0 ? VOICE_SOURCE_LINK : strcmp(engine, source_items[VOICE_SOURCE_WORM]) == 0 ? VOICE_SOURCE_WORM : VOICE_SOURCE_MACRO_OSC;
    const char *now = source == VOICE_SOURCE_LINK ? menuLinkFrom() : source == VOICE_SOURCE_WORM ? worm_mode_name(audioWormMode(v)) : macro_osc_model_name(audioMacroModel(v));
    const char *shown = playViewMacro(v);
    if(!shown[0] || strcmp(now, shown) == 0) return;
    TFT_saveClipWin();
    TFT_resetclipwin();
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    print_macro_label(v, source, now);
    TFT_restoreClipWin();
}

void menuTFTPrintCurrentSettings(param_data_t* data){
    TFT_saveClipWin();
    TFT_resetclipwin();
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    char buf[64];
    for(int v = 0; v < 2; v++){
        int y = playViewLabelY(v);
        const int source = data[v].macro.source;
        snprintf(buf, sizeof(buf), "Voice: %d", v + 1);
        TFT_print(buf, 10, y);
        // the Macro Osc, the WORM: the model or mode on the label line (the panel: the live waveform)
        if(source != VOICE_SOURCE_SAMPLE){
            print_macro_label(v, source, source == VOICE_SOURCE_LINK ? menuLinkFrom() : source == VOICE_SOURCE_WORM ? worm_mode_name(data[v].worm.mode) : macro_osc_model_name(data[v].macro.model));
        }else{
            playViewSetMacro(v, NULL);
            print_sample_label(v, data[v].play_state.mode);
        }
    }
    TFT_restoreClipWin();
    playViewDraw(0);
    playViewDraw(1);
}

void menuTFTPrintPlayPreset(const char *name, int unsaved, int tape){
    char s[32];
    snprintf(s, sizeof(s), "Preset: %s%s", name, unsaved ? "*" : "");
    TFT_saveClipWin();
    TFT_resetclipwin();
    const int y = _height - TFT_getfontheight() - 1;
    TFT_fillRect(0, y, _width, TFT_getfontheight() + 1, TFT_BLACK);
    _bg = TFT_BLACK;
    _fg = TFT_LIGHTGREY;
    TFT_print(s, 10, y);
    char *right = tape ? "Triggers: tape" : "Hold: Live";
    _fg = tape ? TFT_ORANGE : TFT_DARKGREY;
    TFT_print(right, _width - 10 - TFT_getStringWidth(right), y);
    _fg = TFT_WHITE;
    TFT_restoreClipWin();
}

// ---- the Live page (menu.c: live_def_handler) ----
static int meterLength(int w, float peak);
static void meterBar(int x, int y, int w, int h, int len);
#define LIVE_CELL_W 154
#define LIVE_CELL_H 36
#define LIVE_BAR_W (LIVE_CELL_W - 12)
#define LIVE_VALUE_W 68

static void live_area(void){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    _bg = TFT_BLACK;
}

static color_t live_frame(int frame){
    return frame == 2 ? TFT_RED : frame == 1 ? TFT_CYAN : TFT_BLACK;
}

// text cut to w pixels
static void live_fit(char *s, int w){
    for(size_t n = strlen(s); n > 0 && TFT_getStringWidth(s) > w; ) s[--n] = 0;
}

void menuTFTLiveClear(void){
    live_area();
    menu_clear(_bg);
}

void menuTFTLivePreset(const char *text, const char *right, int frame, bool alert){
    char s[64];
    live_area();
    TFT_fillRect(3, 3, _width - 8, 18, TFT_BLACK);
    const int rw = right[0] ? TFT_getStringWidth((char *)right) + 10 : 0;
    snprintf(s, sizeof(s), "%s", text);
    live_fit(s, _width - 20 - rw);
    _fg = alert ? TFT_RED : TFT_WHITE;
    TFT_print(s, 8, 5);
    _fg = TFT_DARKGREY;
    if(rw) TFT_print((char *)right, _width - rw, 5);
    _fg = TFT_LIGHTGREY;
    TFT_drawRect(2, 2, _width - 5, 20, live_frame(frame));
}

void menuTFTLiveVoice(int vid, const char *sound){
    char s[80];
    const int x = vid ? 163 : 2;
    live_area();
    TFT_fillRect(x, 28, LIVE_CELL_W, TFT_getfontheight(), TFT_BLACK);
    snprintf(s, sizeof(s), "%d  %s", vid + 1, sound);
    live_fit(s, LIVE_CELL_W - 8);
    _fg = TFT_WHITE;
    TFT_print(s, x + 6, 28);
    _fg = TFT_LIGHTGREY;
}

void menuTFTLiveCell(int vid, int row, const char *label, const char *value, int full, bool off, int frame, bool all){
    const int x = vid ? 163 : 2, y = 46 + row * (LIVE_CELL_H + 2), h = TFT_getfontheight();
    live_area();
    if(all){
        TFT_fillRect(x + 6, y + 5, LIVE_BAR_W - LIVE_VALUE_W, h, TFT_BLACK);
        _fg = off ? dim_colour : TFT_LIGHTGREY;
        TFT_print((char *)label, x + 6, y + 5);
    }
    TFT_fillRect(x + 6 + LIVE_BAR_W - LIVE_VALUE_W, y + 5, LIVE_VALUE_W, h, TFT_BLACK);
    _fg = off ? dim_colour : TFT_WHITE;
    TFT_print((char *)value, x + 6 + LIVE_BAR_W - TFT_getStringWidth((char *)value), y + 5);
    _fg = TFT_LIGHTGREY;
    // (the bar's two parts, each once: nothing flashes)
    const int len = (full < 0 ? 0 : full > 1000 ? 1000 : full) * LIVE_BAR_W / 1000;
    if(len) TFT_fillRect(x + 6, y + 24, len, 8, off ? dim_colour : TFT_CYAN);
    if(len < LIVE_BAR_W) TFT_fillRect(x + 6 + len, y + 24, LIVE_BAR_W - len, 8, (color_t){ 40, 40, 40 });
    TFT_drawRect(x, y, LIVE_CELL_W, LIVE_CELL_H, live_frame(frame));
}

// the output's level below the cells, left over right (peaks: 1 full scale); all: not only what moved
void menuTFTLiveMeter(float peak_l, float peak_r, bool all){
    static int shown[2];
    const int x = 40, y = 200, w = _width - x - 9;
    live_area();
    if(all){
        _fg = TFT_LIGHTGREY;
        TFT_print("Out", 8, y);
    }
    for(int i = 0; i < 2; i++){
        const int len = meterLength(w, i ? peak_r : peak_l);
        if(all || len != shown[i]) meterBar(x, y + 8 * i, w, 6, len);
        shown[i] = len;
    }
}

void menuTFTPrintCurrentPresetSettings(char* title, char* data){
    char buf[32];
    strcpy(buf, title);
    strcat(buf, data);
    TFT_resetclipwin();
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    TFT_drawFastHLine(0, 2* TFT_getfontheight() + 18, _width, TFT_WHITE);
    TFT_fillRect(0, 2* TFT_getfontheight() + 22, _width-1, TFT_getfontheight(), TFT_BLACK);
    TFT_print(buf, CENTER, 2* TFT_getfontheight() + 22);
    TFT_drawFastHLine(0, 3* TFT_getfontheight() + 24, _width, TFT_WHITE);
}

void menuTFTFeedbackMenuItemHSpaced(int *cnt, int* pos, const char *const *items, const int* n_items, int state){
    int x = 0, w = 0, y = 4;
    color_t clr;
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    int x_incr = _width / *n_items;
    //grab timer data
    int position = *pos;
    int count = *cnt;
    //ESP_LOGI("UI", "Pos: %d, Cnt: %d", pos, cnt);
    w = TFT_getStringWidth((char *)items[position]);
    x = x_incr * position + (x_incr/2) - (w/2);
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    if(state == MS_SUCCESS)clr = TFT_GREEN;
    else clr = TFT_RED;

    if((count%2) == 0) _fg = clr;
    TFT_print((char *)items[position], x, y);
}
//-------------------------------------------------------------------------------------------------------




//Utility
//-------------------------------------------------------------------------------------------------------
void menuTFTUpdateProgress(char *text, int progress){
    char s[32];
    int w;
    snprintf(s, 32, "%s progress ", text);
    w = TFT_getStringWidth(s);
    snprintf(s, 32, "%s progress %3d%%", text, progress);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    int y = 8 + TFT_getfontheight();
    TFT_fillRect(w, TFT_getfontheight() + 8, 320 - w, TFT_getfontheight() + 3, _bg);
    TFT_print(s, 3, TFT_getfontheight() + 8);
}


int menuTFTHighlightNextEl(){
    if(_bbox_list == NULL || _bbox_list->count == 0) return _cur_el;
    _bg = TFT_BLACK;
    bbox_t *bbox = list_get_item(_bbox_list, _cur_el)->value;
    TFT_drawRect(bbox->x, bbox->y, bbox->w, bbox->h, _bg);
    _cur_el++;
    if(_cur_el >= _bbox_list->count) _cur_el = 0;
    bbox = list_get_item(_bbox_list, _cur_el)->value;
    _fg = TFT_CYAN;
    TFT_drawRect(bbox->x, bbox->y, bbox->w, bbox->h, _fg);
    return _cur_el;
}

int menuTFTHighlightPrevEl(){
    if(_bbox_list == NULL || _bbox_list->count == 0) return _cur_el;
    _bg = TFT_BLACK;
    bbox_t *bbox = list_get_item(_bbox_list, _cur_el)->value;
    TFT_drawRect(bbox->x, bbox->y, bbox->w, bbox->h, _bg);
    _cur_el--;
    if(_cur_el < 0) _cur_el = _bbox_list->count - 1;
    bbox = list_get_item(_bbox_list, _cur_el)->value;
    _fg = TFT_CYAN;
    TFT_drawRect(bbox->x, bbox->y, bbox->w, bbox->h, _fg);
    return _cur_el;
}

// a sound description's string field, "" when the description or the field is missing (a
// RAW without its JSN, or a JSN written elsewhere): the browser must not fall over it
static char *descStr(const cJSON *desc, const char *key){
    static char none[1];
    const cJSON *v = cJSON_GetObjectItem(desc, key);
    none[0] = 0;
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : none;
}

void menuTFTPrintFileBrowser(int currentFile, int maxFiles, const cJSON* desc){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    menu_clear(TFT_BLACK);
    char buf[64];
    _cur_el = 0;
    _cur_row = 0;
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 3;
    if(cJSON_IsNumber(cJSON_GetObjectItem(desc, "id")))
        snprintf(buf, 64, "File %d out of %d, id: %d", currentFile + 1, maxFiles, cJSON_GetObjectItem(desc, "id")->valueint);
    else
        snprintf(buf, 64, "File %d out of %d, id: %s", currentFile + 1, maxFiles, descStr(desc, "id"));
    TFT_print(buf, 3, (TFT_getfontheight() + 3) * _cur_row++);
    TFT_print("Name:", 3, 3 + (TFT_getfontheight() + 3) * _cur_row++);
    cleanString(descStr(desc, "name"));
    TFT_print(descStr(desc, "name"), 3, (TFT_getfontheight() + 3) * _cur_row++);

    TFT_print("Description:", 3, (TFT_getfontheight() + 3) * _cur_row++);
    cleanString(descStr(desc, "description"));
    TFT_print(descStr(desc, "description"), 3, (TFT_getfontheight() + 3) * _cur_row++);

    TFT_print("Tags:", 3, (TFT_getfontheight() + 3) * _cur_row++);
    cleanString(descStr(desc, "tags_s"));
    TFT_print(descStr(desc, "tags_s"), 3, (TFT_getfontheight() + 3) * _cur_row++);

    TFT_print("User:", 3, (TFT_getfontheight() + 3) * _cur_row++);
    cleanString(descStr(desc, "username"));
    TFT_print(descStr(desc, "username"), 3, (TFT_getfontheight() + 3) * _cur_row++);
    
    TFT_print("Url:", 3, (TFT_getfontheight() + 3) * _cur_row++);
    cleanString(descStr(desc, "url"));
    TFT_print(descStr(desc, "url"), 3, (TFT_getfontheight() + 3) * _cur_row++);
    
    TFT_print("License:", 3, (TFT_getfontheight() + 3) * _cur_row++);
    cleanString(descStr(desc, "license"));
    TFT_print(descStr(desc, "license"), 3, (TFT_getfontheight() + 3) * _cur_row++);
}

void menuTFTPrintDecoding(){
    _cur_el = -1;
    _cur_row = 0;
    if(_bbox_list != NULL) list_free(_bbox_list);
    _bbox_list = NULL;
    _bg = (color_t){ 32, 32, 32 };
    menu_clear(_bg);
    TFT_print("MP3 file to raw samples:", 3, 4);
}

void menuTFTAnimateFileBrowser(const cJSON* desc){
    char *s;
    _cur_el++;
    _cur_row = 2;
    int tooWide = 0;
    _bg = TFT_BLACK;
    _fg = TFT_WHITE;
    s = descStr(desc, "name");
    tooWide |= printSubStringIfTooWide(s, 3, (TFT_getfontheight() + 3) * _cur_row, _cur_el);
    _cur_row += 2;
    s = descStr(desc, "description");
    tooWide |= printSubStringIfTooWide(s, 3, (TFT_getfontheight() + 3) * _cur_row, _cur_el);
    _cur_row += 2;
    s = descStr(desc, "tags_s");
    tooWide |= printSubStringIfTooWide(s, 3, (TFT_getfontheight() + 3) * _cur_row, _cur_el);
    _cur_row += 2;
    s = descStr(desc, "username");
    tooWide |= printSubStringIfTooWide(s, 3, (TFT_getfontheight() + 3) * _cur_row, _cur_el);
    _cur_row += 2;
    s = descStr(desc, "url");
    tooWide |= printSubStringIfTooWide(s, 3, (TFT_getfontheight() + 3) * _cur_row, _cur_el);
    _cur_row += 2;
    s = descStr(desc, "license");
    tooWide |= printSubStringIfTooWide(s, 3, (TFT_getfontheight() + 3) * _cur_row, _cur_el);
    if(!tooWide) _cur_el = 0;
}

int printSubStringIfTooWide(char *s, int x, int y, int pos){
    if(strlen(s) > pos){
        if(TFT_getStringWidth(&s[pos]) + 3 > 317){
            TFT_fillRect(x, y, 317, (TFT_getfontheight() + 3), _bg);
            TFT_print(&s[_cur_el], x, y);
            return 1;
        }
    }
    return 0;
}


void menuTFTUpdatePlayState(int vid, int state){
    playViewPlayhead(vid, state);   // -1: where it was
}

void menuTFTPrintInputError(char* s){
    TFT_setclipwin(0,TFT_getfontheight()+9, _width-1, _height);
    char str[32];
    snprintf(str, sizeof(str), "%s", s);
    _fg = TFT_RED;
    _bg = TFT_BLACK;
    TFT_print(str, CENTER, CENTER);
}

void menuTFTClearListItem(int* activeSlot){
    TFT_setclipwin(0, 3* TFT_getfontheight() + 32, _width-1, _height);
    _bg = TFT_BLACK;
    int x = 0;
    int x_incr = _width / 3;
    int y_start = 0;
    int y = 8 + TFT_getfontheight();
    int y_draw = 0;

    if(*activeSlot < 10)y_draw = y_start + 3 + (TFT_getfontheight() + 3) * (*activeSlot);
    if(*activeSlot >= 10 && *activeSlot < 20){
        y_draw = y_start + 3 + (TFT_getfontheight() + 3) * ((*activeSlot) - 10);
        x = x_incr;
    }
    if(*activeSlot >= 20 && *activeSlot < 30){
        y_draw = y_start + 3 + (TFT_getfontheight() + 3) * ((*activeSlot) - 20);
        x = x_incr*2;
    }            
        
    TFT_fillRect(x, y_draw - 4, x_incr-1, TFT_getfontheight() + 4, _bg);     
}

//-------------------------------------------------------------------------------------------------------
// up to three lines of text at the top of the menu area (status / error screens);
// lines after the first are grey
void menuTFTPrintMessage(const char *line1, const char *line2, const char *line3){
    TFT_setclipwin(0, TFT_getfontheight()+9, _width-1, _height);
    menu_clear(TFT_BLACK);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_X = 3;
    if(line1 != NULL) TFT_print((char*)line1, 3, 4);
    if(line2 != NULL){
        _fg = TFT_LIGHTGREY;
        TFT_print((char*)line2, 3, 4 + 2 * (TFT_getfontheight() + 3));
        _fg = TFT_WHITE;
    }
    if(line3 != NULL){
        _fg = TFT_LIGHTGREY;
        TFT_print((char*)line3, 3, 4 + 4 * (TFT_getfontheight() + 3));
        _fg = TFT_WHITE;
    }
}

// freesound search results, one per row ("name (duration)"), first one highlighted;
// use menuTFTHighlightNextEl/PrevEl to move. Returns the number of rows shown.
int menuTFTPrintSearchResults(list_t *results){
    TFT_setclipwin(0, TFT_getfontheight()+9, _width-1, _height);
    menu_clear(TFT_BLACK);
    if(_bbox_list != NULL) list_free(_bbox_list);
    _bbox_list = list_create();
    _cur_el = -1;
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;

    const int row_h = TFT_getfontheight() + 6;
    const int max_rows = (_height - (TFT_getfontheight() + 9)) / row_h;
    int shown = 0;
    for(list_item_t *li = results->head; li != NULL && shown < max_rows; li = li->next, shown++){
        freesound_result_t *r = (freesound_result_t*)li->value;
        char line[96];
        if(r->duration < 10.0f) snprintf(line, sizeof(line), "%s (%.1fs)", r->name, r->duration);
        else snprintf(line, sizeof(line), "%s (%.0fs)", r->name, r->duration);
        // the display font is ASCII only
        for(char *p = line; *p; p++) if((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7e) *p = '?';
        // shorten to the width of the screen
        int len = strlen(line);
        while(len > 1 && TFT_getStringWidth(line) > _width - 12) line[--len] = '\0';

        int y = shown * row_h;
        TFT_print(line, 5, y + 3);
        bbox_t *bbox = (bbox_t*)calloc(1, sizeof(bbox_t));
        if(bbox == NULL) break;
        bbox->x = 2; bbox->y = y + 1;
        bbox->w = _width - 6; bbox->h = TFT_getfontheight() + 4;
        if(list_add_element(_bbox_list, (void*)bbox) == NULL){ free(bbox); break; }
    }
    if(_bbox_list == NULL) return 0;
    if(_bbox_list->count > 0) menuTFTHighlightNextEl();
    return _bbox_list->count;
}

// Record menu: the level meter (peaks 0..1 full scale, shown -60..0 dBFS) and a status line,
// below the menu's rows (first_row: the row after the last one). A bar is drawn only when its
// length changes (force: all of it), so a steady level leaves the display alone.
static int meterLength(int w, float peak){
    float db = peak > 0.0f ? 20.0f * log10f(peak) : -100.0f;
    float frac = (db + 60.0f) / 60.0f;
    if(frac < 0.0f) frac = 0.0f;
    if(frac > 1.0f) frac = 1.0f;
    return (int)(frac * w + 0.5f);
}

static void meterBar(int x, int y, int w, int h, int len){
    const int yellow = (int)(w * 48.0f / 60.0f), red = (int)(w * 59.0f / 60.0f);   // -12 dB, -1 dB
    if(len > 0) TFT_fillRect(x, y, len < yellow ? len : yellow, h, TFT_GREEN);
    if(len > yellow) TFT_fillRect(x + yellow, y, (len < red ? len : red) - yellow, h, TFT_YELLOW);
    if(len > red) TFT_fillRect(x + red, y, len - red, h, TFT_RED);
    if(len < w) TFT_fillRect(x + len, y, w - len, h, TFT_DARKGREY);
}

void menuTFTPrintRecordMeter(int first_row, float peak_l, float peak_r, int force){
    static int shown[2] = {-1, -1};
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    int y = 3 + (TFT_getfontheight() + 3) * first_row + 4;
    int x = 4 + TFT_getStringWidth("R") + 6, w = _width - x - 8;
    int len[2] = {meterLength(w, peak_l), meterLength(w, peak_r)};
    if(force){
        _bg = TFT_BLACK;
        _fg = TFT_LIGHTGREY;
        TFT_print("L", 4, y - 3);
        TFT_print("R", 4, y + 14 - 3);
    }
    for(int i = 0; i < 2; i++){
        if(force || len[i] != shown[i]) meterBar(x, y + 14 * i, w, 10, len[i]);
        shown[i] = len[i];
    }
}

void menuTFTPrintRecordStatus(int first_row, const char *text, int error){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    int y = 3 + (TFT_getfontheight() + 3) * first_row + 4 + 32;
    _bg = TFT_BLACK;
    TFT_fillRect(0, y, _width, TFT_getfontheight() + 2, _bg);
    _fg = error ? TFT_RED : TFT_WHITE;
    TFT_print((char *)text, 4, y);
    _fg = TFT_WHITE;
}

// ---- Rec > Edit: name lists and the waveform view ----

// a list of names with the selected one framed; scrolls so the selection stays visible.
// title: the first row (NULL: none)
static void print_name_row(const char *const *names, int i, int y, int sel, int rh){
    char name[98];
    snprintf(name, sizeof(name) - 2, "%s", names[i]);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_drawRect(2, y - 2, _width - 6, rh + 1, i == sel ? TFT_CYAN : TFT_BLACK);
    if(i == sel) scroll_add(0, name, 6, y, _width - 16);
    fit_text(name, _width - 16);
    print_over(name, 6, y, _width - 5);
}

static void print_name_list(const char *title, const char *const *names, int count, int sel, int foot){
    menuTFTScrollStop();
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    const int rh = TFT_getfontheight() + 3;
    int y = 3;
    _bg = TFT_BLACK;
    const int ty = y;
    if(title) y += rh + 2;
    const int top = y;
    int rows = (_height - (TFT_getfontheight() + 9) - y - foot) / rh;
    int first = sel - rows / 2;
    if(first > count - rows) first = count - rows;
    if(first < 0) first = 0;
    const bool same = shown_list.valid && shown_list.names == names && shown_list.count == count &&
                      shown_list.foot == foot && shown_list.title == (title != NULL) && count > 0;
    // the same list moved on: each row drawn over its old one (clearing the area first flashes)
    if(same && shown_list.first != first){
        if(title){
            _fg = TFT_LIGHTGREY;
            print_over(title, 4, ty, _width);
        }
        for(int i = first; i < count && i < first + rows; i++, y += rh)
            print_name_row(names, i, y, sel, rh);
        scroll_bar(top - 2, rows * rh, first, rows, count);
        shown_list.first = first;
        shown_list.sel = sel;
        return;
    }
    // a turn within the rows shown: the title, the row left and the row now selected
    if(same && shown_list.first == first){
        if(title){
            _fg = TFT_LIGHTGREY;
            print_over(title, 4, ty, _width);
        }
        const int old = shown_list.sel;
        if(old != sel && old >= first && old < first + rows && old < count)
            print_name_row(names, old, top + (old - first) * rh, sel, rh);
        print_name_row(names, sel, top + (sel - first) * rh, sel, rh);
        shown_list.sel = sel;
        return;
    }
    menu_clear(TFT_BLACK);
    if(title){
        _fg = TFT_LIGHTGREY;
        TFT_print((char *)title, 4, ty);
    }
    for(int i = first; i < count && i < first + rows; i++, y += rh)
        print_name_row(names, i, y, sel, rh);
    scroll_bar(top - 2, rows * rh, first, rows, count);
    if(count == 0){
        _fg = TFT_LIGHTGREY;
        TFT_print("(empty)", 6, y);
    }
    shown_list.valid = true;
    shown_list.names = names;
    shown_list.count = count;
    shown_list.first = first;
    shown_list.sel = sel;
    shown_list.foot = foot;
    shown_list.title = title != NULL;
}

void menuTFTPrintNameList(const char *title, const char *const *names, int count, int sel){
    print_name_list(title, names, count, sel, 0);
}

void menuTFTPrintNameListInfo(const char *title, const char *const *names, int count, int sel, const char *const info[3]){
    const int rh = TFT_getfontheight() + 3, top = _height - (TFT_getfontheight() + 9) - 3 * rh - 2;
    print_name_list(title, names, count, sel, 3 * rh + 6);
    TFT_drawFastHLine(0, top - 3, _width, TFT_DARKGREY);
    _fg = TFT_LIGHTGREY;
    _bg = TFT_BLACK;
    for(int i = 0; i < 3; i++){
        char s[98];
        snprintf(s, sizeof(s) - 2, "%s", info[i]);
        cleanString(s);
        scroll_add(1 + i, s, 4, top + i * rh, _width - 10);
        fit_text(s, _width - 10);
        if(s[0]) print_over(s, 4, top + i * rh, _width);
        else TFT_fillRect(0, top + i * rh, _width, TFT_getfontheight(), TFT_BLACK);
    }
    _fg = TFT_WHITE;
}

// one entry of a short list at row: the selected one framed
void menuTFTPrintChoice(int row, const char *text, int selected){
    menuTFTPrintLine(row, text, 0);
    if(selected){
        int y = 3 + (TFT_getfontheight() + 3) * row;
        TFT_drawRect(2, y - 2, _width - 6, TFT_getfontheight() + 4, TFT_CYAN);
    }
}

// one line of text in the menu area, at row (0 = first), cleared first
void menuTFTPrintLine(int row, const char *text, int error){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    int y = 3 + (TFT_getfontheight() + 3) * row;
    TFT_fillRect(0, y, _width, TFT_getfontheight() + 2, TFT_BLACK);
    _bg = TFT_BLACK;
    _fg = error ? TFT_RED : TFT_WHITE;
    TFT_print((char *)text, 4, y);
    _fg = TFT_WHITE;
}

#define WAVE_TOP 26
#define WAVE_H   120
#define WAVE_STRIP_ROWS 4      // rows per transfer: 312 x 4 x 3 bytes fits one DMA descriptor

// what each column shows besides the waveform (menuTFTWaveMarks); NULL: nothing
static const uint8_t *wave_kinds;
static int wave_play = -1;

void menuTFTWaveMarks(const uint8_t *kinds, int play_col){
    wave_kinds = kinds;
    wave_play = play_col;
}

static int waveY(int v){
    return WAVE_H / 2 - 1 - (v * (WAVE_H / 2 - 1)) / 32768;    // 0..WAVE_H-1
}

// The waveform area is sent as pixel strips (a column at a time would take two SPI
// transfers per column: 230 ms for a screen on the module). From PSRAM: the library
// converts to 16 bit pixels in DMA buffers of its own.
static void waveSend(int col0, int ncols, const int16_t *mins, const int16_t *maxs, int cursor){
    EXT_RAM_BSS_ATTR static color_t strip[WAVE_COLS * WAVE_STRIP_ROWS];
    int y0[WAVE_COLS], y1[WAVE_COLS];
    for(int c = 0; c < ncols; c++){
        int i = col0 + c;
        if(mins[i] > maxs[i]){ y0[c] = y1[c] = -1; continue; }   // past the end: a dot on the centre line
        y0[c] = waveY(maxs[i]);
        y1[c] = waveY(mins[i]);
        // reach the previous column, so steep slopes stay connected
        if(i > 0 && mins[i - 1] <= maxs[i - 1]){
            int p0 = waveY(maxs[i - 1]), p1 = waveY(mins[i - 1]);
            if(y1[c] < p0) y1[c] = p0;          // all above the previous column
            if(y0[c] > p1) y0[c] = p1;          // all below it
        }
    }
    const int top = TFT_getfontheight() + 9 + WAVE_TOP;   // screen coordinates
    const int mid = WAVE_H / 2 - 1;
    for(int r0 = 0; r0 < WAVE_H; r0 += WAVE_STRIP_ROWS){
        int rows = WAVE_H - r0 < WAVE_STRIP_ROWS ? WAVE_H - r0 : WAVE_STRIP_ROWS;
        color_t *p = strip;
        for(int r = r0; r < r0 + rows; r++){
            for(int c = 0; c < ncols; c++){
                int i = col0 + c, k = wave_kinds ? wave_kinds[i] : WAVE_K_IN;
                if(i == cursor) *p++ = TFT_YELLOW;
                else if(i == wave_play) *p++ = TFT_WHITE;
                else if(k == WAVE_K_SLICE) *p++ = (r & 3) == 3 ? TFT_BLACK : TFT_CYAN;    // dashed
                else if(k == WAVE_K_EDGE) *p++ = TFT_RED;
                else if(y0[c] < 0) *p++ = r == mid ? TFT_DARKGREY : TFT_BLACK;
                else if(r >= y0[c] && r <= y1[c]) *p++ = k == WAVE_K_OUT ? TFT_DARKGREEN : TFT_GREEN;
                else *p++ = TFT_BLACK;
            }
        }
        disp_select();
        send_data(WAVE_X0 + col0, top + r0, WAVE_X0 + col0 + ncols - 1, top + r0 + rows - 1, ncols * rows, strip);
        disp_deselect();
    }
}

// redraws one column (the cursor, if cursor == col)
void menuTFTWaveColumn(int col, const int16_t *mins, const int16_t *maxs, int cursor){
    if(col < 0 || col >= WAVE_COLS) return;
    waveSend(col, 1, mins, maxs, cursor);
}

// full: clear the menu area and write the name first (when the view opens)
void menuTFTPrintWave(const char *name, const int16_t *mins, const int16_t *maxs, int cursor, int full){
    if(full){
        TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
        menu_clear(TFT_BLACK);
        _bg = TFT_BLACK;
        _fg = TFT_LIGHTGREY;
        TFT_print((char *)name, 4, 3);
    }
    waveSend(0, WAVE_COLS, mins, maxs, cursor);
}

// one row's label again (its dimming may have changed): the label's part of the row
void menuTFTPrintRowLabel(const char *const *items, int row){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    const int y = 3 + (TFT_getfontheight() + 3) * row;
    TFT_fillRect(4, y, _width / 2 - 6, TFT_getfontheight(), TFT_BLACK);
    _bg = TFT_BLACK;
    _fg = dimmed(items, row) ? dim_colour : TFT_LIGHTGREY;
    TFT_print((char *)items[row], 4, y);
    _fg = TFT_LIGHTGREY;
}

#define LANE_TOP (3 + (TFT_getfontheight() + 3) * 4 + 4)
#define LANE_STEP (112 / TAPE_LANES)

void menuTFTTapeMeter(float peak, bool all){
    static int shown;
    const int w = _width - 9, len = meterLength(w, peak);
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    if(all || len != shown) meterBar(4, 5 + (TFT_getfontheight() + 3) * 13, w, 5, len);
    shown = len;
}

void menuTFTTapeTarget(int tracks){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    for(int k = 0; k < TAPE_LANES; k++)
        TFT_fillRect(0, LANE_TOP + 14 + k * LANE_STEP, WAVE_X0 - 1, LANE_STEP - 3, tracks >> k & 1 ? TFT_WHITE : TFT_BLACK);
}

void menuTFTTapeLane(int lane, const uint8_t *col, const uint8_t *level, bool all){
    EXT_RAM_BSS_ATTR static uint8_t shown[1 + TAPE_LANES][WAVE_COLS], shown_level[1 + TAPE_LANES][WAVE_COLS];
    static const color_t clip = {0, 60, 85}, wave = {40, 180, 230}, start = {130, 220, 250}, mute = {45, 45, 45}, mute_wave = {110, 110, 110},
                         beat = {90, 90, 90}, loop = {0, 130, 60};
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
    const int top = LANE_TOP + (lane == 0 ? 0 : 14 + (lane - 1) * LANE_STEP), h = lane == 0 ? 10 : LANE_STEP - 3;
    if(all) TFT_fillRect(0, top, _width, h, TFT_BLACK);
    uint8_t high[WAVE_COLS];            // the waveform's part of a column, in pixels; 0: none
    for(int x = 0; x < WAVE_COLS; x++)
        high[x] = level && level[x] && (col[x] == TAPE_K_CLIP || col[x] == TAPE_K_MUTE) ? 2 * (level[x] * (h / 2 - 1) / 255) + 2 : 0;
    for(int x = 0; x < WAVE_COLS;){
        int n = 1;
        while(x + n < WAVE_COLS && col[x + n] == col[x] && high[x + n] == high[x] &&
              (all || (shown[lane][x + n] == shown[lane][x] && shown_level[lane][x + n] == shown_level[lane][x]))) n++;
        if(all ? col[x] != TAPE_K_NONE : col[x] != shown[lane][x] || high[x] != shown_level[lane][x]){
            const color_t c = col[x] == TAPE_K_CLIP ? clip : col[x] == TAPE_K_CLIP_START ? start : col[x] == TAPE_K_REC ? TFT_RED :
                              col[x] == TAPE_K_PLAY || col[x] == TAPE_K_BAR ? TFT_WHITE : col[x] == TAPE_K_MUTE ? mute :
                              col[x] == TAPE_K_BEAT ? beat : col[x] == TAPE_K_LOOP ? loop : TFT_BLACK;
            const int edge = (h - high[x]) / 2;
            if(high[x] == 0) TFT_fillRect(WAVE_X0 + x, top, n, h, c);
            else{                       // (each pixel once: no flicker)
                if(edge > 0) TFT_fillRect(WAVE_X0 + x, top, n, edge, c);
                TFT_fillRect(WAVE_X0 + x, top + edge, n, high[x], col[x] == TAPE_K_MUTE ? mute_wave : wave);
                if(edge > 0) TFT_fillRect(WAVE_X0 + x, top + edge + high[x], n, edge, c);
            }
        }
        x += n;
    }
    memcpy(shown[lane], col, WAVE_COLS);
    memcpy(shown_level[lane], high, WAVE_COLS);
}
