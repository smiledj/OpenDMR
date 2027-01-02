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
 * OpenDMR, screen: weather radio (weather_screen.h). Over the rows the frequency, the signal and what goes on; then the
 * channel and the sound (LEFT / RIGHT and the knob change them at once), then the alerts kept, the newest first, two
 * lines each. UP / DOWN move over all of them, the digits 1 - 7 choose a channel, the left key opens an alert (LEFT /
 * RIGHT and the knob: the newer and the older one), SK2 + the left key empties the list (asked first).
 *
 * The radio is on the page's channel while it is open, receive only: with "Alerts only" its receive tone is the
 * 1050 Hz alarm (alarm_tone.h).
 */

#include <stdio.h>
#include <string.h>

#include "util.h"
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "codeplug.h"
#include "datetime.h"
#include "alarm_tone.h"
#include "list_screen.h"
#include "message_box.h"
#include "radio.h"
#include "sound.h"
#include "text_wrap.h"
#include "tones.h"
#include "weather_store.h"
#include "weather_screen.h"

#define POLL_MS   200
#define HEAD_Y    LIST_VIEW_TOP
#define SET_Y     (HEAD_Y + 46) // the two settings
#define LABEL_Y   (SET_Y + (2 * list_view_row_height_shown()))
#define ROWS_Y    (LABEL_Y + 20)
#define WIDE      0x02 // codeplug_channel_t flag4
#define RX_ONLY   0x04
#define NO_ECO    0x20 // libre_dmr_flag1
#define CHANNELS  7

enum { ROW_CHANNEL, ROW_SOUND, ROW_ALERTS }; // the rows, then the alerts

// WX1 .. WX7 as the receivers number them, 10 Hz
static const uint32_t FREQUENCIES[CHANNELS] = {16255000, 16240000, 16247500, 16242500, 16245000, 16250000, 16252500};

static codeplug_channel_t channel;
static weather_settings_t set;
static weather_alert_t alert; // the one drawn or read (not on the UI task's stack)
static uint32_t changes;      // weather_store_changes() as shown
static int first;             // the alert in the first row
static int read_index;
static bool reading; // back from it: the list on the alert read last
static bool sk2_held;

typedef enum { STATE_NO_SIGNAL, STATE_STANDBY, STATE_LISTENING, STATE_ALERT } state_t;
static state_t state;
static int16_t dbm;

static const ui_screen_t read_screen;

static void tune(void)
{
    memset(&channel, 0, sizeof(channel));
    memset(channel.name, 0xFF, sizeof(channel.name));
    channel.mode = CODEPLUG_MODE_FM;
    channel.rx_freq = FREQUENCIES[set.channel];
    channel.tx_freq = channel.rx_freq;
    channel.rx_tone = (set.always != 0) ? CODEPLUG_CSS_NONE : TONES_ALARM_1050;
    channel.tx_tone = CODEPLUG_CSS_NONE;
    channel.flag4 = RX_ONLY | WIDE;
    channel.libre_dmr_flag1 = NO_ECO;
    channel.not_in_codeplug_flag = 0x01 | CODEPLUG_WEATHER;
}

static const codeplug_channel_t *radio_channel(void)
{
    return &channel;
}

// The signal, what goes on, the list; added: the alerts come since. True: something changed
static bool poll(int *added)
{
    int16_t signal = (int16_t)radio_signal_dbm();
    state_t now = alarm_tone_open() ? STATE_ALERT
                                    : (!radio_has_carrier() ? STATE_NO_SIGNAL
                                                            : ((set.always != 0) ? STATE_LISTENING : STATE_STANDBY));
    uint32_t stored = weather_store_changes();
    bool changed = (now != state) || (signal != dbm) || (stored != changes);

    *added = (weather_store_count() != 0) ? (int)(stored - changes) : 0;
    changes = stored;
    state = now;
    dbm = signal;
    return changed;
}

// The alerts shown, down to the hint bar
static int rows_shown(void)
{
    return (WIDGET_HINT_BAR_TOP - ROWS_Y) / list_view_row2_height_shown();
}

static void clamp(int32_t *selected)
{
    int count = weather_store_count();

    *selected = CLAMP(*selected, 0, ROW_ALERTS + count - 1);
    if (*selected >= ROW_ALERTS) {
        first = CLAMP(first, (int)*selected - ROW_ALERTS - (rows_shown() - 1), (int)*selected - ROW_ALERTS);
    }
    first = CLAMP(first, 0, MAX(count - rows_shown(), 0));
}

