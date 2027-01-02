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

// The alerts of weather radio kept (#800), through power offs: the SAME headers heard on any channel with the 1050 Hz
// alarm tone or on the weather radio page, in the data flash after the ACARS messages (flash_ring.h); the page's
// settings; what an alert's codes mean
#ifndef DM32_WEATHER_STORE_H
#define DM32_WEATHER_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "same_demod.h"
#include "text.h"

#define WEATHER_STORE_BASE 0x6EC000 // raw (flash.h), to 0x6EE000
#define WEATHER_STORE_MAX  32

// As in the flash: a page
typedef struct {
    char mark[2];
    int8_t dbm;
    uint8_t areas;      // how many
    uint32_t seq;       // the newest has the highest
    uint32_t time;      // heard, seconds since 1970 UTC, 0: not known
    uint32_t frequency; // 10 Hz
    char originator[3]; // no '\0'
    char event[3];
    uint16_t valid_min; // from the issue on
    uint16_t day;       // issued: of the year, UTC
    uint16_t minute;    // of the day, UTC
    uint8_t copies;
    uint8_t zero;
    uint16_t check;
    char from[8]; // '\0' filled
    char area[SAME_AREAS_MAX][6];
    uint8_t zeros[30];
} weather_alert_t;

void weather_store_open(void); // the flash looked through (the first time)
int weather_store_count(void);
bool weather_store_get(int index, weather_alert_t *out); // 0: the newest
bool weather_store_put(weather_alert_t *a);
bool weather_store_clear(void);
uint32_t weather_store_changes(void); // counts the alerts stored and the clearings
void weather_store_tick(void);        // the input task: the receiver's alerts stored and shown

// The page's settings, in the codeplug's custom data
typedef struct {
    uint8_t version;
    uint8_t channel; // 0 .. 6
    uint8_t always;  // 1: all heard, 0: the alerts only
    uint8_t zero;
} weather_settings_t;
void weather_settings_load(weather_settings_t *s);
void weather_settings_save(const weather_settings_t *s);

const char *weather_event_name(const weather_alert_t *a, char *own); // unknown: its three letters, in own[4]
text_id_t weather_originator(const weather_alert_t *a);              // TEXT_COUNT: unknown
// Its area i for people: "OH 173" (the state, the county's FIPS code), a part of it "OH 173 NW", a whole state "OH",
// "US"; as it is when it isn't one of these
void weather_area(const weather_alert_t *a, int i, char *out, size_t size);
// When it was issued, seconds since 1970 UTC: the year the one nearest to when it was heard; 0: that isn't known
uint32_t weather_issued(const weather_alert_t *a);

#endif
