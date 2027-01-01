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
#include "atari_drive_emulator.h"
#include "cartridge.h"
#include "console_text.h"
#include "fileselector.h"
#include "fileutils.h"
#include "fpga_bus.h"
#include "fpga_bus_fake.h"
#include "machine_config.h"
#include "mainmenu.h"
#include "menu.h"
#include "menu_input.h"
#include "menu_status.h"
#include "platform.h"
#include "profiles.h"
#include "usb_keyboard.h"
#include "sd_media.h"
#include "sd_media_hw_host.h"
#include "simpledir.h"
#include "simplefile.h"
#include "simplefile_filex.h"
#include "test_harness.h"

#include <stdlib.h>
#include <string.h>

platform_video_standard_t host_platform_last_standard(void);
platform_video_refresh_t  host_platform_last_refresh(void);
const char               *host_platform_last_esp_cmd(void);
void                      host_platform_flash_reset(void);
void                      host_platform_clear_settings_at_video(int on);

#define ARENA_BYTES (8u * 1024u)
#define SCRIPT_MAX  32u

static uint8_t s_arena[ARENA_BYTES];
static TX_EVENT_FLAGS_GROUP s_events;
static int s_actions;

/* ---- scripted input producer ---- */

static struct menu_input s_script[SCRIPT_MAX];
static unsigned s_script_n;
static TX_SEMAPHORE s_go;
static TX_SEMAPHORE s_done;
static TX_THREAD s_prod;
static ULONG s_prod_stack[1024];

static void producer(ULONG arg)
{
    (void)arg;
    for (;;) {
        tx_semaphore_get(&s_go, TX_WAIT_FOREVER);
        unsigned n = s_script_n;
        for (unsigned i = 0; i < n; i++) {
            /* One redraw cycle between events: the menu samples one event per
             * 100 ms repaint, and posting them all at once would collapse the
             * script into the queue it drains on entry. */
            tx_thread_sleep(3);
            menu_input_post(&s_script[i]);
        }
        tx_semaphore_put(&s_done);
    }
}

/* Arm and release a script. `n` must end in an event that exits the menu. */
static void run_script(const int rows[SCRIPT_MAX][5])
{
    tx_semaphore_get(&s_done, TX_WAIT_FOREVER);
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

static void run_events(const struct menu_input *evs, unsigned n)
{
    tx_semaphore_get(&s_done, TX_WAIT_FOREVER);
    if (n > SCRIPT_MAX) n = SCRIPT_MAX;
    for (unsigned i = 0; i < n; i++) s_script[i] = evs[i];
    s_script_n = n;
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
    for (int i = 0; i < 12 && sd_media_state() != SD_MEDIA_ABSENT; i++) sd_media_poll();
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
    CHECK_EQ_U32(v, (uint8_t)(0x4ABC * 7 + 3)); /* captured and restored */
    CHECK(fpga_atari_read8(0xD301, &v) == FPGA_OK);
    CHECK_EQ_U32(v, 0xFF);                      /* diagnostic screen re-installed DL */
    CHECK(menu_status_core_paused());           /* still paused, page still up */
    for (int i = 0; i < 4; i++)
        CHECK_EQ_U32(fake_fpga_get_reg((enum fpga_reg_index)(REG_KBD0 + i)), kbd_before[i]);

    /* So does the other key: freeze -> DL -> menu -> restore -> diagnostic DL. */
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

    /* The keys are the EclaireXL's: F12 was the devices menu, F11 is settings. */
    CHECK(screen_has("Devices") && !screen_has("Settings"));
    run_script(script_esc);
    usb_keyboard_key_event(0x44, 1);
    usb_keyboard_key_event(0x44, 0);
    menu_service_step();
    CHECK(screen_has("Settings") && !screen_has("Devices"));

    /* F10 cold-boot hotkey clears base RAM ($0000-$03FF) and leaves core unpaused. */
    CHECK(fpga_atari_write8(0x0080, 0xA5) == FPGA_OK);
    usb_keyboard_key_event(0x43, 1);            /* HID F10 press */
    usb_keyboard_key_event(0x43, 0);
    menu_service_step();
    CHECK(fpga_atari_read8(0x0080, &v) == FPGA_OK);
    CHECK_EQ_U32(v, 0x00u);
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_PAUSE_BIT)) == 0);

    unmount();
}

/* ---- Step (ii): machine_config, cartridge loader, full menus ---- */

static int s_hold_calls, s_hold_saw_reset;

static int hold_three_polls(void)
{
    if ((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_RESET_BIT)) == 0u) s_hold_saw_reset = 0;
    return ++s_hold_calls <= 3;
}

