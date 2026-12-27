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

// D-STAR GMSK demodulation from the FM discriminator at 19.2 kHz (the HR_C7000's recording, p25_phy.c AFREC_19K2, as
// the other software receivers): the bits on the air out one by one for dstar_core.c, which finds the frames itself.
// No OS, no hardware, all integer; also built on the PC (dstar/c). First worked out at 8 kHz: dstar/py/gmsk8k.py.
#ifndef DSTAR_DEMOD_H
#define DSTAR_DEMOD_H

#include <stdbool.h>
#include <stdint.h>

#include "fsk4.h" // fsk4_fir

#define DSTAR_DEMOD_LOST (-1) // the callback's bit: no sync for a while (the receiver hunts again)

typedef void (*dstar_demod_cb)(void *ctx, int bit);

// A low-pass (3 kHz), then 4 samples a bit (4800 bit/s). Hunting: sample n's bit (above the running mean) goes into
// register n % 4; a sync (the bit sync's end + the frame sync, or the data sync) within 2 bits on one of them is fitted:
// its place, the gain and the DC. The sync's 24 bits out, then each bit read by interpolation, the time, gain and DC
// following the signal. While it is a clean one, a later sync counts only where it is due, or without an error.
#define DSTAR_SPB     4   // samples a bit
#define DSTAR_LP_TAPS 21
#define DSTAR_RING    256 // samples kept (a sync's fit goes back 100)
typedef struct {
    int16_t hist[2 * DSTAR_LP_TAPS];
    int16_t buf[DSTAR_RING];
    fsk4_fir lp;
    fsk4_ring x;        // the filtered samples
    int32_t mean;       // their running mean, Q11 (hunting's threshold)
    uint32_t reg[DSTAR_SPB]; // the phases' last 24 bits, the newest lowest
    bool locked;
    int32_t t;          // locked: the next bit's time (samples Q12)
    int32_t g, dc;      // ... the bits at dc +- g (Q8)
    int32_t noise;      // ... their squared distance from there against g's square, averaged (Q16)
    int32_t last_v;     // ... the last bit's value
    int32_t since_sync; // ... bits out since the last sync
    int32_t to_sync;    // ... from it to the next one due
    bool judging;       // a sync seen at run_n0, judged 5 samples later
    uint32_t run_n0;
    uint8_t run_kind;   // 1 the data sync, 2 the frame sync
    uint8_t run_mask;   // bit i: sample run_n0 + i matched it too
    uint8_t run_wrong;  // the fewest bits wrong of them
    dstar_demod_cb cb;
    void *ctx;
    uint32_t syncs, lost, bits; // counters
} dstar_demod;

void dstar_demod_init(dstar_demod *d, dstar_demod_cb cb, void *ctx);
void dstar_demod_samples(dstar_demod *d, const int16_t *x, int count);

#endif
