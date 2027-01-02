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
 * OpenDMR, widget: a menu as large icons (widgets.h): ICON_GRID_COLUMNS a row, all on one page, the name under each; the
 * selected one on the accent colour. The list screen draws the lists that have large icons with it (list.c).
 */

#include <string.h>
#include "widgets.h"
#include "draw.h"
#include "fonts.h"
#include "framebuffer.h"
#include "icons_large.h"
#include "paint.h"

#define GAP       3
#define CELL_W    ((GRID_VIEW_WIDTH - ((ICON_GRID_COLUMNS - 1) * GAP)) / ICON_GRID_COLUMNS)
#define CELL_H    82
#define TOP       (LIST_VIEW_TOP + 1)
#define PAD       2
#define ICON_Y    3
#define NAME_Y    44 // the name's room under the icon: a line of the 17 px font, or two of 17 px
#define NAME_H    (CELL_H - NAME_Y - 2)
#define NAME_SIZE 48

int icon_grid_move(int index, int count, int dx, int dy)
{
    if (dx != 0) {
        return (index + dx + count) % count;
    }
    int next = index + (dy * ICON_GRID_COLUMNS);

    if (next >= count) { // from the bottom of the column to its top
        return index % ICON_GRID_COLUMNS;
    }
    if (next < 0) { // from the top to the lowest one of the column
        next = index + (((count - 1 - index) / ICON_GRID_COLUMNS) * ICON_GRID_COLUMNS);
    }
    return next;
}

// The width of the first length octets of name
static int32_t width_of(const char *name, size_t length, const font_t *font, char *line)
{
    memcpy(line, name, length);
    line[length] = '\0';
    return font_text_width(font, line);
}

// Where the name's second line begins (first: the length of the first line), NULL: one line. After a space; without one
// (Chinese) from Latin to Han if both lines fit there, else between any two characters but two Latin ones: as many as
// fit in the first line, but when that leaves one alone, and with spaces, where the longer line is the shortest
static const char *second_line(const char *name, const font_t *font, int32_t room, char *line, size_t size, size_t *first)
{
    const bool spaces = (strchr(name, ' ') != NULL);
    const char *best = NULL;
    const char *full = NULL; // the last place with the first line in the room
    int32_t best_width = 0;

    if (strlen(name) >= size) {
        return NULL;
    }
    for (const char *p = name; *p;) {
        const char *next = p;

        (void)font_utf8_next(&next);
        if (*next && (spaces ? (*p == ' ') : (((uint8_t)*p >= 0x80) || ((uint8_t)*next >= 0x80)))) {
            int32_t width = width_of(name, (size_t)((spaces ? p : next) - name), font, line);
            int32_t rest = font_text_width(font, next);

            if (!spaces && (width <= room)) {
                if (((uint8_t)*p < 0x80) && (rest <= room)) {
                    *first = (size_t)(next - name);
                    return next;
                }
                full = next;
            }
            width = (rest > width) ? rest : width;
            if (!best || (width < best_width)) {
                best = next;
                best_width = width;
            }
        }
        p = next;
    }
    if (full) {
        const char *after = full;

        (void)font_utf8_next(&after);
        best = *after ? full : best;
    }
    if (best) {
        *first = (size_t)(best - name) - (spaces ? 1 : 0);
    }
    return best;
}

static void draw_line_centred(int32_t x, int32_t y, const char *line, const font_t *font, theme_colour_t colour)
{
    const int32_t room = CELL_W - (2 * PAD);
    int32_t width = font_text_width(font, line);

    draw_text_fitted(x + PAD + ((width < room) ? ((room - width) / 2) : 0), y, line, font, room, colour);
}

static void draw_name(int32_t x, int32_t y, const char *name, theme_colour_t colour)
{
    const int32_t room = CELL_W - (2 * PAD);
    const font_t *font = &font_roboto17;
    const char *second = NULL;
    char line[NAME_SIZE];
    size_t first = 0;

    if (font_text_width(font, name) > room) {
        font = &font_roboto14; // (its Han are 17 px as well)
        if (font_text_width(font, name) > room) {
            second = second_line(name, font, room, line, sizeof(line), &first);
        }
    }
    if (!second) {
        draw_line_centred(x, y + ((NAME_H - font->line_height) / 2), name, font, colour);
        return;
    }
    memcpy(line, name, first);
    line[first] = '\0';
    draw_line_centred(x, y + (NAME_H / 2) - font->line_height, line, font, colour);
    draw_line_centred(x, y + (NAME_H / 2), second, font, colour);
}

void icon_grid_draw_cell(int index, const icon_grid_cell_t *cell)
{
    int32_t x = GRID_VIEW_LEFT + ((index % ICON_GRID_COLUMNS) * (CELL_W + GAP));
    int32_t y = TOP + ((index / ICON_GRID_COLUMNS) * (CELL_H + GAP));
    theme_colour_t colour = cell->selected ? THEME_COLOUR_ON_ACCENT : THEME_COLOUR_TEXT_SECOND;

    if (!fb_window_rows(y, y + CELL_H)) {
        return;
    }
    if (cell->selected) {
        paint_round_rect(x, y, CELL_W, CELL_H, WIDGET_CORNER, theme_colour(THEME_COLOUR_ACCENT), FB_ALPHA_OPAQUE);
    }
    fb_set_solid_levels(false);
    fb_draw_levels(x + ((CELL_W - ICONS_LARGE_SIZE) / 2), y + ICON_Y, icons_large[cell->icon], ICONS_LARGE_SIZE,
                   ICONS_LARGE_SIZE, theme_colour(colour));
    if (cell->value) { // beside the icon's top (how many messages)
        draw_text(x + CELL_W - 4, y + 3, cell->value, &font_roboto17, FONT_ALIGN_RIGHT,
                  cell->selected ? colour : THEME_COLOUR_TEXT_LABEL);
    }
    draw_name(x, y + NAME_Y, cell->name, cell->selected ? colour : THEME_COLOUR_TEXT);
}