static void test_machine_config_and_reboot(void)
{
    CHECK(fpga_bus_init() == FPGA_OK);
    machine_config_init();
    machine_config_apply_all(1);

    CHECK_EQ_U32(machine_get_cpu_turbo(), 1u);
    CHECK_EQ_U32((unsigned)machine_get_cpu_vblank_only(), 0u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_PERFORMANCE), 1u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_RAMCONFIG), 0u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_VIDEO),
                 (uint16_t)(VIDEO_MODE_HDMI | (1u << VIDEO_PAL_BIT)));
    CHECK_EQ_U32((unsigned)host_platform_last_standard(), (unsigned)STANDARD_ED);
    CHECK_EQ_U32((unsigned)host_platform_last_refresh(), (unsigned)REFRESH_PAL_50);

    /* CPU turbo + VBlank-only */
    machine_set_cpu_turbo(8, 1);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_PERFORMANCE),
                 (uint16_t)(8u | (1u << PERF_VBL_RESTRICT_BIT)));

    /* System switch XL 4MB -> 400/800 clamps RAM select to 5 (4MB Axlon) */
    machine_set_system(0, 7);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_RAMCONFIG), 7u);
    CHECK_EQ_U32((unsigned)(fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_ATARI800_BIT)), 0u);
    machine_set_system(1, 7);
    CHECK_EQ_U32(machine_get_ram_select(), 5u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_RAMCONFIG), 5u);
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_ATARI800_BIT)) != 0);

    /* Video mode RGB NTSC switches Si5351 to STANDARD_ORIGINAL / REFRESH_NTSC_60 */
    CHECK_EQ_U32((unsigned)machine_apply_video(VIDEO_MODE_RGB, 0, 1, 1), 0u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_VIDEO),
                 (uint16_t)(VIDEO_MODE_RGB | (1u << VIDEO_SCANLINES_BIT) | (1u << VIDEO_CSYNC_BIT)));
    CHECK_EQ_U32((unsigned)host_platform_last_standard(), (unsigned)STANDARD_ORIGINAL);
    CHECK_EQ_U32((unsigned)host_platform_last_refresh(), (unsigned)REFRESH_NTSC_60);

    /* FujiNet SIO mode sends @FN commands over USART6 */
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_ON);
    machine_set_fujinet_mode(FUJINET_MODE_NODISK);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_NODISK);
    CHECK(strcmp(host_platform_last_esp_cmd(), "@FN SIO ON\r\n@FN DRIVES OFF\r\n") == 0);
    machine_set_fujinet_mode(FUJINET_MODE_OFF);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_OFF);
    CHECK(strcmp(host_platform_last_esp_cmd(), "@FN SIO OFF\r\n") == 0);
    machine_set_fujinet_mode(FUJINET_MODE_ON);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_ON);
    CHECK(strcmp(host_platform_last_esp_cmd(), "@FN SIO ON\r\n@FN DRIVES ON\r\n") == 0);

    /* Warm reboot preserves $0080; cold reboot clears $0000-$03FF */
    CHECK(fpga_atari_write8(0x0080, 0x5Au) == FPGA_OK);
    machine_reboot(MACHINE_REBOOT_WARM);
    uint8_t v = 0;
    CHECK(fpga_atari_read8(0x0080, &v) == FPGA_OK);
    CHECK_EQ_U32(v, 0x5Au);
    machine_reboot(MACHINE_REBOOT_COLD);
    CHECK(fpga_atari_read8(0x0080, &v) == FPGA_OK);
    CHECK_EQ_U32(v, 0x00u);

    /* Cold reboot with a hold: the 6502 stays in reset while the key is held,
     * so Option pressed meanwhile is seen at cold start; released after. */
    s_hold_calls = 0;
    s_hold_saw_reset = 1;
    machine_reboot_hold(MACHINE_REBOOT_COLD, hold_three_polls);
    CHECK_EQ_U32((uint32_t)s_hold_calls, 4u);
    CHECK(s_hold_saw_reset);
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_RESET_BIT)) == 0u);
}

static void write_car_file(const char *path, uint8_t carttype, uint32_t payload_bytes,
                           uint8_t seed, int bad_magic)
{
    struct SimpleFile *f = new_file();
    uint8_t hdr[16];
    uint8_t page[512];
    int wr = 0;

    memset(hdr, 0, sizeof(hdr));
    if (bad_magic) {
        memcpy(hdr, "NOPE", 4);
    } else {
        memcpy(hdr, "CART", 4);
    }
    hdr[7] = carttype;

    CHECK(file_create(path, f) == SimpleFile_OK);
    CHECK(file_write(f, hdr, 16, &wr) == SimpleFile_OK && wr == 16);

    uint32_t off = 0;
    while (off < payload_bytes) {
        uint32_t n = payload_bytes - off;
        if (n > sizeof(page)) n = sizeof(page);
        for (uint32_t i = 0; i < n; i++) page[i] = (uint8_t)(seed + off + i);
        CHECK(file_write(f, page, (int)n, &wr) == SimpleFile_OK && (uint32_t)wr == n);
        off += n;
    }
    file_close(f);
    free(f);
}

static void test_cartridge_loader(void)
{
    struct SimpleFile *f = new_file();

    CHECK(fpga_bus_init() == FPGA_OK);
    machine_config_init();
    mount_fresh();
    CHECK(sd_media_is_mounted());

    /* Create a valid 8 KB Standard CAR (type 1 -> TC_MODE_8K) and invalid ones. */
    write_car_file("/GAME8K.CAR", 1, 8192, 0x11, 0);
    write_car_file("/BADMAG.CAR", 1, 8192, 0x22, 1);
    write_car_file("/BADTYP.CAR", 99, 8192, 0x33, 0);
    write_car_file("/TRUNC.CAR",  1, 1024, 0x44, 0);

    /* Valid load */
    CHECK(file_open_name("/GAME8K.CAR", f) == SimpleFile_OK);
    CHECK_EQ_U32(cartridge_load_and_select(f), TC_MODE_8K);
    file_close(f);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CART), TC_MODE_8K);
    CHECK(strcmp(cartridge_name(), "GAME8K.CAR") == 0);

    /* Verify SDRAM bytes landed at CART_STORE_PHYS_WORD (0x500000). */
    uint32_t ap_off = fpga_aperture_seek(CART_STORE_APERTURE, CART_STORE_PHYS_WORD);
    uint8_t b0 = 0, b_end = 0;
    CHECK(fpga_aperture_read8(CART_STORE_APERTURE, ap_off + 0, &b0) == FPGA_OK);
    CHECK(fpga_aperture_read8(CART_STORE_APERTURE, ap_off + 8191, &b_end) == FPGA_OK);
    CHECK_EQ_U32(b0, 0x11u);
    CHECK_EQ_U32(b_end, (uint8_t)(0x11u + 8191u));

    /* Invalid files must fail without clobbering active cart. */
    CHECK(file_open_name("/BADMAG.CAR", f) == SimpleFile_OK);
    CHECK_EQ_U32(cartridge_load_and_select(f), 0u);
    file_close(f);
    CHECK(file_open_name("/BADTYP.CAR", f) == SimpleFile_OK);
    CHECK_EQ_U32(cartridge_load_and_select(f), 0u);
    file_close(f);
    CHECK(file_open_name("/TRUNC.CAR", f) == SimpleFile_OK);
    CHECK_EQ_U32(cartridge_load_and_select(f), 0u);
    file_close(f);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CART), TC_MODE_8K);

    /* Eject */
    cartridge_eject();
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CART), 0u);
    CHECK(strcmp(cartridge_name(), "NONE") == 0);

    unmount();
    free(f);
}

