/*
 * machine_config.h — shadowed Atari/FPGA configuration and reboot control.
 *
 * The FPGA configuration registers (CONTROL, RAMCONFIG, PERFORMANCE, CART,
 * VIDEO, FREEZE_ADDR, FREEZE_DATA_CTRL) are write-only on the FSMC bus. This
 * module holds the authoritative shadow copy, pushes changes through fpga_bus
 * and platform_set_video(), and owns warm/cold reboot.
 *
 * Designed as the single state struct that Step (iv) will persist to STM32
 * internal flash and override from SD card.
 */
#ifndef TONNEREXL_MACHINE_CONFIG_H
#define TONNEREXL_MACHINE_CONFIG_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Video modes — exact match to tonnere.vhdl VIDEO(2:0) mux and EclaireXL. */
enum machine_video_mode {
    VIDEO_MODE_RGB        = 0,
    VIDEO_MODE_SCANDOUBLE = 1,
    VIDEO_MODE_SVIDEO     = 2,
    VIDEO_MODE_HDMI       = 3,
    VIDEO_MODE_DVI        = 4,
    VIDEO_MODE_VGA        = 5,
    VIDEO_MODE_COMPOSITE  = 6,
    VIDEO_MODE_MAX        = 6
};

/* RAM select upper bounds (exact match to address_decoder.vhdl ram_select). */
#define MACHINE_MAX_RAM_XL   7u   /* 0=64K .. 6=1MB, 7=4MB */
#define MACHINE_MAX_RAM_800  5u   /* 0=8K .. 4=52K, 5=4MB Axlon */

/* Drive turbo index bounds (0=Standard, 1=Fast(6) .. 7=Fast(0)). */
#define MACHINE_MAX_DRIVE_TURBO 7u

/* Onboard ESP32 FujiNet SIO control (sent over USART6 @ 460800 via @FN cmds). */
enum machine_fujinet_mode {
    FUJINET_MODE_ON     = 0,  /* Full FujiNet SIO active                  */
    FUJINET_MODE_NODISK = 1,  /* FujiNet ignores D1..D15, keeps 0x70/N:/R:*/
    FUJINET_MODE_OFF    = 2,  /* FujiNet ignores all SIO traffic          */
    FUJINET_MODE_MAX    = 2
};

/* Core options: 0 is the default for each, as in profiles saved before they
 * were there. All but the freezer change the Atari's hardware, so the caller
 * has to follow a change with a cold reboot. */
enum machine_sound_mode {
    SOUND_MODE_POKEYMAX = 0,
    SOUND_MODE_STEREO   = 1,  /* just two POKEYs */
    SOUND_MODE_MONO     = 2,  /* just one        */
    SOUND_MODE_MAX      = 2
};

/* Reboot modes (matching reference reboot(cold)). */
#define MACHINE_REBOOT_WARM     0   /* pulse reset only                      */
#define MACHINE_REBOOT_COLD     1   /* clear base RAM + $D500 cart reset     */
#define MACHINE_REBOOT_COLD_NOCART 2 /* clear base RAM, keep cart state      */

/* Reset shadow configuration to boot defaults (1x CPU, 64K XL/XE, HDMI PAL,
 * no cart, no debug breakpoint). Does not touch the FPGA until applied. */
void machine_config_init(void);

/* Push all shadowed configuration registers to the FPGA (and Si5351 video PLL
 * if apply_pll != 0). Call once during boot after FPGA bus init. */
void machine_config_apply_all(int apply_pll);

/* CPU turbo (powers of 2: 1, 2, 4, 8, 16, 32) and VBlank-only restrict. */
uint8_t machine_get_cpu_turbo(void);
int     machine_get_cpu_vblank_only(void);
void    machine_set_cpu_turbo(uint8_t speed, int vblank_only);

/* SIO drive turbo index (0..7) and human-readable label / POKEY divisor. */
uint8_t     machine_get_drive_turbo(void);
void        machine_set_drive_turbo(uint8_t idx);
const char *machine_drive_turbo_str(uint8_t idx);
uint8_t     machine_drive_turbo_divisor(uint8_t idx);

/* System type (0 = XL/XE, 1 = 400/800) and RAM size index. */
int         machine_get_atari800_mode(void);
uint8_t     machine_get_ram_select(void);
uint8_t     machine_max_ram_select(void);
void        machine_set_system(int atari800_mode, uint8_t ram_select);
const char *machine_ram_str(int atari800_mode, uint8_t ram_select);
const char *machine_system_str(int atari800_mode);

