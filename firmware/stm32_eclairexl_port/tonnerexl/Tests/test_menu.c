/*
 * test_menu.c — the ported menu engine, file selector and path helpers.
 *
 * These run against the fake FPGA (the console screen is a real 40x25 byte grid
 * that can be read back) and the host fake card, which is the point: the menu is
 * portable code, so its behaviour is checked here rather than on a television.
 *
 * Inputs are delivered by a producer thread, not pre-posted, because both
 * display_menu() and file_selector() drain the input queue on entry (a stale
 * keypress from the previous menu must not fire a menu item). That is exactly
 * how the firmware works — the USB thread posts while the menu thread consumes —
 * so the test mirrors it: arm a script, release the producer, then call the menu.
 *
 * A menu with no input does not return; it repaints every 100 ms waiting for a
 * human. Every script therefore ends in an exit, and a test that runs out of
 * events hangs rather than fails.
 */
#include "app_threads.h"       /* menu_service_step */
#include "console_text.h"
#include "fileselector.h"
#include "fileutils.h"
#include "fpga_bus.h"
#include "fpga_bus_fake.h"
#include "menu.h"
#include "menu_input.h"
#include "menu_status.h"
#include "usb_keyboard.h"
#include "sd_media.h"
#include "sd_media_hw_host.h"
#include "simpledir.h"
#include "simplefile.h"
#include "simplefile_filex.h"
#include "test_harness.h"

#include <stdlib.h>
#include <string.h>

#define ARENA_BYTES (8u * 1024u)
#define SCRIPT_MAX  8u

static uint8_t s_arena[ARENA_BYTES];
static TX_EVENT_FLAGS_GROUP s_events;
static int s_actions;

/* ---- scripted input producer ---- */

static struct menu_input s_script[SCRIPT_MAX];
static unsigned s_script_n;
static TX_SEMAPHORE s_go;
static TX_THREAD s_prod;
static ULONG s_prod_stack[1024];

static void producer(ULONG arg)
{
    (void)arg;
    for (;;) {
        tx_semaphore_get(&s_go, TX_WAIT_FOREVER);
        for (unsigned i = 0; i < s_script_n; i++) {
            /* One redraw cycle between events: the menu samples one event per
             * 100 ms repaint, and posting them all at once would collapse the
             * script into the queue it drains on entry. */
            tx_thread_sleep(3);
            menu_input_post(&s_script[i]);
        }
    }
}

/* Arm and release a script. `n` must end in an event that exits the menu. */
static void run_script(const int rows[SCRIPT_MAX][5])
{
    s_script_n = 0;
    for (unsigned i = 0; i < SCRIPT_MAX; i++) {
        if (rows[i][0] < 0) break;
        s_script[s_script_n].x = rows[i][0];
        s_script[s_script_n].y = rows[i][1];
        s_script[s_script_n].fire = rows[i][2];
        s_script[s_script_n].escape = rows[i][3];
        s_script[s_script_n].key = rows[i][4];
        s_script_n++;
    }
    tx_semaphore_put(&s_go);
}

/* ---- helpers ---- */

static void mount_fresh(void)
{
    host_sd_set_image(NULL);
    host_sd_set_wp(0);
    host_sd_set_init_fail(0);
    host_sd_set_present(1);
    for (int i = 0; i < 12 && !sd_media_is_mounted(); i++) sd_media_poll();
}

static void unmount(void)
{
    host_sd_set_present(0);
    for (int i = 0; i < 12 && sd_media_is_mounted(); i++) sd_media_poll();
}

/* True if `s` appears anywhere on the console screen. The page holds font codes,
 * not ASCII ('A' is 33, lowercase passes through), so the needle is converted
 * through the same table the writer used. */
