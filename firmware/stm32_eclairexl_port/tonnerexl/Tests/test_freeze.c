/*
 * test_freeze.c — exercises the portable freeze service against the fake FPGA
 * (Atari window + custom-chip mirror + banked aperture) and, for the file path,
 * a real FileX RAM disk.
 *
 * Properties under test:
 *   - round-trip fidelity in both directions, page by page
 *   - the $D000-$D7FF hole really is skipped (the payload is 63488 bytes and the
 *     byte after the first segment is $D800, not $D000)
 *   - strict format rejection: a foreign, wrong-version or truncated image fails
 *     rather than half-restoring, because a half-restored Atari state is worse
 *     than no snapshot at all
 */
#include "freeze.h"
#include "fpga_bus.h"
#include "fpga_bus_fake.h"
#include "simplefile.h"
#include "simpledir.h"
#include "simplefile_filex.h"
#include "test_harness.h"
#include "menu_status.h"
#include "app_threads.h"
#include "usb_keyboard.h"
#include "fpga_bus_map.h"
#include "fx_api.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

VOID _fx_ram_driver(FX_MEDIA *media_ptr);

static FX_MEDIA s_media;
static UCHAR    s_media_mem[512];
static UCHAR   *s_ram_disk;
#define FZ_DISK_BYTES (512u*1024u)

#define STORE_WINDOW_OFF 0x450000u   /* FREEZE_STORE_PHYS_WORD * 2 */

static uint8_t pat(uint32_t a, uint32_t seed) {
    return (uint8_t)((a * 7u + (a >> 8) + seed) & 0xFFu);
}

/* Walk the two RAM segments in the same order the service does. */
typedef void (*seg_fn)(uint32_t atari, uint32_t i, void *ctx);
static void each_page(seg_fn fn, void *ctx) {
    const uint32_t atari[2] = {0x0000u, 0xD800u};
    const uint32_t len[2]   = {0xD000u, 0x2800u};
    for (int s = 0; s < 2; s++)
        for (uint32_t i = 0; i < len[s]; i += FREEZE_CHUNK_BYTES)
            fn(atari[s], i, ctx);
}

static void seed_page(uint32_t atari, uint32_t i, void *ctx) {
    uint32_t seed = (uint32_t)(uintptr_t)ctx;
    uint8_t page[FREEZE_CHUNK_BYTES];
    for (uint32_t k = 0; k < FREEZE_CHUNK_BYTES; k++) page[k] = pat(atari + i + k, seed);
    CHECK(fpga_atari_write(atari + i, page, FREEZE_CHUNK_BYTES) == FPGA_OK);
}
static void check_page(uint32_t atari, uint32_t i, void *ctx) {
    uint32_t seed = (uint32_t)(uintptr_t)ctx;
    uint8_t page[FREEZE_CHUNK_BYTES];
    CHECK(fpga_atari_read(atari + i, page, FREEZE_CHUNK_BYTES) == FPGA_OK);
    for (uint32_t k = 0; k < FREEZE_CHUNK_BYTES; k++) {
        if (page[k] != pat(atari + i + k, seed)) {
            CHECK_EQ_U32(page[k], pat(atari + i + k, seed));  /* first mismatch */
            return;
        }
    }
}
static void seed_ram(uint32_t seed)  { each_page(seed_page, (void *)(uintptr_t)seed); }
static void check_ram(uint32_t seed) { each_page(check_page, (void *)(uintptr_t)seed); CHECK(1); }

static void seed_mirror(uint32_t seed) {
    for (uint32_t i = 0; i < 32; i++) fake_fpga_set_mirror8(0xD000 + i, (uint8_t)(seed + i));
    for (uint32_t i = 0; i < 32; i++) fake_fpga_set_mirror8(0xD200 + i, (uint8_t)(seed + 40 + i));
    for (uint32_t i = 0; i < 16; i++) fake_fpga_set_mirror8(0xD400 + i, (uint8_t)(seed + 80 + i));
}
static void zero_mirror(void) {
    for (uint32_t a = 0xD000; a < 0xD020; a++) fake_fpga_set_mirror8(a, 0);
    for (uint32_t a = 0xD200; a < 0xD220; a++) fake_fpga_set_mirror8(a, 0);
    for (uint32_t a = 0xD400; a < 0xD410; a++) fake_fpga_set_mirror8(a, 0);
}

/* Put something recognisable in the I/O hole so a bug that copies it shows up:
 * the fake's live Atari array is separate from the mirror, so this is inert. */
static void poison_io_hole(uint8_t v) {
    uint8_t page[FREEZE_CHUNK_BYTES];
    memset(page, v, sizeof page);
    for (uint32_t a = 0xD000; a < 0xD800; a += FREEZE_CHUNK_BYTES)
        CHECK(fpga_atari_write(a, page, FREEZE_CHUNK_BYTES) == FPGA_OK);
}

