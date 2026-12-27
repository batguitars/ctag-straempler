// net_in.c: see net_in.h
#include "esp_attr.h"
#include "net_in.h"

#define OUT_RATE 44100.0f
#define PULL_S 10.0f            // off the target: back in about this time
#define PULL_MAX 0.002f
#define MEAN 0.0007f            // a block's part in the average: about 1 s

#define RESERVE 4096            // frames that are never in hand: room for what comes next

void net_in_init(net_in_t *n, int16_t *const *piece, int pieces, uint32_t target)
{
    *n = (net_in_t){.pieces = pieces, .size = pieces * NET_IN_PIECE, .every = pieces * NET_IN_PIECE / (NET_IN_MARKS - 16), .target = target};
    for (int i = 0; i < pieces; i++) n->piece[i] = piece[i];
}

int net_in_pieces(float beats, float per)
{
    const float want = (beats * per * 1.04f + RESERVE) / NET_IN_PIECE;     // (a tempo a little slower, too)
    return want < 7.0f ? 8 : want > NET_IN_PIECES - 1 ? NET_IN_PIECES : (int)want + 1;
}

bool net_in_holds(int pieces, float beats, float per) { return beats * per <= pieces * (float)NET_IN_PIECE - RESERVE; }

// frame i of the store (below size)
static inline int16_t *frame(const net_in_t *n, uint32_t i) { return n->piece[i / NET_IN_PIECE] + 2 * (i % NET_IN_PIECE); }
static inline void set(net_in_t *n, uint32_t i, int16_t left, int16_t right)
{
    int16_t *to = frame(n, i);
    to[0] = left;
    to[1] = right;
    if (i % NET_IN_PIECE < NET_IN_GUARD)        // (behind the piece before it, too)
    {
        to = n->piece[(i / NET_IN_PIECE + n->pieces - 1) % n->pieces] + 2 * (NET_IN_PIECE + i % NET_IN_PIECE);
        to[0] = left;
        to[1] = right;
    }
}

static bool room(net_in_t *n, uint32_t w, uint32_t frames)
{
    return w + frames - atomic_load_explicit(&n->r, memory_order_acquire) <= n->size - 8;
}

void net_in_by_beats(net_in_t *n, net_in_mark_t *marks, float beats)
{
    n->marks = marks;
    n->beats = n->late = marks ? beats : 0.0f;
}

#define ROUND (NET_IN_ROUND * 1000000)

void net_in_beat(net_in_t *n, int64_t beat, float per)
{
    const int64_t in = beat % ROUND;
    n->beat = (int32_t)(in < 0 ? in + ROUND : in);
    n->per = per;
    n->has_beat = true;
}

void net_in_now(net_in_t *n, int beat, float part)
{
    n->now = beat * 1000000 + (int32_t)(part * 1e6f);
}

void net_in_skip(net_in_t *n)
{
    const uint32_t w = atomic_load_explicit(&n->w, memory_order_acquire), most = n->size - RESERVE;
    if (w - atomic_load_explicit(&n->r, memory_order_relaxed) > most) atomic_store_explicit(&n->r, w - most, memory_order_release);
}

// the frame that was `late` beats ago; false: not known
static int32_t since(const net_in_t *n, uint32_t mark, int32_t want)
{
    int32_t d = (want - n->marks[mark & (NET_IN_MARKS - 1)].beat) % ROUND;
    if (d > ROUND / 2) d -= ROUND;
    if (d < -ROUND / 2) d += ROUND;
    return d;
}

static bool place(net_in_t *n, float late, uint32_t *at)
{
    const uint32_t count = atomic_load_explicit(&n->marked, memory_order_acquire);
    if (count == 0) return false;
    const int32_t want = n->now - (int32_t)(late * 1e6f);
    const uint32_t all = count < NET_IN_MARKS - 8 ? count : NET_IN_MARKS - 8;
    uint32_t k = 1;                             // (from the newest on, or from the one after the last one found)
    if (n->found < count && count - n->found < all && count - n->found > 3 && since(n, n->found + 2, want) < 0) k = count - n->found - 2;
    for (; k <= all; k++)
    {
        const net_in_mark_t *m = &n->marks[(count - k) & (NET_IN_MARKS - 1)];
        const int32_t d = since(n, count - k, want);
        if (d < 0) continue;                    // (it begins later than that: one before it)
        if (d > 4000000) return false;
        *at = m->at + (uint32_t)(d * 1e-6f * m->per);
        n->found = count - k;
        return true;
    }
    return false;                               // (longer ago than anything there is)
}

