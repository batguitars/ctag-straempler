// net_in_test.c: packets of a sine, early and late, by a sender's clock of its own
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net_in.h"
#include "link_packet.h"

#define SIZE 32768
#define N 32
static int failed;
static void check(int ok, const char *what, double a, double b)
{
    printf("%s  %s (%.5g, %.5g)\n", ok ? "ok  " : "FAIL", what, a, b);
    failed += !ok;
}

static int16_t store[NET_IN_PIECES][2 * (NET_IN_PIECE + NET_IN_GUARD)], *const buf = store[0];     // (the short ones stay in the first)
static int16_t *piece[NET_IN_PIECES];
static net_in_t in;
static double sent, phase_l, phase_r;   // frames sent; the sines
static uint64_t number;
static double out_peak, out_step, least, most;
static int silent;

// secs of it: packets of `frames` at rate * (1 + ppm), held back by up to late ms in bursts; loses one in `lose`
static void run(double secs, double rate, double ppm, int frames, int channels, double late, int lose)
{
    int16_t x[2 * 600];
    static double t, due;
    static float wl, was2;
    const double t0 = t;
    double held = 0;
    out_peak = out_step = 0; least = 1e9; most = 0; silent = 0;
    while (t - t0 < secs)
    {
        if (late > 0 && t > held + 0.3) held = t + (rand() % 1000) * late / 1e6;
        while (due <= t && t >= held)
        {
            for (int i = 0; i < frames; i++)
            {
                const int16_t l = 16000 * sin(phase_l), r = 8000 * sin(phase_r);
                if (channels == 2) x[2 * i] = l, x[2 * i + 1] = r;
                else x[i] = l;
                phase_l = fmod(phase_l + 2 * M_PI * 440 / rate, 2 * M_PI);
                phase_r = fmod(phase_r + 2 * M_PI * 1000 / rate, 2 * M_PI);
            }
            if (!lose || rand() % lose) net_in_put(&in, number, x, frames, channels, rate);
            number++;
            sent += frames;
            due += frames / (rate * (1 + ppm * 1e-6));
        }
        float l[N], r[N];
        if (!net_in_get(&in, l, r, N)) silent++;
        const double have = atomic_load(&in.w) - atomic_load(&in.r);
        if (in.plays) { if (have < least) least = have; if (have > most) most = have; }
        for (int i = 0; i < N; i++)
        {
            out_peak = fmax(out_peak, fabs(l[i]));
            out_step = fmax(out_step, fabs(l[i] - 2 * wl + was2));      // (a click: the sine's bend is small)
            was2 = wl; wl = l[i];
        }
        t += N / 44100.0;
    }
}

static void begin(uint32_t target)
{
    net_in_init(&in, piece, SIZE / NET_IN_PIECE, target);
}

