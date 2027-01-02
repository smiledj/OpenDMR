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

// The automatic level of the digital modes' and SSB's mic (mic_level.c)
#ifndef DM32_MIC_LEVEL_H
#define DM32_MIC_LEVEL_H

#include <stdint.h>

#define MIC_LEVEL_BLOCK  80 // samples: 10 ms at 8 kHz
#define MIC_LEVEL_NORMAL 16 // the Digital TX level setting (settings.mic_gain_dmr) that gives the usual level

// The next 10 ms of the mic brought to the usual level, `setting` - MIC_LEVEL_NORMAL dB over it. The gain goes on from
// the last transmission
void mic_level_block(int16_t x[MIC_LEVEL_BLOCK], uint8_t setting);

// SSB (ssb_tx.c), which has a limiter of its own: only the gain, in 1 / 256, from the next 10 ms of the mic. Never under
// 1 (and the setting): a quiet voice is brought up, a loud one left to the limiter. It moves slowly, stays in the pauses
// and goes on from the last transmission: no change at a word's start. mic_level_start(): before a transmission's first
void mic_level_start(void);
int32_t mic_level_follow(const int16_t x[MIC_LEVEL_BLOCK], uint8_t setting);

extern volatile uint16_t mic_level_gain; // the automatic gain in 1 / 256 (read over the cable)

#endif
