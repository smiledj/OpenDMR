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
 * OpenDMR, service: SSB transmit by polar modulation (ssb_tx.h). Fixed point: phases 2^32 a turn, amplitudes Q15,
 * CORDIC for the tones (rotation) and for the signal's phase and magnitude (vectoring). The instantaneous frequency
 * is the step from the phase sent so far to the signal's, limited (at the envelope's nulls it jumps): the phase
 * error that leaves is made up by the next steps, so the phase never drifts off.
 */

#include "hw.h"
#include "hal.h"
#include "modem.h"
#include "trx.h"
#include "trx_spi.h"
#include "util.h"
#include "dmr_compat.h"
#include "ssb_tx.h"
#include "systime.h"
#include "ssb_radio.h"
#include "mic_level.h"

#define TIMER_BLOCK 3    // TIMER4 of the main firmware (C7000_DRV.h), vector 36: free
#define IRQ_TIMER4  4
#define PSR_IE      (1u << 6)
#define PULSE_BLOCK 2    // the gain's change inside a step; vector 35: free
#define IRQ_PULSE   3
// The baseband's own rate: the CPU and the baseband run off one crystal (measured 2026-12-05: 256 ticks every half for
// 10 s), so each tick drives the PA for the sample the baseband plays. 8020 Hz with a resync at each half (before)
// moved the envelope against the frequency by up to a sample, differently in each half
#define TIMER_HZ    8000 // with the envelope by the gain (ssb_tx_bias) twice that
#define RATE_HZ     8000
#define STEP_PER_HZ 536871 // 2^32 / RATE_HZ: a phase step of 1 Hz
#define MAX_HZ_TOP  3900   // the limit's step stays an int32
#define HALF        MODEM_FM_RAM_HALF
#define SAMPLES     (2 * HALF)
#define HALF_MS     (HALF * 1000 / RATE_HZ)
#define TICK_AFTER  30 // us the ticks come after the baseband's own samples, or a tick sees the new half now late, now not

volatile int16_t ssb_tx_env_delay = -25;
volatile uint16_t ssb_tx_bias = 1900;
volatile uint16_t ssb_tx_bias_rest = 1000; // pa_follow(): the pauses' bias
volatile int16_t ssb_tx_gain_delay = -37;
volatile uint16_t ssb_tx_gain_phase = 1;
volatile uint16_t ssb_tx_tones = 1;
volatile uint16_t ssb_tx_tones_late = 57; // 2.25 ms
volatile uint16_t ssb_tx_tone_up = 744 * 16;
volatile uint16_t ssb_tx_tone_down = 753 * 16;
volatile uint32_t ssb_tx_step_us;
volatile uint16_t ssb_tx_line_step = 376;  // tau 1.3 ms
volatile uint16_t ssb_tx_line_gain = 2792; // 1 / 0.0917
volatile uint16_t ssb_tx_gate = 1000;
volatile uint16_t ssb_tx_freq_eq = 0;
volatile uint16_t ssb_tx_eq_gain = 5520;  // 1 / (0.7355 + 0.2645 * 0.02482)
volatile uint16_t ssb_tx_eq_fb = 8452;    // 0.2645 * (1 - 0.02482)
volatile uint16_t ssb_tx_eq_alpha = 813;  // 1 - e^(-2 pi 32 / 8000)
volatile uint16_t ssb_tx_unit_scale = 11334; // 0.7058 Hz a unit: one tone at 1000 Hz lands there (11373 put it at 1003)
volatile uint16_t ssb_tx_max_hz = 3900;
volatile uint16_t ssb_tx_mic_peak = 16384;
volatile uint16_t ssb_tx_agc_max = 2048; // 8 times (64 brought the pauses' noise up to 25 times, 2026-12-06)
volatile int32_t ssb_tx_mic_debug[8];
volatile uint32_t ssb_tx_tap_left;
volatile uint32_t ssb_tx_stats[6];

// The PA curve: the carrier's amplitude (Q15 of the top) at PA bias DAC values, COM22 at 433.5 MHz (HackRF,
// 2026-12-05): below about 900 nothing comes out, 1204 (its power 1) sits on the knee, 2400 nearly saturated. The
// zero at 0, not 900: no carrier left at the nulls, and the bias line pulled down harder there (two tones 5 dB better)
static const uint16_t PA_AMP[] = {0, 983, 3932, 10322, 15598, 21266, 25854, 29721, 32767};
static const uint16_t PA_DAC[] = {0, 1100, 1204, 1400, 1600, 1800, 2000, 2200, 2400};
#define PA_POINTS ((int)(sizeof(PA_AMP) / sizeof(PA_AMP[0])))
#define DAC_STEPS 32 // dac_of: the curve inverted at every 1024 of the amplitude
#define DAC_TOP   4095
#define GATE_OFF  0x8000 // env[]: the PA switch off for this sample (the drive is 12 bits)
#define DRIVE     0x0FFF

// The envelope by the FD6818's own gain (register 0x36: bits 5:3 and 2:0 the two stages), the PA bias fixed at
// ssb_tx_bias. The PA is a closed loop: the bias DAC asks for an output and the PA turns itself up to it within
// 0.2 - 4 ms, which undid every change of the gain. At 1900 with the low codes only it is at its end, so the output
// follows the gain at once. Measured 2026-12-31 at 433.5 MHz (HackRF), with speech sent, as single tones put the small
// ones up to 4 dB too low: each code's amplitude (Q15 of 2/5's) and the
// phase it turns the carrier by (2^16 a turn), taken out of the phase sent. Codes with about one phase for an
// amplitude. In RAM (.data): tools change it over the cable before a start
#define REG_GAIN  0x36
#define GAINS     11
// The envelope's peak. With the next code (024, 31600) the PA's output fell to a quarter for 0.1 - 0.2 ms at the peaks of
// the voice: clicks, 13 - 18 of 67 peaks, none up to here. At a bias of 2000 the PA jumps to several times the output
#define GAIN_TOP  27000
// The lowest step: the chip's output stage off, 31 dB under gain 0. Without it the smallest the chip sends is 27 dB under
// the top: the carrier, and the other sideband at the envelope's nulls
#define GAIN_OFF       0x40 // above the codes' six bits
#define REG_CONTROL    0x30
#define CONTROL_OUTPUT 0x0008
#define LEVELS    128 // gain_of, turn_of: by the amplitude's top 7 bits
// By the tones a step is sent in two parts: one code for both, or two neighbours, their mean by the parts' lengths one
// more amplitude between them. SHARES such means to a pair, the first part 3 .. 7 tenths of the step: shorter ones come
// into the writing of the tones at the step's start. 61 points; twice as many gave no more (simulated 2027-01-02: 4 dB
// less at 3 - 6 kHz than the 23 points of halves only). The code 010 is left out: it turns the carrier 39 degrees off
// the next one's, and a pair with it is heard beside the channel
#define SHARES    5
#define SHARE_LEAST 3 // tenths
#define PER_PAIR  (SHARES + 1)
#define POINTS    (PER_PAIR * (GAINS - 1) + 1)
#define POINT_LEVELS 256 // point_of: by the amplitude's top 8 bits
#define PAIR_SLOPE 1300 // of 32767 in a step: from here on the pair's order goes with the voice, else the fewest changes
// The turns are fitted to speech on the air (2027-01-01), the loudest 16 degrees off the tones' ones: 2.5 dB less of the
// carrier and of the other sideband. The sizes are not: at the top the PA gives 3 dB less, and made even it costs the
// words 2.5 dB. More codes (20) were no better
static uint8_t __attribute__((section(".data.ssb_gain"))) gain_code[GAINS] = {GAIN_OFF, 0, 1, 2, 3, 4, 5, 6, 7, 015, 016};
static uint16_t __attribute__((section(".data.ssb_gain"))) gain_amp[GAINS] = {33, 2186, 2599, 3211, 6128, 10458, 12744, 15178, 19099, 22722, 28634};
static int16_t __attribute__((section(".data.ssb_gain"))) gain_turn[GAINS] = {-30715, -30790, -28204, -21479, -14915, -10761, -10720, -8984, -6438, -7573, -2842};

// The signal half a sample on, from four samples: around the band's middle (1350 Hz), where a plain interpolation
// would lose the band's top. -1/16, 9/16, 9/16, -1/16 turned by 1350 Hz times the distance (Q15)
#define MID_NEAR_RE 15902
#define MID_NEAR_IM 9320
#define MID_FAR_RE  40
#define MID_FAR_IM  -2048

// atan(2^-i), 2^32 a turn; in RAM (.data: never written, the compiler would put it in the flash), read by the
// interrupt
static int32_t __attribute__((section(".data.ssb_atan"))) atan_steps[16] = {536870912, 316933406, 167458907, 85004756, 42667331, 21354465, 10679838, 5340245,
                                 2670163,   1335087,   667544,    333772,   166886,   83443,    41722,    20861};

