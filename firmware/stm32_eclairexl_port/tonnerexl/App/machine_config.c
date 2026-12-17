/*
 * machine_config.c — shadowed Atari/FPGA configuration and reboot control.
 */
#include "machine_config.h"

#include "fpga_bus.h"
#include "logger.h"
#include "platform.h"
#include "tx_api.h"

static struct {
    uint8_t  cpu_turbo;
    uint8_t  cpu_vblank_only;
    uint8_t  drive_turbo;
    uint8_t  ram_select;
    uint8_t  atari800_mode;
    uint8_t  video_mode;
    uint8_t  tv_pal;
    uint8_t  scanlines;
    uint8_t  csync;
    uint8_t  cart_mode;
    uint8_t  freezer_enable;
    uint16_t debug_addr;
    uint8_t  debug_data;
    uint8_t  debug_read;
    uint8_t  debug_write;
    uint8_t  debug_match;
} s_cfg;

static const char *const k_ram_xl[] = {
    "64K",
    "128K",
    "320K(Compy)",
    "320K(Rambo)",
    "576K(Compy)",
    "576K(Rambo)",
    "1MB",
    "4MB"
};

static const char *const k_ram_800[] = {
    "8K",
    "16K",
    "32K",
    "48K",
    "52K"
};

static const char *const k_system_name[] = {
    "XL/XE",
    "400/800"
};

static const char *const k_video_name[] = {
    "RGB",
    "SCANDOUBLE",
    "SVIDEO",
    "HDMI",
    "DVI",
    "VGA",
    "COMPOSITE"
};

static const char *const k_tv_name[] = {
    "NTSC",
    "PAL"
};

static const char *const k_drive_turbo_name[] = {
    "Standard",
    "Fast(6)",
    "Fast(5)",
    "Fast(4)",
    "Fast(3)",
    "Fast(2)",
    "Fast(1)",
    "Fast(0)"
};

static const uint8_t k_drive_turbo_div[] = {
    0x28u, 0x06u, 0x05u, 0x04u, 0x03u, 0x02u, 0x01u, 0x00u
};

static uint8_t clamp_cpu_turbo(uint8_t speed)
{
    if (speed <= 1u)  return 1u;
    if (speed <= 2u)  return 2u;
    if (speed <= 4u)  return 4u;
    if (speed <= 8u)  return 8u;
    if (speed <= 16u) return 16u;
    return 32u;
}

void machine_config_init(void)
{
    s_cfg.cpu_turbo       = 1u;
    s_cfg.cpu_vblank_only = 0u;
    s_cfg.drive_turbo     = 0u;
    s_cfg.ram_select      = 0u;              /* 64K XL/XE — matches current boot */
    s_cfg.atari800_mode   = 0u;
    s_cfg.video_mode      = VIDEO_MODE_HDMI; /* 3 = 480p/576p HDMI */
    s_cfg.tv_pal          = 1u;              /* PAL 50 Hz          */
    s_cfg.scanlines       = 0u;
    s_cfg.csync           = 0u;
    s_cfg.cart_mode       = 0u;
    s_cfg.freezer_enable  = 0u;
    s_cfg.debug_addr      = 0u;
    s_cfg.debug_data      = 0u;
    s_cfg.debug_read      = 0u;
    s_cfg.debug_write     = 0u;
    s_cfg.debug_match     = 0u;
}

void machine_config_apply_all(int apply_pll)
{
    fpga_set_performance(s_cfg.cpu_turbo, s_cfg.cpu_vblank_only);
    fpga_core_set_freezer(s_cfg.freezer_enable);
    fpga_core_set_atari800(s_cfg.atari800_mode);
    fpga_set_ramconfig(s_cfg.ram_select);
    fpga_set_cart(s_cfg.cart_mode);
    fpga_freeze_addr(s_cfg.debug_addr);
    fpga_freeze_data_ctrl(s_cfg.debug_data, s_cfg.debug_read,
                          s_cfg.debug_write, s_cfg.debug_match);
    if (apply_pll) {
        (void)machine_apply_video(s_cfg.video_mode, s_cfg.tv_pal,
                                  s_cfg.scanlines, s_cfg.csync);
    } else {
        fpga_set_video(s_cfg.video_mode, s_cfg.tv_pal,
                       s_cfg.scanlines, s_cfg.csync);
    }
}

