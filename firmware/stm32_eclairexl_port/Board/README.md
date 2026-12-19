# Board layer (0.51 / 0.61)

One firmware source tree builds for both Tonnere boards:

```
cmake --preset Release-0.61 && cmake --build build/Release-0.61   # or Release-0.51, Debug-*
./flash build/Release-0.61
```

`-DTONNERE_BOARD=0.51|0.61` does the same thing outside the presets. The default is 0.61.

## What lives where

| | Where it is configured |
|---|---|
| Clocks, FSMC, SDIO, SPI1, I2C1, USART6, TIM2, RTC, OTG_FS, ThreadX/FileX/USBX | `stm32_eclairexl_port.ioc` (CubeMX). The same on both boards. |
| STM_I2CRESET, header GPIOs | `board.c` (`board_gpio_init`) |
| Debug UART `huart_debug` | `board.c`. USART3 PB10/11 on 0.51, USART1 PA9/10 on 0.61 |
| Audio ADC1, paddle ADC + DMA | `board_adc.c`. Paddle ADC is ADC2 on 0.51 and ADC3 on 0.61 |
| OTG_HS host via the USB3300 ULPI PHY | `board_usb_hs.c` (0.61 only) |

`main()` calls `board_gpio_init()` in USER CODE SysInit and `board_periph_init()` in USER CODE 2, so regenerating from the .ioc keeps both calls.

## Regenerating with CubeMX

- Don't add ADC1/2/3, USART1/3, USB_OTG_HS or the board GPIOs back into the .ioc. If you do, CubeMX generates a second copy of their init code, MSP code and IRQ handlers, and the link fails with duplicate symbols.
- The generated `HAL_UART_MspInit` and `HAL_HCD_MspInit` only handle USART6 and OTG_FS. The board layer sets up its own UART and HS pins before calling `HAL_*_Init`.
- A pin that is the same on both boards belongs in the .ioc. A pin that differs belongs in `board.h` / `board*.c`.

## USB on 0.61

Slide switch SW2 swaps the two USB paths, and firmware cannot read it:

- SEL high: rear USB-C goes to the USB3300 (OTG_HS) and the internal hub goes to OTG_FS.
- SEL low: the rear port goes to OTG_FS and the hub goes to the USB3300.

Both cores always run as USBX hosts, so a device works on either port, with or without the hub. For LS/FS devices (keyboards, pads) behind the high-speed USB2514 hub on OTG_HS, the STM32 HCD in `Middlewares/ST/usbx/common/usbx_stm32_host_controllers` was patched to use HAL split transactions (`_ux_hcd_stm32_hc_hub_info_set`). It also scales periodic intervals to microframes there.
