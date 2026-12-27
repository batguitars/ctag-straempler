// menu_tape.c: the Tape pages (menu_tape.h)
//
// Tape: a row of items that a press acts on (Play, Rec, <<, Go, Trk, Loop, Edit, Undo, Set: short, so that they fit), below it
// where the tape is and its tracks (a bar beside the one Rec goes to): a window of beats that is turned over like a page, so while it plays
// only the playhead is drawn; along the lower edge the level of what Rec records. The tape runs on when the page is left.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_attr.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "ff.h"
#include "audio.h"
#include "fileio.h"
#include "menu.h"
#include "menu_items.h"
#include "menu_tape.h"
#include "menu_types.h"
#include "menu_utils.h"
#include "menutft.h"
#include "textentry.h"
#include "tape_deck.h"
#include "ui_events.h"

static struct
{
    char name[TAPE_NAME_MAX + 1];       // the tape opened last
    deck_src_t src;
    int track;
    bool add, buttons;
    enum { START_NOW, START_BEAT, START_TRIGGER, START_COUNT } start;     // (Rec only: from a trigger on)
    int mix_to;                         // 0 nothing, 1, 2 a voice, from MIX_TRACK on the tape's own tracks
    int fade;                           // of fade_ms
    int grid;                           // of grid_beats
    int count_in;                       // bars
} set;
#define MIX_TRACK 3
static bool set_dirty;
static bool opened;                     // the last tape has been looked for
_Static_assert(TAPE_LANES == DECK_TRACKS, "the page has a lane for each track");

#define ROW_POS 2                       // text rows under the items
#define ROW_TARGET 3
#define ROW_STATUS 12

static float beat_len(void) { int clock; const float b = audioTempo(&clock); return TAPE_RATE * 60.0f / (b > 1.0f ? b : 120.0f); }
// what Go, the loop, Drop and in and out here go by
enum { GRID_BAR, GRID_BEAT, GRID_HALF, GRID_QUARTER, GRID_COUNT };
static const float grid_beats[] = {4.0f, 1.0f, 0.5f, 0.25f};
static const char *const grid_names[] = {"bar", "beat", "half", "quarter"}, *const grid_labels[] = {"1 bar", "1 beat", "1/2 beat", "1/4 beat"};
static float grid_len(void) { return beat_len() * grid_beats[set.grid]; }
static uint32_t to_grid(uint32_t pos)
{
    const float b = grid_len();
    const uint32_t p = (uint32_t)((float)(uint32_t)(pos / b + 0.5f) * b + 0.5f);
    return p < TAPE_LEN ? p : TAPE_LEN;
}

// ---- the settings, in CONFIG.JSN

static const char *const src_labels[] = {"Voice 1", "Voice 2", "Input", "Mix"};

static const uint8_t fade_ms[] = {0, 10, 25, 50, 100};
#define FADES ((int)sizeof(fade_ms))
#define COUNT_BARS 2

static void apply(void)
{
    deck_loop_fade(fade_ms[set.fade]);
    deck_target(set.track, set.src);
    deck_add(set.add);
    deck_on_beat(set.start == START_BEAT);
    deck_on_trigger(set.start == START_TRIGGER);
    deck_count_in(4 * set.count_in);
}

void menuTapeSettings(void)
{
    set.src = DECK_SRC_MIX;
    set.grid = GRID_BEAT;
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(root, "settings"), "tape");
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(t, "name");
    if (cJSON_IsString(v) && strlen(v->valuestring) <= TAPE_NAME_MAX) strcpy(set.name, v->valuestring);
    v = cJSON_GetObjectItemCaseSensitive(t, "source");
    for (int i = 0; cJSON_IsString(v) && i < DECK_SRC_COUNT; i++)
        if (!strcmp(v->valuestring, deck_src_name((deck_src_t)i))) set.src = (deck_src_t)i;
    set.add = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(t, "add"));
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(t, "on_beat"))) set.start = START_BEAT;
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(t, "on_trigger"))) set.start = START_TRIGGER;
    set.buttons = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(t, "buttons"));
    v = cJSON_GetObjectItemCaseSensitive(t, "mix_to");
    if (cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint < MIX_TRACK + DECK_TRACKS) set.mix_to = v->valueint;
    v = cJSON_GetObjectItemCaseSensitive(t, "loop_fade");
    for (int i = 0; cJSON_IsNumber(v) && i < FADES; i++) if (v->valueint == fade_ms[i]) set.fade = i;
    v = cJSON_GetObjectItemCaseSensitive(t, "grid");
    for (int i = 0; cJSON_IsString(v) && i < GRID_COUNT; i++) if (!strcmp(v->valuestring, grid_names[i])) set.grid = i;
    v = cJSON_GetObjectItemCaseSensitive(t, "count_in");
    if (cJSON_IsNumber(v) && v->valueint >= 0 && v->valueint <= COUNT_BARS) set.count_in = v->valueint;
    cJSON_Delete(root);
    apply();
}

static void save_settings(void)
{
    if (!set_dirty) return;
    cJSON *root = readJSONFileAsCJSON("/sdcard/CONFIG.JSN");
    cJSON *s = cJSON_GetObjectItemCaseSensitive(root, "settings");
    if (s)
    {
        cJSON *t = cJSON_CreateObject();
        cJSON_AddStringToObject(t, "name", set.name);
        cJSON_AddStringToObject(t, "source", deck_src_name(set.src));
        cJSON_AddBoolToObject(t, "add", set.add);
        cJSON_AddBoolToObject(t, "on_beat", set.start == START_BEAT);
        cJSON_AddBoolToObject(t, "on_trigger", set.start == START_TRIGGER);
        cJSON_AddBoolToObject(t, "buttons", set.buttons);
        cJSON_AddNumberToObject(t, "mix_to", set.mix_to);
        cJSON_AddNumberToObject(t, "loop_fade", fade_ms[set.fade]);
        cJSON_AddStringToObject(t, "grid", grid_names[set.grid]);
        cJSON_AddNumberToObject(t, "count_in", set.count_in);
        if (!cJSON_ReplaceItemInObjectCaseSensitive(s, "tape", t)) cJSON_AddItemToObject(s, "tape", t);
        if (writeJSONObject("/sdcard/CONFIG.JSN", root)) set_dirty = false;     // (else again the next time)
    }
    cJSON_Delete(root);
}

// ---- Tape

enum { IT_PLAY, IT_REC, IT_START, IT_MOVE, IT_TRACK, IT_LOOP, IT_EDIT, IT_UNDO, IT_SETUP };
static const char *const tape_items[] = {"Play", "Rec", "<<", "Go", "Trk", "Loop", "Edit", "Undo", "Set"};
static const int n_tape_items = sizeof(tape_items) / sizeof(tape_items[0]);
// (the parts last: one and two clicks back from off)
enum { LP_OFF, LP_ON, LP_SET, LP_TRIM, LP_ONSET, LP_IN, LP_OUT, LP_PREV, LP_NEXT, LP_COUNT };
static const char *const loop_choices[] = {"Loop: off", "Loop: on", "Loop: set start and end", "Loop: trim by 10 ms", "Loop: start at the sound", "Loop: in here", "Loop: out here",
                                           "Loop: previous part  (hold: done)", "Loop: next part  (hold: done)"};
