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
 * OpenDMR, service: the DMR call alert and radio check (call_alert.h, #771).
 *
 * Asking: preamble CSBKs and the request, then the answer waited for ANSWER_WAIT_MS, TRIES times at most. The result is
 * a notice. Received ones come from the receiver's task into a queue, the input task (call_alert_tick()) does the
 * rest: an alert rings, shows who (the left key on it: call back, app/contacts.c) and puts them on top of Last heard;
 * a check shows nothing. Both are answered unless the option is off. Nothing else is taken from another radio.
 */

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "codeplug.h"
#include "radio.h"
#include "dmr_compat.h"
#include "dmr.h"
#include "dmr_ids.h"
#include "extra_options.h"
#include "last_heard.h"
#include "sound.h"
#include "ui.h"
#include "call_alert.h"

#define RX_QUEUE        4
#define PREAMBLES       4    // 240 ms with the one asked: a receiver that saves power wakes up
#define TRIES           3
#define ANSWER_WAIT_MS  3000 // after the request is out
#define SEND_WAIT_MS    5000 // the channel busy sending: tried this long
#define ANSWER_DELAY_MS 700  // ours, after the request: a hotspot loses one sent at once (sms.c ACK_DELAY_MS)
#define REPEAT_MS       10000 // the same caller's alert again (its next try): answered, no second ring
#define ALERT_SHOWN_MS  UI_NOTICE_MS_MAX
#define RESULT_SHOWN_MS 3000

static uint8_t rx_queue[RX_QUEUE][10]; // the CSBKs' octets
static volatile uint32_t rx_in, rx_out;

static call_alert_status_t status;

typedef enum { ASK_NONE, ASK_SEND, ASK_ON_AIR, ASK_WAIT } ask_step_t;
static struct {
    volatile ask_step_t step;
    dmr_csbk_kind_t kind;
    TickType_t since;
} ask;

static struct {
    bool pending;
    dmr_csbk_t request;
    TickType_t since;
} answer;

static struct {
    uint32_t id;
    TickType_t at;
} rung;

static bool can_send(void)
{
    codeplug_channel_t channel;

    return radio_get_channel(&channel) && (channel.mode == CODEPLUG_MODE_DMR) && (radio_tx_check() == RADIO_TX_OK);
}

static void who_is(uint32_t id, char *text, size_t size)
{
    dmr_ids_caller_text(id, text, size);
    if (!text[0]) {
        snprintf(text, size, "%lu", (unsigned long)id);
    }
}

bool call_alert_ask(dmr_csbk_kind_t kind, uint32_t id)
{
    char who[UI_NOTICE_TEXT_MAX + 1];

    if (((kind != DMR_CSBK_ALERT) && (kind != DMR_CSBK_CHECK)) || (id == 0) || (id > 0xFFFFFF) || (id == trxDMRID) ||
        (ask.step != ASK_NONE) || !can_send()) {
        return false;
    }
    taskENTER_CRITICAL();
    status.state = CALL_ALERT_ASKING;
    status.id = id;
    status.tries = 0;
    ask.kind = kind;
    ask.since = xTaskGetTickCount();
    ask.step = ASK_SEND;
    taskEXIT_CRITICAL();
    who_is(id, who, sizeof(who));
    ui_notify_text((kind == DMR_CSBK_ALERT) ? TEXT_CALL_ALERT : TEXT_RADIO_CHECK, who, UI_NOTICE_TX,
                   TRIES * (ANSWER_WAIT_MS + 1000));
    return true;
}

static void finish(call_alert_state_t state)
{
    char who[UI_NOTICE_TEXT_MAX + 1];

    status.state = state;
    ask.step = ASK_NONE;
    who_is(status.id, who, sizeof(who));
    ui_notify_text((state == CALL_ALERT_ANSWERED)    ? TEXT_ANSWERED
                   : (state == CALL_ALERT_NO_ANSWER) ? TEXT_NO_ANSWER
                                                     : TEXT_SMS_FAILED,
                   who, (state == CALL_ALERT_ANSWERED) ? UI_NOTICE_OK : UI_NOTICE_ERROR, RESULT_SHOWN_MS);
    sound_play((state == CALL_ALERT_ANSWERED) ? SOUND_ACK : SOUND_NACK);
}

void call_alert_received(const uint8_t octets[10])
{
    dmr_csbk_t c;

    if (!dmr_csbk_parse(octets, &c) || ((rx_in - rx_out) >= RX_QUEUE)) {
        return;
    }
    if ((c.to != trxDMRID) && (c.from != trxDMRID)) {
        return; // others'
    }
    memcpy(rx_queue[rx_in % RX_QUEUE], octets, sizeof(rx_queue[0]));
    rx_in++;
}

static void alerted(uint32_t caller, TickType_t now)
{
    char who[UI_NOTICE_TEXT_MAX + 1];
    bool again = (rung.id == caller) && ((now - rung.at) < pdMS_TO_TICKS(REPEAT_MS));

    rung.id = caller;
    rung.at = now;
    if (again) {
        return;
    }
    status.alerts++;
    status.caller = caller;
    dmr_ids_caller_text(caller, who, sizeof(who));
    last_heard_add(caller, ((uint32_t)LAST_HEARD_PC_FLAG << 24) | trxDMRID, (uint8_t)trxGetDMRTimeSlot(), who);
    who_is(caller, who, sizeof(who));
    ui_notify_text(TEXT_CALL_ALERT, who, UI_NOTICE_CALL, ALERT_SHOWN_MS);
    sound_play(SOUND_CALL_ALERT);
}

static void received(const dmr_csbk_t *c, TickType_t now)
{
    if ((ask.step != ASK_NONE) && (status.tries > 0) && dmr_csbk_answers(c, ask.kind, trxDMRID, status.id)) {
        finish(CALL_ALERT_ANSWERED);
        return;
    }
    if (((c->kind != DMR_CSBK_ALERT) && (c->kind != DMR_CSBK_CHECK)) || (c->to != trxDMRID) || (c->from == trxDMRID)) {
        return; // an answer to nobody's question, or our own one repeated by the repeater
    }
    if (c->kind == DMR_CSBK_ALERT) {
        alerted(c->from, now);
    } else {
        status.checks++;
    }
    if (extra_options_dmr_auto_answer()) {
        answer.pending = true;
        answer.request = *c;
        answer.since = now;
    }
}

// request NULL: the one asked; else the answer to it. false: the last data are still being sent
static bool transmit(const dmr_csbk_t *request)
{
    dmr_data_tx_t tx; // half a kilobyte: the input task's stack has room (4 KB)
    bool built = request ? dmr_csbk_answer(&tx, DMR_DATA_PREAMBLES, request)
                         : dmr_csbk_request(&tx, PREAMBLES, ask.kind, status.id, trxDMRID);

    return built && !dmr_data_busy() && dmr_data_send(&tx);
}

static void answer_tick(TickType_t now)
{
    TickType_t waited = now - answer.since;

    if (!answer.pending || (waited < pdMS_TO_TICKS(ANSWER_DELAY_MS))) {
        return;
    }
    if (waited > pdMS_TO_TICKS(ANSWER_DELAY_MS + SEND_WAIT_MS)) {
        answer.pending = false;
        return;
    }
    if (can_send() && transmit(&answer.request)) {
        status.answers++;
        answer.pending = false;
    }
}

static void ask_tick(TickType_t now)
{
    TickType_t waited = now - ask.since;

    switch (ask.step) {
        case ASK_SEND:
            if (can_send() && transmit(NULL)) {
                status.tries++;
                ask.step = ASK_ON_AIR;
            } else if (waited > pdMS_TO_TICKS(SEND_WAIT_MS)) {
                finish(CALL_ALERT_NOT_SENT);
            }
            break;
        case ASK_ON_AIR:
            if (dmr_data_busy()) {
                break;
            }
            if (dmr_data_failed()) {
                finish(CALL_ALERT_NOT_SENT);
                break;
            }
            ask.since = now;
            ask.step = ASK_WAIT;
            break;
        case ASK_WAIT:
            if (waited > pdMS_TO_TICKS(ANSWER_WAIT_MS)) {
                if (status.tries >= TRIES) {
                    finish(CALL_ALERT_NO_ANSWER);
                } else {
                    ask.since = now;
                    ask.step = ASK_SEND;
                }
            }
            break;
        default:
            break;
    }
}

void call_alert_tick(void)
{
    TickType_t now = xTaskGetTickCount();

    while (rx_out != rx_in) {
        dmr_csbk_t c;

        (void)dmr_csbk_parse(rx_queue[rx_out % RX_QUEUE], &c);
        rx_out++;
        received(&c, now);
    }
    answer_tick(now);
    ask_tick(now);
}

uint32_t call_alert_caller(void)
{
    return status.caller;
}

void call_alert_status(call_alert_status_t *out)
{
    *out = status;
}