static void test_freeze_store_roundtrip(void) {
    CHECK(fpga_bus_init() == FPGA_OK);
    seed_ram(0x11);
    poison_io_hole(0xEE);   /* before seed_mirror: writing the hole shadows there */
    seed_mirror(0x40);

    CHECK(freeze_capture_to_store(FREEZE_STORE_PHYS_WORD, FREEZE_STORE_APERTURE) == 0);
    CHECK_EQ_U32(freeze_last_bytes(), FREEZE_IMAGE_BYTES);
    CHECK_EQ_U32(FREEZE_IMAGE_BYTES, FREEZE_HEADER_BYTES + FREEZE_RAM_PAYLOAD);

    uint8_t *store = fake_fpga_aperture_ptr(FREEZE_STORE_APERTURE) + STORE_WINDOW_OFF;
    CHECK_EQ_U32(store[0], 'F'); CHECK_EQ_U32(store[1], 'R');
    CHECK_EQ_U32(store[2], 'Z'); CHECK_EQ_U32(store[3], '1');
    CHECK_EQ_U32(store[4], FREEZE_VERSION);
    CHECK_EQ_U32(store[FREEZE_HEADER_BYTES], pat(0x0000, 0x11));
    CHECK_EQ_U32(store[FREEZE_HEADER_BYTES + 0xC000], pat(0xC000, 0x11));
    /* The hole: the last page of segment 1 ends at $CFFF and the next byte in
     * the image is $D800, not $D000. If the I/O hole were ever copied, this is
     * where it would show. */
    CHECK_EQ_U32(store[FREEZE_HEADER_BYTES + 0xD000 - 1], pat(0xCFFF, 0x11));
    CHECK_EQ_U32(store[FREEZE_HEADER_BYTES + 0xD000], pat(0xD800, 0x11));
    /* chip mirror is in the header, not in the payload */
    CHECK_EQ_U32(store[12], 0x40);            /* gtia $D000 */
    CHECK_EQ_U32(store[44], (uint8_t)(0x40 + 40));  /* pokey $D200 */
    CHECK_EQ_U32(store[76], (uint8_t)(0x40 + 80));  /* antic $D400 */

    seed_ram(0x99);
    zero_mirror();
    check_ram(0x99);

    CHECK(freeze_restore_from_store(FREEZE_STORE_PHYS_WORD, FREEZE_STORE_APERTURE) == 0);
    CHECK_EQ_U32(freeze_last_bytes(), FREEZE_IMAGE_BYTES);
    check_ram(0x11);

    /* chip mirror came back through the byte-write path */
    uint8_t v = 0;
    CHECK(fpga_atari_mirror_read8(0xD000, &v) == FPGA_OK && v == 0x40);
    CHECK(fpga_atari_mirror_read8(0xD01F, &v) == FPGA_OK && v == 0x5F);
    CHECK(fpga_atari_mirror_read8(0xD200, &v) == FPGA_OK && v == 0x68);
    CHECK(fpga_atari_mirror_read8(0xD21F, &v) == FPGA_OK && v == 0x87);
    CHECK(fpga_atari_mirror_read8(0xD400, &v) == FPGA_OK && v == 0x90);
    CHECK(fpga_atari_mirror_read8(0xD40F, &v) == FPGA_OK && v == 0x9F);
    /* PORTB ($D301) was poisoned to 0xEE before capture, forced to 0xFF during
     * copy, and restored to 0xEE afterward. */
    CHECK_EQ_U32(store[92], 0xEE);
    CHECK(fpga_atari_read8(0xD301, &v) == FPGA_OK && v == 0xEE);
}

static void test_freeze_rejects_foreign_store(void) {
    CHECK(fpga_bus_init() == FPGA_OK);
    uint8_t *store = fake_fpga_aperture_ptr(FREEZE_STORE_APERTURE);
    uint32_t off = fpga_aperture_seek(FREEZE_STORE_APERTURE, FREEZE_STORE_PHYS_WORD);
    CHECK_EQ_U32(off, STORE_WINDOW_OFF);
    memset(&store[off], 0xEE, 256);          /* garbage header */
    CHECK(freeze_restore_from_store(FREEZE_STORE_PHYS_WORD, FREEZE_STORE_APERTURE) != 0);

    /* right magic, wrong version: still refused (an old card must not be
     * half-restored) */
    store[off + 0] = 'F'; store[off + 1] = 'R'; store[off + 2] = 'Z'; store[off + 3] = '1';
    store[off + 4] = 99;
    CHECK(freeze_restore_from_store(FREEZE_STORE_PHYS_WORD, FREEZE_STORE_APERTURE) != 0);

    /* right version, wrong payload length (e.g. the reference's flat 65536) */
    store[off + 4] = FREEZE_VERSION;
    store[off + 8] = 0x00; store[off + 9] = 0x00; store[off + 10] = 0x01; store[off + 11] = 0x00;
    CHECK(freeze_restore_from_store(FREEZE_STORE_PHYS_WORD, FREEZE_STORE_APERTURE) != 0);
}

