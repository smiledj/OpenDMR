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
 * OpenDMR, service: the SSTV images in the data flash (#662, #778), sstv_store.h. Written with the raw functions a page
 * at a time onto sectors erased beforehand (the next one erased when one is begun: no erase of up to 0.4 s between two
 * frames), read through the window. No table of the images is kept in the flash: their headers are looked for (some
 * 500 short reads at most), so a power cut leaves nothing to repair.
 */

#include <string.h>

#include "flash.h"
#include "sstv_store.h"

#define VERSION    1
#define SECTORS    ((SSTV_STORE_END - SSTV_STORE_BASE) / FLASH_SECTOR_SIZE)
#define TX_SECTOR  ((SSTV_STORE_TX - SSTV_STORE_BASE) / FLASH_SECTOR_SIZE)

// A received image's place, in sectors from SSTV_STORE_BASE
typedef struct {
    uint16_t first;
    uint16_t end; // the one after its last
    uint32_t number;
} place_t;

static uint32_t address(uint32_t sector)
{
    return SSTV_STORE_BASE + (sector * FLASH_SECTOR_SIZE);
}

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v);
    put16(p + 2, v >> 16);
}

// The image's header; NULL: none of ours there
static const sstv_mode_info *read_head(uint32_t base, uint8_t h[SSTV_SLOT_HEAD])
{
    if (!flash_read(base, h, 4) || (memcmp(h, "SSTV", 4) != 0) || !flash_read(base, h, SSTV_SLOT_HEAD) ||
        (h[4] != VERSION)) {
        return NULL;
    }
    const sstv_mode_info *m = sstv_mode_get((sstv_mode)sstv_mode_of_vis(h[5]));
    if ((m == NULL) || (le16(&h[8]) != m->cols) || (le16(&h[10]) != m->lines) || (le16(&h[12]) != sstv_frames(m)) ||
        (le16(&h[14]) != m->record)) {
        return NULL;
    }
    return m;
}

static uint32_t number_of(const uint8_t h[SSTV_SLOT_HEAD])
{
    uint32_t number = le32(&h[28]);
    return (number == 0xFFFFFFFFu) ? 0 : number;
}

// The frames there: returns those from the first on without a gap; *last: the one after the last there (a frame
// dropped while receiving leaves a gap)
static uint32_t read_marks(uint32_t base, const sstv_mode_info *m, uint32_t *last)
{
    uint8_t marks[64];
    uint32_t frames = sstv_frames(m);
    uint32_t written = 0;

    *last = 0;
    for (uint32_t k = 0; k < frames; k += sizeof(marks)) {
        uint32_t n = ((frames - k) < sizeof(marks)) ? (frames - k) : sizeof(marks);
        if (!flash_read(base + SSTV_SLOT_MARKS + k, marks, n)) {
            break;
        }
        for (uint32_t i = 0; i < n; i++) {
            if (marks[i] == 0x00) {
                written += (written == k + i) ? 1u : 0u;
                *last = k + i + 1u;
            }
        }
    }
    return written;
}

// The sectors of an image of so many frames, its header's included
static uint32_t sectors_of(const sstv_mode_info *m, uint32_t frames)
{
    return (SSTV_SLOT_DATA + (frames * m->record) + FLASH_SECTOR_SIZE - 1u) / FLASH_SECTOR_SIZE;
}

bool sstv_store_info(uint32_t base, sstv_slot_info *info)
{
    uint8_t h[SSTV_SLOT_HEAD];
    uint32_t last;
    const sstv_mode_info *m = read_head(base, h);

    memset(info, 0, sizeof(*info));
    if (m == NULL) {
        return false;
    }
    info->valid = true;
    info->mode = (sstv_mode)sstv_mode_of_vis(h[5]);
    info->frames = (uint16_t)sstv_frames(m);
    info->time = le32(&h[16]);
    info->freq = le32(&h[20]);
    info->offset = (int16_t)le16(&h[24]);
    info->number = number_of(h);
    info->written = (uint16_t)read_marks(base, m, &last);
    info->end = SSTV_END_OPEN;
    (void)flash_read(base + SSTV_SLOT_END_MARK, &info->end, 1);
    return true;
}

