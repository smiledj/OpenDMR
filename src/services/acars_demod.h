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

// VHF ACARS (#759): the aircraft's text data link on AM, 2400 bit/s MSK (tones of 1200 and 2400 Hz), from the AM
// demodulator's audio at 19.2 kHz to the frames with a right check sum. No OS, no hardware: also built on the PC
// (acars/c). Receive only.
#ifndef DM32_ACARS_DEMOD_H
#define DM32_ACARS_DEMOD_H

#include <stdbool.h>
#include <stdint.h>

#define ACARS_RATE      19200
#define ACARS_TEXT_MAX  220
#define ACARS_FRAME_MAX (13 + ACARS_TEXT_MAX + 3) // mode ... STX, the text, ETX, the check sum

#define ACARS_RING      512 // samples kept (a power of 2; the sync is 320)
#define ACARS_HALF      8   // a bit's samples: the matched filter's half length
#define ACARS_PHASES    16  // the filter's fractions of a sample
#define ACARS_SYNC_HALF 160 // the sync's samples, every second one

typedef struct {
    uint8_t mode;
    char reg[8];     // the aircraft's registration, without the leading dots
    uint8_t ack;     // the block acknowledged; 0: none (NAK)
    char label[3];   // "_d" for the general response
    uint8_t block;   // '0' - '9' from the aircraft, a letter from the ground; 0: a squitter
    bool downlink;   // from the aircraft
    bool more;       // the message goes on in another block (ETB)
    char number[5];  // from the aircraft: the message's number, ...
    char flight[7];  // ... and the flight; "" from the ground
    uint8_t length;
    char text[ACARS_TEXT_MAX + 1]; // printable ASCII and '\n'
    uint8_t corrected; // bits put right with the parity and the check sum
} acars_message_t;

typedef struct {
    uint32_t syncs;     // frames begun
    uint32_t good;      // ... with a right check sum
    uint32_t corrected; // ... of them after a correction
    uint32_t bad;       // ... ended with a wrong one
} acars_stats_t;

typedef void (*acars_fn)(void *ctx, const acars_message_t *m);

typedef struct {
    int16_t ring[ACARS_RING];
    uint32_t n;            // samples in so far
    int16_t filter[ACARS_PHASES][2 * ACARS_HALF + 1];
    int8_t sync[ACARS_SYNC_HALF];
    uint32_t sync_energy;
    uint32_t energy;       // of the ring's samples under the sync, every second one
    int32_t last_corr[3];  // the last correlations (every second sample), and the energies: a peak's place
    uint32_t last_energy[2]; // of the first two
    // a frame being received
    bool on;
    int8_t polarity;
    uint32_t at;           // the next bit's end, samples ...
    int32_t fraction;      // ... and 1/65536 of one, 0 ..
    int32_t level;         // the bits' mean strength
    uint16_t bits;
    uint8_t byte;
    int count;
    uint8_t bytes[ACARS_FRAME_MAX];
    uint8_t sure[ACARS_FRAME_MAX][8]; // each bit's strength
    acars_stats_t stats;
    acars_fn on_message;
    void *ctx;
    acars_message_t message;
} acars_demod;

void acars_demod_init(acars_demod *d, acars_fn on_message, void *ctx);
void acars_demod_samples(acars_demod *d, const int16_t *x, int n);

uint16_t acars_crc(const uint8_t *p, int n); // the check sum of the octets with their parity bits
// A frame's octets, mode to the check sum (its last octet is the check sum's), into a message; false: not a frame
bool acars_parse(const uint8_t *p, int n, acars_message_t *m);
const char *acars_label_name(const char *label); // what a label is for ("Link test"); NULL: not known

#endif
