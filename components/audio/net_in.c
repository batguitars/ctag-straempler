// net_in.c: see net_in.h
#include "net_in.h"

// ---- what runs in every block lies in IRAM: out of the flash's cache, which PSRAM's data goes through as well, it took 45 us a block
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define HOT IRAM_ATTR __attribute__((noinline))
#else
#define HOT __attribute__((noinline))
#endif
#define COLD __attribute__((noinline))

#define OUT_RATE 44100.0f
#define PULL_S 10.0f            // off the target: back in about this time
#define PULL_MAX 0.002f
#define MEAN 0.0007f            // a block's part in the average: about 1 s

#define RESERVE 4096            // frames that are never in hand: room for what comes next

void net_in_init(net_in_t *n, int16_t *const *piece, int pieces, uint32_t target)
{
    *n = (net_in_t){.pieces = pieces, .size = pieces * NET_IN_PIECE, .every = pieces * NET_IN_PIECE / (NET_IN_MARKS - 16), .target = target, .next_beat = -1};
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

HOT void net_in_now(net_in_t *n, int beat, float part)
{
    n->now = beat * 1000000 + (int32_t)(part * 1e6f);
}

HOT void net_in_skip(net_in_t *n)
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

static int32_t apart(int32_t a, int32_t b)
{
    int32_t d = (a - b) % ROUND;
    if (d > ROUND / 2) d -= ROUND;
    if (d < -ROUND / 2) d += ROUND;
    return d;
}

// A sender's beats may go back though its sound goes on (Live 12.4, seen 2026-12-28: every 128 of its buffers, to
// the same ones): no place is so many beats ago then, and the voice stays silent. So from the first time on they
// are counted here, by the frames, as far behind the module's as they were (not known: with it, as Live's come);
// until the sender's go on for a while
static void watch_beat(net_in_t *n, uint32_t miss, uint32_t frames, uint32_t rate)
{
    const float a_frame = 1e6f / n->per;
    const int32_t by = (int32_t)(frames * a_frame), gone = (int32_t)(miss * by);
    if (n->next_beat >= 0 && apart(n->beat, (n->next_beat + gone) % ROUND) < -100000)
    {
        n->steady = 0;
        if (!n->lost_beat)
        {
            n->lost_beat = true;
            n->own = (n->now - (int32_t)(n->lag * a_frame) + ROUND) % ROUND;
            atomic_store_explicit(&n->marked, 0, memory_order_release);     // (the marks so far may be wrong)
        }
    }
    else if (n->steady < 60 * rate) n->steady += frames;
    n->next_beat = (n->beat + by) % ROUND;
    const float behind = apart(n->now, n->beat) / a_frame;
    if (n->lost_beat && n->steady > 8 * rate) n->lost_beat = false;
    if (n->lost_beat)
    {
        n->own = (n->own + gone) % ROUND;
        const int32_t off = apart((n->now - (int32_t)(n->lag * a_frame) + ROUND) % ROUND, n->own);
        n->own += off > 1000000 || off < -1000000 ? off : off / 1024;       // (3 s: packets come in heaps)
        n->own = (n->own + ROUND) % ROUND;
        n->beat = n->own;
        n->own = (n->own + by) % ROUND;
    }
    else if (n->steady > 4 * rate && behind > -(float)rate && behind < rate)
    {
        n->lag = n->lag_known ? n->lag + (behind - n->lag) * (1.0f / 512.0f) : behind;
        n->lag_known = true;
    }
}

void net_in_put(net_in_t *n, uint64_t count, const int16_t *x, uint32_t frames, int channels, uint32_t rate)
{
    uint32_t w = atomic_load_explicit(&n->w, memory_order_relaxed);
    if (channels < 1 || frames == 0 || rate < 8000 || rate > 192000) return;
    if (n->begun && count < n->next && n->next - count < 1000) return;      // (twice, or too late for its place)
    uint32_t miss = 0;
    if (n->begun && count > n->next && count - n->next < 1000)
    {
        miss = (uint32_t)(count - n->next);
        atomic_fetch_add(&n->lost, miss);
        uint32_t total = 0;
        while (total < miss * frames && room(n, w, total + frames)) total += frames;
        bridge(n, w, total, x, frames, channels);
        w += total;
    }
    n->next = count + 1;
    n->begun = true;
    atomic_store(&n->rate, rate);
    if (n->marks && n->has_beat) watch_beat(n, miss, frames, rate);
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

static inline float cubic(float a, float b, float c, float d, float f)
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

// n_frames from frame r (and f of one) on, step apart; gain goes up by fade each. The frame after them; *f: the part of it
static HOT uint32_t play(const net_in_t *n, uint32_t r, float *frac, float step, float gain, float fade, float *left, float *right, int n_frames)
{
    const uint32_t i = r % n->size;
    uint32_t in = i / NET_IN_PIECE, have = NET_IN_PIECE - i % NET_IN_PIECE;     // (so many to the piece's end)
    const int16_t *a = n->piece[in] + 2 * (i % NET_IN_PIECE);
    float f = *frac;
    gain *= 1.0f / 32768.0f;
    fade *= 1.0f / 32768.0f;
    for (int k = 0; k < n_frames; k++)
    {
        left[k] = gain * cubic(a[0], a[2], a[4], a[6], f);
        right[k] = gain * cubic(a[1], a[3], a[5], a[7], f);
        gain += fade;
        f += step;
        const uint32_t on = (uint32_t)f;
        r += on;
        a += 2 * on;
        f -= on;
        if (on >= have)
        {
            if (++in == n->pieces) in = 0;
            a = n->piece[in] + 2 * (on - have);
            have += NET_IN_PIECE;
        }
        have -= on;
    }
    *frac = f;
    return r;
}

// it begins: from where; false: not yet
static COLD bool begins(net_in_t *n, uint32_t w, uint32_t *r)
{
    if (n->beats > 0.0f ? !seek(n, w, r) : w - *r < n->target) return false;
    if (n->beats <= 0.0f) *r = w - n->target;       // (the newest: what came before them is late already)
    n->avg = n->target;
    n->off = 0.0f;
    n->far = n->turn = 0;
    n->frac = 0.0f;
    return n->plays = true;
}

// (each 6 ms) how far it is from its beat; true: too far, for too long
static COLD bool astray(net_in_t *n, uint32_t r)
{
    uint32_t at;
    if (!place(n, n->late, &at)) return false;
    const float by = (int32_t)(at - r) - n->frac;
    const bool jump = by > 1300.0f || by < -1300.0f;        // 30 ms: another tempo, or the sender's place was moved
    n->turn = 0;
    n->far = jump ? n->far + 1 : 0;
    if (!jump) n->off += (by - n->off) * 0.1f;
    return n->far > 16;
}

HOT bool net_in_get(net_in_t *n, float *left, float *right, int n_frames)
{
    const uint32_t w = atomic_load_explicit(&n->w, memory_order_acquire);
    uint32_t r = atomic_load_explicit(&n->r, memory_order_relaxed);
    const float by_frame = 1.0f / n_frames;
    float gain = 1.0f, fade = 0.0f;
    if (!n->plays)
    {
        if (!begins(n, w, &r))
        {
            for (int i = 0; i < n_frames; i++) left[i] = right[i] = 0.0f;
            return false;
        }
        gain = 0.0f;
        fade = by_frame;
    }
    float pull;
    bool away = false;
    if (n->beats > 0.0f)
    {
        if (++n->turn >= 8) away = astray(n, r);
        pull = n->off * (1.0f / (2.0f * OUT_RATE));
    }
    else
    {
        n->avg += ((float)(w - r) - n->avg) * MEAN;
        pull = (n->avg - n->target) * (1.0f / (PULL_S * OUT_RATE));
    }
    pull = pull > PULL_MAX ? PULL_MAX : pull < -PULL_MAX ? -PULL_MAX : pull;
    const float step = atomic_load_explicit(&n->rate, memory_order_relaxed) * (1.0f / OUT_RATE) * (1.0f + pull);
    const bool dry = w - r < 2 * step * n_frames + 8;
    if (dry || away)            // the last block there is, or the last at this place: faded out, then it begins anew
    {
        gain = 1.0f;
        fade = -by_frame;
        n->plays = false;
        if (dry) atomic_fetch_add(&n->gaps, 1);
    }
    atomic_store_explicit(&n->r, play(n, r, &n->frac, step, gain, fade, left, right, n_frames), memory_order_release);
    return true;
}
