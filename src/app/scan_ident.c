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
 * OpenDMR: the identification of the signals the VFO scan finds (scan_ident.h, #573).
 */

#include <stdio.h>
#include <string.h>
#include "systime.h"
#include "radio.h"
#include "text.h"
#include "scan_zones.h"
#include "widgets.h"
#include "ident_screen.h"
#include "vfo_screen.h"
#include "scan_ident.h"
#include "heard_tone.h"
#include "tones.h"

#define RESULTS     16
#define SKIP_MS     200  // the result of the frequency before may still be there
#define WEAK_MS     300  // gone, or a spike: not worth the whole time
#define WEAK_DB     10
#define DIGITAL_MS  4000 // at most: a group of demodulators keeps its turn while one of them is locked (ident_radio.c)
#define GROUPS      2
#define TETRA_MS    1300 // its synchronization burst comes once a second (a cell, a direct mode call), then decoded
#define ANALOG_MS   400  // FM: its squelch open by then
#define STEADY_MS   100  // from then on its signal must stay: DMR without a repeater comes and goes
#define STEADY_DB   12
#define KNOWN_MS    60000U
#define NOTHING_MS  15000U // nothing was found there
#define SAME_APART  625    // 10 Hz: one signal, found a step beside
#define TONE_MS     1000 // FM: its tone read by then (heard_tone.h), else it has none
#define RX_ONLY       0x04 // codeplug_channel_t flag4
#define BANDWIDTH_25K 0x02

typedef struct {
    uint32_t frequency; // 0: none
    uint32_t at_ms;
    int16_t value;
    uint16_t mnc; // TETRA
    int8_t dbm;
    uint8_t mode : 4; // ident_mode_t
    uint8_t timeslot : 2;
    uint8_t encrypted : 1;
} result_t;

static result_t results[RESULTS]; // the last first

// What is looked for now: the digital modes together, TETRA (its own recording), FM
typedef enum { LOOK_DIGITAL, LOOK_TETRA, LOOK_ANALOG } look_t;

static struct {
    uint32_t frequency;
    uint32_t since;
    int16_t dbm;
    look_t look;
    uint32_t turns; // of the demodulator groups before it (ident_radio_stats.switches)
    ident_result_t found;
} now;

static const struct {
    uint8_t bit;
    const char *name; // NULL: TEXT_SCAN_ANALOG
} kinds[] = {
    {SCAN_IDENTIFY_DMR, "DMR"},       {SCAN_IDENTIFY_P25, "P25"}, {SCAN_IDENTIFY_NXDN, "NXDN"},
    {SCAN_IDENTIFY_YSF, "C4FM"},      {SCAN_IDENTIFY_DSTAR, "D-STAR"}, {SCAN_IDENTIFY_M17, "M17"},
    {SCAN_IDENTIFY_TETRA, "TETRA"},   {SCAN_IDENTIFY_ANALOG, NULL},
};
#define KINDS ((int)(sizeof(kinds) / sizeof(kinds[0])))

static bool wanted(int mode)
{
    static const uint8_t bits[] = {
        [IDENT_NONE] = 0,
        [IDENT_DMR] = SCAN_IDENTIFY_DMR,
        [IDENT_P25] = SCAN_IDENTIFY_P25,
        [IDENT_YSF] = SCAN_IDENTIFY_YSF,
        [IDENT_NXDN48] = SCAN_IDENTIFY_NXDN,
        [IDENT_NXDN96] = SCAN_IDENTIFY_NXDN,
        [IDENT_DSTAR] = SCAN_IDENTIFY_DSTAR,
        [IDENT_M17] = SCAN_IDENTIFY_M17,
        [IDENT_ANALOG] = SCAN_IDENTIFY_ANALOG,
        [IDENT_TETRA] = SCAN_IDENTIFY_TETRA,
    };

    return (scan_identify() & bits[mode]) != 0;
}

bool scan_ident_on(void)
{
    return scan_identify() != 0;
}

static uint32_t apart(uint32_t a, uint32_t b)
{
    return (a > b) ? (a - b) : (b - a);
}

static void unpack(const result_t *r, ident_result_t *out)
{
    memset(out, 0, sizeof(*out));
    out->mode = r->mode;
    out->value = r->value;
    out->mnc = r->mnc;
    out->timeslot = r->timeslot;
    out->encrypted = r->encrypted;
}

// dBm as a result keeps it (8 bits): a signal gone reads under -128
static int8_t kept_dbm(int dbm)
{
    return (int8_t)((dbm < -128) ? -128 : dbm);
}

scan_ident_t scan_ident_known(uint32_t frequency, int dbm)
{
    uint32_t ms = systime_get_ms();

    for (int i = 0; i < RESULTS; i++) {
        result_t *r = &results[i];
        uint32_t d = apart(r->frequency, frequency);

        if (r->frequency == 0) {
            break;
        }
        if (r->mode == IDENT_NONE) {
            if ((d == 0) && ((ms - r->at_ms) < NOTHING_MS)) {
                return SCAN_IDENT_NO;
            }
        } else if ((ms - r->at_ms) >= KNOWN_MS) {
            continue;
        } else if (d <= SAME_APART) {
            r->dbm = kept_dbm(dbm);
            if (wanted(r->mode)) {
                now.frequency = r->frequency;
                now.dbm = r->dbm;
                unpack(r, &now.found);
                return SCAN_IDENT_WANTED;
            }
            return SCAN_IDENT_NO;
        }
    }
    return SCAN_IDENT_UNKNOWN;
}

// What is at the frequency identified now, to the top of the results
static void keep(const ident_result_t *f)
{
    result_t r = {.frequency = now.frequency, .at_ms = systime_get_ms(), .value = f->value, .mnc = f->mnc,
                  .dbm = (int8_t)now.dbm};
    int at = RESULTS - 1;

    r.mode = f->mode & 0x0F;
    r.timeslot = f->timeslot & 0x03;
    r.encrypted = f->encrypted;
    for (int i = 0; i < RESULTS; i++) {
        uint32_t d = apart(results[i].frequency, r.frequency);

        if ((results[i].frequency == 0) || (d == 0) || ((d <= SAME_APART) && (results[i].mode != IDENT_NONE))) {
            if ((r.mode == IDENT_NONE) && (results[i].frequency != 0) && (results[i].mode != IDENT_NONE)) {
                results[i].at_ms = r.at_ms; // too weak now: what it was stays
                return;
            }
            at = i;
            break;
        }
    }
    if ((at == (RESULTS - 1)) && (results[at].frequency != 0)) { // full: the oldest one not shown goes
        for (int i = RESULTS - 1; i >= 0; i--) {
            if (!wanted(results[i].mode)) {
                at = i;
                break;
            }
        }
    }
    memmove(&results[1], &results[0], (size_t)at * sizeof(results[0]));
    results[0] = r;
}

#define DIGITAL_KINDS (SCAN_IDENTIFY_DMR | SCAN_IDENTIFY_P25 | SCAN_IDENTIFY_NXDN | SCAN_IDENTIFY_YSF | \
                       SCAN_IDENTIFY_DSTAR | SCAN_IDENTIFY_M17)

