/*
 * sd_media_hw_stm32.c — board SD media adapter: SDIO socket + HAL_SD + FileX.
 *
 * BOARD-ONLY. This is the hardware half of the SD lifecycle: everything that
 * touches HAL_SD, the SDIO peripheral, the card-detect pin (PC13) and the write
 * protect pin (PD3). The policy half — when to init, mount, unmount, retry, and
 * the suspend/drain ordering — lives in App/sd_media.c and is shared with the
 * Linux build.
 *
 * Notes carried over from bring-up (still true, do not "tidy" them away):
 *
 * Two read paths are exercised: the block-0 smoke test uses the BLOCKING HAL
 * read (no DMA/IRQ/semaphore — isolates "can we read a block"); the FileX mount
 * then uses the DMA path (HAL_SD_ReadBlocks_DMA via DMA2 Stream3 + the SDIO/DMA
 * IRQ handlers), so a successful mount proves the DMA plumbing too.
 *
 * DMA buffer placement: the F407 SDIO DMA CANNOT reach CCM RAM (0x10000000).
 * s_block_buf and s_media_buf below are ordinary statics (regular SRAM at
 * 0x20000000), 4-byte aligned. Do NOT move them to CCM.
 *
 * We initialise the SDIO/card ourselves rather than calling the generated
 * MX_SDIO_SD_Init(): that calls Error_Handler() (__disable_irq(); while(1)) on
 * any failure — a hard hang. On a marginal/bouncing insert we want to fail
 * gracefully and let the state machine retry, not freeze the board.
 */
#include "sd_media_hw_stm32.h"
#include "tx_api.h"
#include "logger.h"
#include "main.h"                  /* SD_DETECT_Pin / SD_WP_Pin / _GPIO_Port */
#include "fx_api.h"
#include "fx_stm32_sd_driver.h"    /* fx_stm32_sd_driver entry, transfer_semaphore */
#include "simplefile_filex.h"

extern SD_HandleTypeDef hsd;
extern volatile uint32_t s_last_sd_error;   /* set by HAL_SD_ErrorCallback in glue */

/* Card-detect polarity. Most microSD sockets pull the detect pin LOW when a
 * card is present (switch to GND). If your socket is the opposite, flip this. */
#ifndef SD_CD_PRESENT_STATE
#define SD_CD_PRESENT_STATE  GPIO_PIN_RESET
#endif

/* Write protect (PD3). The socket's WP switch is optional and the pin is a
 * plain NOPULL input in the CubeMX config, so a board without the switch leaves
 * it floating — hence disabled by default. Enable once the pin is pulled and
 * the polarity is known: SD_WP_ASSERTED_STATE is the level that MEANS "write
 * protected". */
#ifndef SD_MEDIA_HW_USE_WP
#define SD_MEDIA_HW_USE_WP 0
#endif
#ifndef SD_WP_ASSERTED_STATE
#define SD_WP_ASSERTED_STATE GPIO_PIN_RESET
#endif

/* Block-0 readback probe: proves the 4-bit data path before FileX touches it. */
#ifndef SD_MEDIA_HW_PROBE_BLOCK0
#define SD_MEDIA_HW_PROBE_BLOCK0 1
#endif

/* Standalone DMA-read probe (pre-FileX, full logging). Off by default: it was
 * the tool that localised the multi-sector DMA hang; set to 1 to re-run it. */
#ifndef SD_RUN_DMA_TEST
#define SD_RUN_DMA_TEST 0
#endif

static FX_MEDIA s_media;
/* FileX uses this as its logical-sector cache; for FAT32 with a large root
 * directory one sector (512) is not enough — the mount succeeds but directory
 * enumeration comes back empty. 8 sectors, matching the host build. Must be in
 * regular SRAM (not CCM): the FileX SD driver reads into it via DMA. */
static uint8_t  s_media_buf[512 * 8] __attribute__((aligned(4)));
static uint8_t  s_block_buf[512] __attribute__((aligned(4)));   /* DMA-safe, regular SRAM */
static int      s_media_open;

