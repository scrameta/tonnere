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
    if (us == 0u) return;
    uint32_t c_per_us = SystemCoreClock / 1000000u;
    if (c_per_us == 0u) c_per_us = 1u;
    uint32_t start  = DWT->CYCCNT;
    uint32_t target = us * c_per_us;
    while ((uint32_t)(DWT->CYCCNT - start) < target) {
        /* busy-wait for short sub-tick SIO/ATX timing */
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

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
    if (GPIO_Pin != FPGA_IRQ_Pin) return;  /* No real need to check pin, we only have one. */

    fpga_irq_isr_dispatch();
}

#endif
