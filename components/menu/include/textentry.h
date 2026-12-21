#pragma once
/*
 * Text entry with the encoder, shared by every page that asks for text (Settings, Rename,
 * the Freesound tag/search/ID, new preset and bank names).
 *
 * The characters are on a keyboard grid in groups: abc, ABC, 123 and symbols (each input
 * shows only the groups its characters fall in); letters and digits in QWERTY order and
 * rows, which turning follows. Turning moves the cursor through the
 * group's characters and then the buttons below them (the other groups, Cancel, Delete,
 * Save), round and round: one click back from the first character is Save. A press types
 * the character or presses the button.
 */

#define TE_NONE     0       // te_event: nothing for the page to do
#define TE_SAVE     (-1)    // Save pressed (the text in the buffer, NUL-terminated)
#define TE_CANCEL   (-2)    // Cancel pressed: leave, nothing changed
#define TE_DELETE   (-3)    // (an item: Delete)
#define TE_GROUP    1000    // (an item: the group switch TE_GROUP + group)

/* Starts an input on the page being entered (the menu system's active page): draws it. `allowed` lists the
 * characters that may be typed; `buf` holds the starting text (may be "") and gets the
 * typed text, at most `max_len` characters (buf has room for max_len + 1). */
void te_begin(const char *title, const char *allowed, char *buf, int max_len);

/* EV_FWD, EV_BWD, EV_SHORT_PRESS: returns TE_NONE, TE_SAVE or TE_CANCEL. A long press is
 * the page's own (it cancels, as Cancel does). */
int te_event(int event);

/* a line under the keyboard: a refusal (red) or a note (grey); NULL or "" clears it */
void te_message(const char *msg, int error);

/* the harness: whether an input is on the screen; its text; the item under the cursor
 * (a character, or TE_SAVE...); and the way to an item: the signed number of clicks (the
 * shorter way round), or, for a character of another group, the way to that group's
 * button (*via_group 1). Returns 0, or -1 when the item is not on this input. */
int te_active(void);
const char *te_text(void);
int te_at(void);
int te_route(int item, int *clicks, int *via_group);
