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
#ifndef DM32_SCAN_IDENT_H
#define DM32_SCAN_IDENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "codeplug.h"
#include "list_screen.h"
#include "ident_radio.h"

/* The VFO scan's identification (#573): what a signal the sweep found is, one of the kinds checked in the scan page's
   menu (scan_zones.h SCAN_IDENTIFY_x; none: the scan as without it). The digital modes first (ident_radio.h), then
   TETRA (tetra_radio.h, #754), then FM for a carrier. What was found is kept until power off, and not looked at again
   for a minute. */

typedef enum {
    SCAN_IDENT_BUSY,
    SCAN_IDENT_NO,     // nothing, or a kind that isn't checked: the sweep goes on
    SCAN_IDENT_WANTED, // a kind that is checked: scan_ident_result()
    SCAN_IDENT_UNKNOWN, // scan_ident_known() only: to be identified
} scan_ident_t;

bool scan_ident_on(void); // a kind is checked
// Signal at frequency (dBm) found a moment ago: what it was then
scan_ident_t scan_ident_known(uint32_t frequency, int dbm);
void scan_ident_start(uint32_t frequency, int dbm);
scan_ident_t scan_ident_poll(void);
uint32_t scan_ident_frequency(void);          // the one being identified, or the last WANTED
int scan_ident_dbm(void);                      // its signal as the sweep found it
const ident_result_t *scan_ident_result(void); // the last WANTED
// The channel to receive while it is identified: c, the VFO's, changed to it
void scan_ident_channel(codeplug_channel_t *c);

// The signals found, of the kinds checked, the last first: false: no such row. what: "DMR CC1 TS2"
bool scan_ident_row(int index, uint32_t *frequency, char *what, size_t size, int *dbm);
extern const ui_pick_list_t scan_ident_kinds_list; // the kinds, a checkbox each
extern const ui_pick_list_t scan_ident_found_list; // the signals found: one picked goes to the VFO
void scan_ident_kinds_format(char *buffer, size_t size); // "Off", the kind, or how many

#endif