/* ------------------------------------------------------------------ */
/* presence                                                            */
/* ------------------------------------------------------------------ */

int sd_media_hw_stm32_present(void) {
    return HAL_GPIO_ReadPin(SD_DETECT_GPIO_Port, SD_DETECT_Pin) == SD_CD_PRESENT_STATE;
}

#if SD_MEDIA_HW_USE_WP
static int sd_wp(void) {
    return HAL_GPIO_ReadPin(SD_WP_GPIO_Port, SD_WP_Pin) == SD_WP_ASSERTED_STATE;
}
#endif

/* ------------------------------------------------------------------ */
/* card / SDIO bring-up                                                */
/* ------------------------------------------------------------------ */

/* Wait for the card to reach the idle TRANSFER state (4). After init and the
 * 4-bit bus-width switch the card can briefly sit in SENDING (5) or other
 * states; reading before it settles fails. Returns 1 if TRANSFER reached. */
static int sd_wait_transfer(ULONG timeout_ticks) {
    ULONG t0 = tx_time_get();
    for (;;) {
        HAL_SD_CardStateTypeDef st = HAL_SD_GetCardState(&hsd);
        if (st == HAL_SD_CARD_TRANSFER) return 1;
        if (tx_time_get() - t0 > timeout_ticks) {
            log_printf("  SD: not TRANSFER-ready (state=%lu)\r\n", (unsigned long)st);
            return 0;
        }
        tx_thread_sleep(1);   /* yield ~10ms and re-check */
    }
}

static HAL_StatusTypeDef sd_hw_init(void) {
    log_printf("  SD: HAL init begin (handle-state=%u tick=%lu)\r\n",
               (unsigned)hsd.State, (unsigned long)HAL_GetTick());

    hsd.Instance                 = SDIO;
    hsd.Init.ClockEdge           = SDIO_CLOCK_EDGE_RISING;
    hsd.Init.ClockBypass         = SDIO_CLOCK_BYPASS_DISABLE;
    hsd.Init.ClockPowerSave      = SDIO_CLOCK_POWER_SAVE_DISABLE;
    hsd.Init.BusWide             = SDIO_BUS_WIDE_1B;   /* ID at 1-bit, widen after */
    hsd.Init.HardwareFlowControl = SDIO_HARDWARE_FLOW_CONTROL_DISABLE;
    hsd.Init.ClockDiv            = 0;

    log_puts("  SD: calling HAL_SD_Init (1-bit identification)...\r\n");
    HAL_StatusTypeDef s = HAL_SD_Init(&hsd);
    log_printf("  SD: HAL_SD_Init returned %d (state=%u error=0x%08lX tick=%lu)\r\n",
               (int)s, (unsigned)hsd.State, (unsigned long)hsd.ErrorCode,
               (unsigned long)HAL_GetTick());
    if (s != HAL_OK) return s;

    /* Switch to 4-bit. If this fails, deinit so the next attempt starts clean. */
    log_puts("  SD: switching bus to 4-bit...\r\n");
    s = HAL_SD_ConfigWideBusOperation(&hsd, SDIO_BUS_WIDE_4B);
    log_printf("  SD: 4-bit switch returned %d (state=%u error=0x%08lX)\r\n",
               (int)s, (unsigned)hsd.State, (unsigned long)hsd.ErrorCode);
    if (s != HAL_OK) {
        log_puts("  SD: deinitialising after 4-bit switch failure...\r\n");
        HAL_SD_DeInit(&hsd);
        return s;
    }
    return HAL_OK;
}

/* Read one 512-byte block with the BLOCKING (polling) HAL read, not the DMA
 * variant: a pre-FileX smoke test that needs no semaphore/IRQ, so it cleanly
 * isolates "can we read a block at all" from the DMA plumbing FileX uses. */
