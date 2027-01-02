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

#ifndef DM32_ICONS_LARGE_H
#define DM32_ICONS_LARGE_H

#include <stdint.h>

// The large icons of the icon menus (tools/image/mkicons.py draws them, in this order)
typedef enum {
    ICONS_LARGE_ZONE,
    ICONS_LARGE_CONTACTS,
    ICONS_LARGE_LAST_HEARD,
    ICONS_LARGE_MESSAGES,
    ICONS_LARGE_APRS,
    ICONS_LARGE_FM_RADIO,
    ICONS_LARGE_TOOLS,
    ICONS_LARGE_OPTIONS,
    ICONS_LARGE_ABOUT,
    ICONS_LARGE_RSSI,
    ICONS_LARGE_FREQ_DETECT,
    ICONS_LARGE_LOCKOUTS,
    ICONS_LARGE_GPS,
    ICONS_LARGE_SATELLITE,
    ICONS_LARGE_SSTV,
    ICONS_LARGE_ACARS,
    ICONS_LARGE_WEATHER,
    ICONS_LARGE_GENERAL,
    ICONS_LARGE_RADIO,
    ICONS_LARGE_DISPLAY,
    ICONS_LARGE_SOUND,
    ICONS_LARGE_KEYS,
    ICONS_LARGE_LANGUAGE,
    ICONS_LARGE_CALIBRATION,
    ICONS_LARGE_FREQ_CAL,
    ICONS_LARGE_CONTACT,
    ICONS_LARGE_CONTACT_ADD,
    ICONS_LARGE_INBOX,
    ICONS_LARGE_OUTBOX,
    ICONS_LARGE_WRITE,
    ICONS_LARGE_PRESETS,
    ICONS_LARGE_BEACON,
    ICONS_LARGE_HANDSET,
    ICONS_LARGE_CHIP,
    ICONS_LARGE_COUNT
} icons_large_id_t;

#define ICONS_LARGE_SIZE  40 // 40 x 40 px
#define ICONS_LARGE_BYTES ((ICONS_LARGE_SIZE * ICONS_LARGE_SIZE) / 2)

// 4 bit coverage, two pixels a byte: fb_draw_levels()
extern const uint8_t icons_large[ICONS_LARGE_COUNT][ICONS_LARGE_BYTES];

#endif
