/*
 * platform_stm32.c — board implementation of the platform seam.
 *
 * Built only on-target (-DFPGA_BUS_STM32). Owns the mapping from the port's
 * abstract (standard, refresh) video pairs to the board's si5351 modes, and the
 * table of which pairs are valid. The port never sees SI5351_MODE_* enums.
 *
 * TODAY: the valid-pair table and the si5351 mode ids are hardcoded here.
 * LATER: platform_video_supported() can instead consult monitor EDID/HDMI caps
 * read over I2C — same signature, port unchanged.
 */
#include "platform.h"
#include "app_threads.h"
#include <string.h>

#if defined(FPGA_BUS_STM32)
#include "stm32f4xx_hal.h"
#include "main.h"   /* FPGA_IRQ_Pin */
#include "adc_dma.h"
#include "paddle_bringup.h"
#include "sd_media_hw_stm32.h"

static uint32_t s_dwt_last;
static uint32_t s_dwt_rem;
static uint64_t s_dwt_us;

static void dwt_init(void) {
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0u;
    DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;
    s_dwt_last = DWT->CYCCNT;
    s_dwt_rem  = 0u;
    s_dwt_us   = 0u;
}

uint32_t platform_time_us(void) {
    uint32_t c_per_us = SystemCoreClock / 1000000u;
    if (c_per_us == 0u) c_per_us = 1u;
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    uint32_t now   = DWT->CYCCNT;
    uint32_t delta = now - s_dwt_last;
    s_dwt_last = now;
    uint64_t total = (uint64_t)delta + (uint64_t)s_dwt_rem;
    s_dwt_us  += total / c_per_us;
    s_dwt_rem  = (uint32_t)(total % c_per_us);
    uint32_t out = (uint32_t)s_dwt_us;
    if (!primask) __enable_irq();
    return out;
}

void platform_delay_us(uint32_t us) {
    uint32_t tick_us = 1000000u / (uint32_t)TX_TIMER_TICKS_PER_SECOND;
    if (tick_us > 0u && us >= tick_us) {
        uint32_t ticks = us / tick_us;
        tx_thread_sleep(ticks);
        us -= ticks * tick_us;
    }
    platform_spin_us(us);
}

void platform_spin_us(uint32_t us) {
    if (us == 0u) return;
    uint32_t c_per_us = SystemCoreClock / 1000000u;
    if (c_per_us == 0u) c_per_us = 1u;
    /* Chunk so us * c_per_us cannot overflow the 32-bit cycle count. */
    while (us > 0u) {
        uint32_t chunk  = (us > 10000u) ? 10000u : us;
        uint32_t start  = DWT->CYCCNT;
        uint32_t target = chunk * c_per_us;
        while ((uint32_t)(DWT->CYCCNT - start) < target) {
            /* busy-wait: sub-tick SIO/ATX timing, or pre-scheduler waits */
        }
        us -= chunk;
    }
}

int platform_init(void) {
    /* si5351 powered up + initial mode set in tx_application_define. */
    dwt_init();
    return 0;
}

/* SDIO card socket adapter for the shared SD media lifecycle service. */
const sd_media_hw_t *platform_sd_media_hw(void) { return sd_media_hw_stm32(); }

extern UART_HandleTypeDef huart6;

void platform_esp_uart_write(const char *str)
{
    if (!str || !str[0]) return;
    size_t len = strlen(str);
    HAL_UART_Transmit(&huart6, (uint8_t *)str, (uint16_t)len, 50u);
}

/* STM32F407ZET6 (512 KB) internal flash Sectors 6..7 (each 128 KB):
 *   slot 0 -> Sector 6 (0x08040000) : Profiles 1..4 (4 x 32 KB sub-slots)
 *   slot 1 -> Sector 7 (0x08060000) : Shared 64 KB Turbo Freezer ROM */
#define STM32_FLASH_SLOT_BYTES (128u * 1024u)
#define STM32_FLASH_SLOT_BASE  0x08040000u

