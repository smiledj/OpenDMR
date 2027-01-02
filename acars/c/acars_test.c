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

// PC test of src/services/acars_demod.c: frames received off the air (public ones) made into audio again, with either
// polarity, clocks apart, noise, wrong bits. Exit 1: a check failed.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "acars_demod.h"

#define PRE_KEY 200 // bits

static const uint8_t LINK_TEST[] = {0x45, 0xAE, 0x4C, 0xCE, 0xAD, 0xC4, 0xD9, 0xD9, 0x15, 0x51, 0xB0, 0xB6, 0x02, 0xD3,
                                    0x34, 0x37, 0xC1, 0xC4, 0xD9, 0xB0, 0x38, 0xB3, 0x4A, 0x83, 0x2C, 0x5E};
static const uint8_t UPLINK[] = {0xF8, 0xAE, 0x4C, 0xCE, 0xAD, 0xC4, 0xD9, 0xD9,
                                 0xB5, 0xDF, 0x7F, 0xC1, 0x83, 0x33, 0x7C};
static const uint8_t RESPONSE[] = {0x32, 0xAE, 0xC7, 0xAD, 0xC4, 0xC2, 0x43, 0xCB, 0x57, 0xDF, 0x7F, 0xB0, 0x02, 0xD3,
                                   0xB6, 0x34, 0xC1, 0xC2, 0xC1, 0xB0, 0xB3, 0x31, 0x54, 0x83, 0xCA, 0x9F};

static acars_demod demod;
static acars_message_t last;
static int received;
static int failed;

static void on_message(void *ctx, const acars_message_t *m)
{
    (void)ctx;
    last = *m;
    received++;
}

static void check(bool ok, const char *what)
{
    if (!ok) {
        printf("FAILED: %s\n", what);
        failed++;
    }
}

static double noise(void) // of variance 1
{
    double u = (rand() + 1.0) / (RAND_MAX + 2.0);
    double v = (rand() + 1.0) / (RAND_MAX + 2.0);

    return sqrt(-2.0 * log(u)) * cos(6.283185307 * v);
}

typedef struct {
    double level;    // the tone's amplitude (negative: turned over)
    double clock;    // the sender's bit rate, times
    double sigma;    // the noise's
    double dc;
} air_t;

static void feed(double v, const air_t *air)
{
    v += air->dc + (air->sigma * noise());
    int16_t s = (int16_t)((v > 32767) ? 32767 : ((v < -32768) ? -32768 : lrint(v)));

    acars_demod_samples(&demod, &s, 1);
}

// The frame (mode to the check sum) sent; wrong: a bit turned over after the coding (-1: none), another
static void send(const uint8_t *frame, int n, const air_t *air, int wrong, int wrong2)
{
    static const uint8_t START[] = {0xAB, 0x2A, 0x16, 0x16, 0x01};
    static uint8_t bits[PRE_KEY + ((sizeof(START) + ACARS_FRAME_MAX + 1) * 8)];
    int count = 0;

    for (int i = 0; i < PRE_KEY; i++) {
        bits[count++] = 1;
    }
    for (int i = 0; i < (int)(sizeof(START) * 8); i++) {
        bits[count++] = (START[i / 8] >> (i % 8)) & 1;
    }
    for (int i = 0; i < (n * 8); i++) {
        bits[count++] = ((frame[i / 8] >> (i % 8)) & 1) ^ ((i == wrong) || (i == wrong2));
    }
    for (int i = 0; i < 8; i++) {
        bits[count++] = (0x7F >> i) & 1;
    }

    double step = 2400.0 * air->clock / ACARS_RATE;
    double at = 0.37 * step; // bits

    for (int i = 0; i < 700; i++) {
        feed(0, air);
    }
    for (; at < count; at += step) {
        int k = (int)at;
        int before = (k > 0) ? bits[k - 1] : 1;
        double turns = (bits[k] == before) ? 2.0 : 1.0;

        feed(air->level * sin(3.14159265358979 * (before + (turns * (at - k)))), air);
    }
    for (int i = 0; i < 700; i++) {
        feed(0, air);
    }
}

static int frame_of(uint8_t *frame, const char *text) // a downlink with the text
{
    int n = (int)sizeof(LINK_TEST) - 3;

    memcpy(frame, LINK_TEST, (size_t)n);
    for (; *text; text++) {
        uint8_t c = (uint8_t)*text;
        int ones = 0;

        for (int i = 0; i < 7; i++) {
            ones += (c >> i) & 1;
        }
        frame[n++] = (uint8_t)(c | ((ones & 1) ? 0 : 0x80));
    }
    frame[n++] = 0x83;

    uint16_t crc = acars_crc(frame, n);
    frame[n++] = (uint8_t)crc;
    frame[n++] = (uint8_t)(crc >> 8);
    return n;
}

