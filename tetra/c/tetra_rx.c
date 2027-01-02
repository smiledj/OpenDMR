// src/services/tetra_phy.c on the PC: a discriminator recording at 38.4 kHz (int16, little endian; tetra/py/tetra_tx.py
// disc) through the receiver in chunks of 256, as the radio's recording comes; what it decoded printed. The calls
// followed (tetra_mac.c); a call's speech decoded (tetra_codec.c) as on the radio (tetra_mac_call_clear(): never an
// encrypted one's, nor one that could be): into SPEECH (int16 at 8 kHz), its good slots' frames into FRAMES
// (A and B, 274 bytes a bit each, as tetra_tx.py --frames-out).
#include <stdio.h>
#include <stdlib.h>

#include "tetra_codec.h"
#include "tetra_mac.h"
#include "tetra_phy.h"

static tetra_phy phy;
static tetra_mac mac;
static tetra_acelp_t acelp;
static FILE *speech_out, *frames_out;
static uint32_t frames_good, frames_lost;
static bool call_shown;

static void on_signal(void *ctx, const uint8_t *b, int n, uint8_t tn)
{
    (void)ctx;
    if (phy.cell.dmo) {
        tetra_mac_dm_block(&mac, b, n, phy.clock);
        return;
    }
    tetra_mac_block(&mac, b, n, tn, phy.clock);
}

static void on_dm(void *ctx, const uint8_t *s, const uint8_t *h)
{
    (void)ctx;
    tetra_mac_dm_sync(&mac, s, h, phy.clock);
    phy.e30 = mac.dm_dcc;
    phy.cell.mcc = (uint16_t)(mac.dm_mni >> 14);
    phy.cell.mnc = (uint16_t)(mac.dm_mni & 0x3FFF);
    // the next burst may be the traffic's, before the next look at the masks
    phy.speech_mask = tetra_mac_traffic_mask(&mac, phy.fn);
    phy.signal_mask = tetra_mac_signal_mask(&mac);
}

static void on_speech(void *ctx, uint8_t tn, const uint8_t *a, const uint8_t *b, bool good)
{
    (void)ctx;
    if (good) {
        tetra_mac_speech(&mac, tn, a, phy.clock);
    }
    if (!tetra_mac_call_clear(&mac) || !(mac.call.tn_mask & (1u << tn))) {
        return;
    }
    if (good && frames_out) {
        fwrite(a, 1, TETRA_SPEECH_BITS, frames_out);
        fwrite(b, 1, TETRA_SPEECH_BITS, frames_out);
    }
    int16_t pcm[TETRA_SPEECH_SAMPLES];
    for (int k = 0; k < 2; k++) {
        tetra_acelp_decode(&acelp, k ? b : a, !good, pcm);
        if (speech_out) {
            fwrite(pcm, 2, TETRA_SPEECH_SAMPLES, speech_out);
        }
        if (good) {
            frames_good++;
        } else {
            frames_lost++;
        }
    }
}

static uint32_t group; // the only one wanted, as the radio's filter (0: all)