static void test_mainmenu_settings_and_debug(void)
{
    CHECK(fpga_bus_init() == FPGA_OK);
    machine_config_init();
    machine_config_apply_all(1);
    console_init();

    /* Settings menu:
     * row 0 (Profile): Down -> CPU
     * row 1 (CPU): Right -> 2x, Right -> 4x, Fire -> VB only
     * row 2 (Drive Turbo): Down, Right -> Fast(6), Right -> Fast(5)
     * row 3 (System): Down, Right -> 128K, Right -> 320K(Compy)
     * row 4 (ROM): Down -> Keyboard
     * row 5 (Keyboard): Fire -> ANSI
     * row 6 (Options): Fire opens it, there down to FujiNet, Right -> NoDisk
     * hotkeys: 'n' (NTSC) + 'v' (VGA) -> immediate apply
     * Esc -> exit with RESUME */
    static const struct menu_input settings_evs[] = {
        {  0, 1, 0, 0, 0   }, /* -> CPU */
        {  1, 0, 0, 0, 0   }, /* CPU 2x */
        {  1, 0, 0, 0, 0   }, /* CPU 4x */
        {  0, 0, 1, 0, 0   }, /* VB only on */
        {  0, 1, 0, 0, 0   }, /* -> Drive Turbo */
        {  1, 0, 0, 0, 0   }, /* Fast(6) */
        {  1, 0, 0, 0, 0   }, /* Fast(5) */
        {  0, 1, 0, 0, 0   }, /* -> System */
        {  1, 0, 0, 0, 0   }, /* 128K */
        {  1, 0, 0, 0, 0   }, /* 320K(Compy) */
        {  0, 1, 0, 0, 0   }, /* -> ROM */
        {  0, 1, 0, 0, 0   }, /* -> Keyboard */
        {  0, 0, 1, 0, 0   }, /* Fire -> ANSI */
        {  0, 1, 0, 0, 0   }, /* -> Options */
        {  0, 0, 1, 0, 0   }, /* open */
        {  0, 5, 0, 0, 0   }, /* -> FujiNet */
        {  1, 0, 0, 0, 0   }, /* NoDisk */
        {  0, 0, 0, 1, 0   }, /* Escape, back to the settings */
        {  0, 0, 0, 0, 'n' }, /* hotkey NTSC (lowercase) */
        {  0, 0, 0, 0, 'v' }, /* hotkey VGA  (lowercase) */
        {  0, 0, 0, 1, 0   }, /* Escape */
    };
    run_events(settings_evs, (unsigned)(sizeof(settings_evs) / sizeof(settings_evs[0])));
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_RESUME);

    CHECK_EQ_U32(machine_get_cpu_turbo(), 4u);
    CHECK_EQ_U32((unsigned)machine_get_cpu_vblank_only(), 1u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_PERFORMANCE),
                 (uint16_t)(4u | (1u << PERF_VBL_RESTRICT_BIT)));
    CHECK_EQ_U32(machine_get_drive_turbo(), 2u);
    CHECK_EQ_U32(machine_get_ram_select(), 2u);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_RAMCONFIG), 2u);
    CHECK_EQ_U32(machine_get_key_type(), KEY_TYPE_ANSI);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_NODISK);
    CHECK(strcmp(host_platform_last_esp_cmd(), "@FN SIO ON\r\n@FN DRIVES OFF\r\n") == 0);
    CHECK_EQ_U32(machine_get_video_mode(), VIDEO_MODE_VGA);
    CHECK_EQ_U32((unsigned)machine_get_tv_pal(), 0u);
    CHECK_EQ_U32((unsigned)host_platform_last_standard(), (unsigned)STANDARD_ED);
    CHECK_EQ_U32((unsigned)host_platform_last_refresh(), (unsigned)REFRESH_NTSC_5994);

    /* Debug menu: type "1a2f" on Addr, move down, type "c5" on Data,
     * toggle 'r', 'w', 'm' hotkeys, Escape. */
    static const struct menu_input debug_evs[] = {
        { 0, 0, 0, 0, '1' },
        { 0, 0, 0, 0, 'a' },
        { 0, 0, 0, 0, '2' },
        { 0, 0, 0, 0, 'f' },
        { 0, 1, 0, 0, 0   }, /* -> Data */
        { 0, 0, 0, 0, 'c' },
        { 0, 0, 0, 0, '5' },
        { 0, 0, 0, 0, 'r' },
        { 0, 0, 0, 0, 'w' },
        { 0, 0, 0, 0, 'm' },
        { 0, 0, 0, 1, 0   }, /* Escape */
    };
    run_events(debug_evs, (unsigned)(sizeof(debug_evs) / sizeof(debug_evs[0])));
    (void)mainmenu_debug();

    CHECK_EQ_U32(fake_fpga_get_reg(REG_FREEZE_ADDR), 0x1A2Fu);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_FREEZE_DATA_CTRL),
                 (uint16_t)(0xC5u | (1u << FREEZE_READ_BIT) |
                            (1u << FREEZE_WRITE_BIT) | (1u << FREEZE_MATCH_BIT)));
}

static uint16_t core_options_reg(void) { return fake_fpga_get_reg(REG_CORE_OPTIONS); }

static void test_options_menu(void)
{
    CHECK(fpga_bus_init() == FPGA_OK);
    machine_config_init();
    machine_config_apply_all(1);
    console_init();
    CHECK_EQ_U32(core_options_reg(), 0u);

    /* Every core option, then Exit in the menu itself. The Atari must reboot. */
    static const struct menu_input change_evs[] = {
        { 0, 6, 0, 0, 0 },  /* -> Options */
        { 0, 0, 1, 0, 0 },
        { 1, 0, 0, 0, 0 },  /* stereo */
        { 1, 0, 0, 0, 0 },  /* mono */
        { 1, 0, 0, 0, 0 },  /* still mono */
        { 0, 2, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },  /* VBXE off */
        { 0, 1, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },  /* SIO FIFO off */
        { 0, 9, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },  /* Exit */
        { 0, 0, 0, 1, 0 },
    };
    run_events(change_evs, (unsigned)(sizeof(change_evs) / sizeof(change_evs[0])));
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_COLD_REBOOT);
    CHECK_EQ_U32(core_options_reg(), 0x0Eu);

    /* An FPGA reset (video PLL change) clears the register: it must come back. */
    fake_fpga_set_reg(REG_CORE_OPTIONS, 0u);
    CHECK_EQ_U32((unsigned)machine_apply_video(VIDEO_MODE_RGB, 1, 0, 0), 0u);
    CHECK_EQ_U32(core_options_reg(), 0x0Eu);
    CHECK_EQ_U32((unsigned)(fake_fpga_get_reg(REG_CONTROL) &
                            ((1u << CTRL_RESET_BIT) | (1u << CTRL_COLD_RESET_BIT))), 0u);

    /* There and back again is no change, so no reboot. */
    static const struct menu_input same_evs[] = {
        { 0, 6, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 0, 2, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 0, 0, 0, 1, 0 },
        { 0, 0, 0, 1, 0 },
    };
    run_events(same_evs, (unsigned)(sizeof(same_evs) / sizeof(same_evs[0])));
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_RESUME);

    /* A build without them: None, and no change. */
    machine_config_init();
    machine_config_apply_all(1);
    fake_fpga_set_reg(REG_CORE_FEATURES, 0u);
    static const struct menu_input none_evs[] = {
        { 0, 0, 1, 0, 0 },
        { 0, 1, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 0, 1, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 0, 0, 0, 1, 0 },
        { 0, 0, 0, 1, 0 },
    };
    struct menu_input none_all[8] = { { 0, 6, 0, 0, 0 } };
    memcpy(&none_all[1], none_evs, sizeof(none_evs));
    run_events(none_all, 8u);
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_RESUME);
    CHECK_EQ_U32(core_options_reg(), 0u);

    /* Turbo freezer: only on with a ROM and the user's switch. */
    machine_set_freezer_enable(1);
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_FREEZER_EN_BIT)) != 0);
    machine_set_freezer_off(1);
    CHECK(!machine_get_freezer_enable());
    machine_reboot(MACHINE_REBOOT_COLD);
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_FREEZER_EN_BIT)) == 0);
    machine_set_freezer_off(0);
    CHECK((fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_FREEZER_EN_BIT)) != 0);
}

