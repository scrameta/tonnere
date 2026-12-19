/*
 * board_adc.c - audio and paddle ADCs with their DMA streams. See board.h.
 *
 * Both boards:
 *   audio  : ADC1, 4 ranks (L, R, PBI, SIO), one scan per TIM2 TRGO,
 *            DMA2 Stream0 ch0 -> FPGA audio registers.
 *   paddle : 16-rank continuous scan D,P0,D,P1,...,D,P7 where D is a dummy
 *            channel tied to GND that resets the S/H cap before every pot
 *            (contract v0.7 section 3). DMA -> FPGA paddle registers.
 *
 * 0.51: audio PA2 PA3 PA6 PB0 (CH2 3 6 8)
 *       paddle on ADC2, DMA2 Stream2 ch1; pots PC0-PC3 PA0 PA1 PA4 PA5,
 *       dummy PC4 (CH14).
 * 0.61: audio PA6 PA4 PC4 PC5 (CH6 4 14 15)
 *       paddle on ADC3 (PF6-PF10 are ADC3-only), DMA2 Stream1 ch2;
 *       pots PF6-PF10 (CH4-8) PC1 (CH11) PA0 PA1 (CH0 1), dummy PA2 (CH2),
 *       which is tied to GND on the board.
 */
#include "main.h"
#include "board.h"

ADC_HandleTypeDef hadc1;
ADC_HandleTypeDef hadc_paddle;
DMA_HandleTypeDef hdma_adc1;
DMA_HandleTypeDef hdma_paddle;

#if BOARD_REV == 51
#define PADDLE_ADC              ADC2
#define PADDLE_DMA_STREAM       DMA2_Stream2
#define PADDLE_DMA_CHANNEL      DMA_CHANNEL_1
#define PADDLE_DMA_IRQn         DMA2_Stream2_IRQn
static const uint8_t audio_seq[4]   = { 2, 3, 6, 8 };
static const uint8_t paddle_seq[16] = {
    14, 10, 14, 11, 14, 12, 14, 13, 14, 0, 14, 1, 14, 4, 14, 5
};
#else
#define PADDLE_ADC              ADC3
#define PADDLE_DMA_STREAM       DMA2_Stream1
#define PADDLE_DMA_CHANNEL      DMA_CHANNEL_2
#define PADDLE_DMA_IRQn         DMA2_Stream1_IRQn
static const uint8_t audio_seq[4]   = { 6, 4, 14, 15 };
static const uint8_t paddle_seq[16] = {
    2, 4, 2, 5, 2, 6, 2, 7, 2, 8, 2, 11, 2, 0, 2, 1
};
#endif

static void board_adc_audio_init(void)
{
    ADC_ChannelConfTypeDef c = {0};

    hadc1.Instance                   = ADC1;
    hadc1.Init.ClockPrescaler        = ADC_CLOCK_SYNC_PCLK_DIV4;
    hadc1.Init.Resolution            = ADC_RESOLUTION_12B;
    hadc1.Init.ScanConvMode          = ENABLE;
    hadc1.Init.ContinuousConvMode    = DISABLE;
    hadc1.Init.DiscontinuousConvMode = DISABLE;
    hadc1.Init.ExternalTrigConvEdge  = ADC_EXTERNALTRIGCONVEDGE_RISING;
    hadc1.Init.ExternalTrigConv      = ADC_EXTERNALTRIGCONV_T2_TRGO;
    hadc1.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    hadc1.Init.NbrOfConversion       = 4;
    hadc1.Init.DMAContinuousRequests = ENABLE;
    hadc1.Init.EOCSelection          = ADC_EOC_SINGLE_CONV;
    if (HAL_ADC_Init(&hadc1) != HAL_OK) {
        Error_Handler();
    }

    /* SMP 56 for all four audio ranks: 2.7 us settling per channel,
     * 4*(56+12)=272 of the 477 cycles available in the 22.7 us TIM2 period.
     * Kills source-impedance error and most inter-channel S/H residue. */
    for (uint32_t r = 0; r < 4u; r++) {
        c.Channel      = audio_seq[r];
        c.Rank         = r + 1u;
        c.SamplingTime = ADC_SAMPLETIME_56CYCLES;
        if (HAL_ADC_ConfigChannel(&hadc1, &c) != HAL_OK) {
            Error_Handler();
        }
    }
}

