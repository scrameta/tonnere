/*
 * mainmenu.c — EclaireXL Devices (F11), Debug, and Settings (F12) menus.
 */
#include "mainmenu.h"

#include "atari_drive_emulator.h"
#include "cartridge.h"
#include "console_text.h"
#include "fileselector.h"
#include "fpga_bus.h"
#include "logger.h"
#include "machine_config.h"
#include "menu.h"
#include "profiles.h"
#include "sd_media.h"
#include "simplefile.h"
#include "usb_joystick.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* Shared scratch SimpleFile buffer for file_selector() / cartridge loading.
 * Kept static to avoid putting ~600-856 bytes on the menu thread stack. */
#define MENU_FILE_SLOT 1024u
static uint8_t s_menu_file_mem[MENU_FILE_SLOT] __attribute__((aligned(8)));
static struct SimpleFile *s_menu_file;

static struct SimpleFile *menu_file_handle(void)
{
    if (!s_menu_file) {
        if (file_struct_size() > (int)sizeof(s_menu_file_mem)) {
            log_printf("menu: SimpleFile needs %d bytes, have %u\r\n",
                       file_struct_size(), (unsigned)sizeof(s_menu_file_mem));
            return 0;
        }
        memset(s_menu_file_mem, 0, sizeof(s_menu_file_mem));
        s_menu_file = (struct SimpleFile *)s_menu_file_mem;
    }
    return s_menu_file;
}

static unsigned char to_upper_ascii(unsigned char c)
{
    if (c >= 'a' && c <= 'z') return (unsigned char)(c - ('a' - 'A'));
    return c;
}

const char *mainmenu_drive_name(int drive)
{
    return drive_mounted_name(drive);
}

const char *mainmenu_drive_path(int drive)
{
    return drive_mounted_path(drive);
}

void mainmenu_clear_drives(void)
{
    drive_eject_all();
}

/* =========================================================================
 * Debug breakpoint menu (ported from EclaireXL mainmenu.c)
 * ========================================================================= */

struct edit_number_state {
    uint8_t col;
    uint8_t mask;
    uint8_t default_shift;
};

struct debug_menu_data {
    struct edit_number_state state[2];
};

static void debug_data_init(struct debug_menu_data *d)
{
    d->state[0].col           = 0;
    d->state[0].mask          = 0x3u;
    d->state[0].default_shift = 12;
    d->state[1].col           = 0;
    d->state[1].mask          = 0x1u;
    d->state[1].default_shift = 4;
}

static void debug_display_hex(unsigned int num, const struct edit_number_state *st)
{
    int shift = st->default_shift;
    int col = 0;
    int base_inv = console_inverse();

    console_puts("0x");
    while (shift >= 0) {
        unsigned int val = (num >> shift) & 0xFu;
        console_set_inverse(st->col == col ? !base_inv : base_inv);
        console_printf("%1X", val);
        shift -= 4;
        col++;
    }
    console_set_inverse(base_inv);
}

static int hex_digit_to_val(unsigned char digit, unsigned int *val)
{
    digit = to_upper_ascii(digit);
    if (digit >= '0' && digit <= '9') {
        *val = (unsigned int)(digit - '0');
        return 1;
    }
    if (digit >= 'A' && digit <= 'F') {
        *val = 10u + (unsigned int)(digit - 'A');
        return 1;
    }
    return 0;
}

static int debug_edit_number(struct edit_number_state *st,
                             const struct menu_input *in,
                             unsigned int *data)
{
    unsigned int val = 0;
    int changed = 0;

    if (in->key > 0 && hex_digit_to_val((unsigned char)in->key, &val)) {
        int shift = (int)st->default_shift - (int)st->col * 4;
        unsigned int mask = 0xFu << shift;
        *data = (*data & ~mask) | (val << shift);
        st->col = (uint8_t)((st->col + 1u) & st->mask);
        changed = 1;
    } else if (in->key == -1 || in->x < 0) {
        st->col = (uint8_t)((st->col - 1u) & st->mask);
    } else if (in->x > 0) {
        st->col = (uint8_t)((st->col + 1u) & st->mask);
    }
    return changed;
}