static void check_settings_regs(uint32_t w0, uint32_t w1)
{
    CHECK_EQ_U32(fake_fpga_get_reg(REG_POKEYMAX_SET0), w0 & 0xFFFFu);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_POKEYMAX_SET1), w0 >> 16);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_POKEYMAX_SET2), w1 & 0xFFFFu);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_POKEYMAX_SET3), w1 >> 16);
}

/* What pokeycfg on the Atari does when it stores. */
static void atari_stores(uint32_t w0, uint32_t w1)
{
    fake_fpga_set_reg(REG_POKEYMAX_SET0, (uint16_t)w0);
    fake_fpga_set_reg(REG_POKEYMAX_SET1, (uint16_t)(w0 >> 16));
    fake_fpga_set_reg(REG_POKEYMAX_SET2, (uint16_t)w1);
    fake_fpga_set_reg(REG_POKEYMAX_SET3, (uint16_t)(w1 >> 16));
}

static void test_pokeymax_setup(void)
{
    static const struct menu_input look_evs[] = {
        { 0, 6, 0, 0, 0 },  /* -> Options, then out again */
        { 0, 0, 1, 0, 0 },
        { 0, 0, 0, 1, 0 },
        { 0, 0, 0, 1, 0 },
    };
    static const struct menu_input default_evs[] = {
        { 0, 6, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 0, 1, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },  /* PokeyMAX setup */
        { 0, 0, 0, 1, 0 },
        { 0, 0, 0, 1, 0 },
    };
    uint32_t words[2];

    CHECK(fpga_bus_init() == FPGA_OK);
    machine_config_init();
    machine_config_apply_all(1);
    console_init();
    CHECK(machine_pokeymax_is_default());

    /* Stored by the Atari: it is running with them or will at RESET, so opening
     * the menu must not reboot it. */
    atari_stores(0x1F003F22u, 0x04BC5031u);
    CHECK(!machine_pokeymax_is_default());
    run_events(look_evs, 4u);
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_RESUME);
    check_settings_regs(0x1F003F22u, 0x04BC5031u);

    /* A video PLL change resets the FPGA, which clears the store. */
    host_platform_clear_settings_at_video(1);
    CHECK_EQ_U32((unsigned)machine_apply_video(VIDEO_MODE_RGB, 1, 0, 0), 0u);
    host_platform_clear_settings_at_video(0);
    check_settings_regs(0x1F003F22u, 0x04BC5031u);

    /* Back to the defaults, which needs a reboot. */
    run_events(default_evs, 6u);
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_COLD_REBOOT);
    check_settings_regs(0u, 0u);

    /* The FIFO turned off in pokeycfg is off in the menu too, and Fire there
     * turns it on, without touching the other settings. */
    static const struct menu_input fifo_evs[] = {
        { 0, 6, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },
        { 0, 3, 0, 0, 0 },
        { 0, 0, 1, 0, 0 },  /* SIO FIFO */
        { 0, 0, 0, 1, 0 },
        { 0, 0, 0, 1, 0 },
    };
    atari_stores(0x04BC5071u, 0x1F003F22u);
    CHECK(machine_sio_fifo_is_off());
    machine_set_sound_mode(SOUND_MODE_STEREO);  /* the core ignores them */
    CHECK(!machine_sio_fifo_is_off());
    machine_set_sound_mode(SOUND_MODE_POKEYMAX);
    run_events(fifo_evs, 6u);
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_COLD_REBOOT);
    check_settings_regs(0x04BC5031u, 0x1F003F22u);
    CHECK_EQ_U32(core_options_reg(), 0u);

    /* Off again is the menu's own switch; on also when both have it off. */
    run_events(fifo_evs, 6u);
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_COLD_REBOOT);
    CHECK(machine_sio_fifo_is_off());
    check_settings_regs(0x04BC5031u, 0x1F003F22u);
    CHECK_EQ_U32(core_options_reg(), 0x08u);
    atari_stores(0x04BC5071u, 0x1F003F22u);
    run_events(fifo_evs, 6u);
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_COLD_REBOOT);
    CHECK(!machine_sio_fifo_is_off());
    check_settings_regs(0x04BC5031u, 0x1F003F22u);
    CHECK_EQ_U32(core_options_reg(), 0u);

    /* An FPGA build without the store keeps what the profile had. */
    words[0] = 0x11112222u; words[1] = 0x33334444u;
    machine_set_pokeymax_settings(words);
    fake_fpga_set_reg(REG_CORE_FEATURES, 0u);
    atari_stores(0u, 0u);
    machine_get_pokeymax_settings(words);
    CHECK_EQ_U32(words[0], 0x11112222u);
    CHECK_EQ_U32(words[1], 0x33334444u);
}

