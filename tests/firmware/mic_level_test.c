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

// The automatic level of the digital modes' mic (mic_level.c) on a synthetic voice: 0.4 s of a 400 Hz buzz (over the
// bass filter), 0.1 s pause, over and over, with noise under it. It has no soft syllables, so it comes out at TARGET
// itself, -16.9 dBFS (real speech at about -19). Each case goes on from the one before, as transmissions do
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "mic_level.h"

static int failed;

static double noise_sample(void)
{
    static uint32_t r = 1;

    r = (r * 1664525u) + 1013904223u;
    return ((double)(r >> 16) / 32768.0) - 1.0; // -1 .. 1
}

static double dbfs(double squares, int n)
{
    return 10 * log10((squares / n / (32768.0 * 32768.0)) + 1e-12);
}

// The voice at voice_db and the noise at noise_db (RMS dBFS; -200: none) for `seconds`; out: the level of the last
// second's voice (or of its noise with no voice), and the highest sample of the whole
static double run(double voice_db, double noise_db, int seconds, uint8_t setting, int *peak)
{
    double v = 32768 * pow(10, voice_db / 20) / 0.527, z = 32768 * pow(10, noise_db / 20) * sqrt(3), squares = 0;
    int n = 0;

    *peak = 0;
    for (int b = 0; b < seconds * 100; b++) {
        int16_t x[MIC_LEVEL_BLOCK];
        int on = (voice_db > -199) && ((b % 50) < 40);

        for (int i = 0; i < MIC_LEVEL_BLOCK; i++) {
            double t = ((b * MIC_LEVEL_BLOCK) + i) / 8000.0, s = 0;

            for (int h = 1; on && (h <= 4); h++) {
                s += sin(2 * 3.14159265 * 400 * h * t) / (1 << (h - 1)) * 0.646;
            }
            s = (s * v) + (z * noise_sample()) + 200; // the codec's DC
            x[i] = (int16_t)((s > 32767) ? 32767 : ((s < -32768) ? -32768 : s));
        }
        mic_level_block(x, setting);
        double sum = 0, sq = 0;

        for (int i = 0; i < MIC_LEVEL_BLOCK; i++) {
            sum += x[i];
            sq += (double)x[i] * x[i];
            *peak = (abs(x[i]) > *peak) ? abs(x[i]) : *peak;
        }
        if ((b >= (seconds - 1) * 100) && (on || (voice_db < -199))) {
            squares += sq - (sum * sum / MIC_LEVEL_BLOCK);
            n += MIC_LEVEL_BLOCK;
        }
    }
    return dbfs(squares, n);
}

// A tone of a second: the level of its second half
static double hum(double hz, double db)
{
    double v = 32768 * pow(10, db / 20) * sqrt(2), squares = 0;

    for (int b = 0; b < 100; b++) {
        int16_t x[MIC_LEVEL_BLOCK];

        for (int i = 0; i < MIC_LEVEL_BLOCK; i++) {
            x[i] = (int16_t)(v * sin(2 * 3.14159265 * hz * ((b * MIC_LEVEL_BLOCK) + i) / 8000));
        }
        mic_level_block(x, MIC_LEVEL_NORMAL);
        for (int i = 0; (b >= 50) && (i < MIC_LEVEL_BLOCK); i++) {
            squares += (double)x[i] * x[i];
        }
    }
    return dbfs(squares, 50 * MIC_LEVEL_BLOCK);
}

// One word (its level comes out), then a pause
static double word(double db)
{
    double v = 32768 * pow(10, db / 20) * sqrt(2), squares = 0;

    for (int b = 0; b < 80; b++) {
        int16_t x[MIC_LEVEL_BLOCK];

        for (int i = 0; i < MIC_LEVEL_BLOCK; i++) {
            x[i] = (int16_t)((b < 30) ? (v * sin(2 * 3.14159265 * 400 * ((b * MIC_LEVEL_BLOCK) + i) / 8000)) : 0);
        }
        mic_level_block(x, MIC_LEVEL_NORMAL);
        for (int i = 0; (b < 30) && (i < MIC_LEVEL_BLOCK); i++) {
            squares += (double)x[i] * x[i];
        }
    }
    return dbfs(squares, 30 * MIC_LEVEL_BLOCK);
}