bool sstv_store_record(uint32_t base, const sstv_mode_info *m, int frame, uint8_t *record)
{
    if ((frame < 0) || ((uint32_t)frame >= sstv_frames(m))) {
        return false;
    }
    return flash_read(base + SSTV_SLOT_DATA + (uint32_t)frame * m->record, record, m->record);
}

// The end of the image to send, in sectors (it starts at TX_SECTOR); TX_SECTOR: none there
static uint32_t tx_end(void)
{
    uint8_t h[SSTV_SLOT_HEAD];
    const sstv_mode_info *m = read_head(SSTV_STORE_TX, h);

    return TX_SECTOR + ((m != NULL) ? sectors_of(m, sstv_frames(m)) : 0);
}

static bool touches_tx(uint32_t first, uint32_t end, uint32_t tx)
{
    return (tx > TX_SECTOR) && (first < tx) && (end > TX_SECTOR);
}

// The next received image from sector *at on, *at moved behind it; tx: tx_end(). Those the image to send was written
// over are passed; with drop their headers are erased (they would come back, spoilt, once that image is gone)
static bool next_image(uint32_t *at, uint32_t tx, bool drop, place_t *image)
{
    uint8_t h[SSTV_SLOT_HEAD];

    while (*at < SECTORS) {
        uint32_t first = *at;
        if (first == TX_SECTOR) {
            *at = (tx > TX_SECTOR) ? tx : (first + 1u);
            continue;
        }
        const sstv_mode_info *m = read_head(address(first), h);
        uint32_t last;
        if ((m == NULL) || (read_marks(address(first), m, &last) < SSTV_STORE_SHOWN)) {
            *at = first + 1u;
            continue;
        }
        uint32_t end = first + sectors_of(m, last);
        if ((end > SECTORS) || touches_tx(first, end, tx)) {
            if (drop) {
                (void)sstv_store_delete(address(first));
            }
            *at = first + 1u;
            continue;
        }
        image->first = (uint16_t)first;
        image->end = (uint16_t)end;
        image->number = number_of(h);
        *at = end;
        return true;
    }
    return false;
}

int sstv_store_list(sstv_store_image images[SSTV_STORE_IMAGES])
{
    uint32_t tx = tx_end();
    uint32_t at = 0;
    place_t image;
    int count = 0;

    while ((count < SSTV_STORE_IMAGES) && next_image(&at, tx, false, &image)) {
        int i = count++;
        for (; (i > 0) && (images[i - 1].number < image.number); i--) {
            images[i] = images[i - 1];
        }
        images[i] = (sstv_store_image){address(image.first), image.number};
    }
    return count;
}

int sstv_store_newest(uint32_t *base)
{
    uint32_t tx = tx_end();
    uint32_t at = 0;
    uint32_t number = 0;
    place_t image;
    int count = 0;

    *base = 0;
    while ((count < SSTV_STORE_IMAGES) && next_image(&at, tx, false, &image)) {
        if ((count++ == 0) || (image.number > number)) {
            number = image.number;
            *base = address(image.first);
        }
    }
    return count;
}

// the window's bytes programmed (raw), a page at a time
static bool program(uint32_t at, const uint8_t *data, uint32_t length)
{
    while (length > 0) {
        uint32_t n = FLASH_PAGE_SIZE - (at % FLASH_PAGE_SIZE);
        n = (n < length) ? n : length;
        if (!flash_program_raw(FLASH_WINDOW_BASE + at, data, n)) {
            return false;
        }
        at += n;
        data += n;
        length -= n;
    }
    return true;
}

static bool erase(uint32_t at)
{
    return flash_erase_sector_raw(FLASH_WINDOW_BASE + at);
}