// The frequency by the chip's tones (trx_tx_tones()), after the BT-9000's src/modes/ssb_tx.c: the analytic signal from
// 8 kHz to the chip's own rate (FINE taps, PLACES places between two samples), each step the frequency that brings the phase where it
// should be, within 4.5 kHz of the sideband's middle, then the nearest the tones' gains can make: what is missing is in
// the next step's. The gain (envelope) follows ssb_tx_tones_late steps later, the frequency's way through the chip
#define REG_TONES   0x70
#define CLOCK_BLOCK 1 // the 1 ms timer's
// The chip takes the gains 26 MHz / 1024 = 25390.625 times a second (measured 2026-12-31: a square wave's edges). A step
// for each: at 32 kHz one of five was never sent and the phase jumped by up to 50 degrees
#define STEP_IN     512 // samples in STEP_OUT steps: 8000 / 25390.625
#define STEP_OUT    1625
#define FINE        10
#define PLACES      64
#define PER_HZ      169155 // 2^32 / 25390.625: a phase step of 1 Hz
// When the chip reads the gains is fixed from its restart on (trx_tx_tones()). Written 25 - 33 us after one of its
// steps the gains came now before, now after: 2 - 8 % of the steps missed or taken twice, the phase off by tens of
// degrees, in two of five transmissions (measured 2026-12-31 with pulses of one step). So the steps begin START_US after
// one: the two clocks part by 0.15 us a second, towards those 25 us
#define START_US    5
#define MIDDLE_HZ   1500
#define AROUND_HZ   4500
#define LATE        128 // the ring of the gains to come
// No phase to follow below this. Not higher: the codec's own noise goes out through the phase of what the chip leaks at its
// lowest gain, as loud as a linear transmitter's (57 dB under the top); at 160 the pauses were dead, which sounds wrong
#define TOO_SMALL   20
#define REST_MOST   2048 // half the widest gap between two gains
static int16_t __attribute__((section(".data.ssb_fine"))) fine[PLACES][FINE] = {
    {-104, 235, -363, 366, 32134, 835, -541, 307, -128, 26},
    {-81, 164, -189, -87, 32104, 1320, -723, 381, -153, 31},
    {-58, 95, -19, -523, 32048, 1820, -908, 456, -179, 36},
    {-36, 28, 146, -943, 31965, 2334, -1095, 532, -205, 41},
    {-15, -38, 307, -1345, 31857, 2862, -1286, 609, -231, 46},
    {6, -101, 462, -1731, 31723, 3404, -1478, 687, -258, 52},
    {25, -162, 612, -2098, 31564, 3960, -1672, 765, -285, 58},
    {43, -220, 756, -2449, 31380, 4528, -1867, 844, -313, 64},
    {61, -276, 894, -2781, 31171, 5108, -2063, 923, -340, 71},
    {78, -330, 1027, -3095, 30938, 5699, -2259, 1001, -368, 77},
    {94, -381, 1153, -3392, 30680, 6301, -2455, 1080, -396, 84},
    {108, -430, 1273, -3670, 30399, 6913, -2651, 1158, -424, 90},
    {122, -476, 1386, -3930, 30094, 7534, -2845, 1236, -451, 97},
    {135, -519, 1493, -4173, 29766, 8164, -3038, 1312, -479, 104},
    {147, -559, 1593, -4397, 29417, 8802, -3228, 1388, -506, 111},
    {158, -597, 1687, -4604, 29045, 9447, -3416, 1462, -533, 118},
    {168, -632, 1774, -4793, 28652, 10099, -3600, 1534, -559, 125},
    {177, -664, 1854, -4964, 28238, 10756, -3781, 1605, -585, 132},
    {185, -694, 1927, -5118, 27805, 11417, -3957, 1674, -610, 139},
    {192, -721, 1993, -5254, 27352, 12083, -4128, 1740, -635, 146},
    {198, -745, 2053, -5374, 26880, 12751, -4294, 1803, -658, 153},
    {203, -766, 2106, -5477, 26391, 13422, -4454, 1864, -681, 159},
    {208, -784, 2152, -5563, 25884, 14093, -4608, 1922, -702, 166},
    {211, -800, 2191, -5634, 25361, 14766, -4754, 1977, -723, 172},
    {214, -813, 2225, -5688, 24822, 15437, -4893, 2028, -742, 178},
    {216, -824, 2251, -5727, 24268, 16107, -5023, 2075, -760, 184},
    {217, -832, 2271, -5751, 23700, 16775, -5145, 2118, -776, 189},
    {218, -838, 2285, -5760, 23119, 17439, -5257, 2157, -791, 194},
    {217, -841, 2293, -5755, 22526, 18100, -5359, 2192, -804, 199},
    {216, -842, 2295, -5737, 21921, 18755, -5451, 2222, -815, 203},
    {215, -841, 2292, -5704, 21305, 19404, -5532, 2247, -825, 207},
    {213, -838, 2282, -5659, 20680, 20046, -5602, 2267, -832, 210},
    {210, -832, 2267, -5602, 20046, 20680, -5659, 2282, -838, 213},
    {207, -825, 2247, -5532, 19404, 21305, -5704, 2292, -841, 215},
    {203, -815, 2222, -5451, 18755, 21921, -5737, 2295, -842, 216},
    {199, -804, 2192, -5359, 18100, 22526, -5755, 2293, -841, 217},
    {194, -791, 2157, -5257, 17439, 23119, -5760, 2285, -838, 218},
    {189, -776, 2118, -5145, 16775, 23700, -5751, 2271, -832, 217},
    {184, -760, 2075, -5023, 16107, 24268, -5727, 2251, -824, 216},
    {178, -742, 2028, -4893, 15437, 24822, -5688, 2225, -813, 214},
    {172, -723, 1977, -4754, 14766, 25361, -5634, 2191, -800, 211},
    {166, -702, 1922, -4608, 14093, 25884, -5563, 2152, -784, 208},
    {159, -681, 1864, -4454, 13422, 26391, -5477, 2106, -766, 203},
    {153, -658, 1803, -4294, 12751, 26880, -5374, 2053, -745, 198},
    {146, -635, 1740, -4128, 12083, 27352, -5254, 1993, -721, 192},
    {139, -610, 1674, -3957, 11417, 27805, -5118, 1927, -694, 185},
    {132, -585, 1605, -3781, 10756, 28238, -4964, 1854, -664, 177},
    {125, -559, 1534, -3600, 10099, 28652, -4793, 1774, -632, 168},
    {118, -533, 1462, -3416, 9447, 29045, -4604, 1687, -597, 158},
    {111, -506, 1388, -3228, 8802, 29417, -4397, 1593, -559, 147},
    {104, -479, 1312, -3038, 8164, 29766, -4173, 1493, -519, 135},
    {97, -451, 1236, -2845, 7534, 30094, -3930, 1386, -476, 122},
    {90, -424, 1158, -2651, 6913, 30399, -3670, 1273, -430, 108},
    {84, -396, 1080, -2455, 6301, 30680, -3392, 1153, -381, 94},
    {77, -368, 1001, -2259, 5699, 30938, -3095, 1027, -330, 78},
    {71, -340, 923, -2063, 5108, 31171, -2781, 894, -276, 61},
    {64, -313, 844, -1867, 4528, 31380, -2449, 756, -220, 43},
    {58, -285, 765, -1672, 3960, 31564, -2098, 612, -162, 25},
    {52, -258, 687, -1478, 3404, 31723, -1731, 462, -101, 6},
    {46, -231, 609, -1286, 2862, 31857, -1345, 307, -38, -15},
    {41, -205, 532, -1095, 2334, 31965, -943, 146, 28, -36},
    {36, -179, 456, -908, 1820, 32048, -523, -19, 95, -58},
    {31, -153, 381, -723, 1320, 32104, -87, -189, 164, -81},
    {26, -128, 307, -541, 835, 32134, 366, -363, 235, -104}};

#define CORDIC_K_Q15 19898 // the CORDIC gain's inverse, 0.60725

