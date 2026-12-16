# FPGA IRQ -> STM32 EXTI setup (paddle path) — Mark's todo

Companion to `rtl/eclairexl_port/v0.7_rtl_todo.md`. FPGA side is done: level-active IRQ line while
any `pending & enable` bit is set, bit 3 = POT_RESET rising, bit 4 = POT_RESET falling, W1C clear.
All work is on the STM32.

1. **PG12 -> EXTI**: CubeMX has `FPGA_IRQ_Pin` as plain `GPIO_MODE_INPUT`. Reconfigure as
   `GPIO_MODE_IT_RISING` in `platform_init()` *after* `MX_GPIO_Init` — do NOT edit
   `Core/Src/main.c`, CubeMX will clobber it.

2. **ISR pattern** (`EXTI15_10` handler): loop while the line is asserted ->
   `pending = fpga_irq_pending() & fpga_irq_enabled()`;
   bit 3 -> `adc_dma_paddle_pins_clamp()`; bit 4 -> `adc_dma_paddle_pins_release()`;
   `fpga_irq_clear(pending)`; re-check the line.
   The loop-while-asserted matters: level line + no new rising edge would strand an event that
   arrives mid-handling.

3. **Enable mask**: `fpga_irq_enable((1u<<IRQ_POT_RESET_LH_BIT)|(1u<<IRQ_POT_RESET_HL_BIT))` —
   drop the SIO bits from the current `app_main.c` mask. SIO drive emulation is FPGA-side only for
   now; `drive_thread` blocking on never-set `g_fpga_events` is dormant, leave it.

4. **NVIC priority**: low number (high urgency) — must not sit behind USART/DMA ISRs.
   `adc_dma_paddle_pins_clamp()/release()` are raw-register and ISR-safe already; no logging in
   the ISR.

5. **No ADC interaction needed**: during clamp the scanned channels read ~0 (< 2700 threshold), so
   no false `POT_TRIGGER`; the scan/DMA never stops. Proven on the bench in stage (i).

Latency: EXTI + a few register writes ~1-2 us, comfortably inside the GTIA discharge window.
