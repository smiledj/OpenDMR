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
 * OpenDMR, service: the ACARS messages kept (acars_store.h, #759). Written by the input task only (acars_store_tick();
 * an erase takes tens of ms), or cleared by the UI task.
 */

#include <string.h>

#include "datetime.h"
#include "flash_ring.h"
#include "radio.h"
#include "codeplug.h"
#include "acars_radio.h"
#include "acars_store.h"

#define PAGE      FLASH_RING_PAGE
#define AT_TEXT   32
#define FROM_AIR  1
#define MORE      2
#define CORRECTED 4

_Static_assert((AT_TEXT + ACARS_TEXT_MAX) <= PAGE, "a message fits in a page");

static uint32_t held[ACARS_STORE_MAX / 32];
static flash_ring_t ring = {.base = ACARS_STORE_BASE, .pages = ACARS_STORE_MAX, .mark = {'A', 'C'}, .held = held};

void acars_store_open(void)
{
    flash_ring_open(&ring);
}

int acars_store_count(void)
{
    return ring.count;
}

uint32_t acars_store_changes(void)
{
    return ring.changes;
}

bool acars_store_get(int index, acars_record_t *out)
{
    uint8_t p[PAGE];

    if (!flash_ring_get(&ring, index, p) || (p[28] > ACARS_TEXT_MAX)) {
        return false;
    }

    acars_message_t *m = &out->message;
    const uint8_t *t = &p[AT_TEXT];

    memset(out, 0, sizeof(*out));
    out->dbm = (int8_t)p[3];
    out->seq = flash_ring_seq(p);
    memcpy(&out->time, &p[8], 4);
    memcpy(&out->frequency, &p[12], 4);
    m->downlink = (p[2] & FROM_AIR) != 0;
    m->more = (p[2] & MORE) != 0;
    m->corrected = (p[2] & CORRECTED) ? 1 : 0;
    m->mode = p[16];
    m->ack = p[17];
    memcpy(m->label, &p[18], 2);
    m->block = p[20];
    memcpy(m->reg, &p[21], 7);
    m->length = p[28];
    if (m->downlink && (m->length >= 10)) {
        memcpy(m->number, t, 4);
        memcpy(m->flight, &t[4], 6);
        m->length = (uint8_t)(m->length - 10);
        t += 10;
    }
    memcpy(m->text, t, m->length);
    return true;
}

bool acars_store_put(acars_record_t *r)
{
    const acars_message_t *m = &r->message;
    uint8_t p[PAGE];
    uint8_t *t = &p[AT_TEXT];

    memset(p, 0, sizeof(p));
    p[3] = (uint8_t)r->dbm;
    memcpy(&p[8], &r->time, 4);
    memcpy(&p[12], &r->frequency, 4);
    p[16] = m->mode;
    p[17] = m->ack;
    memcpy(&p[18], m->label, 2);
    p[20] = m->block;
    memcpy(&p[21], m->reg, strlen(m->reg));
    p[28] = m->length;
    p[2] = (uint8_t)((m->downlink ? FROM_AIR : 0) | (m->more ? MORE : 0) | (m->corrected ? CORRECTED : 0));
    if (m->downlink && (m->flight[0] != '\0')) {
        memcpy(t, m->number, 4);
        memcpy(&t[4], m->flight, 6);
        t += 10;
        p[28] = (uint8_t)(m->length + 10);
    }
    memcpy(t, m->text, m->length);

    bool ok = flash_ring_put(&ring, p);

    r->seq = flash_ring_seq(p);
    return ok;
}

bool acars_store_clear(void)
{
    return flash_ring_clear(&ring);
}

void acars_store_tick(void)
{
    acars_record_t r;
    int dbm;

    if (!acars_radio_get(&r.message, &dbm)) {
        return;
    }
    codeplug_channel_t channel;

    r.time = datetime_is_valid() ? datetime_now() : 0;
    r.frequency = radio_get_channel(&channel) ? channel.rx_freq : 0;
    r.dbm = (int8_t)((dbm < -127) ? -127 : ((dbm > 127) ? 127 : dbm));
    (void)acars_store_put(&r);
}
