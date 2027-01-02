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
 * OpenDMR, service: the ACARS receiver (acars_radio.h, #759).
 */

#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "afrx.h"
#include "p25_phy.h"
#include "radio.h"
#include "vocoder.h"
#include "acars_radio.h"

#define ACARS_BSS __attribute__((section(".acars_bss"))) // the overlay RAM (ckcpu.ld .acars_rx), not zeroed

#define REC_RING 1024
#define QUEUE    4

volatile acars_radio_stats_t acars_radio_stats;
int16_t acars_radio_tap[ACARS_RADIO_TAP] ACARS_BSS;
volatile uint32_t acars_radio_tap_arm;

static acars_demod demod ACARS_BSS;
static int16_t rec_ring[REC_RING] ACARS_BSS;
static struct {
    acars_message_t message;
    int dbm;
} queue[QUEUE] ACARS_BSS;
static uint32_t tap_n ACARS_BSS;
static volatile uint32_t put, got;

static void heard(void *ctx, const acars_message_t *m)
{
    (void)ctx;
    if ((put - got) >= QUEUE) {
        acars_radio_stats.dropped++;
        return;
    }
    queue[put % QUEUE].message = *m;
    queue[put % QUEUE].dbm = radio_signal_dbm();
    put++;
}

static void rx_init(void)
{
    acars_demod_init(&demod, heard, NULL);
    put = got;
    tap_n = 0;
}

static void samples(int16_t *x, int n)
{
    if (acars_radio_tap_arm != 0) {
        for (int i = 0; (i < n) && (tap_n < ACARS_RADIO_TAP); i++) {
            acars_radio_tap[tap_n++] = x[i];
        }
        if (tap_n >= ACARS_RADIO_TAP) {
            tap_n = 0;
            acars_radio_tap_arm = 0;
        }
    }
    acars_demod_samples(&demod, x, n);
    acars_radio_stats.frames = demod.stats;
}

static const afrx_ops_t ops = {
    .bw = AFREC_BW_FLAT,
    .rate = AFREC_19K2,
    .ring = rec_ring,
    .ring_n = REC_RING,
    .overlay = OVERLAY_ACARS,
    .rx_init = rx_init,
    .samples = samples,
    .stats = {
        .halves = &acars_radio_stats.halves,
        .missed = &acars_radio_stats.missed,
        .busy_us_max = &acars_radio_stats.busy_us_max,
        .busy_us_sum = &acars_radio_stats.busy_us_sum,
    },
};

bool acars_radio_start(void)
{
    memset((void *)&acars_radio_stats, 0, sizeof(acars_radio_stats));
    return afrx_start(&ops);
}

void acars_radio_stop(void)
{
    if (afrx_running(&ops)) {
        afrx_stop();
    }
}

bool acars_radio_running(void)
{
    return afrx_running(&ops);
}

bool acars_radio_receiving(void)
{
    return acars_radio_running() && demod.on;
}

bool acars_radio_get(acars_message_t *m, int *dbm)
{
    bool ok = false;

    // the copy with the radio task held off: it may stop the receiver, whose RAM is then another's
    vTaskSuspendAll();
    if (acars_radio_running() && (got != put)) {
        *m = queue[got % QUEUE].message;
        *dbm = queue[got % QUEUE].dbm;
        got++;
        ok = true;
    }
    (void)xTaskResumeAll();
    return ok;
}