// Set start and end, trim (the same in small steps): the loop as it is being set; the deck gets it at the last press
static enum { LE_NO, LE_START, LE_END } loop_edit;
static uint32_t edit_in, edit_out;
static bool edit_fine;
static bool onset_asked;                // Start at the sound: whether there was one
static bool part_asked;                 // Next, previous part: whether there is one
static int part_used;                   // LP_NEXT or LP_PREV: Loop begins there again
#define TRIM (TAPE_RATE / 100)
static int item, choosing, loop_choice;
// Trk: the tracks, then their mutes, then their levels. A level is turned after one more press
enum { TR_MUTE = DECK_TRACKS, TR_LEVEL = 2 * DECK_TRACKS, TR_COUNT = 3 * DECK_TRACKS };
static int track_choice;
// tracks 1+2 or 3+4 can be a stereo pair (Setup > Tracks): one track to choose, by its first
static bool paired(const deck_status_t *st, int k) { return st->stereo >> (k >> 1) & 1; }
static const char *track_name(const deck_status_t *st, int k)
{
    static const char *const one[] = {"1", "2", "3", "4"}, *const two[] = {"1+2", "3+4"};
    return paired(st, k) ? two[k >> 1] : one[k];
}
// from track k on by dir, over a pair's second one; n: all there is to choose, in fours
static int next_track(const deck_status_t *st, int k, int dir, int n)
{
    do k = (k + n + dir) % n; while ((k & 1) && paired(st, k % DECK_TRACKS));
    return k;
}
static bool level_edit, level_late;     // late: the deck was too busy to take the last one
static tape_track_t level_mix;
// Edit
enum { ED_LIFT, ED_LIFT_LOOP, ED_LIFT_ALL, ED_COPY, ED_COPY_LOOP, ED_COPY_ALL, ED_DROP, ED_SPLIT, ED_REDO, ED_COUNT };
static int edit_choice, edit_asked = -1;        // asked: what became of it is said until the next press
static bool undone;                     // Undo was the last press
static int64_t loud_at;                 // what Rec records was at full scale
#define LOUD_US 2000000
// Go: where to. A seek stops the sound for a moment, so while the tape plays there is one, when the turning has ended
static uint32_t go_to;
static bool go_waits;
static int64_t go_at;
#define GO_AFTER_US 250000

// the window shown: a whole number of beats, a page of the tape
#define WINDOW_BEATS 32
static uint32_t win_from, win_len;
static void window_of(uint32_t pos)
{
    win_len = (uint32_t)(WINDOW_BEATS * beat_len());
    win_from = pos / win_len * win_len;
}
static int col_of(uint32_t pos) { return (int)((uint64_t)(pos - win_from) * WAVE_COLS / win_len); }

// view: the place to be seen (the tape's, or the end of a loop being set)
static void draw_lanes(const deck_status_t *st, uint32_t view, bool all)
{
    EXT_RAM_BSS_ATTR static uint8_t clips[DECK_TRACKS][WAVE_COLS], levels[DECK_TRACKS][WAVE_COLS];
    static uint32_t drawn_from, drawn_len, drawn_in, drawn_out, drawn_levels;
    static int drawn_clips = -1, drawn_undo, rec_from = -1, rec_track, drawn_track;
    static bool drawn_loop, was_rec;
    uint8_t col[WAVE_COLS];
    const uint32_t before = win_from;
    window_of(view < TAPE_LEN ? view : TAPE_LEN - 1);
    const bool moved = all || win_from != drawn_from || win_len != drawn_len;
    const bool list = moved || st->clips != drawn_clips || st->undo != drawn_undo || st->levels != drawn_levels || (was_rec && !st->recording);
    if (list)
    {
        bool ok = true;
        for (int k = 0; k < DECK_TRACKS; k++) ok = deck_columns(k, win_from, win_from + win_len, clips[k], levels[k], WAVE_COLS) && ok;
        if (ok) drawn_clips = st->clips, drawn_undo = st->undo, drawn_levels = st->levels;     // (else at the next tick)
        else if (moved) memset(clips, 0, sizeof(clips)), memset(levels, 0, sizeof(levels));
    }
    const int play = st->pos >= win_from && st->pos - win_from < win_len ? col_of(st->pos) : -1;     // (-1: on another page)
    if (!st->recording || play < 0) rec_from = -1;
    else if (rec_from < 0 || win_from != before || play < rec_from) rec_from = !was_rec ? play : 0, rec_track = st->track;
    was_rec = st->recording;
    if (moved || st->loop != drawn_loop || st->loop_in != drawn_in || st->loop_out != drawn_out)
    {
        // the ruler: beats, bars, and the loop
        memset(col, TAPE_K_NONE, sizeof(col));
        if (st->loop && st->loop_out > win_from && st->loop_in < win_from + win_len)
        {
            const int a = st->loop_in > win_from ? col_of(st->loop_in) : 0, b = st->loop_out < win_from + win_len ? col_of(st->loop_out) : WAVE_COLS;
            memset(col + a, TAPE_K_LOOP, b - a);
        }
        for (int b = 0; b < WINDOW_BEATS; b++) col[b * WAVE_COLS / WINDOW_BEATS] = b % 4 ? TAPE_K_BEAT : TAPE_K_BAR;
        menuTFTTapeLane(0, col, NULL, moved);
        drawn_loop = st->loop;
        drawn_in = st->loop_in;
        drawn_out = st->loop_out;
    }
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        memcpy(col, clips[k], sizeof(col));     // 0 none, 1 a clip, 2 its start: TAPE_K_*
        if (rec_from >= 0 && (rec_track == k || (rec_track + 1 == k && paired(st, rec_track) && !(rec_track & 1))))
            for (int x = rec_from; x <= play && x < WAVE_COLS; x++) col[x] = TAPE_K_REC;
        if (st->mix[k].mute)
            for (int x = 0; x < WAVE_COLS; x++) if (col[x] == TAPE_K_CLIP) col[x] = TAPE_K_MUTE;
        if (play >= 0 && play < WAVE_COLS) col[play] = TAPE_K_PLAY;
        menuTFTTapeLane(1 + k, col, levels[k], moved);
    }
    const int track = choosing && item == IT_TRACK ? track_choice % DECK_TRACKS : st->track;        // (the one that is being looked at)
    const int marks = (paired(st, track) ? 3 : 1) << track;
    if (moved || marks != drawn_track) menuTFTTapeTarget(marks);
    drawn_track = marks;
    drawn_from = win_from;
    drawn_len = win_len;
}

static void bar_text(char *t, size_t n, uint32_t pos)
{
    const int q = (int)(pos / beat_len() * 4.0f + 0.04f), b = q / 4;
    if (set.grid > GRID_BEAT) snprintf(t, n, "%u.%u.%u", (unsigned)(b / 4 + 1) % 10000, (unsigned)b % 4 + 1, (unsigned)q % 4 + 1);
    else snprintf(t, n, "%d.%d", b / 4 + 1, (int)((unsigned)b % 4) + 1);
}

// "4 bars", "3 beats", or in seconds
static void len_text(char *t, size_t n, uint32_t len)
{
    const float beats = len / beat_len();
    const int b = (int)(beats + 0.5f), whole = b % 4 == 0, k = whole ? b / 4 : b;
    const unsigned q = (unsigned)(beats * 4.0f + 0.5f);
    static const char *const part[] = {"", "25", "5", "75"};
    if (q % 4 && beats - q * 0.25f < 0.02f && q * 0.25f - beats < 0.02f) snprintf(t, n, "%u.%s beats", q / 4 % 1000, part[q % 4]);
    else if (b == 0 || beats - b > 0.02f || b - beats > 0.02f) snprintf(t, n, "%.1f s", (double)len / TAPE_RATE);
    else snprintf(t, n, "%d %s%s", k, whole ? "bar" : "beat", k == 1 ? "" : "s");
}

