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
 * OpenDMR, screen: ACARS (acars_screen.h). Over the list the frequency, where it is used and the signal; the messages,
 * the newest first, two lines each: the registration and the flight, how long ago; the label and the text's start.
 * Under them how many were received and how many damaged since the page was opened.
 *
 * UP / DOWN select, LEFT / RIGHT and the knob change the frequency (the usual ones; the digits type another), the left
 * key opens the message: what is known of it, then its text (UP / DOWN scroll, LEFT / RIGHT the newer and the older
 * one). SK2 + the left key empties the list (asked first).
 *
 * The receiver runs on both screens (acars_radio.h, by the channel's CODEPLUG_ACARS), receive only.
 */

#include <stdio.h>
#include <string.h>

#include "util.h"
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "codeplug.h"
#include "datetime.h"
#include "freq_entry.h"
#include "list_screen.h"
#include "message_box.h"
#include "radio.h"
#include "sound.h"
#include "text_wrap.h"
#include "acars_radio.h"
#include "acars_store.h"
#include "acars_screen.h"

#define POLL_MS    200
#define HEAD_Y     LIST_VIEW_TOP
#define HEAD_H     46
#define ROWS_Y     (HEAD_Y + HEAD_H)
#define COUNT_Y    (ROWS_Y + (4 * 44) + 8) // the counts, over the hint bar
#define READ_PITCH 21
#define RX_ONLY    0x04 // codeplug_channel_t flag4
#define NO_ECO     0x20 // libre_dmr_flag1
#define SQL        10

// The usual frequencies (10 Hz) and where
static const struct {
    uint32_t frequency;
    text_id_t where;
} usual[] = {
    {13155000, TEXT_ACARS_WORLD},   {13172500, TEXT_ACARS_EUROPE},  {13152500, TEXT_ACARS_EUROPE},
    {13182500, TEXT_ACARS_EUROPE},  {13185000, TEXT_ACARS_EUROPE},  {13690000, TEXT_ACARS_EUROPE},
    {13692500, TEXT_ACARS_EUROPE},  {13675000, TEXT_ACARS_EUROPE_AMERICA}, {13002500, TEXT_ACARS_AMERICA},
    {12912500, TEXT_ACARS_AMERICA}, {13042500, TEXT_ACARS_AMERICA}, {13045000, TEXT_ACARS_AMERICA},
    {13112500, TEXT_ACARS_AMERICA}, {13147500, TEXT_ACARS_AMERICA}, {13670000, TEXT_ACARS_AMERICA},
    {13680000, TEXT_ACARS_AMERICA}, {13685000, TEXT_ACARS_AMERICA}, {13145000, TEXT_ACARS_ASIA},
};
#define USUAL ((int)(sizeof(usual) / sizeof(usual[0])))

static codeplug_channel_t channel;
static acars_record_t record; // the one drawn or read (not on the UI task's stack)
static uint32_t changes;      // acars_store_changes() as shown
static uint32_t shown_seq;    // the newest message then: the selection stays on its message as others come
static int first;
static int read_index;
static bool reading; // back from it: the list on the message read last
static uint8_t lines, read_first;
static bool sk2_held;
static uint8_t receiving; // what the header shows
static int16_t dbm;

static const ui_screen_t read_screen;

static void tune(uint32_t frequency)
{
    memset(&channel, 0, sizeof(channel));
    memset(channel.name, 0xFF, sizeof(channel.name));
    channel.mode = CODEPLUG_MODE_AM;
    channel.rx_freq = frequency;
    channel.tx_freq = frequency;
    channel.rx_tone = CODEPLUG_CSS_NONE;
    channel.tx_tone = CODEPLUG_CSS_NONE;
    channel.flag4 = RX_ONLY;
    channel.libre_dmr_flag1 = NO_ECO;
    channel.sql = SQL;
    channel.not_in_codeplug_flag = 0x01 | CODEPLUG_ACARS | CODEPLUG_SILENT;
}

static const codeplug_channel_t *radio_channel(void)
{
    return &channel;
}

static int usual_index(void) // -1: a typed one
{
    for (int i = 0; i < USUAL; i++) {
        if (usual[i].frequency == channel.rx_freq) {
            return i;
        }
    }
    return -1;
}

static void step_frequency(int steps)
{
    int at = usual_index();

    if (at < 0) { // from a typed one to the first or the last
        at = (steps > 0) ? -1 : USUAL;
    }
    at = (at + steps) % USUAL;
    tune(usual[(at < 0) ? (at + USUAL) : at].frequency);
}

static uint32_t entry_now(void)
{
    return channel.rx_freq;
}

static bool entry_set(uint32_t frequency)
{
    if (!codeplug_frequency_is_valid(frequency)) {
        ui_key_beep(SOUND_ERROR);
        return false;
    }
    tune(frequency);
    return true;
}

static const freq_entry_t entry = {TEXT_ACARS, entry_now, entry_set};

/* ---- shared by both screens ---- */

static uint32_t newest_seq(void)
{
    return acars_store_get(0, &record) ? record.seq : 0;
}

// The signal and the receiver's state; new messages: how many (0: none), or the list emptied (-1)
static bool poll(int *added)
{
    uint8_t now = acars_radio_receiving() ? 1 : 0;
    int16_t signal = (int16_t)radio_signal_dbm();
    bool changed = (now != receiving) || (signal != dbm);

    receiving = now;
    dbm = signal;
    *added = 0;
    if (acars_store_changes() != changes) {
        uint32_t seq = newest_seq();

        changes = acars_store_changes();
        *added = (seq == 0) ? -1 : (int)(seq - shown_seq);
        shown_seq = seq;
        changed = true;
    }
    return changed;
}

// The two-line rows between the frequency and the counts
static int rows_shown(void)
{
    return (COUNT_Y - ROWS_Y) / list_view_row2_height_shown();
}

static void clamp(int32_t *selected)
{
    int count = acars_store_count();

    *selected = CLAMP(*selected, 0, MAX(count - 1, 0));
    first = CLAMP(first, (int)*selected - (rows_shown() - 1), (int)*selected);
    first = MAX(first, 0);
}

static void format_frequency(uint32_t frequency, char *out, size_t size)
{
    if ((frequency % 100u) == 0) {
        snprintf(out, size, "%lu.%03lu", (unsigned long)(frequency / 100000u),
                 (unsigned long)((frequency / 100u) % 1000u));
    } else {
        snprintf(out, size, "%lu.%05lu", (unsigned long)(frequency / 100000u), (unsigned long)(frequency % 100000u));
    }
}

/* ---- the list ---- */

static void cleared(bool yes)
{
    if (yes) {
        (void)acars_store_clear();
    }
}

static void ask_clear(void)
{
    static message_box_t question;

    question = (message_box_t){
        .title = text(TEXT_ACARS),
        .line1 = text(TEXT_ACARS_CLEAR_QM),
        .buttons = MESSAGE_BOX_YES_NO,
        .answered = cleared,
    };
    ui_push(&message_box_screen, (void *)&question);
}

static void enter(void *arg)
{
    int32_t *selected = ui_state();

    (void)arg;
    acars_store_open();
    changes = acars_store_changes();
    shown_seq = newest_seq();
    if (channel.rx_freq == 0) { // the first time since the power on: where the last message came
        tune((shown_seq != 0) ? record.frequency : usual[0].frequency);
    }
    if (reading) {
        *selected = read_index;
        reading = false;
    }
    sk2_held = false;
    clamp(selected);
    ui_timer_start(POLL_MS);
}

static void leave(void)
{
    ui_timer_stop();
}

static bool handle(const ui_event_t *ev)
{
    int32_t *selected = ui_state();
    bool press = (ev->type == UI_EVENT_KEY_PRESS);
    bool step = press || (ev->type == UI_EVENT_KEY_REPEAT);

    if (ev->type == UI_EVENT_TIMER) {
        int added;
        bool changed = poll(&added);

        if ((added > 0) && (*selected > 0)) { // the top one stays the top one: the newest
            *selected += added;
            first += added;
        }
        clamp(selected);
        ui_timer_start(POLL_MS);
        return changed;
    }
    if (ev->type == UI_EVENT_DATA) {
        return (ev->what & UI_DATA_TIME) != 0; // the ages
    }
    if (ev->type == UI_EVENT_ROTARY) {
        step_frequency(ev->steps);
        return true;
    }
    if ((ev->key == UI_KEY_SK2) && (press || (ev->type == UI_EVENT_KEY_RELEASE))) {
        sk2_held = press;
        return true;
    }
    if (step && ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT))) {
        step_frequency((ev->key == UI_KEY_RIGHT) ? 1 : -1);
        return true;
    }
    if (step && ((ev->key == UI_KEY_UP) || (ev->key == UI_KEY_DOWN))) {
        *selected += (ev->key == UI_KEY_DOWN) ? 1 : -1;
        clamp(selected);
        return true;
    }
    if (press && (ev->key == UI_KEY_GREEN)) {
        if (acars_store_count() == 0) {
            ui_key_beep(SOUND_ERROR);
        } else if (ev->modifiers & UI_MODIFIER_SK2) {
            ask_clear();
        } else {
            read_index = (int)*selected;
            reading = true;
            ui_push(&read_screen, (void *)1);
        }
        return false;
    }
    if (press && (ui_key_digit(ev->key) >= 0)) {
        ui_push(&freq_entry_screen, (void *)&entry);
        (void)freq_entry_screen.handle(ev); // its first digit
        return false;
    }
    list_handle_back(ev);
    return false;
}