static int screen_has(const char *s)
{
    char line[CONSOLE_COLS + 1];
    char want[CONSOLE_COLS + 1];
    size_t n = strlen(s);

    if (n > CONSOLE_COLS) return 0;
    for (size_t i = 0; i < n; i++) want[i] = (char)console_font_code(s[i]);
    want[n] = '\0';

    for (int r = 0; r < CONSOLE_ROWS; r++) {
        for (int c = 0; c < CONSOLE_COLS; c++) {
            uint8_t ch = 0;
            if (console_read_cell((unsigned)c, (unsigned)r, &ch, 0) != 0) return 0;
            line[c] = (char)(ch & 0x7Fu);
        }
        line[CONSOLE_COLS] = '\0';
        if (strstr(line, want) != 0) return 1;
    }
    return 0;
}

static struct SimpleFile *new_file(void)
{
    return calloc(1, (size_t)file_struct_size());
}

/* ---- fileutils: the path helpers the selector leans on ---- */

static void test_fileutils(void)
{
    char dir[64];

    CHECK_EQ_U32(compare_ext("DISK.ATR", "ATR"), 1u);
    CHECK_EQ_U32(compare_ext("DISK.ATR", "ATX"), 0u);
    CHECK_EQ_U32(compare_ext("DISK.atr", "ATR"), 1u);      /* case-insensitive */
    CHECK_EQ_U32(compare_ext("ATR", "ATR"), 0u);           /* no dot, no ext   */
    CHECK_EQ_U32(compare_ext("LONGNAME.ATRX", "ATR"), 0u); /* must end there   */

    dir_of(dir, "/D1/BOOT.ATR");
    CHECK(strcmp(dir, "/D1") == 0);
    dir_of(dir, "/BOOT.ATR");
    CHECK(strcmp(dir, "") == 0);
    dir_of(dir, "BOOT.ATR");
    CHECK(strcmp(dir, "") == 0);
}

/* ---- display_menu: selection, action, flags ---- */

static int act_first(void *menu_data, struct menu_input *in, void *user_data)
{
    (void)menu_data; (void)in; (void)user_data;
    s_actions++;
    return 1;
}

static int act_stay(void *menu_data, struct menu_input *in, void *user_data)
{
    (void)menu_data; (void)in; (void)user_data;
    s_actions++;
    return 0;                        /* action says "stay" despite returning 0 */
}

static void test_display_menu(void)
{
    static struct menu_entry table[] = {
        { 0, { (const char *)"first" }, act_first, MENU_FLAG_FIRE | MENU_FLAG_MAYEXIT },
        { 0, { (const char *)"second" }, act_stay, MENU_FLAG_FIRE },
        { 0, { (const char *)"last" }, 0, MENU_FLAG_EXIT | MENU_FLAG_FINAL },
    };
    int rc;

    console_init();
    menu_input_init();
    s_actions = 0;

    /* Down to "second", fire (action runs, menu stays because the action said
     * so), then down to the last row and escape. */
    static const int script[SCRIPT_MAX][5] = {
        { 0,  1, 0, 0, 0 },
        { 0,  0, 1, 0, 0 },
        { 0,  1, 0, 0, 0 },
        { 0,  0, 0, 1, 0 },
        { -1, 0, 0, 0, 0 },
    };
    run_script(script);
    rc = display_menu("title\r\n", table, 0, 0);
    CHECK_EQ_U32((unsigned)rc, 0u);
    CHECK_EQ_U32((unsigned)s_actions, 1u);
    CHECK(screen_has("first"));
    CHECK(screen_has("second"));
    CHECK(screen_has("last"));

    /* Fire on the top entry: act_first returns 1 and the entry is MAYEXIT, so
     * the menu closes with res=1. */
    s_actions = 0;
    static const int script_fire[SCRIPT_MAX][5] = {
        { 0, 0, 1, 0, 0 },
        { -1, 0, 0, 0, 0 },
    };
    run_script(script_fire);
    rc = display_menu("title\r\n", table, 0, 0);
    CHECK_EQ_U32((unsigned)rc, 1u);
    CHECK_EQ_U32((unsigned)s_actions, 1u);
}

/* ---- file selector: browse, pick, escape, filter ---- */

static int make_file(const char *name)
{
    struct SimpleFile *f = new_file();
    int ok;

    if (!f) return 0;
    ok = file_create(name, f) == SimpleFile_OK;
    if (ok) {
        int written = 0;
        ok = file_write(f, (void *)"hello", 5, &written) == SimpleFile_OK;
        file_close(f);
    }
    free(f);
    return ok;
}