static int sd_read_block(uint32_t block) {
    if (!sd_wait_transfer(50 /* ~500ms */)) return 0;   /* card must be idle first */
    if (HAL_SD_ReadBlocks(&hsd, s_block_buf, block, 1, 1000 /* ms */) != HAL_OK) {
        log_printf("  SD: ReadBlocks failed (state=%lu)\r\n",
                   (unsigned long)HAL_SD_GetCardState(&hsd));
        return 0;
    }
    return sd_wait_transfer(50);   /* let it return to idle after the read */
}

#if SD_RUN_DMA_TEST
/* Standalone DMA-read probe: isolates the HAL_SD_ReadBlocks_DMA path (the one
 * FileX uses) from FileX itself, with full logging, and reports exactly where it
 * gets stuck: start error, completion timeout (IRQ/callback not firing), or
 * success. Uses the same transfer_semaphore + callbacks the FileX driver uses. */
static void sd_dma_read_test(void) {
    tx_semaphore_delete(&transfer_semaphore);
    if (tx_semaphore_create(&transfer_semaphore, "sd xfer test", 0) != TX_SUCCESS) {
        log_puts("  SD DMA test: semaphore create failed\r\n");
        return;
    }

    if (!sd_wait_transfer(50)) { log_puts("  SD DMA test: card not ready\r\n"); goto done; }

    log_puts("  SD DMA test: starting HAL_SD_ReadBlocks_DMA(block 0)...\r\n");
    HAL_StatusTypeDef st = HAL_SD_ReadBlocks_DMA(&hsd, s_block_buf, 0, 1);
    if (st != HAL_OK) {
        log_printf("  SD DMA test: start FAILED (HAL=%d, cardstate=%lu)\r\n",
                   (int)st, (unsigned long)HAL_SD_GetCardState(&hsd));
        goto done;
    }
    log_puts("  SD DMA test: DMA started, waiting for completion callback...\r\n");

    /* Wait up to ~2s for the Rx callback to post the semaphore. */
    UINT g = tx_semaphore_get(&transfer_semaphore, 200);
    if (g != TX_SUCCESS) {
        log_printf("  SD DMA test: TIMEOUT — completion callback never fired "
                   "(cardstate=%lu). DMA IRQ/callback path broken.\r\n",
                   (unsigned long)HAL_SD_GetCardState(&hsd));
        HAL_SD_Abort(&hsd);
        goto done;
    }
    log_printf("  SD DMA test: completion FIRED — first bytes %02X %02X %02X %02X, "
               "sig=0x%04X\r\n", s_block_buf[0], s_block_buf[1], s_block_buf[2],
               s_block_buf[3], (uint16_t)(s_block_buf[510] | (s_block_buf[511]<<8)));

    /* Multi-sector: FileX reads directory/FAT in multi-sector bursts, and single
     * vs multi-sector can behave differently (this was the likely differentiator
     * when directory enumeration hung while geometry reads worked). */
    if (!sd_wait_transfer(50)) { log_puts("  SD DMA test: not ready for multi\r\n"); goto done; }
    log_puts("  SD DMA test: starting 8-block DMA read...\r\n");
    st = HAL_SD_ReadBlocks_DMA(&hsd, s_media_buf, 0, 8);
    if (st != HAL_OK) {
        log_printf("  SD DMA test: 8-block start FAILED (HAL=%d)\r\n", (int)st);
        goto done;
    }
    g = tx_semaphore_get(&transfer_semaphore, 200);
    if (g != TX_SUCCESS) {
        log_printf("  SD DMA test: 8-block TIMEOUT (cardstate=%lu) — MULTI-sector "
                   "DMA is the problem.\r\n", (unsigned long)HAL_SD_GetCardState(&hsd));
        HAL_SD_Abort(&hsd);
        goto done;
    }
    log_puts("  SD DMA test: 8-block completion FIRED — multi-sector DMA OK\r\n");

    /* Read the sectors FileX actually touches during mount, which differ from
     * block 0: the FAT (right after the reserved+hidden area) and the root dir.
     * If one of THESE errors, we catch it here with the error code instead of
     * hanging inside fx_media_open. */
    {
        uint32_t probe[] = { 247 /*partition boot*/, 248, 736 /*root dir*/ };
        for (unsigned k = 0; k < sizeof probe/sizeof probe[0]; k++) {
            if (!sd_wait_transfer(50)) { log_printf("  SD DMA test: not ready @%lu\r\n",(unsigned long)probe[k]); break; }
            s_last_sd_error = 0;
            st = HAL_SD_ReadBlocks_DMA(&hsd, s_block_buf, probe[k], 1);
            if (st != HAL_OK) { log_printf("  SD DMA test: sector %lu start FAIL HAL=%d\r\n",(unsigned long)probe[k],(int)st); continue; }
            g = tx_semaphore_get(&transfer_semaphore, 100);
            if (g != TX_SUCCESS) {
                log_printf("  SD DMA test: sector %lu TIMEOUT err=0x%08lX state=%lu\r\n",
                           (unsigned long)probe[k], (unsigned long)s_last_sd_error,
                           (unsigned long)HAL_SD_GetCardState(&hsd));
                HAL_SD_Abort(&hsd);
            } else if (s_last_sd_error) {
                log_printf("  SD DMA test: sector %lu ERROR 0x%08lX\r\n",
                           (unsigned long)probe[k], (unsigned long)s_last_sd_error);
            } else {
                log_printf("  SD DMA test: sector %lu OK (%02X %02X %02X %02X)\r\n",
                           (unsigned long)probe[k], s_block_buf[0], s_block_buf[1],
                           s_block_buf[2], s_block_buf[3]);
            }
        }
    }
done:
    tx_semaphore_delete(&transfer_semaphore);
}
#endif /* SD_RUN_DMA_TEST */

