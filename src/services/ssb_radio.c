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
 * OpenDMR, service: USB / LSB received through the CPU (ssb_radio.h). The product detector of the FD6818 can't tell
 * the two sides of its oscillator apart: both fold into its audio, and no filter after it parts them. With the
 * oscillator 3 kHz beside the carrier (before 2027-01-02) a station 3.3 - 5.7 kHz beside came in as loud as the one
 * tuned to (HackRF). So the oscillator is 10 kHz beside, the chip's filters at their widest: the sideband lands at 7.3
 * - 9.7 kHz upside down, everything up to 17 kHz beside somewhere else, and what folds onto it is 17.3 - 19.7 kHz
 * away. The recording (38.4 kHz) becomes a complex signal at 8 kHz, 0 at the carrier but for a quarter turn a sample
 * (p25_phy.c AFREC_8K_IQ; 10 kHz at 8 kHz is 1 1/4 turns), then ssb_tx.c's complex FIR takes 300 - 2700 Hz, the real
 * part is the audio. Other ways tried: the chip's other audio outputs and IFs (all fold), its I and Q taken in turns
 * as the BT-9000 does (the turns have to be within some us, and FreeRTOS keeps the interrupts off for up to 58). Then
 * an AGC and the voice playback.
 *
 * The gain in two parts. The RF gain (the FD6818's AGC fixed, its gains set from here in steps): the recording clips at
 * about 8500, so a half (32 ms) peaking over rf_high takes a step down (two when it clipped); a step up only when the
 * recording, a step louder, would still stay under rf_up and has for rf_hang halves (the pauses of the voice keep the
 * gain, as a receiver's SSB AGC does: the FD6818's own AGC came back up in every pause, the noise with it). Its steps
 * measured (RF_GAIN); the recording's own noise (about rf_floor at the peaks) doesn't change with them. The change
 * shows in the recording 36 - 88 samples after the half it was decided on (measured): the audio AGC's envelope is
 * scaled by the same step late for a step down, early for a step up (rf_delay_down / up samples into the next half:
 * a miss is a moment quieter, not a burst), and the next decision looks only at the samples after that. Then the
 * audio AGC (hang) to the playback level.
 *
 * The audio AGC has two envelopes: a quick one, up within a few samples and down in 40 ms, and a slow one that follows
 * it (up in 64 ms, held for a second once it rose for 50 ms, then down in 1 s). The gain goes by the larger, so a click
 * is over with the quick one and the pauses of a voice keep the gain. The sound waits 2.4 ms: the gain is down before a
 * word comes. Both in 1/4096: as integers an envelope under 8192 never fell, and after a strong station a weak one
 * stayed 25 dB down.
 *
 * The delay: the recording read every 1 ms as it comes (38.4 kHz resampled to 8 kHz by the 1 ms tick, p25_phy.c
 * AFREC_8K_IQ: about 3.4 ms late), the playback in frames of
 * 4 ms (not the decoders' 20 ms: a sample waits for its frame to fill). The playback never ends here (no squelch):
 * what queued while the speaker started would stay queued for good, the recording and the playback running at the
 * same rate (measured 2026-12-05); a frame finding queue_max samples queued is dropped (at the start only, then none).
 * Measured with half reads and 20 ms frames (2026-12-09): a sample in to the FIFO 65 ms with 3 frames queued at most,
 * 45 ms with 2.
 */

#include <string.h>
#include "trx.h"
#include "codeplug.h"
#include "vocoder.h"
#include "p25_phy.h"
#include "afrx.h"
#include "voice_play.h"
#include "ssb_tx.h"
#include "ssb_radio.h"

#define OVERLAY_BSS   __attribute__((section(".ssbr_bss"))) // after the vocoder's RAM (ckcpu.ld), not zeroed
#define OFFSET        1000  // 10 Hz units: the oscillator 10 kHz beside the carrier
#define FRAME         32    // samples a playback frame: 4 ms
#define PCM_FRAMES    40    // 160 ms of audio
#define ENV_ONE       12    // the envelopes' fraction bits
#define AGC_MIN_ENV   (64 << ENV_ONE)
#define AHEAD         19    // samples the sound waits for its gain: 2.4 ms
#define HOLD_FROM     400   // samples (50 ms) the slow envelope rises on end before it is held
#define RF_STEPS      14
#define RF_CLIPPED    8000
#define HALF          256 // samples: the RF gain decided once every 32 ms

// The RF gain's steps, least to most: the FD6818's gains (trx_rf_gain(): the PGA down first, then the mixer, the LNA,
// the LNA short) and the gain relative to the most (Q16). Measured 2026-12-05 on COM23 with a HackRF tone: -69.2,
// -66.4, -62.3, -57.6, -53.1, -48.3, -42.3, -35.5, -29.3, -23.6, -18.0, -11.9, -6.1, 0 dB. The most (0x037E) is what
// the DMR table has; the FD6818's own index 0 .. 2 and 7 were -32, -19, -9.5 and -55 dB: a gap of 23 dB
static const uint16_t RF_WORD[RF_STEPS] = {0x0000, 0x0100, 0x0200, 0x0220, 0x0300, 0x0320, 0x0340,
                                           0x0360, 0x0378, 0x0379, 0x037A, 0x037B, 0x037C, 0x037E};
static const uint16_t RF_GAIN[RF_STEPS] = {23, 31, 50, 86, 145, 252, 503, 1100, 2246, 4330, 8250, 16652, 32469, 65535};

volatile uint8_t ssb_radio_soft = 1;
volatile uint8_t ssb_radio_rf_fix = 0xFF;
volatile uint16_t ssb_radio_rf_high = 7000;
volatile uint16_t ssb_radio_rf_up = 3500;
volatile uint16_t ssb_radio_rf_hang = 94;   // halves: 3 s
volatile uint16_t ssb_radio_rf_space = 5;   // halves between steps up: 160 ms
volatile uint16_t ssb_radio_rf_floor = 250;
volatile uint16_t ssb_radio_rf_delay_down = 100;
volatile uint16_t ssb_radio_rf_delay_up = 24;
volatile uint8_t ssb_radio_rf_force = 0xFF;
volatile uint32_t ssb_radio_rf_debug[4];
volatile uint16_t ssb_radio_agc_max = 32 * 256;
volatile uint16_t ssb_radio_agc_target = 12000;
volatile uint16_t ssb_radio_agc_hang = 8000;   // 1 s
volatile uint8_t ssb_radio_agc_attack = 9;     // the slow envelope, 1/512 a sample: 64 ms
volatile uint8_t ssb_radio_agc_release = 13;   // 1/8192 a sample: about 1 s
volatile uint16_t ssb_radio_queue_max = 64; // samples: 8 ms
volatile uint32_t ssb_radio_stats[4];
volatile uint32_t ssb_radio_dropped;
volatile uint32_t ssb_radio_tap_left;
int16_t ssb_radio_tap_in[SSB_RADIO_TAP] __attribute__((section(".ssbr_tap_bss"))); // freq_cal.c shares it (ckcpu.ld)
int16_t ssb_radio_tap_out[SSB_RADIO_TAP] OVERLAY_BSS;

static uint32_t rx_freq_set; // ssb_radio_start(), ssb_radio_retune()
static bool lsb_set;

static int16_t pcm[PCM_FRAMES * FRAME] OVERLAY_BSS;
static struct {
    int16_t line_re[2 * SSB_FIR_TAPS]; // twice: line_re[at + k] is the sample k before the last
    int16_t line_im[2 * SSB_FIR_TAPS];
    uint8_t at;
    uint8_t turn;   // quarters
    int32_t quick;  // the sound's two envelopes (before the gain)
    int32_t env;
    uint16_t rising; // samples env rises on end
    int32_t ahead[AHEAD];
    uint8_t ahead_at;
    uint16_t hang;  // samples left the gain is held
    int16_t *frame; // the playback frame being filled
    uint16_t fill;
    uint8_t rf;          // the RF gain's step (RF_WORD)
    uint8_t rf_from;     // the step before the last change, until the samples show it
    uint16_t rf_hang;    // halves before a step up
    int32_t rf_apply;    // samples until the last change shows in the recording (-1: none waiting)
    uint16_t half_n;     // samples of this half so far (the reads come in parts of a half)
} st OVERLAY_BSS;

bool ssb_radio_wanted(uint8_t mode)
{
    return ssb_radio_soft && codeplug_mode_is_ssb(mode);
}

static uint32_t oscillator(void)
{
    return lsb_set ? (rx_freq_set - OFFSET) : (rx_freq_set + OFFSET);
}

static void rf_set(uint8_t step)
{
    st.rf_apply = (step < st.rf) ? ssb_radio_rf_delay_down : ssb_radio_rf_delay_up;
    st.rf_from = st.rf;
    st.rf = step;
    trx_rf_gain(RF_WORD[step]);
    if (ssb_radio_tap_left) {
        ssb_radio_rf_debug[0] = SSB_RADIO_TAP - ssb_radio_tap_left; // the tap's next sample at the change
    }
    ssb_radio_rf_debug[2]++;
}

// After a half: its peak decides the RF gain for the next ones
static void rf_control(int32_t peak)
{
    if (st.rf_apply >= 0) {
        return; // the last change not in the samples yet
    }
    uint8_t want = ssb_radio_rf_force;
    if (want < RF_STEPS) {
        ssb_radio_rf_force = 0xFF;
        if (want != st.rf) {
            rf_set(want);
        }
        return;
    }
    if (ssb_radio_rf_fix < RF_STEPS) {
        return;
    }
    if (peak > (int32_t)ssb_radio_rf_high) {
        uint8_t down = (peak >= RF_CLIPPED) ? 2 : 1;
        st.rf_hang = ssb_radio_rf_hang;
        if (st.rf > 0) {
            rf_set((uint8_t)((st.rf > down) ? (st.rf - down) : 0));
        }
        return;
    }
    if (st.rf + 1 >= RF_STEPS) {
        return;
    }
    // the peak a step louder: the signal over the recording's own noise louder, the noise the same
    int32_t floor = ssb_radio_rf_floor;
    int32_t signal = (peak > floor) ? (peak - floor) : 0;
    int32_t louder = floor + (int32_t)(((int64_t)signal * RF_GAIN[st.rf + 1]) / RF_GAIN[st.rf]);
    if (louder >= (int32_t)ssb_radio_rf_up) {
        st.rf_hang = ssb_radio_rf_hang;
    } else if (st.rf_hang) {
        st.rf_hang--;
    } else {
        rf_set((uint8_t)(st.rf + 1));
        st.rf_hang = ssb_radio_rf_space;
    }
}

static void rx_init(void)
{
    memset(&st, 0, sizeof(st));
    st.env = AGC_MIN_ENV;
    st.rf_apply = -1;
    trx_ssb_baseband();
    st.rf = (ssb_radio_rf_fix < RF_STEPS) ? ssb_radio_rf_fix : (RF_STEPS - 1); // the most gain: nothing heard yet
    trx_rf_gain(RF_WORD[st.rf]);
    trx_tune(oscillator());
    voice_play_prepare(); // the speaker on: SSB has no squelch here
}

static int32_t scaled(int32_t v)
{
    return (int32_t)(((int64_t)v * RF_GAIN[st.rf]) / RF_GAIN[st.rf_from]);
}

// x: pairs (re, im)
static void samples(int16_t *x, int n)
{
    for (int i = 0; i < (n - 1); i += 2) {
        if (st.rf_apply >= 0 && st.rf_apply-- == 0) { // the RF step in the samples from here: all before it with it
            st.env = scaled(st.env);
            st.quick = scaled(st.quick);
            for (int k = 0; k < AHEAD; k++) {
                st.ahead[k] = scaled(st.ahead[k]);
            }
            afrec_peak = 0; // the half's peak from here: the new gain's
            if (ssb_radio_tap_left) {
                ssb_radio_rf_debug[1] = SSB_RADIO_TAP - ssb_radio_tap_left;
            }
        }
        int32_t zr = x[i] >> 1;
        int32_t zi = x[i + 1] >> 1;
        int32_t in = zr;
        if (st.turn & 1) { // times j
            int32_t t = zr;
            zr = -zi;
            zi = t;
        }
        if (st.turn & 2) {
            zr = -zr;
            zi = -zi;
        }
        st.turn = (uint8_t)((st.turn + 1) & 3);

        st.at = (uint8_t)((st.at == 0) ? (SSB_FIR_TAPS - 1) : (st.at - 1));
        st.line_re[st.at] = st.line_re[st.at + SSB_FIR_TAPS] = (int16_t)zr;
        st.line_im[st.at] = st.line_im[st.at + SSB_FIR_TAPS] = (int16_t)zi;
        const int16_t *line_re = &st.line_re[st.at];
        const int16_t *line_im = &st.line_im[st.at];
        int32_t sum_re = 0;
        int32_t sum_im = 0;
        for (int k = 0; k < SSB_FIR_TAPS; k++) {
            sum_re += ssb_fir_re[k] * line_re[k];
            sum_im += ssb_fir_im[k] * line_im[k];
        }
        int32_t y = (sum_re >> 14) - (sum_im >> 14);

        int32_t size = ((y < 0) ? -y : y) << ENV_ONE;
        if (size > st.quick) {
            st.quick += ((size - st.quick) >> 4) * 3;
        } else {
            st.quick -= (st.quick >> 12) * 13; // 1/315
        }
        if (st.quick > st.env) {
            st.env += (st.quick - st.env) >> ssb_radio_agc_attack;
            if (st.rising < HOLD_FROM) {
                st.rising++;
            } else {
                st.hang = ssb_radio_agc_hang;
            }
        } else {
            st.rising = 0;
            if (st.hang) {
                st.hang--;
            } else {
                st.env -= st.env >> ssb_radio_agc_release;
            }
        }
        if (st.env < AGC_MIN_ENV) {
            st.env = AGC_MIN_ENV;
        }
        int32_t gain = ((int32_t)ssb_radio_agc_target * 256) / (((st.quick > st.env) ? st.quick : st.env) >> ENV_ONE);
        if (gain > (int32_t)ssb_radio_agc_max) {
            gain = ssb_radio_agc_max;
        }
        int32_t now = st.ahead[st.ahead_at];
        st.ahead[st.ahead_at] = y;
        st.ahead_at = (uint8_t)((st.ahead_at + 1) % AHEAD);
        y = now;
        int32_t out = (y * gain) >> 8;
        out = (out > 32767) ? 32767 : ((out < -32768) ? -32768 : out);

        if (ssb_radio_tap_left) {
            uint32_t at = SSB_RADIO_TAP - ssb_radio_tap_left;
            if (at < SSB_RADIO_TAP) {
                ssb_radio_tap_in[at] = (int16_t)in;
                ssb_radio_tap_out[at] = (int16_t)out;
            }
            ssb_radio_tap_left--;
        }
        if (!st.frame) {
            st.frame = voice_play_frame(); // NULL: the queue full, the sample dropped
            st.fill = 0;
        }
        if (st.frame) {
            st.frame[st.fill++] = (int16_t)out;
            if (st.fill == FRAME) {
                if (voice_play_queued_samples() < ssb_radio_queue_max) {
                    voice_play_put();
                } else {
                    ssb_radio_dropped++; // the frame filled again
                }
                st.frame = 0;
            }
        }
        ssb_radio_stats[3] = (uint32_t)gain;
        if (++st.half_n == HALF) { // a half's worth: its peak decides the RF gain for the next ones
            uint16_t peak = afrec_peak;
            afrec_peak = 0;
            rf_control(peak);
            ssb_radio_rf_debug[3] = ((uint32_t)st.rf << 16) | peak;
            st.half_n = 0;
        }
    }
}

static const voice_play_cfg_t play_cfg = {
    .frames = pcm,
    .count = PCM_FRAMES,
    .frame_samples = FRAME,
    .start = 1, // at once: the queue is kept short by queue_max
    .underruns = &ssb_radio_stats[1],
    .writes = &ssb_radio_stats[2],
};

// the recording's samples until the task reads them (p25_phy.c afrec_ring(): the 1 ms tick writes)
#define REC_RING 1024
static int16_t rec_ring[REC_RING] OVERLAY_BSS;

static const afrx_ops_t ops = {
    .bw = AFREC_BW_FLAT, // no band-pass, no de-emphasis
    .overlay = OVERLAY_AMBE,
    .play = &play_cfg,
    .rx_init = rx_init,
    .samples = samples,
    .rate = AFREC_8K_IQ, // pairs at 8 kHz (p25_phy.c)
    .ring = rec_ring,
    .ring_n = REC_RING,
    .stats = {
        .halves = &ssb_radio_stats[0],
    },
};

void ssb_radio_start(uint32_t rx_freq, bool lsb)
{
    rx_freq_set = rx_freq;
    lsb_set = lsb;
    afrx_start(&ops);
}

void ssb_radio_stop(void)
{
    if (afrx_running(&ops)) {
        afrx_stop();
    }
}

void ssb_radio_retune(uint32_t rx_freq)
{
    rx_freq_set = rx_freq;
    trx_tune(oscillator());
}
