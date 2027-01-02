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
 * OpenDMR, service: the alerts of weather radio, same_demod.h.
 *
 * Bits: the sample times each tone's cosine and sine, summed over about a bit (15 of 15.36 samples); the difference of
 * the two powers is the decision value. Its sign changes pull the bit clock, its sum over the bit is the bit. A header
 * starts after half the preamble (0xAB four times) and "ZCZC", up to MAX_ERRORS bits of the 64 wrong; it has no
 * checksum, so the three copies are compared: a bit is what two of them say, and the result must read as a header.
 */

#include <string.h>

#include "same_demod.h"

#define BIT_STEP   279620267u // 520.8333 / 8000, Q32
#define HALF       0x80000000u
#define MAX_ERRORS 4 // 5: the preamble and "NNN" pass for "NNNN" already
#define PREAMBLE   0xABABABABull
#define MARK_START (PREAMBLE | (0x435A435Aull << 32)) // "ZCZC", the first character lowest
#define MARK_END   (PREAMBLE | (0x4E4E4E4Eull << 32)) // "NNNN"
// The copies come 1 s apart: none for this long, there are no more
#define LAST_COPY  (8000 * 2)
#define AREA_AT    13 // in the header
#define AREA       7

// cos(2 pi 25 k / 128): 1562.5 Hz, and cos(2 pi 25 k / 96): 2083.3 Hz, Q14; the sine a quarter later in k (25 k = 1/4
// of 128 and of 96 modulo one: 32 steps and 24 steps back)
static const int16_t COS0[128] = {
    16384, 5520, -12665, -14053, 3196, 16207, 7723, -11003, -15137, 804, 15679, 9760, -9102, -15893, -1606, 14811,
    11585, -7005, -16305, -3981, 13623, 13160, -4756, -16364, -6270, 12140, 14449, -2404, -16069, -8423, 10394, 15426,
    0, -15426, -10394, 8423, 16069, 2404, -14449, -12140, 6270, 16364, 4756, -13160, -13623, 3981, 16305, 7005,
    -11585, -14811, 1606, 15893, 9102, -9760, -15679, -804, 15137, 11003, -7723, -16207, -3196, 14053, 12665, -5520,
    -16384, -5520, 12665, 14053, -3196, -16207, -7723, 11003, 15137, -804, -15679, -9760, 9102, 15893, 1606, -14811,
    -11585, 7005, 16305, 3981, -13623, -13160, 4756, 16364, 6270, -12140, -14449, 2404, 16069, 8423, -10394, -15426,
    0, 15426, 10394, -8423, -16069, -2404, 14449, 12140, -6270, -16364, -4756, 13160, 13623, -3981, -16305, -7005,
    11585, 14811, -1606, -15893, -9102, 9760, 15679, 804, -15137, -11003, 7723, 16207, 3196, -14053, -12665, 5520,
};
static const int16_t COS1[96] = {
    16384, -1072, -16244, 3196, 15826, -5266, -15137, 7246, 14189, -9102, -12998, 10803, 11585, -12318, -9974, 13623,
    8192, -14694, -6270, 15515, 4240, -16069, -2139, 16349, 0, -16349, 2139, 16069, -4240, -15515, 6270, 14694,
    -8192, -13623, 9974, 12318, -11585, -10803, 12998, 9102, -14189, -7246, 15137, 5266, -15826, -3196, 16244, 1072,
    -16384, 1072, 16244, -3196, -15826, 5266, 15137, -7246, -14189, 9102, 12998, -10803, -11585, 12318, 9974, -13623,
    -8192, 14694, 6270, -15515, -4240, 16069, 2139, -16349, 0, 16349, -2139, -16069, 4240, 15515, -6270, -14694,
    8192, 13623, -9974, -12318, 11585, 10803, -12998, -9102, 14189, 7246, -15137, -5266, 15826, 3196, -16244, -1072,
};

void same_demod_init(same_demod_t *d, void (*heard)(const same_message_t *m), void (*ended)(void))
{
    memset(d, 0, sizeof(*d));
    d->heard = heard;
    d->ended = ended;
}

static bool digits(const char *s, int n, uint32_t *value)
{
    *value = 0;
    for (int i = 0; i < n; i++) {
        if ((s[i] < '0') || (s[i] > '9')) {
            return false;
        }
        *value = (*value * 10u) + (uint32_t)(s[i] - '0');
    }
    return true;
}