#define LEAST 1764              // frames in hand (40 ms): fewer do not last to the next packets
// the place to begin at: as many beats late as are wanted; twice as many if the network takes longer, half as
// many if there is no room for them
static bool seek(net_in_t *n, uint32_t w, uint32_t *at)
{
    const int32_t most = n->size - RESERVE;
    float late = n->beats;
    const net_in_mark_t *m = &n->marks[(atomic_load(&n->marked) - 1) & (NET_IN_MARKS - 1)];
    if (atomic_load(&n->marked) == 0) return false;
    while (late * m->per > most) late *= 0.5f;
    for (int k = 0; k < 3 && late * m->per <= most; k++, late *= 2.0f)
    {
        if (!place(n, late, at)) return false;  // (not here yet)
        if ((int32_t)(w - *at) < LEAST) continue;
        if ((int32_t)(w - *at) > most) return false;
        n->late = late;
        return true;
    }
    return false;
}

// total lost frames from w on: what came before them, played backwards and faded out, into what comes after them,
// the same way: no step at either end. Longer than a packet: silence in the middle
static void bridge(net_in_t *n, uint32_t w, uint32_t total, const int16_t *x, uint32_t frames, int channels)
{
    const uint32_t len = total < frames ? total : frames, had = w < len ? w : len;
    const float per = 1.0f / (len + 1);
    for (uint32_t i = 0; i < total; i++)
    {
        const uint32_t left = total - i;            // (to the first new one)
        const float a = i < had ? 1.0f - (i + 1) * per : 0.0f, b = left <= len ? 1.0f - left * per : 0.0f;
        const int16_t *from = frame(n, (w - 1 - (i < had ? i : 0)) % n->size), *to = x + (left <= len ? left - 1 : 0) * channels;
        set(n, (w + i) % n->size, (int16_t)(a * from[0] + b * to[0]), (int16_t)(a * from[1] + b * to[channels > 1]));
    }
}

void net_in_put(net_in_t *n, uint64_t count, const int16_t *x, uint32_t frames, int channels, uint32_t rate)
{
    uint32_t w = atomic_load_explicit(&n->w, memory_order_relaxed);
    if (channels < 1 || frames == 0 || rate < 8000 || rate > 192000) return;
    if (n->begun && count < n->next && n->next - count < 1000) return;      // (twice, or too late for its place)
    if (n->begun && count > n->next && count - n->next < 1000)
    {
        const uint32_t miss = (uint32_t)(count - n->next);
        atomic_fetch_add(&n->lost, miss);
        uint32_t total = 0;
        while (total < miss * frames && room(n, w, total + frames)) total += frames;
        bridge(n, w, total, x, frames, channels);
        w += total;
    }
    n->next = count + 1;
    n->begun = true;
    atomic_store(&n->rate, rate);
    if (!room(n, w, frames)) atomic_fetch_add(&n->dropped, 1);
    else
    {
        const uint32_t k = atomic_load_explicit(&n->marked, memory_order_relaxed);
        if (n->marks && n->has_beat && (k == 0 || w - n->marks[(k - 1) & (NET_IN_MARKS - 1)].at >= n->every))
        {
            n->marks[k & (NET_IN_MARKS - 1)] = (net_in_mark_t){w, n->beat, n->per};
            atomic_store_explicit(&n->marked, k + 1, memory_order_release);
        }
        for (uint32_t i = 0, at = w % n->size; i < frames; i++, x += channels)
        {
            set(n, at, x[0], x[channels > 1]);
            if (++at == n->size) at = 0;
        }
        w += frames;
    }
    n->has_beat = false;
    atomic_store_explicit(&n->w, w, memory_order_release);
}

static inline __attribute__((always_inline)) float cubic(float a, float b, float c, float d, float f)
{
    const float c1 = 0.5f * (c - a), c2 = a - 2.5f * b + 2.0f * c - 0.5f * d, c3 = 0.5f * (d - a) + 1.5f * (b - c);
    return ((c3 * f + c2) * f + c1) * f + b;
}

