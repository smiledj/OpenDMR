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

// Records of a page (256 bytes) in the raw data flash, kept through power offs: a ring of sectors, a record in each
// page, the oldest sector erased for the newest record (acars_store.c, weather_store.c). Of a page the ring has the
// octets 0, 1 (the mark), 4 .. 7 (a number counted on) and 30, 31 (the check: acars_crc() of what is before it and of
// what is after it, one xor the other); the rest is the record's. One task puts, another may read
#ifndef DM32_FLASH_RING_H
#define DM32_FLASH_RING_H

#include <stdbool.h>
#include <stdint.h>

#define FLASH_RING_PAGE         256
#define FLASH_RING_SECTOR_PAGES 16

typedef struct {
    uint32_t base;      // raw (flash.h), at a sector's start
    uint16_t pages;     // of whole sectors, a multiple of 32
    char mark[2];
    uint32_t *held;     // pages / 32 words: the pages with a record
    // its state
    uint32_t next_seq;
    uint32_t changes;   // counts the records put and the clearings
    uint16_t next;      // the page written next
    uint16_t count;
    bool opened;
} flash_ring_t;

void flash_ring_open(flash_ring_t *r); // the flash looked through (the first time)
bool flash_ring_get(flash_ring_t *r, int index, uint8_t *page); // 0: the newest
bool flash_ring_put(flash_ring_t *r, uint8_t *page); // its mark, number and check filled in
bool flash_ring_clear(flash_ring_t *r);
uint32_t flash_ring_seq(const uint8_t *page);

#endif
