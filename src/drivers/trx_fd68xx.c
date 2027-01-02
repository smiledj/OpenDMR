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
 * OpenDMR, driver: what the FD68xx transceiver chips have in common (trx_fd68xx.h). After OpenDM32
 * hardware/AT1846S.c (DCS, CTCSS) and hardware/radioHardwareInterface.c, DM32 branches.
 */

#include "FreeRTOS.h"
#include "task.h"
#include "hw.h"
#include "hal.h"
#include "codeplug.h"
#include "tones.h"
#include "util.h"
#include "trx_fd68xx.h"
#include "systime.h"

#define REG_VOLUME    0x48
#define REG_BANDWIDTH 0x43
#define REG_TONE      0x07
#define REG_DCS       0x08
#define REG_CSS_MODE  0x51
#define REG_SIGNAL    0x67
#define REG_NOISE     0x65

#define CONTROL_TONE 0xC3FA // transmitting a tone: the mic ADC off (bit 2), the AF DAC on (bit 9), as the stock firmware
#define REG_TONES    0x70   // bit 15 Tone1 on, 14:8 its gain; bit 7 Tone2 on, 6:0 its gain
#define REG_TONE1_HZ 0x71   // Hz x 10.32444
#define REG_TONE2_HZ 0x72
#define TONE1_ON     0x8000
#define TONE2_ON     0x0080
#define TONE_SCALE   103244 // x 10000
#define BANDWIDTH_25 0x3028
#define BANDWIDTH_12 0x4008
// The digital modes (12.5 kHz; with the FM value the DMR repeater downlink wasn't decoded). Bits 14:12 the RF filter,
// 11:9 the one the chip changes to by itself on a weak signal: 0, the narrowest (1.7 kHz), as the stock firmware's DMR
// has it, cuts into +-1.8 .. 2.7 kHz deviation. With 3 (3 kHz) the bits wrong at about -121 dBm: YSF 8.1 to 0.8 %, M17
// 3.2 to 0.4, P25 1.7 to 0.8, DMR 1.7 to 0.7; as good beside a 34 dB stronger signal 12.5 kHz away. The narrow modes
// (D-STAR, NXDN48) are better with 0: 1.2 % against 1.8, 3.0 against 3.5 (2026-12-26)
#define BANDWIDTH_DIGITAL        0x4648
#define BANDWIDTH_DIGITAL_NARROW 0x4048
// Transmitting by the tones: bits 8:6 the transmit audio's second low pass. 0 is 3 kHz (-6 dB at 3.6), which bent the
// phase of a voice wherever its frequency jumps; 7: flat to 4.2 kHz, -6 dB at 5.5 (HackRF, 2026-12-31)
#define BANDWIDTH_TONES 0x31E8
// SSB received with the oscillator 10 kHz beside the carrier (ssb_radio.c): every filter at its widest, -3 dB at 7.6 kHz,
// -6 at 9.9, the signal over the noise the same all the way (HackRF, 2027-01-02)
#define BANDWIDTH_SSB_WIDE 0x7FE8
#define BANDWIDTH_SSB 0x3658 // 6.25 kHz mode, RF filter 3 kHz (BK4819_FILTER_BW_NARROWER of the UV-K5 firmware)
// AM: the channel's bandwidth as FM, but the RF filter fixed (bits 11:9 as 14:12), 3.75 kHz or, in the 25 kHz mode,
// about 6. The radio's own firmware has 0x0048, 1.7 kHz: a voice's 2.7 kHz came 6 dB down, 3.1 kHz 11, and a station 5
// kHz off (the offset carriers of 25 kHz channels) not at all (#795, HackRF 2026-12-27). EN 300 676 asks for 300 Hz -
// 3.4 kHz within +2 / -4 dB on a 25 kHz channel, 350 Hz - 2.5 kHz on an 8.33 kHz one
#define BANDWIDTH_AM_12 0x4808
#define BANDWIDTH_AM_25 0x3628

// AM as the radio's own firmware receives the air band (RadioFoundry's hardware-dm32.md 8.7 read it): the AF output AM,
// 0x4A 0x5450 and the gain of AGC index 3 (0x13) set from the signal (fd68xx_am_gain_step()) rather than the chip's AGC
// alone, but the filter ours (BANDWIDTH_AM_12); nothing else of the FM set-up changed. The UV-K5 "AM fix" registers we
// had (0x2B without the 300 Hz / 3 kHz filters and DC cancellation, 0x2F, 0x31, the AGC table and thresholds) are not
// written: with them a strong FM broadcast station was heard on air band channels (#371), not with the radio's firmware
#define REG_AGC_3     0x13
#define REG_AGC       0x7E
#define AGC_FIXED_3(agc) ((uint16_t)(((agc) & 0x0FFFu) | 0xB000u)) // bit 15 fixed, 14:12 the index: 3
#define REG_AM_4A     0x4A
#define AM_4A         0x5450
// The RSSI register (0x67, 0.5 dB a count) the gain holds a signal at, mostly 1 - 4 dB under it. The AM audio clips
// from about 135 on: 80 % modulation 2 - 5 % distortion below, 15 % at 137, 22 % at 141 (#795, HackRF 2026-12-27).
// The radio's own firmware has 142
#define AM_TARGET     130
#define AM_HOLD_TICKS 12     // about 300 ms (25 ms ticks) after a cut or near the target before the gain goes up
// The DAC gain (0x48 bits 3:0) over the factory level in AM: +2.9 dB for the 2 up to 15 from the default 13. The other
// gains of 0x48 (bits 11:4) do nothing in AM (the FD6818, HackRF 2026-12-29). With it and the gain nearer to AM_TARGET
// AM is within some 2 dB of a target of 142, without that one's clipping (#795)
#define AM_VOLUME_UP  2
#define VOLUME_MAX    15

