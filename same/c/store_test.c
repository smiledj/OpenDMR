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

// PC test of src/services/weather_store.c on a simulated flash (tools/custom_data/flashsim.c): the alerts kept, their
// codes in words. Exit 1: a check failed.

#include <stdio.h>
#include <time.h>

#include "flashsim.h"
#include "weather_store.c" // its state set back: a restart

static int failed;

#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            printf("FAILED line %d: %s\n", __LINE__, #x);                                                              \
            failed++;                                                                                                  \
        }                                                                                                              \
    } while (0)

static uint32_t now = 1780943400; // 2026-06-08 18:30 UTC
static same_message_t sent;
static bool waiting;
static int notices;
static uint8_t page_flag;

bool datetime_is_valid(void) { return true; }
uint32_t datetime_now(void) { return now; }
void datetime_to_fields(uint32_t s, datetime_fields_t *f)
{
    time_t t = (time_t)s;
    struct tm *g = gmtime(&t);

    *f = (datetime_fields_t){(uint16_t)(g->tm_year + 1900), (uint8_t)(g->tm_mon + 1), (uint8_t)g->tm_mday,
                             (uint8_t)g->tm_hour, (uint8_t)g->tm_min, (uint8_t)g->tm_sec};
}
uint32_t datetime_from_fields(const datetime_fields_t *f) // the first of January only
{
    uint32_t days = 0;

    CHECK((f->month == 1) && (f->day == 1));
    for (int y = 1970; y < f->year; y++) {
        days += ((y % 4) == 0) ? 366 : 365;
    }
    return days * 86400u;
}
bool radio_get_channel(codeplug_channel_t *c)
{
    memset(c, 0, sizeof(*c));
    c->rx_freq = 16255000;
    c->not_in_codeplug_flag = page_flag;
    return true;
}
bool aprs_radio_same(same_message_t *m, int *dbm)
{
    *m = sent;
    *dbm = -87;
    return waiting;
}
bool ui_notify_text(text_id_t a, const char *b, ui_notice_kind_t k, uint32_t ms)
{
    (void)a, (void)k, (void)ms;
    CHECK(strcmp(b, "TEXT") == 0);
    notices++;
    return true;
}
const char *text(text_id_t id) { return (id < TEXT_COUNT) ? "TEXT" : NULL; }
bool custom_data_read(uint32_t t, uint8_t *d, uint32_t n) { (void)t, (void)d, (void)n; return false; }
bool custom_data_write(uint32_t t, const uint8_t *d, uint32_t n) { (void)t, (void)d, (void)n; return true; }

static bool area_is(const char *code, const char *want)
{
    static weather_alert_t a;
    char out[12];

    memcpy(a.area[1], code, 6);
    weather_area(&a, 1, out, sizeof(out));
    return strcmp(out, want) == 0;
}

int main(void)
{
    weather_alert_t a;
    char own[4];

    flashsim_reset();
    weather_store_open();
    CHECK(weather_store_count() == 0);
    strcpy(sent.text, "ZCZC-WXR-TOR-039173-039051-139069+0030-1591829-KCLE/NWS-");
    strcpy(sent.originator, "WXR");
    strcpy(sent.event, "TOR");
    strcpy(sent.from, "KCLE/NWS");
    sent.areas = 3;
    sent.valid_min = 30;
    sent.day = 159;
    sent.minute = (18 * 60) + 29;
    waiting = true;
    weather_store_tick();
    CHECK((weather_store_count() == 1) && (notices == 1));
    page_flag = CODEPLUG_WEATHER;
    weather_store_tick();
    CHECK((weather_store_count() == 2) && (notices == 1));

    memset(held, 0, sizeof(held)); // a restart
    ring.next = ring.count = 0;
    ring.opened = false;
    weather_store_open();
    CHECK(weather_store_get(0, &a) && (a.seq == 2) && (a.frequency == 16255000) && (a.dbm == -87) && (a.areas == 3));
    CHECK((memcmp(a.area[2], "139069", 6) == 0) && (memcmp(a.from, "KCLE/NWS", 8) == 0) && !weather_store_get(2, &a));
    CHECK(weather_store_get(0, &a) && (weather_issued(&a) == 1780943340)); // 18:29
    a.day = 365; // heard on 1 January
    a.time = 1767225700;
    CHECK(weather_issued(&a) == (1767225600u - 86400u + (a.minute * 60u)));
    CHECK((strcmp(weather_event_name(&a, own), "TEXT") == 0) && (weather_originator(&a) == TEXT_WX_BY_NWS));
    memcpy(a.event, "XYZ", 3);
    CHECK(strcmp(weather_event_name(&a, own), "XYZ") == 0);

    CHECK(area_is("039173", "OH 173") && area_is("139069", "OH 069 NW") && area_is("039000", "OH") &&
          area_is("000000", "US") && area_is("098001", "SL 001") && area_is("099001", "099001") &&
          area_is("003001", "003001") && area_is("A39173", "A39173") && area_is("078010", "VI 010"));

    for (int i = 0; i < 100; i++) {
        weather_store_tick();
        CHECK((weather_store_count() >= 17) || (i < 15));
        CHECK(weather_store_count() <= WEATHER_STORE_MAX);
    }
    CHECK(weather_store_clear() && (weather_store_count() == 0));
    CHECK(flashsim_memory[WEATHER_STORE_BASE - 1] == 0xFF);
    CHECK(flashsim_memory[WEATHER_STORE_BASE + (WEATHER_STORE_MAX * 256u)] == 0xFF);
    printf("%s\n", failed ? "FAILED" : "all right");
    return failed ? 1 : 0;
}
