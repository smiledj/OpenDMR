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

// The squelch of a channel whose receive tone is an alarm tone (tones.h TONES_ALARM, #800), and of the weather radio
// page: closed until the tone, or a SAME header, is heard (same_demod.c, run by aprs_radio.c), then open until the
// signal ends (1750 Hz) or the message does (1050 Hz: the carrier of weather radio never goes; after ALARM_TONE_MAX_MS
// at the latest). The radio task's
#ifndef DM32_ALARM_TONE_H
#define DM32_ALARM_TONE_H

#include <stdbool.h>
#include <stdint.h>

#define ALARM_TONE_MAX_MS (5 * 60 * 1000) // since the last tone or header: a message has 2 minutes (NWSI 10-1712)

void alarm_tone_reset(void);        // another channel
void alarm_tone_carrier_lost(void); // the squelch closed: 1750 Hz waits for its tone again; an alert goes on after a fade
// The squelch, each time it is looked at; tone: TONES_ALARM_1050 or _1750. True: open
bool alarm_tone_pass(uint16_t tone);
bool alarm_tone_open(void); // any task: an alert is on the air (or a call after its 1750 Hz)

#endif
