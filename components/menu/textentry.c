// Text entry with the encoder: see textentry.h
#include "menutft.h"
#include <string.h>
#include <stdio.h>
#include "tft.h"
#include "menusys.h"
#include "ui_events.h"
#include "textentry.h"

extern menusys_t *_ms;      // menu.c

#define GROUPS      4
#define MAX_CHARS   41      // 4 rows of 10 (printable ASCII has 33 symbols)
#define COLS        10
#define CELL_W      32
#define CELL_H      22
#define MAX_ITEMS   (MAX_CHARS + GROUPS + 3)

static const char *const group_names[GROUPS] = {"abc", "ABC", "123", "#+="};

static int owner = -1;
static char *text;
static int max_len, len;
static char chars[GROUPS][MAX_CHARS];   // each group's characters, NUL-terminated
static int group;                       // the group shown
static int items[MAX_ITEMS], n_items;   // the ring: the group's characters, then the buttons
static int cur;                         // the cursor, an index into items
static int title_y, text_y, grid_y, buttons_y, msg_y, hint_y;   // in the menu area's window

static int group_of(char c){
    if(c >= 'a' && c <= 'z') return 0;
    if(c >= 'A' && c <= 'Z') return 1;
    if(c >= '0' && c <= '9') return 2;
    return 3;
}