static void change(int row, int step)
{
    if (row == ROW_CHANNEL) {
        set.channel = (uint8_t)((set.channel + CHANNELS + (step % CHANNELS)) % CHANNELS);
    } else if (row == ROW_SOUND) {
        set.always ^= (uint8_t)(step & 1);
    } else {
        return;
    }
    tune();
}

/* ---- the page ---- */

static void cleared(bool yes)
{
    if (yes) {
        (void)weather_store_clear();
    }
}

static void ask_clear(void)
{
    static message_box_t question;

    question = (message_box_t){
        .title = text(TEXT_WEATHER),
        .line1 = text(TEXT_WX_CLEAR_QM),
        .buttons = MESSAGE_BOX_YES_NO,
        .answered = cleared,
    };
    ui_push(&message_box_screen, (void *)&question);
}

static void enter(void *arg)
{
    int32_t *selected = ui_state();

    (void)arg;
    weather_store_open();
    if (reading) {
        *selected = ROW_ALERTS + read_index;
        reading = false;
    } else {
        weather_settings_load(&set);
        tune();
        changes = weather_store_changes();
    }
    sk2_held = false;
    clamp(selected);
    ui_timer_start(POLL_MS);
}

static void leave(void)
{
    ui_timer_stop();
    weather_settings_save(&set);
}

static bool handle(const ui_event_t *ev)
{
    int32_t *selected = ui_state();
    bool press = (ev->type == UI_EVENT_KEY_PRESS);
    bool step = press || (ev->type == UI_EVENT_KEY_REPEAT);

    if (ev->type == UI_EVENT_TIMER) {
        int added;
        bool changed = poll(&added);

        if (added > 0) { // a new alert: to it
            *selected = ROW_ALERTS;
            first = 0;
        }
        clamp(selected);
        ui_timer_start(POLL_MS);
        return changed;
    }
    if (ev->type == UI_EVENT_DATA) {
        return (ev->what & UI_DATA_TIME) != 0; // the ages
    }
    if (ev->type == UI_EVENT_ROTARY) {
        change((int)*selected, ev->steps);
        return true;
    }
    if ((ev->key == UI_KEY_SK2) && (press || (ev->type == UI_EVENT_KEY_RELEASE))) {
        sk2_held = press;
        return true;
    }
    if (step && ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT))) {
        change((int)*selected, (ev->key == UI_KEY_RIGHT) ? 1 : -1);
        return true;
    }
    if (step && ((ev->key == UI_KEY_UP) || (ev->key == UI_KEY_DOWN))) {
        *selected += (ev->key == UI_KEY_DOWN) ? 1 : -1;
        clamp(selected);
        return true;
    }
    if (press && (ui_key_digit(ev->key) >= 1) && (ui_key_digit(ev->key) <= CHANNELS)) {
        set.channel = (uint8_t)(ui_key_digit(ev->key) - 1);
        tune();
        return true;
    }
    if (press && (ev->key == UI_KEY_GREEN)) {
        if ((ev->modifiers & UI_MODIFIER_SK2) && (weather_store_count() != 0)) {
            ask_clear();
        } else if (*selected >= ROW_ALERTS) {
            read_index = (int)*selected - ROW_ALERTS;
            reading = true;
            ui_push(&read_screen, NULL);
        } else {
            ui_key_beep(SOUND_ERROR);
        }
        return false;
    }
    list_handle_back(ev);
    return false;
}

static void format_frequency(uint32_t frequency, char *out, size_t size)
{
    snprintf(out, size, "%lu.%03lu", (unsigned long)(frequency / 100000u), (unsigned long)((frequency / 100u) % 1000u));
}

static void draw_head(void)
{
    static const text_id_t STATES[] = {TEXT_WX_NO_SIGNAL, TEXT_WX_STANDBY, TEXT_WX_LISTENING, TEXT_WX_ON_AIR};
    char line[16];
    theme_colour_t colour = (state == STATE_ALERT) ? THEME_COLOUR_WARNING
                                                   : ((state == STATE_LISTENING) ? THEME_COLOUR_RX : THEME_COLOUR_TEXT_LABEL);

    format_frequency(channel.rx_freq, line, sizeof(line));
    draw_text(WIDGET_SAFE, HEAD_Y + 1, line, &font_roboto24_bold, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT);
    draw_text(WIDGET_SAFE, HEAD_Y + 27, text(STATES[state]), &font_roboto14, FONT_ALIGN_LEFT, colour);
    snprintf(line, sizeof(line), "%d dBm", (int)dbm);
    draw_text(FB_WIDTH - WIDGET_SAFE, HEAD_Y + 3, line, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_DIM);
}