static void menu_print_debug_addr(void *menu_data, void *user_data)
{
    struct debug_menu_data *d = (struct debug_menu_data *)menu_data;
    (void)user_data;
    console_puts("Addr:");
    debug_display_hex(machine_get_debug_addr(), &d->state[0]);
}

static void menu_print_debug_data(void *menu_data, void *user_data)
{
    struct debug_menu_data *d = (struct debug_menu_data *)menu_data;
    (void)user_data;
    console_puts("Data:");
    debug_display_hex(machine_get_debug_data(), &d->state[1]);
}

static void menu_print_debug_mode(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_puts("Mode:");
    if (machine_get_debug_read())       console_puts("Read ");
    if (machine_get_debug_write())      console_puts("Write ");
    if (machine_get_debug_data_match()) console_puts("Match ");
}

static int menu_act_debug_addr(void *menu_data, struct menu_input *in, void *user_data)
{
    struct debug_menu_data *d = (struct debug_menu_data *)menu_data;
    unsigned int addr = machine_get_debug_addr();
    (void)user_data;
    if (debug_edit_number(&d->state[0], in, &addr)) {
        machine_set_debug_addr((uint16_t)addr);
    }
    return 0;
}

static int menu_act_debug_data(void *menu_data, struct menu_input *in, void *user_data)
{
    struct debug_menu_data *d = (struct debug_menu_data *)menu_data;
    unsigned int val = machine_get_debug_data();
    (void)user_data;
    if (debug_edit_number(&d->state[1], in, &val)) {
        machine_set_debug_ctrl((uint8_t)val,
                               machine_get_debug_read(),
                               machine_get_debug_write(),
                               machine_get_debug_data_match());
    }
    return 0;
}

static void menu_debug_hotkeys(void *menu_data, unsigned char key)
{
    (void)menu_data;
    switch (to_upper_ascii(key)) {
    case 'R':
        machine_set_debug_ctrl(machine_get_debug_data(),
                               !machine_get_debug_read(),
                               machine_get_debug_write(),
                               machine_get_debug_data_match());
        break;
    case 'W':
        machine_set_debug_ctrl(machine_get_debug_data(),
                               machine_get_debug_read(),
                               !machine_get_debug_write(),
                               machine_get_debug_data_match());
        break;
    case 'M':
        machine_set_debug_ctrl(machine_get_debug_data(),
                               machine_get_debug_read(),
                               machine_get_debug_write(),
                               !machine_get_debug_data_match());
        break;
    default:
        break;
    }
}

int mainmenu_debug(void)
{
    struct menu_entry entries[] = {
        { menu_print_debug_addr, { .val = 0 }, menu_act_debug_addr,
          MENU_FLAG_KEYPRESS | MENU_FLAG_MOVE },
        { menu_print_debug_data, { .val = 1 }, menu_act_debug_data,
          MENU_FLAG_KEYPRESS | MENU_FLAG_MOVE },
        { menu_print_debug_mode, { .val = 0 }, 0, 0 },
        { 0, { .txt = 0 }, 0, 0 },
        { 0, { .txt = "Exit" }, 0, MENU_FLAG_EXIT | MENU_FLAG_FINAL }
    };
    struct debug_menu_data data;

    debug_data_init(&data);
    return display_menu("Debug", entries, menu_debug_hotkeys, &data);
}

/* =========================================================================
 * Devices menu (F11)
 * ========================================================================= */

struct devices_menu_data {
    int exit_result;
};

static void pick_drive_image(int drive)
{
    struct SimpleFile *f;

    if (drive < 0 || drive >= MAINMENU_DRIVE_COUNT) return;
    if (!sd_media_is_mounted()) return;
    f = menu_file_handle();
    if (!f) return;

    file_init(f);
    file_selector_filter = filter_disks;
    file_selector(f);
    if (file_name(f)[0] != '\0') {
        char path[128];
        strncpy(path, file_path(f), sizeof(path) - 1u);
        path[sizeof(path) - 1u] = '\0';
        /* Close selector's temporary FileX handle BEFORE drive_mount() opens
         * the same file for write (FileX refuses duplicate write opens). */
        file_close(f);
        if (drive_mount(drive, path) == 0) {
            log_printf("menu: D%d = %s\r\n", drive + 1, path);
        }
    }
}