/* hw_init: power-up settle + SDIO init + card info + block-0 readback.
 * Returns 0 on success; the state machine calls hw_deinit() on failure. */
static int sd_hw_init_up(void) {
    /* Let the card power up and the contacts settle before talking to it —
     * cuts down on init failures from a still-seating card. */
    tx_thread_sleep(5);   /* ~50ms */
    log_printf("  SD: power-up delay complete (tick=%lu, detect=%d)\r\n",
               (unsigned long)HAL_GetTick(), sd_media_hw_stm32_present());

    if (sd_hw_init() != HAL_OK) return -1;

    HAL_SD_CardInfoTypeDef info;
    if (HAL_SD_GetCardInfo(&hsd, &info) == HAL_OK) {
        log_printf("  SD: type=%lu blocks=%lu blocksize=%lu (%lu MB)\r\n",
                   (unsigned long)info.CardType,
                   (unsigned long)info.LogBlockNbr,
                   (unsigned long)info.LogBlockSize,
                   (unsigned long)((uint64_t)info.LogBlockNbr * info.LogBlockSize / (1024*1024)));
    }

#if SD_MEDIA_HW_PROBE_BLOCK0
    if (!sd_read_block(0)) return -1;
    /* MBR / boot sector signature is 0x55 0xAA at offset 510. */
    uint16_t sig = (uint16_t)(s_block_buf[510] | (s_block_buf[511] << 8));
    log_printf("  SD: block0 sig=0x%04X %s | first bytes %02X %02X %02X %02X\r\n",
               sig, (sig == 0xAA55) ? "(valid)" : "(no signature)",
               s_block_buf[0], s_block_buf[1], s_block_buf[2], s_block_buf[3]);
#endif

#if SD_RUN_DMA_TEST
    sd_dma_read_test();
#endif
    return 0;
}

static void sd_hw_deinit_down(void) {
    HAL_StatusTypeDef hs = HAL_SD_DeInit(&hsd);
    log_printf("  SD: HAL_SD_DeInit returned %d (state=%u error=0x%08lX)\r\n",
               (int)hs, (unsigned)hsd.State, (unsigned long)hsd.ErrorCode);
}