// The analytic signal (band pass and Hilbert transform in one): positive frequencies only, a Kaiser (6) low pass moved
// up, times 2, Q15; the other side -66 .. -70 dB. Samples in at Q15 >> 1 (the sum of the taps' sizes, 71793 at most,
// times 16383 stays an int32). ssb_fir_re / im: 300 - 2700 Hz (1250 Hz moved to 1500 Hz), the receiver's (ssb_radio.c);
// tx_fir_re / im, the mic's: 400 - 2300 Hz (1000 Hz moved to 1350 Hz): the envelope's fastest changes slower for the
// slow PA bias (measured 2026-12-06 with vowels: the opposite sideband about 4 dB lower than with 300 - 2700)
#define FIR_TAPS   SSB_FIR_TAPS
#define MIC_BLOCK  (WAV_BUFFER_SIZE / 2) // sound_mic_part(): 80 samples, 10 ms
#define MIC_BLOCKS 4
#define MIC_DROP   3 // blocks: the mic's DC needs 30 ms
#define HP_POLE    32604 // the DC blocker, 0.995
#define AGC_TOP    29000 // the envelope the AGC holds the peaks at
#define AGC_MIN    16 // Q8
#define MIC_SKIP   1600 // samples (0.2 s): the debug from then on
#define MIC_RAIL   32000
#define BOOST_GLIDE 7 // the automatic level's gain in 16 ms
#define AHEAD      16 // samples: 2 ms

// Two vowels for "ssb wave": one period each, 125 Hz (/a/: 700, 1200, 2500 Hz) and 8000 / 46 Hz (/i/: 400, 2000,
// 2800 Hz), harmonics up to 3.4 kHz in phase (peaky as a voice), the sum's peak 20000 (crest 18 dB)
#define WAVE_A 64
#define WAVE_B 46
static int16_t __attribute__((section(".data.ssb_wave"))) wave_a[WAVE_A] = {
    10000, 4095, -777, -867, -2525, -1882, -688, -289, -410, -270, 172, 101, 631, 535, 122, -275,
    -600, -556, -501, -71, -11, 54, 45, -76, -22, -129, -44, -183, -172, -162, -171, -26,
    -94, -26, -171, -162, -172, -183, -44, -129, -22, -76, 45, 54, -11, -71, -501, -556,
    -600, -275, 122, 535, 631, 101, 172, -270, -410, -289, -688, -1882, -2525, -867, -777, 4095};
static int16_t __attribute__((section(".data.ssb_wave"))) wave_b[WAVE_B] = {
    10000, 2684, -1197, 2057, 761, -131, -1342, -1303, -419, -1341, -1506, -1151, -527, -761, -759, -246,
    -212, 50, -182, 86, 177, 44, 205, 25, 205, 44, 177, 86, -182, 50, -212, -246,
    -759, -761, -527, -1151, -1506, -1341, -419, -1303, -1342, -131, 761, 2057, -1197, 2684};
int16_t __attribute__((section(".data.ssb_fir"))) ssb_fir_re[SSB_FIR_TAPS] = {
    -3, 11, 5, 0, 49, 20, 20, 123, 33, 53, 217, 0, 64, 277, -161, 0,
    224, -542, -175, 0, -1205, -422, -390, -2167, -550, -848, -3519, 0, -1222, -6737, 6619, 20481,
    6619, -6737, -1222, 0, -3519, -848, -550, -2167, -390, -422, -1205, 0, -175, -542, 224, 0,
    -161, 277, 64, 0, 217, 53, 33, 123, 20, 20, 49, 0, 5, 11, -3};
int16_t __attribute__((section(".data.ssb_fir"))) ssb_fir_im[SSB_FIR_TAPS] = {
    -8, -11, 2, -27, -20, 20, -49, 0, 80, -53, 90, 207, -26, 277, 388, 0,
    542, 542, -73, 804, 499, -422, 940, 0, -1328, 848, -1458, -3523, 506, -6737, -15980, 0,
    15980, 6737, -506, 3523, 1458, -848, 1328, 0, -940, 422, -499, -804, 73, -542, -542, 0,
    -388, -277, 26, -207, -90, 53, -80, 0, 49, -20, 20, 27, -2, 11, 8};
static int16_t __attribute__((section(".data.ssb_fir"))) tx_fir_re[SSB_FIR_TAPS] = {
    -1, -16, -15, 0, -36, -55, 13, 0, -81, 45, 163, 0, 68, 412, 242, 0,
    489, 538, -238, 0, 582, -596, -1287, 0, -766, -3126, -1526, 0, -4789, -5388, 7188, 16385,
    7188, -5388, -4789, 0, -1526, -3126, -766, 0, -1287, -596, 582, 0, -238, 538, 489, 0,
    242, 412, 68, 0, 163, 45, -81, 0, 13, -55, -36, 0, -15, -16, -1};
static int16_t __attribute__((section(".data.ssb_fir"))) tx_fir_im[SSB_FIR_TAPS] = {
    7, 7, -12, 0, 13, -47, -66, 0, -75, -189, -46, 0, -240, -99, 262, 0,
    -97, 630, 644, 0, 738, 1440, 152, 0, 1662, 246, -2284, 0, 188, -8793, -12834, 0,
    12834, 8793, -188, 0, 2284, -246, -1662, 0, -152, -1440, -738, 0, -644, -630, 97, 0,
    -262, 99, 240, 0, 46, 189, 75, 0, 66, 47, -13, 0, 12, -7, -7};

static struct {
    volatile bool running;
    int last_half; // FM_ADDR_SW's half the CPU may write, as last seen (-1: not yet)
    int write_half;
    uint16_t write_pos;
    int play_half; // the half the baseband plays, the sample it is at
    uint16_t play_pos;
    uint32_t phase1;
    uint32_t phase2;
    uint32_t step1;
    uint32_t step2;
    bool two;
    bool lsb;
    uint32_t sent; // the phase sent so far
    uint16_t peak;
    uint16_t env_lo;
    uint16_t env_hi;
    uint16_t fm_amp;
    uint32_t pa_pin;
    bool gated;                      // the PA switch off now
    int32_t line;                    // the bias line's voltage as modelled (PA drive units, Q4)
    int32_t eq_lp;                   // the FM path's shelf as modelled (TX RAM units, Q4)
    bool mic;
    bool wave;
    uint8_t wave_a_at;
    uint8_t wave_b_at;
    bool mic_primed;                 // MIC_DROP blocks dropped, two more waited for (the jitter), then the samples
    uint8_t mic_drop;                // still to drop
    uint8_t mic_head;
    uint8_t mic_count;
    uint8_t fir_at;
    uint16_t mic_at;
    int32_t hp_in;                   // the DC blocker's last input and output
    int32_t hp_out;
    int32_t agc;                     // Q16 (Q8 used)
    uint16_t mic_seen;               // samples since the start, up to MIC_SKIP
    int16_t mic_buf[MIC_BLOCKS][MIC_BLOCK];
    int32_t ahead_x[AHEAD];          // voice_level(): the samples on their way, the gain (Q24), the lowest wanted of them (Q12)
    int32_t ahead_y[AHEAD];
    uint8_t ahead_at;
    uint8_t held;                    // samples that one still holds
    int32_t level_gain;
    int32_t level_want;
    int32_t voice;                   // voice_level(): the voice's loudness at the mic, its rest (1 / 2048)
    int32_t voice_rest;
    int32_t make;                    // voice_make(): the gain for it (Q12), the sample from which on it is too much
    int32_t make_top;
    volatile uint32_t mic_blocks;    // fetched since the start, the n-th in mic_buf[n % MIC_BLOCKS]
    uint32_t levelled;               // of them, ssb_tx_level()
    volatile int32_t boost_to;       // the automatic level's gain, Q8
    int32_t boost;                   // on its way there, Q16
    int32_t fade;                    // samples since the mic is steady, up to FADE_IN
    int32_t fir_re;                  // between mic_in() and mic_analytic()
    int16_t fir_line[2 * FIR_TAPS];  // twice: fir_line[fir_at + k] is the sample k before the last
    uint16_t env[SAMPLES];           // the PA drive of each TX RAM sample (GATE_OFF: the PA switch off)
    uint16_t dac_of[DAC_STEPS + 1];  // the PA drive at amplitude i * 1024
    bool by_gain;                    // the envelope by the gain; env[]: the code at the sample, half a sample on << 8
    bool odd;                        // the tick between two samples
    uint8_t code;                    // the gain now
    uint16_t gain_before;            // register 0x36 as found, put back at the stop
    uint16_t gain_base;              // its other bits
    int32_t past_x[4];               // the last four samples, the newest first
    int32_t past_y[4];
    bool by_tones;
    uint16_t place;                  // of STEP_OUT: how far on from a sample to the next
    uint8_t since;                   // steps since the last sample came in
    uint32_t ticks_rest;             // of a step's timer counts, 1 / STEP_OUT
    uint8_t late_at;
    uint16_t tones_word;             // the next step's 0x70
    uint32_t clock_last;             // the time of the last step's start
    int32_t step_ticks;              // a step, in the timers' counts
    uint32_t ticks_part;             // and the rest, 1 / 65536
    int32_t step_on_air;             // the phase the step on the air makes in that time, the next one
    int32_t step_next;
    int32_t middle;                  // Hz
    int32_t up_unit;                 // a tone's 1/32 at gain 0, phase a step
    int32_t down_unit;
    int32_t next_x;
    int32_t next_y;
    int32_t fine_x[FINE];            // the last samples, the newest last
    int32_t fine_y[FINE];
    uint8_t late[LATE][3];           // a step's two codes, the first one's tenths
    uint8_t gain_of[LEVELS];
    int16_t turn_of[LEVELS];
    uint8_t point_of[POINT_LEVELS];
    uint16_t point_amp[POINTS];
    int16_t point_turn[POINTS];
    uint8_t code_last;               // the code sent last, as an index
    int32_t size_last;               // the last step's amplitude, before the peak's
    volatile uint8_t pulse_code;     // for the step's second part
    volatile bool pulse_due;
    uint32_t pulse_ticks[11];        // the first part's length by its tenths, in the timer's counts
    int32_t gain_rest;               // what the last step's gain missed
    bool pa_follows;
    int32_t pa_loud;                 // pa_follow(): the voice's loudness, up to PA_VOICE the bias goes with it
    int32_t pa_now;                  // the bias, Q8
    uint16_t control_on;             // register 0x30 while sending
    uint32_t psr_open;               // the interrupts on, for the rest of a step
} s;

