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
 * OpenDMR, service: D-STAR GMSK demodulation (dstar_demod.h) at 19.2 kHz (first at 8 kHz: dstar/py/gmsk8k.py).
 *
 * Hunting looks at the signs of the filtered samples only. A sync found: its place to an eighth of a sample, the gain
 * and the DC (the carrier's offset) by a least squares fit of its 24 bits; from there each bit read by interpolation, the
 * three following the signal bit by bit. On recordings with 0.45 % of the bits wrong at best (everything known), 1.4 %
 * before (the centre of the matching samples, a running mean as the threshold), 2026-12-26.
 */

#include <string.h>

#include "dstar_demod.h"

#define Q           FSK4_Q
#define ONE         FSK4_ONE
#define MAX_ERR     2         // bits of a sync wrong at most
#define SYNC_BITS   24
#define SUPERFRAME  (21 * 96) // bits from a data sync to the next
#define HEADER_BITS (660 + 96) // from a frame sync to the first data sync
#define LOST_SYNCS  3         // superframes (21 voice frames, 420 ms) without a sync: lost
#define DATA_SYNC   0xAAB468u // 101010101011010001101000: the slow data's sync every 21 frames
#define FRAME_SYNC  0x557650u // the bit sync's last 9 bits (010101010) + the frame sync 111011001010000
#define MASK        0xFFFFFFu
#define FIT_STEP    (ONE / 8)
#define FIT_SPAN    12        // the fit's places: +- 1.5 samples from the matching samples' middle
#define REBASE_AT   (1U << 18) // samples: the Q12 times kept within int32
#define REBASE_BY   (1U << 17) // a multiple of the ring
#define NOISE       102       // the bits' spread against their gain, squared (Q8): 0.23 at 2 % bit errors, noise 0.57

// the low-pass: a Hamming-windowed sinc at 3 kHz, Q14, sum 16384 (the first half and the middle; 3 kHz against 2.6
// and 3.4: the fewest bit errors on recordings with noise added, dstar/README.md)
static const int16_t LP[DSTAR_LP_TAPS / 2 + 1] = {-16, 33, 109, 112, -132, -552, -629, 275, 2197, 4237, 5116};

// the last 24 bits a sync: 1 the data sync, 2 the frame sync, 0 neither; wrong: its bits wrong
static int match(uint32_t r, int *wrong)
{
    *wrong = __builtin_popcount((r ^ DATA_SYNC) & MASK);
    if (*wrong <= MAX_ERR) {
        return 1;
    }
    *wrong = __builtin_popcount((r ^ FRAME_SYNC) & MASK);
    return (*wrong <= MAX_ERR) ? 2 : 0;
}

void dstar_demod_init(dstar_demod *d, dstar_demod_cb cb, void *ctx)
{
    memset(d, 0, sizeof(*d));
    fsk4_fir_init(&d->lp, LP, d->hist, DSTAR_LP_TAPS, 14);
    fsk4_ring_init(&d->x, d->buf, DSTAR_RING);
    d->cb = cb;
    d->ctx = ctx;
}

static void out(dstar_demod *d, int bit)
{
    d->bits++;
    d->cb(d->ctx, bit);
}

// a sync due now, within two bits: the first one after the last, or a superframe or two later (missed)
static bool due(const dstar_demod *d)
{
    int late = d->since_sync - d->to_sync;
    while (late > SUPERFRAME / 2) {
        late -= SUPERFRAME;
    }
    return (late >= -2) && (late <= 2);
}

// the sync whose last bit is near sample m, of the kind given: fitted, the time line put on it
static void judge(dstar_demod *d)
{
    int k = 0;
    while ((d->run_mask >> k) & 1) {
        k++;
    }
    uint32_t m = d->run_n0 + (uint32_t)((k - 1) / 2);
    uint32_t word = (d->run_kind == 1) ? DATA_SYNC : FRAME_SYNC;
    d->judging = false;
    // following a signal, a sync elsewhere is one of the data's own words (a word like it within 2 bits comes about once
    // a second): only one without an error may be another transmission's
    if (d->locked && (d->noise < NOISE * 256) && !due(d) && (d->run_wrong > 0)) {
        return;
    }
    int8_t p[SYNC_BITS];
    for (int i = 0; i < SYNC_BITS; i++) {
        p[i] = ((word >> (SYNC_BITS - 1 - i)) & 1) ? 1 : -1;
    }
    fsk4_fit_t best = {0, 0, INT32_MAX}, f;
    int32_t t = 0;
    for (int s = -FIT_SPAN; s <= FIT_SPAN; s++) {
        int32_t at = (int32_t)(m << Q) + s * FIT_STEP, v[SYNC_BITS];
        for (int i = 0; i < SYNC_BITS; i++) {
            v[i] = fsk4_at(&d->x, at - (SYNC_BITS - 1 - i) * DSTAR_SPB * ONE);
        }
        if (fsk4_fit(v, p, SYNC_BITS, 256, best.err, &f)) {
            best = f;
            t = at;
        }
    }
    if (best.err == INT32_MAX) {
        return;
    }
    if (!d->locked) {
        for (int i = SYNC_BITS - 1; i >= 0; i--) { // as received: the receiver allows fewer errors (dstar_core.c)
            out(d, fsk4_at(&d->x, t - i * DSTAR_SPB * ONE) > best.dc);
        }
        d->locked = true;
        d->noise = NOISE * 256; // until known: any sync taken
        d->t = t + DSTAR_SPB * ONE;
    } else {
        // the bits go on from where they are, none twice or skipped, on the new time line: the next one due is the first
        // more than half a bit after the last one out
        int32_t last = d->t - DSTAR_SPB * ONE;
        while (t - last > DSTAR_SPB * ONE / 2) {
            t -= DSTAR_SPB * ONE;
        }
        d->t = t + DSTAR_SPB * ONE;
    }
    d->syncs++;
    d->g = best.g;
    d->dc = best.dc << 8;
    d->since_sync = 0;
    d->to_sync = (d->run_kind == 1) ? SUPERFRAME : HEADER_BITS;
    d->last_v = 0;
}

// the next bit, its samples in; the gain, the DC and the time follow it
static void bit_out(dstar_demod *d)
{
    int32_t v = fsk4_at(&d->x, d->t) - (d->dc >> 8);
    int32_t mid = fsk4_at(&d->x, d->t - (DSTAR_SPB / 2) * ONE) - (d->dc >> 8);
    int bit = v > 0;
    int32_t a = bit ? v : -v, g = (d->g >> 8) ? (d->g >> 8) : 1;
    int32_t e = a - g; // the bit's distance from where it should be
    int32_t c = (e > g) ? g : ((e < -g) ? -g : e);
    d->g += e * 256 / 64;
    d->dc += (bit ? c : -c) * 256 / 64;
    int32_t r = (c * 256) / g;
    d->noise += (r * r - d->noise) >> 7;
    if ((v > 0) != (d->last_v > 0)) { // between two different bits the signal crosses the middle halfway: late if past it
        int32_t late = bit ? mid : -mid;
        late = (late > g) ? g : ((late < -g) ? -g : late);
        d->t -= late * (ONE / 32) / g;
    }
    d->last_v = v;
    d->t += DSTAR_SPB * ONE;
    out(d, bit);
    if (++d->since_sync > LOST_SYNCS * SUPERFRAME + 96) {
        d->locked = false;
        d->lost++;
        d->cb(d->ctx, DSTAR_DEMOD_LOST);
    }
}

static void sample(dstar_demod *d, int32_t v)
{
    uint32_t n = d->x.n;
    fsk4_put(&d->x, v);
    d->mean += v - (d->mean >> 11);
    int b = (v * 2048) > d->mean;
    uint32_t p = n % DSTAR_SPB;
    d->reg[p] = ((d->reg[p] << 1) | (uint32_t)b) & MASK;
    int wrong, kind = match(d->reg[p], &wrong);
    if (!d->judging) {
        if (kind) {
            d->judging = true;
            d->run_n0 = n;
            d->run_kind = (uint8_t)kind;
            d->run_mask = 1;
            d->run_wrong = (uint8_t)wrong;
        }
    } else if ((n - d->run_n0 < DSTAR_SPB) && (kind == d->run_kind)) {
        d->run_mask |= (uint8_t)(1u << (n - d->run_n0));
        d->run_wrong = (wrong < d->run_wrong) ? (uint8_t)wrong : d->run_wrong;
    }
    if (d->judging && (n - d->run_n0 == DSTAR_SPB + 1)) { // the fit's samples in
        judge(d);
    }
    // the bits a sample or two later than they could be: a sync's last ones on its time line
    while (d->locked && fsk4_have(&d->x, d->t + 5 * ONE)) {
        bit_out(d);
    }
    if (d->x.n >= REBASE_AT) {
        fsk4_rebase(&d->x, REBASE_BY);
        d->t -= (int32_t)(REBASE_BY << Q);
        d->run_n0 -= REBASE_BY;
    }
}

void dstar_demod_samples(dstar_demod *d, const int16_t *x, int count)
{
    for (int i = 0; i < count; i++) {
        sample(d, fsk4_fir_step(&d->lp, x[i]));
    }
}
