// Play > Tempo > Link: Ableton Link, and another device's sound as a voice's source (Link Audio). Nothing of it
// is kept: off after each start
#include <stdio.h>
#include <string.h>
#include "menu_priv.h"
#include "menu_config.h"
#include "menu_items.h"
#include "audio.h"
#include "link_sync.h"

enum { ROW_ON, ROW_DEVICES, ROW_FROM, ROW_VOICE, ROW_HAND, ROWS };
static const char *const rows[] = {"Link", "Devices", "Sound from", "Plays on", "Delay"};
static const int n_rows = ROWS;
static const int16_t hands[] = {-1, -2, 100,      // beats late, on the module's; ms
                                 150, 200, 250, 300, 400, 500};
#define HANDS (int)(sizeof(hands) / sizeof(hands[0]))

static int channel = -1;        // in the session's list, -1: none
static int voice, hand;
static char wanted[64];         // the channel's name: the list changes as devices come and go
static const char *said;

static void link_print(int row)         // row, PRINT_ALL, or -1: what changed
{
    static char shown[ROWS + 1][64];
    char s[ROWS + 1][64] = {""};
    link_status_t l;
    link_audio_status_t a;
    link_status(&l);
    link_audio_status(&a);
    snprintf(s[ROW_ON], sizeof(s[0]), "%s", l.on ? "On" : "Off");
    if (l.on) snprintf(s[ROW_DEVICES], sizeof(s[0]), "%d, %.1f BPM", l.peers, l.bpm);
    if (l.on) snprintf(s[ROW_FROM], sizeof(s[0]), "%s", wanted[0] ? wanted : a.channels ? "None" : "None offered");
    snprintf(s[ROW_VOICE], sizeof(s[0]), "Voice %d", voice + 1);
    if (hands[hand] < 0) snprintf(s[ROW_HAND], sizeof(s[0]), "%d beat%s", -hands[hand], hands[hand] < -1 ? "s" : "");
    else snprintf(s[ROW_HAND], sizeof(s[0]), "%d ms", hands[hand]);
    if (said) snprintf(s[ROWS], sizeof(s[0]), "%s", said);
    else if (a.voice >= 0 && a.packets && a.beats > 0) snprintf(s[ROWS], sizeof(s[0]), "Sound comes, %g beat%s late, %u gaps", a.beats, a.beats > 1 ? "s" : "", a.gaps);
    else if (a.voice >= 0) snprintf(s[ROWS], sizeof(s[0]), a.packets ? "Sound comes, %u gaps" : "No sound comes yet", a.gaps);
    for (int i = 0; i <= ROWS; i++) {
        if (row == -1 ? strcmp(shown[i], s[i]) == 0 : row != PRINT_ALL && row != i) continue;
        strcpy(shown[i], s[i]);
        if (i < ROWS) menuTFTPrintRowValue(i, s[i]);
        else menuTFTPrintLine(ROWS + 1, s[i], said != NULL);
    }
}

static void take(void)
{
    char name[64];
    channel = -1;
    for (int i = 0; wanted[0] && link_audio_channel(i, name, sizeof(name)); i++)
        if (strcmp(name, wanted) == 0) channel = i;
    said = NULL;
    if (wanted[0] && channel < 0) said = "That channel is gone";
    else if (!link_audio_take(channel, voice, hands[hand])) said = "It cannot be used now";
    if (said) link_audio_take(-1, -1, 0), wanted[0] = '\0';
}

// the next channel's name, or none
static void turn_channel(int dir)
{
    char name[64];
    int n = 0, at = -1;
    while (link_audio_channel(n, name, sizeof(name))) {
        if (strcmp(name, wanted) == 0) at = n;
        n++;
    }
    at += dir;
    if (at < -1 || at >= n) return;
    if (at < 0 || !link_audio_channel(at, wanted, sizeof(wanted))) wanted[0] = '\0';
}

int link_def_handler(int it_id, int event, void *event_data)
{
    static int menu_pos, selected;
    static char had[64];
    static int had_voice, had_hand;
    const int dir = event == EV_FWD ? 1 : -1;
    link_status_t l;

    switch (event) {
        case EV_ENTERED_MENU:
            said = NULL;
            link_status(&l);
            if (!selected) {            // (as it is: it may have been connected or ended elsewhere)
                link_audio_status_t a;
                link_audio_status(&a);
                snprintf(wanted, sizeof(wanted), "%s", a.voice >= 0 ? a.from : "");
                if (a.voice >= 0) voice = a.voice;
            }
            menuTFTSetDimRows(rows, l.on ? 1u << ROW_DEVICES : ~1u);
            menuTFTPrintMenu(rows, &n_rows);
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
            link_print(PRINT_ALL);
            menuTFTPrintPageTitle("Link");
            break;
        case EV_TIMER_REPEATING_FAST:
            link_print(-1);
            break;
        case EV_FWD:
        case EV_BWD:
            if (!selected) {
                menu_pos = (menu_pos + dir + n_rows) % n_rows;
                menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
                break;
            }
            if (menu_pos == ROW_ON) {
                link_status(&l);
                if ((dir > 0) == l.on) break;
                if (l.on) wanted[0] = '\0';
                said = link_set(dir > 0, audioTempo(NULL)) ? NULL : "No memory for it: restart the module";
                link_status(&l);
                menuTFTSetDimRows(rows, l.on ? 1u << ROW_DEVICES : ~1u);
                menuTFTPrintMenu(rows, &n_rows);
                menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
                link_print(PRINT_ALL);
                menuTFTPrintPageTitle("Link");
                break;
            }
            if (menu_pos == ROW_FROM) turn_channel(dir);
            if (menu_pos == ROW_VOICE) voice = dir > 0;
            if (menu_pos == ROW_HAND && hand + dir >= 0 && hand + dir < HANDS) hand += dir;
            link_print(menu_pos);
            break;
        case EV_SHORT_PRESS:
            link_status(&l);
            if (menu_pos == ROW_DEVICES || (menu_pos != ROW_ON && !l.on)) break;
            selected = !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
            if (selected) {
                strcpy(had, wanted);
                had_voice = voice;
                had_hand = hand;
            } else if (menu_pos != ROW_ON && (strcmp(had, wanted) || ((had_voice != voice || had_hand != hand) && wanted[0]))) take(), link_print(PRINT_ALL);
            break;
        case EV_LONG_PRESS:
            if (selected) {         // one step back: the value as it was
                selected = 0;
                if (menu_pos != ROW_ON) {
                    strcpy(wanted, had);
                    voice = had_voice;
                    hand = had_hand;
                }
                menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
                link_print(PRINT_ALL);
                break;
            }
            return M_TEMPO;
        default:
            break;
    }
    return 0;
}