// cos and sin of a phase, Q15
static void RAM_CODE cordic_rotate(uint32_t phase, int32_t *cosine, int32_t *sine)
{
    int32_t z = (int32_t)phase;
    bool flip = false;

    if ((z > 0x40000000) || (z < -0x40000000)) { // to within 90 degrees: half a turn, the result negated
        z = (int32_t)(phase + 0x80000000u);
        flip = true;
    }
    int32_t x = CORDIC_K_Q15 << 14; // K * 2^29
    int32_t y = 0;
    for (int i = 0; i < 16; i++) {
        int32_t dx = y >> i;
        int32_t dy = x >> i;
        if (z >= 0) {
            x -= dx;
            y += dy;
            z -= atan_steps[i];
        } else {
            x += dx;
            y -= dy;
            z += atan_steps[i];
        }
    }
    x >>= 14;
    y >>= 14;
    *cosine = flip ? -x : x;
    *sine = flip ? -y : y;
}

// The phase of (x, y) and its magnitude times 1.6468 (the CORDIC gain); |x|, |y| below 2^29
static void RAM_CODE cordic_vector(int32_t x, int32_t y, uint32_t *phase, int32_t *magnitude)
{
    uint32_t a = 0;

    if (x < 0) { // to the right half plane
        int32_t t = x;
        if (y >= 0) {
            x = y; // -90 degrees
            y = -t;
            a = 0x40000000u;
        } else {
            x = -y; // +90 degrees
            y = t;
            a = 0xC0000000u;
        }
    }
    for (int i = 0; i < 16; i++) {
        int32_t dx = y >> i;
        int32_t dy = x >> i;
        if (y > 0) {
            x += dx;
            y -= dy;
            a += (uint32_t)atan_steps[i];
        } else {
            x -= dx;
            y += dy;
            a -= (uint32_t)atan_steps[i];
        }
    }
    *phase = a;
    *magnitude = x;
}

// A few samples more from the modem, or a step gets too long
static void RAM_CODE mic_fetch(void)
{
    if ((s.mic_count < MIC_BLOCKS) && sound_mic_part(s.mic_buf[(s.mic_head + s.mic_count) % MIC_BLOCKS])) {
        s.mic_count++;
        s.mic_blocks++;
    }
}

// The next mic sample; 0 while the capture is behind (counted)
static int32_t RAM_CODE mic_next(void)
{
    if (!s.by_tones) {
        mic_fetch();
    }
    if (!s.mic_primed) {
        if ((s.mic_drop > 0) && (s.mic_count > 0)) { // the capture's start: a bang nearly as large as the ADC goes
            s.mic_head = (uint8_t)((s.mic_head + 1) % MIC_BLOCKS);
            s.mic_count--;
            s.mic_drop--;
        }
        if ((s.mic_drop > 0) || (s.mic_count < 2)) {
            return 0;
        }
        s.mic_primed = true;
        s.mic_at = 0;
        s.hp_in = s.mic_buf[s.mic_head][0]; // the DC blocker starts on the mic's DC: no step on the air
    }
    if (s.mic_count == 0) {
        ssb_tx_stats[4]++;
        s.mic_primed = false;
        return 0;
    }
    int32_t v = s.mic_buf[s.mic_head][s.mic_at++];
    if (s.mic_at == MIC_BLOCK) {
        s.mic_at = 0;
        s.mic_head = (uint8_t)((s.mic_head + 1) % MIC_BLOCKS);
        s.mic_count--;
    }
    return v;
}

// The mic's analytic signal (Q15, the AGC's gain in), in two halves of about the same length: mic_in() the next sample
// and the real part, mic_analytic() the other and both out
static void RAM_CODE mic_in(void)
{
    int32_t in;
    if (s.wave) {
        in = wave_a[s.wave_a_at] + wave_b[s.wave_b_at];
        s.wave_a_at = (uint8_t)((s.wave_a_at + 1 == WAVE_A) ? 0 : (s.wave_a_at + 1));
        s.wave_b_at = (uint8_t)((s.wave_b_at + 1 == WAVE_B) ? 0 : (s.wave_b_at + 1));
    } else {
        in = mic_next();
    }
    int32_t hp = in - s.hp_in + ((s.hp_out * HP_POLE) >> 15);
    bool limited = (hp > 32767) || (hp < -32768);
    hp = (hp > 32767) ? 32767 : ((hp < -32768) ? -32768 : hp);
    s.hp_in = in;
    s.hp_out = hp;
    if (s.mic_seen < MIC_SKIP) {
        if (s.mic_primed) {
            s.mic_seen++;
        }
    } else {
        int32_t size = (hp < 0) ? -hp : hp;
        if (size > ssb_tx_mic_debug[0]) {
            ssb_tx_mic_debug[0] = size;
        }
        if (in < ssb_tx_mic_debug[4]) {
            ssb_tx_mic_debug[4] = in;
        }
        if (in > ssb_tx_mic_debug[5]) {
            ssb_tx_mic_debug[5] = in;
        }
        if ((in > MIC_RAIL) || (in < -MIC_RAIL)) {
            ssb_tx_mic_debug[6]++;
        }
        if (limited) {
            ssb_tx_mic_debug[7]++;
        }
    }

    s.fir_at = (uint8_t)((s.fir_at == 0) ? (FIR_TAPS - 1) : (s.fir_at - 1));
    s.fir_line[s.fir_at] = s.fir_line[s.fir_at + FIR_TAPS] = (int16_t)(hp >> 1);
    const int16_t *line = &s.fir_line[s.fir_at];
    const int16_t *taps = s.by_gain ? ssb_fir_re : tx_fir_re; // the narrow one is for the slow PA bias
    int32_t re = 0;
    for (int k = 0; k < FIR_TAPS; k++) {
        re += taps[k] * line[k];
    }
    s.fir_re = re;
}

// The voice's level as Open705's ALC has it (src/dsp/tx.c, limit()): up by the voice's
// loudness, less where a peak would pass the
// top. The samples leave 2 ms late, so the gain is down before the peak comes (in 0.5 ms); it stays down while the peak
// lasts and comes back in 0.2 s. So no word's start is cut or louder than the rest
// FADE_IN: the key's own click, for 50 ms in the mic
#define FADE_IN   1024
#define LEVEL_TOP 32000
// The voice brought to the top, as the BT-9000 has it: a quiet one lies under the gain's lowest steps else. Up to 16 times.
// The loudness falls (the gain rises) only while there is a voice, so the noise of a pause does not come up
#define VOICE_TO    16000 // at 28000 the PA's output fell out at one peak of four, at this at one of eight
#define VOICE_QUIET 1000 // 16 times
#define VOICE_FIRST 5300 // 3 times, at the first transmission; the next go on from the last
#define VOICE_LEAST 400  // the codec's own noise: 75
// The PA's bias goes with the voice's loudness (not its waves): the PA turns itself up towards what the bias asks for, so
// with the full bias in a pause it sent what the chip leaks at its lowest gain, 16 dB over a receiver's noise, as the
// BT-9000, whose drive goes down too, does not. The full bias from PA_VOICE on, about where the gain's first step is:
// between 1000 and 1500 with the gain up the words began with a spike. The loudness is taken before the 2 ms the samples
// wait and the gain's own 2.25 ms, so the bias (1.3 ms up) is there first. Down in about 0.1 s after a word
#define PA_VOICE      300 // the mic's level, before the gain: a pause is one whatever the gain
#define PA_RAMP       32 // steps
#define PA_LOUD_FALLS 7  // 2^7 samples, 16 ms
static void RAM_CODE pa_follow(void)
{
    int32_t rest = ssb_tx_bias_rest;
    int32_t span = ssb_tx_bias - rest;
    int32_t loud = (s.pa_loud < PA_VOICE) ? s.pa_loud : PA_VOICE;
    int32_t to = (rest << 8) + ((span * loud) / PA_VOICE) * 256;
    int32_t most = (span << 8) / PA_RAMP;
    s.pa_now += CLAMP(to - s.pa_now, -most, most);
    modem_pa_drive_now((uint16_t)(s.pa_now >> 8));
}

