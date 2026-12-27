// menu_tape.h: the Tape pages (Tape, its Setup, the list of tapes) over tape_deck.h
#pragma once
#include <stdbool.h>

int menuTape(int it_id, int event, void *event_data);
int menuTapeSetup(int it_id, int event, void *event_data);
int menuTapeMixer(int it_id, int event, void *event_data);
int menuTapeList(int it_id, int event, void *event_data);
int menuTapeName(int it_id, int event, void *event_data);
void menuTapeTick(void);            // once a second, on any page: Setup > Mix to
bool menuTapeHasTriggers(void);     // Setup > Buttons: Tape, with a tape open: the triggers do not play the voices
void menuTapeSettings(void);        // at start-up: the settings; no tape is opened yet

// menu.c: a sound of /USR into a slot (0, 1); false: the card was not written
bool menuSoundToSlot(int slot, const char *name);
