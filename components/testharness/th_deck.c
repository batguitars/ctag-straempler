/*
 * Test harness: the tape (tape_deck.h), which has no page yet
 *
 *   tape:new=NAME | open=NAME | close          tape:play | stop | rec | recoff | undo | redo
 *   tape:to=TRACK/SOURCE (1 or 2; voice1, voice2, input, mix)      tape:seek=MS
 *   tape:loop=IN/OUT (ms; loop=off)   tape:onset (the loop to its first sound)   tape:add=0|1   tape:beat=0|1 (starts on one)   tape:trig=0|1 (Rec: from a trigger on)   tape:mixdown (waits for it)
 *   tape:part=1|-1 (the loop to the next part, the one before)   tape:rename=NAME   tape:clone=NAME   tape:count=BEATS (count-in)   tape:delete=NAME (the open one)
 *   tape:mix=TRACK/LEVEL/PAN/MUTE (0..100, -100..100, 0 or 1)      tape:late=SAMPLES (the input)
 *
 * Each waits for its end: TH> tape NAME ok|ERROR pos=MS ... The state has a "tape" object.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "tape_deck.h"
#include "testharness.h"

static unsigned ms(uint32_t samples) { return (unsigned)((uint64_t)samples * 1000 / TAPE_RATE); }

cJSON *th_tape_state(void)
{
    deck_status_t st;
    deck_status(&st);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "open", st.open);
    cJSON_AddStringToObject(o, "error", deck_err_name(st.err));
    if (!st.open) return o;
    cJSON_AddStringToObject(o, "name", st.name);
    cJSON_AddBoolToObject(o, "busy", st.busy);
    cJSON_AddBoolToObject(o, "playing", st.playing);
    cJSON_AddBoolToObject(o, "recording", st.recording);
    cJSON_AddNumberToObject(o, "pos_ms", ms(st.pos));
    cJSON_AddNumberToObject(o, "track", st.track + 1);
    cJSON_AddNumberToObject(o, "stereo", st.stereo);
    cJSON_AddStringToObject(o, "source", deck_src_name(st.src));
    cJSON_AddBoolToObject(o, "add", st.add);
    cJSON_AddBoolToObject(o, "armed", st.armed);
    cJSON_AddBoolToObject(o, "on_beat", st.on_beat);
    cJSON_AddBoolToObject(o, "waiting", st.waiting);
    cJSON_AddBoolToObject(o, "for_trigger", st.for_trigger);
    cJSON_AddBoolToObject(o, "counting", st.counting);
    cJSON_AddNumberToObject(o, "count", st.count);
    cJSON_AddNumberToObject(o, "copying", st.copying);
    cJSON_AddBoolToObject(o, "part_waits", st.part_waits);
    cJSON_AddBoolToObject(o, "loop", st.loop);
    cJSON_AddNumberToObject(o, "loop_in_ms", ms(st.loop_in));
    cJSON_AddNumberToObject(o, "loop_out_ms", ms(st.loop_out));
    cJSON_AddStringToObject(o, "mixed", st.mixed);
    cJSON_AddNumberToObject(o, "mixed_track", st.mixed_track);
    cJSON_AddBoolToObject(o, "mixed_cut", st.mixed_cut);
    cJSON_AddNumberToObject(o, "held_ms", ms(st.held));
    cJSON_AddBoolToObject(o, "held_all", st.held_all);
    cJSON *mix = cJSON_AddArrayToObject(o, "mix");
    for (int k = 0; k < DECK_TRACKS; k++)
    {
        cJSON *t = cJSON_CreateObject();
        cJSON_AddNumberToObject(t, "level", (int)(st.mix[k].level * 100.0f + 0.5f));
        cJSON_AddNumberToObject(t, "pan", (int)(st.mix[k].pan * 100.0f + (st.mix[k].pan < 0 ? -0.5f : 0.5f)));
        cJSON_AddBoolToObject(t, "mute", st.mix[k].mute);
        cJSON_AddNumberToObject(t, "delay_send", (int)(st.mix[k].send[TAPE_SEND_DELAY] * 100.0f + 0.5f));
        cJSON_AddNumberToObject(t, "reverb_send", (int)(st.mix[k].send[TAPE_SEND_REVERB] * 100.0f + 0.5f));
        cJSON_AddNumberToObject(t, "chorus_send", (int)(st.mix[k].send[TAPE_SEND_CHORUS] * 100.0f + 0.5f));
        cJSON_AddItemToArray(mix, t);
    }
    cJSON_AddNumberToObject(o, "left_s", st.pool_left / TAPE_RATE);
    cJSON_AddNumberToObject(o, "undo", st.undo);
    cJSON_AddNumberToObject(o, "redo", st.redo);
    cJSON_AddNumberToObject(o, "clips", st.clips);
    cJSON_AddNumberToObject(o, "dry", st.dry);
    cJSON_AddNumberToObject(o, "faults", st.faults);
    cJSON_AddNumberToObject(o, "read_max_ms", st.slow_read / 1000);
    cJSON_AddNumberToObject(o, "write_max_ms", st.slow_write / 1000);
    cJSON_AddNumberToObject(o, "long_writes", st.long_writes);
    cJSON_AddBoolToObject(o, "unsaved", st.unsaved);
    cJSON_AddNumberToObject(o, "cut_short", st.cut_short);
    cJSON_AddNumberToObject(o, "least_ms", ms(st.least));
    return o;
}

void th_tape(const char *val)
{
    char what[8] = "", src[16] = "";
    const char *arg = strchr(val, '=');
    const size_t len = arg ? (size_t)(arg - val) : strlen(val);
    int track = 0, level, pan, mute;
    bool ok = true;
    if (len < sizeof(what)) memcpy(what, val, len);
    arg = arg ? arg + 1 : "";
    if (!strcmp(what, "new") || !strcmp(what, "open")) ok = deck_open(arg, what[0] == 'n');
    else if (!strcmp(what, "close")) deck_close();
    else if (!strcmp(what, "play")) deck_play(true);
    else if (!strcmp(what, "stop")) deck_play(false);
    else if (!strcmp(what, "rec")) deck_record(true);
    else if (!strcmp(what, "recoff")) deck_record(false);
    else if (!strcmp(what, "stereo")) ok = deck_stereo(atoi(arg));              // 1: tracks 1+2, 2: 3+4, 3: both
    else if (!strcmp(what, "undo")) ok = deck_undo();
    else if (!strcmp(what, "redo")) ok = deck_redo();
    else if (!strcmp(what, "seek")) ok = deck_seek((uint32_t)((uint64_t)strtoul(arg, NULL, 10) * TAPE_RATE / 1000));
    else if (!strcmp(what, "loop"))
    {
        unsigned in = 0, out = 0;
        const bool on = sscanf(arg, "%u/%u", &in, &out) == 2;
        ok = on || !strcmp(arg, "off");
        if (ok) ok = deck_loop(on, (uint64_t)in * TAPE_RATE / 1000, (uint64_t)out * TAPE_RATE / 1000);
    }
    else if (!strcmp(what, "onset"))
    {
        deck_status_t st;
        deck_status(&st);
        ok = deck_loop_onset(st.loop_in, st.loop_out);
    }
    else if (!strcmp(what, "part")) ok = deck_part(atoi(arg));
    else if (!strcmp(what, "rename")) ok = deck_rename(arg);
    else if (!strcmp(what, "delete"))
    {
        deck_status_t st;                       // (only the tape that is open, by its name)
        deck_status(&st);
        ok = st.open && !strcmp(st.name, arg) && deck_delete();
    }
    else if (!strcmp(what, "clone")) ok = deck_copy(arg);
    else if (!strcmp(what, "count")) deck_count_in(atoi(arg));
    else if (!strcmp(what, "fade")) deck_loop_fade(atoi(arg));
    else if (!strcmp(what, "add")) deck_add(atoi(arg));
    else if (!strcmp(what, "beat")) deck_on_beat(atoi(arg));
    else if (!strcmp(what, "trig")) deck_on_trigger(atoi(arg));
    else if (!strcmp(what, "mixdown")) ok = deck_mixdown(atoi(arg) - 1);        // (=TRACK: onto it)
    else if (!strcmp(what, "level")) snprintf(src, sizeof(src), " peak=%d", (int)(deck_level() * 1000.0f));
    else if (!strcmp(what, "lift") || !strcmp(what, "copy") || !strcmp(what, "drop") || !strcmp(what, "split"))
    {
        // lift, copy=TRACK/take|loop|all, drop, split=TRACK: where the tape is
        static const char *const part[] = {"take", "loop", "all"};
        deck_status_t st;
        int p = 0;
        deck_status(&st);
        const bool from = what[0] == 'l' || what[0] == 'c';
        ok = sscanf(arg, "%d/%11s", &track, src) >= 1;
        while (from && p < 3 && strcmp(src, part[p])) p++;
        ok = ok && p < 3 && deck_edit(what[0] == 'l' ? DECK_LIFT : what[0] == 'c' ? DECK_COPY : what[0] == 'd' ? DECK_DROP : DECK_SPLIT,
                                      (deck_part_t)p, track - 1, st.pos);
        src[0] = '\0';
    }
    else if (!strcmp(what, "late")) deck_input_delay(atoi(arg));
    else if (!strcmp(what, "to") && sscanf(arg, "%d/%11s", &track, src) == 2)
    {
        int s = 0;
        while (s < DECK_SRC_COUNT && strcmp(src, deck_src_name((deck_src_t)s))) s++;
        ok = s < DECK_SRC_COUNT && track >= 1 && track <= DECK_TRACKS;
        if (ok) deck_target(track - 1, (deck_src_t)s);
    }
    else if (!strcmp(what, "mix") && sscanf(arg, "%d/%d/%d/%d", &track, &level, &pan, &mute) == 4)
        ok = deck_mixer(track - 1, level * 0.01f, pan * 0.01f, mute != 0);
    else if (!strcmp(what, "sends") && (mute = 0, sscanf(arg, "%d/%d/%d/%d", &track, &level, &pan, &mute)) >= 3)      // TRACK/DELAY/REVERB[/CHORUS]
        ok = deck_sends(track - 1, (const float[TAPE_SENDS]){level * 0.01f, pan * 0.01f, mute * 0.01f});
    else ok = false;
    if (!ok)
    {
        th_reply("err tape: %s", val);
        return;
    }
    deck_status_t st;
    int n = 0;
    do {
        vTaskDelay(pdMS_TO_TICKS(10));
        deck_status(&st);
    } while (st.busy && ++n < 3000);        // (a new tape's pool can take a while)
    if (what[0] == 't') src[0] = '\0';
    th_reply("tape %s %s pos=%u playing=%d recording=%d clips=%d undo=%d redo=%d dry=%u%s", what, st.busy ? "busy" : deck_err_name(st.err),
             ms(st.pos), st.playing, st.recording, st.clips, st.undo, st.redo, (unsigned)st.dry, src);
}