static bool capitals(const char *s, int n)
{
    for (int i = 0; i < n; i++) {
        if ((s[i] < 'A') || (s[i] > 'Z')) {
            return false;
        }
    }
    return true;
}

// ZCZC-ORG-EEE-PSSCCC-PSSCCC+TTTT-JJJHHMM-LLLLLLLL- : false when it isn't one
static bool parse(same_message_t *m, int length)
{
    const char *s = m->text;
    uint32_t hours, minutes, day;
    int at = AREA_AT;

    m->areas = 0;
    if ((length < (AREA_AT + 6)) || (memcmp(s, "ZCZC-", 5) != 0) || !capitals(&s[5], 3) || (s[8] != '-') ||
        !capitals(&s[9], 3) || (s[12] != '-')) {
        return false;
    }
    for (;;) { // the areas: any characters but the separators (A.2.8.3, note 1)
        if (((at + AREA) > length) || (m->areas == SAME_AREAS_MAX)) {
            return false;
        }
        for (int i = 0; i < 6; i++) {
            if ((s[at + i] <= ' ') || (s[at + i] == '-') || (s[at + i] == '+')) {
                return false;
            }
        }
        m->areas++;
        at += AREA;
        if (s[at - 1] == '+') {
            break;
        }
        if (s[at - 1] != '-') {
            return false;
        }
    }
    if ((at + 22) != length || (s[at + 4] != '-') || (s[at + 12] != '-') || (s[at + 21] != '-')) {
        return false;
    }
    if (!digits(&s[at], 2, &hours) || !digits(&s[at + 2], 2, &minutes) || (minutes > 59)) {
        return false;
    }
    m->valid_min = (uint16_t)((hours * 60u) + minutes);
    if (!digits(&s[at + 5], 3, &day) || (day < 1) || (day > 366) || !digits(&s[at + 8], 2, &hours) || (hours > 23) ||
        !digits(&s[at + 10], 2, &minutes) || (minutes > 59)) {
        return false;
    }
    m->day = (uint16_t)day;
    m->minute = (uint16_t)((hours * 60u) + minutes);
    memcpy(m->originator, &s[5], 3);
    memcpy(m->event, &s[9], 3);
    memcpy(m->from, &s[at + 13], 8);
    for (int i = 7; (i >= 0) && (m->from[i] == ' '); i--) {
        m->from[i] = '\0';
    }
    return true;
}

static bool try_text(same_demod_t *d, int length)
{
    d->message.text[length] = '\0';
    return parse(&d->message, length);
}

// The copies are in: what two of three say, else the first that reads as a header
static void finish(same_demod_t *d)
{
    same_message_t *m = &d->message;
    int count = d->copy;
    bool ok = false;

    d->copy = 0;
    if (count == 0) {
        return;
    }
    memset(m, 0, sizeof(*m));
    m->copies = (uint8_t)count;
    if (count == SAME_COPIES) {
        const uint16_t *l = d->lengths;
        int length = ((l[0] == l[1]) || (l[0] == l[2])) ? l[0] : l[1]; // two the same, else any: parse() tells

        for (int i = 0; i < length; i++) {
            char a = d->copies[0][i], b = d->copies[1][i], c = d->copies[2][i];

            m->text[i] = (char)((a & b) | (a & c) | (b & c));
        }
        ok = try_text(d, length);
    }
    for (int k = 0; !ok && (k < count); k++) {
        memcpy(m->text, d->copies[k], d->lengths[k]);
        ok = try_text(d, d->lengths[k]);
    }
    memset(d->copies, 0, sizeof(d->copies));
    if (ok) {
        d->heard(m);
    }
}

static void copy_done(same_demod_t *d)
{
    d->receiving = false;
    d->lengths[d->copy++] = d->length;
    d->idle = 0;
    if (d->copy == SAME_COPIES) {
        finish(d);
    }
}

// The header ends 22 characters after its '+' (one bit of it wrong: at the greatest length, or at what follows)
static void character(same_demod_t *d, char c)
{
    char *s = d->copies[d->copy];

    s[d->length++] = c;
    if (((d->length > (AREA_AT + 6 + 22)) && (s[d->length - 23] == '+') && (c == '-')) ||
        (d->length == SAME_HEADER_MAX)) {
        copy_done(d);
    }
}

