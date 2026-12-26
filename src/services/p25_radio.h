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

#ifndef P25_RADIO_H
#define P25_RADIO_H

#include <stdbool.h>
#include <stdint.h>

// The P25 Phase 1 receiver (docs/p25.md): the HR_C7000's physical layer receive (p25_phy.c) into p25-core's receiver
// and IMBE decoder (the p25/ submodule; the decoder in the overlay RAM), the voice to the speaker. Started by radio.c
// on a P25 channel, once the RF and the modem are set up as for DMR.

#define P25_UNIT_ALL 0xFFFFFF // the all-units address: a destination, never a real source

typedef struct {
    bool active;     // a call is being received
    bool encrypted;  // its ALGID isn't clear: muted
    uint16_t nac;
    uint16_t tgid;   // group call (lco 0)
    uint32_t src;    // valid once src_known (0 before: not known yet)
    bool src_known;  // an LDU1's link control (or the grant) gave src: then 0 or P25_UNIT_ALL means no identity (#324)
    uint32_t dst;    // unit to unit (lco 3)
    uint8_t lco;
    uint32_t voice_freq; // trunk following (p25_radio.c): the voice channel's frequency (10 Hz); 0: none
} p25_call_t;

void p25_radio_start(void);
void p25_radio_stop(void);
void p25_radio_rx_retuned(void);
// Trunk following on (the option, an RX-only channel) and the control channel heard: a TSDU within the last second,
// or following a call from it (the screens show "CC" by the NAC)
bool p25_radio_control_heard(void);
bool p25_radio_call(p25_call_t *out); // the call now (false: none)
#define P25_LCO_UNIT 3 // the link control of a unit to unit call
#define P25_MFID_MOTOROLA 0x90 // a link control in Motorola's own format
// Its talk group, or LAST_HEARD_PC_FLAG << 24 | the called unit (a unit to unit call), as dmr_call_t.tg_or_pc
uint32_t p25_call_tg_or_pc(const p25_call_t *call);
// The PTT on a P25 channel: a transmission while on (the mic, IMBE, HDU / LDUs / TDU on the physical layer), back to
// receive after it is released and the last data unit is out
void p25_radio_transmit(bool on);
// The channel's NAC (transmitted; received: only calls with it, CODEPLUG_P25_NAC_RX_ANY / 0xF7F any) and the talk
// group transmitted to (tx_target.c; 0: none, 1 then); trunk following takes grants by the DMR filter (p25_radio.c
// grant_wanted())
void p25_radio_set_target(uint16_t nac, uint16_t tgid);
// Called from the UI (tx_target_apply) when the channel's Multisite flag may have changed; without it the sites[]
// list may stay empty even though Multisite is on in the channel details.
void p25_radio_set_multisite(bool on);
void p25_ev_log(uint16_t event, uint16_t arg); // the delay log (p25_radio.c), also for DMR to compare
bool p25_radio_transmitting(void); // asked, or still sending
// The NAC to show for a channel: its own, or set to any NAC (F7E, F7F) the one heard since the channel started (#454)
uint16_t p25_radio_shown_nac(uint16_t channel_nac);
bool p25_radio_heard_within(uint32_t ms); // a data unit with the channel's NAC decoded in the last ms (the scan)
// Trunk following: the talk group of the call followed (0: none); a call of tg followed ended (locked out), back to
// the control channel
uint16_t p25_radio_followed_group(void);
bool p25_radio_following(void); // gone to a voice channel: waiting for the voice (0.4 s at most), or the call
void p25_radio_drop_group(uint16_t tg);
// Talk group hold (#402): only tg's calls followed, the other talk groups' grants ignored (0: the hold off). Ends when
// the channel changes; the held talk group, 0 when none (or no trunk following)
void p25_radio_hold(uint16_t tg);
uint16_t p25_radio_held_group(void);
// Multisite following (codeplug_channel_p25_multisite): the neighbour sites heard on the current control channel.
typedef struct {
    uint8_t rfss;
    uint8_t site;
    uint32_t rx_frequency; // 10 Hz; 0: the downlink isn't known yet (no band plan entry)
} p25_site_view_t;

