// The CV Matrix page, and what the other pages ask of the matrix
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "menu_priv.h"
#include "audio.h"
#include "cv_cal.h"
#include "esp_attr.h"
#include "menu_items.h"
#include "testharness.h"
#include "ui_events.h"

matrix_ui_row_t matrix[MTX_ROWS];
QueueHandle_t m_event_queue = NULL;

#define MATRIX_EVENT_WAIT pdMS_TO_TICKS(100)

// a matrix row to the audio task; all of them
static void send_matrix_row(int row){
    const matrix_event_t ev = {.row = row, .set = matrix[row]};
    xQueueSend(m_event_queue, &ev, MATRIX_EVENT_WAIT);
}

void send_matrix(void){ for(int i = 2; i < MTX_ROWS; i++) send_matrix_row(i); }      // (0 and 1: only for show)

void matrix_clear(void){
    memset(matrix, 0, sizeof(matrix));
    for(int i = 0; i < MTX_SOURCES; i++) matrix[i].src = i;
    matrix[0].dst = MTX_V0_PITCH;
    matrix[1].dst = MTX_V1_PITCH;
}

// CV Matrix: a destination is chosen in two lists, first its group
// (first..last, then the extras added later at the list's end: presets store the numbers;
// a voice's list is in its own order, the filter's together)
static const uint8_t v0_order[] = {
    MTX_V0_VOLUME, MTX_V0_PAN, MTX_V0_PITCH, MTX_V0_PB_SPEED, MTX_V0_DIST_DRIVE, MTX_V0_DLY_SEND,
    MTX_V0_FILTER_BASE, MTX_V0_FILTER_WIDTH, MTX_V0_FILTER_Q, MTX_V0_FLT_MORPH, MTX_V0_FLT_VOCT,
    MTX_V0_MODE_START, MTX_V0_MODE_LSTART, MTX_V0_MODE_LEND, MTX_V0_SLICE, MTX_V0_TRIGGER};
static const uint8_t v1_order[] = {
    MTX_V1_VOLUME, MTX_V1_PAN, MTX_V1_PITCH, MTX_V1_PB_SPEED, MTX_V1_DIST_DRIVE, MTX_V1_DLY_SEND,
    MTX_V1_FILTER_BASE, MTX_V1_FILTER_WIDTH, MTX_V1_FILTER_Q, MTX_V1_FLT_MORPH, MTX_V1_FLT_VOCT,
    MTX_V1_MODE_START, MTX_V1_MODE_LSTART, MTX_V1_MODE_LEND, MTX_V1_SLICE, MTX_V1_TRIGGER};
static const uint8_t env_order[] = {
    MTX_E0_ATTACK, MTX_E0_DECAY, MTX_E0_SUSTAIN, MTX_E0_RELEASE, MTX_E0_TRIGGER, MTX_E1_ATTACK, MTX_E1_DECAY, MTX_E1_SUSTAIN, MTX_E1_RELEASE, MTX_E1_TRIGGER,
    MTX_E2_ATTACK, MTX_E2_DECAY, MTX_E2_SUSTAIN, MTX_E2_RELEASE, MTX_E2_TRIGGER, MTX_E3_ATTACK, MTX_E3_DECAY, MTX_E3_SUSTAIN, MTX_E3_RELEASE, MTX_E3_TRIGGER};
static const struct { const char *name; uint8_t first, last; const uint8_t *order; uint8_t n_order; } dst_groups[] = {
    {"None", MTX_NONE, MTX_NONE, NULL, 0},
    {"Voice 1", 0, 0, v0_order, sizeof(v0_order)},
    {"Voice 1: Macro Osc", MTX_V0_MO_HARMONICS, MTX_V0_MO_MODEL, NULL, 0},
    {"Voice 1: WORM", MTX_V0_WORM_MODE, MTX_V0_WORM_SPEED, NULL, 0},
    {"Voice 2", 0, 0, v1_order, sizeof(v1_order)},
    {"Voice 2: Macro Osc", MTX_V1_MO_HARMONICS, MTX_V1_MO_MODEL, NULL, 0},
    {"Voice 2: WORM", MTX_V1_WORM_MODE, MTX_V1_WORM_SPEED, NULL, 0},
    {"Delay", MTX_DELAY_TIME, MTX_DELAY_VOL, NULL, 0},
    {"Envelopes", 0, 0, env_order, sizeof(env_order)},
    {"LFOs 1 to 4", MTX_L0_LEVEL, MTX_L0_LEVEL + 15, NULL, 0},
    {"LFOs 5 to 8", MTX_L0_LEVEL + 16, MTX_L0_LEVEL + 31, NULL, 0},
    {"Tape", MTX_TAPE_PLAY, MTX_TAPE_L3, NULL, 0},
    {"Tempo", MTX_CLOCK, MTX_CLOCK, NULL, 0},
};
#define N_DST_GROUPS (int)(sizeof(dst_groups) / sizeof(dst_groups[0]))

