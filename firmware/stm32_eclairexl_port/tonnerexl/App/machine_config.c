/*
 * machine_config.c — shadowed Atari/FPGA configuration and reboot control.
 */
#include "machine_config.h"

#include "app_threads.h"
#include "atari_drive_emulator.h"
#include "console_text.h"
#include "fpga_bus.h"
#include "logger.h"
#include "platform.h"
#include "tx_api.h"
#if defined(FPGA_BUS_STM32)
#include "adc_dma.h"
#include "paddle_bringup.h"
#endif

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
    uint8_t  fujinet_mode;
    uint8_t  key_type;
    uint8_t  freezer_enable;
    uint8_t  freezer_off;
    uint8_t  sound_mode;
    uint8_t  vbxe_off;
    uint8_t  sio_fifo_off;
    uint32_t pokeymax[2];     /* copy: pokeycfg may have changed the FPGA's */
    uint16_t debug_addr;
    uint8_t  debug_data;
    uint8_t  debug_read;
    uint8_t  debug_write;
    uint8_t  debug_match;
} s_cfg;

static int                       s_pll_inited;
static platform_video_standard_t s_pll_std;
static platform_video_refresh_t  s_pll_ref;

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
    "52K",
    "4MB(Axlon)"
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

static const char *const k_fujinet_name[] = {
    "On",
    "NoDisk",
    "Off"
};

static const char *const k_sound_name[] = {
    "PokeyMAX",
    "Stereo POKEY",
    "Mono POKEY"
};

static const char *const k_key_type_name[] = {
    "ISO",
    "ANSI"
};

static platform_video_standard_t video_to_standard(uint8_t mode)
{
    /* Match EclaireXL mainmenu.c: HDMI(3), DVI(4), VGA(5) run the scandoubler
     * at 480p/576p ED pixel clock; RGB/SCANDOUBLE/SVIDEO/COMPOSITE use the
     * authentic Atari PAL/NTSC master clock. */
    return (mode >= VIDEO_MODE_HDMI && mode <= VIDEO_MODE_VGA)
               ? STANDARD_ED
               : STANDARD_ORIGINAL;
}

static platform_video_refresh_t video_to_refresh(platform_video_standard_t std,
                                                 uint8_t tv_pal)
{
    if (tv_pal) return REFRESH_PAL_50;
    /* scandoubler_hdmi runs 480p at 27.000 MHz / (858 * 525) = 59.940060 Hz,
     * which matches SI5351_MODE_480_NTSC (REFRESH_NTSC_5994, even MS0=24).
     * Original analogue modes only exist under REFRESH_NTSC_60. */
    return (std == STANDARD_ED) ? REFRESH_NTSC_5994 : REFRESH_NTSC_60;
}

static void push_core_options(void)
{
    fpga_set_core_options(s_cfg.sound_mode, s_cfg.vbxe_off, s_cfg.sio_fifo_off);
}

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
    s_cfg.fujinet_mode    = FUJINET_MODE_ON;
    s_cfg.key_type        = KEY_TYPE_ISO;
    s_cfg.freezer_enable  = 0u;
    s_cfg.freezer_off     = 0u;
    s_cfg.sound_mode      = SOUND_MODE_POKEYMAX;
    s_cfg.vbxe_off        = 0u;
    s_cfg.sio_fifo_off    = 0u;
    s_cfg.pokeymax[0]     = 0u;
    s_cfg.pokeymax[1]     = 0u;
    s_cfg.debug_addr      = 0u;
    s_cfg.debug_data      = 0u;
    s_cfg.debug_read      = 0u;
    s_cfg.debug_write     = 0u;
    s_cfg.debug_match     = 0u;

    s_pll_inited          = 0;
    s_pll_std             = STANDARD_ED;
    s_pll_ref             = REFRESH_PAL_50;
}