static void track_text(char *t, size_t n, const deck_status_t *st)
{
    const int k = track_choice % DECK_TRACKS, level = (int)((level_edit ? level_mix.level : st->mix[k].level) * 100.0f + 0.5f);
    if (track_choice < TR_MUTE) snprintf(t, n, "Track %s: %d %%%s", track_name(st, k), level, st->mix[k].mute ? ", muted" : "");
    else if (track_choice < TR_LEVEL) snprintf(t, n, "Mute %s: %s   (hold: done)", track_name(st, k), st->mix[k].mute ? "on" : "off");
    else snprintf(t, n, "Level %s: %d %%   (%s)", track_name(st, k), level, level_edit ? "turn, press" : "hold: done");
}

static bool edit_needs_loop(void) { return edit_choice == ED_LIFT_LOOP || edit_choice == ED_LIFT_ALL || edit_choice == ED_COPY_LOOP || edit_choice == ED_COPY_ALL; }

static void edit_text(char *t, size_t n, const deck_status_t *st)
{
    char len[16];
    const char *const k = track_name(st, st->track);
    const char *const what = edit_choice < ED_COPY ? "Lift" : "Copy";
    len_text(len, sizeof(len), st->held);
    if (edit_needs_loop() && !st->loop) snprintf(t, n, "%s the loop: none is set", what);
    else switch (edit_choice)
    {
        case ED_LIFT: case ED_COPY: snprintf(t, n, "%s the take here, track %s", what, k); break;
        case ED_LIFT_LOOP: case ED_COPY_LOOP: snprintf(t, n, "%s the loop, track %s", what, k); break;
        case ED_LIFT_ALL: case ED_COPY_ALL: snprintf(t, n, "%s the loop, all tracks", what); break;
        case ED_DROP:
            if (!st->held) snprintf(t, n, "Drop: nothing lifted yet");
            else if (st->held_all) snprintf(t, n, "Drop %s here, all tracks", len);
            else snprintf(t, n, "Drop %s here, track %s", len, k);
            break;
        case ED_SPLIT: snprintf(t, n, "Split the take here, track %s", k); break;
        default: snprintf(t, n, "Redo: %d step%s", st->redo, st->redo == 1 ? "" : "s"); break;
    }
}

// what became of an edit; false: nothing to say
static bool edit_said(char *t, size_t n, const deck_status_t *st)
{
    char len[16];
    if (edit_asked < 0 || st->busy || (st->err != TAPE_OK && st->err != TAPE_NOTHING)) return false;
    len_text(len, sizeof(len), st->held);
    if (st->err == TAPE_NOTHING) snprintf(t, n, "%s", edit_asked == ED_DROP ? "Nothing to drop" : edit_asked == ED_SPLIT ? "No take to split here" : "Nothing there");
    else if (edit_asked < ED_DROP) snprintf(t, n, "%s %s: Drop puts it down", edit_asked < ED_COPY ? "Lifted" : "Copied", len);
    else snprintf(t, n, "%s", edit_asked == ED_DROP ? "Dropped" : "Split");
    return true;
}

static void draw_text(const deck_status_t *st, bool all)
{
    EXT_RAM_BSS_ATTR static char shown[3][112];
    char t[3][112], in[16], out[16], at[16];
    int clock;
    const float bpm = audioTempo(&clock);
    bool alert = false;
    if (all) memset(shown, 0, sizeof(shown));
    if (!st->open)
    {
        snprintf(t[0], sizeof(t[0]), "%s", st->busy ? "Opening the tape..." : "No tape: press Play");
        t[1][0] = t[2][0] = '\0';
        if (!st->busy && st->err != TAPE_OK) snprintf(t[2], sizeof(t[2]), "%s: %s", set.name, deck_err_name(st->err)), alert = true;
    }
    else
    {
        const unsigned s = st->pos / TAPE_RATE;
        bar_text(at, sizeof(at), st->pos);
        snprintf(t[0], sizeof(t[0]), "%s  %u:%02u.%u  %s  %.0f BPM", st->name, s / 60, s % 60,
                 (unsigned)(st->pos % TAPE_RATE * 10 / TAPE_RATE), at, (double)bpm);
        bar_text(in, sizeof(in), st->loop_in);
        bar_text(out, sizeof(out), st->loop_out);
        if (loop_edit)
        {
            const uint32_t p = loop_edit == LE_START ? st->loop_in : st->loop_out, len = st->loop_out - st->loop_in;
            char l[16];
            len_text(l, sizeof(l), len);
            if (edit_fine) snprintf(t[1], sizeof(t[1]), "Loop %s: %u:%05.2f   %.2f s", loop_edit == LE_START ? "start" : "end",
                                    (unsigned)(p / TAPE_RATE / 60), (double)(p % (60 * TAPE_RATE)) / TAPE_RATE, (double)len / TAPE_RATE);
            else snprintf(t[1], sizeof(t[1]), "Loop %s: %s   %s", loop_edit == LE_START ? "start" : "end", loop_edit == LE_START ? in : out, l);
        }
        else if (choosing && item == IT_LOOP) snprintf(t[1], sizeof(t[1]), "%s", loop_choices[loop_choice]);
        else if (choosing && item == IT_MOVE) snprintf(t[1], sizeof(t[1]), "Go: turn to move, hold to stop");
        else if (choosing && item == IT_TRACK) track_text(t[1], sizeof(t[1]), st);
        else if (choosing && item == IT_EDIT) edit_text(t[1], sizeof(t[1]), st);
        else snprintf(t[1], sizeof(t[1]), "Track %s: %s%s   Loop %s%s%s", track_name(st, st->track), src_labels[st->src], st->add ? ", add" : "",
                      st->loop ? in : "off", st->loop ? " to " : "", st->loop ? out : "");
        if (st->mixdown >= 0) snprintf(t[2], sizeof(t[2]), "Mixing down: %d %%", st->mixdown);
        else if (st->copying >= 0) snprintf(t[2], sizeof(t[2]), "Copying the tape: %d %%", st->copying);
        else if (st->recording && loud_at && esp_timer_get_time() - loud_at < LOUD_US) snprintf(t[2], sizeof(t[2]), "Recording: too loud"), alert = true;
        else if (st->recording) snprintf(t[2], sizeof(t[2]), "Recording, %u min left", (unsigned)(st->pool_left / TAPE_RATE / 60));
        else if (st->counting && st->count) snprintf(t[2], sizeof(t[2]), "Count-in: %d", (st->count - 1) % 4 + 1);
        else if (st->counting) snprintf(t[2], sizeof(t[2]), "Count-in");
        else if (st->part_waits && st->playing) snprintf(t[2], sizeof(t[2]), "Next: %s to %s, when the loop is over", in, out);
        else if (part_asked && !st->busy && st->err == TAPE_NOTHING) snprintf(t[2], sizeof(t[2]), "%s", st->loop ? "The tape has no such part" : "Set a loop first");
        else if (st->for_trigger && (st->waiting || st->playing)) snprintf(t[2], sizeof(t[2]), "Rec waits for a trigger");
        else if (st->waiting) snprintf(t[2], sizeof(t[2]), "Waiting for the beat");
        else if (onset_asked && !st->busy && st->err == TAPE_NOTHING) snprintf(t[2], sizeof(t[2]), "No sound in the loop");
        else if (edit_said(t[2], sizeof(t[2]), st)) ;
        else if (st->err != TAPE_OK && st->err != TAPE_NOTHING) snprintf(t[2], sizeof(t[2]), "%s", deck_err_name(st->err)), alert = true;
        else if (st->cut_short) snprintf(t[2], sizeof(t[2]), "The card was too slow: a take was cut short"), alert = true;
        else if (st->dry) snprintf(t[2], sizeof(t[2]), "The card was too slow: gaps"), alert = true;
        else if (st->playing) snprintf(t[2], sizeof(t[2]), "Playing");
        else if (st->mixed[0]) snprintf(t[2], sizeof(t[2]), "Mixed down to %s%s", st->mixed, st->mixed_cut ? ": too loud" : ""), alert = st->mixed_cut;
        else if (st->mixed_track) snprintf(t[2], sizeof(t[2]), "Mixed onto track %s%s", track_name(st, st->mixed_track - 1), st->mixed_cut ? ": too loud" : ""), alert = st->mixed_cut;
        else snprintf(t[2], sizeof(t[2]), "Undo %d, redo %d, %u min left", st->undo, st->redo, (unsigned)(st->pool_left / TAPE_RATE / 60));
    }
    static const uint8_t rows[] = {ROW_POS, ROW_TARGET, ROW_STATUS};
    for (int i = 0; i < 3; i++)
    {
        if (!all && !strcmp(t[i], shown[i])) continue;
        strcpy(shown[i], t[i]);
        menuTFTPrintLine(rows[i], t[i], i == 2 && alert);
    }
}