static void board_adc_paddle_init(void)
{
    ADC_ChannelConfTypeDef c = {0};

    hadc_paddle.Instance                   = PADDLE_ADC;
    hadc_paddle.Init.ClockPrescaler        = ADC_CLOCK_SYNC_PCLK_DIV4;
    hadc_paddle.Init.Resolution            = ADC_RESOLUTION_12B;
    hadc_paddle.Init.ScanConvMode          = ENABLE;
    hadc_paddle.Init.ContinuousConvMode    = ENABLE;
    hadc_paddle.Init.DiscontinuousConvMode = DISABLE;
    hadc_paddle.Init.ExternalTrigConvEdge  = ADC_EXTERNALTRIGCONVEDGE_NONE;
    hadc_paddle.Init.ExternalTrigConv      = ADC_SOFTWARE_START;
    hadc_paddle.Init.DataAlign             = ADC_DATAALIGN_RIGHT;
    hadc_paddle.Init.NbrOfConversion       = 16;
    hadc_paddle.Init.DMAContinuousRequests = ENABLE;
    hadc_paddle.Init.EOCSelection          = ADC_EOC_SINGLE_CONV;
    if (HAL_ADC_Init(&hadc_paddle) != HAL_OK) {
        Error_Handler();
    }

    /* Paddle r converts at rank 2r+2 -> PADDLE_ADC(2r+1); the odd (dummy)
     * ranks are accepted but ignored by the FPGA. The dummy pad samples GND
     * in analog mode, so the S/H reset is ~5 ns and 3 cycles everywhere is
     * clean. ADC clock 21 MHz: scan = 16*(3+12) cycles = 11.4 us. */
    for (uint32_t r = 0; r < 16u; r++) {
        c.Channel      = paddle_seq[r];
        c.Rank         = r + 1u;
        c.SamplingTime = ADC_SAMPLETIME_3CYCLES;
        if (HAL_ADC_ConfigChannel(&hadc_paddle, &c) != HAL_OK) {
            Error_Handler();
        }
    }
}

