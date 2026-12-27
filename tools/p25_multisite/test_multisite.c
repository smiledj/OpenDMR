/*
 * P25 Multisite (src/services/p25_radio.c) on the PC: the neighbour sites of a control channel, a site picked from the
 * screens, its calls and the way back. The radio task's part (radio.c, radio_rx.c p25_follow_apply()) is a stub here:
 * one request at a time, the newest wins, a retune to the frequency it is on does nothing.
 *
 *   python -m pytest tests/firmware/test_p25_multisite.py
 */

#include <stdio.h>

#include "p25_radio.c"

/* ---- the radio task ---- */
static uint32_t tuned, asked; // 10 Hz; asked: 0 none
static codeplug_channel_t channel;
static TickType_t ticks;
static bool receiver_on;

uint32_t radio_rx_frequency(void) { return channel.rx_freq; }
bool radio_get_channel(codeplug_channel_t *out) { *out = channel; return true; }
bool radio_p25_follow_allowed(void) { return codeplug_channel_p25_trunk(&channel); }
bool radio_p25_follow_frequency(uint32_t frequency)
{
    if (!receiver_on || !radio_p25_follow_allowed()) {
        return false;
    }
    asked = frequency;
    return true;
}
static void radio_task_pass(void)
{
    uint32_t to = asked;
    asked = 0;
    if ((to != 0) && (to != tuned)) {
        tuned = to;
        p25_radio_rx_retuned();
    }
}

/* ---- what p25_radio.c calls ---- */
TickType_t xTaskGetTickCount(void) { return ticks; }
void vTaskDelay(const TickType_t t) { ticks += t; }
uint32_t systime_get_us(void) { return ticks * 1000u; }
bool codeplug_frequency_is_valid(uint32_t f) { return (f >= 13600000) && (f <= 48000000); }
int codeplug_rx_group_contact(int group, int position) { (void)group; (void)position; return 0; }
bool codeplug_get_contact(int index, codeplug_contact_t *out) { (void)index; (void)out; return false; }
uint32_t codeplug_get_dmr_id(void) { return 1234567; }
uint32_t extra_options_p25_hang_ms(void) { return 400; }
bool p25_lockouts_has(uint16_t tg) { (void)tg; return false; }
bool dmr_ids_lookup_for(uint8_t mode) { (void)mode; return false; }
static int events;
bool ui_post(const ui_event_t *ev) { (void)ev; events++; return true; }
bool afrx_start(const afrx_ops_t *o) { (void)o; receiver_on = true; return true; }
void afrx_stop(void) { receiver_on = false; }
bool afrx_running(const afrx_ops_t *o) { (void)o; return receiver_on; }
static int16_t voice_frame[IMBE_N];
int16_t *voice_play_frame(void) { return voice_frame; }
void voice_play_put(void) {}
void voice_play_end(void) {}
void voice_play_prepare(void) {}
void afrx_ptt(bool on) { (void)on; }
bool afrx_transmitting(void) { return false; }
void radio_eco_activity(void) {}
settings_t settings;
void p25_demod_init(p25_demod *d, p25_demod_cb fn, void *ctx) { (void)d; (void)fn; (void)ctx; }
void p25_demod_samples(p25_demod *d, const int16_t *x, int n) { (void)d; (void)x; (void)n; }
void last_heard_add(uint32_t id, uint32_t tg, uint8_t ts, const char *t) { (void)id; (void)tg; (void)ts; (void)t; }

/* ---- the test ---- */
static int failures, checks;
#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        checks++;                                                                                                     \
        if (!(cond)) {                                                                                                \
            failures++;                                                                                               \
            printf("  FAIL: ");                                                                                       \
            printf(__VA_ARGS__);                                                                                      \
            printf("\n");                                                                                             \
        }                                                                                                             \
    } while (0)

#define HOME 45100000u  // channel 0-0
#define NEXT 45200000u  // channel 0-80, 12.5 kHz steps
#define VOICE 45150000u // channel 0-40

static void passes(int n)
{
    for (int i = 0; i < n; i++) {
        ticks += pdMS_TO_TICKS(5);
        radio_task_pass();
        int16_t none[1] = {0};
        ops.samples(none, 0);
        ops.poll();
    }
}

static void block(uint8_t opcode, const uint8_t payload[8])
{
    p25_frame f;
    memset(&f, 0, sizeof(f));
    f.ntsbk = 1;
    f.tsbk[0].ok = 1;
    f.tsbk[0].opcode = opcode;
    memcpy(f.tsbk[0].payload, payload, 8);
    tsdu(&f);
}
static void iden_up(void) // identifier 0: 451 MHz, 12.5 kHz
{
    uint32_t base = 451000000u / 5;
    block(0x3D, (const uint8_t[8]){0x00, 0, 0, 100, base >> 24, base >> 16, base >> 8, base});
}
static void site(uint8_t opcode, uint8_t rfss, uint8_t number, uint16_t ch)
{
    block(opcode, (const uint8_t[8]){0, 0x01, 0x23, rfss, number, ch >> 8, ch, 0});
}
static void grant(void)
{
    block(0x00, (const uint8_t[8]){0, 0, 40, 0, 1, 0, 0, 77});
}

