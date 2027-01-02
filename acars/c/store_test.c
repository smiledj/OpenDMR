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

// PC test of src/services/acars_store.c on a simulated flash (tools/custom_data/flashsim.c): the newest messages kept
// through restarts, power cuts while writing, whatever was in the area before. Exit 1: a check failed.

#include <stdio.h>
#include <stdlib.h>

#include "flashsim.h"
#include "acars_store.c" // its state set back: a restart

static int failed;

#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            printf("FAILED line %d: %s\n", __LINE__, #x);                                                              \
            failed++;                                                                                                  \
        }                                                                                                              \
    } while (0)

bool datetime_is_valid(void) { return true; }
uint32_t datetime_now(void) { return 1000; }
int radio_signal_dbm(void) { return -90; }
bool radio_get_channel(codeplug_channel_t *c) { (void)c; return false; }
bool acars_radio_get(acars_message_t *m, int *dbm) { (void)m; (void)dbm; return false; }

static void restart(void)
{
    memset(held, 0, sizeof(held));
    ring.next = 0;
    ring.count = 0;
    ring.opened = false;
    acars_store_open();
}

static void message(uint32_t tag, acars_record_t *r)
{
    acars_message_t *m = &r->message;

    memset(r, 0, sizeof(*r));
    r->time = 5000 + tag;
    r->frequency = 13155000 + tag;
    r->dbm = (int8_t)-(int)(tag % 120);
    m->mode = '2';
    snprintf(m->reg, sizeof(m->reg), "C-%04u", (unsigned)(tag % 10000));
    memcpy(m->label, "H1", 3);
    m->downlink = (tag % 3) != 0;
    m->block = m->downlink ? '5' : 'B';
    m->more = (tag % 5) == 0;
    m->corrected = (tag % 7) == 0;
    if (m->downlink) {
        snprintf(m->number, sizeof(m->number), "M%02uA", (unsigned)(tag % 100));
        snprintf(m->flight, sizeof(m->flight), "AC%04u", (unsigned)(tag % 10000));
    }
    m->length = (uint8_t)((tag * 37) % ((m->downlink ? 210 : 220) + 1));
    for (int i = 0; i < m->length; i++) {
        m->text[i] = (char)('A' + ((tag + (uint32_t)i) % 26));
    }
}

static void put(uint32_t tag)
{
    acars_record_t r;

    message(tag, &r);
    CHECK(acars_store_put(&r));
}

// The list is the messages newest, newest - 1, ... as they were put
static void check(uint32_t newest)
{
    acars_record_t want, got;

    for (int i = 0; i < acars_store_count(); i++) {
        message(newest - (uint32_t)i, &want);
        CHECK(acars_store_get(i, &got));
        want.seq = got.seq;
        CHECK(memcmp(&want, &got, sizeof(got)) == 0);
    }
    CHECK(!acars_store_get(acars_store_count(), &got));
}

int main(void)
{
    flashsim_reset();
    restart();
    CHECK(acars_store_count() == 0);
    for (uint32_t t = 1; t <= 700; t++) {
        put(t);
        CHECK(acars_store_count() == (int)((t <= 256) ? t : (241 + ((t - 1) % 16))));
        if (((t % 97) == 0) || (t == 256) || (t == 257)) {
            check(t);
            restart();
            check(t);
        }
    }
    CHECK(acars_store_clear() && (acars_store_count() == 0));
    restart();
    CHECK(acars_store_count() == 0);

    // stock data in the area, none of it taken for messages, all of it written over in time
    for (uint32_t i = 0; i < (ACARS_STORE_SECTORS * 4096u); i++) {
        flashsim_memory[ACARS_STORE_BASE + i] = (uint8_t)rand();
    }
    restart();
    CHECK(acars_store_count() == 0);
    for (uint32_t t = 1; t <= 300; t++) {
        put(t);
    }
    check(300);

    // a page cut by a power off: that message lost, the others and the next ones there
    flashsim_memory[ACARS_STORE_BASE + ((uint32_t)ring.next * 256u)] = 'A';
    restart();
    int before = acars_store_count();
    put(301);
    CHECK((acars_store_count() == (before + 1)) || (acars_store_count() == (before - 15)));
    check(301);
    restart();
    check(301);

    // nothing outside the area
    CHECK(flashsim_memory[ACARS_STORE_BASE - 1] == 0xFF);
    CHECK(flashsim_memory[ACARS_STORE_BASE + (ACARS_STORE_SECTORS * 4096u)] == 0xFF);
    printf("%s\n", failed ? "FAILED" : "all right");
    return failed ? 1 : 0;
}