int p25_radio_sites_count(void);                      // how many (0 if Multisite Off)
bool p25_radio_site_get(int index, p25_site_view_t *out); // false: no such index
// Retune to a neighbour site's downlink; false: no frequency for it, refused, or Multisite Off.
// On success the radio stays on the new control channel and follows its grants.
bool p25_radio_site_select(int index);
// The current control channel's identity, as RFSS_STS_BCAST / NET_STS_BCAST gave it (0 while not heard). For the
// diagnostic screen: shows that the status broadcasts are being decoded even when no neighbour site is listed yet.
typedef struct {
    uint8_t rfss;
    uint8_t site;
    uint16_t system_id;
    uint32_t wacn;
} p25_site_status_view_t;
void p25_radio_site_status(p25_site_status_view_t *out);
bool p25_radio_multisite_active(void); // true while multisite_enabled (the channel and the trunk following are on)
bool p25_radio_neighbour_site(void);   // true after a site_select() moved to a neighbour's CC (cleared on channel change)
// The current control channel's frequency (10 Hz) while on a neighbour site (else 0): the real receive frequency.
uint32_t p25_radio_current_cc_frequency(void);
// Diagnostic counters for the P25 Sites screen: PDU data units received, of them the decodable RFSS/NET/ADJ_STS_BCAST blocks.
void p25_radio_site_diag(uint32_t *pdus, uint32_t *blocks);
// The last PDU's blocks for the diagnostic screen: up to 3 pairs (opcode, byte 0, byte 1, ok) — returns the count.
int p25_radio_site_last_pdu(uint8_t opcodes[3], uint8_t bytes0[3], uint8_t bytes1[3], uint8_t ok[3]);
// The last PDU's raw 12-byte blocks (0 = header, 1 = first data block) — returns how many were stored.
int p25_radio_site_last_raw(uint8_t raw[3][12]);
extern volatile uint32_t p25_tx_source; // 0 the mic, 1 test frames (p25_phy_tx_frame())
extern volatile uint32_t p25_tx_stats[4]; // calls, LDUs, encoder frames, mic buffers

// counters, read over the cable
typedef struct {
    uint32_t blocks, stale, overruns, units, ldus, lc_bad, imbe_frames, imbe_repeat, pcm_drops, underruns;
    uint32_t rearms; // the receive armed again after blocks without a data unit
    uint32_t overlaps, gaps; // blocks placed back on the air by their time (p25_radio.c place())
    uint32_t nac_other;      // data units with another NAC than the channel's: not received
} p25_radio_stats_t;
extern volatile p25_radio_stats_t p25_radio_stats;

// for tools/debug/p25_monitor.py: the blocks as received (the modem's order) and the calls, read over the cable
#ifdef OPENDMR_DEBUG_P25
#define P25_TAP_BLOCKS 128 // 3.8 s
#else
#define P25_TAP_BLOCKS 1 // the last block only (Makefile DEBUG=p25)
#endif
typedef struct {
    uint32_t ms;   // when it came (the interrupt, ms)
    uint32_t type; // RX_TYPE_INFO
    uint8_t data[36];
} p25_tap_block_t;
extern p25_tap_block_t p25_tap[P25_TAP_BLOCKS];
extern volatile uint32_t p25_tap_head;

#define P25_CALL_LOG 16
typedef struct {
    uint32_t start_ms, end_ms;
    uint16_t nac, tgid;
    uint32_t src, dst;
    uint8_t lco, encrypted, pad[2];
    uint32_t ldus, lc_bad, imbe_frames, imbe_repeat; // during the call
} p25_call_log_t;
extern p25_call_log_t p25_call_log[P25_CALL_LOG];
extern volatile uint32_t p25_call_log_head;

#endif
