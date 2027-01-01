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

/*
 * OpenDMR: the automatic level of the digital modes' mic (mic_level.h), before their voice encoders, and SSB's gain.
 *
 * A fixed gain suits one voice at one distance (#673 too loud, #853 too quiet). An IC-705 sends D-STAR speech at about
 * -19 dBFS (RMS of the decoded speech, its pauses left out) whether it gets it at -18 or at -40 dBFS (2026-12-31); five
 * stations on BrandMeister were at -21.7 dBFS on average (2026-12-22).
 *
 * First the bass goes: close to the mouth most of the power was under 300 Hz, where a small speaker plays nothing, and
 * the speech over 300 Hz was 8 dB under the IC-705's, which sends none of that bass (2026-12-31).
 *
 * The speech's mean power is followed over the blocks that are speech: well over the background noise, itself the power
 * of the quietest blocks. After a pause the first 0.15 s of speech set the level quickly, so a radio brought close to
 * the mouth or held away is even from the first or second word; within a phrase it moves slowly and the stresses stay.
 * Very quiet sounds (the room, a voice far away) are not brought up: they never raise the gain, it is 10 dB at most,
 * and in a pause it goes back to 1. The gain changes within a block in a straight line; only a block that would clip
 * gets less at once.
 */

#include "mic_level.h"
#include <stdbool.h>

// The bass off: a Butterworth high-pass at 250 Hz, 1 / 16384 (b0, -2 b0, b0; a1, a2)
#define HP_B0    14259
#define HP_A1    (-28242)
#define HP_A2    12412
#define HP_SHIFT 14
#define HP_FINE  4 // the output kept in 1 / 16

#define GAIN_ONE    256
#define GAIN_MAX    810 // 10 dB
#define GAIN_MIN    (GAIN_ONE / 10)
#define PEAK_MAX    29000
#define TARGET      22000000 // the speech's loud part; the whole at about -19 dBFS, as an IC-705's
#define TARGET_SSB  44000000 // 3 dB more: its peaks near the limiter's top (ssb_tx.c LEVEL_TOP)
#define SPEECH_MIN  17000    // -48 dBFS: never speech below
#define NOISE_RATIO 8        // speech is 9 dB over the noise
#define NOISE_FIRST 2000
#define ONSET       15  // blocks of speech after a pause that set the level: the divisors of the difference a block
#define ONSET_LOUDER_DIV  2
#define ONSET_QUIETER_DIV 4
#define LOUDER_DIV  16  // then: a louder voice within some 0.2 s
#define QUIETER_DIV 256 // a quieter one at up to 1.7 dB a second of speech
#define NOISE_DOWN  4
#define NOISE_UP    256 // 1.7 dB a second
#define PAUSE       20  // blocks without speech: a pause. The gain goes back to 1 ...
#define PAUSE_DIV   8   // ... by this part of the difference a block

volatile uint16_t mic_level_gain = GAIN_ONE;
static uint32_t speech = TARGET;
static uint32_t noise = NOISE_FIRST;
static int32_t hp_x1, hp_x2, hp_y1, hp_y2;
static int32_t gain_now = GAIN_ONE;  // at the last block's end, the setting in
static int32_t gain_auto = GAIN_ONE; // ... without it
static uint8_t quiet = PAUSE;        // blocks since the last speech, PAUSE at most
static uint8_t onset;                // blocks of speech left that set the level
static bool first;                   // mic_level_start(): the filter starts on the mic's DC

static int32_t high_pass(int32_t x)
{
    int64_t sum = ((int64_t)HP_B0 * (x - (2 * hp_x1) + hp_x2)) << HP_FINE;
    int32_t y = (int32_t)((sum - ((int64_t)HP_A1 * hp_y1) - ((int64_t)HP_A2 * hp_y2)) >> HP_SHIFT);

    hp_x2 = hp_x1;
    hp_x1 = x;
    hp_y2 = hp_y1;
    hp_y1 = y;
    y >>= HP_FINE;
    return (y > 32767) ? 32767 : ((y < -32768) ? -32768 : y);
}