_Static_assert(LFOS == 8, "their groups");

static int dst_count(int group){
    return dst_groups[group].order ? dst_groups[group].n_order : dst_groups[group].last - dst_groups[group].first + 1;
}

static int dst_at(int group, int i){
    return dst_groups[group].order ? dst_groups[group].order[i] : dst_groups[group].first + i;
}

// The CV Matrix page's rows, as rows of matrix: each source's own, or if that is free those it has beside it
static uint8_t matrix_rows[MTX_ROWS];
static int matrix_n;

static void matrix_layout(void){
    matrix_n = 0;
    for(int src = 0; src < MTX_SOURCES; src++){
        int more = 0;
        for(int i = MTX_SOURCES; i < MTX_ROWS; i++) if(matrix[i].dst != MTX_NONE && matrix[i].src == src) more++;
        if(matrix[src].dst != MTX_NONE || more == 0) matrix_rows[matrix_n++] = src;
        for(int i = MTX_SOURCES; more && i < MTX_ROWS; i++) if(matrix[i].dst != MTX_NONE && matrix[i].src == src) matrix_rows[matrix_n++] = i;
    }
}

// a free row for one more destination of src, -1: all taken
static int matrix_free_row(int src){
    if(matrix[src].dst == MTX_NONE) return src;
    for(int i = MTX_SOURCES; i < MTX_ROWS; i++) if(matrix[i].dst == MTX_NONE) return i;
    return -1;
}

static void set_matrix_row(int row, int src, int dst, int amt){
    // a free row is as new: the settings are compared with the saved ones
    matrix[row] = (matrix_ui_row_t){dst == MTX_NONE && row >= MTX_SOURCES ? 0 : src, dst, amt};
    if(dst == MTX_NONE && row >= MTX_SOURCES) matrix[row].amt = 0;
    send_matrix_row(row);
}

// (an LFO or an envelope is no clock). One entry more, "+ Another destination", for a row that has one
static int groups_of(int src){ return src < CV_JACKS ? N_DST_GROUPS : N_DST_GROUPS - 1; }
static bool more_offered(int row){ return matrix[row].dst != MTX_NONE && matrix_free_row(matrix[row].src) >= 0; }

// the other sources on destination d: how many, and the first one's row
static int dst_others(int row, int d, int *first){
    int n = 0;
    // (Pitch CV's own rows count too: it moves the pitch beside the matrix)
    for(int k = 0; k < MTX_ROWS; k++) if(d != MTX_NONE && k != row && matrix[k].dst == d && n++ == 0) *first = k;
    return n;
}

// an envelope striking itself would never come beyond its first part
static bool own_trigger(int src, int d){ return src >= MTX_ENVS && d == MTX_E0_TRIGGER + src - MTX_ENVS; }

// source src on this row cannot have d: it has it already, or d is the clock, which has one source
bool dst_refused(int row, int src, int d){
    if(d == MTX_NONE) return false;
    if(own_trigger(src, d)) return true;
    for(int k = 0; k < MTX_ROWS; k++) if(k != row && matrix[k].dst == d && (d == MTX_CLOCK || matrix[k].src == src)) return true;
    return false;
}

const char *source_name(int src, char *s, size_t n){
    if(src < CV_JACKS) snprintf(s, n, "CV %d", src + 1);
    else if(src < MTX_ENVS) snprintf(s, n, "LFO %d", src - CV_JACKS + 1);
    else snprintf(s, n, "Envelope %d", src - MTX_ENVS + 1);
    return s;
}

