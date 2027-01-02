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
 * OpenDMR, app: the details of an APRS station, or of a caller with a position (aprs_station.h).
 */

#include <stdio.h>
#include <string.h>

#include "afrs.h"
#include "aprs_heard.h"
#include "aprs_station.h"
#include "channel_screen.h"
#include "codeplug.h"
#include "dual_watch.h"
#include "extra_options.h"
#include "lock_screen.h"
#include "radio.h"
#include "last_heard.h"
#include "last_heard_format.h"
#include "list_screen.h"
#include "position.h"
#include "qr_screen.h"
#include "sms_screen.h"
#include "text.h"
#include "vfo_screen.h"
#include "widgets.h"

#define REFRESH_MS   10000 // "3 min" moves on
#define COMPASS_H    80
#define GAP          4
#define BANDWIDTH_25K 0x02 // codeplug_channel_t flag4

static char current[LAST_HEARD_TEXT_SIZE]; // the station shown, by its callsign (current_id 0)
static uint32_t current_id;                // a caller by its ID (DMR, P25, NXDN)
static uint8_t current_mode = LAST_HEARD_TS_APRS; // its entry's timeslot
static last_heard_entry_t entry;           // its entry (not on the UI task's stack)
static afrs_t afrs;                        // the frequency its comment gives (#453), when has_afrs
static bool has_afrs;
static bool closing; // opened by itself (the popup option Page): closed after APRS_HEARD_BANNER_MS without a key, as
                     // the banner is (#734: the dual watch under it stands still)

static void set_current(const last_heard_entry_t *e)
{
    current_mode = e->timeslot;
    current_id = last_heard_is_callsign(e) ? 0 : e->id;
    memcpy(current, e->text, sizeof(current));
}

// One of those UP / DOWN go through: the APRS stations, or the callers with a position
static bool listed(const last_heard_entry_t *e)
{
    bool aprs = (e->timeslot == LAST_HEARD_TS_APRS);

    return (current_mode == LAST_HEARD_TS_APRS) ? aprs : (!aprs && e->has_location);
}

// The station's entry, its place among those listed() (0 ..) and how many there are; false: gone
static bool find(int *place, int *total)
{
    static last_heard_entry_t e;
    int at = last_heard_find(current_id, current_mode, (current_id == 0) ? current : NULL);
    bool found = false;

    *total = 0;
    for (int i = 0; last_heard_get(i, &e); i++) {
        if (!listed(&e)) {
            continue;
        }
        if (i == at) {
            entry = e;
            has_afrs = (e.timeslot == LAST_HEARD_TS_APRS) && afrs_parse(entry.talker_alias, &afrs);
            *place = *total;
            found = true;
        }
        (*total)++;
    }
    return found;
}

// The one at place (0 ..) shown instead
static void show(int place)
{
    static last_heard_entry_t e;
    int n = 0;

    for (int i = 0; last_heard_get(i, &e); i++) {
        if (listed(&e) && (n++ == place)) {
            set_current(&e);
            return;
        }
    }
}

// An APRS station by its callsign (the banner)
static void set_station(const char *call)
{
    current_mode = LAST_HEARD_TS_APRS;
    current_id = 0;
    strncpy(current, call, sizeof(current) - 1);
    current[sizeof(current) - 1] = 0;
}

void aprs_station_open(const last_heard_entry_t *e)
{
    set_current(e);
    ui_push_titled(&aprs_station_screen, current, (e->timeslot == LAST_HEARD_TS_APRS) ? ICONS_APRS : ICONS_CONTACT);
}

static void enter(void *arg)
{
    if (arg) {
        closing = false; // banner_open() sets it
    }
    ui_timer_start(REFRESH_MS);
}

// QSY: the VFO in use set to the station's frequency (FM; the offset, simplex when none given; Tnnn the tone sent,
// Cnnn / Dnnn both ways; a lower case letter narrow), the VFO screen shown. Saved at power off as any VFO change
static void qsy(void)
{
    int n = vfo_screen_current();
    codeplug_channel_t *v = vfo_screen_vfo(n);
    uint8_t old_mode = v->mode;
    bool both = (afrs.tone_kind == 'C') || (afrs.tone_kind == 'D');
    bool sent = both || (afrs.tone_kind == 'T');

    v->mode = CODEPLUG_MODE_FM;
    vfo_screen_step_mode_changed(v, old_mode);
    v->rx_freq = afrs.rx;
    v->tx_freq = (uint32_t)((int32_t)afrs.rx + (afrs.has_offset ? afrs.offset : 0));
    v->tx_tone = sent ? afrs.tone : CODEPLUG_CSS_NONE;
    v->rx_tone = both ? afrs.tone : CODEPLUG_CSS_NONE;
    if (afrs.narrow) {
        v->flag4 &= (uint8_t)~BANDWIDTH_25K;
    }
    vfo_screen_mark_changed(n);
    dual_watch_paths_changed();
    vfo_screen_show();
}

