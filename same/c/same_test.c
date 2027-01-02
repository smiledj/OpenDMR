/*
 * Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
 *
 * Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
 * following conditions are met:
 *
 * 1. Redistributions of source code must retain the above copyright notice, this list of conditions and the following
 *    disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and the
 *    following disclaimer in the documentation and/or other materials provided with the distribution.
 *
 * 3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or promote
 *    products derived from this software without specific prior written permission.
 *
 * 4. Use of this source code or binary releases for commercial purposes is strictly forbidden without the written
 *    permission of the copyright holder. This includes, without limitation, incorporation in a commercial product or
 *    incorporation into a product or project which allows commercial use.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDER AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
 * INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 * DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

// src/services/same_demod.c on synthetic FM audio: the weather radio's headers and tones made here, clean, in noise,
// off in rate and level, with and without pre-emphasis; speech-like sound and noise must give nothing
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "same_demod.h"

#define RATE 8000.0
#define PI   3.14159265358979323846
#define MOST (8000 * 60)

static int16_t audio[MOST];
static int length;
static double phase, next_sample; // the bits' edges aren't on samples
static double level = 9000, noise = 0, emphasis = 1.33, rate = 1.0, hum = 0;
static int failures;
static same_message_t last;
static int heard_n, ended_n;

static double gauss(void)
{
    double u = (rand() + 1.0) / (RAND_MAX + 2.0), v = (rand() + 1.0) / (RAND_MAX + 2.0);

    return sqrt(-2 * log(u)) * cos(2 * PI * v);
}

static void put(double v)
{
    v += (noise * gauss()) + (hum * sin(2 * PI * 100.0 * length / RATE)) + 300;
    v = (v > 32767) ? 32767 : ((v < -32768) ? -32768 : v);
    if (length < MOST) {
        audio[length++] = (int16_t)v;
    }
}

static void tone(double hz, double seconds, double amplitude)
{
    for (int i = 0; i < (int)(seconds * RATE); i++) {
        phase += 2 * PI * hz / RATE;
        put(amplitude * sin(phase));
    }
}

static void data(const char *text, int flip) // flip: one bit in so many wrong
{
    char all[300];
    int n = 16 + (int)strlen(text);
    double t = next_sample;

    memset(all, 0xAB, 16);
    strcpy(&all[16], text);
    for (int i = 0; i < (n * 8); i++) {
        int one = (all[i / 8] >> (i % 8)) & 1;

        if ((flip != 0) && ((rand() % flip) == 0)) {
            one = !one;
        }
        for (t += 15.36 / rate; t >= 1; t -= 1) {
            phase += 2 * PI * (one ? 2083.33 : 1562.5) / RATE;
            put(level * (one ? emphasis : 1) * sin(phase));
        }
    }
    next_sample = t;
}

static void message(const char *text, int flip)
{
    tone(0, 0.5, 0);
    for (int i = 0; i < 3; i++) {
        data(text, flip);
        tone(0, 1.0, 0);
    }
}

static void end(void)
{
    for (int i = 0; i < 3; i++) {
        data("NNNN", 0);
        tone(0, 1.0, 0);
    }
}

static void on_heard(const same_message_t *m)
{
    last = *m;
    heard_n++;
}

static void on_ended(void)
{
    ended_n++;
}

static void run(void)
{
    static same_demod_t d;

    heard_n = ended_n = 0;
    memset(&last, 0, sizeof(last));
    same_demod_init(&d, on_heard, on_ended);
    for (int i = 0; i < length; i += 8) {
        same_demod_samples(&d, &audio[i], ((length - i) < 8) ? (length - i) : 8);
    }
    length = 0;
}

static uint32_t tone_longest(uint16_t hz) // ms
{
    static tone_detect_t t;
    uint32_t most = 0;

    tone_detect_init(&t, hz);
    for (int i = 0; i < length; i += 8) {
        tone_detect_samples(&t, &audio[i], ((length - i) < 8) ? (length - i) : 8);
        most = (tone_detect_ms(&t) > most) ? tone_detect_ms(&t) : most;
    }
    length = 0;
    return most;
}

static void check(int ok, const char *what)
{
    if (!ok) {
        failures++;
        printf("FAILED: %s\n", what);
    }
}

static void normal(void)
{
    level = 9000;
    noise = 0;
    emphasis = 1.33;
    rate = 1.0;
    hum = 0;
}

static const char TORNADO[] = "ZCZC-WXR-TOR-039173-039051-139069+0030-1591829-KCLE/NWS-"; // NWSI 10-1712 A.3.1

static int right(const char *text)
{
    return (heard_n == 1) && (strcmp(last.text, text) == 0);
}

// Noise: how many of 10 messages come out right
static int of_ten(double snr_db)
{
    int good = 0;

    noise = level / sqrt(2) / pow(10, snr_db / 20);
    for (int i = 0; i < 10; i++) {
        message(TORNADO, 0);
        tone(0, 1.5, 0);
        run();
        good += right(TORNADO);
    }
    normal();
    return good;
}

int main(void)
{
    char longest[300];
    char name[64];

    srand(1);
    message(TORNADO, 0);
    tone(1050, 8, 9000);
    tone(400, 2, 4000);
    end();
    run();
    check(right(TORNADO) && (ended_n == 3), "a message and its end");
    check((strcmp(last.event, "TOR") == 0) && (strcmp(last.originator, "WXR") == 0) &&
              (strcmp(last.from, "KCLE/NWS") == 0) && (last.areas == 3) && (last.valid_min == 30) && (last.day == 159) &&
              (last.minute == ((18 * 60) + 29)) && (last.copies == 3), "its fields");

    strcpy(longest, "ZCZC-CIV-CEM");
    for (int i = 0; i < 31; i++) {
        sprintf(&longest[strlen(longest)], "-%06d", 39001 + i);
    }
    strcat(longest, "+0600-3662359-WDAF/FM -");
    message(longest, 0);
    run();
    check(right(longest) && (last.areas == 31) && (strcmp(last.from, "WDAF/FM") == 0), "31 areas");

    for (int k = -1; k <= 1; k += 2) { // the clock
        rate = 1 + (k * 0.003);
        message(longest, 0);
        run();
        snprintf(name, sizeof(name), "the rate %+.1f %%", k * 0.3);
        check(right(longest), name);
    }
    normal();
    static const double LEVELS[] = {300, 2000, 24000};
    for (int k = 0; k < 3; k++) {
        level = LEVELS[k];
        message(TORNADO, 0);
        run();
        snprintf(name, sizeof(name), "the level %.0f", level);
        check(right(TORNADO), name);
    }
    normal();
    emphasis = 1;
    message(TORNADO, 0);
    run();
    check(right(TORNADO), "no pre-emphasis");
    normal();
    hum = 3000;
    message(TORNADO, 0);
    run();
    check(right(TORNADO), "a sub-audible tone under it");
    normal();

    data(TORNADO, 0); // one copy only
    tone(0, 3, 0);
    run();
    check(right(TORNADO) && (last.copies == 1), "a single copy");

    int good = 0, wrong = 0;
    for (int i = 0; i < 20; i++) { // 1 bit in 200 wrong: ~2 in each copy, none of them right alone
        message(TORNADO, 200);
        tone(0, 1.5, 0);
        run();
        good += right(TORNADO);
        wrong += (heard_n != 0) && !right(TORNADO);
    }
    printf("1 bit in 200 wrong: %d of 20 right, %d wrong\n", good, wrong);
    check(good >= 17, "wrong bits, two of three copies");

    for (int snr = 12; snr >= 0; snr -= 3) {
        good = of_ten(snr);
        printf("SNR %d dB (4 kHz): %d of 10\n", snr, good);
        check((snr < 6) || (good >= 9), "noise");
    }

    noise = 8000;
    tone(0, 59, 0);
    run();
    check((heard_n == 0) && (ended_n == 0), "noise only");
    normal();

    // the tones
    tone(1050, 1, 9000);
    check(tone_longest(1050) >= 900, "1050 Hz");
    tone(1053.2, 1, 9000);
    check(tone_longest(1050) >= 900, "1050 Hz + 0.3 %");
    noise = 6400; // 0 dB
    tone(1050, 2, 9000);
    printf("1050 Hz at 0 dB: %u ms of 2000\n", (unsigned)tone_longest(1050));
    noise = 4000;
    tone(1050, 2, 9000);
    check(tone_longest(1050) >= 1500, "1050 Hz in noise");
    normal();
    tone(1000, 2, 9000);
    check(tone_longest(1050) == 0, "not 1000 Hz");
    static const double BURST[] = {1730, 1750, 1770};
    for (int k = 0; k < 3; k++) {
        tone(BURST[k], 0.5, 9000);
        snprintf(name, sizeof(name), "%.0f Hz as 1750", BURST[k]);
        check(tone_longest(1750) >= 400, name);
    }
    tone(1050, 2, 9000);
    check(tone_longest(1750) == 0, "1050 Hz isn't 1750");
    message(TORNADO, 0);
    check(tone_longest(1050) < 100, "the data isn't 1050 Hz");
    noise = 8000;
    tone(0, 59, 0);
    check(tone_longest(1050) == 0, "noise isn't 1050 Hz");
    normal();
    // a voice: a pitch gliding, its harmonics
    for (int i = 0; i < (8000 * 50); i++) {
        double f0 = 140 + (60 * sin(2 * PI * 0.7 * i / RATE)), v = 0;

        phase += 2 * PI * f0 / RATE;
        for (int h = 1; h < 20; h++) {
            v += sin(h * phase) / h;
        }
        put(5000 * v * (0.5 + (0.5 * sin(2 * PI * 3 * i / RATE))));
    }
    check(tone_longest(1050) < 100, "a voice isn't 1050 Hz");

    printf("%s\n", (failures == 0) ? "OK" : "FAILED");
    return (failures == 0) ? 0 : 1;
}