static void draw_items(void) { menuTFTSelectMenuItemH(&item, choosing, tape_items, &n_tape_items); }

static void draw(bool all)
{
    static bool was_open;
    deck_status_t st;
    deck_status(&st);
    // (what the last tape was; the one opened is remembered)
    if (st.open && strcmp(st.name, set.name))
    {
        strcpy(set.name, st.name);
        set_dirty = true;
    }
    if (st.open != was_open) all = true;
    was_open = st.open;
    if (all)
    {
        menuTFTPrintMenuH(tape_items, &n_tape_items);
        draw_items();
        if (st.open) menuTFTTapeMeter(0.0f, true);
    }
    if (go_waits) st.pos = go_to;
    uint32_t view = st.pos;
    if (loop_edit)
    {
        st.loop = true;
        st.loop_in = edit_in;
        st.loop_out = edit_out;
        view = loop_edit == LE_START ? edit_in : edit_out - 1;
    }
    draw_text(&st, all);
    if (st.open) draw_lanes(&st, view, all);
}

static void go_on(const deck_status_t *st, bool now)
{
    if (!go_waits || !st->open || st->busy || (st->playing && !now && esp_timer_get_time() - go_at < GO_AFTER_US)) return;
    go_waits = !deck_seek(go_to);
}

// a step of the grid on from pos, or back; turned fast (n: 4 beats and more) by bars
static uint32_t by_grid(uint32_t pos, int dir, int n)
{
    const float b = grid_len();
    const int now = (int)(pos / b + 0.5f), bar = (int)(4.0f / grid_beats[set.grid]);      // (steps)
    int to = now + dir * (n > 1 ? n * bar / 4 : 1);
    if (n > 1) to = dir > 0 ? to / bar * bar : (to + bar - 1) / bar * bar;                // (on the bars)
    if (to == now) to += dir;
    const float p = to * b + 0.5f;
    return p < 0.0f ? 0 : p > TAPE_LEN ? TAPE_LEN : (uint32_t)p;
}

// by 10 ms, turned fast by 40 and more
static uint32_t by_trim(uint32_t pos, int dir, int n)
{
    const int64_t p = (int64_t)pos + dir * n * TRIM;
    return p < 0 ? 0 : p > TAPE_LEN ? TAPE_LEN : (uint32_t)p;
}

// the start takes the end along; then the end alone, by beats from the start (which can lie off the beat)
static void loop_turn(int dir)
{
    const int n = encoderSteps(SID_TAPE_MOVE);
    if (loop_edit == LE_START)
    {
        const uint32_t len = edit_out - edit_in, to = edit_fine ? by_trim(edit_in, dir, n) : by_grid(edit_in, dir, n);
        edit_in = to + len <= TAPE_LEN ? to : TAPE_LEN - len;
        edit_out = edit_in + len;
    }
    else
    {
        uint32_t to = edit_fine ? by_trim(edit_out, dir, n) : edit_in + by_grid(edit_out - edit_in, dir, n);
        if (to > TAPE_LEN) to = TAPE_LEN;
        if (to >= edit_in + DECK_LOOP_MIN) edit_out = to;
    }
}

static void loop_apply(const deck_status_t *st)
{
    uint32_t in = st->loop_in, out = st->loop_out;
    const uint32_t here = to_grid(st->pos), bar4 = (uint32_t)(16 * beat_len());
    const bool set_it = loop_choice == LP_SET || loop_choice == LP_TRIM || loop_choice == LP_ONSET;
    const bool far = set_it && !st->loop && (st->pos < in || st->pos > out);
    if (out <= in || far)               // never set, or left behind: four bars from here
    {
        // (the tape stands on a multiple of 32 samples, so just before a beat)
        in = (uint32_t)((int)(st->pos / beat_len() + 0.1f) / 4 * 4 * beat_len() + 0.5f);
        if (in + bar4 > TAPE_LEN) in = TAPE_LEN - bar4;
        out = in + bar4 < TAPE_LEN ? in + bar4 : TAPE_LEN;
    }
    part_used = 0;
    if (loop_choice == LP_ONSET)
    {
        onset_asked = deck_loop_onset(in, out);
        return;
    }
    if (set_it)
    {
        edit_fine = loop_choice == LP_TRIM;
        edit_in = in;
        edit_out = out;
        loop_edit = LE_START;
        return;
    }
    if (loop_choice == LP_IN)
    {
        in = here;
        if (out <= in) out = in + bar4;
    }
    else if (loop_choice == LP_OUT)
    {
        out = here;
        if (out <= in) in = out > bar4 ? out - bar4 : 0;
    }
    deck_loop(loop_choice != LP_OFF, in, out);
}

static void set_level(int k)
{
    level_late = !deck_mixer(k, level_mix.level, level_mix.pan, level_mix.mute);
}

static void track_press(const deck_status_t *st)
{
    const int k = track_choice % DECK_TRACKS;
    const tape_track_t *m = &st->mix[k];
    if (level_edit) level_edit = false;
    else if (track_choice >= TR_LEVEL) level_edit = true, level_mix = *m;
    else if (track_choice >= TR_MUTE) deck_mixer(k, m->level, m->pan, !m->mute);
    else if (!st->recording)
    {
        set.track = k;
        deck_target(set.track, set.src);
        choosing = 0;
    }
}

// (while the tape plays, Drop goes to the nearest beat). false: there is no loop
static bool edit_apply(const deck_status_t *st)
{
    static const struct { deck_edit_t what; deck_part_t part; } edits[] = {
        [ED_LIFT] = {DECK_LIFT, DECK_TAKE}, [ED_LIFT_LOOP] = {DECK_LIFT, DECK_LOOP}, [ED_LIFT_ALL] = {DECK_LIFT, DECK_LOOP_ALL},
        [ED_COPY] = {DECK_COPY, DECK_TAKE}, [ED_COPY_LOOP] = {DECK_COPY, DECK_LOOP}, [ED_COPY_ALL] = {DECK_COPY, DECK_LOOP_ALL},
        [ED_DROP] = {DECK_DROP, DECK_TAKE}, [ED_SPLIT] = {DECK_SPLIT, DECK_TAKE}};
    if (edit_needs_loop() && !st->loop) return false;
    if (edit_choice == ED_REDO)
    {
        deck_redo();
        return true;
    }
    const uint32_t at = edit_choice == ED_DROP && st->playing ? to_grid(st->pos) : st->pos;
    if (deck_edit(edits[edit_choice].what, edits[edit_choice].part, st->track, at)) edit_asked = edit_choice;
    return true;
}

