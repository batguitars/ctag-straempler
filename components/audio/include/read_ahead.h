#pragma once

// How far a sample voice reads ahead: a number of buffers behind the one that plays (SD_BUF_SZ each). One
// lasts 46 ms at normal speed and 12 ms two octaves up, so the number goes with the speed. No more than needed:
// a moved loop or end is heard only after what was read before.
#define READ_BUFS 12                        // a voice's buffers besides the first
#define READ_AHEAD_MAX (READ_BUFS - 1)      // (one of them plays)
#define READ_AHEAD_MS 40                    // at normal speed one buffer, as ever
#define READ_AHEAD_TAPE_MS 120              // beside a tape: its writes were seen to take up to 65 ms, and 80 ran dry once in 8 minutes
// The first buffer has room for as many of these: a write under way at the trigger leaves a voice only that
#define FIRST_BUFS 10

static inline int read_ahead_bufs(float speed, int ms)
{
    const float buf_ms = SD_BUF_SZ / 4 / 44.1f;
    const float n = speed * ms / buf_ms;
    int k = (int)n;
    if (k < n) k++;
    return k < 1 ? 1 : k > READ_AHEAD_MAX ? READ_AHEAD_MAX : k;
}

// the bytes of the sound's start to play from the first buffer, for so many buffers ahead
static inline unsigned first_bytes(int ahead) { return SD_BUF_SZ * (ahead > FIRST_BUFS ? FIRST_BUFS : ahead); }