// letters and digits in keyboard order, in rows as on a keyboard (each row shifted right a
// little more); the symbols keep the input's order, ten to a row
static const char *const kb_rows[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
static const int kb_shift[] = {0, CELL_W / 2, CELL_W * 3 / 2};
static const char kb_digits[] = "1234567890";

// a character's place in keyboard order (row * 16 + column), or -1 for a symbol
static int kb_place(char c){
    if(c >= 'A' && c <= 'Z') c += 'a' - 'A';
    for(int r = 0; r < 3; r++){
        const char *at = strchr(kb_rows[r], c);
        if(c && at) return r * 16 + (int)(at - kb_rows[r]);
    }
    const char *d = c ? strchr(kb_digits, c) : NULL;
    return d ? (int)(d - kb_digits) : -1;
}

static void kb_sort(char *g, int n){
    for(int i = 1; i < n; i++)          // insertion sort: at most 26
        for(int j = i; j > 0 && kb_place(g[j - 1]) > kb_place(g[j]); j--){
            const char t = g[j]; g[j] = g[j - 1]; g[j - 1] = t;
        }
}

static void build_ring(void){
    n_items = 0;
    for(const char *p = chars[group]; *p; p++) items[n_items++] = (unsigned char)*p;
    for(int g = 0; g < GROUPS; g++)
        if(g != group && chars[g][0]) items[n_items++] = TE_GROUP + g;
    items[n_items++] = TE_CANCEL;
    items[n_items++] = TE_DELETE;
    items[n_items++] = TE_SAVE;
}

static void window(void){
    TFT_setclipwin(0, TFT_getfontheight() + 9, _width - 1, _height);
}

static const char *label(int item, char *one){
    switch(item){
        case TE_SAVE: return "Save";
        case TE_CANCEL: return "Cancel";
        case TE_DELETE: return "Delete";
        case ' ': return "spc";
        default:
            if(item >= TE_GROUP) return group_names[item - TE_GROUP];
            one[0] = (char)item;
            one[1] = 0;
            return one;
    }
}

// the buttons' row: the four groups at fixed places, then Cancel, Delete, Save
static void button_box(int item, int *x, int *w){
    static const int gx[GROUPS] = {2, 42, 82, 122};
    if(item >= TE_GROUP){ *x = gx[item - TE_GROUP]; *w = 38; return; }
    if(item == TE_CANCEL){ *x = 166; *w = 54; return; }
    if(item == TE_DELETE){ *x = 222; *w = 50; return; }
    *x = 274; *w = 44;      // Save
}

static void draw_item(int idx, int at){
    const int item = items[idx];
    char one[2];
    int x, y, w;
    color_t fg = at ? TFT_CYAN : TFT_WHITE;
    Font f = cfont;
    if(item >= 0 && item < TE_GROUP){
        const int k = kb_place((char)item);
        if(k >= 0 && group != 3){       // a letter or digit: its keyboard place
            x = kb_shift[k / 16] + (k % 16) * CELL_W;
            y = grid_y + (k / 16) * CELL_H;
        }else{
            x = (idx % COLS) * CELL_W;
            y = grid_y + (idx / COLS) * CELL_H;
        }
        w = CELL_W;
        if(item == ' ') TFT_setFont(DEFAULT_FONT, NULL), fg = at ? TFT_CYAN : TFT_LIGHTGREY;
        else TFT_setFont(UBUNTU16_FONT, NULL);
    }else{
        button_box(item, &x, &w);
        y = buttons_y;
        TFT_setFont(DEFAULT_FONT, NULL);
        if(!at) fg = item == TE_SAVE ? TFT_GREEN : item == TE_CANCEL ? TFT_ORANGE : TFT_LIGHTGREY;
    }
    TFT_fillRect(x, y, w, CELL_H, TFT_BLACK);
    TFT_drawRect(x + 1, y, w - 2, CELL_H - 1, at ? TFT_CYAN : TFT_DARKGREY);
    const char *s = label(item, one);
    _fg = fg;
    _bg = TFT_BLACK;
    TFT_print((char *)s, x + (w - TFT_getStringWidth((char *)s)) / 2, y + (CELL_H - TFT_getfontheight()) / 2);
    cfont = f;
}

// the group in use is marked on its button, which is not in the ring
static void draw_group_mark(void){
    int x, w;
    Font f = cfont;
    TFT_setFont(DEFAULT_FONT, NULL);
    button_box(TE_GROUP + group, &x, &w);
    TFT_fillRect(x, buttons_y, w, CELL_H, TFT_DARKGREY);
    _fg = TFT_WHITE;
    _bg = TFT_DARKGREY;
    TFT_print((char *)group_names[group], x + (w - TFT_getStringWidth((char *)group_names[group])) / 2,
              buttons_y + (CELL_H - TFT_getfontheight()) / 2);
    _bg = TFT_BLACK;
    cfont = f;
}

static void draw_keys(void){
    TFT_fillRect(0, grid_y, _width, buttons_y + CELL_H - grid_y, TFT_BLACK);
    for(int i = 0; i < n_items; i++) draw_item(i, i == cur);
    if(chars[group][0]) draw_group_mark();
}

// the text, on up to two lines, with a cursor after it; a longer one shows its end
static void draw_text(void){
    Font f = cfont;
    TFT_setFont(UBUNTU16_FONT, NULL);
    const int lh = TFT_getfontheight() + 2, room = _width - 14;
    TFT_fillRect(0, text_y, _width, 2 * lh, TFT_BLACK);
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    // how much of the end fits on two lines
    int start = len, used = 0, lines = 1;
    while(start > 0){
        char c[2] = {text[start - 1], 0};
        int cw = TFT_getStringWidth(c);
        if(used + cw > room){
            if(lines == 2) break;
            lines++;
            used = 0;
        }
        used += cw;
        start--;
    }
    // (with the ".." before it, and broken from its start, the end may need a third line: less of it)
    for(bool fits = start == 0; !fits && start < len; ){
        int at = 3 + TFT_getStringWidth("..") + 1, n = 1;
        for(int i = start; i < len; i++){
            char c[2] = {text[i], 0};
            const int cw = TFT_getStringWidth(c);
            if(at + cw > room + 3){ at = 3; n++; }
            at += cw;
        }
        fits = n <= 2;
        if(!fits) start++;
    }
    int x = 3, y = text_y;
    if(start > 0){
        _fg = TFT_DARKGREY;
        TFT_print("..", x, y);
        x = TFT_X;
        _fg = TFT_WHITE;
    }
    for(int i = start; i < len; i++){
        char c[2] = {text[i], 0};
        int cw = TFT_getStringWidth(c);
        if(x + cw > room + 3){ x = 3; y += lh; }
        TFT_print(c, x, y);
        x += cw;
    }
    TFT_fillRect(x + 1, y + 1, 2, lh - 3, TFT_CYAN);     // the cursor
    cfont = f;
    // characters used, at the title's right
    char n[16];
    snprintf(n, sizeof(n), "%d/%d", len, max_len);
    TFT_fillRect(_width - 60, title_y, 60, TFT_getfontheight(), TFT_BLACK);
    _fg = TFT_DARKGREY;
    TFT_print(n, _width - 4 - TFT_getStringWidth(n), title_y);
    _fg = TFT_WHITE;
}

void te_message(const char *msg, int error){
    window();
    TFT_fillRect(0, msg_y, _width, TFT_getfontheight() + 1, TFT_BLACK);
    if(msg && *msg){
        _fg = error ? TFT_RED : TFT_LIGHTGREY;
        _bg = TFT_BLACK;
        TFT_print((char *)msg, 4, msg_y);
        _fg = TFT_WHITE;
    }
}

void te_begin(const char *title, const char *allowed, char *buf, int max){
    owner = _ms && _ms->active_item ? _ms->active_item->id : -1;
    text = buf;
    max_len = max;
    len = strnlen(buf, max);
    buf[len] = 0;
    int n[GROUPS] = {0};
    memset(chars, 0, sizeof(chars));
    for(const char *p = allowed; *p; p++){
        const int g = group_of(*p);
        if(*p >= ' ' && *p <= '~' && n[g] < MAX_CHARS - 1 && !memchr(chars[g], *p, n[g])) chars[g][n[g]++] = *p;
    }
    for(int g = 0; g < 3; g++) kb_sort(chars[g], n[g]);
    group = 0;
    while(group < GROUPS - 1 && !chars[group][0]) group++;
    build_ring();
    cur = 0;

    window();
    menuTFTListForget();
    TFT_fillWindow(TFT_BLACK);
    const int fh = TFT_getfontheight();
    Font f = cfont;
    TFT_setFont(UBUNTU16_FONT, NULL);
    const int lh = TFT_getfontheight() + 2;
    cfont = f;
    title_y = 3;
    text_y = title_y + fh + 4;
    grid_y = text_y + 2 * lh + 4;
    buttons_y = grid_y + 4 * CELL_H + 4;
    msg_y = buttons_y + CELL_H + 3;
    hint_y = msg_y + fh + 3;
    _fg = TFT_WHITE;
    _bg = TFT_BLACK;
    TFT_print((char *)title, 3, title_y);
    TFT_drawFastHLine(0, grid_y - 3, _width, TFT_DARKGREY);
    _fg = TFT_DARKGREY;
    TFT_print("Turn: choose  Press: type  Hold: cancel", 4, hint_y);
    _fg = TFT_WHITE;
    draw_text();
    draw_keys();
}

int te_event(int event){
    window();
    if(event == EV_FWD || event == EV_BWD){
        const int old = cur;
        cur = (cur + (event == EV_FWD ? 1 : n_items - 1)) % n_items;
        draw_item(old, 0);
        draw_item(cur, 1);
        return TE_NONE;
    }
    if(event != EV_SHORT_PRESS) return TE_NONE;
    const int item = items[cur];
    if(item == TE_SAVE || item == TE_CANCEL) return item;
    te_message(NULL, 0);
    if(item == TE_DELETE){
        if(len > 0) text[--len] = 0;
        draw_text();
    }else if(item >= TE_GROUP){
        group = item - TE_GROUP;
        build_ring();
        cur = 0;
        draw_keys();
    }else if(len >= max_len){
        char m[40];
        snprintf(m, sizeof(m), "At most %d characters", max_len);
        te_message(m, 1);
    }else{
        text[len++] = (char)item;
        text[len] = 0;
        draw_text();
    }
    return TE_NONE;
}

int te_active(void){
    return owner >= 0 && _ms && _ms->active_item && _ms->active_item->id == owner;
}

const char *te_text(void){
    return te_active() ? text : "";
}

int te_at(void){
    return te_active() ? items[cur] : TE_NONE;
}

int te_route(int item, int *clicks, int *via_group){
    *via_group = 0;
    if(item > 0 && item < TE_GROUP && !strchr(chars[group], item)){
        const int g = group_of((char)item);
        if(!strchr(chars[g], item)) return -1;
        item = TE_GROUP + g;
        *via_group = 1;
    }
    for(int i = 0; i < n_items; i++){
        if(items[i] != item) continue;
        int d = (i - cur + n_items) % n_items;
        *clicks = d <= n_items / 2 ? d : d - n_items;
        return 0;
    }
    return -1;
}