// The gains of index 3 for AM, least first, each stage going down in turn (the PGA first, then the mixer, the
// LNA, the LNA short; but the mixer's first 3 dB also between the PGA's 6 dB steps): the BK4819 manual's dB (REG_10:
// LNA short 9:8, LNA 7:5, mixer 4:3, PGA 2:0), 0 to -84 dB
static const struct {
    uint16_t word;
    uint8_t db; // taken off
} am_gains[] = {
    {0x0000, 84}, {0x0100, 81}, {0x0200, 76}, {0x0300, 65}, {0x0320, 60}, {0x0340, 55}, {0x0360, 50}, {0x0380, 47},
    {0x03A0, 45}, {0x03C0, 43}, {0x03E0, 41}, {0x03E8, 39}, {0x03F0, 36}, {0x03F8, 33}, {0x03F1, 30}, {0x03F9, 27},
    {0x03F2, 24}, {0x03FA, 21}, {0x03F3, 18}, {0x03FB, 15}, {0x03F4, 12}, {0x03FC, 9},  {0x03FD, 6},  {0x03FE, 3},
    {0x03FF, 0},
};
#define AM_GAINS ((int)(sizeof(am_gains) / sizeof(am_gains[0])))

static bool am_on;
static uint8_t volume; // the factory level (fd68xx_set_volume())
static bool am_data; // fd68xx_am_wide()
static trx_bandwidth_t bandwidth_set = TRX_BANDWIDTH_12_5; // the channel's
static uint16_t am_4a_before;
static uint16_t am_agc_before;
static struct {
    int8_t at;        // am_gains[at] in index 3
    uint16_t before;  // the last RSSI reading (0: none since the tune)
    uint8_t hold;
} am_gain;

// The demodulator (BK4819: 0x47 bits 11:8 the AF output), as RADIO_SetModulation() of the UV-K5 firmware (egzumer):
// FM 1, AM 7, USB 5 ("baseband 2") with the IF at 0, the chip then a product detector. LSB is the same setting: with
// the IF at 0 both sidebands come through, the tuning picks one (fagci's firmware does the same). The AFC: on in the
// digital modes only (fd68xx_afc_digital()), off in FM, AM and SSB (fd68xx_set_demod()).
#define AF_FM     0x1
#define AF_AM     0x7
#define AF_SSB    0x5
#define REG_IF    0x3D
#define REG_AFC   0x73
#define AFC_OFF   0x0010
#define AFC_RANGE 0x3800 // bits 13:11: 000 2.2 kHz .. 111 188 Hz (FD6818 manual "AFC 设置")
#define AFC_550   0x2000 // 100

#define CTCSS_SCALE 20649 // register = Hz * 20.64888 (the DCS bit rate 134.4 Hz is 0x0AD7)
#define DCS_TONE    0x0AD7
#define DCS_TX_GAIN 0x3D
#define DCS_CODES   104

#define ID_RESET      0x8000 // REG_ID: the reset, then 0
#define FLAGS_LOCKED  0x0200 // REG_FLAGS bit 9: the synthesizer locked

static bool id_read;           // fd68xx_read_id() reset the chip and read its ID
static uint16_t chip_id;
static uint16_t af_on = AF_MUTED | (AF_FM << 8); // 0x6142: the receive audio out
static uint16_t if_default;    // 0x3D and 0x2F as the chip starts (fd68xx_note_defaults()), for FM
static uint16_t reg_2f_default;

// The 104 standard DCS codes (9 bits) with their Golay parity (11 bits), 20 bits packed in 3 bytes, by code
static const uint8_t dcs_packed[DCS_CODES * 3] = {
    0x63, 0x87, 0x09, 0xB7, 0x86, 0x0A, 0x5D, 0x06, 0x0B, 0x1F, 0x85, 0x0C, 0xF5, 0x05, 0x0D, 0xBE, 0x00, 0x0F,
    0xB6, 0x85, 0x11, 0xFD, 0x80, 0x13, 0xCA, 0x87, 0x14, 0x55, 0x83, 0x15, 0xF4, 0x06, 0x16, 0xD1, 0x85, 0x1A,
    0x79, 0x86, 0x1C, 0x93, 0x06, 0x1D, 0xE6, 0x82, 0x1D, 0x47, 0x07, 0x1E, 0x5E, 0x03, 0x26, 0x2B, 0x87, 0x26,
    0xC1, 0x07, 0x27, 0xDA, 0x05, 0x29, 0x7B, 0x80, 0x2A, 0xD3, 0x83, 0x2C, 0x39, 0x03, 0x2D, 0xED, 0x02, 0x2E,
    0x7A, 0x83, 0x31, 0xAE, 0x82, 0x32, 0xEC, 0x01, 0x35, 0x4D, 0x84, 0x36, 0xA7, 0x04, 0x37, 0xBC, 0x06, 0x39,
    0x1D, 0x83, 0x3A, 0x5F, 0x00, 0x3D, 0x8B, 0x01, 0x3E, 0xE9, 0x86, 0x42, 0xAB, 0x05, 0x45, 0x8E, 0x86, 0x49,
    0x5A, 0x87, 0x4A, 0xB0, 0x07, 0x4B, 0x5B, 0x84, 0x51, 0xFA, 0x01, 0x52, 0x8F, 0x85, 0x52, 0x65, 0x05, 0x53,
    0x27, 0x86, 0x54, 0xCD, 0x06, 0x55, 0x6C, 0x83, 0x56, 0x77, 0x81, 0x58, 0xE8, 0x85, 0x59, 0x3C, 0x84, 0x5A,
    0xD6, 0x04, 0x5B, 0x94, 0x87, 0x5C, 0xAA, 0x06, 0x5E, 0xCF, 0x00, 0x63, 0x8D, 0x83, 0x64, 0xC6, 0x86, 0x66,
    0x96, 0x81, 0x6A, 0x3E, 0x82, 0x6C, 0xD4, 0x02, 0x6D, 0x97, 0x82, 0x71, 0xA9, 0x03, 0x73, 0xEB, 0x80, 0x74,
    0x4A, 0x05, 0x77, 0x85, 0x06, 0x7A, 0xF0, 0x82, 0x7A, 0x58, 0x81, 0x7C, 0x76, 0x87, 0x84, 0x9C, 0x07, 0x85,
    0xE9, 0x83, 0x85, 0xB9, 0x84, 0x89, 0xC5, 0x86, 0x8C, 0x2F, 0x06, 0x8D, 0xB8, 0x87, 0x92, 0x52, 0x07, 0x93,
    0xFA, 0x04, 0x95, 0x2E, 0x05, 0x96, 0x5B, 0x81, 0x96, 0xAA, 0x03, 0x99, 0x7E, 0x02, 0x9A, 0x0B, 0x86, 0x9A,
    0xE1, 0x06, 0x9B, 0xC6, 0x83, 0xA1, 0xF8, 0x02, 0xA3, 0x1B, 0x04, 0xA7, 0x75, 0x82, 0xA9, 0x4B, 0x03, 0xAB,
    0xE3, 0x00, 0xAD, 0x9E, 0x01, 0xB3, 0xC7, 0x80, 0xBA, 0xD9, 0x05, 0xC3, 0x71, 0x06, 0xC5, 0xF5, 0x00, 0xCA,
    0x1F, 0x80, 0xCB, 0x28, 0x87, 0xCC, 0xC2, 0x07, 0xCD, 0xC3, 0x04, 0xD6, 0x47, 0x02, 0xD9, 0x93, 0x03, 0xDA,
    0x2B, 0x82, 0xE1, 0xBD, 0x00, 0xE5, 0x98, 0x83, 0xE9, 0xE4, 0x81, 0xEC, 0x0E, 0x01, 0xED, 0xDA, 0x00, 0xEE,
    0x4D, 0x81, 0xF1, 0x0F, 0x02, 0xF6,
};

