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

// The alerts of weather radio (NOAA, #800) in FM audio (8 kHz, the discriminator's, aprs_radio.c): the SAME messages
// (NWSI 10-1712: AFSK 520.83 bit/s, 1562.5 Hz = 0, 2083.3 Hz = 1, each header sent three times) and the alarm tone.
// No hardware: it builds on a PC too
#ifndef DM32_SAME_DEMOD_H
#define DM32_SAME_DEMOD_H

#include <stdbool.h>
#include <stdint.h>

#define SAME_HEADER_MAX 252 // "ZCZC-ORG-EEE" + 31 areas of 7 + "+TTTT-JJJHHMM-LLLLLLLL-"
#define SAME_AREAS_MAX  31
#define SAME_SPAN       15 // the tone filters: samples, a bit is 15.36
#define SAME_COPIES     3

typedef struct {
    char text[SAME_HEADER_MAX + 1]; // the whole header, "ZCZC-..."
    char originator[4];             // "WXR"
    char event[4];                  // "TOR"
    char from[9];                   // "KCLE/NWS"
    uint8_t areas;                  // how many, at text[13 + 7 * i] (6 characters each)
    uint8_t copies;                 // how many of the three came
    uint16_t valid_min;             // from its issue on
    uint16_t day;                   // of the year, 1 .. 366, UTC
    uint16_t minute;                // of the day, UTC
} same_message_t;

typedef struct {
    void (*heard)(const same_message_t *m); // a header, once for its three copies
    void (*ended)(void);                    // NNNN, the end of the message: once for each copy

    // the tone filters
    int32_t dc;
    uint8_t phase0, phase1; // of 128 and of 96
    uint8_t at;
    int16_t product[SAME_SPAN][4];
    int32_t sum[4];
    // the bits
    uint32_t clock;  // Q32 of a bit
    int64_t soft;    // the last sample's decision value
    int64_t in_bit;  // the bit's, summed
    uint64_t bits;   // the last 64, the newest on top (sent least significant first)
    uint8_t bit_n;
    // the copies
    bool receiving;
    uint8_t copy;    // the one coming
    uint16_t length; // its characters so far
    uint32_t idle;   // samples since the last copy
    uint16_t lengths[SAME_COPIES];
    char copies[SAME_COPIES][SAME_HEADER_MAX];
    same_message_t message;
} same_demod_t;

void same_demod_init(same_demod_t *d, void (*heard)(const same_message_t *m), void (*ended)(void));
void same_demod_samples(same_demod_t *d, const int16_t *x, int n);

// A steady tone: the alarm's 1050 Hz, a repeater's 1750 Hz
typedef struct {
    uint16_t n;     // the window
    int32_t coef;   // 2 cos(2 pi f / 8000), Q12
    int32_t dc;
    int32_t s1, s2;
    int64_t energy;
    uint16_t at;
    uint8_t windows; // with the tone, in a row
} tone_detect_t;

void tone_detect_init(tone_detect_t *t, uint16_t hz); // 1050 or 1750
void tone_detect_samples(tone_detect_t *t, const int16_t *x, int n);
uint32_t tone_detect_ms(const tone_detect_t *t); // how long it has been there, up to 255 windows; 0: not there

#endif
