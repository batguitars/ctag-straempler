// Play > Effects > Chorus: a send effect (components/audio/chorus.c)
#include <stdio.h>
#include "menu_priv.h"
#include "menu_items.h"
#include "chorus.h"

static const char *const rows[] = {"Chorus", "Rate", "Depth", "Width", "V1 Send", "V2 Send", "In Send"};
static const int n_rows = sizeof(rows) / sizeof(rows[0]);

void chorusDefaults(chorus_data_t *c)
{
    *c = (chorus_data_t){.is_active = false, .rate = 35, .depth = 40, .width = 100};
}

static uint8_t *value(int row)
{
    chorus_data_t *c = &effectData.chorus;
    uint8_t *const v[] = {&c->rate, &c->depth, &c->width, &c->send[0], &c->send[1], &c->in_send};
    return v[row - 1];
}

static void print(int row)
{
    char s[16];
    if (row == 0) snprintf(s, sizeof(s), "%s", toggle_items[effectData.chorus.is_active ? 1 : 0]);
    else if (row == 1) snprintf(s, sizeof(s), "%.2f Hz", chorus_hz(*value(row)));
    else snprintf(s, sizeof(s), "%d %%", *value(row));
    menuTFTPrintValueAt(row, s);
}

static void dim(void) { menuTFTSetDimRows(rows, effectData.chorus.is_active ? 0 : ~1u); }

int chorus_def_handler(int it_id, int event, void *event_data)
{
    static int menu_pos, selected;
    switch (event) {
        case EV_ENTERED_MENU:
            { static unsigned seen; if (place_forgotten(&seen)) menu_pos = 0; }
            dim();
            menuTFTPrintMenu(rows, &n_rows);
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
            for (int i = 0; i < n_rows; i++) print(i);
            menuTFTPrintPageTitle("Chorus");
            break;
        case EV_FWD:
        case EV_BWD: {
            const int by = event == EV_FWD ? 1 : -1;
            if (!selected) {
                menu_pos = (menu_pos + by + n_rows) % n_rows;
                menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
                break;
            }
            if (menu_pos == 0) {
                effectData.chorus.is_active = !effectData.chorus.is_active;
                dim();
                for (int i = 1; i < n_rows; i++) menuTFTPrintRowLabel(rows, i);
            }
            else turn_percent(value(menu_pos), encoderSteps(SID_REVERB) * by);
            print(menu_pos);
            if (menu_pos == 0) menuTFTPrintPageTitle("Chorus");     // (row 0's redraw cleared it)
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