static int pick_cart_image(void)
{
    struct SimpleFile *f;
    uint8_t mode = 0;

    if (!sd_media_is_mounted()) return 0;
    f = menu_file_handle();
    if (!f) return 0;

    file_init(f);
    file_selector_set_type("CAR");
    file_selector_filter = filter_specified;
    file_selector(f);
    if (file_name(f)[0] != '\0') {
        mode = cartridge_load_and_select(f);
        file_close(f);
    }
    return mode != 0 ? 1 : 0;
}

static void menu_print_drive(void *menu_data, void *user_data)
{
    int drive = (int)(intptr_t)user_data;
    const char *name = drive_mounted_name(drive);
    (void)menu_data;
    console_printf("Drive %d:%s", drive + 1, name);
}

static void menu_print_cart(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_printf("Cart: %s", cartridge_name());
}

static int menu_act_drive(void *menu_data, struct menu_input *in, void *user_data)
{
    int drive = (int)(intptr_t)user_data;
    (void)menu_data;

    if (!in || in->x > 0) {
        pick_drive_image(drive);
    } else if (in->x < 0) {
        drive_eject(drive);
        log_printf("menu: D%d ejected\r\n", drive + 1);
    } else if (in->fire && drive != 0) {
        drive_swap(drive, 0);
        log_printf("menu: swapped D%d with D1\r\n", drive + 1);
    }
    return 0;
}

static int menu_act_cart(void *menu_data, struct menu_input *in, void *user_data)
{
    struct devices_menu_data *d = (struct devices_menu_data *)menu_data;
    (void)user_data;

    if (!in || in->x > 0) {
        if (pick_cart_image()) {
            d->exit_result = MAINMENU_RES_COLD_REBOOT;
            return 1;
        }
    } else if (in->x < 0) {
        cartridge_eject();
    }
    return 0;
}

static void menu_print_rotate_usb(void *menu_data, void *user_data)
{
    unsigned n = usb_joystick_count();
    (void)menu_data;
    (void)user_data;
    if (n == 0u) {
        console_puts("Rotate USB joysticks (0)");
    } else if (n == 1u) {
        console_printf("Rotate USB joysticks (P%u)", usb_joystick_primary_port() + 1u);
    } else {
        console_printf("Rotate USB joysticks (%u:P%u)", n, usb_joystick_primary_port() + 1u);
    }
}

static int menu_act_rotate_usb(void *menu_data, struct menu_input *in, void *user_data)
{
    (void)menu_data;
    (void)in;
    (void)user_data;
    usb_joystick_rotate();
    log_printf("menu: USB joysticks rotated (count=%u primary=P%u)\r\n",
               usb_joystick_count(), usb_joystick_primary_port() + 1u);
    return 0;
}

static int menu_act_open_debug(void *menu_data, struct menu_input *in, void *user_data)
{
    (void)menu_data;
    (void)in;
    (void)user_data;
    (void)mainmenu_debug();
    return 0;
}

static int menu_act_cold_reboot(void *menu_data, struct menu_input *in, void *user_data)
{
    int *res = (int *)menu_data;
    (void)in;
    (void)user_data;
    *res = MAINMENU_RES_COLD_REBOOT;
    return 1;
}

static void menu_devices_hotkeys(void *menu_data, unsigned char key)
{
    struct devices_menu_data *d = (struct devices_menu_data *)menu_data;
    unsigned char k = to_upper_ascii(key);

    if (k >= '1' && k <= '4') {
        pick_drive_image((int)(k - '1'));
    } else if (k == 'C') {
        if (pick_cart_image()) {
            d->exit_result = MAINMENU_RES_COLD_REBOOT;
        }
    } else if (k == 'R') {
        usb_joystick_rotate();
    } else if (k == 'D') {
        (void)mainmenu_debug();
    }
}

