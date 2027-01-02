// The SSTV images in the data flash (src/services/sstv_store.c, #778) on a simulated flash: images received one after
// another until the area is full and on, the oldest going first; the image to send never touched; a false start, a
// power cut, an image of the firmware before. Each record carries its image's tag: every image listed must still hold
// all of its own.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "flash.h"
#include "flashsim.h"
#include "sstv_store.h"

#define CHECK(c) do { if (!(c)) { if (failed++ < 20) { printf("%s:%d (step %d): %s\n", __FILE__, __LINE__, step, #c); } } } while (0)
#define WINDOW(a) (flashsim_memory + FLASH_WINDOW_BASE + (a))

static int failed;
static int step; // the received images' count, for the failures
static uint32_t tags[4096]; // by the image's number
static sstv_store_image list[SSTV_STORE_IMAGES];

static void fill(uint8_t *record, uint32_t size, uint32_t tag, int frame)
{
    for (uint32_t i = 0; i < size; i++) {
        record[i] = (uint8_t)((tag * 31u) + ((uint32_t)frame * 7u) + i);
    }
}

// An image received: its first frames frames (0: all), its end mark (end < 0: none, cut); returns its address
static uint32_t receive(sstv_mode mode, int frames, int end, uint32_t tag)
{
    static uint8_t record[SSTV_RECORD_MAX];
    const sstv_mode_info *m = sstv_mode_get(mode);
    sstv_store_writer w;
    sstv_slot_info info;

    step = (int)tag;
    frames = (frames == 0) ? (int)sstv_frames(m) : frames;
    CHECK(sstv_store_begin(&w, mode, 1000 + tag, 14550000, -5));
    for (int k = 0; k < frames; k++) {
        fill(record, m->record, tag, k);
        CHECK(sstv_store_put(&w, k, record));
    }
    if (end >= 0) {
        CHECK(sstv_store_end(&w, (uint8_t)end));
    }
    CHECK(sstv_store_info(w.base, &info) && (info.written == frames) && (info.mode == mode) &&
          (info.time == 1000 + tag) && (info.offset == -5));
    tags[info.number] = tag;
    CHECK(w.base != SSTV_STORE_TX);
    return w.base;
}

// The list: every image whole with its own records, in order, none in another; returns how many
static int check_list(void)
{
    static uint8_t record[SSTV_RECORD_MAX];
    static uint8_t want[SSTV_RECORD_MAX];
    static uint8_t used[512];
    sstv_slot_info info;
    uint32_t newest;
    int n = sstv_store_list(list);

    memset(used, 0, sizeof(used));
    CHECK(sstv_store_newest(&newest) == n);
    CHECK(newest == ((n > 0) ? list[0].base : 0));
    if (sstv_store_info(SSTV_STORE_TX, &info)) {
        const sstv_mode_info *m = sstv_mode_get(info.mode);
        for (uint32_t s = 0; s <= (info.frames * m->record + 4095u) / 4096u; s++) {
            used[256 + s] = 1;
        }
    }
    for (int i = 0; i < n; i++) {
        CHECK((i == 0) || (list[i].number < list[i - 1].number));
        CHECK(sstv_store_info(list[i].base, &info) && (info.number == list[i].number));
        const sstv_mode_info *m = sstv_mode_get(info.mode);
        uint32_t first = (list[i].base - SSTV_STORE_BASE) / 4096u;
        for (uint32_t s = 0; s <= (info.written * m->record + 4095u) / 4096u; s++) {
            CHECK((first + s < 511) && !used[first + s]);
            used[first + s] = 1;
        }
        for (int k = 0; k < info.written; k++) {
            fill(want, m->record, tags[info.number], k);
            CHECK(sstv_store_record(list[i].base, m, k, record) && (memcmp(record, want, m->record) == 0));
        }
    }
    return n;
}

