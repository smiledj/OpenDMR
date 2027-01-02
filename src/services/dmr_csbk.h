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

// The DMR CSBKs of the call alert and the radio check (#771): one radio asking another for a call back, or whether it
// is there. Pure functions: also built on the PC (dmr_soft/c/csbk_test.c).
#ifndef DM32_DMR_CSBK_H
#define DM32_DMR_CSBK_H

#include <stdbool.h>
#include <stdint.h>

#include "dmr_data.h"

typedef enum {
    DMR_CSBK_OTHER = 0,    // none of these
    DMR_CSBK_ALERT,        // from asks to for a call back
    DMR_CSBK_ALERT_ACK,    // from got to's alert
    DMR_CSBK_CHECK,        // from asks whether to is there
    DMR_CSBK_CHECK_ANSWER, // from is there: to's check
} dmr_csbk_kind_t;

typedef struct {
    uint8_t kind;      // dmr_csbk_kind_t
    uint32_t to, from; // DMR IDs: who it is for, who sent it
    uint8_t octets[10]; // as received
} dmr_csbk_t;

// c: a CSBK's 10 octets, its CRC checked; false (kind DMR_CSBK_OTHER): none of these
bool dmr_csbk_parse(const uint8_t c[10], dmr_csbk_t *out);
// An alert or a check to a radio, after the preamble CSBKs
bool dmr_csbk_request(dmr_data_tx_t *tx, int preambles, dmr_csbk_kind_t kind, uint32_t to, uint32_t from);
// The answer to an alert or a check received, in the form it came in
bool dmr_csbk_answer(dmr_data_tx_t *tx, int preambles, const dmr_csbk_t *request);
// Is a the answer of the radio peer to us (own ID) for the request of that kind? The two IDs in either order: radios
// differ
bool dmr_csbk_answers(const dmr_csbk_t *a, dmr_csbk_kind_t request, uint32_t own, uint32_t peer);

#endif