int mainmenu_devices(void)
{
    struct menu_entry entries[] = {
        { menu_print_drive, { .user_data = (void *)(intptr_t)0 }, menu_act_drive,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE | MENU_FLAG_SD },
        { menu_print_drive, { .user_data = (void *)(intptr_t)1 }, menu_act_drive,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE | MENU_FLAG_SD },
        { menu_print_drive, { .user_data = (void *)(intptr_t)2 }, menu_act_drive,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE | MENU_FLAG_SD },
        { menu_print_drive, { .user_data = (void *)(intptr_t)3 }, menu_act_drive,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE | MENU_FLAG_SD },
        { menu_print_cart, { .val = 0 }, menu_act_cart,
          MENU_FLAG_MOVE | MENU_FLAG_SD | MENU_FLAG_MAYEXIT },
        { 0, { .txt = 0 }, 0, 0 },
        { menu_print_rotate_usb, { .val = 0 }, menu_act_rotate_usb, MENU_FLAG_FIRE },
        { 0, { .txt = "Debug" }, menu_act_open_debug, MENU_FLAG_FIRE },
        { 0, { .txt = "Cold Reboot" }, menu_act_cold_reboot,
          MENU_FLAG_FIRE | MENU_FLAG_MAYEXIT },
        { 0, { .txt = 0 }, 0, 0 },
        { 0, { .txt = "Exit" }, 0, MENU_FLAG_EXIT | MENU_FLAG_FINAL }
    };
    struct devices_menu_data data;
    data.exit_result = MAINMENU_RES_RESUME;

    (void)display_menu("Devices", entries, menu_devices_hotkeys, &data);
    return data.exit_result;
}

/* =========================================================================
 * Options menu (from the settings menu): core hardware on/off, and FujiNet
 * ========================================================================= */

static void print_switch(const char *name, int present, int off)
{
    console_printf("%s:%s", name, !present ? "None" : off ? "Off" : "On");
}

static void menu_print_sound(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_printf("Sound:%s", machine_has_pokeymax()
                                   ? machine_sound_mode_str(machine_get_sound_mode())
                                   : "None");
}

static int menu_act_sound(void *menu_data, struct menu_input *in, void *user_data)
{
    int mode = (int)machine_get_sound_mode();
    (void)menu_data;
    (void)user_data;

    if (!machine_has_pokeymax()) return 0;
    if (in->fire) {
        mode = (mode + 1) % (SOUND_MODE_MAX + 1);
    } else {
        mode += in->x;
        if (mode < 0) mode = 0;
        if (mode > SOUND_MODE_MAX) mode = SOUND_MODE_MAX;
    }
    machine_set_sound_mode((uint8_t)mode);
    return 0;
}

static void menu_print_pokeymax_setup(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_printf("PokeyMAX setup:%s", !machine_has_pokeymax_store() ? "None"
                                      : machine_pokeymax_is_default() ? "Default"
                                                                      : "Custom");
}

/* pokeycfg makes them; here they can only go back to the defaults. */
static int menu_act_pokeymax_setup(void *menu_data, struct menu_input *in, void *user_data)
{
    static const uint32_t defaults[2] = { 0u, 0u };
    (void)menu_data;
    (void)in;
    (void)user_data;
    if (machine_has_pokeymax_store()) machine_set_pokeymax_settings(defaults);
    return 0;
}

static void menu_print_vbxe(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    print_switch("VBXE", machine_has_vbxe(), machine_get_vbxe_off());
}

static int menu_act_vbxe(void *menu_data, struct menu_input *in, void *user_data)
{
    (void)menu_data;
    (void)in;
    (void)user_data;
    if (machine_has_vbxe()) machine_set_vbxe_off(!machine_get_vbxe_off());
    return 0;
}

static void menu_print_sio_fifo(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    print_switch("SIO FIFO", machine_has_sio_fifo(), machine_get_sio_fifo_off());
}