static void test_mainmenu_devices_and_cart(void)
{
    struct SimpleFile *f = new_file();

    CHECK(fpga_bus_init() == FPGA_OK);
    machine_config_init();
    mainmenu_clear_drives();
    cartridge_eject();
    mount_fresh();
    CHECK(sd_media_is_mounted());
    file_selector_set_dir("/");

    /* Populate RAM disk with two valid ATR disks and one CAR cart. */
    uint8_t atr_hdr[16];
    memset(atr_hdr, 0, sizeof(atr_hdr));
    atr_hdr[0] = 0x96u; atr_hdr[1] = 0x02u; /* ATR magic 0x0296 */
    atr_hdr[2] = 0x80u; atr_hdr[3] = 0x00u; /* 128 paragraphs (2 KB) */
    atr_hdr[4] = 0x80u; atr_hdr[5] = 0x00u; /* 128-byte sectors */
    int wr = 0;
    CHECK(file_create("/A_DISK.ATR", f) == SimpleFile_OK);
    CHECK(file_write(f, atr_hdr, 16, &wr) == SimpleFile_OK && wr == 16);
    file_close(f);
    CHECK(file_create("/B_DISK.ATR", f) == SimpleFile_OK);
    CHECK(file_write(f, atr_hdr, 16, &wr) == SimpleFile_OK && wr == 16);
    file_close(f);
    write_car_file("/MYCART.CAR", 1, 8192, 0x77, 0);

    /* Drive 1: Right -> selector -> pick A_DISK.ATR (first ATR)
     * Drive 2: Down, Right -> selector -> Down to B_DISK.ATR -> Fire
     * Drive 2: Fire -> swap D2 with D1 (now D1=B_DISK.ATR, D2=A_DISK.ATR)
     * Drive 2: Left -> eject D2 (now D2 empty)
     * Cart (row 4): Down, Down, Right -> selector -> Fire MYCART.CAR -> exits with COLD_REBOOT */
    static const struct menu_input dev_evs[] = {
        {  1, 0, 0, 0, 0 }, /* D1 Right -> open selector */
        {  0, 0, 1, 0, 0 }, /* Fire -> A_DISK.ATR */
        {  0, 1, 0, 0, 0 }, /* -> D2 */
        {  1, 0, 0, 0, 0 }, /* D2 Right -> open selector */
        {  0, 1, 0, 0, 0 }, /* Down -> B_DISK.ATR */
        {  0, 0, 1, 0, 0 }, /* Fire -> B_DISK.ATR */
        {  0, 0, 1, 0, 0 }, /* D2 Fire -> swap with D1 */
        { -1, 0, 0, 0, 0 }, /* D2 Left -> eject D2 */
        {  0, 1, 0, 0, 0 }, /* -> D3 */
        {  0, 1, 0, 0, 0 }, /* -> D4 */
        {  0, 1, 0, 0, 0 }, /* -> Cart */
        {  1, 0, 0, 0, 0 }, /* Cart Right -> open selector */
        {  0, 0, 1, 0, 0 }, /* Fire -> MYCART.CAR -> loads & exits with COLD_REBOOT */
    };
    run_events(dev_evs, (unsigned)(sizeof(dev_evs) / sizeof(dev_evs[0])));
    CHECK_EQ_U32((unsigned)mainmenu_devices(), (unsigned)MAINMENU_RES_COLD_REBOOT);

    CHECK(strcmp(mainmenu_drive_name(0), "B_DISK.ATR") == 0);
    CHECK(strcmp(mainmenu_drive_name(1), "") == 0);
    CHECK_EQ_U32(fake_fpga_get_reg(REG_CART), TC_MODE_8K);
    CHECK(strcmp(cartridge_name(), "MYCART.CAR") == 0);

    unmount();
    free(f);
}

static void write_rom_file(const char *path, uint32_t bytes, uint8_t seed)
{
    struct SimpleFile *f = new_file();
    uint8_t page[512];
    int wr = 0;

    CHECK(file_create(path, f) == SimpleFile_OK);
    uint32_t off = 0u;
    while (off < bytes) {
        uint32_t n = bytes - off;
        if (n > sizeof(page)) n = sizeof(page);
        for (uint32_t i = 0u; i < n; i++) page[i] = (uint8_t)(seed + ((off + i) & 0xFFu));
        CHECK(file_write(f, page, (int)n, &wr) == SimpleFile_OK && (uint32_t)wr == n);
        off += n;
    }
    file_close(f);
    free(f);
}

static uint8_t sdram_byte(uint32_t phys_word, uint32_t off)
{
    uint32_t ap_off = fpga_aperture_seek(ROM_APERTURE, phys_word);
    uint8_t b = 0u;
    CHECK(fpga_aperture_read8(ROM_APERTURE, ap_off + off, &b) == FPGA_OK);
    return b;
}

