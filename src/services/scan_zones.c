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
 * OpenDMR, service: the zones the "all channels" scan covers (#586): a bit a zone in a block of our own in the
 * settings' sector, after the frequency calibration (freq_cal.c, 0x6150). A codeplug written by the CPS may move the
 * zones: the choice is by their place, so it is checked again after one (the manual). The priority channel (#548) in
 * its spare bytes: a channel number, 0xFFFF (the blank of a block before it) none. In the last one what the VFO scan
 * identifies (#573), in the last zones' bits (the codeplug has 68) the scan's picture (#747) and TETRA (#754).
 */

#include <string.h>
#include "flash.h"
#include "scan_zones.h"
#include "codeplug.h"

#define ADDRESS 0x6160     // after freq_cal.c's block (0x6150, 16 bytes)
#define MAGIC   0x314E5A53 // "SZN1"
#define ZONES   68         // the codeplug's
#define BYTES   9          // for them
#define PLAIN   0x80       // in the last byte: the VFO scan without its spectrum
#define TETRA   0x40       // ... and SCAN_IDENTIFY_TETRA (identify has no bit left)

typedef struct {
    uint32_t magic;
    uint8_t bits[BYTES];
    uint8_t priority[2]; // the priority channel, little endian; 0xFFFF / out of range: none
    uint8_t identify;    // SCAN_IDENTIFY_x but TETRA; the top bit set (0xFF, a block before it): none
} block_t;
_Static_assert(sizeof(block_t) == 16, "the block's size is its place in the window");

static block_t block;

void scan_zones_load(void)
{
    if (!flash_read(ADDRESS, (uint8_t *)&block, sizeof(block)) || (block.magic != MAGIC)) {
        memset(&block, 0xFF, sizeof(block));
        block.magic = MAGIC;
        memset(block.bits, 0, sizeof(block.bits));
    }
}

bool scan_zones_has(int zone_index)
{
    return (zone_index >= 0) && (zone_index < ZONES) && ((block.bits[zone_index / 8] >> (zone_index % 8)) & 1);
}

void scan_zones_set(int zone_index, bool on)
{
    if ((zone_index < 0) || (zone_index >= ZONES) || (scan_zones_has(zone_index) == on)) {
        return;
    }
    block.bits[zone_index / 8] ^= (uint8_t)(1u << (zone_index % 8));
    (void)flash_write(ADDRESS, (const uint8_t *)&block, sizeof(block));
}

int scan_zones_count(void)
{
    int n = 0;

    for (int i = 0; i < ZONES; i++) {
        n += scan_zones_has(i) ? 1 : 0;
    }
    return n;
}

int scan_priority_channel(void)
{
    int number = block.priority[0] | (block.priority[1] << 8);

    return ((number >= CODEPLUG_CHANNELS_MIN) && (number <= CODEPLUG_CHANNELS_MAX)) ? number : 0;
}

void scan_priority_set(int number)
{
    if ((number < CODEPLUG_CHANNELS_MIN) || (number > CODEPLUG_CHANNELS_MAX)) {
        number = 0xFFFF;
    }
    if (number == (block.priority[0] | (block.priority[1] << 8))) {
        return;
    }
    block.priority[0] = (uint8_t)number;
    block.priority[1] = (uint8_t)(number >> 8);
    (void)flash_write(ADDRESS, (const uint8_t *)&block, sizeof(block));
}

uint8_t scan_identify(void)
{
    return (uint8_t)(((block.identify & 0x80) ? 0 : block.identify) |
                     ((block.bits[BYTES - 1] & TETRA) ? SCAN_IDENTIFY_TETRA : 0));
}

void scan_identify_set(uint8_t kinds)
{
    if (kinds != scan_identify()) {
        block.identify = (uint8_t)(kinds & ~SCAN_IDENTIFY_TETRA);
        block.bits[BYTES - 1] = (uint8_t)((block.bits[BYTES - 1] & ~TETRA) | ((kinds & SCAN_IDENTIFY_TETRA) ? TETRA : 0));
        (void)flash_write(ADDRESS, (const uint8_t *)&block, sizeof(block));
    }
}

bool scan_spectrum(void)
{
    return (block.bits[BYTES - 1] & PLAIN) == 0;
}

void scan_spectrum_set(bool on)
{
    if (on != scan_spectrum()) {
        block.bits[BYTES - 1] ^= PLAIN;
        (void)flash_write(ADDRESS, (const uint8_t *)&block, sizeof(block));
    }
}
