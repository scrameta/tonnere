/*
 * board.h - board-revision layer for the Tonnere STM32F407.
 *
 * One CubeMX .ioc (stm32_eclairexl_port.ioc) drives everything that is the
 * same on every board: clocks, FSMC, SDIO, SPI1, I2C1, USART6, TIM2, RTC,
 * OTG_FS and the middleware. The peripherals whose pins moved between board
 * revisions are NOT in the .ioc; they are set up here by hand so that a
 * CubeMX regeneration never touches them:
 *
 *   - STM_I2CRESET GPIO and the spare header GPIOs
 *   - debug UART           (0.51: USART3 PB10/PB11, 0.61: USART1 PA9/PA10)
 *   - audio ADC + DMA      (ADC1, pins differ)
 *   - paddle ADC + DMA     (0.51: ADC2, 0.61: ADC3 because PF6-PF10 are ADC3-only)
 *   - USB OTG_HS host via the USB3300 ULPI PHY (0.61 only)
 *
 * BOARD_REV is set by CMake (-DTONNERE_BOARD=0.51|0.61, or a preset).
 */
#ifndef TONNERE_BOARD_H
#define TONNERE_BOARD_H

#include "stm32f4xx_hal.h"

#ifndef BOARD_REV
#error "BOARD_REV is not defined: configure with a CMake preset or -DTONNERE_BOARD=0.51|0.61"
#endif

#if BOARD_REV == 51
/* ------------------------------------------------------------ 0.51 ----- */
#define BOARD_NAME               "0.51"
#define BOARD_HAS_USB_HS         0

#define STM_I2CRESET_Pin         GPIO_PIN_5
#define STM_I2CRESET_GPIO_Port   GPIOC

/* Paddle pins (POTGO clamp): PC0-PC3 = POT0-3, PA0 PA1 PA4 PA5 = POT4-7. */
#define BOARD_PADDLE_PORT0       GPIOC
#define BOARD_PADDLE_PINS0       (GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3)
#define BOARD_PADDLE_PORT1       GPIOA
#define BOARD_PADDLE_PINS1       (GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_5)
#define BOARD_PADDLE_PORT2       GPIOA
#define BOARD_PADDLE_PINS2       0u

#elif BOARD_REV == 61
/* ------------------------------------------------------------ 0.61 ----- */
#define BOARD_NAME               "0.61"
#define BOARD_HAS_USB_HS         1

#define STM_I2CRESET_Pin         GPIO_PIN_11
#define STM_I2CRESET_GPIO_Port   GPIOF

/* Paddle pins (POTGO clamp): PF6-PF10 = POT0-4, PC1 = POT5, PA0 PA1 = POT6-7. */
#define BOARD_PADDLE_PORT0       GPIOF
#define BOARD_PADDLE_PINS0       (GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10)
#define BOARD_PADDLE_PORT1       GPIOC
#define BOARD_PADDLE_PINS1       (GPIO_PIN_1)
#define BOARD_PADDLE_PORT2       GPIOA
#define BOARD_PADDLE_PINS2       (GPIO_PIN_0 | GPIO_PIN_1)

#else
#error "Unsupported BOARD_REV (expected 51 or 61)"
#endif

/* Handles owned by the board layer. */
extern UART_HandleTypeDef huart_debug;   /* log output                         */
extern ADC_HandleTypeDef  hadc1;         /* audio: 4-rank TIM2-triggered scan  */
extern ADC_HandleTypeDef  hadc_paddle;   /* paddles: 16-rank continuous scan   */
extern DMA_HandleTypeDef  hdma_adc1;
extern DMA_HandleTypeDef  hdma_paddle;
#if BOARD_HAS_USB_HS
extern HCD_HandleTypeDef  hhcd_USB_OTG_HS;
/* 1 once HAL_HCD_Init succeeded for OTG_HS. If the ULPI PHY gives no clock
 * the core reset times out; that must not stop the board from booting. */
extern volatile int board_usb_hs_ok;
#endif

/* Called from main() USER CODE SysInit, before MX_GPIO_Init. */
void board_gpio_init(void);
/* Called from main() USER CODE 2, after the CubeMX MX_*_Init calls. */
void board_periph_init(void);

/* Internal to the board layer. */
void board_debug_uart_init(void);
void board_adc_init(void);
#if BOARD_HAS_USB_HS
void board_usb_hs_init(void);
#endif

/* Hang watchdog: beat from a low-priority thread, check from the 1 ms tick. */
extern volatile uint32_t board_hang_beat;
void board_hang_check(void);

#endif /* TONNERE_BOARD_H */
