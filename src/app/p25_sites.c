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
 * OpenDMR: P25 Multisite, the sites of the trunked system (channel grid, P25 Sites): the one tuned to and its neighbours,
 * as its control channel gives them (p25_radio.c). One picked: the radio goes to its control channel and follows the
 * calls there. "No plan": its frequency isn't known until the control channel has sent the band plan.
 */

#include <stdio.h>

#include "p25_sites.h"
#include "p25_radio.h"
#include "sound.h"
#include "text.h"
#include "ui.h"

static void name(int index, char *buffer, size_t size)
{
    p25_site_view_t site;

    buffer[0] = '\0';
    if (p25_radio_site_get(index, &site)) {
        snprintf(buffer, size, "RFSS:%u Site:%u", site.rfss, site.site);
    }
}

static void value(int index, char *buffer, size_t size)
{
    p25_site_view_t site;

    buffer[0] = '\0';
    if (!p25_radio_site_get(index, &site)) {
        return;
    }
    uint32_t frequency = p25_radio_site_frequency(site.channel);
    if (frequency == 0) {
        snprintf(buffer, size, "%s", text(TEXT_P25_NO_PLAN));
    } else {
        snprintf(buffer, size, "%lu.%05lu", (unsigned long)(frequency / 100000), (unsigned long)(frequency % 100000));
    }
}

static void pick(int index)
{
    if (p25_radio_site_select(index)) {
        ui_pop(); // the home screen, with the site's frequency
    } else {
        ui_key_beep(SOUND_ERROR);
    }
}

const ui_pick_list_t p25_sites_list = {
    .title = TEXT_P25_SITES,
    .icon = ICONS_COUNT,
    .count = p25_radio_sites_count,
    .name = name,
    .value = value,
    .pick = pick,
};
