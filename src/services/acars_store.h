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

// The ACARS messages in the data flash (#759), kept through power offs: a ring of ACARS_STORE_SECTORS sectors in the
// free area under the window (after the debug ring), a message in each page, the oldest sector erased for the newest
// message. A page: "AC", flags (1 from the aircraft, 2 more follows, 4 corrected), the signal (i8, dBm), a number
// counted on (u32), the time (u32, seconds since 1970, 0: not known), the frequency (u32, 10 Hz), the mode, the block
// acknowledged, the label (2), the block, the registration (7, 0 filled), the text's length, 0, the check (u16:
// acars_crc() of what is before it and of what is after it, one xor the other); from 32 the text, from the aircraft its number (4) and flight (6) first.
#ifndef DM32_ACARS_STORE_H
#define DM32_ACARS_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "acars_demod.h"

#define ACARS_STORE_BASE    0x6DC000 // raw (flash.h)
#define ACARS_STORE_SECTORS 16       // to 0x6EC000
#define ACARS_STORE_MAX     (ACARS_STORE_SECTORS * 16)

typedef struct {
    uint32_t seq;       // the newest has the highest
    uint32_t time;
    uint32_t frequency; // 10 Hz
    int8_t dbm;
    acars_message_t message;
} acars_record_t;

void acars_store_open(void);  // the flash looked through (the first time)
int acars_store_count(void);
bool acars_store_get(int index, acars_record_t *out); // 0: the newest
bool acars_store_put(acars_record_t *r);              // its seq set
bool acars_store_clear(void);
uint32_t acars_store_changes(void); // counts the messages stored and the clearings

void acars_store_tick(void); // the input task: the receiver's messages stored

#endif