/* Video output (mode 0..6, tv_pal 0=NTSC / 1=PAL, scanlines 0/1, csync 0/1).
 * machine_apply_video() writes FPGA VIDEO register AND reconfigures Si5351. */
uint8_t     machine_get_video_mode(void);
int         machine_get_tv_pal(void);
int         machine_get_scanlines(void);
int         machine_get_csync(void);
int         machine_apply_video(uint8_t mode, int tv_pal, int scanlines, int csync);
const char *machine_video_mode_str(uint8_t mode);
const char *machine_tv_standard_str(int tv_pal);

/* Emulated cartridge mode (0 = off, else TC_MODE_* from cartridge.h). */
uint8_t machine_get_cart_mode(void);
void    machine_set_cart_mode(uint8_t mode);

/* Keyboard layout type — exact match to ps2_to_atari800.vhdl KEY_TYPE. */
enum machine_key_type {
    KEY_TYPE_ISO  = 0,  /* European ISO: ';'->';', '\''->'+'(Left), '#'/'\\'->'*'(Right) */
    KEY_TYPE_ANSI = 1,  /* US ANSI:      ';'->'+'(Left), '\''->'*'(Right), '\\'->';'     */
    KEY_TYPE_MAX  = 1
};

/* Onboard ESP32 FujiNet SIO mode (FUJINET_MODE_*). */
uint8_t     machine_get_fujinet_mode(void);
void        machine_set_fujinet_mode(uint8_t mode);
const char *machine_fujinet_mode_str(uint8_t mode);

/* Keyboard type (KEY_TYPE_ISO / KEY_TYPE_ANSI). */
uint8_t     machine_get_key_type(void);
void        machine_set_key_type(uint8_t type);
const char *machine_key_type_str(uint8_t type);

/* Core options (FPGA CORE_OPTIONS), and what the FPGA build has. */
uint8_t     machine_get_sound_mode(void);
void        machine_set_sound_mode(uint8_t mode);
const char *machine_sound_mode_str(uint8_t mode);
int         machine_get_vbxe_off(void);
void        machine_set_vbxe_off(int off);
int         machine_get_sio_fifo_off(void);
void        machine_set_sio_fifo_off(int off);
int         machine_has_pokeymax(void);
int         machine_has_vbxe(void);
int         machine_has_sio_fifo(void);

/* PokeyMAX's settings, which pokeycfg on the Atari can store too. Both words 0
 * are the core's defaults. They are taken when the Atari is reset. */
int         machine_has_pokeymax_store(void);
void        machine_get_pokeymax_settings(uint32_t words[2]);
void        machine_set_pokeymax_settings(const uint32_t words[2]);
int         machine_pokeymax_is_default(void);

/* The SIO FIFO as the menu shows and switches it: pokeycfg can store it as off
 * too, and it is on only if neither has it off. */
int         machine_sio_fifo_is_off(void);
void        machine_switch_sio_fifo(int on);

/* What needs a cold reboot when it changes: take it before, compare after. */
struct machine_core_state {
    uint16_t options;
    uint32_t pokeymax[2];
};
void        machine_get_core_state(struct machine_core_state *state);
int         machine_core_changed(const struct machine_core_state *old);

/* The user's switch for the turbo freezer. */
int  machine_get_freezer_off(void);
void machine_set_freezer_off(int off);

/* Hardware freezer enable (CONTROL bit 2): set once there is a freezer ROM.
 * The getter is what the hardware should have, so 0 if the user turned it off. */
int  machine_get_freezer_enable(void);
void machine_set_freezer_enable(int on);

/* Freezer/debug breakpoint registers (FREEZE_ADDR + FREEZE_DATA_CTRL). */
uint16_t machine_get_debug_addr(void);
uint8_t  machine_get_debug_data(void);
int      machine_get_debug_read(void);
int      machine_get_debug_write(void);
int      machine_get_debug_data_match(void);
void     machine_set_debug_addr(uint16_t addr);
void     machine_set_debug_ctrl(uint8_t data, int rd, int wr, int match);

/* Clean warm or cold reboot of the 6502 core. Safe to call from thread context
 * (uses short tx_thread_sleep for the reset pulse). */
void machine_reboot(int mode);

/* As machine_reboot(), but for a cold reboot keeps the 6502 in reset while
 * hold() returns non-zero, then for a short settle time, like holding the
 * RESET key. Console keys pressed by then (e.g. Option) are seen by the OS
 * cold start. hold may be NULL. */
void machine_reboot_hold(int mode, int (*hold)(void));

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_MACHINE_CONFIG_H */