static void draw_head(void)
{
    char line[32];
    int at = usual_index();
    int32_t right = FB_WIDTH - WIDGET_SAFE;

    format_frequency(channel.rx_freq, line, sizeof(line));
    draw_text(WIDGET_SAFE, HEAD_Y + 1, line, &font_roboto24_bold, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT);
    draw_text(WIDGET_SAFE, HEAD_Y + 27, (at >= 0) ? text(usual[at].where) : "MHz AM", &font_roboto14, FONT_ALIGN_LEFT,
              THEME_COLOUR_TEXT_LABEL);
    snprintf(line, sizeof(line), "%d dBm", (int)dbm);
    draw_text(right, HEAD_Y + 3, line, &font_roboto17, FONT_ALIGN_RIGHT, receiving ? THEME_COLOUR_RX : THEME_COLOUR_TEXT_DIM);
    draw_text(right, HEAD_Y + 27, receiving ? text(TEXT_SSTV_RECEIVING) : "", &font_roboto14, FONT_ALIGN_RIGHT,
              THEME_COLOUR_RX);
}

static void draw(void)
{
    char name[24], sub[48], when[8], line[48];
    int selected = (int)*ui_state();
    int count = acars_store_count();

    snprintf(line, sizeof(line), "%d/%d", selected + 1, count);
    bars_draw_title(text(TEXT_ACARS), (count > 0) ? line : NULL);
    draw_head();
    separator_draw(0, ROWS_Y - 1, FB_WIDTH);
    if (count == 0) {
        draw_text(WIDGET_SAFE, ROWS_Y + 12, text(TEXT_ACARS_WAITING), &font_roboto17, FONT_ALIGN_LEFT,
                  THEME_COLOUR_TEXT_DIM);
    }
    for (int r = 0; (r < rows_shown()) && ((first + r) < count); r++) {
        const acars_message_t *m = &record.message;

        if (!acars_store_get(first + r, &record)) {
            continue;
        }
        const char *what = acars_label_name(m->label);

        snprintf(name, sizeof(name), "%s  %s", (m->reg[0] != '\0') ? m->reg : "-", m->flight);
        snprintf(sub, sizeof(sub), "%s  %.42s", m->label, (m->length > 0) ? m->text : ((what != NULL) ? what : ""));
        for (char *c = sub; *c != '\0'; c++) {
            *c = (*c == '\n') ? ' ' : *c;
        }
        text_ago(record.time, when, sizeof(when));
        list_view_row_t row = {
            .icon = ICONS_COUNT, .name = name, .value = when, .sub = sub, .selected = (first + r) == selected,
        };
        list_view_draw_row2(ROWS_Y + (r * list_view_row2_height_shown()), &row);
    }
    snprintf(line, sizeof(line), "%s %lu   %s %lu", text(TEXT_ACARS_RECEIVED), (unsigned long)acars_radio_stats.frames.good,
             text(TEXT_ACARS_DAMAGED), (unsigned long)acars_radio_stats.frames.bad);
    draw_text(WIDGET_SAFE, COUNT_Y, line, &font_roboto14, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_LABEL);

    bars_hint_t left = {BARS_KEY_MENU, text(sk2_held ? TEXT_UI_DELETE : TEXT_SMS_READ), 0};
    bars_hint_t middle = {BARS_KEY_ARROWS_KNOB, "MHz", BARS_ARROW_LEFT | BARS_ARROW_RIGHT};
    bars_hint_t right = {BARS_KEY_BACK, text(TEXT_UI_BACK), 0};

    bars_draw_hints(&left, &middle, &right);
}

