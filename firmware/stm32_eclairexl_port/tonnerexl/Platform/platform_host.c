/*
 * platform_host.c — host (Linux) implementation of the platform seam.
 * No si5351; records the last requested video mode for tests. Log sink = stdout.
 * Uses the same validity grid as the board so the port's mode logic is testable.
 */
#include "platform.h"
#include "fpga_bus.h"
#include "sd_media_hw_host.h"
#include <stdio.h>
#include <string.h>

#if !defined(FPGA_BUS_STM32)   /* host build */

static platform_video_standard_t s_last_standard;
static platform_video_refresh_t  s_last_refresh;
static int s_last_supported;
static int s_clear_settings;

/* Same validity grid as the board (see platform_stm32.c resolve_mode). */
int platform_video_supported(platform_video_standard_t s, platform_video_refresh_t r) {
    switch (s) {
    case STANDARD_ORIGINAL: return (r == REFRESH_PAL_50 || r == REFRESH_NTSC_60);
    case STANDARD_ED:       return (r < REFRESH_COUNT);   /* all three valid */
    case STANDARD_HD720:    return (r < REFRESH_COUNT);   /* all three valid */
    default:                return 0;
    }
}

int platform_set_video(platform_video_standard_t s, platform_video_refresh_t r) {
    if (!platform_video_supported(s, r)) return -1;
    s_last_standard = s; s_last_refresh = r; s_last_supported = 1;
    if (s_clear_settings) {
        for (int i = REG_POKEYMAX_SET0; i <= REG_POKEYMAX_SET3; i++) fpga_reg_write((enum fpga_reg_index)i, 0u);
    }
    return 0;
}

/* The FPGA is reset by a new video clock on the board: 1 to have it clear the
 * PokeyMAX settings here too. */
void host_platform_clear_settings_at_video(int on) { s_clear_settings = on; }

int platform_init(void) { return 0; }
void platform_log_putc(char c) { fputc(c, stdout); }

/* test introspection */
platform_video_standard_t host_platform_last_standard(void) { return s_last_standard; }
platform_video_refresh_t  host_platform_last_refresh(void)  { return s_last_refresh; }

/* Host stubs for the on-target adc_dma module (compiled out without
 * FPGA_BUS_STM32). No ADC/DMA on the host: the start calls report success so
 * app_main() proceeds, and the pin clamp/release are no-ops. */
fpga_status_t adc_dma_paddle_start(void) { return FPGA_OK; }
fpga_status_t adc_dma_audio_start(void)  { return FPGA_OK; }
void adc_dma_paddle_stop(void) { }
void adc_dma_audio_stop(void)  { }
void adc_dma_paddle_pins_clamp(void)   { }
void adc_dma_paddle_pins_release(void) { }

/* RAM-image SD adapter: the same lifecycle service the board runs, over a fake
 * card whose presence / write-protect / init-failure are settable. */
const sd_media_hw_t *platform_sd_media_hw(void) { return sd_media_hw_host(); }

/* Fast virtual microsecond clock for host unit tests (no real sleeps). */
static uint32_t s_host_time_us;
void platform_delay_us(uint32_t us) { s_host_time_us += us; }
void platform_spin_us(uint32_t us)  { s_host_time_us += us; }
uint32_t platform_time_us(void) { return s_host_time_us; }

static char s_last_esp_cmd[64];
void platform_esp_uart_write(const char *str) {
    if (!str) return;
    snprintf(s_last_esp_cmd, sizeof(s_last_esp_cmd), "%s", str);
}
const char *host_platform_last_esp_cmd(void) { return s_last_esp_cmd; }

/* Simulated NOR flash sectors (2 x 128 KB matching STM32F407ZET6 Sectors 6..7).
 * Enforces NOR semantics (erase -> 0xFF, write only clears 1->0 bits) so bugs
 * forgetting erase fail in host tests! */
#define HOST_FLASH_SLOT_BYTES (128u * 1024u)
static uint8_t s_host_flash[FLASH_SLOT_COUNT][HOST_FLASH_SLOT_BYTES];
static int     s_host_flash_inited;

static void host_flash_ensure_init(void) {
    if (!s_host_flash_inited) {
        memset(s_host_flash, 0xFF, sizeof(s_host_flash));
        s_host_flash_inited = 1;
    }
}

void host_platform_flash_reset(void) {
    memset(s_host_flash, 0xFF, sizeof(s_host_flash));
    s_host_flash_inited = 1;
}

size_t platform_flash_slot_size(void) { return HOST_FLASH_SLOT_BYTES; }

int platform_flash_read(int slot, uint32_t off, void *dst, size_t len) {
    host_flash_ensure_init();
    if (slot < 0 || slot >= FLASH_SLOT_COUNT || !dst) return -1;
    if (off > HOST_FLASH_SLOT_BYTES || len > HOST_FLASH_SLOT_BYTES - off) return -1;
    memcpy(dst, &s_host_flash[slot][off], len);
    return 0;
}

int platform_flash_erase(int slot) {
    host_flash_ensure_init();
    if (slot < 0 || slot >= FLASH_SLOT_COUNT) return -1;
    memset(s_host_flash[slot], 0xFF, HOST_FLASH_SLOT_BYTES);
    return 0;
}

int platform_flash_write(int slot, uint32_t off, const void *src, size_t len) {
    host_flash_ensure_init();
    if (slot < 0 || slot >= FLASH_SLOT_COUNT || !src) return -1;
    if (off > HOST_FLASH_SLOT_BYTES || len > HOST_FLASH_SLOT_BYTES - off) return -1;
    const uint8_t *p = (const uint8_t *)src;
    for (size_t i = 0; i < len; i++) {
        s_host_flash[slot][off + i] &= p[i];
    }
    return 0;
}

#endif
