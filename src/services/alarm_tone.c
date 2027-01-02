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
 * OpenDMR, service: the alarm tone squelch, alarm_tone.h.
 */

#include "alarm_tone.h"
#include "aprs_radio.h"
#include "systime.h"
#include "tones.h"

// The tone so long: a voice or music holds 1050 Hz for a moment (the alarm lasts 8 - 10 s, a 1750 Hz burst half a second)
#define TONE_1050_MS 250
#define TONE_1750_MS 100

static volatile bool open;
static bool counted;     // the counts below taken once on this channel
static bool until_carrier;
static uint32_t opened_ms;
static uint32_t headers, ends; // aprs_radio_same_stats as last seen

void alarm_tone_reset(void)
{
    open = false;
    counted = false;
}

void alarm_tone_carrier_lost(void)
{
    if (until_carrier) {
        open = false;
    }
}

bool alarm_tone_open(void)
{
    return open;
}

bool alarm_tone_pass(uint16_t tone)
{
    uint32_t now = systime_get_ms();
    uint32_t heard = aprs_radio_same_stats.headers;
    uint32_t ended = aprs_radio_same_stats.ends;

    until_carrier = (tone == TONES_ALARM_1750);
    if (!counted) {
        headers = heard;
        ends = ended;
        counted = true;
    }
    if (open && !until_carrier && ((ended != ends) || ((now - opened_ms) >= ALARM_TONE_MAX_MS))) {
        open = false;
    }
    if ((aprs_radio_alarm_ms() >= (until_carrier ? TONE_1750_MS : TONE_1050_MS)) ||
        (!until_carrier && (heard != headers))) {
        open = true;
        opened_ms = now;
    }
    headers = heard;
    ends = ended;
    return open;
}