// a channel set as the screens and the radio task do it: tx_target_apply(), then the radio task
static void set_channel(uint8_t flag3)
{
    if (receiver_on) {
        p25_radio_stop();
    }
    memset(&channel, 0, sizeof(channel));
    channel.mode = CODEPLUG_MODE_P25;
    channel.flag3 = flag3;
    channel.rx_freq = HOME;
    p25_radio_set_target(codeplug_channel_p25_rx_nac(&channel), 1);
    p25_radio_set_multisite(codeplug_channel_p25_multisite(&channel));
    tuned = HOME;
    asked = 0;
    p25_radio_start();
}
static void multisite_channel(void)
{
    set_channel(CODEPLUG_FLAG3_P25_TRUNK | CODEPLUG_FLAG3_P25_MULTISITE);
    iden_up();
    site(0x3A, 1, 1, 0);
    site(0x3C, 1, 2, 80);
    passes(1);
}
static int index_of(uint8_t number)
{
    p25_site_view_t s;
    for (int i = 0; p25_radio_site_get(i, &s); i++) {
        if (s.site == number) {
            return i;
        }
    }
    return -1;
}

int main(void)
{
    uint8_t rfss, number;

    printf("a site heard before the band plan\n");
    set_channel(CODEPLUG_FLAG3_P25_TRUNK | CODEPLUG_FLAG3_P25_MULTISITE);
    site(0x3C, 1, 2, 80);
    p25_site_view_t early = {0};
    CHECK(p25_radio_site_get(0, &early) && (p25_radio_site_frequency(early.channel) == 0), "not listed without it");
    CHECK(!p25_radio_site_select(0), "picked without a frequency");
    iden_up();
    CHECK(p25_radio_site_frequency(early.channel) == NEXT, "%lu", (unsigned long)p25_radio_site_frequency(early.channel));

    printf("a channel just chosen after one without trunking\n");
    set_channel(0);
    multisite_channel();
    CHECK(p25_radio_sites_count() == 2, "%d sites, want 2", p25_radio_sites_count());

    printf("a neighbour site picked, a call there and back\n");
    multisite_channel();
    CHECK(p25_radio_site_select(index_of(2)), "refused");
    passes(3);
    CHECK(tuned == NEXT, "on %lu", (unsigned long)tuned);
    CHECK(p25_radio_shown_frequency(&channel) == NEXT, "shows %lu", (unsigned long)p25_radio_shown_frequency(&channel));
    CHECK(!p25_radio_site_current(&rfss, &number), "still shows site %u before the new one says its own", number);
    CHECK(p25_radio_neighbour_site(), "not shown as a neighbour");
    site(0x3A, 1, 2, 80);
    CHECK(p25_radio_site_current(&rfss, &number) && (rfss == 1) && (number == 2), "not the new site's number");
    grant();
    passes(3);
    CHECK(tuned == VOICE, "a grant there not followed: %lu", (unsigned long)tuned);
    passes(200);
    CHECK((tuned == NEXT) && !following_call, "after the call on %lu, want the site's", (unsigned long)tuned);

    printf("a site picked during a call\n");
    for (int voice = 0; voice < 2; voice++) {
        multisite_channel();
        grant();
        passes(3);
        if (voice) {
            call_begin();
        }
        CHECK(p25_radio_site_select(index_of(2)), "refused");
        passes(200);
        CHECK(tuned == NEXT, "voice %d: ends on %lu, want the picked site's", voice, (unsigned long)tuned);
        CHECK(!following_call && !call.active, "voice %d: the call still on", voice);
    }

    printf("a site picked, a grant of the old site before the radio moved\n");
    multisite_channel();
    CHECK(p25_radio_site_select(index_of(2)), "refused");
    grant();
    passes(200);
    CHECK(tuned == NEXT, "ends on %lu, want the picked site's", (unsigned long)tuned);

    printf("the site it is on picked\n");
    multisite_channel();
    CHECK(p25_radio_site_select(index_of(1)), "refused");
    passes(3);
    grant();
    passes(200);
    CHECK(tuned == HOME, "on %lu", (unsigned long)tuned);
    CHECK(!p25_radio_neighbour_site(), "its own site shown as a neighbour");

    printf("another channel after a neighbour site\n");
    multisite_channel();
    CHECK(p25_radio_site_select(index_of(2)), "refused");
    passes(3);
    p25_radio_stop(); // as tune_channel() does; an FM channel has no p25_radio_start()
    channel.mode = CODEPLUG_MODE_FM;
    channel.rx_freq = 14652000;
    CHECK(p25_radio_shown_frequency(&channel) == 14652000, "the FM channel shows %lu", (unsigned long)p25_radio_shown_frequency(&channel));

    printf("Multisite off: nothing listed, nothing picked, the channel's own frequency\n");
    set_channel(CODEPLUG_FLAG3_P25_TRUNK);
    iden_up();
    site(0x3C, 1, 2, 80);
    CHECK(p25_radio_sites_count() == 0, "sites listed");
    CHECK(!p25_radio_site_select(0), "a site picked");
    grant();
    passes(3);
    CHECK(tuned == VOICE, "a grant not followed");
    passes(200);
    CHECK((tuned == HOME) && (p25_radio_shown_frequency(&channel) == HOME), "on %lu", (unsigned long)tuned);

    printf("p25 multisite: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