void board_adc_init(void)
{
    __HAL_RCC_DMA2_CLK_ENABLE();

    HAL_NVIC_SetPriority(DMA2_Stream0_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(DMA2_Stream0_IRQn);
    HAL_NVIC_SetPriority(PADDLE_DMA_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(PADDLE_DMA_IRQn);

    board_adc_audio_init();
    board_adc_paddle_init();
}

/* ------------------------------------------------------------------ */
/* MSP (the CubeMX msp file has no ADC section any more)              */
/* ------------------------------------------------------------------ */

static void analog_pins(GPIO_TypeDef *port, uint32_t pins)
{
    GPIO_InitTypeDef g = {0};
    g.Pin  = pins;
    g.Mode = GPIO_MODE_ANALOG;
    g.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(port, &g);
}

static void adc_dma_setup(ADC_HandleTypeDef *hadc, DMA_HandleTypeDef *hdma,
                          DMA_Stream_TypeDef *stream, uint32_t channel,
                          uint32_t priority)
{
    hdma->Instance                 = stream;
    hdma->Init.Channel             = channel;
    hdma->Init.Direction           = DMA_PERIPH_TO_MEMORY;
    hdma->Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma->Init.MemInc              = DMA_MINC_ENABLE;
    hdma->Init.PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD;
    hdma->Init.MemDataAlignment    = DMA_MDATAALIGN_HALFWORD;
    hdma->Init.Mode                = DMA_CIRCULAR;
    hdma->Init.Priority            = priority;
    hdma->Init.FIFOMode            = DMA_FIFOMODE_ENABLE;
    hdma->Init.FIFOThreshold       = DMA_FIFO_THRESHOLD_1QUARTERFULL;
    hdma->Init.MemBurst            = DMA_MBURST_SINGLE;
    hdma->Init.PeriphBurst         = DMA_PBURST_SINGLE;
    if (HAL_DMA_Init(hdma) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(hadc, DMA_Handle, *hdma);
}

void HAL_ADC_MspInit(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1) {
        __HAL_RCC_ADC1_CLK_ENABLE();
        __HAL_RCC_GPIOA_CLK_ENABLE();
        __HAL_RCC_GPIOB_CLK_ENABLE();
        __HAL_RCC_GPIOC_CLK_ENABLE();
#if BOARD_REV == 51
        analog_pins(GPIOA, GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_6);
        analog_pins(GPIOB, GPIO_PIN_0);
#else
        analog_pins(GPIOA, GPIO_PIN_4 | GPIO_PIN_6);
        analog_pins(GPIOC, GPIO_PIN_4 | GPIO_PIN_5);
#endif
        adc_dma_setup(hadc, &hdma_adc1, DMA2_Stream0, DMA_CHANNEL_0, DMA_PRIORITY_HIGH);
    } else if (hadc->Instance == PADDLE_ADC) {
#if BOARD_REV == 51
        __HAL_RCC_ADC2_CLK_ENABLE();
        /* Pots, plus PC4: the dummy rank must sample its pad in analog mode,
         * otherwise the dummy slot reads residue instead of 0 V. */
        analog_pins(GPIOC, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4);
        analog_pins(GPIOA, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_5);
#else
        __HAL_RCC_ADC3_CLK_ENABLE();
        __HAL_RCC_GPIOF_CLK_ENABLE();
        analog_pins(GPIOF, GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10);
        analog_pins(GPIOC, GPIO_PIN_1);
        analog_pins(GPIOA, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2);   /* PA2 = dummy (GND) */
#endif
        adc_dma_setup(hadc, &hdma_paddle, PADDLE_DMA_STREAM, PADDLE_DMA_CHANNEL,
                      DMA_PRIORITY_VERY_HIGH);
    } else {
        return;
    }

    HAL_NVIC_SetPriority(ADC_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(ADC_IRQn);
}

void HAL_ADC_MspDeInit(ADC_HandleTypeDef *hadc)
{
    if (hadc->Instance == ADC1) {
        __HAL_RCC_ADC1_CLK_DISABLE();
#if BOARD_REV == 51
        HAL_GPIO_DeInit(GPIOA, GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_6);
        HAL_GPIO_DeInit(GPIOB, GPIO_PIN_0);
#else
        HAL_GPIO_DeInit(GPIOA, GPIO_PIN_4 | GPIO_PIN_6);
        HAL_GPIO_DeInit(GPIOC, GPIO_PIN_4 | GPIO_PIN_5);
#endif
        HAL_DMA_DeInit(hadc->DMA_Handle);
    } else if (hadc->Instance == PADDLE_ADC) {
#if BOARD_REV == 51
        __HAL_RCC_ADC2_CLK_DISABLE();
        HAL_GPIO_DeInit(GPIOC, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4);
        HAL_GPIO_DeInit(GPIOA, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_5);
#else
        __HAL_RCC_ADC3_CLK_DISABLE();
        HAL_GPIO_DeInit(GPIOF, GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10);
        HAL_GPIO_DeInit(GPIOC, GPIO_PIN_1);
        HAL_GPIO_DeInit(GPIOA, GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2);
#endif
        HAL_DMA_DeInit(hadc->DMA_Handle);
    }
}

/* ------------------------------------------------------------------ */
/* Interrupt handlers                                                 */
/* ------------------------------------------------------------------ */

void ADC_IRQHandler(void)
{
    HAL_ADC_IRQHandler(&hadc1);
    HAL_ADC_IRQHandler(&hadc_paddle);
}

void DMA2_Stream0_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_adc1);
}

#if BOARD_REV == 51
void DMA2_Stream2_IRQHandler(void)
#else
void DMA2_Stream1_IRQHandler(void)
#endif
{
    HAL_DMA_IRQHandler(&hdma_paddle);
}
