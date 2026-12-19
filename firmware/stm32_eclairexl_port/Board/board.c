/*
 * board.c - board-revision GPIO and debug UART. See board.h.
 */
#include "main.h"
#include "board.h"

UART_HandleTypeDef huart_debug;

void board_gpio_init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();

    /* Si5351 / I2C reset: held low here, released by tx_application_define. */
    HAL_GPIO_WritePin(STM_I2CRESET_GPIO_Port, STM_I2CRESET_Pin, GPIO_PIN_RESET);
    g.Pin   = STM_I2CRESET_Pin;
    g.Mode  = GPIO_MODE_OUTPUT_PP;
    g.Pull  = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(STM_I2CRESET_GPIO_Port, &g);

#if BOARD_REV == 51
    /* J10 debug header GPIO1-5 on PF6-PF10: outputs, low. */
    HAL_GPIO_WritePin(GPIOF, GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10,
                      GPIO_PIN_RESET);
    g.Pin   = GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10;
    g.Mode  = GPIO_MODE_OUTPUT_PP;
    g.Pull  = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOF, &g);

    /* Unused USART1 CK/CTS/RTS nets on PB12-PB14: inputs. */
    g.Pin  = GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOB, &g);
#else
    /* 0.61: the J8 header (PB14, PB15, PA15, PE2) is left at its reset state
     * (inputs; PA15 keeps its JTDI pull-up). PF6-PF10 are paddle inputs and
     * are set to analog by the ADC MSP. */
#endif
}

void board_debug_uart_init(void)
{
    GPIO_InitTypeDef g = {0};

#if BOARD_REV == 51
    __HAL_RCC_USART3_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    /* PB10 USART3_TX, PB11 USART3_RX */
    g.Pin       = GPIO_PIN_10 | GPIO_PIN_11;
    g.Mode      = GPIO_MODE_AF_PP;
    g.Pull      = GPIO_NOPULL;
    g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF7_USART3;
    HAL_GPIO_Init(GPIOB, &g);
    huart_debug.Instance = USART3;
#else
    __HAL_RCC_USART1_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    /* PA9 USART1_TX, PA10 USART1_RX */
    g.Pin       = GPIO_PIN_9 | GPIO_PIN_10;
    g.Mode      = GPIO_MODE_AF_PP;
    g.Pull      = GPIO_NOPULL;
    g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(GPIOA, &g);
    huart_debug.Instance = USART1;
#endif

    /* The CubeMX HAL_UART_MspInit only knows USART6 and ignores this
     * instance, so clocks and pins are set up above. */
    huart_debug.Init.BaudRate     = 115200;
    huart_debug.Init.WordLength   = UART_WORDLENGTH_8B;
    huart_debug.Init.StopBits     = UART_STOPBITS_1;
    huart_debug.Init.Parity       = UART_PARITY_NONE;
    huart_debug.Init.Mode         = UART_MODE_TX_RX;
    huart_debug.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart_debug.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart_debug) != HAL_OK) {
        Error_Handler();
    }
}

void board_periph_init(void)
{
    board_adc_init();
    board_debug_uart_init();
    {
        static const char banner[] = "\r\nTonnere board " BOARD_NAME " boot\r\n";
        HAL_UART_Transmit(&huart_debug, (uint8_t *)banner, sizeof(banner) - 1u, 100u);
    }
#if BOARD_HAS_USB_HS
    board_usb_hs_init();
#endif
}

/* ---- HardFault dump --------------------------------------------------- */
/* Called from HardFault_Handler with the exception stack frame. Polls the
 * debug UART directly (no HAL, no interrupts) and never returns. */
static void fault_putc(char c)
{
    USART_TypeDef *u = huart_debug.Instance;
    while ((u->SR & USART_SR_TXE) == 0) { }
    u->DR = (uint8_t)c;
}
static void fault_puts(const char *p) { while (*p) fault_putc(*p++); }
static void fault_hex(const char *name, uint32_t v)
{
    static const char hx[] = "0123456789ABCDEF";
    fault_puts(name);
    for (int i = 28; i >= 0; i -= 4) fault_putc(hx[(v >> i) & 0xF]);
    fault_puts(" ");
}

void board_fault_dump(uint32_t *frame, uint32_t exc_return)
{
    fault_puts("\r\n*** HARDFAULT ***\r\n");
    fault_hex("PC=", frame[6]);
    fault_hex("LR=", frame[5]);
    fault_hex("PSR=", frame[7]);
    fault_hex("EXC=", exc_return);
    fault_puts("\r\n");
    fault_hex("R0=", frame[0]);
    fault_hex("R1=", frame[1]);
    fault_hex("R2=", frame[2]);
    fault_hex("R3=", frame[3]);
    fault_hex("R12=", frame[4]);
    fault_puts("\r\n");
    fault_hex("CFSR=", SCB->CFSR);
    fault_hex("HFSR=", SCB->HFSR);
    fault_hex("MMFAR=", SCB->MMFAR);
    fault_hex("BFAR=", SCB->BFAR);
    fault_puts("\r\n");
    for (;;) { }
}

/* ---- Hang watchdog ---------------------------------------------------- */
/* The USB diag thread (lowest useful priority) bumps board_hang_beat every
 * 0.5 s. board_hang_check() runs from the 1 ms TIM6 HAL tick (priority 15).
 * If the beat stops for 3 s, dump which ThreadX thread was running and where
 * every thread is parked, polling the UART directly. If nothing is printed
 * at all when the log stops, the CPU is stuck in an interrupt handler (or
 * with interrupts masked), since TIM6 could not run either. */
#include "tx_api.h"
#include "tx_thread.h"

volatile uint32_t board_hang_beat;

static void hang_thread_line(TX_THREAD *t)
{
    fault_puts(t->tx_thread_name ? t->tx_thread_name : "?");
    fault_puts(": ");
    fault_hex("st=", t->tx_thread_state);
    if (t == _tx_thread_current_ptr) {
        uint32_t *f = (uint32_t *)__get_PSP();
        fault_puts("(running) ");
        fault_hex("PC=", f[6]);
        fault_hex("LR=", f[5]);
    } else {
        /* ThreadX Cortex-M4 GNU port saved context: EXC_RETURN, then
         * s16-s31 if the thread used the FPU, then r4-r11, then the
         * hardware frame r0-r3, r12, lr, pc, xpsr. */
        uint32_t *sp = (uint32_t *)t->tx_thread_stack_ptr;
        uint32_t exc = sp[0];
        uint32_t *hw = sp + 1 + (((exc & 0x10u) == 0u) ? 16u : 0u) + 8u;
        fault_hex("PC=", hw[6]);
        fault_hex("LR=", hw[5]);
    }
    fault_puts("\r\n");
}

void board_hang_check(void)
{
    static uint32_t last_beat, ms;
    static uint8_t reported;

    if (board_hang_beat == 0u)          /* diag thread not started yet */
        return;
    if (board_hang_beat != last_beat) {
        last_beat = board_hang_beat;
        ms = 0;
        reported = 0;
        return;
    }
    if (reported || ++ms < 3000u)
        return;
    reported = 1;

    fault_puts("\r\n*** HANG: USB diag thread stalled 3 s ***\r\n");
    TX_THREAD *t = _tx_thread_created_ptr;
    for (ULONG i = 0; t != TX_NULL && i < _tx_thread_created_count; i++) {
        hang_thread_line(t);
        t = t->tx_thread_created_next;
    }
}
