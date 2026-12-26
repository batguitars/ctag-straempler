#pragma once
#include <stdbool.h>
#include <stdint.h>

/*
 * A card that stopped giving data is started again, and the access that failed is made again. This lies under the file
 * system: open files stay open, the voices and the tape only wait.
 *
 * Not when the card does not answer under its address any more: then it lost its power (taken out), and may come back
 * with other contents than the file system has in memory. Writing with that would spoil it: only a restart of the module helps.
 */
typedef enum { CARD_STARTED, CARD_START_FAILED, CARD_GONE } card_start_t;

// What is started again, the smallest first
typedef enum {
    CARD_CONTROLLER,            // the state machines and buffers of the ESP32's side: no time, the card is not touched
    CARD_CARD,                  // the card (it forgets its address)
    CARD_ALL,                   // the ESP32's side from nothing, and the card
    CARD_LEVELS
} card_level_t;

typedef struct {
    int (*access)(void *arg);           // 0: ok
    bool (*card_fault)(int err);        // an error that starting the card may help with (not a bad address, no memory)
    bool (*answers)(void);              // under the address it was given
    // ask (CARD_ALL): the card only if it answers once the ESP32's side is started, else CARD_GONE. (That too when it is
    // another card)
    card_start_t (*start)(card_level_t level, bool ask);
    uint32_t (*ms)(void);
    void (*wait)(uint32_t ms);
} card_ops_t;

// One access at a time (the file system's lock)
int cardAccess(const card_ops_t *ops, void *arg);

typedef struct {
    unsigned helped[CARD_LEVELS];       // times it went on after each
    unsigned failed;                    // accesses given up
    uint32_t longest_ms;                // an access took with it
    bool gone;
} card_status_t;
void cardStatus(card_status_t *st);

// For tests: every access fails until the card was started n times. n < 0: it does not answer either
void cardStop(int n);

// In the module's test build: the next reads run with the data line cut (storage.c)
void cardCut(int reads);