static bool listed(uint32_t tag)
{
    int n = sstv_store_list(list);
    for (int i = 0; i < n; i++) {
        if (tags[list[i].number] == tag) {
            return true;
        }
    }
    return false;
}

// The image to send as the CPS writes it: its header's sector blanked first, written last
static void write_tx(sstv_mode mode)
{
    const sstv_mode_info *m = sstv_mode_get(mode);
    uint32_t frames = sstv_frames(m);
    uint8_t *at = WINDOW(SSTV_STORE_TX);
    uint16_t head[4] = {m->cols, m->lines, (uint16_t)frames, m->record};

    memset(at, 0xFF, 4096);
    memset(at + 4096, 0x77, (frames * m->record + 4095u) / 4096u * 4096u);
    memset(at, 0, 256 + frames);
    memcpy(at, "SSTV\x01", 5);
    at[5] = m->vis;
    memcpy(at + 8, head, sizeof(head));
    at[1024] = 0;
}

static void check_tx(sstv_mode mode)
{
    const sstv_mode_info *m = sstv_mode_get(mode);
    sstv_slot_info info;
    CHECK(sstv_store_info(SSTV_STORE_TX, &info) && (info.mode == mode) && (info.written == info.frames));
    for (uint32_t i = 0; i < sstv_frames(m) * m->record; i++) {
        if (WINDOW(SSTV_STORE_TX + 4096)[i] != 0x77) {
            CHECK(!"the image to send written over");
            break;
        }
    }
}

static void start(void)
{
    flashsim_reset();
    CHECK(check_list() == 0);
}

static void test_fill(sstv_mode mode, int fit)
{
    start();
    for (int i = 1; i <= 3 * fit; i++) {
        receive(mode, 0, SSTV_END_COMPLETE, (uint32_t)i);
        CHECK(check_list() == ((i < fit) ? i : fit)); // full: the oldest replaced, one for one
        CHECK(tags[list[0].number] == (uint32_t)i);
        CHECK(!listed((uint32_t)(i - fit)));
    }
}

static void test_tx(void)
{
    start();
    write_tx(SSTV_PD120); // sectors 256 - 411
    for (uint32_t i = 1; i <= 40; i++) {
        receive(SSTV_ROBOT36, 0, SSTV_END_COMPLETE, i);
        CHECK(check_list() == ((i < 11) ? (int)i : 11)); // 8 before it, 3 behind
        check_tx(SSTV_PD120);
    }
    receive(SSTV_PD290, 0, SSTV_END_COMPLETE, 41); // as long as it gets: the part before it
    CHECK(listed(41));
    CHECK(check_list() == 4);
    check_tx(SSTV_PD120);
    // written onto a full area: those it reaches into are gone, also once it is deleted and another is received
    start();
    for (uint32_t i = 1; i <= 17; i++) {
        receive(SSTV_ROBOT36, 0, SSTV_END_COMPLETE, i);
    }
    write_tx(SSTV_PD120);
    CHECK(check_list() == 11);
    receive(SSTV_ROBOT36, 0, SSTV_END_COMPLETE, 18);
    check_tx(SSTV_PD120);
    CHECK(sstv_store_delete(SSTV_STORE_TX));
    CHECK(check_list() == 11);
}

static void test_short(void)
{
    start();
    for (uint32_t i = 1; i <= 17; i++) {
        receive(SSTV_ROBOT36, 0, SSTV_END_COMPLETE, i);
    }
    for (uint32_t i = 0; i < 20; i++) { // false starts on a full area: one image lost, not twenty
        receive((i & 1) ? SSTV_ROBOT36 : SSTV_PD290, SSTV_STORE_SHOWN - 1, SSTV_END_EARLY, 100 + i);
    }
    CHECK(check_list() >= 14);
    CHECK(listed(17) && listed(5) && !listed(119));
    receive(SSTV_PD120, 20, SSTV_END_EARLY, 200); // a short one: kept, few lost for it
    CHECK(check_list() >= 14);
    CHECK(listed(200) && listed(17));
    // a power cut while one comes: what was there stays, itself too
    receive(SSTV_ROBOT36, 100, -1, 300);
    check_list();
    CHECK(listed(300) && listed(17));
    // any one deleted: the others stay, the next takes its place
    int n = check_list();
    uint32_t gone = list[3].base;
    uint32_t tag = tags[list[3].number];
    CHECK(sstv_store_delete(gone) && !listed(tag));
    CHECK(check_list() == n - 1);
}

