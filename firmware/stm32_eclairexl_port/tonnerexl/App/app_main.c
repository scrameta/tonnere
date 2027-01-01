/*
 * app_main.c — shared port startup. Identical on board and host.
 *
 * This is the code that embodies "how the port starts up": bring the platform
 * seam up, init the logger, init the FPGA bus (verify identity), create the
 * filesystem lock, and start the application threads. Hardware bring-up (pools,
 * USBX, FileX, si5351) has already happened in the caller's target-specific
 * path before this runs.
 */
#include "app_main.h"
#include "app_threads.h"
#include "platform.h"
#include "logger.h"
#include "fpga_bus.h"
#include "adc_dma.h"
#include "paddle_bringup.h"
#include "simplefile_filex.h"
#if defined(FPGA_BUS_STM32)
#include "main.h"   /* FPGA_IRQ_GPIO_Port / HAL GPIO reads */
#endif

/* ------------------------------------------------------------------ *
 * Simple FPGA RAM smoke test.
 *
 * Reaches physical RAM through aperture 1: set the 8-bit extension
 * (phys A29..A22), then read/write 16-bit words in the aperture window
 * (FPGA_APERTURE1_ADDR + word offset). Writes a few patterns to a small
 * block, reads them back, reports pass/fail. Non-exhaustive by design.
 *
 * ext = 0x00 targets physical word 0 = base of SDRAM (spec §2.1).
 * Change TEST_EXT to point at SRAM2 (ext 0x24), block RAM (0x28), etc.
 * ------------------------------------------------------------------ */
__attribute__((unused)) static void fpga_mem_test(uint8_t bank)
{
    volatile uint16_t *win = FPGA_APERTURE1_ADDR;   /* aperture 1 window base */
    const uint32_t TEST_WORDS = 256;                /* small block: 512 bytes */
    //const uint32_t TEST_WORDS = 2;                /* small block: 512 bytes */

    static const uint16_t patterns[] = { 0x0000u, 0xFFFFu, 0xA5A5u, 0x5A5Au };
    const uint32_t NPAT = sizeof(patterns) / sizeof(patterns[0]);
    uint32_t errors = 0;

    log_printf("memory test: aperture1 ext=0x%02X, %lu words...\r\n",
               bank, (unsigned long)TEST_WORDS);

/*
    while (1)
    {
        for (uint16_t i=0;i!=4;++i)
	    win[i] = i;
//        log_printf("read1 0x%04X 0x%04X 0x%04X 0x%04X\r\n",win[0], win[1], win[2], win[3]);
        tx_thread_sleep(100);
        for (uint16_t i=0;i!=4;++i)
        {
            uint16_t val = win[i];
//	    if (val != i)
//                log_printf("i:%04x win[i]:%04x\r\n",i,val);
        }
        tx_thread_sleep(100);
    } */

    fpga_aperture_set_ext(1, bank);

    /* constant patterns */
    for (uint32_t p = 0; p < NPAT; p++) {
        uint16_t val = patterns[p];
        for (uint32_t i = 0; i < TEST_WORDS; i++) win[i] = val;
        for (uint32_t i = 0; i < TEST_WORDS; i++) {
            uint16_t got = win[i];
            if (got != val) {
                if (errors < 8)
                    log_printf("  MISMATCH @%lu: wrote 0x%04X read 0x%04X\r\n",
                               (unsigned long)i, val, got);
                errors++;
            }
        }
    }

    /* address-in-data (each cell = its own index) */
    for (uint32_t i = 0; i < TEST_WORDS; i++) win[i] = (uint16_t)i;
    for (uint32_t i = 0; i < TEST_WORDS; i++) {
        uint16_t got = win[i];
        if (got != (uint16_t)i) {
            if (errors < 8)
                log_printf("  ADDR MISMATCH @%lu: read 0x%04X\r\n",
                           (unsigned long)i, got);
            errors++;
        }
    }

    if (errors == 0) log_puts("  memory test PASSED\r\n");
    else             log_printf("  memory test FAILED (%lu errors)\r\n",
                                (unsigned long)errors);
}