static void bit(same_demod_t *d, bool one)
{
    d->bits = (d->bits >> 1) | ((uint64_t)one << 63);
    if (__builtin_popcountll(d->bits ^ MARK_START) <= MAX_ERRORS) {
        if (d->receiving) { // the last one's end was missed
            copy_done(d);
        }
        d->receiving = true;
        d->bit_n = 0;
        memcpy(d->copies[d->copy], "ZCZC", 4);
        d->length = 4;
        return;
    }
    if (__builtin_popcountll(d->bits ^ MARK_END) <= MAX_ERRORS) {
        if (d->receiving) {
            copy_done(d);
        }
        finish(d);
        d->ended();
        return;
    }
    if (d->receiving && (++d->bit_n == 8)) {
        d->bit_n = 0;
        character(d, (char)((d->bits >> 56) & 0x7F));
    }
}

static int32_t high_pass(int32_t *dc, int32_t x) // ~200 Hz: the carrier's offset, sub-audible tones
{
    int32_t y = x - (*dc >> 8);

    *dc += y * 40;
    return y;
}

void same_demod_samples(same_demod_t *d, const int16_t *x, int n)
{
    for (int i = 0; i < n; i++) {
        int32_t v = high_pass(&d->dc, x[i]) >> 1; // half: an overshoot fits
        const int16_t w[4] = {COS0[d->phase0], COS0[(d->phase0 + 96) & 127], COS1[d->phase1], COS1[(d->phase1 + 72) % 96]};
        int64_t p[2];

        for (int k = 0; k < 4; k++) {
            int16_t y = (int16_t)((v * w[k]) >> 15);

            d->sum[k] += y - d->product[d->at][k];
            d->product[d->at][k] = y;
        }
        d->at = (uint8_t)((d->at + 1) % SAME_SPAN);
        d->phase0 = (uint8_t)((d->phase0 + 1) & 127);
        d->phase1 = (uint8_t)((d->phase1 + 1) % 96);
        for (int k = 0; k < 2; k++) {
            p[k] = ((int64_t)d->sum[2 * k] * d->sum[2 * k]) + ((int64_t)d->sum[(2 * k) + 1] * d->sum[(2 * k) + 1]);
        }
        // the pre-emphasis lifts the upper tone 2.5 dB; half of it taken back, for senders without
        int64_t soft = ((p[1] * 3) / 4) - p[0];

        if ((soft > 0) != (d->soft > 0)) { // a change belongs to the bit's middle of the filter: pull the clock there
            int32_t off = (int32_t)(d->clock - HALF);

            d->clock -= (uint32_t)(off / (d->receiving ? 16 : 6));
        }
        d->soft = soft;
        uint32_t before = d->clock;

        d->clock += BIT_STEP;
        if (d->clock < before) { // half a bit after the change: the filter holds one bit only
            bit(d, soft > 0);
        }
        if (!d->receiving && (d->copy != 0) && (++d->idle >= LAST_COPY)) {
            finish(d);
        }
    }
}

/* ---- the alarm tone ---- */

#define WINDOWS_MAX 255

void tone_detect_init(tone_detect_t *t, uint16_t hz)
{
    memset(t, 0, sizeof(*t));
    if (hz == 1750) { // handhelds' bursts: 1 % off and more
        t->n = 160;
        t->coef = 1598;
    } else { // 0.3 % at most (NWSI 10-1712 A.1.3): narrow, not a 1000 Hz test tone
        t->n = 400;
        t->coef = 5561;
    }
}

void tone_detect_samples(tone_detect_t *t, const int16_t *x, int n)
{
    for (int i = 0; i < n; i++) {
        int32_t v = high_pass(&t->dc, x[i]) >> 6;
        int32_t s = v + (int32_t)(((int64_t)t->coef * t->s1) >> 12) - t->s2;

        t->s2 = t->s1;
        t->s1 = s;
        t->energy += v * v;
        if (++t->at < t->n) {
            continue;
        }
        int64_t power = ((int64_t)t->s1 * t->s1) + ((int64_t)t->s2 * t->s2) -
                        ((((int64_t)t->coef * t->s1) >> 12) * t->s2);

        // all of the window in the tone: power = energy * n / 2. Over half of it: there
        if ((t->energy >= t->n) && ((power * 4) > (t->energy * t->n))) {
            t->windows = (uint8_t)((t->windows < WINDOWS_MAX) ? (t->windows + 1) : WINDOWS_MAX);
        } else {
            t->windows = 0;
        }
        t->at = 0;
        t->s1 = 0;
        t->s2 = 0;
        t->energy = 0;
    }
}

uint32_t tone_detect_ms(const tone_detect_t *t)
{
    return (uint32_t)t->windows * t->n / 8u;
}
