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

// The SSTV images in the data flash (#662, #778): the window's 0x300000 - 0x4FF000 (the OpenGD77 ID database's limit in
// the CPS is 0x300000, ours starts at 0x4FF000 or higher), shared with the CPS: the image to send at SSTV_STORE_TX
// (written by the CPS), the received ones anywhere else, each from a sector's start, as many as fit (17 of Robot 36,
// 3 of PD 120); when the area is full, a new one takes the oldest one's place. An image (little endian):
//   +0      "SSTV", version (1), the mode's VIS code, 2 reserved; cols, lines, frames, record (u16 each); the time
//           (u32, seconds since 1970, 0: not known); the frequency (u32, 10 Hz); the tone's offset (i16, Hz), 2
//           reserved; +28 a received image's number (u32, counted on: the newest has the highest; 0 or 0xFFFFFFFF:
//           from before #778, at 0x300000); to +64
//   +256    a byte a frame: 0xFF not there yet, 0x00 written (programmed after its record: no erase while it fills)
//   +1024   the end: 0xFF still coming (or cut by a power off), 0x00 complete, 0x0F ended early
//   +4096   the frames' records (sstv_modes.h), frame k at k * record
// To find the received ones: from the area's start, a sector whose header is one and has its first SSTV_STORE_SHOWN
// frames is an image, the next is looked for after its last frame there (else in the next sector). None is at
// SSTV_STORE_TX, and one that reaches into the image to send is no longer whole: not one of them.
#ifndef SSTV_STORE_H
#define SSTV_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "sstv_modes.h"

#define SSTV_STORE_BASE    0x300000 // window addresses
#define SSTV_STORE_TX      0x400000 // the image to send
#define SSTV_STORE_END     0x4FF000
#define SSTV_STORE_IMAGES  64       // received images held at most
#define SSTV_STORE_SHOWN   16       // frames a received image has at least (less: a false start, not kept)
#define SSTV_SLOT_HEAD     64
#define SSTV_SLOT_MARKS    256
#define SSTV_SLOT_END_MARK 1024
#define SSTV_SLOT_DATA     4096
#define SSTV_END_COMPLETE  0x00
#define SSTV_END_EARLY     0x0F
#define SSTV_END_OPEN      0xFF

typedef struct {
    bool valid;         // a header of one of our modes
    sstv_mode mode;
    uint16_t frames;    // the mode's
    uint16_t written;   // frames there from the first on (their marks)
    uint8_t end;        // SSTV_END_x
    uint32_t time;
    uint32_t freq;
    int16_t offset;
    uint32_t number;    // a received image's (0: from before the numbers)
} sstv_slot_info;

typedef struct {
    uint32_t base;      // its window address
    uint32_t number;
} sstv_store_image;

bool sstv_store_info(uint32_t base, sstv_slot_info *info); // the image at base (false: none)
bool sstv_store_record(uint32_t base, const sstv_mode_info *m, int frame, uint8_t *record); // false: unreadable
int sstv_store_list(sstv_store_image images[SSTV_STORE_IMAGES]); // the received ones, the newest first
int sstv_store_newest(uint32_t *base);                           // how many, and the newest (0: none)

// Writing a received image frame by frame (one writer: sstv_rx.c's task), the sectors erased ahead of the records: an
// older image in its way goes when its first sector is reached, so a short one costs few
typedef struct {
    uint32_t base;
    const sstv_mode_info *m;
    uint32_t erased_to; // window address: the sectors below it erased
    uint32_t limit;     // the end of the whole image's last sector
} sstv_store_writer;

bool sstv_store_begin(sstv_store_writer *w, sstv_mode mode, uint32_t time, uint32_t freq, int16_t offset);
bool sstv_store_put(sstv_store_writer *w, int frame, const uint8_t *record);
bool sstv_store_end(sstv_store_writer *w, uint8_t end);

// Delete an image: its header's sector erased (the data under it stay until another image is written there)
bool sstv_store_delete(uint32_t base);

#endif
