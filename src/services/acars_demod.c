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
 * OpenDMR, service: the ACARS receiver's demodulator and frames (acars_demod.h, #759).
 *
 * The signal: a bit the same as the one before is a full cycle of 2400 Hz, a changed one half a cycle of 1200 Hz, both
 * begun and ended at zero. So the phase at a bit's end tells the bit itself (0 or half a turn, the polarity not known):
 * near it the signal is +sin or -sin, whatever the bits beside it are. Each bit is taken with one correlation over two
 * bits' time, centred there, with cos(pi u / 2T) sin(3 pi u / 2T) (offset quadrature: the neighbours' share is zero).
 *
 * The frame's start: "+", "*", SYN, SYN, SOH, 40 bits always the same, found as one waveform by its normalized
 * correlation; it gives the bits' time and the polarity at once, no loop to lock first. The time is then followed by
 * the slope of the correlation (the sender's clock may be 200 ppm off).
 *
 * Each octet has an odd parity bit, the frame a CRC (reflected 0x1021, from 0, mode to ETX with the parity bits, low
 * octet first). Up to SUSPECTS octets with a wrong parity: the bits received weakest in them are tried until the check
 * sum is right.
 */

#include <math.h>
#include <string.h>

#include "acars_demod.h"

#define PI          3.14159265f
#define T           ACARS_HALF
#define SYNC_BITS   40
#define SYNC_LENGTH (SYNC_BITS * T)
#define FOUND       36  // the square of the sync's correlation, percent (0.6)
#define FOUND_AGAIN 64  // ... while a frame is received: another, stronger transmission
#define QUIET       200 // the sync's mean square at least, of samples of 16 bits
#define TRACK       1300 // 1/65536 sample a bit for a slope of one
#define SUSPECTS    3
#define TRIES       3   // the weakest bits of a suspect
#define STX         0x02
#define ETX         0x83 // with their parity bits
#define ETB         0x97
#define NAK         0x15
#define DEL         0x7F
#define HEAD        13  // mode, registration, ack, label, block, STX (ETX: no text)

static const uint8_t SYNC[SYNC_BITS / 8] = {0xAB, 0x2A, 0x16, 0x16, 0x01};

static const int16_t *filter_of(const acars_demod *d, int32_t fraction)
{
    return d->filter[(fraction * ACARS_PHASES) >> 16];
}

void acars_demod_init(acars_demod *d, acars_fn on_message, void *ctx)
{
    memset(d, 0, sizeof(*d));
    d->on_message = on_message;
    d->ctx = ctx;
    for (int f = 0; f < ACARS_PHASES; f++) {
        for (int i = -T; i <= T; i++) { // the middle of the fraction's range
            float u = ((float)i - (((float)f + 0.5f) / ACARS_PHASES)) / T;

            d->filter[f][i + T] = (fabsf(u) < 1.0f)
                                      ? (int16_t)lrintf(8192.0f * cosf(PI * u / 2.0f) * sinf(1.5f * PI * u))
                                      : 0;
        }
    }
    int last = 1; // the pre-key: ones

    for (int k = 0; k < SYNC_BITS; k++) {
        int bit = (SYNC[k / 8] >> (k % 8)) & 1;

        for (int i = 1; i <= T; i++) { // the samples after the last bit's end, to this one's
            float phase = PI * (float)last + ((bit == last) ? 2.0f : 1.0f) * PI * (float)i / T;
            int at = (k * T) + i - 1;

            if (at & 1) { // the last sample one of them
                int8_t s = (int8_t)lrintf(100.0f * sinf(phase));

                d->sync[at / 2] = s;
                d->sync_energy += (uint32_t)(s * s);
            }
        }
        last = bit;
    }
}

/* The frame */

uint16_t acars_crc(const uint8_t *p, int n)
{
    uint16_t crc = 0;

    for (int i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (uint16_t)((crc & 1) ? ((crc >> 1) ^ 0x8408) : (crc >> 1));
        }
    }
    return crc;
}

static bool odd(uint8_t b)
{
    b ^= (uint8_t)(b >> 4);
    b ^= (uint8_t)(b >> 2);
    b ^= (uint8_t)(b >> 1);
    return b & 1;
}

static bool one_bit(uint8_t b) // or none
{
    return (b & (uint8_t)(b - 1)) == 0;
}

static char printable(uint8_t b)
{
    b &= 0x7F;
    return ((b >= 0x20) && (b < 0x7F)) ? (char)b : ' ';
}