// the list for source of on that row (group -1: of the groups) with sel framed
static void dst_list_show(int row, int of, int group, int sel){
    const char *names[24];
    EXT_RAM_BSS_ATTR static char text[24][40];
    char title[48];
    char src[20];
    const int n = group < 0 ? groups_of(of) + more_offered(row) : dst_count(group);
    source_name(of, src, sizeof(src));
    if(group < 0) snprintf(title, sizeof(title), "%s moves", src);
    else snprintf(title, sizeof(title), "%s moves: %s", src, dst_groups[group].name);
    for(int i = 0; i < n; i++){
        names[i] = text[i];
        if(group < 0){
            names[i] = i == groups_of(of) ? "+ Another destination" : dst_groups[i].name;
            continue;
        }
        const int d = dst_at(group, i);
        int k = 0;
        const int others = dst_others(row, d, &k);
        const char *name = matrix_parameter_items[d];
        source_name(matrix[k].src, src, sizeof(src));
        if(own_trigger(of, d)) snprintf(text[i], sizeof(text[i]), "%s  (its own)", name);
        else if(dst_refused(row, of, d)) snprintf(text[i], sizeof(text[i]), "%s  (%s has it)", name, src);
        else if(others > 1) snprintf(text[i], sizeof(text[i]), "%s  (also %d others)", name, others);
        else if(others) snprintf(text[i], sizeof(text[i]), "%s  (also %s)", name, src);
        else snprintf(text[i], sizeof(text[i]), "%s", name);
    }
    menuTFTPrintNameList(title, names, n, sel);
    TH_BROWSER(group < 0 ? names[sel] : matrix_parameter_items[dst_at(group, sel)], sel, n);
}

