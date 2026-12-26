// Ableton Link. Play > Tempo > Link: on or off, the tempo and beats of the session. Voice > Source > Link:
// another device's sound (Link Audio) as what the voice plays; Link is on by itself while a voice does.
// One channel at a time, both voices may play it. Which, and the Delay, are the module's (CONFIG.JSN)
#include <stdio.h>
#include <string.h>
#include "menu_priv.h"
#include "menu_config.h"
#include "menu_items.h"
#include "audio.h"
#include "esp_timer.h"
#include "link_sync.h"
#include "tape_deck.h"
#include "wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const int16_t hands[] = {-1, -2, -4, 100, 150, 200, 250, 300, 400, 500};     // beats late, on the module's (4: a bar); ms
#define HANDS (int)(sizeof(hands) / sizeof(hands[0]))

static bool on;                 // Play > Tempo > Link
static char from[64];           // the channel wanted; "": the first device's Main
static int hand;
static bool changed;            // not on the card yet
static bool kept, mine;         // Link is on for what is set here; the sound that comes, too
static bool again;              // another channel or delay: connect anew
static volatile bool give;      // a tape needs the memory

static bool make_room(void)     // (the tape's task)
{
    if (!mine) return false;
    give = true;
    for (int i = 0; i < 40 && give; i++) vTaskDelay(pdMS_TO_TICKS(50));
    const bool done = !give;
    give = false;
    return done;
}

static const char *late(char *s, size_t n, float beats)
{
    if (beats == 4) snprintf(s, n, "1 bar");
    else snprintf(s, n, beats == 0.5f ? "half a beat" : beats > 1 ? "%g beats" : "%g beat", beats);
    return s;
}

void menuLinkInit(void)
{
    int ms;
    initLink(&on, from, sizeof(from), &ms);
    deck_make_room = make_room;
    for (int i = 0; i < HANDS; i++) if (hands[i] == ms) hand = i;
}

static void store(void)
{
    if (changed && storeLink(on, from, hands[hand])) changed = false;
}

const char *menuLinkFrom(void)
{
    static link_audio_status_t a;
    link_audio_status(&a);
    return a.on ? a.from : from[0] ? from : "Live";
}

static int find(void)           // the wanted one's place in the session's list, -1: not there
{
    char name[64];
    int i = 0;
    for (; link_audio_channel(i, name, sizeof(name)); i++) {
        const size_t n = strlen(name);
        if (from[0] ? strcmp(name, from) == 0 : n > 7 && strcmp(name + n - 7, " / Main") == 0) return i;
    }
    return from[0] || i == 0 ? -1 : 0;
}

// a few times a second, on any page: Link and the sound as the settings want them (the harness's are left alone)
void menuLinkKeep(void)
{
    static int64_t next, seen_at, since;
    static unsigned seen;
    const int64_t now = esp_timer_get_time();
    if (give) {                 // (the sound comes back when the tape has what it needs)
        if (mine) link_audio_take(-1, -1, 0);
        mine = give = false;
        next = now + 3000000;
        return;
    }
    if (now < next && !again) return;
    next = now + 500000;
    const bool plays = data[0].macro.source == VOICE_SOURCE_LINK || data[1].macro.source == VOICE_SOURCE_LINK;
    if (mine && (link_audio_grow() || now - since > 20 * 3600 * 1000000LL)) again = true;       // (net_in.h: a day at the most)
    if (mine && (!plays || again)) {
        link_audio_take(-1, -1, 0);
        mine = false;
    }
    again = false;
    if (on || plays) {
        link_status_t l;
        link_status(&l);
        if (!l.on) {
            if (!wifiWaitForConnectedTimeout(0)) return;
            if (!link_set(true, audioTempo(NULL))) next = now + 10000000;       // (no memory: not each time)
        }
        kept = true;
    } else if (kept) {
        link_set(false, 0);
        kept = false;
    }
    if (!plays || !kept) return;
    link_audio_status_t a;
    link_audio_status(&a);
    if (mine) {                 // nothing for 5 s: it may be back under another number
        if (a.packets != seen) seen = a.packets, seen_at = now;
        if (now - seen_at < 5000000) return;
    }
    const int i = find();
    if (i < 0) return;
    mine = link_audio_take(i, -1, hands[hand]);
    seen = 0;
    seen_at = since = now;
}

// ---- Voice > Source with Link: its rows 1 and 2, and a line below
static char chosen[64];         // while it is turned