bool acars_parse(const uint8_t *p, int n, acars_message_t *m)
{
    memset(m, 0, sizeof(*m));
    if (n < (HEAD + 2)) {
        return false;
    }
    int end = n - 3; // the ETX or ETB
    int from = HEAD;
    int r = 0;

    m->mode = p[0] & 0x7F;
    for (int i = 1; i <= 7; i++) {
        char c = printable(p[i]);

        if ((r > 0) || ((c != '.') && (c != ' '))) {
            m->reg[r++] = c;
        }
    }
    m->ack = ((p[8] & 0x7F) == NAK) ? 0 : (uint8_t)(p[8] & 0x7F);
    m->label[0] = printable(p[9]);
    m->label[1] = ((p[10] & 0x7F) == DEL) ? 'd' : printable(p[10]);
    m->block = p[11] & 0x7F;
    m->downlink = (m->block >= '0') && (m->block <= '9');
    m->more = p[end] == ETB;
    if (end < HEAD) {
        return true; // no text: ETX in STX's place
    }
    if (m->downlink && ((end - from) >= 10)) {
        for (int i = 0; i < 4; i++) {
            m->number[i] = printable(p[from + i]);
        }
        for (int i = 0; i < 6; i++) {
            m->flight[i] = printable(p[from + 4 + i]);
        }
        from += 10;
    }
    for (int i = from; (i < end) && (m->length < ACARS_TEXT_MAX); i++) {
        uint8_t c = p[i] & 0x7F;

        if (c == '\r') {
            continue; // a new line comes with a line feed
        }
        m->text[m->length++] = (c == '\n') ? '\n' : printable(c);
    }
    while ((m->length > 0) && ((m->text[m->length - 1] == '\n') || (m->text[m->length - 1] == ' '))) {
        m->text[--m->length] = '\0';
    }
    return true;
}

// the check sum's change when bit of octet at (of n) is wrong
static uint16_t syndrome(int at, int bit, int n)
{
    uint8_t b = (uint8_t)(1u << bit);
    uint16_t crc = acars_crc(&b, 1);

    for (int i = (at + 1) * 8; i < (n * 8); i++) {
        crc = (uint16_t)((crc & 1) ? ((crc >> 1) ^ 0x8408) : (crc >> 1));
    }
    return crc;
}

// The n octets with a check sum made right by the bits changed (0: it was); -1: can't be
static int correct(acars_demod *d, int n)
{
    uint16_t rest = acars_crc(d->bytes, n);
    int suspects[SUSPECTS];
    int count = 0;

    for (int i = 0; i < (n - 2); i++) {
        if (!odd(d->bytes[i])) {
            if (count == SUSPECTS) {
                return -1;
            }
            suspects[count++] = i;
        }
    }
    if (count == 0) {
        if (rest == 0) {
            return 0;
        }
        for (int i = 0; i < 16; i++) { // a wrong bit of the check sum itself
            if (syndrome(n - 2 + (i / 8), i % 8, n) == rest) {
                d->bytes[n - 2 + (i / 8)] ^= (uint8_t)(1u << (i % 8));
                return 1;
            }
        }
        return -1;
    }
    uint8_t bits[SUSPECTS][TRIES];
    uint16_t changes[SUSPECTS][TRIES];
    int combinations = 1;

    for (int s = 0; s < count; s++) {
        uint8_t used = 0;

        for (int t = 0; t < TRIES; t++) {
            int weakest = -1;

            for (int b = 0; b < 8; b++) {
                if (!(used & (1u << b)) &&
                    ((weakest < 0) || (d->sure[suspects[s]][b] < d->sure[suspects[s]][weakest]))) {
                    weakest = b;
                }
            }
            used |= (uint8_t)(1u << weakest);
            bits[s][t] = (uint8_t)weakest;
            changes[s][t] = syndrome(suspects[s], weakest, n);
        }
        combinations *= TRIES;
    }
    for (int c = 0; c < combinations; c++) {
        uint16_t left = rest;

        for (int s = 0, k = c; s < count; s++, k /= TRIES) {
            left ^= changes[s][k % TRIES];
        }
        if (left == 0) {
            for (int s = 0, k = c; s < count; s++, k /= TRIES) {
                d->bytes[suspects[s]] ^= (uint8_t)(1u << bits[s][k % TRIES]);
            }
            return count;
        }
    }
    return -1;
}