UINT app_main(const app_config_t *cfg) {
    if (!cfg) return TX_PTR_ERROR;   /* thread_pool may be TX_NULL (use own pool) */

    logger_init();
    log_puts("\r\n=== TonnereXL: entered app_main ===\r\n");

    if (platform_init() != 0) {
        log_puts("platform_init failed\r\n");
        return TX_NOT_DONE;
    }

    log_puts("checking FPGA interface...\r\n");
    /* Wait for the FPGA to configure. This runs pre-scheduler (app_main is
     * called from tx_application_define), so tx_thread_sleep() would return
     * TX_CALLER_ERROR at once and not wait: busy-wait with platform_spin_us()
     * instead, and only log every ~2 s so the UART is not flooded. */
    for (uint32_t tries = 0;; tries++)
    {
        fpga_status_t fs = fpga_bus_init();
        if (fs == FPGA_OK) {
            log_printf("  FPGA interface OK (version %u)\r\n",
                       (unsigned)fpga_iface_version());
            break;
        }
        if (fs == FPGA_ERR_VERSION) {
            /* Identity matches but the register layout is one this firmware
             * does not support: driving it could misconfigure the core, so
             * halt here (no threads are started). Repeat the message so a
             * terminal attached later still sees why the board stopped. */
            for (;;) {
                log_printf("  FATAL: FPGA interface version %u not supported "
                           "(firmware supports %u..%u). Halted: flash a "
                           "matching core or firmware.\r\n",
                           (unsigned)fpga_iface_version(),
                           (unsigned)FPGA_IFACE_VERSION_MIN,
                           (unsigned)FPGA_IFACE_VERSION_MAX);
                platform_spin_us(5000000u);   /* 5 s */
            }
        }
        if ((tries % 20u) == 0u) {
            if (fs == FPGA_ERR_MAGIC) {
                /* Identity mismatch: RTL/firmware contract skew, or FPGA not
                 * yet configured/responding. */
                log_printf("  FPGA identity = 0x%04X ver 0x%04X (expected magic 0x%04X)\r\n",
                           fpga_iface_magic(), fpga_iface_version(), FPGA_IFACE_MAGIC);
                log_puts("  -> FPGA not matched; waiting\r\n");
            } else {
                log_puts("  fpga_bus_init failed; retrying\r\n");
            }
        }
        platform_spin_us(100000u);   /* 100 ms */
    }

    ////const uint8_t  TEST_EXT   = 0x00;               /* -> SDRAM word 0 */
    ////const uint8_t  TEST_EXT   = 0x24;               /* -> SRAM2 word 0 */
    //const uint8_t  TEST_EXT   = 0x28;               /* -> BLOCK RAM ? */
/*    while (1)
    {
        fpga_mem_test(0x00);
        tx_thread_sleep(100);
        fpga_mem_test(0x24);
        tx_thread_sleep(100);
        fpga_mem_test(0x28);
        tx_thread_sleep(100000);
        log_puts("\r\n\r\n\r\n\r\n");
    }*/

    simplefile_init_lock();
    simplefile_init_filex();    /* once-per-boot FileX init, guarded (see header) */

    /* Create the application threads and event groups BEFORE arming/enabling
     * FPGA IRQs so g_fpga_events is guaranteed valid if EXTI fires.
     * The core bring-up (6502 reset, RAM clear, release) runs in the "boot"
     * thread — it MUST be in a thread, not here: app_main runs at the end of
     * tx_application_define, before the scheduler starts, so tx_thread_sleep
     * does not block in this context. */
    UINT st = app_threads_create(cfg->thread_pool);
    if (st != TX_SUCCESS) {
        log_printf("app_threads_create failed: %u\r\n", st);
        return st;
    }

    /* Sanity check SIO register readback (TX FIFO must read EMPTY=1 at boot;
     * reading 0 means fsmc_adaptor is sampling sio_handler 1 cycle early). */
    if (!fpga_sio_tx_empty() && fpga_sio_tx_count() == 0u) {
        log_puts("sio: WARNING TX_FIFO read 0x0000 (check fsmc_adaptor SIO 1-cycle read wait)\r\n");
    }

    /* Clear stale pendings first: if the FPGA kept state across an STM32-only
     * reset, an old pending would hold the (active-low) line asserted and no
     * fresh falling edge could ever come. */
    fpga_irq_clear(0x1Fu);  /* arg = bits to clear: all five sources */
    fpga_irq_isr_arm(1);
    /* Enable the interrupt sources the threads consume:
     *  - SIO CMD + RX -> wake drive thread via g_fpga_events
     *  - POT_RESET LH + HL -> inline paddle clamp/release in EXTI ISR
     * (SIO_TX empty IRQ stays masked: TX FIFO is 256 B and polled on send.) */
    fpga_irq_enable((uint16_t)((1u << IRQ_SIO_CMD_BIT) |
                               (1u << IRQ_SIO_RX_BIT) |
                               (1u << IRQ_POT_RESET_LH_BIT) |
                               (1u << IRQ_POT_RESET_HL_BIT)));
    log_printf("potirq: en=%04X pend=%04X"
#if defined(FPGA_BUS_STM32)
               " lvl=%u"
#endif
               "\r\n",
               fpga_irq_enabled(), fpga_irq_pending()
#if defined(FPGA_BUS_STM32)
               , (unsigned)HAL_GPIO_ReadPin(FPGA_IRQ_GPIO_Port, FPGA_IRQ_Pin)
#endif
               );

    /* ADCs - for paddle and audio. While the paddle bring-up diagnostic owns
     * ADC2 both stream starts are skipped (it runs alone). A failed stream
     * start is logged and we continue: the rest of the system (SIO, SD, USB)
     * works without the ADCs, and returning here would abort boot. */
    if (paddle_bringup_owns_adc2()) {
        log_puts("paddle bring-up owns ADC2: paddle + audio stream starts skipped\r\n");
    } else {
        log_printf("starting paddle dma\r\n");
        fpga_status_t pad_st = adc_dma_paddle_start();
        if (pad_st != FPGA_OK) {
            log_printf("paddle dma start failed: %u\r\n", (unsigned)pad_st);
        }

        log_printf("starting adc dma\r\n");
        fpga_status_t aud_st = adc_dma_audio_start();
        if (aud_st != FPGA_OK) {
            log_printf("adc dma start failed: %u\r\n", (unsigned)aud_st);
        }
    }

    /* Stage (i) paddle ADC diagnostic (TONNEREXL_PADBRING; 0 = off). */
    if (paddle_bringup_start() != 0) {
        log_puts("paddle bring-up thread not created\r\n");
    }

/*    while(1)
    {
    fpga_paddle_adc_write(0,0x111);
    fpga_paddle_adc_write(1,0x222);
    fpga_paddle_adc_write(2,0x333);
    fpga_paddle_adc_write(3,0x444);
    fpga_paddle_adc_write(4,0x555);
    fpga_paddle_adc_write(5,0x666);
    fpga_paddle_adc_write(6,0x777);
    fpga_paddle_adc_write(7,0x888);
    fpga_audio_adc_write(0,0x511);
    fpga_audio_adc_write(1,0x522);
    fpga_audio_adc_write(2,0x533);
    fpga_audio_adc_write(3,0x544); }*/

    log_puts("TonnereXL port started\r\n");
    return TX_SUCCESS;
}
