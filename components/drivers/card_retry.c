#include "card_retry.h"
#include <stdatomic.h>
#include "esp_log.h"

#define STARTS 4                // each level once, the last one twice
#define LONGEST_MS 4000         // no further try after this: others wait 10 s for the file system, then fail
#define PAUSE_MS 2000           // after giving up: until it is tried again

static const char *TAG = "CARD";
static card_status_t status;
static uint32_t gave_up_at;
static bool gave_up;
static _Atomic int stop;        // (cardStop)
static bool stop_seen;

void cardStatus(card_status_t *st) { *st = status; }

void cardStop(int n)
{
    stop_seen = false;
    atomic_store(&stop, n);
}

static int try_it(const card_ops_t *ops, void *arg)
{
    if (atomic_load(&stop) == 0) return ops->access(arg);
    if (stop_seen) ops->wait(1000);     // as on the module: the first error at once, then the driver's timeouts
    stop_seen = true;
    return -1;
}

static bool answers(const card_ops_t *ops) { return atomic_load(&stop) >= 0 && ops->answers(); }

static card_start_t start(const card_ops_t *ops, card_level_t level, bool ask)
{
    const int n = atomic_load(&stop);
    if (n < 0) return CARD_GONE;
    const card_start_t r = ops->start(level, ask);
    if (r == CARD_STARTED && atomic_load(&stop) > 0) atomic_store(&stop, n - 1);
    return r;
}

int cardAccess(const card_ops_t *ops, void *arg)
{
    const uint32_t t0 = ops->ms();
    int err = try_it(ops, arg);
    if (err == 0 || !(ops->card_fault(err) || atomic_load(&stop))) return err;
    if (status.gone || (gave_up && ops->ms() - gave_up_at < PAUSE_MS))
    {
        status.failed++;
        return err;
    }
    static const char *const names[CARD_LEVELS] = { "the controller", "the card", "both" };
    ESP_LOGW(TAG, "error 0x%x: starting it again", err);
    for (int i = 0; i < STARTS && ops->ms() - t0 < LONGEST_MS; i++)
    {
        card_level_t level = i < CARD_LEVELS ? i : CARD_ALL;
        bool ask = false;
        if (level == CARD_CARD && !answers(ops)) level = CARD_ALL, ask = true, i++;
        const card_start_t r = start(ops, level, ask);
        if (r == CARD_GONE)
        {
            status.gone = true;
            break;
        }
        if (r != CARD_STARTED)
        {
            ops->wait(20);
            continue;
        }
        const int again = try_it(ops, arg);
        if (again == 0)
        {
            const uint32_t took = ops->ms() - t0;
            status.helped[level]++;
            if (took > status.longest_ms) status.longest_ms = took;
            gave_up = false;
            ESP_LOGW(TAG, "it goes on after %u ms (%s started again)", (unsigned)took, names[level]);
            return 0;
        }
        err = again;
    }
    status.failed++;
    gave_up = true;
    gave_up_at = ops->ms();
    ESP_LOGE(TAG, "%s", status.gone ? "it was taken out or is another one: restart the module" : "it does not come back");
    return err;
}
