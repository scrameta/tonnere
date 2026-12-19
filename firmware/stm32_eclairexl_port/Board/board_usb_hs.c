/*
 * board_usb_hs.c - USB OTG_HS host through the USB3300 ULPI PHY (0.61 only).
 *
 * Slide switch SW2 routes the two USB paths, and firmware cannot read it:
 *   SEL high: rear USB-C <-> USB3300 (OTG_HS), internal hub <-> OTG_FS
 *   SEL low : rear USB-C <-> OTG_FS,           internal hub <-> USB3300
 * So both controllers run as hosts all the time, and a device works on
 * whichever port it is plugged into, with or without the hub fitted.
 *
 * ULPI pins (all AF10): CK PA5, D0 PA3, D1 PB0, D2 PB1, D3 PB10, D4 PB11,
 * D5 PB12, D6 PB13, D7 PB5, STP PC0, DIR PC2, NXT PC3.
 * The USB3300 RESET pin is tied low through R60 (PHY always enabled).
 */
#include "main.h"
#include "board.h"

#if BOARD_HAS_USB_HS

HCD_HandleTypeDef hhcd_USB_OTG_HS;
volatile int board_usb_hs_ok;

static void usb_hs_ulpi_pins(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    g.Mode      = GPIO_MODE_AF_PP;
    g.Pull      = GPIO_NOPULL;
    g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF10_OTG_HS;

    g.Pin = GPIO_PIN_3 | GPIO_PIN_5;                                   /* D0, CK */
    HAL_GPIO_Init(GPIOA, &g);
    g.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_5 | GPIO_PIN_10 |
            GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_13;                   /* D1 D2 D7 D3 D4 D5 D6 */
    HAL_GPIO_Init(GPIOB, &g);
    g.Pin = GPIO_PIN_0 | GPIO_PIN_2 | GPIO_PIN_3;                      /* STP DIR NXT */
    HAL_GPIO_Init(GPIOC, &g);
}

void board_usb_hs_init(void)
{
    /* The CubeMX HAL_HCD_MspInit only handles USB_OTG_FS, so the HS clocks,
     * pins and IRQ are set up here before HAL_HCD_Init. */
    usb_hs_ulpi_pins();
    __HAL_RCC_USB_OTG_HS_CLK_ENABLE();
    __HAL_RCC_USB_OTG_HS_ULPI_CLK_ENABLE();
    HAL_NVIC_SetPriority(OTG_HS_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(OTG_HS_IRQn);

    hhcd_USB_OTG_HS.Instance                = USB_OTG_HS;
    hhcd_USB_OTG_HS.Init.Host_channels      = 12;
    hhcd_USB_OTG_HS.Init.speed              = HCD_SPEED_HIGH;
    hhcd_USB_OTG_HS.Init.dma_enable         = DISABLE;
    hhcd_USB_OTG_HS.Init.phy_itface         = USB_OTG_ULPI_PHY;
    hhcd_USB_OTG_HS.Init.Sof_enable         = DISABLE;
    hhcd_USB_OTG_HS.Init.low_power_enable   = DISABLE;
    hhcd_USB_OTG_HS.Init.vbus_sensing_enable = DISABLE;
    hhcd_USB_OTG_HS.Init.use_external_vbus  = DISABLE;
    /* Not fatal: without the 60 MHz ULPI clock the core reset times out.
     * Carry on with OTG_FS only; app_usbx_host logs that HS is missing. */
    board_usb_hs_ok = (HAL_HCD_Init(&hhcd_USB_OTG_HS) == HAL_OK);
    if (!board_usb_hs_ok) {
        HAL_NVIC_DisableIRQ(OTG_HS_IRQn);
    }
}

void OTG_HS_IRQHandler(void)
{
    HAL_HCD_IRQHandler(&hhcd_USB_OTG_HS);
}

#endif /* BOARD_HAS_USB_HS */