void machine_config_apply_all(int apply_pll)
{
    fpga_set_performance(s_cfg.cpu_turbo, s_cfg.cpu_vblank_only);
    push_core_options();
    machine_set_pokeymax_settings(s_cfg.pokeymax);
    fpga_core_set_freezer(machine_get_freezer_enable());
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
        s_pll_std    = video_to_standard(s_cfg.video_mode);
        s_pll_ref    = video_to_refresh(s_pll_std, s_cfg.tv_pal);
        s_pll_inited = 1;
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

    platform_video_standard_t std = video_to_standard(s_cfg.video_mode);
    platform_video_refresh_t  ref = video_to_refresh(std, s_cfg.tv_pal);
    int pll_changed = (!s_pll_inited || std != s_pll_std || ref != s_pll_ref);
    int rc = 0;
    uint16_t magic = FPGA_IFACE_MAGIC;

    if (pll_changed) {
        /* Reprogramming the Si5351 drops FPGA PLL lock briefly, causing
         * reset_gen to assert MASTER_RESET_N across fsmc_adaptor + atari800core
         * (wiping VIDEO/PERFORMANCE/RAMCONFIG/CONTROL/IRQ_ENABLE and ANTIC's
         * display list). Stop the circular ADC->DMA->FSMC streams so FSMC NWAIT
         * during reset cannot trigger an ADC overrun, switch the Si5351, wait
         * for the FPGA to come back out of reset, then restore all FPGA state,
         * IRQs, ADC DMA streams, and any active menu display. */
        uint16_t saved_irq_en = fpga_irq_enabled();
#if defined(FPGA_BUS_STM32)
        int restart_adc = !paddle_bringup_owns_adc2();
        if (restart_adc) {
            adc_dma_paddle_stop();
            adc_dma_audio_stop();
        }
#endif
        /* The reset also clears what pokeycfg stored, so fetch it first. */
        uint32_t settings[2];
        machine_get_pokeymax_settings(settings);
        rc = platform_set_video(std, ref);
        if (rc == 0) {
            s_pll_std    = std;
            s_pll_ref    = ref;
            s_pll_inited = 1;
#if defined(FPGA_BUS_STM32)
            /* Wait for Si5351 lock + reset_gen STABLE_CYCLES (~1.2 ms) + SDRAM init. */
            tx_thread_sleep(5);
            magic = 0u;
            for (int tries = 0; tries < 50; tries++) {
                magic = fpga_iface_magic();
                if (magic == FPGA_IFACE_MAGIC) break;
                tx_thread_sleep(1);
            }
#endif
            machine_config_apply_all(0);
            if (s_cfg.sound_mode != SOUND_MODE_POKEYMAX || !machine_pokeymax_is_default()) {
                /* The sound chips took the default mode and settings at that
                 * reset, so they need another one now that ours are back. */
                fpga_core_set_cold_reset(1);
                fpga_core_set_reset(1);
                tx_thread_sleep(2);
                fpga_core_set_reset(0);
                fpga_core_set_cold_reset(0);
            }
            drive_emulator_on_fpga_reset();
            fpga_irq_clear(0x1Fu);
            fpga_irq_enable(saved_irq_en);
            if (menu_is_active()) {
                console_setup_display();
                console_init();
            }
        }
#if defined(FPGA_BUS_STM32)
        if (restart_adc) {
            adc_dma_paddle_pins_release();
            (void)adc_dma_paddle_start();
            (void)adc_dma_audio_start();
        }
#endif
    } else {
        fpga_set_video(s_cfg.video_mode, s_cfg.tv_pal,
                       s_cfg.scanlines, s_cfg.csync);
    }

    log_printf("video: mode=%s tv=%s scan=%u csync=%u pll=%s(%d) magic=%04X\r\n",
               k_video_name[s_cfg.video_mode], k_tv_name[s_cfg.tv_pal],
               (unsigned)s_cfg.scanlines, (unsigned)s_cfg.csync,
               pll_changed ? "changed" : "kept", rc, (unsigned)magic);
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

uint8_t machine_get_fujinet_mode(void) { return s_cfg.fujinet_mode; }

void machine_set_fujinet_mode(uint8_t mode)
{
    if (mode > FUJINET_MODE_MAX) mode = FUJINET_MODE_MAX;
    s_cfg.fujinet_mode = mode;

    switch (mode) {
    case FUJINET_MODE_ON:
        platform_esp_uart_write("@FN SIO ON\r\n@FN DRIVES ON\r\n");
        break;
    case FUJINET_MODE_NODISK:
        platform_esp_uart_write("@FN SIO ON\r\n@FN DRIVES OFF\r\n");
        break;
    case FUJINET_MODE_OFF:
    default:
        platform_esp_uart_write("@FN SIO OFF\r\n");
        break;
    }
    log_printf("fujinet: mode=%s\r\n", k_fujinet_name[s_cfg.fujinet_mode]);
}

const char *machine_fujinet_mode_str(uint8_t mode)
{
    if (mode > FUJINET_MODE_MAX) mode = FUJINET_MODE_MAX;
    return k_fujinet_name[mode];
}

uint8_t machine_get_key_type(void) { return s_cfg.key_type; }

void machine_set_key_type(uint8_t type)
{
    if (type > KEY_TYPE_MAX) type = KEY_TYPE_MAX;
    s_cfg.key_type = type;
}

const char *machine_key_type_str(uint8_t type)
{
    if (type > KEY_TYPE_MAX) type = KEY_TYPE_MAX;
    return k_key_type_name[type];
}

uint8_t machine_get_sound_mode(void) { return s_cfg.sound_mode; }

void machine_set_sound_mode(uint8_t mode)
{
    if (mode > SOUND_MODE_MAX) mode = SOUND_MODE_MAX;
    s_cfg.sound_mode = mode;
    push_core_options();
}

const char *machine_sound_mode_str(uint8_t mode)
{
    if (mode > SOUND_MODE_MAX) mode = SOUND_MODE_MAX;
    return k_sound_name[mode];
}

int machine_get_vbxe_off(void) { return s_cfg.vbxe_off != 0u; }

void machine_set_vbxe_off(int off)
{
    s_cfg.vbxe_off = off ? 1u : 0u;
    push_core_options();
}

int machine_get_sio_fifo_off(void) { return s_cfg.sio_fifo_off != 0u; }

void machine_set_sio_fifo_off(int off)
{
    s_cfg.sio_fifo_off = off ? 1u : 0u;
    push_core_options();
}

static int has_feature(int bit) { return (fpga_core_features() & (1u << bit)) != 0u; }
int machine_has_pokeymax(void) { return has_feature(CORE_FEAT_POKEYMAX_BIT); }
int machine_has_vbxe(void)     { return has_feature(CORE_FEAT_VBXE_BIT); }
int machine_has_sio_fifo(void) { return has_feature(CORE_FEAT_SIO_FIFO_BIT); }
int machine_has_pokeymax_store(void) { return has_feature(CORE_FEAT_PM_STORE_BIT); }

/* The FPGA's are the newest. Without a store, just keep what the profile had. */
void machine_get_pokeymax_settings(uint32_t words[2])
{
    if (machine_has_pokeymax_store()) fpga_get_pokeymax_settings(s_cfg.pokeymax);
    words[0] = s_cfg.pokeymax[0];
    words[1] = s_cfg.pokeymax[1];
}

void machine_set_pokeymax_settings(const uint32_t words[2])
{
    s_cfg.pokeymax[0] = words[0];
    s_cfg.pokeymax[1] = words[1];
    fpga_set_pokeymax_settings(s_cfg.pokeymax);
}

int machine_pokeymax_is_default(void)
{
    uint32_t words[2];
    machine_get_pokeymax_settings(words);
    return words[0] == 0u && words[1] == 0u;
}

/* The core only uses what pokeycfg stored with the sound on PokeyMAX. */
static int pokeymax_fifo_off(void)
{
    uint32_t words[2];
    if (s_cfg.sound_mode != SOUND_MODE_POKEYMAX || !machine_has_pokeymax_store()) return 0;
    machine_get_pokeymax_settings(words);
    return (words[0] & POKEYMAX_SET_FIFO_OFF) != 0u;
}

int machine_sio_fifo_is_off(void)
{
    return machine_get_sio_fifo_off() || pokeymax_fifo_off();
}

void machine_switch_sio_fifo(int on)
{
    if (on && pokeymax_fifo_off()) {
        uint32_t words[2];
        machine_get_pokeymax_settings(words);
        words[0] &= ~POKEYMAX_SET_FIFO_OFF;
        machine_set_pokeymax_settings(words);
    }
    machine_set_sio_fifo_off(!on);
}

void machine_get_core_state(struct machine_core_state *state)
{
    state->options = (uint16_t)(s_cfg.sound_mode | (s_cfg.vbxe_off << 2) | (s_cfg.sio_fifo_off << 3));
    machine_get_pokeymax_settings(state->pokeymax);
}

int machine_core_changed(const struct machine_core_state *old)
{
    struct machine_core_state now;
    machine_get_core_state(&now);
    return now.options != old->options || now.pokeymax[0] != old->pokeymax[0] ||
           now.pokeymax[1] != old->pokeymax[1];
}

int machine_get_freezer_off(void) { return s_cfg.freezer_off != 0u; }

void machine_set_freezer_off(int off)
{
    s_cfg.freezer_off = off ? 1u : 0u;
    fpga_core_set_freezer(machine_get_freezer_enable());
}

int machine_get_freezer_enable(void)
{
    return s_cfg.freezer_enable != 0u && s_cfg.freezer_off == 0u;
}

void machine_set_freezer_enable(int on)
{
    s_cfg.freezer_enable = on ? 1u : 0u;
    fpga_core_set_freezer(machine_get_freezer_enable());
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
    machine_reboot_hold(mode, NULL);
}

/* After the reboot key is let go, stay in reset this long so the user can
 * still be holding (or just have let go of) Option when the OS samples it. */
#define MACHINE_REBOOT_SETTLE_TICKS ((TX_TIMER_TICKS_PER_SECOND * 15u) / 100u)

void machine_reboot_hold(int mode, int (*hold)(void))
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
        fpga_core_set_freezer(machine_get_freezer_enable());
        /* Bracket CONTROL(0) reset inside CONTROL(5) cold-reset qualifier so
         * both XL/XE and 400/800 modes assert hard reset_atari with zero RNMI
         * glitch on either edge. */
        fpga_core_set_cold_reset(1);
        fpga_core_set_reset(1);
        tx_thread_sleep(2);
        if (hold) {
            while (hold()) tx_thread_sleep(1);
            tx_thread_sleep(MACHINE_REBOOT_SETTLE_TICKS ? MACHINE_REBOOT_SETTLE_TICKS : 1u);
        }
        fpga_core_set_reset(0);
        fpga_core_set_cold_reset(0);
    } else {
        fpga_core_set_reset(1);
        tx_thread_sleep(2);
        fpga_core_set_reset(0);
    }
    tx_thread_sleep(1);
    fpga_core_set_pause(0);
}