// The menu key's list: a message to the station (#761), the position as a QR code, QSY to the frequency (its value)
static void action_format(char *buffer, size_t size)
{
    buffer[0] = '\0';
    (void)size;
}

// Its position for a phone, labelled with the callsign: the first word of a caller's text
static void open_qr(void)
{
    char name[48];

    last_heard_format_caller(&entry, name, sizeof(name));
    if (entry.timeslot != LAST_HEARD_TS_APRS) {
        name[strcspn(name, " ")] = 0;
    }
    qr_screen_open(name, entry.latitude_e5, entry.longitude_e5,
                   (entry.timeslot == LAST_HEARD_TS_APRS) ? ICONS_APRS : ICONS_CONTACT);
}

static void qr_select(void)
{
    ui_pop(); // back from the code: the station
    open_qr();
}

static void reply_select(void)
{
    ui_pop(); // back from writing: the station
    sms_screen_write_aprs(current);
}

static void qsy_format(char *buffer, size_t size)
{
    snprintf(buffer, size, "%lu.%03lu", (unsigned long)(afrs.rx / 100000), (unsigned long)((afrs.rx / 100) % 1000));
}

static const ui_custom_t qr_action = {.format = action_format, .select = qr_select};
static const ui_custom_t qsy_action = {.format = qsy_format, .select = qsy};
static const ui_custom_t reply_action = {.format = action_format, .select = reply_select};

static const ui_item_t menu_items[] = {
    {TEXT_SMS_REPLY, ICONS_COUNT, UI_ITEM_CUSTOM, &reply_action, NULL},
    {TEXT_POSITION_QR, ICONS_COUNT, UI_ITEM_CUSTOM, &qr_action, NULL},
    {TEXT_QSY, ICONS_COUNT, UI_ITEM_CUSTOM, &qsy_action, NULL},
};
static const ui_item_t menu_items_no_position[] = {
    {TEXT_SMS_REPLY, ICONS_COUNT, UI_ITEM_CUSTOM, &reply_action, NULL},
    {TEXT_QSY, ICONS_COUNT, UI_ITEM_CUSTOM, &qsy_action, NULL},
};
static const ui_list_t menu_all = {.title = TEXT_APRS, .items = menu_items, .count = 3};
static const ui_list_t menu_position = {.title = TEXT_APRS, .items = menu_items, .count = 2}; // no frequency
static const ui_list_t menu_qsy = {.title = TEXT_APRS, .items = menu_items_no_position, .count = 2};

static bool handle(const ui_event_t *ev)
{
    int place = 0;
    int total = 0;

    if (ev->type == UI_EVENT_TIMER) {
        if (closing) {
            ui_pop();
            return false;
        }
        ui_timer_start(REFRESH_MS);
        return true;
    }
    if (ev->type == UI_EVENT_DATA) {
        return (ev->what & (UI_DATA_LAST_HEARD | UI_DATA_GPS)) != 0; // a new packet, our position
    }
    if (closing) { // a key or the knob: being read, it stays
        closing = false;
        ui_timer_start(REFRESH_MS);
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_KEY_REPEAT)) {
        if (((ev->key == UI_KEY_UP) || (ev->key == UI_KEY_DOWN)) && find(&place, &total)) {
            int next = place + ((ev->key == UI_KEY_UP) ? -1 : 1);

            if ((next >= 0) && (next < total)) {
                show(next);
            }
            return true;
        }
    }
    if ((ev->type == UI_EVENT_KEY_PRESS) && (ev->key == UI_KEY_GREEN) && find(&place, &total)) {
        if (entry.timeslot != LAST_HEARD_TS_APRS) { // a caller: its position only
            if (entry.has_location) {
                open_qr();
            }
        } else if (has_afrs || entry.has_location) {
            ui_push(&list_screen,
                    (void *)(!has_afrs ? &menu_position : (entry.has_location ? &menu_all : &menu_qsy)));
        } else {
            sms_screen_write_aprs(current);
        }
        return true;
    }
    list_handle_back(ev);
    return false;
}