// In a step of its own: with voice_level()'s the step got too long
static void RAM_CODE voice_make(void)
{
    int32_t voice = (s.voice > VOICE_QUIET) ? s.voice : VOICE_QUIET;
    s.make = (VOICE_TO << 12) / voice;
    s.make_top = (voice * (LEVEL_TOP / 1000)) / (VOICE_TO / 1000);
}

static void RAM_CODE voice_level(int32_t *x, int32_t *y)
{
    int32_t a = (*x < 0) ? -*x : *x;
    int32_t b = (*y < 0) ? -*y : *y;
    int32_t size = (a > b) ? (a + ((3 * b) >> 3)) : (b + ((3 * a) >> 3)); // to 7 %
    if (s.fade < FADE_IN) { // the key's click isn't the voice
    } else if (size > s.voice) {
        s.voice += (size - s.voice + 7) >> 3; // in about 1 ms
        s.voice_rest = 0;
    } else if (size > VOICE_LEAST) {
        s.voice_rest += s.voice; // in 0.25 s
        s.voice -= s.voice_rest >> 11;
        s.voice_rest &= 2047;
    }
    int32_t want = (size > s.make_top) ? ((LEVEL_TOP << 12) / size) : s.make;

    if (want <= s.level_want) {
        s.level_want = want;
        s.held = AHEAD;
    } else if (s.held > 0) {
        s.held--;
    } else {
        s.level_want = want;
    }
    int32_t more = (s.level_want << 12) - s.level_gain;
    s.level_gain += (more < 0) ? ((more >> 8) * 57) : (more / 1600);
    int32_t gain = s.level_gain >> 12;
    if (s.fade < FADE_IN) {
        if (s.mic_primed || s.wave) {
            s.fade++;
        }
        gain = (gain * ((s.fade * s.fade) >> 10)) >> 10;
        size = (size * ((s.fade * s.fade) >> 10)) >> 10;
    }
    s.pa_loud -= (s.pa_loud + (1 << PA_LOUD_FALLS) - 1) >> PA_LOUD_FALLS;
    s.pa_loud = (size > s.pa_loud) ? size : s.pa_loud;
    if (s.mic_seen >= MIC_SKIP) {
        if ((gain >> 4) < ssb_tx_mic_debug[1]) {
            ssb_tx_mic_debug[1] = gain >> 4;
        }
        if ((gain >> 4) > ssb_tx_mic_debug[2]) {
            ssb_tx_mic_debug[2] = gain >> 4;
        }
    }
    a = s.ahead_x[s.ahead_at];
    b = s.ahead_y[s.ahead_at];
    s.ahead_x[s.ahead_at] = *x;
    s.ahead_y[s.ahead_at] = *y;
    s.ahead_at = (uint8_t)((s.ahead_at + 1) % AHEAD);
    // what is left over the top is cut from the envelope, not from x and y apart: that would turn the phase
    *x = CLAMP((a * gain) >> 12, -40000, 40000);
    *y = CLAMP((b * gain) >> 12, -40000, 40000);
}

static void RAM_CODE mic_analytic(int32_t *x, int32_t *y)
{
    const int16_t *line = &s.fir_line[s.fir_at];
    const int16_t *taps = s.by_gain ? ssb_fir_im : tx_fir_im;
    int32_t re = s.fir_re;
    int32_t im = 0;
    for (int k = 0; k < FIR_TAPS; k++) {
        im += taps[k] * line[k];
    }
    re >>= 14;
    im >>= 14;
    if (s.by_gain) {
        *x = re;
        *y = im;
        voice_level(x, y);
        return;
    }
    re = (re * (s.agc >> 8)) >> 8;
    im = (im * (s.agc >> 8)) >> 8;
    *x = (re > 32767) ? 32767 : ((re < -32767) ? -32767 : re);
    *y = (im > 32767) ? 32767 : ((im < -32767) ? -32767 : im);
}

// The AGC from the envelope it gave: down fast at the peaks (1/32 a sample), up slowly to its top (about 4 dB/s)
static void RAM_CODE agc_update(int32_t m)
{
    if (m > AGC_TOP) {
        s.agc -= s.agc >> 5;
        if (s.agc < (AGC_MIN << 8)) {
            s.agc = AGC_MIN << 8;
        }
        ssb_tx_mic_debug[3]++;
    } else if (s.agc < ((int32_t)ssb_tx_agc_max << 8)) {
        s.agc += s.agc >> 14;
    }
    int32_t gain = s.agc >> 8;
    if (s.mic_seen < MIC_SKIP) {
        return;
    }
    if (gain < ssb_tx_mic_debug[1]) {
        ssb_tx_mic_debug[1] = gain;
    }
    if (gain > ssb_tx_mic_debug[2]) {
        ssb_tx_mic_debug[2] = gain;
    }
}

// The analytic signal's next sample (Q15), 8 kHz; from the mic: after mic_in()
static void RAM_CODE source(int32_t *x, int32_t *y)
{
    if (s.mic) {
        mic_analytic(x, y);
    } else {
        s.phase1 += s.step1;
        cordic_rotate(s.phase1, x, y);
    }
    if (!s.mic && s.two) {
        int32_t x2;
        int32_t y2;
        s.phase2 += s.step2;
        cordic_rotate(s.phase2, &x2, &y2);
        *x = (*x + x2) >> 1;
        *y = (*y + y2) >> 1;
    }
}

// The magnitude half a sample after past[2]
static int32_t RAM_CODE magnitude_half_on(void)
{
    const int32_t *x = s.past_x;
    const int32_t *y = s.past_y;
    // past[2] and past[3] are before it (turned on), past[1] and past[0] after it (turned back)
    int32_t re = ((x[2] + x[1]) >> 1) * (MID_NEAR_RE >> 1) - ((y[2] - y[1]) >> 1) * (MID_NEAR_IM >> 1) +
                 ((x[3] + x[0]) >> 1) * (MID_FAR_RE >> 1) - ((y[3] - y[0]) >> 1) * (MID_FAR_IM >> 1);
    int32_t im = ((y[2] + y[1]) >> 1) * (MID_NEAR_RE >> 1) + ((x[2] - x[1]) >> 1) * (MID_NEAR_IM >> 1) +
                 ((y[3] + y[0]) >> 1) * (MID_FAR_RE >> 1) + ((x[3] - x[0]) >> 1) * (MID_FAR_IM >> 1);
    uint32_t phase;
    int32_t magnitude;
    cordic_vector(re, im, &phase, &magnitude);          // Q28
    int32_t m = ((magnitude >> 13) * CORDIC_K_Q15) >> 15;
    return (m > 32767) ? 32767 : m;
}