uint8_t machine_get_cpu_turbo(void)       { return s_cfg.cpu_turbo; }
int     machine_get_cpu_vblank_only(void) { return s_cfg.cpu_vblank_only != 0u; }

void machine_set_cpu_turbo(uint8_t speed, int vblank_only)
{
    s_cfg.cpu_turbo       = clamp_cpu_turbo(speed);
    s_cfg.cpu_vblank_only = vblank_only ? 1u : 0u;
    fpga_set_performance(s_cfg.cpu_turbo, s_cfg.cpu_vblank_only);
}

uint8_t machine_get_drive_turbo(void) { return s_cfg.drive_turbo; }

void machine_set_drive_turbo(uint8_t idx)
{
    if (idx > MACHINE_MAX_DRIVE_TURBO) idx = MACHINE_MAX_DRIVE_TURBO;
    s_cfg.drive_turbo = idx;
}

const char *machine_drive_turbo_str(uint8_t idx)
{
    if (idx > MACHINE_MAX_DRIVE_TURBO) idx = MACHINE_MAX_DRIVE_TURBO;
    return k_drive_turbo_name[idx];
}

uint8_t machine_drive_turbo_divisor(uint8_t idx)
{
    if (idx > MACHINE_MAX_DRIVE_TURBO) idx = MACHINE_MAX_DRIVE_TURBO;
    return k_drive_turbo_div[idx];
}

int     machine_get_atari800_mode(void) { return s_cfg.atari800_mode != 0u; }
uint8_t machine_get_ram_select(void)    { return s_cfg.ram_select; }

uint8_t machine_max_ram_select(void)
{
    return s_cfg.atari800_mode ? MACHINE_MAX_RAM_800 : MACHINE_MAX_RAM_XL;
}

void machine_set_system(int atari800_mode, uint8_t ram_select)
{
    uint8_t mode = atari800_mode ? 1u : 0u;
    uint8_t max_ram = mode ? MACHINE_MAX_RAM_800 : MACHINE_MAX_RAM_XL;
    if (ram_select > max_ram) ram_select = max_ram;
    s_cfg.atari800_mode = mode;
    s_cfg.ram_select    = ram_select;
    fpga_core_set_atari800(s_cfg.atari800_mode);
    fpga_set_ramconfig(s_cfg.ram_select);
}

const char *machine_ram_str(int atari800_mode, uint8_t ram_select)
{
    if (atari800_mode) {
        if (ram_select > MACHINE_MAX_RAM_800) ram_select = MACHINE_MAX_RAM_800;
        return k_ram_800[ram_select];
    }
    if (ram_select > MACHINE_MAX_RAM_XL) ram_select = MACHINE_MAX_RAM_XL;
    return k_ram_xl[ram_select];
}

const char *machine_system_str(int atari800_mode)
{
    return k_system_name[atari800_mode ? 1 : 0];
}

uint8_t machine_get_video_mode(void) { return s_cfg.video_mode; }
int     machine_get_tv_pal(void)     { return s_cfg.tv_pal != 0u; }
int     machine_get_scanlines(void)  { return s_cfg.scanlines != 0u; }
int     machine_get_csync(void)      { return s_cfg.csync != 0u; }