static void octet(acars_demod *d, uint8_t byte)
{
    d->bytes[d->count++] = byte;

    int n = d->count;
    if (n >= (HEAD + 2)) {
        uint8_t end = d->bytes[n - 3];

        // no character of the text is one wrong bit from ETX or ETB
        if (one_bit(end ^ ETX) || one_bit(end ^ ETB)) {
            int corrected = correct(d, n);
            uint8_t now = d->bytes[n - 3];
            uint8_t begin = d->bytes[HEAD - 1];

            if ((corrected >= 0) && ((now == ETX) || (now == ETB)) && ((begin == STX) || (n == (HEAD + 2))) &&
                acars_parse(d->bytes, n, &d->message)) {
                d->message.corrected = (uint8_t)corrected;
                d->stats.good++;
                d->stats.corrected += (corrected > 0) ? 1 : 0;
                d->on = false;
                d->on_message(d->ctx, &d->message);
                return;
            }
            if ((end == ETX) || (end == ETB)) {
                d->stats.bad++;
                d->on = false;
                return;
            }
        }
    }
    if (n == ACARS_FRAME_MAX) {
        d->stats.bad++;
        d->on = false;
    }
}

/* The bits */

static int32_t sample(const acars_demod *d, uint32_t at)
{
    return d->ring[at % ACARS_RING];
}

// the filter centred at sample at + the fraction
static int32_t correlate(const acars_demod *d, uint32_t at, const int16_t *filter)
{
    int32_t sum = 0;

    for (int i = 0; i <= (2 * T); i++) {
        sum += (filter[i] * sample(d, at - T + (uint32_t)i)) >> 6;
    }
    return sum;
}

static int32_t magnitude(int32_t v)
{
    return (v < 0) ? -v : v;
}

static void bit(acars_demod *d)
{
    const int16_t *filter = filter_of(d, d->fraction);
    int32_t m = correlate(d, d->at, filter) * d->polarity;
    int32_t strength = magnitude(m);

    // the slope: the correlations a sample later and earlier, against the bits' mean strength
    int32_t slope = (correlate(d, d->at + 1, filter) - correlate(d, d->at - 1, filter)) * d->polarity;
    d->level += (strength - d->level) / 16;
    int32_t level = (d->level > 256) ? (d->level / 256) : 1;
    int32_t error = ((m < 0) ? -slope : slope) / level; // 1/256
    error = (error > 512) ? 512 : ((error < -512) ? -512 : error);
    d->fraction += (error * TRACK) / 256;
    d->at += T;
    if (d->fraction < 0) {
        d->fraction += 65536;
        d->at--;
    } else if (d->fraction >= 65536) {
        d->fraction -= 65536;
        d->at++;
    }

    int32_t sure = strength / level / 2;
    int k = d->bits % 8;

    d->sure[d->count][k] = (uint8_t)((sure > 255) ? 255 : sure);
    d->byte = (uint8_t)((d->byte >> 1) | ((m < 0) ? 0x80 : 0));
    d->bits++;
    if (k == 7) {
        octet(d, d->byte);
    }
}

/* The start */

// The sync's correlation with the samples that end with sample last, 1/16
static int32_t correlate_sync(const acars_demod *d, uint32_t last)
{
    uint32_t first = (last - SYNC_LENGTH + 2) % ACARS_RING; // the sync's sample 1: every second one from it
    const int8_t *s = d->sync;
    const int8_t *end = &d->sync[ACARS_SYNC_HALF];
    int32_t corr = 0; // under 160 x 100 x 2^15 = 2^29

    for (const int16_t *x = &d->ring[first]; (x < &d->ring[ACARS_RING]) && (s < end); x += 2) {
        corr += *s++ * *x;
    }
    for (const int16_t *x = &d->ring[first & 1]; s < end; x += 2) {
        corr += *s++ * *x;
    }
    return corr / 16;
}