/* ------------------------------------------------------------------ */
/* FileX media                                                         */
/* ------------------------------------------------------------------ */

/* Mount the card via FileX. This is what exercises the DMA read/write path (the
 * FileX SD driver uses HAL_SD_ReadBlocks_DMA). Returns 0 on success. */
static int sd_media_open_cb(void) {
    /* FileX requires a one-time fx_system_initialize() before any fx_media_open
     * — it sets the system build-options / version globals that fx_media_open
     * checks (otherwise it returns FX_NOT_IMPLEMENTED 0x22). The CubeMX
     * MX_FileX_Init stub never calls it, so do it here, once. */
    static int s_fx_inited = 0;
    if (!s_fx_inited) { fx_system_initialize(); s_fx_inited = 1; }

    /* fx_media_open(media, name, driver, driver_info, mem_ptr, mem_size).
     * The stm32 SD driver ignores driver_info. */
    UINT s = fx_media_open(&s_media, "sd", fx_stm32_sd_driver, FX_NULL,
                           s_media_buf, sizeof(s_media_buf));
    if (s != FX_SUCCESS) {
        log_printf("  SD: fx_media_open failed (0x%02X)\r\n", s);
        return -1;
    }
    s_media_open = 1;

    /* Diagnostics: show what FileX worked out about the volume, so a wrong
     * partition offset / geometry is visible rather than silent. */
    log_printf("  SD: mounted — hidden=%lu total=%lu bytes/sec=%lu sec/clus=%lu\r\n",
               (unsigned long)s_media.fx_media_hidden_sectors,
               (unsigned long)s_media.fx_media_total_sectors,
               (unsigned long)s_media.fx_media_bytes_per_sector,
               (unsigned long)s_media.fx_media_sectors_per_cluster);

    unsigned fat_bits = (s_media.fx_media_FAT_type == FX_FAT12) ? 12u :
                        (s_media.fx_media_FAT_type == FX_FAT16) ? 16u :
                        (s_media.fx_media_FAT_type == FX_FAT32) ? 32u : 0u;
    log_printf("  SD: FAT%u (type=0x%02X) root-sector=%lu root-cluster=%lu root-sectors=%u\r\n",
               fat_bits, (unsigned)s_media.fx_media_FAT_type,
               (unsigned long)s_media.fx_media_root_sector_start,
               (unsigned long)s_media.fx_media_root_cluster_32,
               (unsigned)s_media.fx_media_root_sectors);
    return 0;
}

/* Tear down after physical removal. fx_media_close() is for orderly shutdown
 * while media is still accessible: it flushes FAT/cache data and therefore sends
 * commands to the card. Once card-detect says the card is gone those commands
 * cannot complete, so use FileX's abort path, then explicitly release the
 * application-owned semaphore (the driver created it, we own deleting it). */
static void sd_media_abort_cb(void) {
    if (!s_media_open) return;
    log_puts("  SD: aborting FileX media (no flush)...\r\n");
    UINT s = fx_media_abort(&s_media);
    log_printf("  SD: fx_media_abort returned 0x%02X\r\n", s);
    log_puts("  SD: deleting transfer semaphore...\r\n");
    UINT txs = tx_semaphore_delete(&transfer_semaphore);
    log_printf("  SD: semaphore delete returned 0x%02X\r\n", txs);
    s_media_open = 0;
}

static const sd_media_hw_t s_hw = {
    .name           = "sdio",
    .media          = &s_media,
    .media_mem      = s_media_buf,
    .media_mem_size = sizeof(s_media_buf),
    .card_present   = sd_media_hw_stm32_present,
#if SD_MEDIA_HW_USE_WP
    .write_protected = sd_wp,
#else
    .write_protected = NULL,
#endif
    .hw_init        = sd_hw_init_up,
    .hw_deinit      = sd_hw_deinit_down,
    .media_open     = sd_media_open_cb,
    .media_abort    = sd_media_abort_cb,
};

const sd_media_hw_t *sd_media_hw_stm32(void) { return &s_hw; }