/* The steps (trx_driver.h) the FD68xx chips share */

void fd68xx_write_table(const fd68xx_setting_t *settings, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        trx_spi_write(settings[i].reg, settings[i].value);
    }
}

void fd68xx_set_frequency(uint32_t frequency)
{
    trx_spi_write(0x38, (uint16_t)frequency);
    trx_spi_write(0x39, (uint16_t)(frequency >> 16));
}

// The frequency, then receive written again without and with the VCO calibration bit (REG_CONTROL bit 15), not idle
// between: the synthesizer moves and locks in about 1.3 ms, the noise and signal readings go on (idle then receive
// started them over: the noise at its top, 120, back down after 15 to 20 ms; the FD6818, measured 2026-11-26). The
// frequency alone isn't taken. As BK4819_TuneTo() (not precise) of fagci's UV-K5 firmwares
#define CONTROL_VCO_CALIBRATION 0x8000

void fd68xx_tune(uint32_t frequency)
{
    fd68xx_set_frequency(frequency);
    trx_spi_write(REG_CONTROL, CONTROL_RX & (uint16_t)~CONTROL_VCO_CALIBRATION);
    trx_spi_write(REG_CONTROL, CONTROL_RX);
}

// The same transmitting (the FD6818, 2026-12-05 with a HackRF: the frequency alone not taken; with the toggle the
// carrier drops some 0.35 ms, then 0.2 ms unsettled, whatever the step)
void fd68xx_tune_tx(uint32_t frequency)
{
    fd68xx_set_frequency(frequency);
    trx_spi_write(REG_CONTROL, CONTROL_TX & (uint16_t)~CONTROL_VCO_CALIBRATION);
    trx_spi_write(REG_CONTROL, CONTROL_TX);
}

uint16_t fd68xx_read_id(void)
{
    if (!id_read) {
        trx_spi_write(REG_ID, ID_RESET);
        trx_spi_write(REG_ID, 0x0000);
        chip_id = trx_spi_read(REG_ID);
        id_read = true;
    }
    return chip_id;
}

uint16_t fd68xx_read_if(void)
{
    return trx_spi_read(REG_IF);
}

void fd68xx_note_defaults(void)
{
    if_default = trx_spi_read(REG_IF);
    reg_2f_default = trx_spi_read(0x2F);
}

bool fd68xx_synthesizer_locked(void)
{
    return (trx_spi_read(REG_FLAGS) & FLAGS_LOCKED) != 0;
}

static void volume_write(uint8_t level)
{
    trx_spi_write(REG_VOLUME, 0x31E0 | level);
}

void fd68xx_set_volume(uint8_t rx_volume)
{
    volume = rx_volume & 0x0F;
    volume_write(volume);
}

// AM as the UV-K5 firmwares with the "AM fix" registers (armel/uv-k1-k5v3-firmware-custom PR 15, fagci's hawk5): the
// AM AGC, 0x31 bit 0, the noise gate times, the 300 Hz high pass off; FM back to the FM table's values. The chip's own
// registers (the AGC, 0x2A, 0x42) in its driver
/* The AFC (0x73) in the digital modes: on, its range (bits 13:11) at 550 Hz. Off in FM, AM and SSB (fd68xx_set_demod()).
   The chip starts at 2.2 kHz (0x4682 here, the stock firmware and RadioFoundry keep it), whose loop runs away with a
   strong signal 2 kHz or more off: the discriminator x100, a 100 Hz buzz heard in FM as "du du du" (#115: that is why
   it was off). At 550 Hz (the stock FD6818B firmware's 0x6681) DMR / M17 at -114 dBm 1.5 - 2 kHz off decode, where
   off they don't (#399, 2026-12-09: a repeater 2.5 kHz off). In FM it still buzzes: a strong carrier on frequency gave
   COM23 a 37 Hz buzz with its harmonics (the discriminator 2.5x, gone with the AFC off), so FM keeps it off (0.12.3 had
   it on in FM); the digital modes play decoded voice, the wobble isn't heard. The bits act more as the loop's step
   than as a limit. */
void fd68xx_afc_digital(void)
{
    trx_spi_write(REG_AFC, (uint16_t)((trx_spi_read(REG_AFC) & ~(AFC_RANGE | AFC_OFF)) | AFC_550));
}

static void bandwidth_write(void)
{
    static const uint16_t values[] = {
        [TRX_BANDWIDTH_25] = BANDWIDTH_25,
        [TRX_BANDWIDTH_12_5] = BANDWIDTH_12,
        [TRX_BANDWIDTH_6_25] = BANDWIDTH_SSB,
        [TRX_BANDWIDTH_DIGITAL] = BANDWIDTH_DIGITAL,
        [TRX_BANDWIDTH_DIGITAL_NARROW] = BANDWIDTH_DIGITAL_NARROW,
    };
    uint16_t value = values[bandwidth_set];

    if (am_on) {
        value = am_data ? BANDWIDTH_SSB : ((bandwidth_set == TRX_BANDWIDTH_25) ? BANDWIDTH_AM_25 : BANDWIDTH_AM_12);
    }
    trx_spi_write(REG_BANDWIDTH, value);
}