void linkRows(int row)          // a row, PRINT_ALL, or -1: what changed
{
    static char shown[3][64];
    char s[3][64], b[16];
    link_status_t l;
    link_audio_status_t a;
    link_status(&l);
    link_audio_status(&a);
    snprintf(s[0], sizeof(s[0]), "%s", chosen[0] ? chosen : a.on ? a.from : from[0] ? from : "(none yet)");
    if (hands[hand] < 0) late(s[1], sizeof(s[1]), -hands[hand]);
    else snprintf(s[1], sizeof(s[1]), "%d ms", hands[hand]);
    if (!wifiWaitForConnectedTimeout(0)) snprintf(s[2], sizeof(s[2]), "No WiFi: Link needs it");
    else if (!l.on) snprintf(s[2], sizeof(s[2]), "Link starts");
    else if (!a.on) snprintf(s[2], sizeof(s[2]), a.channels ? "It is not there now: choose another" : "No sound offered: turn on Link Audio there");
    else if (a.packets == 0) snprintf(s[2], sizeof(s[2]), "Connected, no sound comes yet");
    else if (a.beats > 0 && a.beats < -hands[hand]) snprintf(s[2], sizeof(s[2]), "No memory for that: %s late", late(b, sizeof(b), a.beats));
    else if (a.beats > 0) snprintf(s[2], sizeof(s[2]), "Sound comes, %s late, %u gaps", late(b, sizeof(b), a.beats), a.gaps);
    else snprintf(s[2], sizeof(s[2]), "Sound comes, %u gaps", a.gaps);
    for (int i = 0; i < 3; i++) {
        if (row == -1 ? strcmp(shown[i], s[i]) == 0 : row != PRINT_ALL && row != i + 1) continue;
        strcpy(shown[i], s[i]);
        if (i == 2) menuTFTPrintLine(4, s[i], 0);
        else menuTFTPrintValueFit(i + 1, s[i]);
    }
}

void linkTurn(int row, int dir)
{
    if (row == 2) {
        if (hand + dir < 0 || hand + dir >= HANDS) return;
        hand += dir;
        changed = true;
    } else {
        link_audio_status_t a;
        char name[64];
        int n = 0, at = -1;
        link_audio_status(&a);
        if (!chosen[0]) snprintf(chosen, sizeof(chosen), "%s", a.on ? a.from : from);
        for (; link_audio_channel(n, name, sizeof(name)); n++) if (strcmp(name, chosen) == 0) at = n;
        if (at + dir < 0 || at + dir >= n) return;
        link_audio_channel(at + dir, chosen, sizeof(chosen));
    }
    linkRows(row);
}

void linkRelease(void)          // the row is released: heard from now on
{
    if (chosen[0] && strcmp(chosen, from)) {
        strcpy(from, chosen);
        changed = true;
    }
    chosen[0] = 0;
    again = changed;
    store();
}

// ---- Play > Tempo > Link
int link_def_handler(int it_id, int event, void *event_data)
{
    static const char *const rows[] = {"Link", "Devices"};
    static const int n_rows = 2;
    static int selected;
    static char shown[2][32];
    int menu_pos = 0;           // (the other row only says it)
    const bool plays = data[0].macro.source == VOICE_SOURCE_LINK || data[1].macro.source == VOICE_SOURCE_LINK;
    char s[2][32];
    link_status_t l;

    switch (event) {
        case EV_ENTERED_MENU:
            selected = 0;
            menuTFTSetDimRows(rows, 2);
            menuTFTPrintMenu(rows, &n_rows);
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
            menuTFTPrintPageTitle("Link");
            menuTFTPrintLine(4, "Tempo and beats, shared with Live.", 0);
            menuTFTPrintLine(5, "Their sound: Voice > Source > Link", 0);
            shown[0][0] = shown[1][0] = 0;
            break;
        case EV_FWD:
        case EV_BWD:
            if (!selected || on == (event == EV_FWD)) break;
            on = event == EV_FWD;
            changed = true;
            break;
        case EV_SHORT_PRESS:
        case EV_LONG_PRESS:
            if (event == EV_LONG_PRESS && !selected) return M_TEMPO;
            selected = event == EV_SHORT_PRESS && !selected;
            menuTFTSelectMenuItem(&menu_pos, selected, rows, &n_rows);
            if (!selected) store();
            break;
        default:
            break;
    }
    link_status(&l);
    snprintf(s[0], sizeof(s[0]), "%s", on ? "On" : plays ? "On (for a voice)" : "Off");
    if (!l.on) snprintf(s[1], sizeof(s[1]), "%s", on || plays ? wifiWaitForConnectedTimeout(0) ? "Starts" : "No WiFi" : "-");
    else snprintf(s[1], sizeof(s[1]), "%d, %.1f BPM", l.peers, l.bpm);
    for (int i = 0; i < 2; i++)
        if (strcmp(s[i], shown[i])) {
            strcpy(shown[i], s[i]);
            menuTFTPrintRowValue(i, s[i]);
        }
    return 0;
}