static bool wanted(uint32_t called, uint32_t talker)
{
    (void)talker;
    return called == group;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: tetra_rx FILE [CHUNK [SPEECH [FRAMES [GROUP]]]]\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        perror(argv[1]);
        return 2;
    }
    int chunk = (argc > 2) ? atoi(argv[2]) : 256;
    tetra_phy_init(&phy);
    tetra_mac_init(&mac);
    group = (argc > 5) ? (uint32_t)strtoul(argv[5], NULL, 10) : 0;
    mac.wanted = group ? wanted : NULL;
    tetra_acelp_init(&acelp);
    phy.on_signal = on_signal;
    phy.on_speech = on_speech;
    phy.on_dm = on_dm;
    speech_out = (argc > 3) ? fopen(argv[3], "wb") : NULL;
    frames_out = (argc > 4) ? fopen(argv[4], "wb") : NULL;
    static int16_t x[4096];
    size_t n;
    bool had_sync = false, had_sysinfo = false, encrypted_seen = false;
    uint32_t talker_seen = 0;
    uint16_t id_shown = 0;
    uint32_t samples = 0;
    while ((n = fread(x, 2, (size_t)chunk, f)) > 0) {
        tetra_phy_samples(&phy, x, (int)n);
        samples += (uint32_t)n;
        if (phy.cell.sync_valid && !had_sync) {
            had_sync = true;
            printf("sync at %.3f s\n", samples / 38400.0);
        }
        if (phy.cell.sysinfo_valid && !had_sysinfo) {
            had_sysinfo = true;
            printf("sysinfo at %.3f s\n", samples / 38400.0);
        }
        if (mac.dmo && !phy.cell.dmo) {
            tetra_mac_init(&mac); // a cell after direct mode: nothing of it kept, its encryption not known yet
            mac.wanted = group ? wanted : NULL;
        }
        if (phy.cell.sysinfo_valid) {
            tetra_mac_cell(&mac, phy.cell.main_carrier, phy.cell.bs_service);
        }
        tetra_mac_tick(&mac, phy.clock, 100); // 1.4 s
        phy.speech_mask = tetra_mac_traffic_mask(&mac, phy.fn);
        phy.signal_mask = tetra_mac_signal_mask(&mac);
        if (mac.call.active) {
            encrypted_seen = tetra_mac_call_encrypted(&mac);
        }
        if (mac.call.talker) {
            talker_seen = mac.call.talker;
        }
        if ((mac.call.active != call_shown) || (mac.call.active && (mac.call.call_id != id_shown))) {
            call_shown = mac.call.active;
            id_shown = mac.call.call_id;
            if (call_shown) {
                printf("call at %.3f s: id %u to %u from %u, timeslots 0x%X, %s%s\n", samples / 38400.0,
                       mac.call.call_id, mac.call.called, mac.call.talker, mac.call.tn_mask,
                       mac.call.setup_seen ? "set up" : "found by its speech",
                       tetra_mac_call_encrypted(&mac) ? ", encrypted" : "");
            } else {
                printf("call ended at %.3f s, talker was %u, %s\n", samples / 38400.0, talker_seen,
                       encrypted_seen ? "encrypted" : "clear");
            }
        }
    }
    if (speech_out) {
        fclose(speech_out);
    }
    if (frames_out) {
        fclose(frames_out);
    }
    fclose(f);
    const tetra_cell *c = &phy.cell;
    const tetra_stats *s = &phy.stats;
    printf("locked %d inverted %d tn %u fn %u mn %u\n", phy.locked, phy.inverted, phy.tn, phy.fn, phy.mn);
    printf("dmo %d\n", c->dmo);
    printf("mcc %u mnc %u cc %u system code %u sharing %u\n", c->mcc, c->mnc, c->colour_code, c->system_code,
           c->sharing_mode);
    printf("carrier %u band %u offset %u duplex %u reverse %u la %u class 0x%04X service 0x%03X hyperframe %u\n",
           c->main_carrier, c->band, c->offset, c->duplex, c->reverse, c->location_area, c->subscriber_class,
           c->bs_service, c->hyperframe);
    printf("bursts %u sync %u/%u sysinfo %u schhd %u bad %u hunts %u lost %u train errs %u/%u\n", s->bursts,
           s->sync_ok, s->sync_bursts, s->sysinfo_ok, s->schhd_ok, s->schhd_bad, s->hunts, s->lost, s->train_errs,
           s->train_syms);
    printf("schf %u speech %u bad %u frames good %u lost %u mac pdus %u cmce %u setups %u releases %u\n", s->schf_ok,
           s->speech_ok, s->speech_bad, frames_good, frames_lost, mac.stats.pdus, mac.stats.cmce, mac.stats.setups,
           mac.stats.releases);
    return 0;
}