// The next sample: its TX RAM value (the frequency), its PA drive
static int16_t RAM_CODE next_sample(uint16_t *drive)
{
    int32_t x;
    int32_t y;

    if (s.fm_amp) { // the FM path test: a sine and its two references in the TX RAM, the PA drive fixed
        int32_t c;
        int32_t s1;
        int32_t s2;
        int32_t s3;
        s.phase1 += s.step1;
        s.phase2 += STEP_PER_HZ * 1000;
        s.sent += STEP_PER_HZ * 1250; // its phase (this test sends no SSB)
        cordic_rotate(s.phase1, &c, &s1);
        cordic_rotate(s.phase2, &c, &s2);
        cordic_rotate(s.sent, &c, &s3);
        *drive = s.env_hi;
        return (int16_t)((s1 * s.fm_amp + ((s2 + s3) * s.fm_amp >> 2)) >> 15);
    }
    if (s.env_hi) { // the PA test: the frequency fixed, a square wave on the PA drive
        s.phase1 += s.step1;
        *drive = (s.phase1 < 0x80000000u) ? s.env_hi : s.env_lo;
        return 0;
    }

    if (s.mic) {
        mic_in();
    }
    source(&x, &y);
    int32_t half_on = 0;
    if (s.by_gain) { // two samples later: half a sample on takes one more on each side
        for (int k = 3; k > 0; k--) {
            s.past_x[k] = s.past_x[k - 1];
            s.past_y[k] = s.past_y[k - 1];
        }
        s.past_x[0] = x;
        s.past_y[0] = y;
        half_on = magnitude_half_on();
        x = s.past_x[2];
        y = s.past_y[2];
    }
    if (s.lsb) {
        y = -y;
    }

    uint32_t phase;
    int32_t magnitude;
    cordic_vector(x << 14, y << 14, &phase, &magnitude);
    int32_t m = ((magnitude >> 14) * CORDIC_K_Q15) >> 15;
    if (m > 32767) {
        m = 32767;
    }
    if (s.mic && !s.by_gain) {
        agc_update(m);
    }

    if (s.by_gain) {
        uint32_t now = ((uint32_t)m * s.peak) >> 23;
        uint32_t next = ((uint32_t)half_on * s.peak) >> 23;
        *drive = (uint16_t)(s.gain_of[now] | (s.gain_of[next] << 8));
        if (ssb_tx_gain_phase) {
            phase -= (uint32_t)s.turn_of[now] << 16;
        }
    }

    uint32_t top = ssb_tx_max_hz;
    int32_t limit = (int32_t)(((top < MAX_HZ_TOP) ? top : MAX_HZ_TOP) * STEP_PER_HZ);
    int32_t step = (int32_t)(phase - s.sent);
    if (step > limit) {
        step = limit;
    } else if (step < -limit) {
        step = -limit;
    }
    s.sent += (uint32_t)step;
    int32_t value = ((step >> 16) * (int32_t)ssb_tx_unit_scale) >> 16;
    if (ssb_tx_freq_eq) { // the value the FM path's shelf turns into this frequency
        int32_t u = (((value << 4) - ((s.eq_lp * (int32_t)ssb_tx_eq_fb) >> 15)) * (int32_t)ssb_tx_eq_gain) >> 12;
        s.eq_lp += ((u - s.eq_lp) * (int32_t)ssb_tx_eq_alpha) >> 15;
        value = u >> 4;
    }

    if (s.by_gain) {
        return (int16_t)((value > 32767) ? 32767 : ((value < -32768) ? -32768 : value));
    }
    uint32_t amplitude = ((uint32_t)m * s.peak) >> 15;
    uint32_t i = amplitude >> 10;
    int32_t lower = s.dac_of[i];
    *drive = (uint16_t)(lower + (((s.dac_of[i + 1] - lower) * (int32_t)(amplitude & 1023)) >> 10));
    if (amplitude < ssb_tx_gate) {
        *drive |= GATE_OFF;
    }
    return (int16_t)((value > 32767) ? 32767 : ((value < -32768) ? -32768 : value));
}

// One more sample into the half the CPU may write
static void RAM_CODE write_next(void)
{
    if (s.last_half < 0) {
        return;
    }
    if (s.write_pos >= HALF) {
        ssb_tx_stats[3]++;
        return;
    }
    uint16_t drive;
    int16_t value = next_sample(&drive);
    uint32_t at = (uint32_t)(s.write_half * HALF + s.write_pos);
    modem_fm_ram_put(at, value);
    s.env[at] = drive;
    s.write_pos++;
}

// The gain of the half sample the baseband plays now; the interrupt's first thing, so it never trembles
static void RAM_CODE gain_now(void)
{
    // between two samples (odd) play_pos is on the next one already
    int at = (2 * (s.play_half * HALF + s.play_pos) - (s.odd ? 1 : 0) + ssb_tx_gain_delay) & (2 * SAMPLES - 1);
    uint16_t two = s.env[at >> 1];
    uint8_t code = (uint8_t)((at & 1) ? (two >> 8) : two);
    if (code != s.code) {
        trx_spi_write(REG_GAIN, (uint16_t)(s.gain_base | (code & 0x3F))); // no GAIN_OFF on this way
        s.code = code;
    }
}

// A tone's gain for a phase step of value (from the tone alone, at least its unit times 32), and what it makes
static int32_t RAM_CODE tone_gain(int32_t value, int32_t unit, int32_t *made)
{
    int e = 0;
    while ((e < 3) && (value >= (unit << (6 + e)))) {
        e++;
    }
    int32_t each = unit << e;
    int32_t n = (value + (each >> 1)) / each; // 32 .. 64
    n = CLAMP(n, 32, 63);
    *made = n * each;
    return (e << 5) + n - 32;
}

static void RAM_CODE gain_out(uint8_t code)
{
    if (code == GAIN_OFF) {
        trx_spi_write_quick(REG_CONTROL, (uint16_t)(s.control_on & ~CONTROL_OUTPUT));
    } else {
        trx_spi_write_quick(REG_GAIN, (uint16_t)(s.gain_base | code));
        if (s.code == GAIN_OFF) {
            trx_spi_write_quick(REG_CONTROL, s.control_on);
        }
    }
    s.code = code;
}

// The step's second gain: PULSE_BLOCK's interrupt, inside tick() or after it
static void RAM_CODE pulse(void)
{
    TIMER_CONTROL(PULSE_BLOCK) = 0;
    (void)TIMER_EOI(PULSE_BLOCK);
    if (s.pulse_due) {
        s.pulse_due = false;
        gain_out(s.pulse_code);
    }
}

// The point's codes into the ring. A pair goes up or down as the voice does, or begins with the code sent last
static void RAM_CODE point_late(uint8_t point, int32_t size)
{
    int32_t more = size - s.size_last;
    uint8_t low = (uint8_t)(point / PER_PAIR);
    uint8_t share = (uint8_t)(point % PER_PAIR); // of the high code, 0: the low one alone
    bool up = (more > PAIR_SLOPE) || ((more >= -PAIR_SLOPE) && (s.code_last <= low));
    uint8_t high = (uint8_t)(low + ((share != 0) ? 1 : 0));
    uint8_t tenths = (uint8_t)(share + SHARE_LEAST - 1);
    uint8_t *parts = s.late[s.late_at];

    parts[0] = gain_code[up ? low : high];
    parts[1] = gain_code[up ? high : low];
    parts[2] = (uint8_t)(up ? (10 - tenths) : tenths);
    s.code_last = up ? high : low;
    s.size_last = size;
}

// One of the chip's steps: the gains made ready the last time out first, so they never tremble, then the next ones
static void RAM_CODE step_tones(void)
{
    const uint8_t *parts = s.late[(s.late_at - ssb_tx_tones_late) & (LATE - 1)];
    uint8_t code = parts[0];
    uint8_t second = parts[1];
    // Other interrupts make this one late now and then: how long the last step really was, its phase put right. The
    // 1 ms timer as the clock (it counts down)
    uint32_t now = TIMER_CURRENT(CLOCK_BLOCK);
    int32_t took = (int32_t)(s.clock_last - now);
    TIMER_CONTROL(PULSE_BLOCK) = 0;
    if (s.pulse_due) { // other interrupts kept it waiting up to here
        s.pulse_due = false;
        ssb_tx_stats[5]++;
    }
    if (second != code) { // counted from the first gain's writing
        s.pulse_code = second;
        s.pulse_due = true;
        TIMER_LOADCOUNT(PULSE_BLOCK) = s.pulse_ticks[parts[2]];
        TIMER_CONTROL(PULSE_BLOCK) = 0x03;
    }
    if (code != s.code) {
        gain_out(code);
    }
    trx_spi_write_quick(REG_TONES, s.tones_word);
    if (took < 0) {
        took += (int32_t)TIMER_LOADCOUNT(CLOCK_BLOCK) + 1;
    }
    s.clock_last = now;
    if (took > (s.step_ticks + (s.step_ticks >> 1))) { // the chip took the last one again
        s.sent += (uint32_t)(s.step_on_air * ((took + (s.step_ticks >> 1)) / s.step_ticks - 1));
        ssb_tx_stats[3]++;
    }
    s.ticks_rest += s.ticks_part; // the timer's next length: a step isn't a whole number of its counts
    uint32_t more = s.ticks_rest >> 16;
    s.ticks_rest &= 0xFFFF;
    TIMER_LOADCOUNT(TIMER_BLOCK) = (uint32_t)s.step_ticks + more - 1;
    s.step_on_air = s.step_next;
    irq_restore(s.psr_open); // pulse() may come from here on
    if (s.pa_follows) {
        pa_follow();
    }

    if (s.since == 0) {
        for (int i = 0; i < (FINE - 1); i++) {
            s.fine_x[i] = s.fine_x[i + 1];
            s.fine_y[i] = s.fine_y[i + 1];
        }
        s.fine_x[FINE - 1] = s.next_x;
        s.fine_y[FINE - 1] = s.next_y;
        if (s.mic) {
            mic_fetch();
            voice_make();
        }
    } else if ((s.since == 1) && s.mic) { // the next sample over the steps between, or one step gets too long
        mic_in();
    } else if (s.since == 2) {
        source(&s.next_x, &s.next_y);
    }
    int32_t re = 0;
    int32_t im = 0;
    const int16_t *taps = fine[((uint32_t)s.place * PLACES) / STEP_OUT];
    for (int i = 0; i < FINE; i++) {
        re += (s.fine_x[i] * taps[i]) >> 2;
        im += (s.fine_y[i] * taps[i]) >> 2;
    }
    s.since++;
    s.place += STEP_IN;
    if (s.place >= STEP_OUT) {
        s.place -= STEP_OUT;
        s.since = 0;
    }
    if (s.lsb) {
        im = -im;
    }
    uint32_t phase;
    int32_t magnitude;
    cordic_vector(re, im, &phase, &magnitude); // Q28
    int32_t m = ((magnitude >> 13) * CORDIC_K_Q15) >> 15;
    m = (m > 32767) ? 32767 : m;
    // The gain's points are coarse: what one misses goes into the next step
    int32_t amplitude = (int32_t)(((uint32_t)m * s.peak) >> 15) + s.gain_rest;
    uint32_t level = (uint32_t)CLAMP(amplitude >> 7, 0, POINT_LEVELS - 1);
    uint8_t point = s.point_of[level];
    s.gain_rest = CLAMP(amplitude - s.point_amp[point], -REST_MOST, REST_MOST);
    s.late_at = (uint8_t)((s.late_at + 1) & (LATE - 1));
    point_late(point, m);
    if (ssb_tx_gain_phase) {
        phase -= (uint32_t)s.point_turn[point] << 16;
    }

    int32_t want = (m < TOO_SMALL) ? 0 : (int32_t)(phase - s.sent);
    int32_t least = (s.middle - AROUND_HZ) * PER_HZ;
    int32_t most = (s.middle + AROUND_HZ) * PER_HZ;
    want = CLAMP(want, least, most);
    int32_t made;
    int32_t rest_up = s.up_unit << 5;
    int32_t rest_down = s.down_unit << 5;
    if (want > (rest_up - rest_down)) {
        s.tones_word = (uint16_t)(0x8080 | (tone_gain(want + rest_down, s.up_unit, &made) << 8));
        s.step_next = made - rest_down;
    } else {
        s.tones_word = (uint16_t)(0x8080 | tone_gain(rest_up - want, s.down_unit, &made));
        s.step_next = rest_up - made;
    }
    s.sent += (uint32_t)s.step_next;
}