static uint32_t flash_slot_addr(int slot)
{
    return STM32_FLASH_SLOT_BASE + ((uint32_t)slot * STM32_FLASH_SLOT_BYTES);
}

size_t platform_flash_slot_size(void)
{
    return STM32_FLASH_SLOT_BYTES;
}

int platform_flash_read(int slot, uint32_t off, void *dst, size_t len)
{
    if (slot < 0 || slot >= FLASH_SLOT_COUNT || !dst) return -1;
    if (off > STM32_FLASH_SLOT_BYTES || len > STM32_FLASH_SLOT_BYTES - off) return -1;
    memcpy(dst, (const void *)(uintptr_t)(flash_slot_addr(slot) + off), len);
    return 0;
}

int platform_flash_erase(int slot)
{
    if (slot < 0 || slot >= FLASH_SLOT_COUNT) return -1;

    int restart_adc = !paddle_bringup_owns_adc2();
    if (restart_adc) {
        adc_dma_paddle_stop();
        adc_dma_audio_stop();
    }

    FLASH_EraseInitTypeDef er;
    memset(&er, 0, sizeof(er));
    er.TypeErase    = FLASH_TYPEERASE_SECTORS;
    er.VoltageRange = FLASH_VOLTAGE_RANGE_3; /* 2.7V..3.6V -> 32-bit parallelism */
    er.Sector       = (uint32_t)(FLASH_SECTOR_6 + (uint32_t)slot);
    er.NbSectors    = 1u;

    uint32_t sector_err = 0u;
    HAL_StatusTypeDef st = HAL_FLASH_Unlock();
    if (st == HAL_OK) {
        __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                               FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);
        st = HAL_FLASHEx_Erase(&er, &sector_err);
        HAL_FLASH_Lock();
    }

    if (restart_adc) {
        adc_dma_paddle_pins_release();
        (void)adc_dma_paddle_start();
        (void)adc_dma_audio_start();
    }
    return (st == HAL_OK && sector_err == 0xFFFFFFFFu) ? 0 : -1;
}

int platform_flash_write(int slot, uint32_t off, const void *src, size_t len)
{
    if (slot < 0 || slot >= FLASH_SLOT_COUNT || !src) return -1;
    if (off > STM32_FLASH_SLOT_BYTES || len > STM32_FLASH_SLOT_BYTES - off) return -1;
    if (len == 0u) return 0;

    int restart_adc = !paddle_bringup_owns_adc2();
    if (restart_adc) {
        adc_dma_paddle_stop();
        adc_dma_audio_stop();
    }

    const uint8_t *p = (const uint8_t *)src;
    uint32_t addr = flash_slot_addr(slot) + off;
    size_t i = 0u;

    HAL_StatusTypeDef st = HAL_FLASH_Unlock();
    if (st == HAL_OK) {
        __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                               FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);
        /* Leading bytes until 4-byte aligned */
        while (i < len && ((addr + i) & 3u) != 0u) {
            st = HAL_FLASH_Program(FLASH_TYPEPROGRAM_BYTE, addr + i, p[i]);
            if (st != HAL_OK) break;
            i++;
        }
        /* Main 32-bit word programming */
        while (st == HAL_OK && i + 4u <= len) {
            uint32_t w;
            memcpy(&w, p + i, 4u);
            st = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, addr + i, w);
            if (st != HAL_OK) break;
            i += 4u;
        }
        /* Trailing bytes */
        while (st == HAL_OK && i < len) {
            st = HAL_FLASH_Program(FLASH_TYPEPROGRAM_BYTE, addr + i, p[i]);
            if (st != HAL_OK) break;
            i++;
        }
        HAL_FLASH_Lock();
    }

    if (restart_adc) {
        adc_dma_paddle_pins_release();
        (void)adc_dma_paddle_start();
        (void)adc_dma_audio_start();
    }
    return (st == HAL_OK) ? 0 : -1;
}

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin != FPGA_IRQ_Pin) return;  /* No real need to check pin, we only have one. */

    fpga_irq_isr_dispatch();
}

#endif