static int menu_act_sio_fifo(void *menu_data, struct menu_input *in, void *user_data)
{
    (void)menu_data;
    (void)in;
    (void)user_data;
    if (machine_has_sio_fifo()) machine_set_sio_fifo_off(!machine_get_sio_fifo_off());
    return 0;
}

static void menu_print_turbo_freezer(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    print_switch("Turbo freezer", profile_has_freezer_rom(), machine_get_freezer_off());
}

static int menu_act_turbo_freezer(void *menu_data, struct menu_input *in, void *user_data)
{
    (void)menu_data;
    (void)in;
    (void)user_data;
    if (profile_has_freezer_rom()) machine_set_freezer_off(!machine_get_freezer_off());
    return 0;
}

static void menu_print_fujinet(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_printf("FujiNet:%s",
                   machine_fujinet_mode_str(machine_get_fujinet_mode()));
}

static int menu_act_fujinet(void *menu_data, struct menu_input *in, void *user_data)
{
    int mode = (int)machine_get_fujinet_mode();
    (void)menu_data;
    (void)user_data;

    if (in->fire) {
        mode = (mode + 1) % (FUJINET_MODE_MAX + 1);
    } else {
        mode += in->x;
        if (mode < 0) mode = 0;
        if (mode > FUJINET_MODE_MAX) mode = FUJINET_MODE_MAX;
    }
    machine_set_fujinet_mode((uint8_t)mode);
    return 0;
}