void fd68xx_set_demod(trx_demod_t new_demod)
{
    bool am = (new_demod == TRX_DEMOD_AM);

    af_on = (uint16_t)(AF_MUTED | ((am ? AF_AM : ((new_demod == TRX_DEMOD_SSB) ? AF_SSB : AF_FM)) << 8));
    trx_spi_write(REG_AF, AF_MUTED);
    trx_spi_write(REG_IF, (new_demod == TRX_DEMOD_SSB) ? 0 : if_default);
    // The AFC off here: FM, AM and SSB keep it off; a digital mode turns it on after its table (fd68xx_afc_digital())
    trx_spi_write(REG_AFC, (uint16_t)((trx_spi_read(REG_AFC) & ~AFC_RANGE) | AFC_550 | AFC_OFF));
    trx_spi_write(0x31, (uint16_t)(trx_spi_read(0x31) & ~1u));
    trx_spi_write(0x2B, 0xC000);
    trx_spi_write(0x2F, reg_2f_default);
    if (am && !am_on) {
        am_4a_before = trx_spi_read(REG_AM_4A);
        trx_spi_write(REG_AM_4A, AM_4A);
        // The AGC held at index 3: tuned to a strong carrier already there, it stayed at another index, where the gain
        // of 3 does nothing: the audio clipped, the S meter read +10 to +50 dBm (#795, HackRF 2026-12-27)
        am_agc_before = trx_spi_read(REG_AGC);
        trx_spi_write(REG_AGC, AGC_FIXED_3(am_agc_before));
    } else if (!am && am_on) { // the AGC's gains (REG_AGC_3) from the FM / DMR table
        trx_spi_write(REG_AM_4A, am_4a_before);
        trx_spi_write(REG_AGC, am_agc_before);
    }
    if (am || am_on) {
        volume_write(am ? (uint8_t)MIN(volume + AM_VOLUME_UP, VOLUME_MAX) : volume);
        am_on = am;
        am_data = false;
        bandwidth_write();
    }
    fd68xx_am_gain_reset();
}

// ACARS (#759): 1200 and 2400 Hz tones, which the 1.7 kHz filter AM had then bent: a bit's level depended on the bits
// beside it by +-10 %, with this one by 2 % (measured 2026-12-26: 16.9 and 26 dB of a strong signal's
// bits over their spread, 11 and 12.4 dB of a weak one's)
void fd68xx_am_wide(void)
{
    if (am_on) {
        am_data = true;
        bandwidth_write();
    }
}

// After fd68xx_set_demod(AM), the BK4829's AM (trx_fd6818b.c): the AM demodulator on (0x31 bit 0), the audio out FM's
// instead of type 7
void fd68xx_am_demod_on(void)
{
    af_on = (uint16_t)(AF_MUTED | (AF_FM << 8));
    trx_spi_write(0x31, (uint16_t)(trx_spi_read(0x31) | 1u));
}

// AM: the gain from the top again (a new channel or frequency); else nothing
void fd68xx_am_gain_reset(void)
{
    if (am_on) {
        am_gain.at = AM_GAINS - 1;
        am_gain.before = 0;
        am_gain.hold = 0;
        trx_spi_write(REG_AGC_3, am_gains[am_gain.at].word);
    }
}

// AM, a tick (25 ms): the RSSI reading averaged with the one before; 10 dB or more over the target, down at once to
// about 8 dB over; 1 - 9 dB over, a step down; a cut, or a reading near the target, holds the gain AM_HOLD_TICKS;
// under it by more than the next step up once the hold is over, that step (the radio's own firmware: by more than 6 dB).
// Returns the dB under FM's gain, itself fm_db under the highest (the S meter adds them back; negative: over it); 0
// outside AM
int8_t fd68xx_am_gain_step(int fm_db)
{
    if (!am_on) {
        return 0;
    }
    int now = trx_spi_read(REG_SIGNAL) & 0x1FF;
    int average = (am_gain.before != 0) ? ((now + am_gain.before) / 2) : now;
    int over = (average - AM_TARGET) / 2; // dB, toward 0
    int at = am_gain.at;
    bool room = (at < (AM_GAINS - 1)) && ((over + am_gains[at].db - am_gains[at + 1].db) < 0); // for the next step up

    am_gain.before = (uint16_t)now;
    if (over >= 10) {
        int want = am_gains[at].db + (over - 8);
        while ((at > 0) && (am_gains[at].db < want)) {
            at--;
        }
    } else if ((over >= 1) && (at > 0)) {
        at--;
    } else if (room && (am_gain.hold == 0)) {
        at++;
    }
    if ((at < am_gain.at) || !room) {
        am_gain.hold = AM_HOLD_TICKS;
    } else if (am_gain.hold > 0) {
        am_gain.hold--;
    }
    if (at != am_gain.at) {
        am_gain.at = (int8_t)at;
        trx_spi_write(REG_AGC_3, am_gains[at].word);
    }
    return (int8_t)(am_gains[am_gain.at].db - fm_db);
}

void fd68xx_set_bandwidth(trx_bandwidth_t bandwidth)
{
    bandwidth_set = bandwidth;
    bandwidth_write();
}

void fd68xx_idle(void)
{
    trx_spi_write(REG_CONTROL, CONTROL_IDLE);
}

// The FM mic sensitivity (0x7D bits 4:0, BK4819 REG_7D), as the stock firmware (0x300e618: 0xE340 | 22 .. 30, 26 by
// default; the power on table had 30)
void fd68xx_set_mic_gain(uint8_t gain)
{
    trx_spi_write(0x7D, (uint16_t)(0xE340 | ((gain > TRX_MIC_GAIN_MAX) ? TRX_MIC_GAIN_MAX : gain)));
}

void fd68xx_read_signal(uint8_t *signal, uint8_t *noise)
{
    *signal = (uint8_t)((trx_spi_read(REG_SIGNAL) & 0x1FF) >> 1);
    *noise = (uint8_t)trx_spi_read(REG_NOISE);
}

// docs/fd6818-registers.md; BK4819_TransmitTone() of the UV-K5 firmware does the same
static uint16_t tone_word(uint16_t hz)
{
    return (uint16_t)((((uint32_t)hz * TONE_SCALE) + 5000) / 10000);
}

// 0x24: on, threshold 24, up to 14 symbols; bit 5 DTMF (not 5-tone). It also takes the tone generator past the Tx
// pre-emphasis: without it a pair's high tone came 5 - 7 dB over its low one (0.13.0, HackRF 2026-12-24: '3' 697 Hz
// 353 Hz deviation, 1477 Hz 771), past DTMF's +4 dB twist, and '3' '5' '6' were not decoded; with it both 576 Hz at
// gain 60. Single tones (start / end, the user tones) keep the pre-emphasis, as they always had
#define REG_DTMF            0x24
#define DTMF_ON             0x8C7E
#define DTMF_OFF            0x8C5E // as the chip has it otherwise (read on FM, 2026-12-24)