static void test_selector_pick(void)
{
    struct SimpleFile *f = new_file();

    CHECK(f != 0);
    CHECK(sd_media_is_mounted());
    CHECK(make_file("DISK.ATR"));

    console_init();
    file_init(f);
    file_selector_filter = filter_disks;

    /* Fire on the only entry: it opens into the caller's handle and returns. */
    static const int script[SCRIPT_MAX][5] = {
        { 0, 0, 1, 0, 0 },
        { -1, 0, 0, 0, 0 },
    };
    run_script(script);
    file_selector(f);
    CHECK(strcmp(file_name(f), "DISK.ATR") == 0);
    CHECK_EQ_U32((unsigned)file_size(f), 5u);
    file_close(f);

    /* Escape leaves with the handle untouched. */
    console_init();
    file_init(f);
    static const int script_esc[SCRIPT_MAX][5] = {
        { 0, 0, 0, 1, 0 },
        { -1, 0, 0, 0, 0 },
    };
    run_script(script_esc);
    file_selector(f);
    CHECK_EQ_U32((unsigned)file_name(f)[0], 0u);

    /* Typing narrows the list: 'z' matches nothing, so the header shows the
     * prefix and the list is empty; escape then leaves. */
    console_init();
    file_init(f);
    static const int script_type[SCRIPT_MAX][5] = {
        { 0, 0, 0, 0, 'z' },
        { 0, 0, 0, 1, 0 },
        { -1, 0, 0, 0, 0 },
    };
    run_script(script_type);
    file_selector(f);
    CHECK(screen_has("choose"));
    /* Typing narrows the list. 'z' matches nothing, so firing selects nothing;
     * 'd' matches DISK.ATR, so firing opens it. This is the filter doing its
     * job, which is what the prefix is for. */
    console_init();
    file_init(f);
    static const int script_none[SCRIPT_MAX][5] = {
        { 0, 0, 0, 0, 'z' },
        { 0, 0, 1, 0, 0 },
        { 0, 0, 0, 1, 0 },
        { -1, 0, 0, 0, 0 },
    };
    run_script(script_none);
    file_selector(f);
    CHECK_EQ_U32((unsigned)file_name(f)[0], 0u);

    console_init();
    file_init(f);
    static const int script_match[SCRIPT_MAX][5] = {
        { 0, 0, 0, 0, 'd' },
        { 0, 0, 1, 0, 0 },
        { -1, 0, 0, 0, 0 },
    };
    run_script(script_match);
    file_selector(f);
    CHECK(strcmp(file_name(f), "DISK.ATR") == 0);

    free(f);
}

static void test_selector_no_media(void)
{
    struct SimpleFile *f = new_file();

    unmount();
    CHECK(!sd_media_is_mounted());

    /* No card: the selector returns rather than waiting for a key over an empty
     * screen, so the caller (the menu) can react to the missing media. */
    console_init();
    file_init(f);
    file_selector_filter = filter_disks;
    file_selector(f);
    CHECK_EQ_U32((unsigned)file_name(f)[0], 0u);
    free(f);
}

/* ---- F11/F12 through the menu thread: freeze in, menu, restore out ---- */