static void draw(void)
{
    int place = 0;
    int total = 0;
    char position[16];
    char title[48];
    char value[40];
    int32_t y = LIST_VIEW_TOP;
    uint32_t metres;
    uint16_t bearing;

    if (!find(&place, &total)) {
        bars_draw_keys(NULL, text(TEXT_UI_BACK)); // gone from the list (cleared, or pushed out)
        bars_draw_title(current, NULL);
        list_view_draw_text(text(TEXT_LIST_EMPTY), NULL, THEME_COLOUR_TEXT_DIM);
        return;
    }
    snprintf(position, sizeof(position), "%d/%d", place + 1, total);
    last_heard_format_caller(&entry, title, sizeof(title));
    bars_draw_title(title, position);
    if (entry.timeslot != LAST_HEARD_TS_APRS) {
        bars_draw_keys(entry.has_location ? "QR" : NULL, text(TEXT_UI_BACK));
    } else {
        bars_draw_keys(text((has_afrs || entry.has_location) ? TEXT_MENU : TEXT_SMS_REPLY), text(TEXT_UI_BACK));
    }

    if (entry.has_location && position_from_own(entry.latitude_e5, entry.longitude_e5, &metres, &bearing)) {
        char distance[16];

        position_format_metres(distance, sizeof(distance), metres, false);
        snprintf(value, sizeof(value), "%s  %u\xC2\xB0", position_direction(bearing), (unsigned)bearing); // "SE  135°"
        compass_card_draw(y, COMPASS_H, bearing, distance, value);
        y += COMPASS_H + GAP;
    }

    list_view_row_t row = {.icon = ICONS_COUNT};

    last_heard_format_elapsed(&entry, ui_frame_ms(), value, sizeof(value));
    row.name = text(TEXT_APRS_HEARD);
    row.value = value;
    list_view_draw_row_at(y, LIST_VIEW_ROW_HEIGHT, &row, true);
    y += LIST_VIEW_ROW_HEIGHT;
    if (entry.has_location) {
        position_format_coordinates(value, sizeof(value), entry.latitude_e5, entry.longitude_e5, true);
        row.name = text(TEXT_LOCATION);
        list_view_draw_row_at(y, LIST_VIEW_ROW_HEIGHT, &row, true);
        y += LIST_VIEW_ROW_HEIGHT;
        position_locator(value, entry.latitude_e5, entry.longitude_e5);
        row.name = text(TEXT_UI_GRID);
        list_view_draw_row_at(y, LIST_VIEW_ROW_HEIGHT, &row, true);
        y += LIST_VIEW_ROW_HEIGHT;
    }
    if (has_afrs) { // "439.440 T107.2 -5M" (#453)
        afrs_format(&afrs, text(TEXT_AFRS_NO_OFFSET), value, sizeof(value));
        row.name = text(TEXT_CAL_FREQUENCY);
        list_view_draw_row_at(y, LIST_VIEW_ROW_HEIGHT, &row, true);
        y += LIST_VIEW_ROW_HEIGHT;
    }
    if (entry.talker_alias[0]) { // its comment or status
        note_card_draw(y + GAP, WIDGET_BOTTOM_BAR_TOP - GAP, entry.talker_alias);
    }
}

// An APRS station's banner (aprs_heard.c): its page, from the banner's menu key, or automatic with the popup option
// Page: then only over the home screens (the channel, VFO and dual watch; not in a menu or while transmitting). A
// page shown already shows the station instead.
static bool banner_open(const char *call, bool automatic)
{
    const ui_screen_t *top = ui_top_screen();
    bool home = (top == &channel_screen) || (top == &vfo_screen) || (top == &dual_watch_screen);

    if (lock_screen_is_keypad_locked() || (automatic && (radio_is_transmitting() ||
                                                         !(home || (top == &aprs_station_screen))))) {
        return false;
    }
    if (top == &aprs_station_screen) {
        set_station(call);
        ui_redraw();
    } else {
        set_station(call);
        ui_push_titled(&aprs_station_screen, current, ICONS_APRS);
        closing = automatic;
    }
    if (closing) {
        ui_timer_start(APRS_HEARD_BANNER_MS); // from the last station shown
    }
    return true;
}

void aprs_station_init(void)
{
    ui_set_banner_action(banner_open);
}

const ui_screen_t aprs_station_screen = {
    .enter = enter,
    .handle = handle,
    .draw = draw,
};