static int menu_act_open_options(void *menu_data, struct menu_input *in, void *user_data)
{
    struct menu_entry entries[] = {
        { menu_print_sound, { .val = 0 }, menu_act_sound,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_pokeymax_setup, { .val = 0 }, menu_act_pokeymax_setup,
          MENU_FLAG_FIRE },
        { menu_print_vbxe, { .val = 0 }, menu_act_vbxe,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_sio_fifo, { .val = 0 }, menu_act_sio_fifo,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_turbo_freezer, { .val = 0 }, menu_act_turbo_freezer,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_fujinet, { .val = 0 }, menu_act_fujinet,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { 0, { .txt = 0 }, 0, 0 },
        { 0, { .txt = "Exit" }, 0, MENU_FLAG_EXIT | MENU_FLAG_FINAL }
    };
    (void)menu_data;
    (void)in;
    (void)user_data;
    (void)display_menu("Options", entries, 0, 0);
    return 0;
}

/* =========================================================================
 * Settings menu (F12)
 * ========================================================================= */

struct settings_menu_data {
    int  exit_result;   /* first field so shared reboot actions can write it */
    int  video_mode;
    int  tv_pal;
    int  scanlines;
    int  csync;
    char status_msg[38];
};

static void settings_sync_video(struct settings_menu_data *d)
{
    d->video_mode = machine_get_video_mode();
    d->tv_pal     = machine_get_tv_pal();
    d->scanlines  = machine_get_scanlines();
    d->csync      = machine_get_csync();
}

static void menu_print_cpu(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_printf("CPU:%ux%s", (unsigned)machine_get_cpu_turbo(),
                   machine_get_cpu_vblank_only() ? " VB only" : "");
}

static int menu_act_cpu(void *menu_data, struct menu_input *in, void *user_data)
{
    int turbo = (int)machine_get_cpu_turbo();
    int vbl = machine_get_cpu_vblank_only();
    (void)menu_data;
    (void)user_data;

    if (in->fire) vbl = !vbl;
    if (in->x > 0) turbo <<= 1;
    if (in->x < 0) turbo >>= 1;
    if (turbo > 32) turbo = 32;
    if (turbo < 1)  turbo = 1;
    machine_set_cpu_turbo((uint8_t)turbo, vbl);
    return 0;
}

static void menu_print_drive_turbo(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_printf("Drive Turbo:%s",
                   machine_drive_turbo_str(machine_get_drive_turbo()));
}

static int menu_act_drive_turbo(void *menu_data, struct menu_input *in, void *user_data)
{
    int turbo = (int)machine_get_drive_turbo() + in->x;
    (void)menu_data;
    (void)user_data;

    if (turbo < 0) turbo = 0;
    if (turbo > (int)MACHINE_MAX_DRIVE_TURBO) turbo = (int)MACHINE_MAX_DRIVE_TURBO;
    machine_set_drive_turbo((uint8_t)turbo);
    return 0;
}

static void menu_print_system(void *menu_data, void *user_data)
{
    int a800 = machine_get_atari800_mode();
    uint8_t ram = machine_get_ram_select();
    (void)menu_data;
    (void)user_data;
    console_printf("System:%s %s", machine_ram_str(a800, ram),
                   machine_system_str(a800));
}

static int menu_act_system(void *menu_data, struct menu_input *in, void *user_data)
{
    int a800 = machine_get_atari800_mode();
    int ram = (int)machine_get_ram_select() + in->x;
    (void)menu_data;
    (void)user_data;

    if (in->fire) a800 = !a800;
    int max_ram = a800 ? (int)MACHINE_MAX_RAM_800 : (int)MACHINE_MAX_RAM_XL;
    if (ram < 0) ram = 0;
    if (ram > max_ram) ram = max_ram;
    machine_set_system(a800, (uint8_t)ram);
    return 0;
}

static void menu_print_profile(void *menu_data, void *user_data)
{
    int p = profile_active();
    (void)menu_data;
    (void)user_data;
    console_printf("Profile:%d (%s)", p,
                   profile_slot_valid(p) ? "saved" : "empty");
}

static void settings_load_profile(struct settings_menu_data *d, int p)
{
    profile_set_active(p);
    if (profile_load_flash(p, 1) == 0) {
        settings_sync_video(d);
        snprintf(d->status_msg, sizeof(d->status_msg), "Loaded Profile %d", p);
    } else {
        snprintf(d->status_msg, sizeof(d->status_msg), "Profile %d is empty", p);
    }
}

static int menu_act_profile(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    int p = profile_active() + in->x;
    (void)user_data;

    if (p < PROFILE_MIN) p = PROFILE_MIN;
    if (p > PROFILE_MAX) p = PROFILE_MAX;
    profile_set_active(p);

    if (in->x != 0) {
        d->status_msg[0] = '\0';
    }
    if (in->fire) {
        settings_load_profile(d, p);
    }
    return 0;
}

static void menu_print_rom(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_printf("ROM:%s", profile_rom_name());
}

static int menu_act_rom(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)in;
    (void)user_data;

    if (!sd_media_is_mounted()) return 0;
    struct SimpleFile *f = menu_file_handle();
    if (!f) return 0;

    file_init(f);
    file_selector_set_type("ROM");
    file_selector_filter = filter_specified;
    file_selector(f);
    if (file_name(f)[0] != '\0') {
        enum profile_rom_kind kind = profile_load_rom_file(f);
        file_close(f);
        switch (kind) {
        case ROM_KIND_OS:
            snprintf(d->status_msg, sizeof(d->status_msg), "Loaded OS ROM");
            break;
        case ROM_KIND_BASIC:
            snprintf(d->status_msg, sizeof(d->status_msg), "Loaded BASIC ROM");
            break;
        case ROM_KIND_FREEZER:
            snprintf(d->status_msg, sizeof(d->status_msg), "Loaded Freezer ROM");
            break;
        default:
            snprintf(d->status_msg, sizeof(d->status_msg), "Invalid ROM size!");
            break;
        }
    }
    return 0;
}

static void menu_print_keyboard(void *menu_data, void *user_data)
{
    (void)menu_data;
    (void)user_data;
    console_printf("Keyboard:%s", machine_key_type_str(machine_get_key_type()));
}

static int menu_act_keyboard(void *menu_data, struct menu_input *in, void *user_data)
{
    (void)menu_data;
    (void)in;
    (void)user_data;
    machine_set_key_type(machine_get_key_type() ? KEY_TYPE_ISO : KEY_TYPE_ANSI);
    return 0;
}

static void menu_print_video_mode(void *menu_data, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)user_data;
    console_printf("Mode:%s", machine_video_mode_str((uint8_t)d->video_mode));
}