// The next thing to look for after look that is checked (the digital modes are looked for first unless TETRA alone
// is: a digital signal is no FM); false: none left
static bool look_next(look_t look)
{
    if ((look < LOOK_TETRA) && (scan_identify() & SCAN_IDENTIFY_TETRA)) {
        now.look = LOOK_TETRA;
    } else if ((look < LOOK_ANALOG) && (scan_identify() & SCAN_IDENTIFY_ANALOG)) {
        now.look = LOOK_ANALOG;
    } else {
        return false;
    }
    now.since = systime_get_ms();
    return true;
}

void scan_ident_start(uint32_t frequency, int dbm)
{
    now.frequency = frequency;
    now.dbm = kept_dbm(dbm);
    now.look = (scan_identify() & (DIGITAL_KINDS | SCAN_IDENTIFY_ANALOG)) ? LOOK_DIGITAL : LOOK_TETRA;
    now.turns = ident_radio_stats.switches;
    now.since = systime_get_ms();
    memset(&now.found, 0, sizeof(now.found));
}

uint32_t scan_ident_frequency(void)
{
    return now.frequency;
}

int scan_ident_dbm(void)
{
    return now.dbm;
}

const ident_result_t *scan_ident_result(void)
{
    return &now.found;
}

static scan_ident_t done(int mode)
{
    now.found.mode = (uint8_t)mode;
    keep(&now.found);
    return wanted(mode) ? SCAN_IDENT_WANTED : SCAN_IDENT_NO;
}