void net_in_note(net_in_t *n)
{
    const uint32_t r = atomic_load_explicit(&n->r, memory_order_relaxed);
    uint32_t at;
    if (n->beats > 0.0f) n->plays = n->plays && place(n, n->late, &at) && (uint32_t)(at - r + 200) < 400;
    else if (atomic_load_explicit(&n->w, memory_order_acquire) - r > 2 * n->target) n->plays = false;    // (net_in_get begins target frames back)
}

// n_frames of it from frame r on, step frames of the sender's a frame of ours; returns the next r. (In IRAM, and small: from flash it
// waited there longer than it calculated)
static IRAM_ATTR __attribute__((noinline, optimize("Os"))) uint32_t play(net_in_t *n, uint32_t r, float step, float gain, float fade, float *left, float *right, int n_frames)
{
    float f = n->frac;
    uint32_t in = r % n->size / NET_IN_PIECE;
    const int16_t *a = frame(n, r % n->size), *end = n->piece[in] + 2 * NET_IN_PIECE;
    for (int i = 0; i < n_frames; i++)
    {
        const float g = gain * (1.0f / 32768.0f);
        left[i] = g * cubic(a[0], a[2], a[4], a[6], f);
        right[i] = g * cubic(a[1], a[3], a[5], a[7], f);
        gain += fade;
        f += step;
        const int on = (int)f;
        r += on;
        a += 2 * on;
        f -= on;
        if (a >= end)
        {
            const uint32_t over = (a - end) / 2;
            if (++in == n->pieces) in = 0;
            a = n->piece[in] + 2 * over;
            end = n->piece[in] + 2 * NET_IN_PIECE;
        }
    }
    n->frac = f;
    return r;
}

bool net_in_get(net_in_t *n, float *left, float *right, int n_frames)
{
    const uint32_t w = atomic_load_explicit(&n->w, memory_order_acquire);
    uint32_t r = atomic_load_explicit(&n->r, memory_order_relaxed);
    const uint32_t have = w - r;
    float gain = 1.0f, fade = 0.0f;
    if (!n->plays)
    {
        if (n->beats > 0.0f ? !seek(n, w, &r) : have < n->target)
        {
            for (int i = 0; i < n_frames; i++) left[i] = right[i] = 0.0f;
            return false;
        }
        if (n->beats <= 0.0f) r = w - n->target;        // (the newest: what came before them is late already)
        n->avg = n->target;
        n->off = 0.0f;
        n->far = n->turn = 0;
        n->frac = 0.0f;
        n->plays = true;
        gain = 0.0f;
        fade = 1.0f / n_frames;
    }
    float pull;
    bool away = false;
    if (n->beats > 0.0f)
    {
        uint32_t at;
        if (++n->turn >= 8 && place(n, n->late, &at))   // (each 6 ms)
        {
            const float by = (int32_t)(at - r) - n->frac;
            const bool jump = by > 1300.0f || by < -1300.0f;        // 30 ms: another tempo, or the sender's place was moved
            n->turn = 0;
            n->far = jump ? n->far + 1 : 0;
            away = n->far > 16;
            if (!jump) n->off += (by - n->off) * 0.1f;
        }
        pull = n->off / (2.0f * OUT_RATE);
    }
    else
    {
        n->avg += (w - r - n->avg) * MEAN;
        pull = (n->avg - n->target) / (PULL_S * OUT_RATE);
    }
    pull = pull > PULL_MAX ? PULL_MAX : pull < -PULL_MAX ? -PULL_MAX : pull;
    const float step = atomic_load_explicit(&n->rate, memory_order_relaxed) / OUT_RATE * (1.0f + pull);
    const bool dry = w - r < 2 * step * n_frames + 8;
    if (dry || away)            // the last block there is, or the last at this place: faded out, then it begins anew
    {
        gain = 1.0f;
        fade = -1.0f / n_frames;
        n->plays = false;
        if (dry) atomic_fetch_add(&n->gaps, 1);
    }
    r = play(n, r, step, gain, fade, left, right, n_frames);
    atomic_store_explicit(&n->r, r, memory_order_release);
    return true;
}