const ui_screen_t acars_screen = {
    .enter = enter,
    .leave = leave,
    .handle = handle,
    .draw = draw,
    .channel = radio_channel,
};

/* ---- a message ---- */

#define READ_HEAD  4 // lines over the text
#define READ_Y     (LIST_VIEW_TOP + 4)
#define READ_TEXT  (READ_Y + (READ_HEAD * READ_PITCH) + 6)
#define READ_ROWS  ((WIDGET_BOTTOM_BAR_TOP - READ_TEXT) / READ_PITCH)

// The message at index into the record, scrolled to its line from
static void load(int index, uint8_t from)
{
    read_index = CLAMP(index, 0, MAX(acars_store_count() - 1, 0));
    read_first = from;
    lines = 0;
    if (acars_store_get(read_index, &record)) {
        lines = (uint8_t)text_wrap(record.message.text, &font_roboto17, FB_WIDTH - (2 * WIDGET_SAFE));
    }
}

static void read_enter(void *arg)
{
    load(read_index, (arg != NULL) ? 0 : read_first);
    ui_timer_start(POLL_MS);
}

static bool read_handle(const ui_event_t *ev)
{
    bool step = (ev->type == UI_EVENT_KEY_PRESS) || (ev->type == UI_EVENT_KEY_REPEAT);

    if (ev->type == UI_EVENT_TIMER) {
        int added;

        (void)poll(&added); // it reads the newest into the record: the one shown again
        ui_timer_start(POLL_MS);
        if (added == 0) {
            return false;
        }
        load(read_index + MAX(added, 0), read_first);
        return true;
    }
    if (step && (ev->key == UI_KEY_DOWN)) {
        read_first = (uint8_t)(read_first + (((read_first + READ_ROWS) < lines) ? 1 : 0));
        return true;
    }
    if (step && (ev->key == UI_KEY_UP)) {
        read_first = (uint8_t)(read_first - ((read_first > 0) ? 1 : 0));
        return true;
    }
    if (step && ((ev->key == UI_KEY_LEFT) || (ev->key == UI_KEY_RIGHT))) {
        load(read_index + ((ev->key == UI_KEY_RIGHT) ? 1 : -1), 0);
        return true;
    }
    if (ev->type == UI_EVENT_ROTARY) {
        load(read_index + ev->steps, 0);
        return true;
    }
    list_handle_back(ev);
    return false;
}

