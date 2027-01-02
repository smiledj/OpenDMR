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
 * OpenDMR, UI: text over several lines (text_wrap.h).
 */

#include <stdio.h>
#include <string.h>

#include "datetime.h"
#include "text_wrap.h"

uint16_t text_wrap_start[TEXT_WRAP_LINES], text_wrap_length[TEXT_WRAP_LINES];

int text_wrap(const char *t, const font_t *font, int32_t width)
{
    int n = 0;
    const char *line = t;

    while (*line && (n < TEXT_WRAP_LINES)) {
        const char *p = line, *space = NULL, *end = line;
        char buf[TEXT_WRAP_LINE];

        for (;;) {
            const char *q = p;
            uint32_t c = font_utf8_next(&q);

            if ((c == 0) || (c == '\n')) {
                end = p;
                break;
            }
            size_t k = (size_t)(q - line);

            if (k < sizeof(buf)) {
                memcpy(buf, line, k);
                buf[k] = 0;
            }
            if ((p > line) && ((k >= sizeof(buf)) || (font_text_width(font, buf) > width))) {
                end = (space && (space > line)) ? space : p; // at the last space, else before this character
                break;
            }
            if (c == ' ') {
                space = p;
            }
            p = q;
        }
        text_wrap_start[n] = (uint16_t)(line - t);
        text_wrap_length[n] = (uint16_t)(end - line);
        n++;
        line = end;
        if ((*line == '\n') || (*line == ' ')) {
            line++;
        }
    }
    return n;
}

void text_ago(uint32_t when, char *out, size_t size)
{
    uint32_t now = datetime_now();

    out[0] = 0;
    if ((when == 0) || (now < when) || !datetime_is_valid()) {
        return;
    }
    uint32_t s = now - when;

    if (s < 60) {
        snprintf(out, size, "<1m");
    } else if (s < 3600) {
        snprintf(out, size, "%lum", (unsigned long)(s / 60));
    } else if (s < 86400) {
        snprintf(out, size, "%luh", (unsigned long)(s / 3600));
    } else {
        snprintf(out, size, "%lud", (unsigned long)(s / 86400));
    }
}