scan_ident_t scan_ident_poll(void)
{
    uint32_t waited = systime_get_ms() - now.since;
    ident_result_t r;
    uint16_t samples;
    int peak;
    int scale = (radio_band_of(now.frequency) == 2) ? 167 : 177; // radio.h radio_signal()

    if (now.look == LOOK_ANALOG) {
        if ((waited >= STEADY_MS) && ((radio_signal_raw() - scale + STEADY_DB) < now.dbm)) {
            return done(IDENT_NONE);
        }
        if (waited < ANALOG_MS) {
            return SCAN_IDENT_BUSY;
        }
        if (!radio_has_carrier()) {
            return done(IDENT_NONE);
        }
        if ((heard_tone() == CODEPLUG_CSS_NONE) && (waited < TONE_MS)) {
            return SCAN_IDENT_BUSY;
        }
        now.found.value = (int16_t)heard_tone();
        return done(IDENT_ANALOG);
    }
    if (waited < SKIP_MS) {
        return SCAN_IDENT_BUSY;
    }
    if (now.look == LOOK_TETRA) {
        (void)ident_tetra_result(&r);
    } else {
        ident_radio_result(&r);
    }
    if (r.mode != IDENT_NONE) {
        now.found = r;
        return done(r.mode);
    }
    peak = radio_scan_peak(&samples) - scale;
    if ((waited >= WEAK_MS) && (samples > 0) && ((peak + WEAK_DB) < now.dbm)) {
        return SCAN_IDENT_NO; // not kept: it may be back in the next pass
    }
    if (now.look == LOOK_TETRA) {
        return ((waited < TETRA_MS) || look_next(LOOK_TETRA)) ? SCAN_IDENT_BUSY : done(IDENT_NONE);
    }
    bool second = (scan_identify() & (SCAN_IDENTIFY_NXDN | SCAN_IDENTIFY_M17 | SCAN_IDENTIFY_ANALOG)) != 0;

    if ((waited < DIGITAL_MS) && ((ident_radio_stats.switches - now.turns) < (second ? GROUPS : 1U))) {
        return SCAN_IDENT_BUSY; // not all of them had their turn
    }
    return look_next(LOOK_DIGITAL) ? SCAN_IDENT_BUSY : done(IDENT_NONE);
}

void scan_ident_channel(codeplug_channel_t *c)
{
    c->rx_freq = now.frequency;
    c->flag4 = (uint8_t)((c->flag4 | RX_ONLY) & ~BANDWIDTH_25K);
    c->rx_tone = CODEPLUG_CSS_NONE;
    c->tx_tone = CODEPLUG_CSS_NONE;
    if (now.look == LOOK_TETRA) {
        c->mode = CODEPLUG_MODE_TETRA;
    } else if (now.look == LOOK_ANALOG) {
        c->mode = CODEPLUG_MODE_FM;
        c->not_in_codeplug_flag |= CODEPLUG_SILENT;
    } else {
        c->mode = CODEPLUG_MODE_DMR;
        c->not_in_codeplug_flag |= CODEPLUG_IDENTIFY;
    }
}

/* What was found */

static const result_t *shown(int index)
{
    for (int i = 0; (i < RESULTS) && (results[i].frequency != 0); i++) {
        if (wanted(results[i].mode) && (index-- == 0)) {
            return &results[i];
        }
    }
    return NULL;
}

static const char *kind_name(int index)
{
    return (kinds[index].name != NULL) ? kinds[index].name : text(TEXT_SCAN_ANALOG);
}