static int menu_act_video_mode(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)user_data;

    d->video_mode += in->x;
    if (d->video_mode < 0) d->video_mode = 0;
    if (d->video_mode > VIDEO_MODE_MAX) d->video_mode = VIDEO_MODE_MAX;
    return 0;
}

static void menu_print_tv(void *menu_data, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)user_data;
    console_printf("TV standard:%s", machine_tv_standard_str(d->tv_pal));
}

static int menu_act_tv(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)in;
    (void)user_data;
    d->tv_pal = !d->tv_pal;
    return 0;
}

static void menu_print_scanlines(void *menu_data, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)user_data;
    console_printf("Scanlines:%d", d->scanlines);
}

static int menu_act_scanlines(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)in;
    (void)user_data;
    d->scanlines = !d->scanlines;
    return 0;
}

static void menu_print_csync(void *menu_data, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)user_data;
    console_printf("Composite sync:%d", d->csync);
}

static int menu_act_csync(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)in;
    (void)user_data;
    d->csync = !d->csync;
    return 0;
}

static int menu_act_apply_video(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)in;
    (void)user_data;
    (void)machine_apply_video((uint8_t)d->video_mode, d->tv_pal,
                              d->scanlines, d->csync);
    return 0;
}

static int menu_act_save_flash(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    int p = profile_active();
    (void)in;
    (void)user_data;

    console_clear();
    console_goto(0, 0);
    console_printf("Flashing Profile %d...\r\nDO NOT POWER OFF", p);
    console_flush();
    if (profile_save_flash(p) == 0) {
        snprintf(d->status_msg, sizeof(d->status_msg), "Saved Profile %d", p);
    } else {
        snprintf(d->status_msg, sizeof(d->status_msg), "Flash save failed!");
    }
    return 0;
}

static int menu_act_save_sd(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)in;
    (void)user_data;
    if (profile_save_sd() == 0) {
        snprintf(d->status_msg, sizeof(d->status_msg), "Saved /TONNERE.CFG");
    } else {
        snprintf(d->status_msg, sizeof(d->status_msg), "SD save failed!");
    }
    return 0;
}

static int menu_act_flash_pack(void *menu_data, struct menu_input *in, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)in;
    (void)user_data;

    if (!sd_media_is_mounted()) return 0;
    struct SimpleFile *f = menu_file_handle();
    if (!f) return 0;

    file_init(f);
    file_selector_set_type("BIN");
    file_selector_filter = filter_specified;
    file_selector(f);
    if (file_name(f)[0] != '\0') {
        console_clear();
        console_goto(0, 0);
        console_printf("Flashing %s...\r\nDO NOT POWER OFF", file_name(f));
        console_flush();
        int n = profile_flash_pack_file(f);
        file_close(f);
        if (n > 0) {
            settings_load_profile(d, profile_active());
            snprintf(d->status_msg, sizeof(d->status_msg), "Flashed %d slot(s)", n);
        } else if (n == 0) {
            snprintf(d->status_msg, sizeof(d->status_msg), "Pack has no slots");
        } else {
            snprintf(d->status_msg, sizeof(d->status_msg), "Pack invalid / bad CRC!");
        }
    }
    return 0;
}

static int menu_act_warm_reboot(void *menu_data, struct menu_input *in, void *user_data)
{
    int *res = (int *)menu_data;
    (void)in;
    (void)user_data;
    *res = MAINMENU_RES_WARM_REBOOT;
    return 1;
}

static void menu_print_status(void *menu_data, void *user_data)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    (void)user_data;
    if (d && d->status_msg[0] != '\0') {
        console_printf("%s", d->status_msg);
        return;
    }
    console_printf("TonnereXL v%04X %s P%d",
                   (unsigned)fpga_iface_version(),
                   sd_media_is_mounted() ? "SD" : "No SD",
                   profile_active());
}