// Every second sample (all of them took a third of the CPU's time): the correlation's peak found within one, then the
// one beside it too
static void hunt(acars_demod *d)
{
    d->last_corr[0] = d->last_corr[1];
    d->last_corr[1] = d->last_corr[2];
    d->last_corr[2] = correlate_sync(d, d->n - 1);
    d->last_energy[0] = d->last_energy[1];
    d->last_energy[1] = d->energy;

    int32_t a = magnitude(d->last_corr[0]);
    int32_t c = magnitude(d->last_corr[1]);
    int32_t b = magnitude(d->last_corr[2]);
    uint32_t energy = d->last_energy[0];
    uint32_t peak = d->n - 3; // the sample of c

    // c^2 / (energy x the sync's): the energy in 1/64 of a square, c in 1/16. A sample beside the peak: half of it
    uint64_t whole = (uint64_t)energy * d->sync_energy * (d->on ? FOUND_AGAIN : FOUND);

    if ((c <= a) || (c < b) || (energy < ((QUIET * ACARS_SYNC_HALF) / 64)) ||
        (((uint64_t)c * (uint64_t)c * 4u * 100u) < (whole / 2))) {
        return;
    }
    int32_t before = magnitude(correlate_sync(d, peak - 1));
    int32_t after = magnitude(correlate_sync(d, peak + 1));

    if ((before > c) && (before >= after)) {
        peak--;
        b = c;
        c = before;
    } else if (after > c) {
        peak++;
        a = c;
        c = after;
    } else {
        a = before;
        b = after;
    }
    if (((uint64_t)c * (uint64_t)c * 4u * 100u) < whole) {
        return;
    }
    // the peak between the samples: a parabola through the three
    int32_t bend = (2 * c) - a - b;
    int32_t part = (bend > 0) ? (int32_t)(((int64_t)(b - a) * 32768) / bend) : 0;

    d->on = true;
    d->stats.syncs++;
    d->polarity = (d->last_corr[1] < 0) ? -1 : 1;
    d->at = peak + T; // the sample of the peak is the last bit's end
    d->fraction = part;
    if (d->fraction < 0) {
        d->fraction += 65536;
        d->at--;
    }
    d->bits = 0;
    d->count = 0;
    d->level = 0;
    for (int i = 1; i < 8; i++) { // the bits' strength: the sync's last ones
        d->level += magnitude(correlate(d, d->at - T - (uint32_t)(i * T), filter_of(d, d->fraction))) / 7;
    }
}

void acars_demod_samples(acars_demod *d, const int16_t *x, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t k = d->n % ACARS_RING;
        int32_t old = sample(d, d->n - SYNC_LENGTH);

        d->ring[k] = x[i];
        d->n++;
        if ((d->n & 1) == 0) {
            d->energy += (uint32_t)((x[i] * x[i]) >> 6);
            d->energy -= (uint32_t)((old * old) >> 6);
            hunt(d);
        }
        while (d->on && ((int32_t)(d->n - 1 - d->at) >= (T + 1))) {
            bit(d);
        }
    }
}

/* The labels: the widely known ones */

const char *acars_label_name(const char *label)
{
    static const struct {
        char label[3];
        const char *name;
    } names[] = {
        {"_d", "Response"},          {"00", "Emergency"},        {"51", "Time request"},     {"54", "Voice contact"},
        {"5D", "ATIS request"},      {"5P", "Suspended"},        {"5R", "Position"},         {"5U", "Weather request"},
        {"5Y", "ETA revision"},      {"5Z", "Airline message"},  {"7A", "Engine data"},      {"80", "Airline message"},
        {"A1", "Oceanic clearance"}, {"A2", "Dep. clearance"},   {"A6", "ADS request"},      {"A7", "Text to aircraft"},
        {"A9", "ATIS"},              {"B1", "Oceanic request"},  {"B3", "Dep. request"},     {"B6", "ADS report"},
        {"B7", "Text to ATS"},       {"B9", "ATIS request"},     {"C1", "Cockpit printer"},  {"H1", "Terminal data"},
        {"Q0", "Link test"},         {"Q1", "Dep/arr report"},   {"Q2", "ETA report"},       {"Q3", "Clock update"},
        {"Q5", "Unable"},            {"Q6", "Voice to data"},    {"Q7", "Delay"},            {"QA", "Out, fuel"},
        {"QB", "Off"},               {"QC", "On"},               {"QD", "In, fuel"},         {"QE", "Out, fuel, dest."},
        {"QF", "Off, dest."},        {"QG", "Out, return in"},   {"QH", "Out"},              {"QK", "Landing"},
        {"QL", "Arrival"},           {"QM", "Arrival info"},     {"QN", "Diversion"},        {"RA", "Ground command"},
        {"SA", "Media advisory"},    {"SQ", "Squitter"},         {":;", "Change frequency"},
    };

    for (unsigned i = 0; i < (sizeof(names) / sizeof(names[0])); i++) {
        if ((names[i].label[0] == label[0]) && (names[i].label[1] == label[1])) {
            return names[i].name;
        }
    }
    return NULL;
}
