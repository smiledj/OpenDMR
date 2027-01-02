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
 * OpenDMR, service: a ring of records in the data flash (flash_ring.h). Which pages hold one is a map in RAM; an erase
 * takes tens of ms.
 */

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "flash.h"
#include "acars_demod.h"
#include "flash_ring.h"

#define PAGE         FLASH_RING_PAGE
#define SECTOR_PAGES FLASH_RING_SECTOR_PAGES
#define AT_SEQ       4
#define AT_CRC       30

_Static_assert((PAGE == FLASH_PAGE_SIZE) && ((SECTOR_PAGES * PAGE) == FLASH_SECTOR_SIZE), "the flash's pages");

static uint32_t address(const flash_ring_t *r, int page)
{
    return r->base + ((uint32_t)page * PAGE);
}

static bool is_held(const flash_ring_t *r, int page)
{
    return ((r->held[page / 32] >> (page % 32)) & 1) != 0;
}

static void hold(flash_ring_t *r, int page, bool on)
{
    taskENTER_CRITICAL();
    if (is_held(r, page) != on) {
        r->held[page / 32] ^= 1u << (page % 32);
        r->count = (uint16_t)(on ? (r->count + 1) : (r->count - 1));
    }
    taskEXIT_CRITICAL();
}

static uint16_t check_of(const uint8_t *p)
{
    return (uint16_t)(acars_crc(p, AT_CRC) ^ acars_crc(&p[AT_CRC + 2], PAGE - AT_CRC - 2));
}

static bool page_ok(const flash_ring_t *r, const uint8_t *p)
{
    return (memcmp(p, r->mark, 2) == 0) && ((p[AT_CRC] | (p[AT_CRC + 1] << 8)) == check_of(p));
}

uint32_t flash_ring_seq(const uint8_t *page)
{
    uint32_t seq;

    memcpy(&seq, &page[AT_SEQ], 4);
    return seq;
}

void flash_ring_open(flash_ring_t *r)
{
    uint8_t p[PAGE];
    uint32_t newest = 0;

    if (r->opened) {
        return;
    }
    for (int page = 0; page < r->pages; page++) {
        if (!flash_read_raw(address(r, page), p, 2) || (memcmp(p, r->mark, 2) != 0) ||
            !flash_read_raw(address(r, page), p, PAGE) || !page_ok(r, p)) {
            continue;
        }
        hold(r, page, true);
        if (flash_ring_seq(p) >= newest) {
            newest = flash_ring_seq(p);
            r->next = (uint16_t)((page + 1) % r->pages);
        }
    }
    r->next_seq = newest + 1;
    r->opened = true;
}

bool flash_ring_get(flash_ring_t *r, int index, uint8_t *p)
{
    int page = -1;

    taskENTER_CRITICAL();
    for (int i = 0, at = r->next; i < r->pages; i++) {
        at = (at + r->pages - 1) % r->pages;
        if (is_held(r, at) && (index-- == 0)) {
            page = at;
            break;
        }
    }
    taskEXIT_CRITICAL();
    return (page >= 0) && flash_read_raw(address(r, page), p, PAGE) && page_ok(r, p);
}

// The page for the next record: its sector erased when it begins one, or when the page isn't blank (stock data, a
// write cut by a power off)
static bool make_room(flash_ring_t *r)
{
    uint8_t p[PAGE];
    bool blank = flash_read_raw(address(r, r->next), p, PAGE);

    for (int i = 0; blank && (i < PAGE); i++) {
        blank = p[i] == 0xFF;
    }
    if (blank && ((r->next % SECTOR_PAGES) != 0)) {
        return true;
    }
    if (!blank) {
        r->next = (uint16_t)(((r->next + SECTOR_PAGES - 1) / SECTOR_PAGES * SECTOR_PAGES) % r->pages);
    }
    for (int i = 0; i < SECTOR_PAGES; i++) {
        hold(r, r->next + i, false);
    }
    return flash_erase_sector_raw(address(r, r->next));
}

bool flash_ring_put(flash_ring_t *r, uint8_t *p)
{
    flash_ring_open(r);
    if (!make_room(r)) {
        return false;
    }
    memcpy(p, r->mark, 2);
    memcpy(&p[AT_SEQ], &r->next_seq, 4);
    r->next_seq++;

    uint16_t check = check_of(p);
    p[AT_CRC] = (uint8_t)check;
    p[AT_CRC + 1] = (uint8_t)(check >> 8);

    int page = r->next;
    r->next = (uint16_t)((r->next + 1) % r->pages);
    if (!flash_program_raw(address(r, page), p, PAGE)) {
        return false;
    }
    hold(r, page, true);
    r->changes++;
    return true;
}

bool flash_ring_clear(flash_ring_t *r)
{
    bool ok = true;

    for (int s = 0; s < r->pages; s += SECTOR_PAGES) {
        bool any = false;

        for (int i = 0; i < SECTOR_PAGES; i++) {
            any = any || is_held(r, s + i);
            hold(r, s + i, false);
        }
        if (any && !flash_erase_sector_raw(address(r, s))) {
            ok = false;
        }
    }
    r->changes++;
    return ok;
}
