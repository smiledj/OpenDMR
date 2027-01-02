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
 * PC test of the call alert's and the radio check's CSBKs (src/services/dmr_csbk.c, #771).
 */

#include <stdio.h>
#include <string.h>

#include "dmr_csbk.h"

static int failures;

#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            printf("FAIL line %d: %s\n", __LINE__, #x);                                                                \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

#define A 0x123456u // asks
#define B 0xABCDEFu // is asked

static const uint8_t *last(const dmr_data_tx_t *tx)
{
    return tx->burst[tx->count - 1].payload;
}

static void round_trip(dmr_csbk_kind_t kind, const uint8_t request[10], const uint8_t reply[10])
{
    dmr_data_tx_t tx;
    dmr_csbk_t c;

    CHECK(dmr_csbk_parse(request, &c));
    CHECK((c.kind == kind) && (c.from == A) && (c.to == B));
    CHECK(!dmr_csbk_answers(&c, kind, A, B)); // our own request repeated is no answer
    CHECK(dmr_csbk_answer(&tx, 2, &c));
    CHECK((tx.count == 3) && (memcmp(last(&tx), reply, 10) == 0));
    CHECK(dmr_csbk_parse(last(&tx), &c));
    CHECK((c.from == B) && (c.to == A));
    CHECK(dmr_csbk_answers(&c, kind, A, B));
    CHECK(!dmr_csbk_answers(&c, kind, A, B + 1));
    CHECK(!dmr_csbk_answers(&c, (kind == DMR_CSBK_ALERT) ? DMR_CSBK_CHECK : DMR_CSBK_ALERT, A, B));
    CHECK(!dmr_csbk_answer(&tx, 2, &c)); // an answer is not answered
}

int main(void)
{
    static const uint8_t alert[10] = {0x9F, 0, 0, 0, 0xAB, 0xCD, 0xEF, 0x12, 0x34, 0x56};
    static const uint8_t alert_ack[10] = {0xA0, 0, 0, 0, 0x12, 0x34, 0x56, 0xAB, 0xCD, 0xEF};
    static const uint8_t alert_10[10] = {0x9F, 0x10, 0, 0, 0xAB, 0xCD, 0xEF, 0x12, 0x34, 0x56};
    static const uint8_t alert_ack_10[10] = {0xA0, 0x10, 0, 0, 0x12, 0x34, 0x56, 0xAB, 0xCD, 0xEF};
    static const uint8_t check[10] = {0xA4, 0x10, 0, 0, 0x12, 0x34, 0x56, 0xAB, 0xCD, 0xEF};
    static const uint8_t check_answer[10] = {0xA4, 0x10, 0, 0x80, 0x12, 0x34, 0x56, 0xAB, 0xCD, 0xEF};
    static const uint8_t check_etsi[10] = {0xA4, 0, 0, 0x80, 0xAB, 0xCD, 0xEF, 0x12, 0x34, 0x56};
    static const uint8_t check_etsi_answer[10] = {0xA4, 0, 0, 0, 0xAB, 0xCD, 0xEF, 0x12, 0x34, 0x56};
    dmr_data_tx_t tx;
    dmr_csbk_t c;

    round_trip(DMR_CSBK_ALERT, alert, alert_ack);
    round_trip(DMR_CSBK_ALERT, alert_10, alert_ack_10);
    round_trip(DMR_CSBK_CHECK, check, check_answer);
    round_trip(DMR_CSBK_CHECK, check_etsi, check_etsi_answer);

    // what we send
    CHECK(dmr_csbk_request(&tx, 2, DMR_CSBK_ALERT, B, A) && (memcmp(last(&tx), alert, 10) == 0));
    CHECK(dmr_csbk_request(&tx, 2, DMR_CSBK_CHECK, B, A) && (memcmp(last(&tx), check, 10) == 0));
    CHECK(tx.count == 3);
    for (int i = 0; i < 2; i++) { // the preambles: a CSBK follows, how many bursts, to B from A
        const uint8_t p[10] = {0xBD, 0, 0, (uint8_t)(2 - i), 0xAB, 0xCD, 0xEF, 0x12, 0x34, 0x56};

        CHECK((tx.burst[i].type == DMR_DATA_CSBK) && (memcmp(tx.burst[i].payload, p, 10) == 0));
        CHECK(!dmr_csbk_parse(tx.burst[i].payload, &c));
    }
    CHECK(!dmr_csbk_request(&tx, 2, DMR_CSBK_CHECK_ANSWER, B, A));

    // the other services of the opcode (remote monitor, disable ...), other feature sets, not the last block
    for (int v = 0; v < 256; v++) {
        uint8_t o[10];

        memcpy(o, check, sizeof(o));
        o[3] = (uint8_t)v;
        CHECK(dmr_csbk_parse(o, &c) == ((v == 0) || (v == 0x80)));
        o[1] = 0;
        CHECK(dmr_csbk_parse(o, &c) == ((v == 0) || (v == 0x80)));
        o[1] = 0x68;
        CHECK(!dmr_csbk_parse(o, &c));
        memcpy(o, check, sizeof(o));
        o[0] = (uint8_t)v;
        CHECK(dmr_csbk_parse(o, &c) == ((v == 0x9F) || (v == 0xA0) || (v == 0xA4)));
    }
    if (failures == 0) {
        printf("OK\n");
    }
    return failures ? 1 : 0;
}
