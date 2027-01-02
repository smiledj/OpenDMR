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
 * OpenDMR, service: the zones the "all channels" scan covers (#586).
 */

#ifndef DM32_SCAN_ZONES_H
#define DM32_SCAN_ZONES_H

#include <stdbool.h>
#include <stdint.h>

// By the zone's place in the codeplug (codeplug_zone_t.index, 0 .. 67), kept in the flash. None chosen: the scan of
// "all channels" covers them all, as before; some: only the channels of those zones. Another zone's scan is its own
void scan_zones_load(void);
bool scan_zones_has(int zone_index);
void scan_zones_set(int zone_index, bool on); // written at once
int scan_zones_count(void);                   // how many are chosen

// The priority channel (#548): a channel scan of a zone that has it looks at it every 2 s (channel_screen.c)
int scan_priority_channel(void);  // its number, 0: none
void scan_priority_set(int number); // 0: none; written at once

// What the VFO scan identifies (#573, scan_ident.c): a bit a kind of signal, 0 none (the scan as without it)
#define SCAN_IDENTIFY_DMR    0x01
#define SCAN_IDENTIFY_P25    0x02
#define SCAN_IDENTIFY_NXDN   0x04
#define SCAN_IDENTIFY_YSF    0x08
#define SCAN_IDENTIFY_DSTAR  0x10
#define SCAN_IDENTIFY_M17    0x20
#define SCAN_IDENTIFY_ANALOG 0x40
#define SCAN_IDENTIFY_TETRA  0x80
uint8_t scan_identify(void);
void scan_identify_set(uint8_t kinds); // written at once
// The VFO scan's picture (#747): the spectrum and waterfall (scan_view.h), or off: the frequency alone, large
bool scan_spectrum(void);
void scan_spectrum_set(bool on); // written at once

#endif