int machine_apply_video(uint8_t mode, int tv_pal, int scanlines, int csync)
{
    if (mode > VIDEO_MODE_MAX) mode = VIDEO_MODE_MAX;
    s_cfg.video_mode = mode;
    s_cfg.tv_pal     = tv_pal ? 1u : 0u;
    s_cfg.scanlines  = scanlines ? 1u : 0u;
    s_cfg.csync      = csync ? 1u : 0u;

    fpga_set_video(s_cfg.video_mode, s_cfg.tv_pal,
                   s_cfg.scanlines, s_cfg.csync);

    /* Match EclaireXL mainmenu.c: HDMI(3), DVI(4), VGA(5) run the scandoubler
     * at 480p/576p ED pixel clock; RGB/SCANDOUBLE/SVIDEO/COMPOSITE use the
     * authentic Atari PAL/NTSC master clock. */
    platform_video_standard_t std =
        (s_cfg.video_mode >= VIDEO_MODE_HDMI && s_cfg.video_mode <= VIDEO_MODE_VGA)
            ? STANDARD_ED
            : STANDARD_ORIGINAL;
    platform_video_refresh_t ref =
        s_cfg.tv_pal ? REFRESH_PAL_50 : REFRESH_NTSC_60;

    int rc = platform_set_video(std, ref);
    log_printf("video: mode=%s tv=%s scan=%u csync=%u pll=%d\r\n",
               k_video_name[s_cfg.video_mode], k_tv_name[s_cfg.tv_pal],
               (unsigned)s_cfg.scanlines, (unsigned)s_cfg.csync, rc);
    return rc;
}

const char *machine_video_mode_str(uint8_t mode)
{
    if (mode > VIDEO_MODE_MAX) mode = VIDEO_MODE_MAX;
    return k_video_name[mode];
}

const char *machine_tv_standard_str(int tv_pal)
{
    return k_tv_name[tv_pal ? 1 : 0];
}

uint8_t machine_get_cart_mode(void) { return s_cfg.cart_mode; }

void machine_set_cart_mode(uint8_t mode)
{
    s_cfg.cart_mode = (uint8_t)(mode & CART_SEL_MASK);
    fpga_set_cart(s_cfg.cart_mode);
}

int machine_get_freezer_enable(void) { return s_cfg.freezer_enable != 0u; }

void machine_set_freezer_enable(int on)
{
    s_cfg.freezer_enable = on ? 1u : 0u;
    fpga_core_set_freezer(s_cfg.freezer_enable);
}

uint16_t machine_get_debug_addr(void)       { return s_cfg.debug_addr; }
uint8_t  machine_get_debug_data(void)       { return s_cfg.debug_data; }
int      machine_get_debug_read(void)       { return s_cfg.debug_read != 0u; }
int      machine_get_debug_write(void)      { return s_cfg.debug_write != 0u; }
int      machine_get_debug_data_match(void) { return s_cfg.debug_match != 0u; }

void machine_set_debug_addr(uint16_t addr)
{
    s_cfg.debug_addr = addr;
    fpga_freeze_addr(s_cfg.debug_addr);
}

void machine_set_debug_ctrl(uint8_t data, int rd, int wr, int match)
{
    s_cfg.debug_data  = data;
    s_cfg.debug_read  = rd ? 1u : 0u;
    s_cfg.debug_write = wr ? 1u : 0u;
    s_cfg.debug_match = match ? 1u : 0u;
    fpga_freeze_data_ctrl(s_cfg.debug_data, s_cfg.debug_read,
                          s_cfg.debug_write, s_cfg.debug_match);
}

void machine_reboot(int mode)
{
    log_printf("machine: %s reboot\r\n", mode ? "cold" : "warm");
    fpga_core_set_pause(1);
    if (mode != MACHINE_REBOOT_WARM) {
        fpga_core_set_freezer(0);
        /* Clear low base RAM (pages 0..3: OS cold-start flags / vectors live in
         * $0000-$03FF; same 1024-byte clear as reference clear_main_ram()). */
        (void)fpga_atari_write8(0xD301u, 0xFFu);
        (void)fpga_atari_fill8(0x0000u, 0x00u, 1024u);
        if (mode == MACHINE_REBOOT_COLD) {
            /* Poke $D500 to reset emulated cartridge bank-switch register. */
            (void)fpga_atari_write8(0xD500u, 0x00u);
        }
        fpga_core_set_freezer(s_cfg.freezer_enable);
    }
    fpga_core_set_reset(1);
    tx_thread_sleep(2);
    fpga_core_set_reset(0);
    tx_thread_sleep(1);
    fpga_core_set_pause(0);
}
