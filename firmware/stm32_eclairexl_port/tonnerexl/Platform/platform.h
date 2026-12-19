/*
 * platform.h — hardware abstraction seam.
 *
 * The ONE boundary between shared port code and target-specific hardware.
 * app_main() and everything above it is identical on board and host; only the
 * implementation of these functions differs:
 *   - platform_stm32.c : real board (si5351, UART log sink, HAL glue)
 *   - platform_host.c  : Linux host (stubs / stdout)
 *
 * Hardware BRING-UP (byte pools, USBX, FileX init) is NOT here — it stays in
 * each target's natural place (CubeMX's tx_application_define on board; the
 * test harness on host). This interface is only for things app_main() itself
 * needs to call that happen to be target-specific.
 */
#ifndef TONNEREXL_PLATFORM_H
#define TONNEREXL_PLATFORM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called early by app_main(), after hardware bring-up, before threads start.
 * Board: any port-visible board setup not already done by CubeMX (currently
 * none — si5351 is done in tx_application_define). Host: no-op.
 * Returns 0 on success. */
int platform_init(void);

/* Video output configuration. The port speaks in abstract (standard, refresh)
 * pairs; the board maps them to its actual clock generator (si5351) modes and
 * owns the table of which pairs are valid. Not every pair exists (e.g. ORIGINAL
 * has no 59.94 variant) — platform_video_supported() reports validity. Today
 * the board hardcodes the table; later it may read monitor EDID/HDMI caps
 * behind the same interface. */
typedef enum {
    STANDARD_ORIGINAL = 0,  /* authentic Atari clocks (PAL 28.375 / NTSC 28.636, with chroma) */
    STANDARD_ED,            /* enhanced-def progressive: 576p (PAL) / 480p (NTSC), 27.0 MHz */
    STANDARD_HD720,         /* 720p, 74.25 MHz */
    STANDARD_COUNT
} platform_video_standard_t;

typedef enum {
    REFRESH_PAL_50 = 0,     /* 50 Hz    */
    REFRESH_NTSC_60,        /* 60.000 Hz */
    REFRESH_NTSC_5994,      /* 59.940 Hz */
    REFRESH_COUNT
} platform_video_refresh_t;

/* Request a video mode. If the (standard, refresh) pair is unsupported, the
 * board leaves the current mode unchanged and returns non-zero. */
int platform_set_video(platform_video_standard_t standard,
                       platform_video_refresh_t refresh);

/* Query whether a (standard, refresh) pair is currently supported (for a
 * settings menu to grey out invalid combos). Returns 1 if valid, 0 if not. */
int platform_video_supported(platform_video_standard_t standard,
                             platform_video_refresh_t refresh);

/* Log sink: emit one byte to the target's console. The shared logger
 * (logger.c) calls this; it's the ONLY board-specific part of logging.
 * Board: UART/ITM. Host: stdout. */
void platform_log_putc(char c);

/* Removable-media hardware adapter (see App/sd_media.h). The lifecycle state
 * machine is shared product code; this is how it gets its hands on a real card:
 *   Board: SDIO socket, PC13 card detect, PD3 write protect.
 *   Host:  RAM disk image with presence / write-protect / failure knobs.
 * Returning NULL means "this target has no removable media" and the service
 * stays inert. Called once during thread creation. */
struct sd_media_hw;
const struct sd_media_hw *platform_sd_media_hw(void);

/* Microsecond timing for SIO protocol delays (T2/T3/T5) and ATX disk angular
 * timing. On STM32 this uses the Cortex-M4 DWT cycle counter; on host it uses
 * a fast virtual clock so unit tests do not sleep in real time. */
void     platform_delay_us(uint32_t us);
/* Pure busy-wait that never calls into the scheduler, for use before the
 * ThreadX scheduler starts (tx_application_define / app_main), where
 * tx_thread_sleep() fails immediately instead of waiting. */
void     platform_spin_us(uint32_t us);
uint32_t platform_time_us(void);

/* Send a command string to the onboard ESP32 (FujiNet) over USART6 (460800
 * baud on MegaXE). Safe no-op/capture on host. */
void     platform_esp_uart_write(const char *str);

/* Persistent internal flash sectors for Profiles 1..4 and Turbo Freezer ROM.
 * On STM32F407ZET6 (512 KB, Sectors 0..7):
 *   slot 0 -> Sector 6 (0x08040000, 128 KB): Profiles 1..4 (4 x 32 KB sub-slots)
 *   slot 1 -> Sector 7 (0x08060000, 128 KB): Shared 64 KB Turbo Freezer ROM
 * On host it is backed by an in-memory NOR-flash model (initialised to 0xFF).
 * All functions return 0 on success, non-zero on error. */
enum platform_flash_slot {
    FLASH_SLOT_PROFILES = 0,  /* Sector 6: 0x08040000 (Profiles 1..4, 4 x 32 KB) */
    FLASH_SLOT_FREEZER  = 1,  /* Sector 7: 0x08060000 (shared 64 KB Freezer ROM) */
    FLASH_SLOT_COUNT    = 2
};

size_t platform_flash_slot_size(void);
int    platform_flash_read(int slot, uint32_t off, void *dst, size_t len);
int    platform_flash_erase(int slot);
int    platform_flash_write(int slot, uint32_t off, const void *src, size_t len);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_PLATFORM_H */
