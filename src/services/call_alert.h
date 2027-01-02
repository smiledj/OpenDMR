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

// The DMR call alert and radio check (#771): asking a radio for a call back, or whether it is there; the answers to
// the ones received. The answers and the results come from the input task (call_alert_tick()).
#ifndef DM32_CALL_ALERT_H
#define DM32_CALL_ALERT_H

#include <stdbool.h>
#include <stdint.h>

#include "dmr_csbk.h"

typedef enum {
    CALL_ALERT_IDLE = 0,
    CALL_ALERT_ASKING,    // being sent, or its answer waited for
    CALL_ALERT_ANSWERED,
    CALL_ALERT_NO_ANSWER,
    CALL_ALERT_NOT_SENT,  // the channel can't send, no repeater
} call_alert_state_t;

typedef struct {
    call_alert_state_t state; // of the last one asked
    uint32_t id;              // the radio asked
    uint32_t tries;           // ... how often
    uint32_t alerts, checks;  // received for us
    uint32_t answers;         // sent
    uint32_t caller;          // the last alert's
} call_alert_status_t;

// kind DMR_CSBK_ALERT or DMR_CSBK_CHECK, to the radio id on the DMR channel now: a notice tells how it went. false:
// not started (one is going on, no DMR channel, our own ID, nothing may be sent here)
bool call_alert_ask(dmr_csbk_kind_t kind, uint32_t id);
void call_alert_received(const uint8_t octets[10]); // a CSBK, its CRC checked (dmr_soft.c, the receiver's task)
void call_alert_tick(void);                         // the input task
uint32_t call_alert_caller(void);                   // who sent the last alert; 0: none
void call_alert_status(call_alert_status_t *out);

#endif