// Where a new image of so many sectors goes: a free place, the lowest; none free: over the images whose newest is the
// oldest, then over the fewest. Never over the image to send nor starting at its address, nor into an image from
// behind its header (it would still look whole).
static uint32_t find_place(const place_t *images, int count, uint32_t need, uint32_t tx)
{
    uint32_t best = 0;
    uint32_t best_newest = 0;
    int best_over = -1; // none yet

    // the places tried: the area's start, behind the image to send, each image's start and end
    for (int i = -2; i < (2 * count); i++) {
        uint32_t first = (i == -2) ? 0 : (i == -1) ? tx : (i & 1) ? images[i / 2].end : images[i / 2].first;
        uint32_t newest = 0;
        int over = 0;

        first += (first == TX_SECTOR) ? 1u : 0u;
        if ((first + need > SECTORS) || touches_tx(first, first + need, tx)) {
            continue;
        }
        for (int k = 0; (k < count) && (over >= 0); k++) {
            if ((images[k].first < first + need) && (images[k].end > first)) {
                over = (images[k].first < first) ? -1 : (over + 1);
                newest = (images[k].number > newest) ? images[k].number : newest;
            }
        }
        if (over < 0) {
            continue;
        }
        if ((best_over < 0) || ((over == 0) != (best_over == 0) ? (over == 0) :
                                (newest != best_newest)         ? (newest < best_newest) :
                                (over != best_over)             ? (over < best_over) : (first < best))) {
            best = first;
            best_newest = newest;
            best_over = over;
        }
    }
    return best;
}

bool sstv_store_begin(sstv_store_writer *w, sstv_mode mode, uint32_t time, uint32_t freq, int16_t offset)
{
    static place_t images[SSTV_STORE_IMAGES]; // the one writer's, not on its stack
    uint8_t h[SSTV_SLOT_HEAD];
    const sstv_mode_info *m = sstv_mode_get(mode);
    uint32_t tx = tx_end();
    uint32_t need = sectors_of(m, sstv_frames(m));
    uint32_t at = 0;
    uint32_t number = 0;
    int count = 0;
    int oldest = 0;

    while ((count < SSTV_STORE_IMAGES) && next_image(&at, tx, true, &images[count])) {
        number = (images[count].number > number) ? images[count].number : number;
        oldest = (images[count].number < images[oldest].number) ? count : oldest;
        count++;
    }
    if (count == SSTV_STORE_IMAGES) { // as many as the list takes: one less first
        (void)sstv_store_delete(address(images[oldest].first));
        images[oldest] = images[--count];
    }
    w->base = address(find_place(images, count, need, tx));
    w->m = m;
    memset(h, 0xFF, sizeof(h));
    memcpy(h, "SSTV", 4);
    h[4] = VERSION;
    h[5] = m->vis;
    put16(&h[8], m->cols);
    put16(&h[10], m->lines);
    put16(&h[12], sstv_frames(m));
    put16(&h[14], m->record);
    put32(&h[16], time);
    put32(&h[20], freq);
    put16(&h[24], (uint16_t)offset);
    put32(&h[28], number + 1u);
    // the header's sector, and the data's first two
    w->limit = w->base + (need * FLASH_SECTOR_SIZE);
    w->erased_to = w->base + SSTV_SLOT_DATA + 2 * FLASH_SECTOR_SIZE;
    return erase(w->base) && program(w->base, h, sizeof(h)) && erase(w->base + SSTV_SLOT_DATA) &&
           erase(w->base + SSTV_SLOT_DATA + FLASH_SECTOR_SIZE);
}

bool sstv_store_put(sstv_store_writer *w, int frame, const uint8_t *record)
{
    uint32_t at = w->base + SSTV_SLOT_DATA + (uint32_t)frame * w->m->record;
    uint32_t end = at + w->m->record;
    uint8_t zero = 0;

    if ((frame < 0) || ((uint32_t)frame >= sstv_frames(w->m))) {
        return false;
    }
    // the sectors it reaches erased, and one more ahead
    while ((w->erased_to < end + FLASH_SECTOR_SIZE) && (w->erased_to < w->limit)) {
        if (!erase(w->erased_to)) {
            return false;
        }
        w->erased_to += FLASH_SECTOR_SIZE;
    }
    return program(at, record, w->m->record) && program(w->base + SSTV_SLOT_MARKS + (uint32_t)frame, &zero, 1);
}

bool sstv_store_end(sstv_store_writer *w, uint8_t end)
{
    return program(w->base + SSTV_SLOT_END_MARK, &end, 1);
}

bool sstv_store_delete(uint32_t base)
{
    return erase(base);
}