// The areas in a line, as many as fit the buffer
static void format_areas(const weather_alert_t *a, char *out, size_t size)
{
    size_t at = 0;

    out[0] = '\0';
    for (int i = 0; i < a->areas; i++) {
        char area[12];

        weather_area(a, i, area, sizeof(area));
        if ((at + strlen(area) + 3) > size) {
            break;
        }
        at += (size_t)snprintf(&out[at], size - at, "%s%s", (i > 0) ? ", " : "", area);
    }
}

static void draw(void)
{
    char sub[48], when[8], own[4], line[32];
    int selected = (int)*ui_state();
    int count = weather_store_count();

    snprintf(line, sizeof(line), "%d/%d", selected + 1, ROW_ALERTS + count);
    bars_draw_title(text(TEXT_WEATHER), line);
    draw_head();
    separator_draw(0, SET_Y - 1, FB_WIDTH);

    snprintf(line, sizeof(line), "WX%d", set.channel + 1);
    list_view_row_t row = {
        .icon = ICONS_COUNT, .name = text(TEXT_WX_CHANNEL), .value = line, .selected = (selected == ROW_CHANNEL),
        .adjustable = true,
    };
    list_view_draw_row_at(SET_Y, list_view_row_height_shown(), &row, false);
    row.name = text(TEXT_WX_SOUND);
    row.value = text((set.always != 0) ? TEXT_WX_ALWAYS : TEXT_WX_ALERTS_ONLY);
    row.selected = (selected == ROW_SOUND);
    list_view_draw_row_at(SET_Y + list_view_row_height_shown(), list_view_row_height_shown(), &row, false);
    separator_draw(0, LABEL_Y, FB_WIDTH);
    draw_text(WIDGET_SAFE, LABEL_Y + 3, text(TEXT_WX_RECEIVED), &font_roboto14, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);

    if (count == 0) {
        draw_text(WIDGET_SAFE, ROWS_Y + 8, text(TEXT_WX_NONE), &font_roboto17, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_DIM);
    }
    for (int r = 0; (r < rows_shown()) && ((first + r) < count); r++) {
        if (!weather_store_get(first + r, &alert)) {
            continue;
        }
        format_areas(&alert, sub, sizeof(sub));
        text_ago(alert.time, when, sizeof(when));
        list_view_row_t two = {
            .icon = ICONS_COUNT, .name = weather_event_name(&alert, own), .value = when, .sub = sub,
            .selected = (ROW_ALERTS + first + r) == selected,
        };
        list_view_draw_row2(ROWS_Y + (r * list_view_row2_height_shown()), &two);
    }

    bool on_alert = selected >= ROW_ALERTS;
    bars_hint_t left = {BARS_KEY_MENU, text((sk2_held && (count > 0)) ? TEXT_UI_DELETE : TEXT_SMS_READ), 0};
    bars_hint_t middle = {BARS_KEY_ARROWS_KNOB, text(TEXT_UI_CHANGE), BARS_ARROW_LEFT | BARS_ARROW_RIGHT};
    bars_hint_t right = {BARS_KEY_BACK, text(TEXT_UI_BACK), 0};

    bars_draw_hints((on_alert || (sk2_held && (count > 0))) ? &left : NULL, on_alert ? NULL : &middle, &right);
}

const ui_screen_t weather_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
    .channel = radio_channel,
};

/* ---- an alert ---- */

#define PITCH      22
#define READ_Y     (LIST_VIEW_TOP + 4)
#define AREAS_Y    (READ_Y + (5 * PITCH) + 6)
#define AREA_ROW   20
#define AREA_COLS  3
#define AREA_LINES ((WIDGET_BOTTOM_BAR_TOP - AREAS_Y - 22) / AREA_ROW)

static uint8_t areas_first; // the first line of areas shown

static void load(int index)
{
    read_index = CLAMP(index, 0, MAX(weather_store_count() - 1, 0));
    areas_first = 0;
}

static void read_enter(void *arg)
{
    (void)arg;
    load(read_index);
    ui_timer_start(POLL_MS);
}

static void read_leave(void)
{
    ui_timer_stop();
}

