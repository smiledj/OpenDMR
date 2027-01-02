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
 * OpenDMR, service: the call alert's and the radio check's CSBKs (dmr_csbk.h). Octets: 0 the last block flag and the
 * opcode, 1 the feature set (FID), 2 - 3 per opcode, 4 - 6 and 7 - 9 the two DMR IDs. FID 0x10: Motorola's, the form
 * most radios use; the checks also exist with FID 0, its status bit the other way round and the IDs swapped.
 *
 *                         opcode  FID   octet 3  octets 4 - 6   7 - 9
 *   call alert            0x1F    0     0        alerted        caller
 *   its acknowledgement   0x20    0     0        caller         alerted
 *   radio check           0x24    0x10  0x00     checker        checked
 *   its answer            0x24    0x10  0x80     checker        checked
 *   radio check           0x24    0     0x80     checked        checker
 *   its answer            0x24    0     0x00     checked        checker
 *
 * Another value of octet 3 with opcode 0x24 is another service (remote monitor, disable ...): never taken.
 */

#include <string.h>

#include "dmr_csbk.h"

#define LAST_BLOCK 0x80
#define PREAMBLE   0x3D
#define ALERT      0x1F
#define ALERT_ACK  0x20
#define EXTENDED   0x24
#define FID_ETSI   0x00
#define FID_MOTO   0x10
#define STATUS     0x80 // octet 3 of the radio check

static uint32_t get_id(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static void put_id(uint8_t *p, uint32_t id)
{
    p[0] = (uint8_t)(id >> 16);
    p[1] = (uint8_t)(id >> 8);
    p[2] = (uint8_t)id;
}

bool dmr_csbk_parse(const uint8_t c[10], dmr_csbk_t *out)
{
    uint32_t first = get_id(&c[4]), second = get_id(&c[7]);
    bool moto = c[1] == FID_MOTO;

    memset(out, 0, sizeof(*out));
    memcpy(out->octets, c, sizeof(out->octets));
    if ((c[1] != FID_ETSI) && !moto) {
        return false;
    }
    out->to = first;
    out->from = second;
    switch (c[0]) {
        case LAST_BLOCK | ALERT:
            out->kind = DMR_CSBK_ALERT;
            break;
        case LAST_BLOCK | ALERT_ACK:
            out->kind = DMR_CSBK_ALERT_ACK;
            break;
        case LAST_BLOCK | EXTENDED:
            if ((c[3] & (uint8_t)~STATUS) != 0) {
                return false; // another service
            }
            out->kind = (((c[3] & STATUS) != 0) == moto) ? DMR_CSBK_CHECK_ANSWER : DMR_CSBK_CHECK;
            if (moto == (out->kind == DMR_CSBK_CHECK)) { // the checker first asking (0x10), or being answered (0)
                out->to = second;
                out->from = first;
            }
            break;
        default:
            return false;
    }
    return true;
}

// The preambles that announce the CSBK, then it (the CRCs added when sent)
static bool send(dmr_data_tx_t *tx, int preambles, const uint8_t csbk[10], uint32_t to, uint32_t from)
{
    if ((preambles < 0) || ((preambles + 1) > DMR_DATA_TX_MAX)) {
        return false;
    }
    memset(tx, 0, sizeof(*tx));
    for (int i = 0; i <= preambles; i++) {
        dmr_data_burst_t *b = &tx->burst[i];

        b->type = DMR_DATA_CSBK;
        b->length = 10;
        if (i == preambles) {
            memcpy(b->payload, csbk, 10);
        } else { // octet 2: a CSBK follows, to one radio
            b->payload[0] = LAST_BLOCK | PREAMBLE;
            b->payload[3] = (uint8_t)(preambles - i);
            put_id(&b->payload[4], to);
            put_id(&b->payload[7], from);
        }
    }
    tx->count = (uint8_t)(preambles + 1);
    return true;
}

bool dmr_csbk_request(dmr_data_tx_t *tx, int preambles, dmr_csbk_kind_t kind, uint32_t to, uint32_t from)
{
    uint8_t c[10] = {0};

    if (kind == DMR_CSBK_ALERT) {
        c[0] = LAST_BLOCK | ALERT;
        put_id(&c[4], to);
        put_id(&c[7], from);
    } else if (kind == DMR_CSBK_CHECK) {
        c[0] = LAST_BLOCK | EXTENDED;
        c[1] = FID_MOTO;
        put_id(&c[4], from);
        put_id(&c[7], to);
    } else {
        return false;
    }
    return send(tx, preambles, c, to, from);
}

bool dmr_csbk_answer(dmr_data_tx_t *tx, int preambles, const dmr_csbk_t *request)
{
    uint8_t c[10];

    memcpy(c, request->octets, sizeof(c));
    if (request->kind == DMR_CSBK_ALERT) {
        c[0] = LAST_BLOCK | ALERT_ACK;
        put_id(&c[4], request->from);
        put_id(&c[7], request->to);
    } else if (request->kind == DMR_CSBK_CHECK) {
        c[3] ^= STATUS;
    } else {
        return false;
    }
    return send(tx, preambles, c, request->from, request->to);
}

bool dmr_csbk_answers(const dmr_csbk_t *a, dmr_csbk_kind_t request, uint32_t own, uint32_t peer)
{
    dmr_csbk_kind_t wanted = (request == DMR_CSBK_ALERT) ? DMR_CSBK_ALERT_ACK : DMR_CSBK_CHECK_ANSWER;

    return (a->kind == wanted) &&
           (((a->to == own) && (a->from == peer)) || ((a->to == peer) && (a->from == own)));
}
