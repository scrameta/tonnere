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