static bool read_handle(const ui_event_t *ev)
{
    bool step = (ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_KEY_REPEAT);

    if (ev->type == UI_EVENT_TIMER) {
        int added;

        (void)poll(&added);
        ui_timer_start(POLL_MS);
        if (added > 0) {
            load(0); // the new one
            return true;
        }
        return false;
    }
    if (step && ((ev->key == UI_KEY_DOWN) || (ev->key == UI_KEY_UP))) {
        int lines = weather_store_get(read_index, &alert) ? ((alert.areas + AREA_COLS - 1) / AREA_COLS) : 0;

        areas_first = (uint8_t)CLAMP(areas_first + ((ev->key == UI_KEY_DOWN) ? 1 : -1), 0, MAX(lines - AREA_LINES, 0));
        return true;
    }
    if (step && ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT))) {
        load(read_index + ((ev->key == UI_KEY_RIGHT) ? 1 : -1));
        return true;
    }
    if (ev->type == UI_EVENT_ROTARY) {
        load(read_index + ev->steps);
        return true;
    }
    list_handle_back(ev);
    return false;
}

static void read_line(int row, const char *left, const char *right)
{
    int32_t y = READ_Y + (row * PITCH);

    draw_text(WIDGET_SAFE, y, left, &font_roboto17, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);
    draw_text(FB_WIDTH - WIDGET_SAFE, y, right, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT);
}

// Seconds since 1970 as the clock shows it: "06-08 14:29"
static void format_time(uint32_t utc, char *out, size_t size)
{
    datetime_fields_t t;

    datetime_to_fields(utc + (uint32_t)(datetime_shown_is_utc() ? 0 : datetime_local_offset(utc)), &t);
    snprintf(out, size, "%02u-%02u %02u:%02u", (unsigned)t.month, (unsigned)t.day, (unsigned)t.hour, (unsigned)t.minute);
}

static void read_draw(void)
{
    char own[4], line[32], other[32];

    if (!weather_store_get(read_index, &alert)) {
        bars_draw_title(text(TEXT_WEATHER), NULL);
        bars_draw_keys(NULL, text(TEXT_UI_BACK));
        return;
    }
    snprintf(line, sizeof(line), "%d/%d", read_index + 1, weather_store_count());
    bars_draw_title(weather_event_name(&alert, own), line);

    text_id_t by = weather_originator(&alert);
    uint32_t issued = weather_issued(&alert);

    snprintf(line, sizeof(line), "%.3s", alert.event);
    if (by != TEXT_COUNT) {
        read_line(0, line, text(by));
    } else {
        snprintf(other, sizeof(other), "%.3s", alert.originator);
        read_line(0, line, other);
    }
    if (issued != 0) {
        format_time(issued, line, sizeof(line));
        format_time(issued + (alert.valid_min * 60u), other, sizeof(other));
    } else { // no clock: as sent
        unsigned until = (alert.minute + alert.valid_min) % 1440u;

        snprintf(line, sizeof(line), "%02u:%02u UTC", alert.minute / 60u, alert.minute % 60u);
        snprintf(other, sizeof(other), "%02u:%02u UTC", until / 60u, until % 60u);
    }
    read_line(1, text(TEXT_WX_ISSUED), line);
    read_line(2, text(TEXT_WX_VALID_TO), other);
    snprintf(line, sizeof(line), "%.8s", alert.from);
    read_line(3, text(TEXT_WX_STATION), line);
    format_frequency(alert.frequency, line, sizeof(line));
    snprintf(other, sizeof(other), "%d dBm", (int)alert.dbm);
    read_line(4, line, other);
    separator_draw(WIDGET_SAFE, AREAS_Y - 4, FB_WIDTH - (2 * WIDGET_SAFE));

    snprintf(line, sizeof(line), "%s (%u)", text(TEXT_WX_AREAS), (unsigned)alert.areas);
    draw_text(WIDGET_SAFE, AREAS_Y, line, &font_roboto14, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);
    for (int i = areas_first * AREA_COLS; (i < alert.areas) && (i < ((areas_first + AREA_LINES) * AREA_COLS)); i++) {
        weather_area(&alert, i, line, sizeof(line));
        draw_text(WIDGET_SAFE + ((i % AREA_COLS) * ((FB_WIDTH - (2 * WIDGET_SAFE)) / AREA_COLS)),
                  AREAS_Y + 20 + (((i / AREA_COLS) - areas_first) * AREA_ROW), line, &font_roboto17, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT);
    }
    bars_draw_keys(NULL, text(TEXT_UI_BACK));
}

static const ui_screen_t read_screen = {
    .enter = read_enter,
    .leave = read_leave,
    .handle = read_handle,
    .draw = read_draw,
};