void fd68xx_tx_tone(uint16_t hz1, uint16_t hz2, uint8_t gain)
{
    uint16_t tones = 0;

    trx_spi_write(REG_DTMF, ((hz1 != 0) && (hz2 != 0)) ? DTMF_ON : DTMF_OFF);

    if (hz1 != 0) {
        trx_spi_write(REG_TONE1_HZ, tone_word(hz1));
        tones |= (uint16_t)(TONE1_ON | ((gain & 0x7F) << 8));
    }
    if (hz2 != 0) {
        trx_spi_write(REG_TONE2_HZ, tone_word(hz2));
        tones |= (uint16_t)(TONE2_ON | (gain & 0x7F));
    }
    trx_spi_write(REG_TONES, tones);
    trx_spi_write(REG_CONTROL, CONTROL_TONE);
}

void fd68xx_tx_tone_hz(uint16_t hz)
{
    trx_spi_write(REG_TONE1_HZ, tone_word(hz));
}

void fd68xx_tx_tone_end(void)
{
    trx_spi_write(REG_TONES, 0x0000);
    trx_spi_write(REG_CONTROL, CONTROL_TX);
}

// The stock firmware's tail (0x300E84C, as BK4819_GenTail() of the UV-K5 firmware), then 300 ms before the carrier
// goes: 0x52 bit 15 the shift or the 134.4 Hz of DCS, 14:13 its kind; or the CTCSS generator to 55 Hz
#define REG_TAIL        0x52
#define TAIL_NONE       0x028F // the init value
#define TAIL_SHIFT_240  0xE28F // bits 14:13: 1 120, 2 180, 3 240 degrees
#define TAIL_SHIFT_180  0xC28F
#define TAIL_DCS_134    0x828F
#define TAIL_55HZ_TONE  0x046F

void fd68xx_tx_tail(bool dcs, int shift)
{
    if (dcs) {
        trx_spi_write(REG_TAIL, TAIL_DCS_134);
    } else if (shift != 0) {
        trx_spi_write(REG_TAIL, (shift == 180) ? TAIL_SHIFT_180 : TAIL_SHIFT_240);
    } else {
        trx_spi_write(REG_TONE, TAIL_55HZ_TONE);
    }
}

void fd68xx_tx_tail_end(void)
{
    trx_spi_write(REG_TAIL, TAIL_NONE);
}

// SSB received through the baseband (ssb_radio.c, the DMR settings otherwise): no IF, the widest filters, the SSB
// demodulator's audio to the baseband (0x47 as DMR's 0x0140 but the SSB audio; measured 2026-12-05: a clean tone in
// the modem's recording). The RF gain then set by the caller (fd68xx_rf_gain())
void fd68xx_ssb_baseband(void)
{
    // after the DMR table (the CPU's SSB takes the digital modes' path): its AFC off again, no carrier to follow
    trx_spi_write(REG_AFC, (uint16_t)(trx_spi_read(REG_AFC) | AFC_OFF));
    trx_spi_write(REG_IF, 0);
    trx_spi_write(REG_BANDWIDTH, BANDWIDTH_SSB_WIDE);
    trx_spi_write(REG_AF, (uint16_t)((AF_SSB << 8) | 0x40));
}

// The audio out to the baseband muted, and back as it was: DMR's, but SSB and TETRA have their own (below)
void fd68xx_dmr_af(bool on)
{
    static uint16_t af_before;
    uint16_t af = trx_spi_read(REG_AF);
    bool out = (af & AF_OUT_MASK) != 0;

    if (!on && out) {
        af_before = af;
        trx_spi_write(REG_AF, AF_MUTED);
    } else if (on && !out) { // out already: set by a channel change meanwhile
        trx_spi_write(REG_AF, af_before);
    }
}

// TETRA through the baseband (tetra_radio.c, the DMR settings otherwise; #669): the filters at their widest
// (0x43 |= 0x7E20) and af_wide, the chip's audio out for it. Off: both as they were
#define BANDWIDTH_WIDEST 0x7E20

void fd68xx_wide_baseband(bool on, uint16_t af_wide)
{
    static uint16_t bandwidth, af;
    static bool saved;

    if (on) {
        if (!saved) {
            bandwidth = trx_spi_read(REG_BANDWIDTH);
            af = trx_spi_read(REG_AF);
            saved = true;
        }
        trx_spi_write(REG_BANDWIDTH, (uint16_t)(bandwidth | BANDWIDTH_WIDEST));
        trx_spi_write(REG_AF, af_wide);
    } else if (saved) {
        trx_spi_write(REG_BANDWIDTH, bandwidth);
        trx_spi_write(REG_AF, af);
        saved = false;
    }
}

// The RF gain set by the caller: the AGC fixed at index 3 (0x7E bit 15 fixed, 14:12 the index) and that index's
// gains (0x13: bits 9:8 LNA short, 7:5 LNA, 4:3 mixer, 2:0 PGA, as the BK4819's 0x10 .. 0x14). The FM / DMR tables
// write 0x7E and 0x13 back
void fd68xx_rf_gain(uint16_t gains)
{
    trx_spi_write(REG_AGC_3, gains);
    uint16_t agc = trx_spi_read(REG_AGC);
    uint16_t fixed = AGC_FIXED_3(agc);
    if (fixed != agc) {
        trx_spi_write(REG_AGC, fixed);
    }
}

// The baseband's modulation (its MOD2) instead of the microphone while transmitting FM: 0x50 as a DMR burst has
// it, DC coupled (SSB, ssb_tx.c; the caller switches the mic to the baseband, PIN_MIC_MUT); off: 0x50 as it was
static uint16_t reg_50_before;

void fd68xx_tx_baseband(bool on)
{
    if (on) {
        reg_50_before = trx_spi_read(0x50);
        trx_spi_write(0x50, DMR_50_TX);
    } else {
        trx_spi_write(0x50, reg_50_before);
    }
}