static int press(void)
{
    deck_status_t st;
    deck_status(&st);
    const bool after_undo = undone;
    onset_asked = part_asked = undone = false;
    edit_asked = -1;
    if (item == IT_SETUP) return M_TAPE_SETUP;
    if (!st.open) return st.busy ? 0 : M_TAPE_LIST;
    switch (item)
    {
        case IT_PLAY:
            if (!st.playing && !st.waiting && st.pos >= TAPE_LEN) deck_seek(0);
            deck_play(!st.playing && !st.waiting);
            break;
        case IT_REC:
            if (st.recording || st.armed) deck_record(false);
            else
            {
                deck_record(true);
                deck_play(true);
            }
            break;
        case IT_START:
            deck_seek(st.loop && st.pos > st.loop_in ? st.loop_in : 0);
            break;
        case IT_MOVE:
            go_on(&st, true);
            choosing = !choosing;
            draw_items();
            break;
        case IT_TRACK:
            if (!choosing)
            {
                track_choice = st.recording ? TR_MUTE + st.track : st.track;        // (the track of a take cannot change)
                level_edit = false;
                choosing = 1;
            }
            else track_press(&st);
            draw_items();
            break;
        case IT_LOOP:
            if (loop_edit == LE_START)
            {
                loop_edit = LE_END;
                break;
            }
            if (loop_edit == LE_END)
            {
                deck_loop(true, edit_in, edit_out);
                loop_edit = LE_NO;
            }
            else if (choosing && loop_choice >= LP_PREV)        // (it stays there, for the next change)
            {
                part_asked = !st.loop || deck_part(loop_choice == LP_NEXT ? 1 : -1);
                part_used = loop_choice;
                break;
            }
            else if (choosing)
            {
                loop_apply(&st);
                if (loop_edit) break;
            }
            else loop_choice = !st.loop ? LP_ON : part_used ? part_used : LP_OFF;
            choosing = !choosing;
            draw_items();
            break;
        case IT_EDIT:
            if (!choosing)
            {
                if (st.recording) break;
                edit_choice = after_undo && st.redo ? ED_REDO : st.held ? ED_DROP : ED_LIFT;
            }
            else if (!edit_apply(&st)) break;
            choosing = !choosing;
            draw_items();
            break;
        case IT_UNDO:
            deck_undo();
            undone = true;
            break;
    }
    return 0;
}

static void turn(int dir)
{
    if (loop_edit) loop_turn(dir);
    else if (choosing && item == IT_LOOP) loop_choice = (loop_choice + LP_COUNT + dir) % LP_COUNT;
    else if (choosing && item == IT_EDIT) edit_choice = (edit_choice + ED_COUNT + dir) % ED_COUNT;
    else if (choosing && item == IT_TRACK)
    {
        if (level_edit)
        {
            const int v = (int)(level_mix.level * 100.0f + 0.5f) + dir * encoderSteps(SID_TAPE_LEVEL);
            level_mix.level = (v < 0 ? 0 : v > 100 ? 100 : v) * 0.01f;
            set_level(track_choice % DECK_TRACKS);
        }
        else
        {
            deck_status_t st;
            deck_status(&st);
            track_choice = next_track(&st, track_choice, dir, TR_COUNT);
        }
    }
    else if (choosing)                  // Move: by beats, turned fast by bars
    {
        deck_status_t st;
        deck_status(&st);
        if (!st.open) return;
        go_to = by_grid(go_waits ? go_to : st.pos, dir, encoderSteps(SID_TAPE_MOVE));
        go_waits = true;
        go_at = esp_timer_get_time();
        go_on(&st, false);
    }
    else
    {
        item = (item + n_tape_items + dir) % n_tape_items;
        draw_items();
    }
}

int menuTape(int it_id, int event, void *event_data)
{
    int to = 0;
    switch (event)
    {
        case EV_ENTERED_MENU:
            choosing = 0;
            loop_edit = LE_NO;
            go_waits = level_edit = level_late = undone = false;
            edit_asked = -1;
            loud_at = 0;
            if (!opened)                // the tape there was, the first time
            {
                opened = true;
                deck_status_t st;
                deck_status(&st);
                if (!st.open && set.name[0]) deck_open(set.name, false);
                apply();
            }
            draw(true);
            break;
        case EV_FWD:
        case EV_BWD:
            turn(event == EV_FWD ? 1 : -1);
            draw(false);
            break;
        case EV_SHORT_PRESS:
            to = press();
            if (!to) draw(false);
            break;
        case EV_TIMER_REPEATING_FAST:
        {
            deck_status_t st;
            deck_status(&st);
            go_on(&st, false);
            if (level_late && !st.busy) set_level(track_choice % DECK_TRACKS);
            const float peak = st.open ? deck_level() : 0.0f;
            if (peak >= 0.999f) loud_at = esp_timer_get_time();
            draw(false);
            if (st.open) menuTFTTapeMeter(peak, false);
            break;
        }
        case EV_LONG_PRESS:
            if (loop_edit)              // the loop stays as it was
            {
                loop_edit = LE_NO;
                choosing = 0;
                draw_items();
                draw(false);
                break;
            }
            if (choosing && item == IT_MOVE)    // Go: the tape stops where it is
            {
                deck_play(false);
                go_waits = false;
                choosing = 0;
                draw_items();
                draw(false);
                break;
            }
            if (choosing)               // left, nothing done
            {
                choosing = level_edit = false;
                draw_items();
                draw(false);
                break;
            }
            save_settings();
            to = M_MAIN;
            break;
        default:
            break;
    }
    if (to) menuTFTFlushMenuDataRect();
    return to;
}

// ---- Setup

enum { ST_SOURCE, ST_RECORD, ST_MIXER, ST_BUTTONS, ST_START, ST_COUNT_IN, ST_FADE, ST_GRID, ST_MIXDOWN, ST_MIXTO, ST_TRACKS, ST_TAPES };
static const char *const setup_items[] = {"Source", "Record", "Mixer", "Buttons", "Start", "Count-in", "Loop fade", "Grid",
                                          "Mix down", "Mix down to", "Tracks", "Tapes"};
static const char *const pair_labels[] = {"4 mono", "1+2 stereo", "3+4 stereo", "Both stereo"};
static int pairs;                       // Tracks: turned to; it is done when the row is released (the tape stops for it)
static bool pairs_turned, pairs_asked;
static const int n_setup_items = sizeof(setup_items) / sizeof(setup_items[0]);
static bool mix_asked;                  // Mix down was pressed