static void test_profiles_and_roms(void)
{
    struct SimpleFile *f = new_file();

    CHECK(fpga_bus_init() == FPGA_OK);
    host_platform_flash_reset();
    machine_config_init();
    profiles_init();
    mount_fresh();
    CHECK(sd_media_is_mounted());

    /* Blank flash returns -1 cleanly and leaves defaults intact */
    CHECK(profile_load_flash(1, 0) != 0);
    CHECK_EQ_U32(machine_get_cpu_turbo(), 1u);
    CHECK_EQ_U32(machine_get_key_type(), KEY_TYPE_ISO);

    /* Create test ROM files: 16K XL OS, 10K 800 OS, 8K BASIC, 64K Freezer */
    write_rom_file("/XL_OS.ROM",   ROM_OS_BYTES,      0xA0u);
    write_rom_file("/OS800.ROM",   ROM_OS800_BYTES,   0x50u);
    write_rom_file("/BASIC1.ROM",  ROM_BASIC_BYTES,   0x30u);
    write_rom_file("/BASIC2.ROM",  ROM_BASIC_BYTES,   0x70u);
    write_rom_file("/FREEZER.ROM", ROM_FREEZER_BYTES, 0xC0u);

    /* Profile 1: 16K XL OS + BASIC1 + Freezer + custom settings */
    CHECK(file_open_name("/XL_OS.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_OS);
    file_close(f);
    CHECK(file_open_name("/BASIC1.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_BASIC);
    file_close(f);
    CHECK(file_open_name("/FREEZER.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_FREEZER);
    file_close(f);
    CHECK(machine_get_freezer_enable());
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0u), 0xA0u);
    CHECK_EQ_U32(sdram_byte(ROM_BASIC_PHYS_WORD, 0u), 0x30u);
    CHECK_EQ_U32(sdram_byte(ROM_FREEZER_PHYS_WORD, 0u), 0xC0u);

    machine_set_cpu_turbo(8u, 1);
    machine_set_drive_turbo(3u);
    machine_set_system(0, 6u);
    machine_set_key_type(KEY_TYPE_ISO);
    machine_set_fujinet_mode(FUJINET_MODE_NODISK);
    machine_set_sound_mode(SOUND_MODE_MONO);
    machine_set_sio_fifo_off(1);
    machine_set_freezer_off(1);
    atari_stores(0x12345678u, 0x9ABCDEF0u);
    CHECK(machine_apply_video(VIDEO_MODE_VGA, 0, 1, 0) == 0);
    CHECK(profile_save_flash(1) == 0);

    /* Profile 2: 10K 800 OS (verify 0xFF pad + 0x1800 payload) + BASIC2 + ANSI */
    CHECK(file_open_name("/OS800.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_OS);
    file_close(f);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0x0000u), 0xFFu);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0x1800u), 0x50u);
    CHECK(file_open_name("/BASIC2.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_BASIC);
    file_close(f);

    machine_set_cpu_turbo(1u, 0);
    machine_set_drive_turbo(0u);
    machine_set_system(1, 4u);
    machine_set_key_type(KEY_TYPE_ANSI);
    machine_set_fujinet_mode(FUJINET_MODE_OFF);
    machine_set_sound_mode(SOUND_MODE_POKEYMAX);
    machine_set_vbxe_off(1);
    machine_set_sio_fifo_off(0);
    machine_set_freezer_off(0);
    atari_stores(0u, 0u);
    CHECK(machine_apply_video(VIDEO_MODE_HDMI, 1, 0, 0) == 0);
    CHECK(profile_save_flash(2) == 0);

    /* Simulate cold reboot (wipe in-memory config & SDRAM ROM areas) */
    machine_config_init();
    profiles_init();
    uint32_t ap_os = fpga_aperture_seek(ROM_APERTURE, ROM_OS_PHYS_WORD);
    CHECK(fpga_aperture_fill8(ROM_APERTURE, ap_os, 0x00u, ROM_OS_BYTES) == FPGA_OK);
    uint32_t ap_frz = fpga_aperture_seek(ROM_APERTURE, ROM_FREEZER_PHYS_WORD);
    CHECK(fpga_aperture_fill8(ROM_APERTURE, ap_frz, 0x00u, 256u) == FPGA_OK);

    /* Reload Profile 1 -> restores settings + XL OS + BASIC1 + shared Freezer */
    CHECK(profile_load_flash(1, 1) == 0);
    CHECK_EQ_U32(machine_get_cpu_turbo(), 8u);
    CHECK_EQ_U32((unsigned)machine_get_cpu_vblank_only(), 1u);
    CHECK_EQ_U32(machine_get_drive_turbo(), 3u);
    CHECK_EQ_U32(machine_get_ram_select(), 6u);
    CHECK_EQ_U32(machine_get_key_type(), KEY_TYPE_ISO);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_NODISK);
    CHECK_EQ_U32(machine_get_video_mode(), VIDEO_MODE_VGA);
    CHECK_EQ_U32((unsigned)machine_get_tv_pal(), 0u);
    CHECK_EQ_U32(core_options_reg(), 0x0Au); /* mono, no SIO FIFO */
    check_settings_regs(0x12345678u, 0x9ABCDEF0u);
    CHECK(profile_has_freezer_rom());
    CHECK(!machine_get_freezer_enable());
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0u), 0xA0u);
    CHECK_EQ_U32(sdram_byte(ROM_BASIC_PHYS_WORD, 0u), 0x30u);
    CHECK_EQ_U32(sdram_byte(ROM_BRAM_OS_PHYS_WORD, 0u), 0xA0u);
    CHECK_EQ_U32(sdram_byte(ROM_BRAM_BASIC_PHYS_WORD, 0u), 0x30u);
    CHECK_EQ_U32(sdram_byte(ROM_FREEZER_PHYS_WORD, 0u), 0xC0u);
    CHECK(strcmp(profile_rom_name(), "XL_OS.ROM") == 0);

    /* Switch to Profile 2 -> restores 400/800 + ANSI + 10K OS + BASIC2 */
    CHECK(profile_load_flash(2, 1) == 0);
    CHECK_EQ_U32((unsigned)machine_get_atari800_mode(), 1u);
    CHECK_EQ_U32(machine_get_ram_select(), 4u);
    CHECK_EQ_U32(machine_get_key_type(), KEY_TYPE_ANSI);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_OFF);
    CHECK_EQ_U32(core_options_reg(), 0x04u); /* just VBXE off */
    check_settings_regs(0u, 0u);
    CHECK(machine_get_freezer_enable());
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0x0000u), 0xFFu);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0x1800u), 0x50u);
    CHECK_EQ_U32(sdram_byte(ROM_BASIC_PHYS_WORD, 0u), 0x70u);

    /* Re-save Profile 1 with only settings changed (no ROM reload) -> keeps XL_OS
     * AND preserves sibling Profile 2 sharing Sector 6 via SDRAM staging. */
    profiles_init();
    machine_set_cpu_turbo(16u, 0);
    CHECK(profile_save_flash(1) == 0);
    profiles_init();
    CHECK(profile_load_flash(2, 0) == 0);
    CHECK_EQ_U32((unsigned)machine_get_atari800_mode(), 1u);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0x1800u), 0x50u);
    CHECK_EQ_U32(sdram_byte(ROM_BASIC_PHYS_WORD, 0u), 0x70u);
    CHECK(profile_load_flash(1, 0) == 0);
    CHECK_EQ_U32(machine_get_cpu_turbo(), 16u);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0u), 0xA0u);
    CHECK_EQ_U32(sdram_byte(ROM_BASIC_PHYS_WORD, 0u), 0x30u);

    /* Corrupt a byte in Profile 2 flash -> CRC rejects without clobbering state */
    uint8_t zero = 0x00u;
    CHECK(platform_flash_write(FLASH_SLOT_PROFILES, PROFILE_SUBSLOT_BYTES + 20u, &zero, 1u) == 0);
    CHECK(profile_load_flash(2, 0) != 0);
    CHECK_EQ_U32(machine_get_cpu_turbo(), 16u);

    /* Save /TONNERE.CFG to SD, reset settings, then reload SD override */
    machine_set_cpu_turbo(4u, 1);
    machine_set_key_type(KEY_TYPE_ANSI);
    machine_set_fujinet_mode(FUJINET_MODE_ON);
    machine_set_sound_mode(SOUND_MODE_STEREO);
    machine_set_vbxe_off(1);
    machine_set_sio_fifo_off(1);
    machine_set_freezer_off(1);
    atari_stores(0x0BADF00Du, 0x00000001u);
    CHECK(profile_save_sd() == 0);

    machine_config_init();
    CHECK_EQ_U32(machine_get_cpu_turbo(), 1u);
    CHECK_EQ_U32(machine_get_key_type(), KEY_TYPE_ISO);
    unsigned ov = profile_load_sd(1);
    CHECK((ov & PROF_SD_SETTINGS) != 0u);
    CHECK_EQ_U32(machine_get_cpu_turbo(), 4u);
    CHECK_EQ_U32((unsigned)machine_get_cpu_vblank_only(), 1u);
    CHECK_EQ_U32(machine_get_key_type(), KEY_TYPE_ANSI);
    CHECK_EQ_U32(core_options_reg(), 0x0Du);
    check_settings_regs(0x0BADF00Du, 0x00000001u);
    CHECK(machine_get_freezer_off());

    /* SD ROM auto-override (/atarixl.rom) */
    write_rom_file("/atarixl.rom", ROM_OS_BYTES, 0x99u);
    ov = profile_load_sd(0);
    CHECK((ov & PROF_SD_ROMS) != 0u);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0u), 0x99u);

    unmount();
    free(f);
}

