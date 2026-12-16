/*
 * Host test of the P25 detail line logic of the dual watch screen (src/app/dual_watch.c tg_name() and draw_panel()'s
 * P25 branch): the CC / HOLD by the NAC, the talk group, and its name when a call is received. The code is copied from
 * dual_watch.c instead of included: the screen pulls in the whole UI (widgets, fonts, graphics, the framebuffer).
 *
 *   python -m pytest tests/firmware/test_p25_dw_detail.py
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---- stubs of what the code under test calls ---- */

#define CODEPLUG_CALL_GROUP     0
#define CODEPLUG_NAME_LENGTH    16
#define CODEPLUG_P25_NAC_MAX    0xFFF
#define CODEPLUG_P25_NAC_RX_ANY 0xF7E
#define LAST_HEARD_TEXT_SIZE    32
#define TEXT_TG                 42 // just a unique value for the check below

typedef struct {
    char     name[CODEPLUG_NAME_LENGTH];
    uint32_t id;
    uint8_t  call_type;
    int      index;
} codeplug_contact_t;

typedef enum {
    CODEPLUG_MODE_DMR = 0,
    CODEPLUG_MODE_P25 = 4,
} codeplug_mode_t;

typedef struct {
    char             name[CODEPLUG_NAME_LENGTH];
    uint32_t         rx_freq;
    codeplug_mode_t  mode;
    uint8_t          flag3;
    uint8_t          unused2;
    uint8_t          tx_colour;
} codeplug_channel_t;

#define CODEPLUG_FLAG3_P25_TRUNK 0x01

static inline bool codeplug_channel_p25_trunk(const codeplug_channel_t *channel)
{
    return (channel->mode == CODEPLUG_MODE_P25) && (channel->flag3 & CODEPLUG_FLAG3_P25_TRUNK);
}

static inline uint16_t codeplug_p25_nac(const codeplug_channel_t *channel)
{
    if ((channel->unused2 & 0xF0) != 0xA0) {
        return 0x293;
    }
    return (uint16_t)(((channel->unused2 & 0x0F) << 8) | channel->tx_colour);
}

typedef struct {
    bool     active;
    uint16_t nac;
    uint16_t tgid;
    uint32_t src;
    bool     src_known;
    uint32_t dst;
    uint8_t  lco;
    uint32_t voice_freq;
} p25_call_t;
/* ---- mocks of the firmware's functions (the test sets them before each call) ---- */

static bool                mock_control_heard;
static uint16_t            mock_held_group;
static uint16_t            mock_shown_nac;
static const char         *mock_text_tg;
static int                 mock_contact_index;
static bool                mock_contact_found;
static codeplug_contact_t  mock_contact;
static p25_call_t          mock_p25_call;
static bool                mock_p25_frame_return;

bool p25_radio_control_heard(void) { return mock_control_heard; }
uint16_t p25_radio_held_group(void) { return mock_held_group; }
uint16_t p25_radio_shown_nac(uint16_t nac) { (void)nac; return mock_shown_nac; }
bool frame_p25_call(p25_call_t *out) { *out = mock_p25_call; return mock_p25_frame_return; }

int codeplug_contact_find(uint32_t id, int call_type, int timeslot)
{
    (void)id; (void)call_type; (void)timeslot;
    return mock_contact_index;
}

bool codeplug_get_contact(int index, codeplug_contact_t *contact)
{
    (void)index;
    if (mock_contact_found) *contact = mock_contact;
    return mock_contact_found;
}

void codeplug_text_name(const char *name, int length, char *out, size_t out_size)
{
    size_t n = 0;

    while ((n < (size_t)length) && (name[n] != 0) && (name[n] != (char)0xFF) && ((n + 1) < out_size)) {
        out[n] = name[n];
        n++;
    }
    out[n] = 0;
}

void codeplug_text_nac(uint16_t nac, char *out, size_t out_size)
{
    if ((nac == CODEPLUG_P25_NAC_RX_ANY) || (nac == 0xF7F)) {
        snprintf(out, out_size, "NAC All");
    } else {
        snprintf(out, out_size, "NAC %03X", nac);
    }
}

static const char *text(int id)
{
    return (id == TEXT_TG && mock_text_tg) ? mock_text_tg : (id == TEXT_TG ? "TG" : "?");
}

/* ---- the code under test (copied from src/app/dual_watch.c, identical) ---- */

// A talk group's name: its group call contact's, else ""
static void tg_name(uint32_t tg, char *out, size_t size)
{
    codeplug_contact_t contact;
    int index = codeplug_contact_find(tg, CODEPLUG_CALL_GROUP, 0);

    out[0] = '\0';
    if ((index > 0) && codeplug_get_contact(index, &contact)) {
        codeplug_text_name(contact.name, CODEPLUG_NAME_LENGTH, out, size);
    }
}

// The P25 detail line logic from dual_watch.c draw_panel(), with a receiving and tg argument instead of the full
// path and state. Fills detail the same way (up to size - 1).
static void p25_detail_line(bool receiving, uint32_t talk_group, const codeplug_channel_t *ch, char *detail,
                             size_t size)
{
    char nac[12];
    p25_call_t p25_call;
    uint32_t tg = talk_group & 0xFFFF;

    if (receiving && frame_p25_call(&p25_call) && (p25_call.tgid != 0)) {
        char name[LAST_HEARD_TEXT_SIZE];

        tg_name(p25_call.tgid, name, sizeof(name));
        if (name[0]) {
            snprintf(detail, size, "%s", name);
        } else {
            snprintf(detail, size, "%s %lu", text(TEXT_TG), (unsigned long)p25_call.tgid);
        }
    } else {
        codeplug_text_nac(p25_radio_shown_nac(codeplug_p25_nac(ch)), nac, sizeof(nac));
        snprintf(detail, size, "%s%s  TG %lu",
                 (p25_radio_held_group() != 0) ? "HOLD  " : (p25_radio_control_heard() ? "CC  " : ""), nac,
                 (unsigned long)tg);
    }
}