// SSB's gain (dB, the setting 16) at the end of `seconds` of the voice or of the noise alone
static double ssb_gain(double voice_db, double noise_db, int seconds)
{
    double v = 32768 * pow(10, voice_db / 20) * sqrt(2), z = 32768 * pow(10, noise_db / 20) * sqrt(3);
    int32_t gain = 0;

    for (int b = 0; b < seconds * 100; b++) {
        int16_t x[MIC_LEVEL_BLOCK];

        for (int i = 0; i < MIC_LEVEL_BLOCK; i++) {
            double t = ((b * MIC_LEVEL_BLOCK) + i) / 8000.0;

            x[i] = (int16_t)((((b % 50) < 40) ? (v * sin(2 * 3.14159265 * 400 * t)) : 0) + (z * noise_sample()) + 200);
        }
        gain = mic_level_follow(x, MIC_LEVEL_NORMAL);
    }
    return 20 * log10(gain / 256.0);
}

static void check(const char *what, double got, double low, double high)
{
    int ok = (got >= low) && (got <= high);

    printf("%-44s %7.1f (%.1f .. %.1f) %s\n", what, got, low, high, ok ? "ok" : "FAILED");
    failed += !ok;
}

int main(void)
{
    int peak;

    check("the room's noise at first, -50", run(-200, -50, 3, 16, &peak), -51, -49);
    check("usual voice, -20", run(-20, -60, 5, 16, &peak), -18, -15);
    check("loud, -12", run(-12, -60, 5, 16, &peak), -18, -15);
    check("  its highest sample", peak, 0, 29200);
    check("quiet, -28, after 8 s without a real pause", run(-28, -60, 8, 16, &peak), -24, -16);
    check("the noise after it, -60: not brought up", run(-200, -60, 3, 16, &peak), -61, -59);
    check("very quiet, -36: 10 dB at most", run(-36, -65, 8, 16, &peak), -27, -25);
    check("far away, -52: as it is", run(-52, -70, 8, 16, &peak), -53, -51);
    check("loud at once after it, -12: no clipping", (run(-12, -60, 5, 16, &peak), peak), 0, 29200);
    check("setting 10: 6 dB less", run(-20, -60, 8, 10, &peak), -25, -21);
    check("setting 20: 4 dB more", run(-20, -60, 8, 20, &peak), -14, -11);
    // the mouth to the mic and away again, one word of 0.3 s at a time, 0.5 s between them: even from the second word
    static const int voice[] = {-26, -26, -26, -6, -6, -6, -26, -26, -26};
    for (int i = 0; i < 9; i++) {
        char what[48];

        snprintf(what, sizeof(what), "word %d at %d", i + 1, voice[i]);
        check(what, word(voice[i]), ((i % 3) == 0) ? -23 : -18, ((i % 3) == 0) ? -14 : -15);
    }
    check("silence (the DC under a moving gain)", run(-200, -200, 1, 16, &peak), -200, -70);
    check("bass, 60 Hz at -20: 15 dB off at least", hum(60, -20), -80, -34); // 25 dB, and the gain of 10
    mic_level_start();
    check("SSB: a quiet voice, -26", ssb_gain(-26, -60, 10), 9, 10.1);
    check("SSB: in the pause after it, as it was", ssb_gain(-200, -60, 3), 9, 10.1);
    mic_level_start();
    check("SSB: the next key, as it was", ssb_gain(-200, -60, 1), 9, 10.1);
    check("SSB: a loud voice, left to the limiter", ssb_gain(-8, -60, 4), -0.1, 0.1);
    printf(failed ? "%d failed\n" : "all passed\n", failed);
    return failed != 0;
}