static void menu_settings_hotkeys(void *menu_data, unsigned char key)
{
    struct settings_menu_data *d = (struct settings_menu_data *)menu_data;
    int apply = 1;
    unsigned char k = to_upper_ascii(key);

    switch (k) {
    case 'P': d->tv_pal     = 1;                     break;
    case 'N': d->tv_pal     = 0;                     break;
    case 'R': d->video_mode = VIDEO_MODE_RGB;        break;
    case 'A': d->video_mode = VIDEO_MODE_SCANDOUBLE; break;
    case 'S': d->video_mode = VIDEO_MODE_SVIDEO;     break;
    case 'H': d->video_mode = VIDEO_MODE_HDMI;       break;
    case 'D': d->video_mode = VIDEO_MODE_DVI;        break;
    case 'V': d->video_mode = VIDEO_MODE_VGA;        break;
    case 'C': d->video_mode = VIDEO_MODE_COMPOSITE;  break;
    case 'Z': d->csync      = !d->csync;             break;
    case 'X': d->scanlines  = !d->scanlines;         break;
    case '1':
    case '2':
    case '3':
    case '4':
        settings_load_profile(d, (int)(k - '0'));
        apply = 0;
        break;
    default:  apply = 0;                             break;
    }

    if (apply) {
        (void)machine_apply_video((uint8_t)d->video_mode, d->tv_pal,
                                  d->scanlines, d->csync);
    }
}

int mainmenu_settings(void)
{
    struct menu_entry entries[] = {
        { menu_print_profile, { .val = 0 }, menu_act_profile,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_cpu, { .val = 0 }, menu_act_cpu,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_drive_turbo, { .val = 0 }, menu_act_drive_turbo,
          MENU_FLAG_MOVE },
        { menu_print_system, { .val = 0 }, menu_act_system,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_rom, { .val = 0 }, menu_act_rom,
          MENU_FLAG_FIRE | MENU_FLAG_SD },
        { menu_print_keyboard, { .val = 0 }, menu_act_keyboard,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { 0, { .txt = "Options" }, menu_act_open_options, MENU_FLAG_FIRE },
        { 0, { .txt = 0 }, 0, 0 },
        { menu_print_video_mode, { .val = 0 }, menu_act_video_mode,
          MENU_FLAG_MOVE },
        { menu_print_tv, { .val = 0 }, menu_act_tv,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_scanlines, { .val = 0 }, menu_act_scanlines,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { menu_print_csync, { .val = 0 }, menu_act_csync,
          MENU_FLAG_MOVE | MENU_FLAG_FIRE },
        { 0, { .txt = "Apply video" }, menu_act_apply_video, MENU_FLAG_FIRE },
        { 0, { .txt = 0 }, 0, 0 },
        { 0, { .txt = "Save Flash" }, menu_act_save_flash, MENU_FLAG_FIRE },
        { 0, { .txt = "Save SD" }, menu_act_save_sd, MENU_FLAG_FIRE | MENU_FLAG_SD },
        { 0, { .txt = "Flash Pack" }, menu_act_flash_pack, MENU_FLAG_FIRE | MENU_FLAG_SD },
        { 0, { .txt = "Warm Reboot" }, menu_act_warm_reboot,
          MENU_FLAG_FIRE | MENU_FLAG_MAYEXIT },
        { 0, { .txt = "Cold Reboot" }, menu_act_cold_reboot,
          MENU_FLAG_FIRE | MENU_FLAG_MAYEXIT },
        { 0, { .txt = "Exit" }, 0, MENU_FLAG_EXIT },
        { menu_print_status, { .val = 0 }, 0, MENU_FLAG_FINAL }
    };
    struct settings_menu_data data;
    struct machine_core_state old_core;
    machine_get_core_state(&old_core);
    memset(&data, 0, sizeof(data));
    data.exit_result = MAINMENU_RES_RESUME;
    settings_sync_video(&data);
    profile_invalidate_slot_cache();

    (void)display_menu("Settings", entries, menu_settings_hotkeys, &data);
    /* Options or another profile: the Atari can't go on with other hardware. */
    if (machine_core_changed(&old_core)) {
        data.exit_result = MAINMENU_RES_COLD_REBOOT;
    }
    return data.exit_result;
}