// 10^(1/20) a dB, 1 / 4096
static int32_t with_setting(int32_t gain, int db)
{
    for (; db > 0; db--) {
        gain = ((gain * 4596) + 2048) >> 12;
    }
    for (; db < 0; db++) {
        gain = ((gain * 3651) + 2048) >> 12;
    }
    return (gain > 0) ? gain : 1;
}

static uint32_t root(uint32_t v)
{
    uint32_t r = 0;

    for (uint32_t bit = 1UL << 15; bit != 0; bit >>= 1) {
        if (((r | bit) * (r | bit)) <= v) {
            r |= bit;
        }
    }
    return r;
}

// The speech's and the noise's power, from a block's; quick: the first words after a pause set the level at once
static void follow(uint32_t power, bool quick)
{
    if (power < noise) {
        noise -= (noise - power) / NOISE_DOWN;
    } else {
        noise += (noise / NOISE_UP) + 1;
    }
    if ((power < SPEECH_MIN) || ((power / NOISE_RATIO) < noise)) {
        quiet += (quiet < PAUSE);
        return;
    }
    if (quick && (quiet == PAUSE)) {
        onset = ONSET;
    }
    quiet = 0;
    if (power > speech) {
        speech += (power - speech) / ((onset > 0) ? ONSET_LOUDER_DIV : LOUDER_DIV);
    } else {
        speech -= (speech - power) / ((onset > 0) ? ONSET_QUIETER_DIV : QUIETER_DIV);
    }
    onset -= (onset > 0);
}

// The gain that brings the speech to `target`: the root of target / speech in 1 / 256
static int32_t gain_for(uint32_t target)
{
    int32_t gain = (int32_t)root((uint32_t)(((uint64_t)target << 16) / ((speech > 0) ? speech : 1)));

    return (gain > GAIN_MAX) ? GAIN_MAX : ((gain < GAIN_MIN) ? GAIN_MIN : gain);
}

void mic_level_start(void)
{
    first = true;
}

int32_t mic_level_follow(const int16_t x[MIC_LEVEL_BLOCK], uint8_t setting)
{
    uint64_t squares = 0;

    if (first) { // or the step to it is taken for speech
        hp_x1 = hp_x2 = x[0];
        hp_y1 = hp_y2 = 0;
        first = false;
    }
    for (int i = 0; i < MIC_LEVEL_BLOCK; i++) {
        int32_t s = high_pass(x[i]);

        squares += (uint32_t)(s * s);
    }
    follow((uint32_t)(squares / MIC_LEVEL_BLOCK), false);

    int32_t gain = gain_for(TARGET_SSB);

    gain = (gain > GAIN_ONE) ? gain : GAIN_ONE;
    mic_level_gain = (uint16_t)gain;
    return with_setting(gain, (int)setting - MIC_LEVEL_NORMAL);
}

void mic_level_block(int16_t x[MIC_LEVEL_BLOCK], uint8_t setting)
{
    int32_t peak = 0;
    uint64_t squares = 0;

    for (int i = 0; i < MIC_LEVEL_BLOCK; i++) {
        int32_t s = high_pass(x[i]), m = (s < 0) ? -s : s;

        x[i] = (int16_t)s;
        squares += (uint32_t)(s * s);
        peak = (m > peak) ? m : peak;
    }
    follow((uint32_t)(squares / MIC_LEVEL_BLOCK), true);

    int32_t gain = gain_for(TARGET);

    if ((quiet == PAUSE) && (gain > GAIN_ONE)) {
        gain = gain_auto - ((gain_auto - GAIN_ONE) / PAUSE_DIV);
    }
    gain_auto = gain;
    mic_level_gain = (uint16_t)gain;

    int32_t from = gain_now, to = with_setting(gain, (int)setting - MIC_LEVEL_NORMAL);
    int32_t most = (peak > 0) ? ((PEAK_MAX * GAIN_ONE) / peak) : INT32_MAX;

    from = (from > most) ? most : from;
    to = (to > most) ? most : to;
    for (int i = 0; i < MIC_LEVEL_BLOCK; i++) {
        x[i] = (int16_t)((x[i] * (from + (((to - from) * (i + 1)) / MIC_LEVEL_BLOCK))) / GAIN_ONE);
    }
    gain_now = to;
}