int main(void)
{
    const double bend = 0.4883 * pow(2 * M_PI * 440 / 44100, 2);
    srand(3);
    for (int i = 0; i < NET_IN_PIECES; i++) piece[i] = store[i];
    begin(11025);
    run(0.2, 44100, 0, 294, 2, 0, 0);
    check(silent > 200 && out_peak == 0, "silent while it fills up", silent, out_peak);
    run(1, 44100, 0, 294, 2, 0, 0);             // (it fades in)
    run(20, 44100, 0, 294, 2, 0, 0);
    check(in.gaps == 0 && fabs(out_peak - 0.4883) < 0.002 && out_step < 1.3 * bend, "a steady stream: the same sine, no click", out_peak, out_step / bend);
    for (int k = -1; k < 2; k += 2)
    {
        run(60, 44100, 150 * k, 294, 2, 120, 0);
        check(in.gaps == 0 && silent == 0 && least > 2000 && most < 20000 && out_step < 1.3 * bend, "another clock, up to 120 ms late: no gap, the store in its middle", least, most);
    }
    run(30, 44100, 0, 294, 2, 60, 200);
    check(in.lost > 3 && in.gaps == 0, "packets lost: something in their place, the rest on time", in.lost, in.gaps);
    const unsigned gaps = in.gaps;
    for (int i = 0; i < 700; i++) { float l[N], r[N]; net_in_get(&in, l, r, N); }       // 0.5 s without any
    check(in.gaps == gaps + 1 && !in.plays, "none for 0.5 s: one gap", in.gaps, in.plays);
    run(5, 44100, 0, 294, 2, 0, 0);
    check(in.gaps == gaps + 1 && in.plays && in.dropped == 0, "it goes on by itself", in.gaps, in.dropped);
    begin(11025);
    run(20, 48000, 40, 588, 1, 50, 0);
    check(in.gaps == 0 && fabs(out_peak - 0.4883) < 0.002, "48 kHz, mono", out_peak, least);
    begin(11025);
    run(3, 44100, 0, 294, 2, 0, 0);
    {
        int16_t x[588] = {0};
        for (int i = 0; i < 80; i++) net_in_put(&in, number++, x, 294, 2, 44100);       // 0.5 s that nobody took
        const unsigned g = in.gaps;
        float l[N], r[N];
        net_in_note(&in);
        net_in_get(&in, l, r, N);
        const unsigned have = atomic_load(&in.w) - atomic_load(&in.r);
        net_in_note(&in);
        check(have + N <= 11025 + 8 && have + N + 8 >= 11025 && in.gaps == g && in.plays, "a note after a pause: the newest sound", have, in.gaps);
    }
    begin(11025);
    for (int i = 0; i < 300; i++) { int16_t x[588] = {0}; net_in_put(&in, i, x, 294, 2, 44100); }
    check(in.dropped > 100 && atomic_load(&in.w) - atomic_load(&in.r) <= SIZE, "nobody takes it: the store does not run over", in.dropped, atomic_load(&in.w));
    {   // by the beats: a click on each beat of the sender, heard on the module's beats, `late` of them later.
        // Its sound card 150 ppm off, packets up to 60 ms late; the tempo goes from 120 to 90 at half the time
        static const struct { float beats, bpm, to; int late; float old, till; } cases[] = {{1, 120, 120, 1, 0, 0}, {2, 120, 120, 2, 0, 0}, {1, 120, 90, 1, 0, 0}, {1, 30, 30, 0, 0, 0}, {1, 300, 300, 1, 0, 0}, {1, 174, 174, 1, 0, 0},
                     {4, 120, 120, 4, 0, 0}, {4, 90, 90, 4, 0, 0}, {4, 41, 41, 4, 0, 0}, {4, 174, 120, 2, 0, 0}, {4, 125, 122, 4, 0, 0},
                     // from old to till (s) the packets have the beats of the 512 before, again and again (net_in.c, watch_beat)
                     {4, 90, 90, 4, 0.001f, 99}, {4, 90, 90, 4, 15, 99}, {4, 90, 90, 4, 12, 22}, {1, 120, 120, 1, 15, 99}, {4, 90, 60, 2, 10, 99}};
        for (int c = 0; c < 16; c++) {
            static double ring[512];
            for (int i = 0; i < 512; i++) ring[i] = 187.3 - (512 - i) * 125 * cases[c].bpm / 60 / 44100;
            static net_in_mark_t marks[NET_IN_MARKS];
            const double rate = 44100 * 1.00015;
            double at = 0, sent = 187.3, heard = 187.3;     // (round at 192: the beats go over it)
            double worst = 0, worst_start = 0;
            int clicks = 0, wrong = 0;
            uint64_t k = 0;
            const int pieces = cases[c].beats < 4 ? 8 : net_in_pieces(cases[c].beats, 44100 * 60 / cases[c].bpm);
            net_in_init(&in, piece, pieces, 11025);
            memset(marks, 0, sizeof(marks));
            net_in_by_beats(&in, marks, cases[c].beats);
            static struct { double due, beat; int16_t x[250]; uint64_t k; float per; } line[64];
            for (long f = 0; f < 40 * 44100L; f += N) {
                const double t = f / 44100.0;
                const float bpm = t < 20 ? cases[c].bpm : cases[c].to;
                while (at <= t) {           // the sender: 125 frames, sent when they were played
                    line[k % 64].due = at + 0.005 + (rand() % 1000) * 55e-6;
                    if (k && line[k % 64].due < line[(k - 1) % 64].due) line[k % 64].due = line[(k - 1) % 64].due;
                    if (!(cases[c].old > 0 && t >= cases[c].old - 0.01f && t < cases[c].till)) ring[k % 512] = sent;
                    line[k % 64].beat = ring[k % 512];
                    line[k % 64].k = k;
                    line[k % 64].per = rate * 60 / bpm;
                    for (int i = 0; i < 125; i++) {
                        const double b = sent + i * bpm / 60 / rate;
                        line[k % 64].x[2 * i] = line[k % 64].x[2 * i + 1] = floor(b) != floor(b - bpm / 60 / rate) ? 20000 : 0;
                    }
                    sent += 125 * bpm / 60 / rate;
                    at += 125 / rate;
                    k++;
                }
                static uint64_t given;
                if (f == 0) given = 0;
                for (; given < k && line[given % 64].due <= t; given++) {
                    net_in_beat(&in, (int64_t)(line[given % 64].beat * 1e6), line[given % 64].per);
                    net_in_put(&in, line[given % 64].k, line[given % 64].x, 125, 2, 44100);
                }
                float l[N], r[N];
                const double now = fmod(heard, 192);
                net_in_now(&in, (int)now, (float)(now - (int)now));
                net_in_get(&in, l, r, N);
                for (int i = 0; i < N; i++)
                    if (l[i] > 0.3f) {
                        double b = heard + i * bpm / 60 / 44100, off = (b - floor(b + 0.5)) * 60000 / bpm;
                        if (in.late == 0.5f) off = (b - 0.5 - floor(b)) * 60000 / bpm;
                        clicks++;
                        if ((t > 7 && t < 20) || t > 28) { if (fabs(off) > worst) worst = fabs(off); }
                        else if (fabs(off) > worst_start) worst_start = fabs(off);
                        wrong += (t > 7) && fabs(off) > 40;
                    }
                heard += N * bpm / 60 / 44100;
            }
            printf("      %g beats at %g to %g BPM: %d clicks, late %.1f, off %.2f ms at the most (%.1f while it begins), gaps %u\n", cases[c].beats, cases[c].bpm, cases[c].to, clicks, in.late, worst, worst_start, (unsigned)in.gaps);
            if (cases[c].old > 0) printf("      its beats old from %g to %g s; by its own at the end: %d\n", cases[c].old, cases[c].till, in.lost_beat);
            check(worst < (cases[c].old > 1 ? 10.0 : cases[c].old > 0 ? 65.0 : 1.0) && in.lost_beat == (cases[c].till > 40) && clicks > (cases[c].beats < 4 ? 38 : 34) * cases[c].to / 60 - 3 && in.gaps == 0 && in.late == (cases[c].late ? cases[c].late : 0.5f), "clicks on the beats, by the beats", worst, clicks);
        }
        const uint32_t w = atomic_load(&in.w);
        for (int i = 0; i < 2000; i++) { int16_t x[250] = {0}; net_in_put(&in, in.next, x, 125, 2, 44100); net_in_skip(&in); }
        check(in.dropped == 0 && atomic_load(&in.w) - w == 250000, "nobody listens: the oldest goes, nothing is refused", in.dropped, 0);
    }
    check(net_in_pieces(1, 22050) == 8 && net_in_holds(net_in_pieces(4, 29400), 4, 29400 * 1.03f) && net_in_pieces(4, 29400) == 16 && net_in_holds(15, 4, 29400) &&
          net_in_pieces(4, 1e6) == NET_IN_PIECES && net_in_holds(NET_IN_PIECES, 4, 44100 * 60 / 40.0f), "pieces for a bar at 90 BPM; at 40 there is room", net_in_pieces(4, 29400), net_in_pieces(4, 66150));
    {   // one packet of 125 lost, then three in a row, in a 220 Hz tone: no step where they were
        int16_t x[250];
        int worst = 0, quiet = 0;
        begin(1000);
        for (int k = 0; k < 60; k++) {
            for (int i = 0; i < 125; i++) x[2 * i] = x[2 * i + 1] = (int16_t)(16000 * sin(2 * M_PI * 220 * (k * 125 + i) / 44100));
            if (k != 20 && (k < 40 || k > 42)) net_in_put(&in, k, x, 125, 2, 44100);
        }
        for (int i = 1; i < 60 * 125; i++) {
            const int d = abs(buf[2 * i] - buf[2 * i - 2]);
            if (d > worst) worst = d;
            if (i > 20 * 125 && i < 21 * 125 && buf[2 * i] == 0) quiet++;
        }
        check(in.lost == 4 && atomic_load(&in.w) == 60 * 125 && worst < 900 && quiet < 5, "a lost packet is bridged without a step (a tone's own: 501)", worst, quiet);
    }
    {   // a message as Link's own encoder writes it (4.1.1): 2 chunks, 100 and 25 frames, 2 channels
        static const uint8_t head[] = {'c', 'h', 'n', 'n', 'l', 's', 'v', 1, 6, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 9, 9, 9, 9, 9, 9, 0, 0, 0, 2};
        static const uint8_t mid[] = {1, 0, 0, 0xac, 0x44, 2, 1, 0xf4};
        uint8_t m[40 + 52 + 8 + 500] = {0}, other[8] = {1, 2, 3, 4, 5, 6, 7, 9};
        int16_t tmp[LINK_PACKET_SAMPLES];
        int ch = 0, wrong = 0;
        memcpy(m, head, 40);
        m[43] = 1; m[47] = 2; m[49] = 100; m[40 + 29] = 1; m[40 + 33] = 3; m[40 + 35] = 25;
        memcpy(m + 92, mid, 8);
        for (int i = 0; i < 250; i++) { const int v = i * 131 - 16000; m[100 + 2 * i] = (uint8_t)(v >> 8); m[101 + 2 * i] = (uint8_t)v; }
        begin(1000);
        const int got = link_packet_put(&in, m, sizeof(m), head + 20, tmp, &ch, NULL);
        for (int i = 0; i < 250; i++) wrong += buf[i] != i * 131 - 16000;
        check(link_packet_is(m, sizeof(m)) && got == 125 && ch == 2 && wrong == 0 && in.next == 0x100000004ull && in.lost == 0 && atomic_load(&in.rate) == 44100, "Link's message: every sample in its place", got, wrong);
        int bad = link_packet_put(&in, m, sizeof(m), other, tmp, &ch, NULL);
        for (size_t n = 0; n < sizeof(m); n++) {        // (cut short: a copy of that size, the sanitizer sees a read beyond)
            uint8_t *cut = malloc(n + 1);
            memcpy(cut, m, n);
            uint8_t *end = realloc(cut, n ? n : 1);
            if (link_packet_is(end, n)) bad += link_packet_put(&in, end, n, head + 20, tmp, &ch, NULL);
            free(end);
        }
        for (int i = 36; i < 100; i++) {                // (one byte wrong: refused, or taken without harm)
            uint8_t w[sizeof(m)];
            memcpy(w, m, sizeof(m));
            w[i] = 0xff;
            link_packet_put(&in, w, sizeof(m), head + 20, tmp, &ch, NULL);
        }
        check(bad == 0 && atomic_load(&in.w) - atomic_load(&in.r) <= SIZE, "another channel's, cut short, a wrong byte: nothing taken, nothing broken", bad, 0);
        // the same in an IPv4 packet, as lwIP shows it: found; anything else is left to its socket
        enum { ALL = 28 + sizeof(m) };
        uint8_t ip[ALL] = {0x45, 0, ALL >> 8, ALL & 255, 1, 2, 0x40, 0, 64, 17, [24] = (ALL - 20) >> 8, [25] = (ALL - 20) & 255};
        memcpy(ip + 28, m, sizeof(m));
        size_t n = 0;
        const bool found = link_packet_ip(ip, ALL, &n) == ip + 28 && n == sizeof(m);
        const struct { int at; uint8_t is; } not_it[] = {{0, 0x65}, {0, 0x44}, {0, 0x4f}, {9, 6}, {9, 1}, {6, 0x20}, {7, 1}, {2, 0xff}, {2, 0}, {25, 9}, {28, 'x'}, {35, 2}, {36, 1}};
        int taken = 0;
        for (size_t i = 0; i < sizeof(not_it) / sizeof(not_it[0]); i++) {
            const uint8_t was = ip[not_it[i].at];
            ip[not_it[i].at] = not_it[i].is;
            taken += link_packet_ip(ip, ALL, &n) != NULL;
            ip[not_it[i].at] = was;
        }
        for (size_t k = 0; k < ALL; k++) {              // (cut short)
            uint8_t *cut = malloc(k + 1), *end;
            memcpy(cut, ip, k);
            end = realloc(cut, k ? k : 1);
            taken += link_packet_ip(end, k, &n) != NULL;
            free(end);
        }
        check(found && taken == 0, "the sound in an IP packet: found; TCP, parts, other messages, cut short: left alone", found, taken);
    }
    return failed != 0;
}