static void mount_fresh(void) {
    simplefile_init_filex();
    if (!s_ram_disk) s_ram_disk = malloc(FZ_DISK_BYTES);
    fx_media_format(&s_media, _fx_ram_driver, s_ram_disk, s_media_mem, sizeof s_media_mem,
                    "FZ", 2, 512, 0, FZ_DISK_BYTES/512, 512, 1, 1, 1);
    fx_media_open(&s_media, "ram", _fx_ram_driver, s_ram_disk, s_media_mem, sizeof s_media_mem);
    simplefile_bind_media(&s_media);
}

static void test_freeze_file_roundtrip(void) {
    CHECK(fpga_bus_init() == FPGA_OK);
    mount_fresh();
    simplefile_media_resume();          /* unit test is its own media service */

    seed_ram(0x22);
    seed_mirror(0x70);
    CHECK(freeze_save("/FROZEN.SAV") == 0);
    CHECK_EQ_U32(freeze_last_bytes(), FREEZE_IMAGE_BYTES);

    seed_ram(0x77);
    zero_mirror();
    CHECK(freeze_load("/FROZEN.SAV") == 0);
    check_ram(0x22);
    uint8_t v = 0;
    CHECK(fpga_atari_mirror_read8(0xD012, &v) == FPGA_OK && v == 0x82);

    /* saving again over the same file works (create-or-reopen) */
    seed_ram(0x55);
    CHECK(freeze_save("/FROZEN.SAV") == 0);
    seed_ram(0x66);
    CHECK(freeze_load("/FROZEN.SAV") == 0);
    check_ram(0x55);

    /* a truncated image must fail, not restore partially */
    FX_FILE f;
    CHECK(fx_file_create(&s_media, "PARTIAL.SAV") == FX_SUCCESS);
    CHECK(fx_file_open(&s_media, &f, "PARTIAL.SAV", FX_OPEN_FOR_WRITE) == FX_SUCCESS);
    CHECK(fx_file_write(&f, (void *)"FRZ1", 4) == FX_SUCCESS);
    fx_file_close(&f);
    CHECK(freeze_load("/PARTIAL.SAV") != 0);

    /* load of a missing file fails cleanly */
    CHECK(freeze_load("/NOPE.SAV") != 0);
}

static void test_freeze_write_protected(void) {
    CHECK(fpga_bus_init() == FPGA_OK);
    mount_fresh();
    simplefile_media_resume();
    seed_ram(0x33);
    simplefile_set_read_only(1);
    CHECK(freeze_save("/NOWHERE.SAV") != 0);
    simplefile_set_read_only(0);
    CHECK(freeze_save("/HERE.SAV") == 0);
    /* and it is really readable afterwards */
    CHECK(freeze_load("/HERE.SAV") == 0);
}

/* The menu's Freezer entry point: same service, driven through the wiring the
 * menu thread uses. Proves the toggle needs the page's pause and that a
 * capture/restore pair through the default store leaves the machine identical.
 * The screen the diagnostic page draws lands at $0C40, so the pattern here lives
 * well above it. */
static void test_freezer_menu_toggle(void) {
    CHECK(fpga_bus_init() == FPGA_OK);
    mount_fresh();
    simplefile_media_resume();
    menu_status_enable(1);
    menu_status_step();                 /* takes the pause and the screen */
    CHECK(menu_status_core_paused());

    for (uint32_t a = 0x4000; a < 0x5000; a++) {
        uint8_t b = (uint8_t)(a ^ (a >> 8) ^ 0x5A);
        CHECK(fpga_atari_write8(a, b) == FPGA_OK);
    }
    CHECK(menu_freezer_toggle() == 0);

    fpga_atari_fill8(0x4000, 0x00, 0x1000);
    uint8_t v = 0;
    CHECK(fpga_atari_read8(0x4ABC, &v) == FPGA_OK && v == 0);

    CHECK(menu_freezer_toggle() == 0);
    for (uint32_t a = 0x4000; a < 0x5000; a += 97) {
        uint8_t b = (uint8_t)(a ^ (a >> 8) ^ 0x5A), got = 0;
        CHECK(fpga_atari_read8(a, &got) == FPGA_OK && got == b);
    }
    menu_status_enable(0);
}

void run_freeze_tests(void) {
    RUN(test_freeze_store_roundtrip);
    RUN(test_freeze_rejects_foreign_store);
    RUN(test_freeze_file_roundtrip);
    RUN(test_freeze_write_protected);
    RUN(test_freezer_menu_toggle);
}
