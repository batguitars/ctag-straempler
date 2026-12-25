// How many buffers a sample voice reads ahead (read_ahead.h): as ever at normal speed, enough for a slow
// card at the top speed, and never more than there are.
#include <stdio.h>
#define SD_BUF_SZ 8192
#include "read_ahead.h"

static int failed;
static void check(int got, int want, const char *what)
{
    printf("%s  %s: %d\n", got == want ? "ok  " : "FAIL", what, got);
    failed += got != want;
}

int main(void)
{
    check(read_ahead_bufs(1.0f, READ_AHEAD_MS), 1, "normal speed");
    check(read_ahead_bufs(0.0f, READ_AHEAD_MS), 1, "standing still");
    check(read_ahead_bufs(0.1f, READ_AHEAD_TAPE_MS), 1, "slow, beside a tape");
    check(read_ahead_bufs(1.0f, READ_AHEAD_TAPE_MS), 3, "normal speed, beside a tape");
    check(read_ahead_bufs(4.0f, READ_AHEAD_MS), 4, "two octaves up");
    check(read_ahead_bufs(4.0f, READ_AHEAD_TAPE_MS), 11, "two octaves up, beside a tape");
    check(read_ahead_bufs(100.0f, READ_AHEAD_TAPE_MS), READ_AHEAD_MAX, "no more than there are");
    check(first_bytes(read_ahead_bufs(1.0f, READ_AHEAD_MS)), SD_BUF_SZ, "the start, normal speed");
    check(first_bytes(READ_AHEAD_MAX), FIRST_BUFS * SD_BUF_SZ, "the start, two octaves up beside a tape");
    // what is in hand, just after a buffer began, outlasts a write twice as slow as the slowest seen (65 ms)
    for (int i = 1; i <= 16; i++) {
        const float speed = i / 4.0f, ms = read_ahead_bufs(speed, READ_AHEAD_TAPE_MS) * (SD_BUF_SZ / 4 / 44.1f) / speed;
        if (ms < 115.0f) { printf("FAIL  speed %.2f: only %.0f ms\n", speed, ms); failed++; }
    }
    printf("%d failed\n", failed);
    return failed != 0;
}
