// Play > Effects > Compressor: the whole mix, before the output, and each voice's own (components/audio/compressor.c)
#include <stdio.h>
#include <string.h>
#include "menu_priv.h"
#include "menu_items.h"
#include "compressor.h"

static const char *const rows[] = {"Compressor", "Amount", "Mix", "Duck", "Duck by", "V1 Amount", "V1 Mix", "V2 Amount", "V2 Mix", "Reduction"};
static const int n_rows = sizeof(rows) / sizeof(rows[0]), n_set = 9;        // (the last one only shows)
static const char *const bys[COMP_DUCK_BYS] = {"V1's trigger", "The beat", "V2's trigger"};
static const uint8_t next_by[COMP_DUCK_BYS] = {COMP_DUCK_VOICE2, COMP_DUCK_VOICE1, COMP_DUCK_BEAT};       // (what follows V1, the beat, V2)
static char shown[12];

void compDefaults(comp_data_t *c)
{
    *c = (comp_data_t){.is_active = false, .amount = 40, .mix = 100, .duck = 0, .duck_by = COMP_DUCK_VOICE1,
                       .voice_amount = {0, 0}, .voice_mix = {100, 100}};
}

static uint8_t *percent(int row)
{
    comp_data_t *c = &effectData.comp;
    if (row > 4) return row & 1 ? &c->voice_amount[(row - 5) / 2] : &c->voice_mix[(row - 5) / 2];
    return row == 1 ? &c->amount : row == 2 ? &c->mix : &c->duck;
}

static void print(int row)
{
    const comp_data_t *c = &effectData.comp;
    char s[16];
    if (row == 0) snprintf(s, sizeof(s), "%s", toggle_items[c->is_active ? 1 : 0]);
    else if (row == 4) snprintf(s, sizeof(s), "%s", bys[c->duck_by < COMP_DUCK_BYS ? c->duck_by : 0]);
    else snprintf(s, sizeof(s), "%d %%", *percent(row));
    menuTFTPrintValueAt(row, s);
}

static void reduction(void)
{
    char s[12] = "-";
    const float db = comp_main_reduction();
    if (effectData.comp.is_active) snprintf(s, sizeof(s), db < 0.5f ? "0 dB" : "-%.0f dB", db);
    if (!strcmp(s, shown)) return;
    strcpy(shown, s);
    menuTFTPrintValueAt(n_rows - 1, s);
}

// (off: only the mix's rows; a voice's are on by their Amount)
static void dim(void) { menuTFTSetDimRows(rows, effectData.comp.is_active ? 0 : 0x1e | 1u << (n_rows - 1)); }

int compressor_def_handler(int it_id, int event, void *event_data)
{
    static int menu_pos, selected;
    comp_data_t *c = &effectData.comp;
    switch (event) {
        case EV_ENTERED_MENU:
            { static unsigned seen; if (place_forgotten(&seen)) menu_pos = 0; }
            dim();
            menuTFTPrintMenu(rows, &n_rows);
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
            for (int i = 0; i < n_set; i++) print(i);
            menuTFTPrintPageTitle("Compressor");
            shown[0] = 0;
            reduction();
            break;
        case EV_TIMER_REPEATING_FAST:
            reduction();
            break;
        case EV_FWD:
        case EV_BWD: {
            const int by = event == EV_FWD ? 1 : -1;
            if (!selected) {
                menu_pos = (menu_pos + by + n_set) % n_set;
                menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
                break;
            }
            if (menu_pos == 0) {
                c->is_active = !c->is_active;
                dim();
                for (int i = 1; i < n_rows; i++) menuTFTPrintRowLabel(rows, i);
            }
            else if (menu_pos == 4) c->duck_by = by > 0 ? next_by[c->duck_by % COMP_DUCK_BYS] : next_by[next_by[c->duck_by % COMP_DUCK_BYS]];
            else turn_percent(percent(menu_pos), encoderSteps(SID_REVERB) * by);
            print(menu_pos);
            if (menu_pos == 0) menuTFTPrintPageTitle("Compressor");     // (row 0's redraw cleared it)
            xQueueOverwrite(eff_queue, &effectData);
            break;
        }
        case EV_SHORT_PRESS:
        case EV_LONG_PRESS:
            if (event == EV_LONG_PRESS && !selected) return M_EFFECTS;
            selected = event == EV_SHORT_PRESS && !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
            break;
        default:
            break;
    }
    return 0;
}
