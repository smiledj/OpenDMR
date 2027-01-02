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
 * OpenDMR, service: TETRA downlink signalling, the calls (tetra_mac.h, #669). From ETSI EN 300 392-2 V3.8.1.
 *
 * A MAC block holds MAC PDUs one after the other (21.4.3: each MAC-RESOURCE's length indication in octets, pi/4-DQPSK
 * Y2 = Z2 = 1 octet; fill bits: a 1 then 0s at the end). MAC-RESOURCE (21.4.3.1): its address (SSI, event label,
 * SSI + usage marker ...), optional power control, slot granting and channel allocation (21.5.2: the timeslots and
 * carrier of a traffic channel), then the TM-SDU: an LLC PDU (21.2: BL-ADATA, BL-DATA, BL-UDATA, BL-ACK, with or
 * without FCS), whose TL-SDU is an MLE PDU (18.4.1: a 3-bit protocol discriminator), CMCE (clause 14) for calls:
 * D-SETUP, D-CONNECT, D-CONNECT ACKNOWLEDGE, D-TX GRANTED, D-TX CEASED, D-RELEASE. A TM-SDU too long for one block is
 * fragmented: a MAC-RESOURCE with length 111111, MAC-FRAGs, a MAC-END (21.4.3.2, 21.4.3.3).
 *
 * An individual call (14.5.1) rings first: its D-SETUP to the called party has no channel allocation. That comes when it
 * is answered, with the D-CONNECT ACKNOWLEDGE to the called party and the D-CONNECT to the calling one, whose call
 * identifier may be another one (14.2). A set-up without a channel is kept aside until then (waiting[]): it doesn't
 * take the place of the call being heard.
 *
 * One call is followed, until its release or its time-out (#816). The set-up of another one takes its place when its
 * channel has a timeslot of the call followed (the channel given away: the release missed), or when it would be played
 * (this carrier, clear, wanted) and the one followed would not.
 *
 * Encryption: a TM-SDU whose MAC header says encrypted (air interface encryption, EN 300 392-7) is not readable, nor
 * its channel allocation: such calls are never followed. A call whose basic service says end-to-end encrypted is
 * followed (shown) but marked encrypted: its speech is never played (tetra_radio.c). A cell that offers air interface
 * encryption may still carry clear calls: a traffic channel is encrypted or clear as the MAC-RESOURCE that assigned
 * it, for as long as it is assigned (EN 300 392-7, 6.7.1.3). On such a cell a call counts as clear only with its
 * channel allocation received in clear and its basic service without encryption; anything not known (a call found by
 * its speech alone, no set-up seen) as encrypted.
 */

#include <string.h>

#include "tetra_mac.h"

#define WAITING_TIMEOUT 4236 // bursts (60 s): a set-up not answered for so long is forgotten

// n bits from at, MSB first; past the end: zeros
static uint32_t bits(const uint8_t *b, int len, int at, int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        v = (v << 1) | (((at + i) < len) ? (b[at + i] & 1u) : 0u);
    }
    return v;
}

void tetra_mac_init(tetra_mac *m)
{
    memset(m, 0, sizeof(*m));
    m->call.carrier = TETRA_CARRIER_SAME;
}

void tetra_mac_cell(tetra_mac *m, uint16_t main_carrier, uint16_t bs_service)
{
    m->main_carrier = main_carrier;
    m->aie = (bs_service & 0x002) != 0; // 18.5.2.1: air interface encryption service
    m->aie_known = true;
    if (m->call.active && !m->call.setup_seen) {
        m->call.encrypted = m->aie; // a call found by its speech: encrypted unless the cell has no encryption
    }
}

/* ---- the call ---- */

typedef struct {
    bool present;
    uint8_t tn_mask;
    uint16_t carrier;
} chan_alloc;

// what the call's basic service (14.8.2) says of end-to-end encryption
typedef enum { E2E_NOT_SAID, E2E_CLEAR, E2E_ENCRYPTED } e2e_t;

static e2e_t service_e2e(uint32_t service)
{
    return ((service >> 4) & 1) ? E2E_ENCRYPTED : E2E_CLEAR;
}

// ... of its communication type: point-to-point, else a group's
static bool service_individual(uint32_t service)
{
    return ((service >> 2) & 3) == 0;
}

static bool this_carrier(const tetra_mac *m, uint16_t carrier)
{
    return (carrier == m->main_carrier) || !m->main_carrier;
}

// The allocation is of a timeslot of the call followed
static bool on_its_channel(const tetra_mac *m, const chan_alloc *ca)
{
    return ca->present && (m->call.carrier == TETRA_CARRIER_SAME) && this_carrier(m, ca->carrier) &&
           ((ca->tn_mask & m->call.tn_mask) != 0);
}

static bool wanted(const tetra_mac *m, uint32_t called, uint32_t talker)
{
    return !m->wanted || m->wanted(called, talker);
}

// Whether this set-up is followed, in place of the call followed if there is one
static bool takes_over(const tetra_mac *m, uint16_t call_id, uint32_t called, const chan_alloc *ca, e2e_t e2e,
                       uint32_t talker)
{
    const tetra_call_t *c = &m->call;
    if (!c->active || (c->call_id == call_id) || on_its_channel(m, ca)) {
        return true;
    }
    // as tetra_mac_call_clear() would say of it
    bool clear = ca->present && this_carrier(m, ca->carrier) && (e2e != E2E_ENCRYPTED) && m->aie_known &&
                 (!m->aie || (e2e == E2E_CLEAR));
    if (!clear || !wanted(m, called, talker)) {
        return false;
    }
    return !tetra_mac_call_clear(m) || !wanted(m, c->called, c->talker);
}

// false: another call is kept
static bool call_start(tetra_mac *m, uint16_t call_id, uint32_t called, const chan_alloc *ca, e2e_t e2e,
                       uint32_t talker, uint32_t now)
{
    tetra_call_t *c = &m->call;
    if (!takes_over(m, call_id, called, ca, e2e, talker)) {
        return false;
    }
    if (!c->active || (c->call_id != call_id) || !c->setup_seen) {
        memset(c, 0, sizeof(*c));
        c->active = true;
        c->call_id = call_id;
        c->called = called;
        c->carrier = TETRA_CARRIER_SAME;
    }
    c->setup_seen = true;
    if (e2e == E2E_ENCRYPTED) {
        c->encrypted = true;
    } else if (e2e == E2E_CLEAR) {
        c->service_clear = true;
    }
    if (ca->present) {
        c->tn_mask = ca->tn_mask;
        c->channel_clear = true; // an encrypted allocation is never read
        c->carrier = this_carrier(m, ca->carrier) ? TETRA_CARRIER_SAME : ca->carrier;
    }
    if (talker) {
        c->talker = talker;
    }
    c->last_heard = now;
    m->stats.setups++;
    return true;
}

// A D-SETUP without a channel: kept in the place it has, else a free one, else the oldest's
static void waiting_add(tetra_mac *m, uint16_t call_id, uint32_t called, uint32_t calling, uint32_t service,
                        uint32_t now)
{
    tetra_waiting_t *w = &m->waiting[0];
    for (int i = 0; i < TETRA_WAITING; i++) {
        tetra_waiting_t *q = &m->waiting[i];
        if (q->used && (q->call_id == call_id)) {
            w = q;
            break;
        }
        if (w->used && (!q->used || ((now - q->at) > (now - w->at)))) {
            w = q;
        }
    }
    *w = (tetra_waiting_t){
        .used = true,
        .encrypted = service_e2e(service) == E2E_ENCRYPTED,
        .individual = service_individual(service),
        .call_id = call_id,
        .called = called,
        .calling = calling,
        .at = now,
    };
}

// The set-up waiting that a message is about: by its call identifier, or (an individual call's calling party may have
// another) its calling party's address
static tetra_waiting_t *waiting_find(tetra_mac *m, uint16_t call_id, uint32_t addr, uint32_t now)
{
    tetra_waiting_t *found = NULL;
    for (int i = 0; i < TETRA_WAITING; i++) {
        tetra_waiting_t *w = &m->waiting[i];
        if (w->used && ((now - w->at) > WAITING_TIMEOUT)) {
            w->used = false;
        }
        if (w->used && (w->call_id == call_id)) {
            return w;
        }
        if (w->used && w->individual && addr && (w->calling == addr)) {
            found = w;
        }
    }
    return found;
}

// A set-up that waited has its channel now: the call followed; false: another one is kept, this one still waits
static bool waiting_start(tetra_mac *m, tetra_waiting_t *w, const chan_alloc *ca, e2e_t e2e, uint32_t now)
{
    if (e2e == E2E_NOT_SAID) {
        e2e = w->encrypted ? E2E_ENCRYPTED : E2E_CLEAR;
    }
    if (!call_start(m, w->call_id, w->called, ca, e2e, w->calling, now)) {
        return false;
    }
    m->call.calling = w->individual ? w->calling : 0;
    w->used = false;
    return true;
}

// The message is for the calling party of the individual call followed, under that party's own call identifier
static bool for_calling(const tetra_call_t *c, uint32_t addr)
{
    return c->active && c->setup_seen && (addr != 0) && (addr == c->calling);
}

// D-CONNECT (to the calling party) or D-CONNECT ACKNOWLEDGE (to the called one): the call through, with its channel
static void call_through(tetra_mac *m, uint16_t call_id, uint32_t addr, const chan_alloc *ca, e2e_t e2e, uint32_t now)
{
    tetra_call_t *c = &m->call;
    bool same = c->active && (c->call_id == call_id);
    if (!same && for_calling(c, addr)) {
        c->last_heard = now; // the call's other end: its channel is known from the called party's (duplex: another one)
        return;
    }
    tetra_waiting_t *w = same ? NULL : waiting_find(m, call_id, addr, now);
    if (w && ca->present) {
        waiting_start(m, w, ca, e2e, now);
    } else if (ca->present || same) {
        call_start(m, call_id, same ? c->called : addr, ca, e2e, 0, now);
    }
}

// a CMCE PDU (its PDU type first), to the MAC address addr, its MAC PDU encrypted or not, with a channel allocation
static void cmce(tetra_mac *m, const uint8_t *b, int len, uint32_t addr, const chan_alloc *ca, uint32_t now)
{
    m->stats.cmce++;
    uint32_t type = bits(b, len, 0, 5);
    uint16_t call_id = (uint16_t)bits(b, len, 5, 14);
    tetra_call_t *c = &m->call;
    switch (type) {
    case 7: { // D-SETUP (14.7.1.12)
        // call time-out 4, hook 1, duplex 1, basic service 8 (circuit mode 3, encryption flag 1, ...), grant 2,
        // permission 1, priority 4, O-bit; then type 2: P notification (6), P temporary address (24), P calling party
        // type (2) and its SSI (24, + 24 extension)
        uint32_t service = bits(b, len, 25, 8);
        uint32_t talker = 0;
        int at = 40;
        if (bits(b, len, at++, 1)) {
            if (bits(b, len, at++, 1)) {
                at += 6;
            }
            if (bits(b, len, at++, 1)) {
                at += 24;
            }
            if (bits(b, len, at++, 1)) {
                uint32_t cpti = bits(b, len, at, 2);
                at += 2;
                if ((cpti == 1) || (cpti == 2)) {
                    talker = bits(b, len, at, 24);
                }
            }
        }
        if (((service >> 5) & 7) == 0) { // speech
            if (ca->present || (c->active && c->setup_seen && (c->call_id == call_id))) {
                if (call_start(m, call_id, addr, ca, service_e2e(service), talker, now)) {
                    c->calling = service_individual(service) ? talker : 0;
                }
            } else {
                waiting_add(m, call_id, addr, talker, service, now);
            }
        }
        break;
    }
    case 2: { // D-CONNECT (14.7.1.4): to the calling MS; its basic service optional
        e2e_t e2e = E2E_NOT_SAID;
        int at = 29;
        if (bits(b, len, at++, 1)) {
            if (bits(b, len, at++, 1)) {
                at += 4;
            }
            if (bits(b, len, at++, 1)) {
                e2e = service_e2e(bits(b, len, at, 8));
            }
        }
        call_through(m, call_id, addr, ca, e2e, now);
        break;
    }
    case 3: // D-CONNECT ACKNOWLEDGE (14.7.1.5)
        call_through(m, call_id, addr, ca, E2E_NOT_SAID, now);
        break;
    case 11: { // D-TX GRANTED (14.7.1.15): grant 2, permission 1, encryption control 1, reserved 1, O-bit ...
        if (c->active && !c->setup_seen && !c->call_id && (!ca->present || on_its_channel(m, ca))) {
            c->call_id = call_id; // a call found by its speech: its identity from its signalling
            c->called = addr;
        }
        if ((!c->active || (c->call_id != call_id)) && !for_calling(c, addr)) {
            tetra_waiting_t *w = ca->present ? waiting_find(m, call_id, 0, now) : NULL;
            if (!w || !waiting_start(m, w, ca, E2E_NOT_SAID, now)) { // its channel only now (14.5.3.1)
                break;
            }
        }
        if ((bits(b, len, 19, 2) == 0) && addr) {
            c->talker = addr; // granted to the one addressed
        }
        int at = 24;
        if (bits(b, len, at++, 1)) {
            if (bits(b, len, at++, 1)) {
                at += 6;
            }
            if (bits(b, len, at++, 1)) {
                uint32_t tpti = bits(b, len, at, 2);
                at += 2;
                if ((tpti == 1) || (tpti == 2)) {
                    c->talker = bits(b, len, at, 24);
                }
            }
        }
        if (ca->present) {
            c->tn_mask = ca->tn_mask;
            c->channel_clear = true;
        }
        c->last_heard = now;
        break;
    }
    case 9: // D-TX CEASED (14.7.1.13)
        if (c->active && (c->call_id == call_id)) {
            c->talker = 0;
            c->last_heard = now;
        }
        break;
    case 6:                // D-RELEASE (14.7.1.9)
    case 4: {              // D-DISCONNECT
        tetra_waiting_t *w = waiting_find(m, call_id, 0, now);
        if (w) {
            w->used = false; // not answered
        }
        if (c->active && (c->call_id == call_id)) {
            memset(c, 0, sizeof(*c));
            c->carrier = TETRA_CARRIER_SAME;
            m->stats.releases++;
        }
        break;
    }
    default:
        break;
    }
}

// a TM-SDU (an LLC PDU) to the MAC address addr
static void tm_sdu(tetra_mac *m, const uint8_t *b, int len, uint32_t addr, const chan_alloc *ca, uint32_t now)
{
    uint32_t llc = bits(b, len, 0, 4);
    int at;
    switch (llc & 3) { // 21.2.1: 0 BL-ADATA (N(R), N(S)), 1 BL-DATA (N(S)), 2 BL-UDATA, 3 BL-ACK (N(R))
    case 0:
        at = 6;
        break;
    case 1:
    case 3:
        at = 5;
        break;
    default:
        at = 4;
        break;
    }
    if (llc >= 8) {
        return; // advanced link and others
    }
    if (llc & 4) {
        len -= 32; // the FCS
    }
    if ((len - at) < 8) {
        return;
    }
    if (bits(b, len, at, 3) == 2) { // 18.5.21: CMCE
        cmce(m, b + at + 3, len - at - 3, addr, ca, now);
    }
}

// the channel allocation element (21.5.2) at b[at]: its length (0: not understood)
static int chan_allocation(const uint8_t *b, int len, int at, chan_alloc *ca)
{
    int s = at;
    at += 2; // allocation type
    uint32_t ts = bits(b, len, at, 4);
    at += 4;
    uint32_t ud = bits(b, len, at, 2);
    at += 2 + 1 + 1; // up/downlink, CLCH permission, cell change
    uint16_t carrier = (uint16_t)bits(b, len, at, 12);
    at += 12;
    if (bits(b, len, at++, 1)) {
        at += 4 + 2 + 3 + 1; // band, offset, duplex spacing, reverse
    }
    uint32_t mon = bits(b, len, at, 2);
    at += 2;
    if (mon == 0) {
        at += 2; // frame 18 monitoring pattern
    }
    if (ud == 0) {
        return 0; // an augmented channel allocation (QAM): not followed
    }
    ca->present = true;
    // 0001: timeslot 4 ... 1111: all four (a bit map, timeslot 1 its MSB); 0000: the common control channel
    ca->tn_mask = (uint8_t)(((ts & 8) ? 1 : 0) | ((ts & 4) ? 2 : 0) | ((ts & 2) ? 4 : 0) | ((ts & 1) ? 8 : 0));
    ca->carrier = carrier;
    return at - s;
}

// the MAC PDUs of a block
void tetra_mac_block(tetra_mac *m, const uint8_t *b, int n, uint8_t tn, uint32_t now)
{
    int at = 0;
    while ((n - at) >= 16) {
        const uint8_t *p = b + at;
        int len = n - at;
        uint32_t type = bits(p, len, 0, 2);
        m->stats.pdus++;
        if (type == 0) { // MAC-RESOURCE (21.4.3.1)
            bool fill = bits(p, len, 2, 1) != 0;
            uint32_t enc = bits(p, len, 4, 2);
            uint32_t li = bits(p, len, 7, 6);
            uint32_t atype = bits(p, len, 13, 3);
            if (atype == 0) {
                return; // a null PDU: nothing after it
            }
            if (enc && m->call.active && (m->call.carrier == TETRA_CARRIER_SAME) && (m->call.tn_mask & (1u << tn))) {
                // a clear call's own signalling is clear: the channel could be another call's now (the release
                // missed), so not known to be clear until allocated again
                m->call.channel_clear = false;
            }
            static const uint8_t ALEN[8] = {0, 24, 10, 24, 24, 34, 30, 34};
            uint32_t addr = (atype == 2) ? 0 : bits(p, len, 16, 24);
            int h = 16 + ALEN[atype];
            if (bits(p, len, h++, 1)) {
                h += 4; // power control
            }
            if (bits(p, len, h++, 1)) {
                h += 8; // basic slot granting
            }
            chan_alloc ca = {0};
            if (bits(p, len, h++, 1)) {
                int cl = enc ? 0 : chan_allocation(p, len, h, &ca);
                if (cl == 0) {
                    return; // encrypted or not understood: the rest not to be found
                }
                h += cl;
            }
            int plen; // the PDU's length in bits
            bool frag_start = (li == 63);
            if (frag_start) {
                plen = len;
            } else if ((li >= 1) && (li <= 58)) {
                plen = (int)li * 8;
            } else {
                return; // reserved, QAM, the second half slot stolen (62: the next block's)
            }
            if (plen > len) {
                plen = len;
            }
            int sdu_end = plen;
            if (fill) {
                while ((sdu_end > h) && !(p[sdu_end - 1] & 1)) {
                    sdu_end--;
                }
                sdu_end--; // the 1
            }
            if (enc) {
                m->stats.encrypted++;
            }
            if (frag_start) {
                m->frag_on = true;
                m->frag_encrypted = (enc != 0);
                m->frag_addr = addr;
                m->frag_n = 0;
                for (int i = h; !enc && (i < sdu_end) && (m->frag_n < sizeof(m->frag)); i++) {
                    m->frag[m->frag_n++] = p[i];
                }
            } else if (enc) {
                // not readable
            } else if (sdu_end > h) {
                tm_sdu(m, p + h, sdu_end - h, addr, &ca, now);
            } else if (ca.present) { // a channel allocation alone: for the call, or one waiting for it
                if (m->call.active && (addr == m->call.called)) {
                    m->call.tn_mask = ca.tn_mask;
                    m->call.channel_clear = true;
                } else {
                    for (int i = 0; addr && (i < TETRA_WAITING); i++) {
                        tetra_waiting_t *w = &m->waiting[i];
                        if (w->used && (w->called == addr) && ((now - w->at) <= WAITING_TIMEOUT)) {
                            waiting_start(m, w, &ca, E2E_NOT_SAID, now);
                            break;
                        }
                    }
                }
            }
            at += plen;
        } else if (type == 1) { // MAC-FRAG / MAC-END
            bool end = bits(p, len, 2, 1) != 0;
            bool fill = bits(p, len, 3, 1) != 0;
            int h, plen;
            chan_alloc ca = {0};
            if (!end) {
                h = 4;
                plen = len;
            } else {
                uint32_t li = bits(p, len, 5, 6);
                h = 11;
                if (bits(p, len, h++, 1)) {
                    h += 8;
                }
                if (bits(p, len, h++, 1)) {
                    int cl = m->frag_encrypted ? 0 : chan_allocation(p, len, h, &ca);
                    if (cl == 0) {
                        m->frag_on = false;
                        return;
                    }
                    h += cl;
                }
                plen = ((li >= 1) && (li <= 58)) ? (int)li * 8 : len;
                if (plen > len) {
                    plen = len;
                }
            }
            int sdu_end = plen;
            if (fill) {
                while ((sdu_end > h) && !(p[sdu_end - 1] & 1)) {
                    sdu_end--;
                }
                sdu_end--;
            }
            if (m->frag_on && !m->frag_encrypted) {
                for (int i = h; (i < sdu_end) && (m->frag_n < sizeof(m->frag)); i++) {
                    m->frag[m->frag_n++] = p[i];
                }
                if (end) {
                    tm_sdu(m, m->frag, m->frag_n, m->frag_addr, &ca, now);
                }
            }
            if (end) {
                m->frag_on = false;
            }
            at += plen;
        } else {
            return; // broadcast (SYSINFO: tetra_phy.c), MAC-D-BLCK, U-plane signalling
        }
    }
}

void tetra_mac_speech(tetra_mac *m, uint8_t tn, const uint8_t a[137], uint32_t now)
{
    tetra_call_t *c = &m->call;
    if (c->active && (c->tn_mask & (1u << tn))) {
        c->last_heard = now;
        return;
    }
    if (!c->active) { // late entry: a call found by its speech, counted on each timeslot
        tetra_late_t *l = &m->late[tn & 3];
        int differ = 0;
        for (int i = 0; i < 137; i++) {
            differ += (a[i] != l->a[i]);
        }
        // tried every third frame (frame 18 none): at most 24 bursts apart; speech changes about half its bits
        if (((now - l->at) <= 28) && (differ >= 24)) {
            l->n++;
        } else {
            l->n = 1;
        }
        l->at = now;
        memcpy(l->a, a, sizeof(l->a));
        if (l->n < 3) {
            return;
        }
        memset(m->late, 0, sizeof(m->late));
        memset(c, 0, sizeof(*c));
        c->active = true;
        c->carrier = TETRA_CARRIER_SAME;
        c->tn_mask = (uint8_t)(1u << tn);
        c->encrypted = !m->aie_known || m->aie; // could be encrypted: never played
        c->last_heard = now;
    }
}

/* ---- direct mode (EN 300 396-3 clause 9) ---- */

enum {
    DM_SETUP = 8,
    DM_CONNECT_ACK = 12,
    DM_OCCUPIED = 13,
    DM_RELEASE = 14,
    DM_TX_CEASED = 15
};

// the addresses and message of a DMAC-SYNC (SCH/H) or DMAC-DATA PDU from its destination address type on (at), both the
// same from there
static void dm_message(tetra_mac *m, const uint8_t *b, int n, int at, uint32_t now)
{
    uint32_t dst = 0, src = 0;
    uint32_t type = bits(b, n, at, 2);
    at += 2;
    if (type != 2) {
        dst = bits(b, n, at, 24);
        at += 24;
    }
    type = bits(b, n, at, 2);
    at += 2;
    if (type != 2) {
        src = bits(b, n, at, 24);
        at += 24;
    }
    uint32_t mni = bits(b, n, at, 24);
    at += 24;
    uint32_t msg = bits(b, n, at, 5);
    at += 5;
    tetra_call_t *c = &m->call;
    if ((msg == DM_SETUP) || (msg == DM_CONNECT_ACK) || (msg == DM_OCCUPIED)) {
        // 21 bits of message dependent elements, the circuit mode type (4) from the 12th on, then the DM-SDU: the
        // end-to-end encryption flag first
        m->dm_mni = mni;
        if (bits(b, n, at + 11, 4) != 0) { // data (or a proprietary codec's speech): not followed, as on a cell
            memset(c, 0, sizeof(*c));
            c->carrier = TETRA_CARRIER_SAME;
            return;
        }
        if (!c->active || (c->talker != src) || (c->called != dst)) {
            memset(c, 0, sizeof(*c));
            m->stats.setups++;
        }
        c->active = true;
        c->setup_seen = true;
        c->called = dst;
        c->talker = src;
        c->carrier = TETRA_CARRIER_SAME;
        c->tn_mask = 0x0F; // the traffic in any slot the transmitter sends a normal burst in
        c->encrypted = bits(b, n, at + 21, 1) != 0;
        c->last_heard = now;
        m->dm_dcc = ((mni & 0x3F) << 24) | src;
        m->stats.cmce++;
    } else if (((msg == DM_TX_CEASED) || (msg == DM_RELEASE)) && c->active && (c->talker == src)) {
        memset(c, 0, sizeof(*c));
        c->carrier = TETRA_CARRIER_SAME;
        m->stats.releases++;
    }
}

void tetra_mac_dm_sync(tetra_mac *m, const uint8_t *s, const uint8_t *h, uint32_t now)
{
    if (!m->dmo) {
        m->dmo = true;
        memset(&m->call, 0, sizeof(m->call));
        m->dm_dcc = 0;
    }
    if (bits(s, 60, 4, 2) != 0) {
        return; // not a DMAC-SYNC (a repeater's or gateway's presence)
    }
    m->stats.pdus++;
    m->aie_known = true;
    m->aie = bits(s, 60, 19, 2) != 0; // air interface encryption state
    if (m->aie) {                     // encrypted: its addresses not read, nothing decoded
        tetra_call_t *c = &m->call;
        if (!c->active || !c->encrypted) {
            memset(c, 0, sizeof(*c));
            c->active = true;
            c->carrier = TETRA_CARRIER_SAME;
        }
        c->encrypted = true;
        c->last_heard = now;
        m->stats.encrypted++;
        return;
    }
    if (m->call.active) {
        m->call.last_heard = now;
    }
    if (!h) {
        return;
    }
    // SCH/H: repeater / gateway address (10), fill bits, fragmentation (then the count of SCH/F slots), countdown
    int at = 10 + 1;
    at += bits(h, 124, at, 1) ? 5 : 1;
    dm_message(m, h, 124, at + 2, now);
}

void tetra_mac_dm_block(tetra_mac *m, const uint8_t *b, int n, uint32_t now)
{
    // DMAC-DATA (type 00): fill, second half stolen, fragmentation, null PDU, countdown (2), encryption state (2)
    if ((bits(b, n, 0, 2) != 0) || bits(b, n, 5, 1) || (bits(b, n, 8, 2) != 0)) {
        return;
    }
    m->stats.pdus++;
    dm_message(m, b, n, 10, now);
}

uint8_t tetra_mac_traffic_mask(const tetra_mac *m, uint8_t fn)
{
    if (m->dmo && !m->call.active) {
        return 0; // no colour code without the call's signalling
    }
    if (m->call.active) {
        return (m->call.carrier == TETRA_CARRIER_SAME) ? m->call.tn_mask : 0; // on another carrier: not heard here
    }
    return (uint8_t)(2u << (fn % 3)); // one of timeslots 2 - 4 a frame, in turn (the MCCH on 1)
}

uint8_t tetra_mac_signal_mask(const tetra_mac *m)
{
    if (m->dmo) {
        return 0; // SCH/F: short data, not followed
    }
    if (m->call.active && (m->call.carrier == TETRA_CARRIER_SAME)) {
        return (uint8_t)(0x01 | m->call.tn_mask); // the MCCH, the call's FACCH
    }
    return 0x01;
}

bool tetra_mac_call_encrypted(const tetra_mac *m)
{
    const tetra_call_t *c = &m->call;
    if (!c->active) {
        return false;
    }
    return c->encrypted || !m->aie_known || (m->aie && !(c->channel_clear && c->service_clear));
}

bool tetra_mac_call_clear(const tetra_mac *m)
{
    return m->call.active && (m->call.carrier == TETRA_CARRIER_SAME) && !tetra_mac_call_encrypted(m);
}

void tetra_mac_tick(tetra_mac *m, uint32_t now, uint32_t timeout)
{
    tetra_call_t *c = &m->call;
    if (c->active && ((now - c->last_heard) > timeout)) {
        memset(c, 0, sizeof(*c));
        c->carrier = TETRA_CARRIER_SAME;
    }
}
