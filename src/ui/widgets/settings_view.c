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
 * OpenDMR, widget: the rows of a page of settings (widgets.h): a name and its value, a heading over the first one of a
 * group; the selected one opened in an accent frame: a number on a slider with its ends, a choice with all its options
 * side by side when they fit, any other value large between two arrows. At the menus' font size (list_view.c).
 */

#include <stdio.h>
#include <string.h>
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "framebuffer.h"
#include "paint.h"
#include "text.h"
#include "util.h"

#define BOX_X      GRID_VIEW_LEFT
#define BOX_W      GRID_VIEW_WIDTH
#define LEFT       12
#define RIGHT      (FB_WIDTH - 12)
#define ROOM       (RIGHT - LEFT)
#define GAP        8
#define ARROW_W    6
#define ARROW_ROOM (ARROW_W + 6) // an arrow and the space to the value
#define ROW_PAD    8             // a row's height over its font's line
#define BOX_PAD    14            // the same of the selected one's first line, its frame in it
#define BOX_AFTER  2             // under the box
#define SLIDER_H   26            // the slider and the numbers under its ends
#define TRACK_H    6
#define OPTIONS_H  30
#define OPTION_H   24
#define OPTION_PAD 5             // at least, on each side of an option's text
#define VALUE_FONT (&font_roboto20)

static int32_t heading_height(void)
{
    return list_view_small_font_shown()->line_height + 5;
}

static const char *option_text(const settings_view_row_t *row, int i)
{
    return text(row->options[i]);
}

// The options side by side: the font they fit in, NULL: they don't; spare: the pixels left
static const font_t *options_font(const settings_view_row_t *row, int32_t *spare)
{
    const font_t *const fonts[] = {list_view_font_shown(), list_view_small_font_shown()};

    for (int f = 0; row->options && (f < 2); f++) {
        int32_t width = 0;

        for (int i = 0; i < row->options_count; i++) {
            width += font_text_width(fonts[f], option_text(row, i)) + (2 * OPTION_PAD);
        }
        if (width <= ROOM) {
            *spare = ROOM - width;
            return fonts[f];
        }
    }
    return NULL;
}

static bool is_switch(const settings_view_row_t *row)
{
    return row->is_bool && (switch_value(row->value) >= 0);
}

static int32_t value_room(const settings_view_row_t *row)
{
    return font_text_width(VALUE_FONT, row->value) + (row->adjustable ? (2 * ARROW_ROOM) : 0);
}

// The selected row's value under its name: too long to be beside it
static bool value_below(const settings_view_row_t *row)
{
    return row->value && row->value[0] && !is_switch(row) &&
           ((font_text_width(list_view_font_shown(), row->name) + GAP + value_room(row)) > ROOM);
}

static int32_t line_height(const settings_view_row_t *row)
{
    return list_view_font_shown()->line_height + (row->selected ? BOX_PAD : ROW_PAD);
}

int32_t settings_view_height(const settings_view_row_t *row)
{
    int32_t h = line_height(row) + (row->heading ? heading_height() : 0);
    int32_t spare;

    if (!row->selected) {
        return h;
    }
    h += BOX_AFTER;
    if (options_font(row, &spare)) {
        return h + OPTIONS_H;
    }
    return h + (value_below(row) ? (VALUE_FONT->line_height + 2) : 0) + (row->has_range ? SLIDER_H : 0);
}

// A triangle ARROW_W wide, centred on row cy; direction -1: to the left
static void draw_arrow(int32_t x, int32_t cy, int direction)
{
    for (int32_t i = 0; i < ARROW_W; i++) {
        int32_t half = (direction < 0) ? i : (ARROW_W - 1 - i);

        draw_fill_rect(x + i, cy - half, 1, (2 * half) + 1, THEME_COLOUR_ACCENT);
    }
}

// The value right aligned in rows y .. y + h - 1, the arrows on its sides when it changes
static void draw_large_value(int32_t y, int32_t h, const settings_view_row_t *row)
{
    int32_t right = RIGHT - (row->adjustable ? ARROW_ROOM : 0);
    int32_t width = font_text_width(VALUE_FONT, row->value);
    int32_t room = ROOM - (row->adjustable ? (2 * ARROW_ROOM) : 0);

    width = MIN(width, room);
    draw_text_fitted(right - width, y + ((h - VALUE_FONT->line_height) / 2), row->value, VALUE_FONT, room,
                     THEME_COLOUR_TEXT);
    if (row->adjustable) {
        draw_arrow(right - width - ARROW_ROOM, y + (h / 2), -1);
        draw_arrow(RIGHT - ARROW_W, y + (h / 2), 1);
    }
}