/* Transmitting with the carrier moved by the chip's two tones, stopped: each is a constant then, one at its top, one at
   its bottom, and their gains (0x70) move the carrier up and down, from DC, within 0.1 ms (SSB, ssb_tx.c; the way of the
   BT-9000's firmware, src/drivers/tx.c, bk_exciter()). After 0x30's restart Tone1 is at 0 and Tone2 at its bottom,
   always (HackRF, 2026-12-31): only Tone1 is turned, a quarter at 1 kHz. A tone moves the carrier by 752 Hz times
   (32 + n % 32) / 32 * 2^(n / 32), n its gain; both have to be on. Off: the registers as they were */
#define TONES_TOP_US 400
static uint32_t tones_from; // systime_get_us() at the chip's restart
static const uint16_t tones_set[][2] = {{0x7E, 0x3006}, {0x29, 0xA000}, {0x2B, 0x0007}, {0x2F, 0x9810}, {0x40, 0x3680},
                                        {0x50, DMR_50_TX}, {0x51, 0x0000}, {0x70, 0x8080}, {0x71, 0x0000}, {0x72, 0x0000}, {REG_BANDWIDTH, BANDWIDTH_TONES}};
#define TONES_SET ((int)(sizeof(tones_set) / sizeof(tones_set[0])))

void fd68xx_tx_tones(bool on)
{
    static uint16_t before[TONES_SET];

    if (!on) {
        for (int i = 0; i < TONES_SET; i++) {
            trx_spi_write((uint8_t)tones_set[i][0], before[i]);
        }
        return;
    }
    uint16_t control = trx_spi_read(REG_CONTROL);
    for (int i = 0; i < TONES_SET; i++) {
        before[i] = trx_spi_read((uint8_t)tones_set[i][0]);
        trx_spi_write((uint8_t)tones_set[i][0], tones_set[i][1]);
    }
    delay_ms(1);
    trx_spi_write(REG_CONTROL, 0x0000); // the tones stand still already, or they start anywhere
    delay_ms(1);
    uint32_t psr = irq_save();
    trx_spi_write(REG_CONTROL, 0x0200); // the VCO calibration first
    delay_us(50);
    trx_spi_write(REG_CONTROL, control);
    tones_from = systime_get_us();
    irq_restore(psr);
    delay_ms(5);
    psr = irq_save();
    trx_spi_write(REG_TONE1_HZ, 10324);
    delay_us(TONES_TOP_US);
    trx_spi_write(REG_TONE1_HZ, 0x0000);
    irq_restore(psr);
}

uint32_t fd68xx_tx_tones_from(void)
{
    return tones_from;
}

/* FFSK (MDC1200): the FSK modem as BK4819_send_MDC1200() of the UV-K5 firmware (OneOfEleven) */

#define REG_DEVIATION  0x40 // 11:0 the FM deviation
#define REG_FILTERS    0x2B
#define REG_FSK_MODE   0x58
#define REG_FSK        0x59
#define REG_FSK_SYNC01 0x5A
#define REG_FSK_SYNC23 0x5B
#define REG_FSK_CRC    0x5C
#define REG_FSK_LENGTH 0x5D
#define REG_FSK_FIFO   0x5F
#define REG_IRQ_ENABLE 0x3F
#define REG_IRQ        0x02
#define FSK_MODE_FFSK_1200_1800 0x3C03 // Tx FFSK 1200/1800, Rx FFSK 1200/1800, its Rx bandwidth, on
#define FSK_TX_FILTERS  0x0005 // the Tx 300 Hz high pass and the pre-emphasis off
#define FSK_CLEAR_FIFOS 0xC000
#define FSK_TX_ON       0x0800
#define FSK_PREAMBLE_4  (3 << 4) // 4 bytes of the chip's own preamble
#define FSK_SYNC_4      (1 << 3) // 4 sync bytes (0 here: MDC1200's sync is in the data)
#define FSK_CRC_OFF     0x5625
#define FSK_TONE2_GAIN  96
#define IRQ_FSK_TX_DONE 0x8000
#define IRQ_PENDING     0x0001 // REG_FLAGS bit 0
#define FSK_DEVIATION_NARROW 850
#define FSK_DEVIATION_WIDE   1050
#define FSK_BAUD        1200
#define FSK_OVERHEAD    8 // bytes the chip sends before the data: its preamble and sync

void fd68xx_tx_fsk(const uint8_t *data, uint32_t length, bool wide)
{
    uint16_t css = trx_spi_read(REG_CSS_MODE);
    uint16_t deviation = trx_spi_read(REG_DEVIATION);
    uint16_t filters = trx_spi_read(REG_FILTERS);
    uint16_t fsk = FSK_PREAMBLE_4 | FSK_SYNC_4;
    // The packet's time on the air; the chip says when it's done, this is twice that
    TickType_t limit = xTaskGetTickCount() +
                       pdMS_TO_TICKS(((2 * 8 * 1000) * (length + FSK_OVERHEAD)) / FSK_BAUD);

    trx_spi_write(REG_CONTROL, CONTROL_TONE); // the mic off
    trx_spi_write(REG_CSS_MODE, 0x0000);      // no CTCSS / DCS under it
    trx_spi_write(REG_DEVIATION, (uint16_t)((deviation & 0xF000) | (wide ? FSK_DEVIATION_WIDE : FSK_DEVIATION_NARROW)));
    trx_spi_write(REG_FILTERS, FSK_TX_FILTERS);
    trx_spi_write(REG_FSK_MODE, FSK_MODE_FFSK_1200_1800);
    trx_spi_write(REG_TONE2_HZ, tone_word(1200));
    trx_spi_write(REG_TONES, TONE2_ON | FSK_TONE2_GAIN);
    trx_spi_write(REG_FSK_LENGTH, (uint16_t)((length - 1) << 8));
    trx_spi_write(REG_FSK_SYNC01, 0x0000);
    trx_spi_write(REG_FSK_SYNC23, 0x0000);
    trx_spi_write(REG_FSK_CRC, FSK_CRC_OFF);
    trx_spi_write(REG_FSK, FSK_CLEAR_FIFOS | fsk);
    trx_spi_write(REG_FSK, fsk);
    for (uint32_t i = 0; (i + 1) < length; i += 2) { // 16 bits at a time, the first byte low
        trx_spi_write(REG_FSK_FIFO, (uint16_t)(data[i] | (data[i + 1] << 8)));
    }
    trx_spi_write(REG_IRQ_ENABLE, IRQ_FSK_TX_DONE);
    trx_spi_write(REG_FSK, FSK_TX_ON | fsk);

    while ((int32_t)(xTaskGetTickCount() - limit) < 0) {
        vTaskDelay(pdMS_TO_TICKS(4));
        if (trx_spi_read(REG_FLAGS) & IRQ_PENDING) {
            trx_spi_write(REG_IRQ, 0);
            if (trx_spi_read(REG_IRQ) & IRQ_FSK_TX_DONE) {
                break;
            }
        }
    }

    trx_spi_write(REG_FSK, fsk);
    trx_spi_write(REG_IRQ_ENABLE, 0x0000);
    trx_spi_write(REG_TONES, 0x0000);
    trx_spi_write(REG_FSK_MODE, 0x0000);
    trx_spi_write(REG_DEVIATION, deviation);
    trx_spi_write(REG_FILTERS, filters);
    trx_spi_write(REG_CSS_MODE, css);
    trx_spi_write(REG_CONTROL, CONTROL_TX);
}