static void read_line(int row, const char *left, const char *right)
{
    int32_t y = READ_Y + (row * READ_PITCH);
    int32_t end = FB_WIDTH - WIDGET_SAFE;

    draw_text(end, y, right, &font_roboto17, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_DIM);
    draw_text_fitted(WIDGET_SAFE, y, left, &font_roboto17,
                     end - WIDGET_SAFE - 8 - font_text_width(&font_roboto17, right), THEME_COLOUR_TEXT);
}

static void read_draw(void)
{
    const acars_message_t *m = &record.message;
    const char *what = acars_label_name(m->label);
    char line[48], other[32];

    snprintf(other, sizeof(other), "%d/%d", read_index + 1, acars_store_count());
    bars_draw_title((m->reg[0] != '\0') ? m->reg : "-", other);

    // the flight, the number; the label; the block, the mode, the block acknowledged; the frequency, the signal; when
    snprintf(line, sizeof(line), "%s %s", text(TEXT_ACARS_FLIGHT), (m->flight[0] != '\0') ? m->flight : "-");
    read_line(0, line, m->number);
    snprintf(line, sizeof(line), "%s  %s", m->label, (what != NULL) ? what : "");
    read_line(1, line, m->downlink ? text(TEXT_ACARS_FROM_AIR) : text(TEXT_ACARS_FROM_GROUND));
    snprintf(line, sizeof(line), "%s %c%s  %s %c", text(TEXT_ACARS_BLOCK), (m->block > ' ') ? (char)m->block : '-',
             m->more ? "+" : "", text(TEXT_MODE), (m->mode > ' ') ? (char)m->mode : '-');
    if (m->ack > ' ') {
        snprintf(other, sizeof(other), "ACK %c", (char)m->ack);
    } else {
        other[0] = '\0';
    }
    read_line(2, line, other);
    if (record.time != 0) {
        datetime_fields_t t;

        datetime_to_fields(record.time + datetime_local_offset(record.time), &t);
        snprintf(other, sizeof(other), "%02u-%02u %02u:%02u", t.month, t.day, t.hour, t.minute);
    } else {
        other[0] = '\0';
    }
    format_frequency(record.frequency, line, sizeof(line) - 12);
    snprintf(&line[strlen(line)], 12, "  %d dBm", (int)record.dbm);
    read_line(3, line, other);
    separator_draw(WIDGET_SAFE, READ_TEXT - 4, FB_WIDTH - (2 * WIDGET_SAFE));

    for (int i = 0; (i < READ_ROWS) && ((read_first + i) < lines); i++) {
        char part[TEXT_WRAP_LINE];
        int k = read_first + i;

        memcpy(part, &m->text[text_wrap_start[k]], text_wrap_length[k]);
        part[text_wrap_length[k]] = '\0';
        draw_text(WIDGET_SAFE, READ_TEXT + (i * READ_PITCH), part, &font_roboto17, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT);
    }
    bars_draw_keys(NULL, text(TEXT_UI_BACK));
}

static const ui_screen_t read_screen = {
    .enter = read_enter,
    .leave = leave,
    .handle = read_handle,
    .draw = read_draw,
};