static void setup_value(int row, bool all)
{
    EXT_RAM_BSS_ATTR static char shown[sizeof(setup_items) / sizeof(setup_items[0])][40];
    char t[40];
    deck_status_t st;
    deck_status(&st);
    switch (row)
    {
        case ST_SOURCE: snprintf(t, sizeof(t), "%s", src_labels[set.src]); break;
        case ST_RECORD: snprintf(t, sizeof(t), "%s", set.add ? "Add" : "Replace"); break;
        case ST_MIXER: strcpy(t, st.open ? ">" : "-"); break;
        case ST_BUTTONS: snprintf(t, sizeof(t), "%s", set.buttons ? "Tape" : "Voices"); break;
        case ST_START: snprintf(t, sizeof(t), "%s", set.start == START_NOW ? "At once" : set.start == START_BEAT ? "On the beat" : "Rec: on a trigger"); break;
        case ST_FADE:
            if (set.fade) snprintf(t, sizeof(t), "%d ms", fade_ms[set.fade]);
            else strcpy(t, "Off");
            break;
        case ST_COUNT_IN:
            if (set.count_in) snprintf(t, sizeof(t), "%d bar%s", set.count_in, set.count_in == 1 ? "" : "s");
            else strcpy(t, "Off");
            break;
        case ST_GRID: snprintf(t, sizeof(t), "%s", grid_labels[set.grid]); break;
        case ST_MIXDOWN:
            if (st.mixdown >= 0) snprintf(t, sizeof(t), "%d %%, press: stop", st.mixdown);
            else if (st.busy) snprintf(t, sizeof(t), "Wait...");
            else if (st.mixed[0]) snprintf(t, sizeof(t), "%s%s", st.mixed, st.mixed_cut ? ": too loud" : "");
            else if (st.mixed_track)
                snprintf(t, sizeof(t), "Track %s%s", track_name(&st, st.mixed_track - 1), st.mixed_cut ? ": too loud" : st.mix[st.mixed_track - 1].mute ? ": muted" : ": done");
            else if (mix_asked && st.err != TAPE_OK) snprintf(t, sizeof(t), "%s", st.err == TAPE_NOTHING ? "Nothing mixed" : deck_err_name(st.err));
            else snprintf(t, sizeof(t), "%s", !st.open ? "-" : st.loop ? "Press: the loop" : "Press: all");
            break;
        case ST_MIXTO:
            if (set.mix_to == 0) strcpy(t, "Nothing");
            else if (set.mix_to < MIX_TRACK) snprintf(t, sizeof(t), "Voice %d", set.mix_to);
            else snprintf(t, sizeof(t), "Track %s", track_name(&st, set.mix_to - MIX_TRACK));
            break;
        case ST_TRACKS:
            if (!st.open) strcpy(t, "-");
            else if (pairs_asked && !pairs_turned && st.err == TAPE_MEMORY) strcpy(t, deck_err_name(st.err));
            else strcpy(t, pair_labels[pairs_turned ? pairs : st.stereo]);
            break;
        default: snprintf(t, sizeof(t), "%s", st.open ? st.name : "Press: open"); break;
    }
    if (!all && !strcmp(t, shown[row])) return;
    strcpy(shown[row], t);
    menuTFTPrintSettingValue(setup_items, &n_setup_items, setup_items[row], t);
}

static void setup_change(int row, int dir)
{
    deck_status_t st;
    deck_status(&st);
    switch (row)
    {
        case ST_SOURCE: set.src = (deck_src_t)((set.src + DECK_SRC_COUNT + dir) % DECK_SRC_COUNT); break;
        case ST_RECORD: set.add = !set.add; break;
        case ST_BUTTONS: set.buttons = !set.buttons; break;
        case ST_START: set.start = (set.start + START_COUNT + dir) % START_COUNT; break;
        case ST_FADE: set.fade = set.fade + dir < 0 ? 0 : set.fade + dir >= FADES ? FADES - 1 : set.fade + dir; break;
        case ST_COUNT_IN: set.count_in = (set.count_in + COUNT_BARS + 1 + dir) % (COUNT_BARS + 1); break;
        case ST_GRID: set.grid = set.grid + dir < 0 ? 0 : set.grid + dir >= GRID_COUNT ? GRID_COUNT - 1 : set.grid + dir; break;
        case ST_MIXTO:
            do set.mix_to = (set.mix_to + MIX_TRACK + DECK_TRACKS + dir) % (MIX_TRACK + DECK_TRACKS);
            while (set.mix_to > MIX_TRACK && (set.mix_to - MIX_TRACK) & 1 && paired(&st, set.mix_to - MIX_TRACK));
            break;
        case ST_TRACKS:
            if (!st.open) return;
            if (!pairs_turned) pairs = st.stereo;
            pairs = pairs + dir < 0 ? 0 : pairs + dir > 3 ? 3 : pairs + dir;
            pairs_turned = true;
            setup_value(row, true);
            return;
        default: return;
    }
    set_dirty = true;
    apply();
    setup_value(row, true);
}

static void set_pairs(void)             // Tracks is released
{
    if (!pairs_turned) return;
    pairs_asked = deck_stereo(pairs);
    pairs_turned = false;
}

int menuTapeSetup(int it_id, int event, void *event_data)
{
    static int pos, selected;
    switch (event)
    {
        case EV_ENTERED_MENU:
        {
            deck_status_t st;
            deck_status(&st);
            selected = 0;
            mix_asked = pairs_turned = pairs_asked = false;
            menuTFTPrintMenu(setup_items, &n_setup_items);
            menuTFTSelectMenuItem(&pos, selected, setup_items, &n_setup_items);
            for (int i = 0; i < n_setup_items; i++) setup_value(i, true);
            break;
        }
        case EV_FWD:
        case EV_BWD:
            if (selected) setup_change(pos, event == EV_FWD ? 1 : -1);
            else
            {
                pos = (pos + n_setup_items + (event == EV_FWD ? 1 : -1)) % n_setup_items;
                menuTFTSelectMenuItem(&pos, selected, setup_items, &n_setup_items);
            }
            break;
        case EV_SHORT_PRESS:
            if (pos == ST_TAPES)
            {
                menuTFTFlushMenuDataRect();
                return M_TAPE_LIST;
            }
            if (pos == ST_MIXER)
            {
                deck_status_t st;
                deck_status(&st);
                if (!st.open) break;
                menuTFTFlushMenuDataRect();
                return M_TAPE_MIXER;
            }
            if (pos == ST_MIXDOWN)
            {
                mix_asked = deck_mixdown(set.mix_to >= MIX_TRACK ? set.mix_to - MIX_TRACK : -1);
                setup_value(pos, false);
                break;
            }
            selected = !selected;
            menuTFTSelectMenuItem(&pos, selected, setup_items, &n_setup_items);
            if (!selected) set_pairs();
            break;
        case EV_TIMER_REPEATING_FAST:
        {
            setup_value(ST_MIXDOWN, false);
            setup_value(ST_TAPES, false);
            setup_value(ST_TRACKS, false);
            break;
        }
        case EV_LONG_PRESS:
            if (selected) set_pairs();
            save_settings();
            menuTFTFlushMenuDataRect();
            return M_TAPE;
        default:
            break;
    }
    return 0;
}

// ---- Setup > Mixer: a track's or a stereo pair's level, pan and sends

enum { MX_TRACK, MX_LEVEL, MX_PAN, MX_DELAY, MX_REVERB, MX_CHORUS };
static const char *const mixer_items[] = {"Track", "Level", "Pan", "Delay Send", "Reverb Send", "Chorus Send"};
static const int n_mixer_items = sizeof(mixer_items) / sizeof(mixer_items[0]);
static tape_track_t mix[DECK_TRACKS];
static bool mix_late[DECK_TRACKS], sends_late[DECK_TRACKS];     // turned fast, the deck was too busy to take the last one
static int mixed;                       // the track they are of

