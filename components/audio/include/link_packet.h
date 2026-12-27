// link_packet.h: a Link Audio message ("chnnlsv" 1, type 6) into net_in, without Link's own way for it: that
// one goes through several lists and copies and took 2 ms of the processor a packet
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "net_in.h"

#define LINK_PACKET_SAMPLES 600         // (a message has at most 1200 bytes)

static inline uint32_t link_be(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}

// it is sound (then it is used up, whether it is wanted or not)
static inline bool link_packet_is(const uint8_t *p, size_t n)
{
    return n >= 20 && memcmp(p, "chnnlsv\1", 8) == 0 && p[8] == 6 && p[10] == 0 && p[11] == 0;
}

// the sound in an IPv4 packet of len bytes; NULL: something else, or a part of a longer one. *n: its bytes
static inline const uint8_t *link_packet_ip(const uint8_t *ip, size_t len, size_t *n)
{
    if (len < 28 || ip[0] >> 4 != 4 || ip[9] != 17 || (ip[6] & 0x3f) || ip[7]) return NULL;        // (17: UDP)
    const size_t head = (ip[0] & 15) * 4, all = ip[2] << 8 | ip[3];
    if (head < 20 || all < head + 8 || all > len || link_be(ip + head + 4, 2) != all - head) return NULL;
    *n = all - head - 8;
    return link_packet_is(ip + head + 8, *n) ? ip + head + 8 : NULL;
}

// frames taken in; 0: another channel's, or not whole. tmp: LINK_PACKET_SAMPLES. at: this module's beat at the
// session's beat 0 (millionths), NULL: not known
static inline int link_packet_put(net_in_t *in, const uint8_t *p, size_t n, const uint8_t channel[8], int16_t *tmp, int *channels, const int64_t *at)
{
    // 20 header, 8 channel, 8 session, 4 number of chunks, the chunks (8 count, 2 frames, 8 beat, 8 tempo),
    // 1 codec, 4 rate, 1 channels, 2 bytes, the samples (16 bits, the high byte first)
    if (n < 40 || memcmp(p + 20, channel, 8) != 0) return 0;
    const uint32_t chunks = link_be(p + 36, 4);
    if (chunks == 0 || chunks > 40 || n < 40 + chunks * 26 + 8) return 0;
    const uint8_t *c = p + 40, *h = c + chunks * 26, *x = h + 8;
    const uint32_t rate = link_be(h + 1, 4), ch = h[5], bytes = link_be(h + 6, 2);
    uint32_t frames = 0;
    for (uint32_t i = 0; i < chunks; i++) frames += link_be(c + i * 26 + 8, 2);
    if (h[0] != 1 || ch < 1 || ch > 2 || bytes != frames * ch * 2 || bytes / 2 > LINK_PACKET_SAMPLES || (size_t)(x - p) + bytes != n) return 0;
    for (uint32_t i = 0; i < bytes / 2; i++) tmp[i] = (int16_t)(x[2 * i] << 8 | x[2 * i + 1]);
    for (uint32_t i = 0; i < chunks; i++, c += 26)
    {
        const uint32_t f = link_be(c + 8, 2);
        const int64_t beat = (int64_t)((uint64_t)link_be(c + 10, 4) << 32 | link_be(c + 14, 4)), per = (int64_t)((uint64_t)link_be(c + 18, 4) << 32 | link_be(c + 22, 4));
        if (at && per > 100000 && per < 6000000) net_in_beat(in, beat + *at, rate * (per * 1e-6f));       // (10 to 600 BPM)
        net_in_put(in, (uint64_t)link_be(c, 4) << 32 | link_be(c + 4, 4), tmp, f, ch, rate);
        tmp += f * ch;
    }
    *channels = ch;
    return frames;
}