int main(void)
{
    static uint8_t frame[ACARS_FRAME_MAX + 8];
    const air_t clean = {8000, 1.0, 0, 0};

    check(acars_crc((const uint8_t *)"123456789", 9) == 0x2189, "the check sum's own test value");

    acars_demod_init(&demod, on_message, NULL);
    send(LINK_TEST, sizeof(LINK_TEST), &clean, -1, -1);
    check((received == 1) && last.downlink && !strcmp(last.reg, "LN-DYY") && !strcmp(last.label, "Q0") &&
          !strcmp(last.flight, "DY083J") && !strcmp(last.number, "S47A") && (last.block == '6') && (last.ack == 0) &&
          (last.mode == 'E') && (last.length == 0) && !last.more && (last.corrected == 0), "a link test");
    send(UPLINK, sizeof(UPLINK), &clean, -1, -1);
    check((received == 2) && !last.downlink && !strcmp(last.reg, "LN-DYY") && !strcmp(last.label, "_d") &&
          (last.flight[0] == '\0') && (last.block == 'A') && (last.ack == '5'), "a frame without text, from the ground");
    send(RESPONSE, sizeof(RESPONSE), &clean, -1, -1);
    check((received == 3) && !strcmp(last.reg, "G-DBCK") && !strcmp(last.flight, "BA031T") && (last.ack == 'W'),
          "a response from the aircraft");

    // the longest text, the clocks 300 ppm apart, both polarities, soft and loud, a constant in the audio
    char text[ACARS_TEXT_MAX - 10 + 1];

    for (int i = 0; i < (int)sizeof(text) - 1; i++) {
        text[i] = (char)(' ' + ((i * 7) % 90));
    }
    text[sizeof(text) - 1] = '\0';
    int n = frame_of(frame, text);

    for (int k = 0; k < 8; k++) {
        const air_t air = {((k & 1) ? -1 : 1) * ((k & 4) ? 300.0 : 30000.0), (k & 2) ? 1.0003 : 0.9997, 0,
                           (k & 4) ? 30 : 1000};

        received = 0;
        send(frame, n, &air, -1, -1);
        check((received == 1) && (last.length == (sizeof(text) - 1)) && !memcmp(last.text, text, last.length),
              "the longest message");
    }

    // every single wrong bit put right (in the text's and the check sum's octets, not in the ETX: it ends the frame),
    // two in one octet too often wrong to be taken: never a wrong message
    int repaired = 0;
    const air_t some = {8000, 1.0, 800, 0};

    n = frame_of(frame, "POSN43W079,0412,350");
    for (int i = 0; i < (n * 8); i++) {
        received = 0;
        send(frame, n, &clean, i, -1);
        if (received == 1) {
            check(!strcmp(last.text, "POSN43W079,0412,350"), "a corrected message's text");
            repaired++;
        }
    }
    printf("single wrong bits sent at full strength: %d of %d put right\n", repaired, n * 8);
    check(repaired >= 16, "wrong bits of the check sum");
    received = 0;
    send(frame, n, &some, 130, 131);
    check(received == 0, "two wrong bits in an octet");

    // noise: Eb/N0 = A^2 / 2 x 8 samples / (2 sigma^2)
    static const struct {
        double db;
        int least;
    } levels[] = {{12, 98}, {10, 90}, {8, 90}, {6, 20}};

    for (int l = 0; l < 4; l++) {
        double sigma = 4000 * sqrt(2.0 / pow(10, levels[l].db / 10));
        const air_t air = {4000, 1.0001, sigma, 0};

        received = 0;
        demod.stats = (acars_stats_t){0};
        for (int i = 0; i < 100; i++) {
            send(frame, n, &air, -1, -1);
        }
        printf("Eb/N0 %.0f dB: %d of 100 received, %u corrected, %u syncs, %u bad\n", levels[l].db, received,
               (unsigned)demod.stats.corrected, (unsigned)demod.stats.syncs, (unsigned)demod.stats.bad);
        check(received >= levels[l].least, "messages in noise");
    }

    // noise alone: nothing
    const air_t hiss = {0, 1.0, 3000, 0};

    received = 0;
    demod.stats = (acars_stats_t){0};
    for (int i = 0; i < (ACARS_RATE * 120); i++) {
        feed(0, &hiss);
    }
    printf("two minutes of noise: %u syncs, %d messages\n", (unsigned)demod.stats.syncs, received);
    check(received == 0, "messages from noise");
    printf("%s\n", failed ? "FAILED" : "all right");
    return failed ? 1 : 0;
}