/* FFSK receive (MDC1200, #472): the FSK modem as the UV-K5 firmware's MDC1200 receiver (OneOfEleven,
   BK4819_enable_mdc1200_rx()): Tone2's frequency the FSK's base (1200 Hz), it looks for the 4 sync bytes in either
   polarity and gives the length bytes after them as they came (inverted with the sync: mdc_rx.c tries both).
   fd68xx_tx_fsk() leaves the modem off: armed again after a transmission (receive_on()) */

#define FSK_MODE_RX         0x3F03          // FFSK 1200 / 1800 Hz, its Rx gain and bandwidth, on
#define REG_FSK_THRESHOLDS  0x5E
#define FSK_FIFO_THRESHOLDS ((64 << 3) | 1) // almost full, almost empty
#define FSK_RX_ON           0x1000
#define IRQ_FSK_RX_DONE     0x2000
#define IRQ_FSK_RX_SYNC     0x0002

static void fsk_rx_restart(void)
{
    trx_spi_write(REG_FSK, FSK_CLEAR_FIFOS | FSK_SYNC_4);
    trx_spi_write(REG_FSK, FSK_RX_ON | FSK_SYNC_4);
}

void fd68xx_fsk_rx(const uint8_t sync[4], uint8_t length, bool on)
{
    if (!on) {
        trx_spi_write(REG_IRQ_ENABLE, 0x0000);
        trx_spi_write(REG_FSK, 0x0000);
        trx_spi_write(REG_FSK_MODE, 0x0000);
        return;
    }
    trx_spi_write(REG_TONES, 0x0000);
    trx_spi_write(REG_TONE2_HZ, tone_word(1200));
    trx_spi_write(REG_FSK_MODE, FSK_MODE_RX);
    trx_spi_write(REG_FSK_SYNC01, (uint16_t)((sync[0] << 8) | sync[1]));
    trx_spi_write(REG_FSK_SYNC23, (uint16_t)((sync[2] << 8) | sync[3]));
    trx_spi_write(REG_FSK_CRC, FSK_CRC_OFF);
    trx_spi_write(REG_FSK_THRESHOLDS, FSK_FIFO_THRESHOLDS);
    trx_spi_write(REG_FSK_LENGTH, (uint16_t)((length - 1) << 8));
    fsk_rx_restart();
    trx_spi_write(REG_IRQ_ENABLE, IRQ_FSK_RX_SYNC | IRQ_FSK_RX_DONE);
    trx_spi_write(REG_IRQ, 0);
}

bool fd68xx_fsk_rx_poll(uint8_t *data, uint8_t length)
{
    if (!(trx_spi_read(REG_FLAGS) & IRQ_PENDING)) {
        return false;
    }
    trx_spi_write(REG_IRQ, 0);
    if (!(trx_spi_read(REG_IRQ) & IRQ_FSK_RX_DONE)) {
        return false; // the sync: the rest comes
    }
    for (uint8_t i = 0; i < length; i += 2) { // 16 bits at a time, the first byte low
        uint16_t word = trx_spi_read(REG_FSK_FIFO);

        data[i] = (uint8_t)word;
        if ((i + 1) < length) {
            data[i + 1] = (uint8_t)(word >> 8);
        }
    }
    fsk_rx_restart(); // the next packet
    return true;
}

void fd68xx_af_out(bool on)
{
    trx_spi_write(REG_AF, on ? af_on : AF_MUTED);
}

/* CTCSS and DCS */

static uint16_t ctcss_register(uint16_t tone)
{
    return (uint16_t)((((uint32_t)tone * CTCSS_SCALE) + 5000) / 10000); // tone in 0.1 Hz: Hz x 20.649
}

// The octal digits held as hex (0x023) to the code (023 octal)
static uint16_t dcs_code(uint16_t tone)
{
    uint16_t digits = tone & TONES_DCS_CODE;

    return (uint16_t)((((digits >> 8) & 0x7) << 6) | (((digits >> 4) & 0x7) << 3) | (digits & 0x7));
}

// The 23 bit word to send: the Golay parity, the 0x800 marker and the code (dcsGetBitPatternFromCode())
static uint32_t dcs_word(uint16_t code)
{
    int low = 0;
    int high = DCS_CODES - 1;

    while (low <= high) {
        int middle = (low + high) / 2;
        const uint8_t *e = &dcs_packed[middle * 3];
        uint32_t entry = e[0] | (e[1] << 8) | ((uint32_t)e[2] << 16);
        uint16_t found = (entry >> 15) & 0x1FF;

        if (found < code) {
            low = middle + 1;
        } else if (found > code) {
            high = middle - 1;
        } else {
            return ((entry & 0x7FF) << 12) | 0x800 | code;
        }
    }
    return 0;
}

// The CTCSS generator at the DCS bit rate, the word in 0x08, then the mode (fd6818SetDCS())
static void set_dcs(uint16_t tone, bool transmit)
{
    uint32_t word = dcs_word(dcs_code(tone));
    bool inverted = (tone & TONES_DCS_INVERTED) != 0;

    trx_spi_write(REG_TONE, DCS_TONE | (transmit ? 0 : 0x4000));
    trx_spi_write(REG_DCS, (uint16_t)(word & 0x0FFF));
    trx_spi_write(REG_DCS, (uint16_t)(0x8000 | (((word >> 20) & 0x07) << 8) | ((word >> 12) & 0xFF)));
    if (transmit) {
        trx_spi_write(REG_CSS_MODE, (uint16_t)((inverted ? 0xA000 : 0x8000) | DCS_TX_GAIN));
    } else {
        trx_spi_write(REG_CSS_MODE, inverted ? 0x3000 : 0x1000);
    }
}