int matrix_def_handler(int it_id, int event, void* event_data){
    static int matrix_pos_v = 0, matrix_pos_h = 0;  //vertical/horizontal position
    static bool selected_v = 0, selected_h = 0;
    static const int items_h = 3;                   // the page's columns
    static int list = 0, group = 0, sel = 0;        // choosing a destination: 1 the groups, 2 the group's
    static int row, src;                            // of matrix: the one the page's cursor is on, or a new one (list), and its source
    static int16_t cv_shown[MTX_ROWS];              // the CV a row's bar shows, -1: none
    const int dir = event == EV_FWD ? 1 : -1;
    bool draw = false;

    if(!list){
        matrix_layout();                            // (a preset may have been loaded meanwhile)
        if(matrix_pos_v >= matrix_n) matrix_pos_v = matrix_n - 1;
        row = matrix_rows[matrix_pos_v];
        src = matrix[row].src;
    }
    if(list && (event == EV_FWD || event == EV_BWD)){
        const int n = list == 1 ? groups_of(src) + more_offered(row) : dst_count(group);
        sel = (sel + dir + n) % n;
        dst_list_show(row, src, list == 1 ? -1 : group, sel);
        return 0;
    }
    if(list && event == EV_LONG_PRESS){     // one step back, nothing changed
        if(list == 2){
            list = 1;
            sel = group;
            dst_list_show(row, src, -1, sel);
            return 0;
        }
        list = 0;
        draw = true;
    }else if(list && event == EV_SHORT_PRESS){
        if(list == 1 && sel == groups_of(src)){     // one more: the row stays free, and off the page, until one is chosen
            row = matrix_free_row(src);
            sel = 0;
            dst_list_show(row, src, -1, sel);
            return 0;
        }
        if(list == 1 && sel != 0){
            group = sel;
            list = 2;
            sel = 0;
            for(int i = 0; i < dst_count(group); i++) if(dst_at(group, i) == matrix[row].dst) sel = i;
            dst_list_show(row, src, group, sel);
            return 0;
        }
        const int d = list == 1 ? MTX_NONE : dst_at(group, sel);
        if(dst_refused(row, src, d)) return 0;
        if(d != matrix[row].dst){
            // (Trigger: at 0 it does nothing)
            set_matrix_row(row, src, d, d >= MTX_V0_TRIGGER && d <= MTX_E3_TRIGGER && matrix[row].amt == 0 ? 100 : matrix[row].amt);
        }
        list = 0;
        draw = true;
    }else switch(event){
        case EV_ENTERED_MENU: {
            static unsigned seen;
            if(place_forgotten(&seen)) matrix_pos_v = 0;
        }
            matrix_layout();
            if(matrix_pos_v >= matrix_n) matrix_pos_v = matrix_n - 1;
            row = matrix_rows[matrix_pos_v];
            src = matrix[row].src;
            matrix_pos_h = 0;
            selected_v = 0;
            selected_h = 0;
            list = 0;
            draw = true;
            break;
        case EV_FWD:
        case EV_BWD:
            if(selected_h){                 // the amount
                for(int k = encoderSteps(SID_MTX_AMOUNT); k > 0; k--)
                    stepItemAmount(matrix, row, dir);
                menuTFTPrintMatrixAmount(matrix, matrix_pos_v);
                if(matrix[row].dst != MTX_NONE) send_matrix_row(row);
                break;
            }
            if(selected_v) matrix_pos_h = (matrix_pos_h + dir + items_h) % items_h;
            else{
                matrix_pos_v = (matrix_pos_v + dir + matrix_n) % matrix_n;
                row = matrix_rows[matrix_pos_v];
                src = matrix[row].src;
            }
            if(menuTFTMatrixShow(matrix_pos_v, matrix_rows, matrix_n)){
                draw = true;
                break;
            }
            menuTFTSelectMatrixItem(matrix_pos_v, 0, matrix_pos_h);
            break;
        case EV_SHORT_PRESS:
            if(!selected_v){
                if(row < 2) break;          // CV 1 and 2: set in Voice > Pitch CV
                selected_v = 1;
                menuTFTPrintMatrixRowIndicator(selected_v, matrix_pos_v);
                break;
            }
            if(matrix_pos_h == 2){
                if(row < 2) break;          // Pitch CV's (Voice > Pitch CV)
                list = 1;
                sel = 0;
                for(int g = 0; g < groups_of(src); g++)
                    for(int i = 0; i < dst_count(g); i++) if(dst_at(g, i) == matrix[row].dst) sel = g;
                dst_list_show(row, src, -1, sel);
                break;
            }
            if(matrix_pos_h == 1){
                selected_h = !selected_h;
            }else{
                selected_v = 0;
                menuTFTPrintMatrixRowIndicator(selected_v, matrix_pos_v);
            }
            menuTFTSelectMatrixItem(matrix_pos_v, selected_h, matrix_pos_h);
            break;
        case EV_TIMER_REPEATING_FAST:
            if(list) break;
            for(int i = 0; i < matrix_n; i++){              // redrawn when it moved by a pixel
                const matrix_ui_row_t *m = &matrix[matrix_rows[i]];
                if(i > 0 && matrix[matrix_rows[i - 1]].src == m->src) continue;     // (its first row has the bar)
                int cv = m->src >= CV_JACKS && m->dst == MTX_NONE ? 0 : audioCVReading(m->src);      // (an LFO that moves nothing: still)
                if(m->src >= MTX_ENVS && cv) cv = cv > 2048 ? 2 * (cv - 2048) : 0;      // (an envelope: from the left)
                if(cv_shown[i] >= 0 && abs(cv - cv_shown[i]) < 4096 / MATRIX_CV_W) continue;
                cv_shown[i] = cv;
                menuTFTPrintMatrixCV(i, (cv * MATRIX_CV_W + 2048) / 4096);
            }
            break;
        case EV_LONG_PRESS:
            // one step back: release the amount, then the row
            if(selected_h){
                selected_h = 0;
                menuTFTSelectMatrixItem(matrix_pos_v, 0, matrix_pos_h);
                break;
            }
            if(selected_v){
                selected_v = 0;
                matrix_pos_h = 0;
                menuTFTPrintMatrixRowIndicator(selected_v, matrix_pos_v);
                menuTFTSelectMatrixItem(matrix_pos_v, 0, matrix_pos_h);
                break;
            }
            return M_PLAY;
        default:
            break;
    }
    if(draw){
        TH_BROWSER("", 0, 0);
        // a new row, or one that went: the cursor stays with the row, or with its source
        matrix_layout();
        for(int i = matrix_n - 1, own = 0; i >= 0; i--){
            if(matrix_rows[i] == row) matrix_pos_v = i, own = 1;
            else if(!own && matrix[matrix_rows[i]].src == src) matrix_pos_v = i;
        }
        menuTFTMatrixShow(matrix_pos_v, matrix_rows, matrix_n);
        menuTFTPrintMatrixMenu(matrix);
        menuTFTSelectMatrixItem(matrix_pos_v, 0, matrix_pos_h);
        menuTFTPrintMatrixAmount(matrix, PRINT_ALL);
        menuTFTPrintMatrixDestination(matrix);
        if(selected_v) menuTFTPrintMatrixRowIndicator(1, matrix_pos_v);
        for(int i = 0; i < MTX_ROWS; i++) cv_shown[i] = -1;
    }
    return 0;
}

// what a source moves, for its own page: "V1 Cutoff, 50 % (+ 2 more)"; amount: with it. "" if nothing
const char *source_moves(int src, bool amount, char *s, size_t n){
    int count = 0;
    s[0] = 0;
    for(int i = 0; i < MTX_ROWS; i++){
        if(matrix[i].dst == MTX_NONE || matrix[i].src != src || count++) continue;
        if(amount) snprintf(s, n, "%s, %d %%", matrix_parameter_items[matrix[i].dst], matrix[i].amt);
        else snprintf(s, n, "%s", matrix_parameter_items[matrix[i].dst]);
    }
    if(count > 1) snprintf(s + strlen(s), n - strlen(s), " +%d", count - 1);
    return s;
}
