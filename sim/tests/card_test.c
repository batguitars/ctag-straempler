// A card that stops giving data is started again and the access repeated (card_retry.c)
#include <stdio.h>
#include <string.h>
#include "card_retry.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAILED line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static struct {
    int bad;            // accesses that fail; -1: all
    int needs;          // the level that helps (accesses fail till then)
    bool out;           // no answer under the old address
    int deaf;           // no answer until the ESP32's side was started
    bool other;         // another card
    int bad_starts;     // starts that fail
    int cost;           // ms a failed access takes
    int err;
    int accesses, starts, last, asked;
    uint32_t now;
} c;

static int access_(void *arg)
{
    c.accesses++;
    if (c.bad == 0) { *(int *)arg = 42; return 0; }
    if (c.bad > 0) c.bad--;
    c.now += c.cost;
    return c.err ? c.err : -1;
}
static bool fault(int err) { return err != 0x104; }
static bool answers(void) { return !c.out && !c.deaf; }
static card_start_t start(card_level_t level, bool ask)
{
    c.starts++;
    c.last = level;
    if (level) c.now += 60;
    if (level == CARD_ALL) c.deaf = 0;
    if (ask) { c.asked++; if (!answers()) return CARD_GONE; }
    if (level && c.bad_starts > 0) { c.bad_starts--; return CARD_START_FAILED; }
    if (level && c.other) return CARD_GONE;
    if (c.needs && level >= c.needs) c.bad = 0;
    return CARD_STARTED;
}
static uint32_t ms(void) { return c.now; }
static void wait(uint32_t n) { c.now += n; }
static const card_ops_t ops = { access_, fault, answers, start, ms, wait };

static card_status_t was, st;
static int go(void)
{
    int got = 0;
    cardStatus(&was);
    c.accesses = c.starts = c.asked = 0, c.last = -1;
    const int e = cardAccess(&ops, &got);
    cardStatus(&st);
    CHECK((e == 0) == (got == 42));
    return e;
}
static void fresh(void) { const uint32_t t = c.now + 10000; memset(&c, 0, sizeof c); c.now = t; }

int main(void)
{
    fresh();
    CHECK(go() == 0 && c.accesses == 1 && c.starts == 0 && st.helped[0] + st.helped[1] + st.helped[2] == 0);

    // the controller's reset helps
    fresh(); c.bad = 1;
    CHECK(go() == 0 && c.starts == 1 && c.last == CARD_CONTROLLER && c.accesses == 2);
    CHECK(st.helped[CARD_CONTROLLER] == 1 && st.failed == 0 && st.longest_ms == 0);

    // the card's start, and all of it
    fresh(); c.bad = -1; c.needs = CARD_CARD; c.cost = 1000;
    CHECK(go() == 0 && c.starts == 2 && st.helped[CARD_CARD] == 1 && st.longest_ms == 2060);
    fresh(); c.bad = -1; c.needs = CARD_ALL; c.cost = 1000;
    CHECK(go() == 0 && c.starts == 3 && st.helped[CARD_ALL] == 1 && st.longest_ms == 3120);

    // a start that fails: the card forgot its address in it, which is not taken for a card that was out
    fresh(); c.bad = 2; c.bad_starts = 2;
    CHECK(go() == 0 && c.starts == 4 && c.asked == 0 && c.last == CARD_ALL);

    // an error that has nothing to do with the card
    fresh(); c.bad = 1; c.err = 0x104;
    CHECK(go() == 0x104 && c.starts == 0 && st.failed == was.failed);

    // it does not come back: given up in time, not started at each access, but later again
    fresh(); c.bad = -1; c.cost = 1000;
    uint32_t t = c.now;
    CHECK(go() != 0 && c.starts == 3 && st.failed == was.failed + 1 && c.now - t < 5500);
    c.cost = 0;
    CHECK(go() != 0 && c.starts == 0);
    c.now += 2000; c.bad = 1;
    CHECK(go() == 0 && c.starts == 1);

    // slow failures: no further start after 4 s, others wait for the file system no longer than 10 s
    fresh(); c.bad = -1; c.cost = 3900;
    t = c.now;
    CHECK(go() != 0 && c.starts == 1 && c.now - t < 10000);

    // it answers only after the ESP32's side was started: asked first, then started
    fresh(); c.bad = 2; c.deaf = 1;
    CHECK(go() == 0 && c.starts == 2 && c.last == CARD_ALL && c.asked == 1);

    // the test's stop: N starts; the accesses do not reach the card before
    for (int n = 1; n <= 3; n++)
    {
        fresh(); cardStop(n);
        CHECK(go() == 0 && c.starts == n && c.accesses == 1);
    }

    // another card, or taken out: never started again, whatever it does
    fresh(); c.out = true; c.bad = 2;
    CHECK(go() != 0 && st.gone && c.starts == 2 && c.asked == 1);
    fresh(); c.bad = 1;
    CHECK(go() != 0 && c.starts == 0 && st.gone);
    CHECK(go() == 0);           // (what still works does)

    printf(fails ? "%d failed\n" : "card: ok\n", fails);
    return fails != 0;
}