static void RAM_CODE tick(void)
{
    (void)TIMER_EOI(TIMER_BLOCK);
    if (!s.running) {
        return;
    }
    if (s.by_tones) {
        PIC_MASK |= BITSET(IRQ_TIMER4); // the others may interrupt the step once its gain is out, not the next step
        uint32_t psr;
        __asm__ volatile("mfcr %0, psr" : "=r"(psr));
        s.psr_open = psr | PSR_IE;
        step_tones();
        (void)irq_save();
        PIC_MASK &= ~BITSET(IRQ_TIMER4);
        ssb_tx_stats[0]++;
        uint32_t took = TIMER_LOADCOUNT(TIMER_BLOCK) - TIMER_CURRENT(TIMER_BLOCK); // since the timer's end, the way in too
        if (took > ssb_tx_step_us) {
            ssb_tx_step_us = took;
        }
        ssb_tx_stats[1] += took;
        if (TIMER_INTSTAT(TIMER_BLOCK) & 1) { // the next is due already
            ssb_tx_stats[2]++;
        }
        return;
    }
    if (s.by_gain) {
        gain_now();
        s.odd = !s.odd;
        if (!s.odd) {
            return;
        }
    }
    ssb_tx_stats[0]++;

    int half = modem_fm_ram_cpu_half();
    if ((half >= 0) && (half != s.last_half)) { // the baseband starts on the other half
        if (s.last_half >= 0) {
            ssb_tx_stats[1]++;
            if (s.write_pos < HALF) {
                ssb_tx_stats[2]++;
            }
        }
        s.last_half = half;
        s.write_half = half;
        s.write_pos = 0;
        s.play_half = half ^ 1;
        s.play_pos = 0;
    }

    if (s.by_gain) {
        if (s.play_pos < HALF) { // up to the other half's first, until FM_ADDR_SW says so
            s.play_pos++;
        }
        write_next();
        return;
    }
    int at_env = (s.play_half * HALF + s.play_pos + ssb_tx_env_delay) & (SAMPLES - 1);
    int32_t pa = s.env[at_env] & DRIVE;
    int32_t step = ssb_tx_line_step;
    if (step) { // the drive that takes the modelled line to the envelope now, as far as the DAC goes
        int32_t target = pa << 4;
        pa = (s.line + (((target - s.line) * (int32_t)ssb_tx_line_gain) >> 8)) >> 4;
        pa = (pa < 0) ? 0 : ((pa > DAC_TOP) ? DAC_TOP : pa);
        s.line += (((pa << 4) - s.line) * step) >> 12;
    }
    modem_pa_drive_now((uint16_t)pa);
    bool off = (s.env[at_env] & GATE_OFF) != 0;
    if (ssb_tx_tap_left) {
        ssb_radio_tap_in[SSB_TX_TAP - ssb_tx_tap_left] = (int16_t)(pa | (off ? 0x8000 : 0));
        ssb_tx_tap_left--;
    }
    if (off != s.gated) {
        gpio_output(s.pa_pin, !off);
        s.gated = off;
    }
    if (s.play_pos < (HALF - 1)) {
        s.play_pos++;
    }

    write_next();
}

// The PA curve inverted: the drive at every 1024 of the amplitude
static void make_dac_of(void)
{
    for (int i = 0; i <= DAC_STEPS; i++) {
        uint32_t a = (i == DAC_STEPS) ? 32767u : (uint32_t)i * 1024u;
        int k = 0;
        while ((k < (PA_POINTS - 2)) && (a > PA_AMP[k + 1])) {
            k++;
        }
        s.dac_of[i] = (uint16_t)(PA_DAC[k] + ((uint32_t)(PA_DAC[k + 1] - PA_DAC[k]) * (a - PA_AMP[k])) /
                                                 (uint32_t)(PA_AMP[k + 1] - PA_AMP[k]));
    }
}

// The gain table by the amplitude: the nearest code, what it makes and the phase it turns
static void make_gain_of(void)
{
    for (int i = 0; i < LEVELS; i++) {
        int32_t a = i * 256 + 128;
        int k = 0;
        while ((k < (GAINS - 2)) && (a > gain_amp[k + 1])) {
            k++;
        }
        int32_t from = gain_amp[k];
        int32_t span = gain_amp[k + 1] - from;
        int32_t part = CLAMP(a - from, 0, span);
        k += (2 * part > span) ? 1 : 0;
        s.gain_of[i] = gain_code[k];
        s.turn_of[i] = gain_turn[k];
    }
}

// The points: the codes and the means of neighbours, as vectors (the two turn the carrier differently)
static void make_points(void)
{
    for (int i = 0; i < POINTS; i++) {
        int low = i / PER_PAIR;
        int share = i % PER_PAIR;
        int32_t tenths[2] = {10, 0};
        if (share == 0) {
            s.point_amp[i] = gain_amp[low];
            s.point_turn[i] = gain_turn[low];
            continue;
        }
        tenths[1] = share + SHARE_LEAST - 1;
        tenths[0] = 10 - tenths[1];
        int32_t re = 0;
        int32_t im = 0;
        for (int part = 0; part < 2; part++) {
            int32_t cosine;
            int32_t sine;
            cordic_rotate((uint32_t)gain_turn[low + part] << 16, &cosine, &sine);
            re += (((gain_amp[low + part] * cosine) >> 2) / 10) * tenths[part]; // Q28
            im += (((gain_amp[low + part] * sine) >> 2) / 10) * tenths[part];
        }
        uint32_t phase;
        int32_t magnitude;
        cordic_vector(re, im, &phase, &magnitude);
        s.point_amp[i] = (uint16_t)(((magnitude >> 13) * CORDIC_K_Q15) >> 15);
        s.point_turn[i] = (int16_t)(phase >> 16);
    }
    for (int i = 0; i < POINT_LEVELS; i++) {
        int32_t a = i * 128 + 64;
        int best = 0;
        int32_t least = a;
        for (int k = 0; k < POINTS; k++) {
            int32_t off = a - s.point_amp[k];
            off = (off < 0) ? -off : off;
            if (off < least) {
                least = off;
                best = k;
            }
        }
        s.point_of[i] = (uint8_t)best;
    }
}

// Waits until the baseband has just turned to its other half (every 32 ms), to a few us, and leaves the interrupts off
// (returned: irq_restore()'s): one now would delay the timer's start
static uint32_t wait_half(void)
{
    int from = modem_fm_ram_cpu_half();
    int ms = 0;
    while (modem_fm_ram_cpu_half() == from) { // roughly
        if (++ms > 2 * HALF_MS) {
            return irq_save(); // it doesn't run
        }
        delay_ms(1);
    }
    from = modem_fm_ram_cpu_half();
    delay_ms(HALF_MS - 3);
    uint32_t psr = irq_save(); // the last ms or two to the point
    for (uint32_t i = 0; (i < 100000) && (modem_fm_ram_cpu_half() == from); i++) {
    }
    delay_us(TICK_AFTER);
    return psr;
}

