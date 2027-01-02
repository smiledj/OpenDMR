// The speaker behind a hotspot (src/services/m17_core.c): a call as MMDVMHost sends one from the network, its own
// callsign as the source and, for six stream frames of 46, the speaker's in the META (extended callsign data)
//   gcc -Isrc/services -o m17_originator_test m17/c/m17_originator_test.c src/services/m17_core.c src/services/crc.c
#include <stdio.h>
#include <string.h>

#include "crc.h"
#include "m17_core.h"

#define FRAMES 100
#define META_FROM 42 // the first stream frame with the speaker's callsign (its LICH chunk 0)

static int failures;
static uint8_t plain[M17_LSF_BYTES], speaker[M17_LSF_BYTES];

static void check(int ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}

static void set_meta(uint8_t *lsf, unsigned type, const char *callsign)
{
    uint8_t other[M17_LSF_BYTES];

    m17_lsf_make(other, "", callsign, 0);
    lsf[13] = (uint8_t)((lsf[13] & ~0x60) | (type << 5));
    memcpy(lsf + 14, other + 6, 6); // callsign field 1
    uint16_t crc = crc16(&CRC16_M17, lsf, M17_LSF_BYTES - 2);
    lsf[28] = (uint8_t)(crc >> 8);
    lsf[29] = (uint8_t)crc;
}

// the call from stream frame from on (0: from its LSF): the frame that brought the speaker's callsign, -1: none
static int run(int from, int bad_chunk)
{
    static m17_rx r;
    uint8_t f[M17_FRAME_DIBITS], voice[M17_STREAM_BYTES] = {0};
    int found = -1;

    m17_rx_init(&r);
    if (from == 0) {
        m17_tx_lsf(plain, f);
        for (int i = 0; i < M17_FRAME_DIBITS; i++) {
            m17_rx_dibit(&r, f[i]);
        }
    }
    for (int n = from; n < FRAMES; n++) {
        int k = n % 48; // the speaker's again every 48 frames (a multiple of the LICH's 6)

        m17_tx_stream(((k >= META_FROM) && (k < (META_FROM + 6))) ? speaker : plain, (uint16_t)n, false, voice, f);
        for (int i = 0; i < M17_FRAME_DIBITS; i++) {
            uint8_t d = ((n == bad_chunk) && (i >= 8)) ? M17_DIBIT_ERASED : f[i];

            if ((m17_rx_dibit(&r, d) == M17_RX_STREAM) && r.lsf_valid) {
                char who[10];

                r.lsf_valid = false;
                if (m17_lsf_originator(r.lsf, who) && !strcmp(who, "BG8AM") && (found < 0)) {
                    found = n;
                }
            }
        }
    }
    return found;
}

int main(void)
{
    char who[10];

    m17_lsf_make(plain, "", "VA3BPF", 0);
    memcpy(speaker, plain, sizeof(speaker));
    set_meta(speaker, 2, "BG8AM");
    check(!m17_lsf_originator(plain, who), "a direct call has no other speaker");
    check(m17_lsf_originator(speaker, who) && !strcmp(who, "BG8AM"), "the speaker in the META");
    check(m17_lsf_voice(speaker), "still voice");

    uint8_t other[M17_LSF_BYTES];

    memcpy(other, plain, sizeof(other));
    set_meta(other, 1, "BG8AM");
    check(!m17_lsf_originator(other, who), "a META of another type (position)");
    memcpy(other, speaker, sizeof(other));
    memset(other + 14, 0, 6);
    check(!m17_lsf_originator(other, who), "an empty callsign field");
    memcpy(other, speaker, sizeof(other));
    other[13] |= 0x08;
    check(!m17_lsf_originator(other, who), "encrypted: the META is not callsigns");

    check(run(0, -1) == (META_FROM + 5), "found in a call heard from its start");
    for (int from = 1; from <= 6; from++) { // the LICH joined at each of its chunks
        check(run(from, -1) == (META_FROM + 5), "found in a call joined late");
    }
    check(run(0, META_FROM + 2) == (48 + META_FROM + 5), "a chunk lost: found the next time");
    printf("%d failures\n", failures);
    return failures != 0;
}