static void mixer_value(int row, bool all)
{
    EXT_RAM_BSS_ATTR static char shown[sizeof(mixer_items) / sizeof(mixer_items[0])][40];
    char t[40];
    deck_status_t st;
    deck_status(&st);
    const tape_track_t *m = &mix[mixed];
    switch (row)
    {
        case MX_TRACK: strcpy(t, st.open ? track_name(&st, mixed) : "-"); break;
        case MX_LEVEL:
            if (!st.open) strcpy(t, "-");
            else if (m->mute) strcpy(t, "Mute");
            else snprintf(t, sizeof(t), "%d %%", (int)(m->level * 100.0f + 0.5f));
            break;
        case MX_PAN:
        {
            const int p = (int)(m->pan * 100.0f + (m->pan < 0 ? -0.5f : 0.5f));
            if (!st.open) strcpy(t, "-");
            else if (p == 0) strcpy(t, "Centre");
            else snprintf(t, sizeof(t), "%s %d", p < 0 ? "Left" : "Right", abs(p));
            break;
        }
        default:
        {
            const int j = row - MX_DELAY, v = (int)(m->send[j] * 100.0f + 0.5f);
            const effect_data_t *fx = menuEffectSettings();
            const bool on = j == TAPE_SEND_DELAY ? fx->delay.is_active : j == TAPE_SEND_REVERB ? fx->reverb.is_active : fx->chorus.is_active;
            if (!st.open) strcpy(t, "-");
            else snprintf(t, sizeof(t), "%d %%%s", v, v == 0 || on ? "" : j == TAPE_SEND_DELAY ? " (Delay is off)" : j == TAPE_SEND_REVERB ? " (Reverb is off)" : " (Chorus is off)");
            break;
        }
    }
    if (!all && !strcmp(t, shown[row])) return;
    strcpy(shown[row], t);
    menuTFTPrintSettingValue(mixer_items, &n_mixer_items, mixer_items[row], t);
}

static void mixer_change(int row, int dir)
{
    deck_status_t st;
    deck_status(&st);
    if (!st.open) return;
    tape_track_t *m = &mix[mixed];
    switch (row)
    {
        case MX_TRACK:
            mixed = next_track(&st, mixed, dir, DECK_TRACKS);
            for (int i = 0; i < n_mixer_items; i++) mixer_value(i, i == MX_TRACK);
            return;
        case MX_LEVEL:
        {
            // below 0: mute, with the level kept
            const int v = (int)(m->level * 100.0f + 0.5f) + dir * encoderSteps(SID_TAPE_LEVEL);
            if (m->mute) m->mute = dir < 0;
            else if (m->level == 0.0f && dir < 0) m->mute = true;
            else m->level = (v < 0 ? 0 : v > 100 ? 100 : v) * 0.01f;
            break;
        }
        case MX_PAN:
        {
            const int v = (int)(m->pan * 100.0f + (m->pan < 0 ? -0.5f : 0.5f)) + dir * encoderSteps(SID_TAPE_PAN);
            m->pan = (v < -100 ? -100 : v > 100 ? 100 : v) * 0.01f;
            break;
        }
        default:
        {
            float *const s = &m->send[row - MX_DELAY];
            const int v = (int)(*s * 100.0f + 0.5f) + dir * encoderSteps(SID_TAPE_LEVEL);
            *s = (v < 0 ? 0 : v > 100 ? 100 : v) * 0.01f;
            break;
        }
    }
    if (row >= MX_DELAY) sends_late[mixed] = !deck_sends(mixed, m->send);
    else mix_late[mixed] = !deck_mixer(mixed, m->level, m->pan, m->mute);
    mixer_value(row, true);
}

int menuTapeMixer(int it_id, int event, void *event_data)
{
    static int pos, selected;
    switch (event)
    {
        case EV_ENTERED_MENU:
        {
            deck_status_t st;
            deck_status(&st);
            memcpy(mix, st.mix, sizeof(mix));
            memset(mix_late, 0, sizeof(mix_late));
            memset(sends_late, 0, sizeof(sends_late));
            mixed = st.track;
            selected = 0;
            menuTFTPrintMenu(mixer_items, &n_mixer_items);
            menuTFTSelectMenuItem(&pos, selected, mixer_items, &n_mixer_items);
            for (int i = 0; i < n_mixer_items; i++) mixer_value(i, true);
            break;
        }
        case EV_FWD:
        case EV_BWD:
            if (selected) mixer_change(pos, event == EV_FWD ? 1 : -1);
            else
            {
                pos = (pos + n_mixer_items + (event == EV_FWD ? 1 : -1)) % n_mixer_items;
                menuTFTSelectMenuItem(&pos, selected, mixer_items, &n_mixer_items);
            }
            break;
        case EV_SHORT_PRESS:
            selected = !selected;
            menuTFTSelectMenuItem(&pos, selected, mixer_items, &n_mixer_items);
            break;
        case EV_TIMER_REPEATING_FAST:
        {
            deck_status_t st;
            deck_status(&st);
            for (int k = 0; k < DECK_TRACKS && st.open && !st.busy; k++)
            {
                const bool late = mix_late[k] || sends_late[k];
                if (mix_late[k]) mix_late[k] = !deck_mixer(k, mix[k].level, mix[k].pan, mix[k].mute);
                if (sends_late[k]) sends_late[k] = !deck_sends(k, mix[k].send);
                if (!late) mix[k] = st.mix[k];
            }
            for (int i = 0; i < n_mixer_items; i++) mixer_value(i, false);
            break;
        }
        case EV_LONG_PRESS:
            if (selected)               // one step back: the value first
            {
                selected = 0;
                menuTFTSelectMenuItem(&pos, selected, mixer_items, &n_mixer_items);
                break;
            }
            menuTFTFlushMenuDataRect();
            return M_TAPE_SETUP;
        default:
            break;
    }
    return 0;
}

// ---- the tapes: New, Copy, Rename, Close, Delete, then those on the card

#define TAPES_MAX 64
#define NAME_TYPED 16                   // characters, so that it fits on the tape's page
static char (*names)[TAPE_NAME_MAX + 1];        // while the page is open
static const char *rows[5 + TAPES_MAX];
static int n_names, n_rows, sel;
static char copy_to[TAPE_NAME_MAX + 1];         // Copy: the new tape's name while it is made
static bool sure, waits, deletes;               // Delete pressed once; a request under way
enum { TL_NEW, TL_COPY, TL_RENAME, TL_CLOSE, TL_DELETE, TL_FIRST };

static int by_name(const void *a, const void *b) { return strcasecmp(a, b); }

static void read_names(void)
{
    FF_DIR dir;
    FILINFO *info = heap_caps_malloc(sizeof(FILINFO), MALLOC_CAP_SPIRAM);
    n_names = 0;
    if (!names) names = heap_caps_malloc(TAPES_MAX * sizeof(*names), MALLOC_CAP_SPIRAM);
    if (names && info && f_opendir(&dir, "/TAPE") == FR_OK)
    {
        while (n_names < TAPES_MAX && f_readdir(&dir, info) == FR_OK && info->fname[0])
            if ((info->fattrib & AM_DIR) && strlen(info->fname) <= TAPE_NAME_MAX) strcpy(names[n_names++], info->fname);
        f_closedir(&dir);
        qsort(names, n_names, sizeof(*names), by_name);
    }
    heap_caps_free(info);
    for (int i = 0; i < n_names; i++) rows[TL_FIRST + i] = names[i];
    n_rows = TL_FIRST + n_names;
    if (sel >= n_rows) sel = n_rows - 1;
}