static void draw_slider(int32_t y, const settings_view_row_t *row)
{
    const int32_t range = MAX(row->max - row->min, 1);
    const int32_t at = CLAMP(((row->number - row->min) * ROOM) / range, 0, ROOM);
    const font_t *font = &font_roboto12;
    char end[8];

    draw_fill_rect(LEFT, y, ROOM, TRACK_H, THEME_COLOUR_OFF);
    draw_fill_rect(LEFT, y, at, TRACK_H, THEME_COLOUR_ACCENT);
    draw_fill_circle(CLAMP(LEFT + at, LEFT + 5, RIGHT - 5), y + (TRACK_H / 2), 5 * 4, THEME_COLOUR_TEXT);
    snprintf(end, sizeof(end), "%d", row->min);
    draw_text(LEFT, y + TRACK_H + 3, end, font, FONT_ALIGN_LEFT, THEME_COLOUR_TEXT_DIM);
    snprintf(end, sizeof(end), "%d", row->max);
    draw_text(RIGHT, y + TRACK_H + 3, end, font, FONT_ALIGN_RIGHT, THEME_COLOUR_TEXT_DIM);
}

static void draw_options(int32_t y, const settings_view_row_t *row, const font_t *font, int32_t spare)
{
    int32_t x = LEFT;

    for (int i = 0; i < row->options_count; i++) {
        const char *option = option_text(row, i);
        int32_t w = font_text_width(font, option) + (2 * OPTION_PAD) + (spare / row->options_count);
        bool chosen = (i == row->option);

        if (chosen) {
            paint_round_rect(x, y, w, OPTION_H, WIDGET_CORNER, theme_colour(THEME_COLOUR_ACCENT), FB_ALPHA_OPAQUE);
        }
        draw_text(x + (w / 2), y + ((OPTION_H - font->line_height) / 2), option, font, FONT_ALIGN_CENTER,
                  chosen ? THEME_COLOUR_ON_ACCENT : THEME_COLOUR_TEXT_DIM);
        x += w;
    }
}

static void draw_heading(int32_t y, const char *heading)
{
    const font_t *font = list_view_small_font_shown();
    int32_t x = LEFT + font_text_width(font, heading) + GAP;

    draw_text(LEFT, y + 3, heading, font, FONT_ALIGN_LEFT, THEME_COLOUR_ACCENT);
    separator_draw(x, y + 3 + (font->line_height / 2), RIGHT - x);
}

static void draw_selected(int32_t y, int32_t h, const settings_view_row_t *row)
{
    const font_t *font = list_view_font_shown();
    const int32_t line = line_height(row);
    int32_t name_room = ROOM;
    int32_t next = y + line;
    int32_t spare = 0;
    const font_t *options = options_font(row, &spare);

    grid_view_draw_box(BOX_X, y, BOX_W, h, true);
    if (is_switch(row)) {
        name_room = switch_draw(RIGHT, y + ((line - SWITCH_HEIGHT) / 2), (switch_value(row->value) == 1)) - GAP - LEFT;
    } else if (options) {
        draw_options(next - 2, row, options, spare);
    } else if (value_below(row)) {
        draw_large_value(next - 3, VALUE_FONT->line_height, row);
        next += VALUE_FONT->line_height + 2;
    } else if (row->value && row->value[0]) {
        draw_large_value(y, line, row);
        name_room = ROOM - value_room(row) - GAP;
    } else if (row->opens) {
        draw_arrow(RIGHT - ARROW_W, y + (line / 2), 1);
        name_room = ROOM - ARROW_ROOM;
    }
    if (row->has_range && !options) {
        draw_slider(next, row);
    }
    draw_text_fitted(LEFT, y + ((line - font->line_height) / 2), row->name, font, name_room, THEME_COLOUR_TEXT);
}

static void draw_plain(int32_t y, int32_t h, const settings_view_row_t *row)
{
    const font_t *font = list_view_font_shown();
    const font_t *value_font = font;
    int32_t text_y = y + ((h - font->line_height) / 2);
    int32_t name_room = ROOM;

    if (is_switch(row)) {
        name_room = switch_draw(RIGHT, y + ((h - SWITCH_HEIGHT) / 2), (switch_value(row->value) == 1)) - GAP - LEFT;
    } else if (row->value && row->value[0]) {
        int32_t name_width = font_text_width(font, row->name);

        if ((name_width + GAP + font_text_width(font, row->value)) > ROOM) {
            value_font = list_view_small_font_shown();
        }
        // the name whole, the value cut (whole when the row is selected)
        int32_t room = ROOM - MIN(name_width, (ROOM / 2)) - GAP;
        int32_t width = MIN(font_text_width(value_font, row->value), room);

        draw_text_fitted(RIGHT - width, text_y + (font->ascent - value_font->ascent), row->value, value_font, width,
                         THEME_COLOUR_TEXT_DIM);
        name_room = ROOM - width - GAP;
    }
    draw_text_fitted(LEFT, text_y, row->name, font, name_room, THEME_COLOUR_TEXT);
}

void settings_view_draw(int32_t y, const settings_view_row_t *row)
{
    int32_t h = settings_view_height(row);

    if (!fb_window_rows(y, y + h)) {
        return;
    }
    if (row->heading) {
        draw_heading(y, row->heading);
        y += heading_height();
        h -= heading_height();
    }
    if (row->selected) {
        draw_selected(y, h - BOX_AFTER, row);
    } else {
        draw_plain(y, h, row);
    }
}