bool scan_ident_row(int index, uint32_t *frequency, char *what, size_t size, int *dbm)
{
    const result_t *r = shown(index);
    char value[16] = "";

    if (r == NULL) {
        return false;
    }
    *frequency = r->frequency;
    *dbm = r->dbm;
    switch (r->mode) {
        case IDENT_ANALOG:
            tones_format((uint16_t)r->value, value, sizeof(value)); // "" for none
            snprintf(what, size, "%s%s%s", text(TEXT_SCAN_ANALOG), value[0] ? " " : "", value);
            return true;
        case IDENT_DMR:
            snprintf(value, sizeof(value), (r->timeslot != 0) ? " CC%d TS%u" : " CC%d", r->value,
                     (unsigned)r->timeslot);
            break;
        case IDENT_P25:
            snprintf(value, sizeof(value), " %03X", (unsigned)r->value);
            break;
        case IDENT_NXDN48:
        case IDENT_NXDN96:
            snprintf(value, sizeof(value), " RAN%d", r->value);
            break;
        case IDENT_YSF:
            snprintf(value, sizeof(value), " DG%d", r->value);
            break;
        case IDENT_M17:
            if (r->value >= 0) {
                snprintf(value, sizeof(value), " CAN%d", r->value);
            }
            break;
        case IDENT_TETRA:
            if (r->value >= 0) {
                snprintf(value, sizeof(value), " %d-%u", r->value, r->mnc);
            } else {
                snprintf(value, sizeof(value), " DMO");
            }
            break;
        default:
            break;
    }
    snprintf(what, size, "%s%s%s%s", ident_screen_mode_name(r->mode), value, r->encrypted ? " " : "",
             r->encrypted ? text(TEXT_ENCRYPTED) : "");
    return true;
}

static int found_count(void)
{
    int n = 0;

    while (shown(n) != NULL) {
        n++;
    }
    return n;
}

static void found_name(int index, char *buffer, size_t size)
{
    const result_t *r = shown(index);

    digit_entry_format_frequency((r != NULL) ? r->frequency : 0, buffer, size);
}

static void found_value(int index, char *buffer, size_t size)
{
    uint32_t frequency;
    int dbm;

    if (!scan_ident_row(index, &frequency, buffer, size, &dbm)) {
        buffer[0] = '\0';
    }
}

static void found_pick(int index)
{
    const result_t *r = shown(index);
    ident_result_t f;

    if (r != NULL) {
        unpack(r, &f);
        vfo_screen_take_found(r->frequency, &f);
    }
}

const ui_pick_list_t scan_ident_found_list = {
    .title = TEXT_SCAN_FOUND,
    .icon = ICONS_COUNT,
    .count = found_count,
    .name = found_name,
    .value = found_value,
    .pick = found_pick,
};

/* What to identify */

static int kinds_count(void)
{
    return KINDS;
}

static void kinds_name(int index, char *buffer, size_t size)
{
    snprintf(buffer, size, "%s", kind_name(index));
}

static bool kinds_checked(int index)
{
    return (scan_identify() & kinds[index].bit) != 0;
}

static void kinds_pick(int index)
{
    scan_identify_set(scan_identify() ^ kinds[index].bit);
    ui_redraw();
}

const ui_pick_list_t scan_ident_kinds_list = {
    .title = TEXT_IDENTIFY,
    .icon = ICONS_COUNT,
    .count = kinds_count,
    .name = kinds_name,
    .pick = kinds_pick,
    .checked = kinds_checked,
};

void scan_ident_kinds_format(char *buffer, size_t size)
{
    int n = 0;
    int last = 0;

    for (int i = 0; i < KINDS; i++) {
        if (kinds_checked(i)) {
            n++;
            last = i;
        }
    }
    if (n == 0) {
        snprintf(buffer, size, "%s", text(TEXT_OFF));
    } else if (n == 1) {
        snprintf(buffer, size, "%s", kind_name(last));
    } else {
        snprintf(buffer, size, "%d", n);
    }
}