static void test_hotkey_freezes(void)
{
    uint32_t a;
    uint32_t kbd_before[4];

    CHECK(fpga_bus_init() == FPGA_OK);
    mount_fresh();
    console_init();

    /* Diagnostic page enabled: core starts paused and stays paused on return. */
    menu_status_enable(1);
    menu_status_step();

    for (a = 0x4000; a < 0x5000; a += 4) {
        CHECK(fpga_atari_write8(a, (uint8_t)(a * 7 + 3)) == FPGA_OK);
    }
    CHECK(fpga_atari_write8(0xD301, 0xFE) == FPGA_OK);

    /* F11 on the USB thread must be *consumed* there — the 800XL keyboard matrix
     * has no function keys, so injecting one would put a stray key into the
     * Atari — and it must only record a request for the menu thread to run. */
    for (int i = 0; i < 4; i++) kbd_before[i] = fake_fpga_get_reg((enum fpga_reg_index)(REG_KBD0 + i));

    static const int script[SCRIPT_MAX][5] = {
        { 0, 0, 0, 1, 0 },           /* escape the selector on its first screen */
        { -1, 0, 0, 0, 0 },
    };
    run_script(script);
    usb_keyboard_key_event(0x44, 1);            /* HID F11 press */
    usb_keyboard_key_event(0x44, 0);
    menu_service_step();

    uint8_t v = 0;
    CHECK(fpga_atari_read8(0x4ABC, &v) == FPGA_OK);
    CHECK_EQ_U32(v, (uint8_t)(0x4ABC * 7 + 3)); /* untouched (no SD card mounted) */
    CHECK(fpga_atari_read8(0xD301, &v) == FPGA_OK);
    CHECK_EQ_U32(v, 0xFE);                      /* skipped freeze/DL when no SD card */
    CHECK(menu_status_core_paused());           /* still paused, page still up */
    for (int i = 0; i < 4; i++)
        CHECK_EQ_U32(fake_fpga_get_reg((enum fpga_reg_index)(REG_KBD0 + i)), kbd_before[i]);

    /* F12 runs the settings menu: freeze -> DL -> menu -> restore -> diagnostic DL. */
    static const int script_esc[SCRIPT_MAX][5] = {
        { 0, 0, 0, 1, 0 },
        { -1, 0, 0, 0, 0 },
    };
    run_script(script_esc);
    usb_keyboard_key_event(0x45, 1);            /* HID F12 press */
    usb_keyboard_key_event(0x45, 0);
    menu_service_step();

    CHECK(fpga_atari_read8(0x4ABC, &v) == FPGA_OK);
    CHECK_EQ_U32(v, (uint8_t)(0x4ABC * 7 + 3));
    CHECK(fpga_atari_read8(0xD301, &v) == FPGA_OK);
    CHECK_EQ_U32(v, 0xFF);                      /* diagnostic screen re-installed DL */

    /* Normal running Atari (diagnostic page off): F11/F12 pauses the 6502,
     * freezes RAM + PORTB, installs the menu DL, runs the menu, restores RAM +
     * PORTB, and unpauses the 6502 on exit. */
    menu_status_enable(0);
    menu_status_step();
    CHECK(!menu_status_core_paused());
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_PAUSE_BIT)) == 0);
    CHECK(fpga_atari_write8(0xD301, 0xFD) == FPGA_OK);

    run_script(script_esc);
    usb_keyboard_key_event(0x45, 1);            /* HID F12 press while Atari running */
    usb_keyboard_key_event(0x45, 0);
    menu_service_step();

    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_PAUSE_BIT)) == 0); /* unpaused */
    CHECK(fpga_atari_read8(0x4ABC, &v) == FPGA_OK);
    CHECK_EQ_U32(v, (uint8_t)(0x4ABC * 7 + 3)); /* RAM intact */
    CHECK(fpga_atari_read8(0xD301, &v) == FPGA_OK);
    CHECK_EQ_U32(v, 0xFD);                      /* PORTB restored */

    unmount();
}

void run_menu_tests(void)
{
    CHECK(fpga_bus_init() == FPGA_OK);
    CHECK(tx_event_flags_create(&s_events, "t_menu_ev") == TX_SUCCESS);
    CHECK(tx_semaphore_create(&s_go, "t_menu_go", 0) == TX_SUCCESS);
    CHECK(tx_thread_create(&s_prod, "menu_prod", producer, 0,
                           (ULONG *)s_prod_stack, sizeof s_prod_stack,
                           18, 18, TX_NO_TIME_SLICE, TX_AUTO_START) == TX_SUCCESS);
    menu_input_init();
    sd_media_attach(sd_media_hw_host(), s_arena, ARENA_BYTES, &s_events);
    menu_status_enable(0);

    test_fileutils();
    test_display_menu();
    mount_fresh();
    test_selector_pick();
    test_selector_no_media();
    test_hotkey_freezes();

    sd_media_detach();
    tx_event_flags_delete(&s_events);
}