static void write_pack_from_flash(const char *path, const int include_prof[PROFILE_COUNT],
                                  int include_freezer, int corrupt_file_off)
{
    struct SimpleFile *f = new_file();
    uint8_t page[512];
    int wr = 0;

    CHECK(file_create(path, f) == SimpleFile_OK);

    /* Sector 6 (0x00000..0x1FFFF): 4 x 32 KB profile sub-slots */
    for (int p = 0; p < PROFILE_COUNT; p++) {
        uint32_t sub_base = (uint32_t)p * PROFILE_SUBSLOT_BYTES;
        for (uint32_t off = 0u; off < PROFILE_SUBSLOT_BYTES; off += sizeof(page)) {
            uint32_t n = sizeof(page);
            if (include_prof[p]) {
                CHECK(platform_flash_read(FLASH_SLOT_PROFILES, sub_base + off, page, n) == 0);
            } else {
                memset(page, 0xFF, n);
            }
            uint32_t file_off = sub_base + off;
            if (corrupt_file_off >= 0 &&
                (uint32_t)corrupt_file_off >= file_off &&
                (uint32_t)corrupt_file_off < file_off + n) {
                page[(uint32_t)corrupt_file_off - file_off] ^= 0x55u;
            }
            CHECK(file_write(f, page, (int)n, &wr) == SimpleFile_OK && (uint32_t)wr == n);
        }
    }

    /* Sector 7 (0x20000..0x3FFFF): 128 KB shared Freezer ROM */
    for (uint32_t off = 0u; off < PROFILE_PACK_SECTOR_BYTES; off += sizeof(page)) {
        uint32_t n = sizeof(page);
        if (include_freezer) {
            CHECK(platform_flash_read(FLASH_SLOT_FREEZER, off, page, n) == 0);
        } else {
            memset(page, 0xFF, n);
        }
        uint32_t file_off = PROFILE_PACK_FREEZER_OFF + off;
        if (corrupt_file_off >= 0 &&
            (uint32_t)corrupt_file_off >= file_off &&
            (uint32_t)corrupt_file_off < file_off + n) {
            page[(uint32_t)corrupt_file_off - file_off] ^= 0x55u;
        }
        CHECK(file_write(f, page, (int)n, &wr) == SimpleFile_OK && (uint32_t)wr == n);
    }

    file_write_flush();
    file_close(f);
    free(f);
}