// Waits until START_US after one of the chip's steps (512 / 13 us each) and leaves the interrupts off, as wait_half()
static uint32_t wait_chip_step(void)
{
    uint32_t psr = irq_save();
    uint32_t from = trx_tx_tones_from() + START_US;

    for (int i = 0; (i < 2000) && ((((systime_get_us() - from) * 13) & 511) >= 13); i++) {
    }
    return psr;
}

bool ssb_tx_by_tones(const ssb_tx_test_t *test)
{
    return (ssb_tx_tones != 0) && (ssb_tx_bias != 0) && (test->env_hi == 0);
}

bool ssb_tx_start(const ssb_tx_test_t *test)
{
    if (s.running) {
        return false;
    }
    s.step1 = (uint32_t)test->tone1_hz * STEP_PER_HZ;
    s.step2 = (uint32_t)test->tone2_hz * STEP_PER_HZ;
    s.two = (test->tone2_hz != 0);
    s.lsb = test->lsb;
    s.peak = test->peak;
    s.env_lo = test->env_lo;
    s.env_hi = test->env_hi;
    s.fm_amp = test->fm_amp;
    s.pa_pin = test->pa_pin;
    s.gated = false;
    s.by_gain = (ssb_tx_bias != 0) && (test->env_hi == 0); // the PA and FM path tests set the bias themselves
    if (s.by_gain && test->mic && !test->wave) {
        s.peak = GAIN_TOP;
    }
    s.mic = test->mic;
    s.wave = test->wave;
    s.wave_a_at = 0;
    s.wave_b_at = 0;
    s.mic_primed = false;
    s.mic_drop = MIC_DROP;
    s.mic_head = 0;
    s.mic_count = 0;
    sound_mic_by_parts(true);
    s.mic_at = 0;
    s.fir_at = 0;
    s.hp_in = 0;
    s.hp_out = 0;
    for (int i = 0; i < AHEAD; i++) {
        s.ahead_x[i] = 0;
        s.ahead_y[i] = 0;
    }
    s.ahead_at = 0;
    s.held = 0;
    if (s.voice == 0) {
        s.voice = VOICE_FIRST;
    }
    s.voice_rest = 0;
    voice_make();
    s.level_want = s.make;
    s.level_gain = s.level_want << 12;
    s.gain_rest = 0;
    s.fade = 0;
    s.mic_blocks = 0;
    s.levelled = MIC_DROP;
    if (s.boost_to == 0) { // the automatic level goes on from the last transmission
        s.boost_to = 256;
    }
    s.boost = s.boost_to << 8;
    mic_level_start();
    if ((s.agc == 0) || s.by_gain) { // the AGC goes on from the last transmission; the first starts at 16 times
        s.agc = 4096 << 8;
    }
    s.mic_seen = 0;
    for (int i = 0; i < 8; i++) {
        ssb_tx_mic_debug[i] = 0;
    }
    ssb_tx_mic_debug[1] = 0x7FFFFFFF;
    ssb_tx_mic_debug[4] = 0x7FFFFFFF;
    ssb_tx_mic_debug[5] = -0x7FFFFFFF;
    for (int i = 0; i < 2 * FIR_TAPS; i++) {
        s.fir_line[i] = 0;
    }
    s.phase1 = 0;
    s.phase2 = 0;
    s.sent = 0;
    s.last_half = -1;
    s.play_half = 0;
    s.play_pos = 0;
    make_dac_of();
    for (int i = 0; i < SAMPLES; i++) {
        s.env[i] = s.dac_of[0];
    }
    s.line = s.dac_of[0] << 4;
    s.eq_lp = 0;
    for (int i = 0; i < 6; i++) {
        ssb_tx_stats[i] = 0;
    }

    if (s.by_gain) {
        make_gain_of();
        make_points();
        for (int i = 0; i < SAMPLES; i++) {
            s.env[i] = (uint16_t)(gain_code[0] | (gain_code[0] << 8));
        }
        for (int i = 0; i < 4; i++) {
            s.past_x[i] = 0;
            s.past_y[i] = 0;
        }
        s.odd = false;
        s.by_tones = ssb_tx_by_tones(test);
        s.place = 0;
        s.since = 0;
        s.ticks_rest = 0;
        s.next_x = 0;
        s.next_y = 0;
        s.late_at = 0;
        s.tones_word = 0x8080;
        s.middle = s.lsb ? -MIDDLE_HZ : MIDDLE_HZ;
        s.up_unit = ((int32_t)ssb_tx_tone_up * PER_HZ) >> 9;
        s.down_unit = ((int32_t)ssb_tx_tone_down * PER_HZ) >> 9;
        for (int i = 0; i < FINE; i++) {
            s.fine_x[i] = 0;
            s.fine_y[i] = 0;
        }
        for (int i = 0; i < LATE; i++) {
            s.late[i][0] = gain_code[0];
            s.late[i][1] = gain_code[0];
            s.late[i][2] = 5;
        }
        ssb_tx_step_us = 0;
        s.step_ticks = (int32_t)(((uint64_t)clock_apb_hz * 8) / 203125);
        s.ticks_part = (uint32_t)((((uint64_t)clock_apb_hz * 8) % 203125) * 65536 / 203125);
        for (int i = 0; i <= 10; i++) {
            s.pulse_ticks[i] = (uint32_t)(s.step_ticks * i) / 10;
        }
        s.pulse_due = false;
        s.code_last = 0;
        s.size_last = 0;
        s.step_on_air = 0;
        s.step_next = 0;
        s.clock_last = TIMER_CURRENT(CLOCK_BLOCK);
        s.gain_before = trx_spi_read(REG_GAIN);
        s.gain_base = s.gain_before & 0xFFC0;
        s.control_on = trx_spi_read(REG_CONTROL);
        s.code = gain_code[1];
        trx_spi_write(REG_GAIN, (uint16_t)(s.gain_base | s.code));
        s.pa_follows = s.by_tones && s.mic && (ssb_tx_bias_rest < ssb_tx_bias) && trx_locked();
        s.pa_loud = 0;
        s.pa_now = ssb_tx_bias_rest << 8;
        modem_pa_drive(s.pa_follows ? ssb_tx_bias_rest : ssb_tx_bias);
    }

    gpio_output(s.pa_pin, true); // off until here on an SSB channel: at the full gain it clicked

    TIMER_CONTROL(PULSE_BLOCK) = 0;
    (void)TIMER_EOI(PULSE_BLOCK);
    irq_register(IRQ_PULSE, pulse);
    irq_register(IRQ_TIMER4, tick);
    TIMER_CONTROL(TIMER_BLOCK) = 0x02; // reload mode
    TIMER_LOADCOUNT(TIMER_BLOCK) = (s.by_tones ? (uint32_t)s.step_ticks : (clock_apb_hz / (s.by_gain ? (2 * TIMER_HZ) : TIMER_HZ))) - 1; // the timer counts LOADCOUNT + 1
    uint32_t psr = s.by_tones ? wait_chip_step() : wait_half(); // the tones don't need the baseband
    s.running = true;
    TIMER_CONTROL(TIMER_BLOCK) |= 0x01;
    irq_restore(psr);
    return true;
}

void ssb_tx_stop(void)
{
    TIMER_CONTROL(TIMER_BLOCK) = 0;
    TIMER_CONTROL(PULSE_BLOCK) = 0;
    s.pulse_due = false;
    s.running = false;
    sound_mic_by_parts(false);
    modem_pa_drive(0);
    if (s.by_gain) { // the chip keeps it: FM and the digital modes need it as it was. The PA off first, or a click
        gpio_output(s.pa_pin, false);
        delay_ms(1);
        trx_spi_write(REG_GAIN, s.gain_before);
        trx_spi_write(REG_CONTROL, s.control_on);
        s.by_gain = false;
        s.by_tones = false;
    }
    if (s.gated) {
        gpio_output(s.pa_pin, true);
        s.gated = false;
    }
}

bool ssb_tx_running(void)
{
    return s.running;
}

void ssb_tx_level(uint8_t setting)
{
    if (!s.running || !s.mic || s.wave) {
        return;
    }
    uint32_t now = s.mic_blocks;
    if ((now > s.levelled) && ((now - s.levelled) >= MIC_BLOCKS)) { // late: the oldest is being written over
        s.levelled = now - (MIC_BLOCKS - 1);
    }
    while (s.levelled < now) {
        s.boost_to = mic_level_follow(s.mic_buf[s.levelled % MIC_BLOCKS], setting);
        s.levelled++;
    }
}