void fd68xx_set_rx_tone(uint16_t tone)
{
    if (tone == CODEPLUG_CSS_NONE) {
        trx_spi_write(REG_CSS_MODE, 0x0000);
    } else if (tone & TONES_DCS) {
        set_dcs(tone, false);
    } else {
        trx_spi_write(REG_CSS_MODE, 0x1000); // CTCSS, gain 0
        trx_spi_write(REG_TONE, 0x0000);
        trx_spi_write(REG_TONE, ctcss_register(tone));
        trx_spi_write(0x52, 0x028F); // the detection thresholds
    }
}

void fd68xx_set_tx_tone(uint16_t tone)
{
    if ((tone == CODEPLUG_CSS_NONE) || tones_is_alarm(tone)) { // as the stock firmware (0x300E0D6)
        trx_spi_write(REG_CSS_MODE, 0x0000);
        trx_spi_write(REG_TONE, 0x0470);
        trx_spi_write(REG_TONE, 0x21CE);
    } else if (tone & TONES_DCS) {
        set_dcs(tone, true);
    } else {
        trx_spi_write(REG_CSS_MODE, 0x9045); // CTCSS, its gain
        trx_spi_write(REG_TONE, ctcss_register(tone));
    }
}

// 0x0C: bit 10 CTCSS, bit 14 DCS, bit 15 inverted DCS (the stock firmware, 0x300EE06 / 0x300EE10)
/* Frequency detection: the BK4819's frequency scan and CTCSS / DCS scan (the UV-K5 firmwares' scanner: egzumer
   app/scanner.c, driver/bk4819.c), the same on the FD6818 (#685, measured 2026-12-23: a transmitter nearby read to
   100 Hz in 0.22 - 0.29 s on any frequency tuned; nothing there: a frequency of the noise). The CTCSS / DCS scan
   needs the receiver on the transmitter's frequency. */

#define REG_FREQ_SCAN      0x32   // bit 0: the scan on; 15:14 its time (0: 0.2 s); the rest as the reset left them
#define REG_FREQ_SCAN_HIGH 0x0D   // bit 15: busy; 10:0 the frequency's top bits (10 Hz)
#define REG_FREQ_SCAN_LOW  0x0E
#define REG_CTCSS_SCAN     0x68   // bit 15: none; 12:0 the tone (x 0.4843: 0.1 Hz)
#define REG_DCS_SCAN_HIGH  0x69   // bit 15: none (not always); 11:0 the 23 bit word's top 12 bits (as received: turned)
#define REG_DCS_SCAN_LOW   0x6A   // 11:0 its low 12 bits
#define CSS_SCAN_MODE      0x0300 // REG_CSS_MODE: no tone squelch, DCS 23 bit, the automatic bandwidths off
#define DCS_WORD_BITS      23

void fd68xx_freq_count(bool on)
{
    uint16_t value = trx_spi_read(REG_FREQ_SCAN) & (uint16_t)~0xC001; // the shortest time

    trx_spi_write(REG_FREQ_SCAN, value | (on ? 1 : 0));
}

bool fd68xx_freq_count_read(uint32_t *frequency)
{
    uint16_t high = trx_spi_read(REG_FREQ_SCAN_HIGH);

    if (high & 0x8000) {
        return false;
    }
    *frequency = ((uint32_t)(high & 0x7FF) << 16) | trx_spi_read(REG_FREQ_SCAN_LOW);
    return true;
}

void fd68xx_css_scan(bool on)
{
    trx_spi_write(REG_CSS_MODE, on ? CSS_SCAN_MODE : 0x0000);
}

// A received DCS word (any of its 23 turns, maybe inverted) to the tone (TONES_DCS ...); CODEPLUG_CSS_NONE: none.
// An inverted code is another's normal one (D754I is D116N on the air): the normal one is taken
static uint16_t dcs_of_word(uint32_t word)
{
    const uint32_t mask = (1UL << DCS_WORD_BITS) - 1;

    for (int inverted = 0; inverted < 2; inverted++) {
        uint32_t w = inverted ? (~word & mask) : (word & mask);

        for (int turn = 0; turn < DCS_WORD_BITS; turn++) {
            uint16_t code = (uint16_t)(w & 0x1FF);

            if ((((w >> 9) & 0x7) == 0x4) && (dcs_word(code) == w)) {
                uint16_t digits = (uint16_t)((((code >> 6) & 0x7) << 8) | (((code >> 3) & 0x7) << 4) | (code & 0x7));

                return (uint16_t)(TONES_DCS | (inverted ? TONES_DCS_INVERTED : 0) | digits);
            }
            w = ((w >> 1) | ((w & 1) << (DCS_WORD_BITS - 1))) & mask;
        }
    }
    return CODEPLUG_CSS_NONE;
}

// What the scan heard: a DCS code (TONES_DCS ...), a CTCSS tone in 0.1 Hz (not rounded to the standard ones), or
// CODEPLUG_CSS_NONE
uint16_t fd68xx_css_scan_read(void)
{
    uint16_t high = trx_spi_read(REG_DCS_SCAN_HIGH);

    // the FD6818 hearing a CTCSS tone gives 0x4AAA here (bit 15 clear too): a DCS code only when its word checks
    if (!(high & 0x8000)) {
        uint32_t word = ((uint32_t)(high & 0xFFF) << 12) | (trx_spi_read(REG_DCS_SCAN_LOW) & 0xFFF);
        uint16_t dcs = dcs_of_word(word);

        if (dcs != CODEPLUG_CSS_NONE) {
            return dcs;
        }
    }
    uint16_t ctcss = trx_spi_read(REG_CTCSS_SCAN);

    if (ctcss & 0x8000) {
        return CODEPLUG_CSS_NONE;
    }
    return (uint16_t)(((uint32_t)(ctcss & 0x1FFF) * 4843) / 10000);
}

bool fd68xx_rx_tone_detected(uint16_t tone)
{
    uint16_t flags;

    if (tone == CODEPLUG_CSS_NONE) {
        return false;
    }
    flags = trx_spi_read(REG_FLAGS);
    if (!(tone & TONES_DCS)) {
        return (flags & 0x0400) != 0;
    }
    return (flags & ((tone & TONES_DCS_INVERTED) ? 0x8000 : 0x4000)) != 0;
}