static void test_profile_flash_pack(void)
{
    struct SimpleFile *f = new_file();

    CHECK(fpga_bus_init() == FPGA_OK);
    host_platform_flash_reset();
    machine_config_init();
    profiles_init();
    mount_fresh();
    CHECK(sd_media_is_mounted());

    /* Create source ROMs and populate Freezer + P1 + P3 in flash */
    write_rom_file("/PK_OS1.ROM",  ROM_OS_BYTES,      0x11u);
    write_rom_file("/PK_BAS1.ROM", ROM_BASIC_BYTES,   0x22u);
    write_rom_file("/PK_OS3.ROM",  ROM_OS800_BYTES,   0x33u);
    write_rom_file("/PK_FRZ.ROM",  ROM_FREEZER_BYTES, 0x44u);

    CHECK(file_open_name("/PK_OS1.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_OS);
    file_close(f);
    CHECK(file_open_name("/PK_BAS1.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_BASIC);
    file_close(f);
    CHECK(file_open_name("/PK_FRZ.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_FREEZER);
    file_close(f);
    machine_set_cpu_turbo(8u, 1);
    machine_set_key_type(KEY_TYPE_ISO);
    machine_set_fujinet_mode(FUJINET_MODE_NODISK);
    CHECK(profile_save_flash(1) == 0);

    profiles_init();
    CHECK(file_open_name("/PK_OS3.ROM", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_load_rom_file(f), (unsigned)ROM_KIND_OS);
    file_close(f);
    machine_set_cpu_turbo(2u, 0);
    machine_set_system(1, 3u);
    machine_set_key_type(KEY_TYPE_ANSI);
    CHECK(profile_save_flash(3) == 0);

    /* Export valid 256 KB pack (P1 + P3 + Freezer; P2 & P4 blank) and a corrupt pack */
    const int inc[PROFILE_COUNT] = { 1, 0, 1, 0 };
    write_pack_from_flash("/PROFILES.BIN", inc, 1, -1);
    write_pack_from_flash("/BADPACK.BIN",  inc, 1,
                          (int)((2u * PROFILE_SUBSLOT_BYTES) + 256u + ROM_BASIC_BYTES + 17u));

    /* Wipe flash completely, then pre-populate P2 so we verify blank slots preserve P2 */
    host_platform_flash_reset();
    machine_config_init();
    profiles_init();
    machine_set_cpu_turbo(16u, 0);
    machine_set_fujinet_mode(FUJINET_MODE_OFF);
    CHECK(profile_save_flash(2) == 0);

    /* Corrupt pack must be rejected in Pass 1 WITHOUT touching any slot (including P2) */
    CHECK(file_open_name("/BADPACK.BIN", f) == SimpleFile_OK);
    CHECK(profile_flash_pack_file(f) < 0);
    file_close(f);
    CHECK(profile_load_flash(1, 0) != 0);
    CHECK(profile_load_flash(2, 0) == 0);
    CHECK_EQ_U32(machine_get_cpu_turbo(), 16u);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_OFF);

    /* Wrong-size file must also be rejected cleanly */
    CHECK(file_open_name("/PK_OS1.ROM", f) == SimpleFile_OK);
    CHECK(profile_flash_pack_file(f) < 0);
    file_close(f);

    /* Valid 640 KB pack flashes exactly 3 slots (Freezer, P1, P3) and preserves P2 */
    CHECK(file_open_name("/PROFILES.BIN", f) == SimpleFile_OK);
    CHECK_EQ_U32((unsigned)profile_flash_pack_file(f), 3u);
    file_close(f);

    /* Verify P1 + Freezer restored from flash pack */
    machine_config_init();
    profiles_init();
    uint32_t ap_os = fpga_aperture_seek(ROM_APERTURE, ROM_OS_PHYS_WORD);
    CHECK(fpga_aperture_fill8(ROM_APERTURE, ap_os, 0x00u, ROM_OS_BYTES) == FPGA_OK);
    uint32_t ap_frz = fpga_aperture_seek(ROM_APERTURE, ROM_FREEZER_PHYS_WORD);
    CHECK(fpga_aperture_fill8(ROM_APERTURE, ap_frz, 0x00u, 256u) == FPGA_OK);

    CHECK(profile_load_flash(1, 0) == 0);
    CHECK_EQ_U32(machine_get_cpu_turbo(), 8u);
    CHECK_EQ_U32((unsigned)machine_get_cpu_vblank_only(), 1u);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_NODISK);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0u), 0x11u);
    CHECK_EQ_U32(sdram_byte(ROM_BASIC_PHYS_WORD, 0u), 0x22u);
    CHECK_EQ_U32(sdram_byte(ROM_FREEZER_PHYS_WORD, 0u), 0x44u);
    CHECK(machine_get_freezer_enable());

    /* Verify P2 was untouched by the blank slot in PROFILES.BIN */
    CHECK(profile_load_flash(2, 0) == 0);
    CHECK_EQ_U32(machine_get_cpu_turbo(), 16u);
    CHECK_EQ_U32(machine_get_fujinet_mode(), FUJINET_MODE_OFF);

    /* Verify P3 (10K 800 OS + ANSI) restored cleanly */
    CHECK(profile_load_flash(3, 0) == 0);
    CHECK_EQ_U32((unsigned)machine_get_atari800_mode(), 1u);
    CHECK_EQ_U32(machine_get_ram_select(), 3u);
    CHECK_EQ_U32(machine_get_key_type(), KEY_TYPE_ANSI);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0x0000u), 0xFFu);
    CHECK_EQ_U32(sdram_byte(ROM_OS_PHYS_WORD, 0x1800u), 0x33u);

    /* Slot 4 remained blank */
    CHECK(profile_load_flash(4, 0) != 0);
    CHECK_EQ_U32((unsigned)profile_slot_valid(1), 1u);
    CHECK_EQ_U32((unsigned)profile_slot_valid(2), 1u);
    CHECK_EQ_U32((unsigned)profile_slot_valid(3), 1u);
    CHECK_EQ_U32((unsigned)profile_slot_valid(4), 0u);

    /* F11 UI feedback: selecting empty Profile 4 and pressing Fire shows
     * "Profile:4 (empty)" and "Profile 4 is empty" on the menu screen. */
    profile_set_active(4);
    const struct menu_input empty_evs[] = {
        { 0, 0, 1, 0, 0 },  /* Fire on Profile 4 (row 0) */
        { 0, 0, 0, 1, 0 },  /* Escape */
    };
    run_events(empty_evs, (unsigned)(sizeof(empty_evs) / sizeof(empty_evs[0])));
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_RESUME);
    CHECK(screen_has("Profile:4 (empty)"));
    CHECK(screen_has("Profile 4 is empty"));

    /* Selecting saved Profile 1 via hotkey '1' shows "Profile:1 (saved)" and
     * "Loaded Profile 1". */
    const struct menu_input load_evs[] = {
        { 0, 0, 0, 0, '1' },
        { 0, 0, 0, 1, 0 },
    };
    run_events(load_evs, (unsigned)(sizeof(load_evs) / sizeof(load_evs[0])));
    CHECK_EQ_U32((unsigned)mainmenu_settings(), (unsigned)MAINMENU_RES_RESUME);
    CHECK(screen_has("Profile:1 (saved)"));
    CHECK(screen_has("Loaded Profile 1"));

    unmount();
    free(f);
}

void run_menu_tests(void)
{
    CHECK(fpga_bus_init() == FPGA_OK);
    CHECK(tx_event_flags_create(&s_events, "t_menu_ev") == TX_SUCCESS);
    CHECK(tx_semaphore_create(&s_go, "t_menu_go", 0) == TX_SUCCESS);
    CHECK(tx_semaphore_create(&s_done, "t_menu_done", 1) == TX_SUCCESS);
    CHECK(tx_thread_create(&s_prod, "menu_prod", producer, 0,
                           (ULONG *)s_prod_stack, sizeof s_prod_stack,
                           18, 18, TX_NO_TIME_SLICE, TX_AUTO_START) == TX_SUCCESS);
    menu_input_init();
    machine_config_init();
    profiles_init();
    drive_emulator_init();
    sd_media_attach(sd_media_hw_host(), s_arena, ARENA_BYTES, &s_events);
    menu_status_enable(0);

    test_fileutils();
    test_display_menu();
    mount_fresh();
    test_selector_pick();
    test_selector_no_media();
    test_hotkey_freezes();
    test_machine_config_and_reboot();
    test_cartridge_loader();
    test_mainmenu_settings_and_debug();
    test_options_menu();
    test_pokeymax_setup();
    test_mainmenu_devices_and_cart();
    test_profiles_and_roms();
    test_profile_flash_pack();

    tx_semaphore_get(&s_done, TX_WAIT_FOREVER);
    sd_media_detach();
    tx_event_flags_delete(&s_events);
}