static void test_many_short(void)
{
    start();
    for (uint32_t i = 1; i <= 200; i++) {
        receive(SSTV_ROBOT36, SSTV_STORE_SHOWN, SSTV_END_EARLY, i);
        CHECK(check_list() == ((i < SSTV_STORE_IMAGES) ? (int)i : SSTV_STORE_IMAGES));
        CHECK(listed(i));
    }
}

// The firmware's before: one image at the area's start, without a number
static void test_before(void)
{
    start();
    receive(SSTV_PD120, 0, SSTV_END_COMPLETE, 1);
    memset(WINDOW(SSTV_STORE_BASE + 28), 0xFF, 4);
    tags[0] = 1;
    CHECK(check_list() == 1);
    CHECK(receive(SSTV_PD120, 0, SSTV_END_COMPLETE, 2) != SSTV_STORE_BASE);
    CHECK(check_list() == 2);
    CHECK(listed(1) && (tags[list[1].number] == 1));
    receive(SSTV_PD120, 0, SSTV_END_COMPLETE, 3);
    receive(SSTV_PD120, 0, SSTV_END_COMPLETE, 4);
    CHECK(check_list() == 3);
    CHECK(!listed(1) && listed(2));
}

// Anything after anything, the power cut at any erase or program
static void test_random(void)
{
    static uint8_t record[SSTV_RECORD_MAX];
    srand(778);
    start();
    for (uint32_t i = 1; i <= 400; i++) {
        sstv_mode mode = (sstv_mode)(rand() % SSTV_MODES);
        int frames = (int)sstv_frames(sstv_mode_get(mode));
        int what = rand() % 10;
        if (what == 0) {
            write_tx(mode);
        } else if (what == 1) { // (after a reception: until then one it was written into would come back)
            receive(SSTV_ROBOT36, 1, SSTV_END_EARLY, i);
            sstv_slot_info info;
            CHECK(!sstv_store_info(SSTV_STORE_TX, &info) || sstv_store_delete(SSTV_STORE_TX));
        } else if (what == 2) {
            int n = sstv_store_list(list);
            if (n > 0) {
                CHECK(sstv_store_delete(list[rand() % n].base));
            }
        } else if (what == 3) {
            const sstv_mode_info *m = sstv_mode_get(mode);
            sstv_store_writer w;
            sstv_slot_info info;
            flashsim_ops_left = rand() % 400;
            (void)sstv_store_begin(&w, mode, 1000 + i, 0, 0);
            for (int k = 0; k < frames; k++) {
                fill(record, m->record, i, k);
                (void)sstv_store_put(&w, k, record);
            }
            flashsim_ops_left = -1;
            if (sstv_store_info(w.base, &info) && (info.time == 1000 + i)) {
                tags[info.number] = i;
            }
        } else {
            receive(mode, (what < 6) ? (1 + (rand() % frames)) : 0, SSTV_END_COMPLETE, i);
            CHECK(!(what >= 6) || listed(i));
        }
        check_list();
    }
}

int main(void)
{
    CHECK(flash_init());
    test_fill(SSTV_ROBOT36, 17);
    test_fill(SSTV_PD120, 3);
    test_fill(SSTV_PD290, 2);
    test_tx();
    test_short();
    test_many_short();
    test_before();
    test_random();
    printf(failed ? "%d FAILED\n" : "sstv_store: all passed\n", failed);
    return failed ? 1 : 0;
}