/* ---- S meter logic from dual_watch.c (simplified: just the condition) ---- */

static bool p25_meter_open(bool receiving, bool is_current, const codeplug_channel_t *ch)
{
    return (receiving
            || (codeplug_channel_p25_trunk(ch) && (ch->mode == CODEPLUG_MODE_P25) && is_current));
}

/* ---- tests ---- */

static int failures;

static void check(const char *what, const char *expected, const char *got)
{
    if (strcmp(expected, got) != 0) {
        printf("FAIL %s: expected \"%s\", got \"%s\"\n", what, expected, got);
        failures++;
    }
}

static void check_bool(const char *what, bool expected, bool got)
{
    if (expected != got) {
        printf("FAIL %s: expected %s, got %s\n", what, expected ? "true" : "false", got ? "true" : "false");
        failures++;
    }
}

int main(void)
{
    char detail[32];
    codeplug_channel_t ch = {.mode = CODEPLUG_MODE_P25, .unused2 = 0xA0, .tx_colour = 0x93, .flag3 = 0};

    /* ---- tg_name() ---- */

    // no contact found
    mock_contact_index = 0;
    mock_contact_found = false;
    tg_name(123, detail, sizeof(detail));
    check("tg_name none", "", detail);

    // contact found with ASCII name
    mock_contact_index = 5;
    mock_contact_found = true;
    memset(&mock_contact, 0, sizeof(mock_contact));
    memcpy(mock_contact.name, "Local", 5);
    tg_name(123, detail, sizeof(detail));
    check("tg_name found", "Local", detail);

    /* ---- p25_detail_line: idle (no call received) ---- */

    mock_control_heard = false;
    mock_held_group = 0;
    mock_shown_nac = 0x293;

    // trunk off, NAC shown
    p25_detail_line(false, 1, &ch, detail, sizeof(detail));
    check("idle trunk off", "NAC 293  TG 1", detail);

    // CC heard
    mock_control_heard = true;
    p25_detail_line(false, 1, &ch, detail, sizeof(detail));
    check("idle CC heard", "CC  NAC 293  TG 1", detail);

    // HOLD active (overrides CC)
    mock_held_group = 42;
    p25_detail_line(false, 1, &ch, detail, sizeof(detail));
    check("idle HOLD", "HOLD  NAC 293  TG 1", detail);

    // HOLD off, CC off
    mock_control_heard = false;
    mock_held_group = 0;

    // different TG
    p25_detail_line(false, 65535, &ch, detail, sizeof(detail));
    check("idle TG 65535", "NAC 293  TG 65535", detail);

    // NAC All
    mock_shown_nac = CODEPLUG_P25_NAC_RX_ANY;
    p25_detail_line(false, 1, &ch, detail, sizeof(detail));
    check("idle NAC All", "NAC All  TG 1", detail);

    /* ---- p25_detail_line: receiving a call ---- */

    mock_shown_nac = 0x293;

    // receiving, call has tgid, not in contacts
    mock_p25_frame_return = true;
    memset(&mock_p25_call, 0, sizeof(mock_p25_call));
    mock_p25_call.tgid = 99;
    mock_contact_index = 0;
    mock_contact_found = false;
    p25_detail_line(true, 1, &ch, detail, sizeof(detail));
    check("receiving TG 99 no name", "TG 99", detail);

    // receiving, call has tgid, found in contacts
    mock_contact_index = 3;
    mock_contact_found = true;
    memset(&mock_contact, 0, sizeof(mock_contact));
    memcpy(mock_contact.name, "Fire", 4);
    p25_detail_line(true, 1, &ch, detail, sizeof(detail));
    check("receiving TG found", "Fire", detail);

    // receiving but tgid is 0: falls back to idle line
    mock_p25_call.tgid = 0;
    p25_detail_line(true, 1, &ch, detail, sizeof(detail));
    check("receiving tgid 0", "NAC 293  TG 1", detail);

    // no frame_p25_call: falls back to idle
    mock_p25_frame_return = false;
    p25_detail_line(true, 1, &ch, detail, sizeof(detail));
    check("no frame, receiving flag", "NAC 293  TG 1", detail);

    /* ---- p25_meter_open (S meter) ---- */

    codeplug_channel_t p25_trunk_ch = {.mode = CODEPLUG_MODE_P25, .flag3 = CODEPLUG_FLAG3_P25_TRUNK};
    codeplug_channel_t p25_plain_ch  = {.mode = CODEPLUG_MODE_P25, .flag3 = 0};
    codeplug_channel_t dmr_ch        = {.mode = CODEPLUG_MODE_DMR, .flag3 = 0};

    // receiving always shows the meter
    check_bool("meter receiving P25 trunk", true, p25_meter_open(true, true, &p25_trunk_ch));
    check_bool("meter receiving DMR", true, p25_meter_open(true, true, &dmr_ch));

    // not receiving, P25 trunk on current path: meter open
    check_bool("meter idle P25 trunk current", true, p25_meter_open(false, true, &p25_trunk_ch));

    // not receiving, P25 trunk on other path: meter closed
    check_bool("meter idle P25 trunk other path", false, p25_meter_open(false, false, &p25_trunk_ch));

    // not receiving, plain P25: meter closed
    check_bool("meter idle plain P25", false, p25_meter_open(false, true, &p25_plain_ch));

    // not receiving, DMR: meter closed
    check_bool("meter idle DMR", false, p25_meter_open(false, true, &dmr_ch));

    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    printf("ok\n");
    return 0;
}