static void draw_list(void)
{
    EXT_RAM_BSS_ATTR static char title[80], del[48], ren[48], cop[48];
    deck_status_t st;
    deck_status(&st);
    if (st.copying >= 0) snprintf(title, sizeof(title), "Copying to %s: %d %%", copy_to[0] ? copy_to : "a new tape", st.copying);
    else if (waits) snprintf(title, sizeof(title), "Working...");
    else if (st.err != TAPE_OK && st.err != TAPE_NOTHING) snprintf(title, sizeof(title), "Tapes: %s", deck_err_name(st.err));
    else snprintf(title, sizeof(title), st.open ? "Tapes (%s is open)" : "Tapes", st.name);
    rows[TL_NEW] = "New tape";
    snprintf(cop, sizeof(cop), !st.open ? "(none to copy)" : st.copying >= 0 ? "Press: stop copying" : "Copy %s", st.name);
    rows[TL_COPY] = cop;
    snprintf(ren, sizeof(ren), st.open ? "Rename %s" : "(none to rename)", st.name);
    rows[TL_RENAME] = ren;
    rows[TL_CLOSE] = st.open ? "Close the tape" : "(none open)";
    snprintf(del, sizeof(del), !st.open ? "(none to delete)" : sure ? "Sure? Press: delete" : "Delete %s", st.name);
    rows[TL_DELETE] = del;
    menuTFTPrintNameList(title, rows, n_rows, sel);
}

static bool is_name(const char *name)
{
    int i = 0;
    while (i < n_names && strcasecmp(names[i], name)) i++;
    return i < n_names;
}

// a copy's name: the next number that is free (TAPE_01: TAPE_02; VERSE: VERSE_2)
static bool copy_name(char *name, size_t size, const char *of)
{
    const char *const at = strrchr(of, '_');
    const bool numbered = at && at > of && at[1] && strspn(at + 1, "0123456789") == strlen(at + 1) && strlen(at + 1) <= 3;
    const int digits = numbered ? (int)strlen(at + 1) : 1, len = numbered ? (int)(at - of) : (int)strlen(of);
    for (int n = numbered ? atoi(at + 1) + 1 : 2; n < 1000; n++)
    {
        snprintf(name, size, "%.*s_%0*d", len < NAME_TYPED - 4 ? len : NAME_TYPED - 4, of, digits, n);
        if (!is_name(name)) return true;
    }
    return false;
}

// TAPE_01 and on: the first number that is free
static bool new_name(char *name, size_t size)
{
    for (int n = 1; n < 100; n++)
    {
        snprintf(name, size, "TAPE_%02d", n);
        if (!is_name(name)) return true;
    }
    return false;
}

int menuTapeList(int it_id, int event, void *event_data)
{
    deck_status_t st;
    char name[TAPE_NAME_MAX + 1];
    int to = 0;
    switch (event)
    {
        case EV_ENTERED_MENU:
            sel = 0;
            sure = deletes = false;
            deck_status(&st);
            waits = st.copying >= 0;    // (left meanwhile)
            if (!waits) copy_to[0] = '\0';
            read_names();
            if (n_names > 0) sel = TL_FIRST;
            menuTFTListForget();
            draw_list();
            break;
        case EV_FWD:
        case EV_BWD:
            sel = (sel + n_rows + (event == EV_FWD ? 1 : -1)) % n_rows;
            sure = false;
            draw_list();
            break;
        case EV_SHORT_PRESS:
            deck_status(&st);
            if (st.copying >= 0 && sel == TL_COPY) deck_copy("");      // (stops it)
            if (waits || st.busy) break;
            if (sel == TL_NEW) waits = new_name(name, sizeof(name)) && deck_open(name, true);
            else if (sel >= TL_FIRST)
            {
                if (st.open && !strcmp(st.name, names[sel - TL_FIRST])) to = M_TAPE;
                else waits = deck_open(names[sel - TL_FIRST], false);
            }
            else if (!st.open) break;
            else if (sel == TL_RENAME) to = M_TAPE_NAME;
            else if (sel == TL_COPY) waits = copy_name(copy_to, sizeof(copy_to), st.name) && deck_copy(copy_to);
            else if (sel == TL_CLOSE) deck_close(), waits = true;
            else if (!sure) sure = true;
            else
            {
                waits = deletes = deck_delete();
                sure = false;
            }
            if (sel == TL_NEW || sel >= TL_FIRST) opened = true;
            draw_list();
            break;
        case EV_TIMER_REPEATING_FAST:
            if (!waits) break;
            deck_status(&st);
            if (st.busy)
            {
                if (st.copying >= 0) draw_list();
                break;
            }
            waits = false;
            if (copy_to[0])             // the copy, framed: a press opens it
            {
                read_names();
                for (int i = 0; i < n_names; i++) if (!strcmp(names[i], copy_to)) sel = TL_FIRST + i;
                copy_to[0] = '\0';
                menuTFTListForget();
                draw_list();
                break;
            }
            if (st.err == TAPE_OK && st.open)
            {
                strcpy(set.name, st.name);
                set_dirty = true;
                apply();
                to = M_TAPE;
                break;
            }
            if (deletes && !st.open) set.name[0] = '\0', set_dirty = true;
            deletes = false;
            read_names();
            if (!st.open) audioTapeButtons(false);
            menuTFTListForget();
            draw_list();
            break;
        case EV_LONG_PRESS:
            to = M_TAPE;
            break;
        default:
            break;
    }
    if (to)
    {
        save_settings();
        heap_caps_free(names);
        names = NULL;
        n_names = 0;
        menuTFTListForget();
        menuTFTFlushMenuDataRect();
    }
    return to;
}

// Rename: the tape that is open (it can play on)
int menuTapeName(int it_id, int event, void *event_data)
{
    static char input[TAPE_NAME_MAX + 1];
    static bool asked;
    deck_status_t st;
    deck_status(&st);
    switch (event)
    {
        case EV_ENTERED_MENU:
            asked = false;
            snprintf(input, sizeof(input), "%.*s", NAME_TYPED, st.name);
            te_begin("New name:", "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_", input, NAME_TYPED);
            break;
        case EV_FWD:
        case EV_BWD:
        case EV_SHORT_PRESS:
        {
            if (asked) break;
            const int t = te_event(event);
            if (t == TE_CANCEL || !st.open || (t == TE_SAVE && !strcmp(input, st.name))) return M_TAPE_LIST;
            if (t != TE_SAVE) break;
            if (!input[0]) te_message("Empty: type a name, or Cancel", 1);
            else asked = deck_rename(input);
            break;
        }
        case EV_TIMER_REPEATING_FAST:
            if (!asked || st.busy) break;
            asked = false;
            if (st.err != TAPE_OK)
            {
                te_message(st.err == TAPE_EXISTS ? "That name is taken" : "Renaming failed", 1);
                break;
            }
            strcpy(set.name, st.name);
            set_dirty = true;
            save_settings();
            return M_TAPE;
        case EV_LONG_PRESS:
            if (!asked) return M_TAPE_LIST;
            break;
        default:
            break;
    }
    return 0;
}

bool menuTapeHasTriggers(void)
{
    deck_status_t st;
    if (!set.buttons) return false;
    deck_status(&st);
    return st.open;
}

// Mix down to: once, when a new sound is there
void menuTapeTick(void)
{
    static char handled[16];
    deck_status_t st;
    deck_status(&st);
    audioTapeButtons(set.buttons && st.open);       // (without a tape the triggers are the voices')
    if (!st.mixed[0]) handled[0] = '\0';
    if (!st.mixed[0] || !strcmp(st.mixed, handled)) return;
    strcpy(handled, st.mixed);
    if (set.mix_to > 0 && set.mix_to < MIX_TRACK && !menuSoundToSlot(set.mix_to - 1, st.mixed))
        ESP_LOGE("TAPE", "%s could not go into slot %d: the card was not written", st.mixed, set.mix_to);
}
