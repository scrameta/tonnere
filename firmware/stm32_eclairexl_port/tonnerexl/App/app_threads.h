/*
 * app_threads.h — TonnereXL application thread model.
 *
 * Four threads, each a thin shell: wait on its event/queue, call a
 * *_service_step(), loop. The step functions hold the portable logic and are
 * unit-tested on the host without the RTOS. Priorities per the port plan
 * (lower number = higher priority in ThreadX).
 */
#ifndef TONNEREXL_APP_THREADS_H
#define TONNEREXL_APP_THREADS_H

#include "tx_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Priorities (ThreadX: 0 = highest). */
#define PRIO_DRIVE   5    /* SIO/drive emulation — time critical           */
#define PRIO_USBIN   6   /* USB HID input                                 */
#define PRIO_SDLIFE  12   /* SD card lifecycle + filesystem                */
#define PRIO_MENU    20   /* menu / UI                                     */
#define PRIO_BOOT    15   /* one-shot core bring-up + kbd walk (bring-up)  */

/* Event flag groups / queues shared between ISR/callbacks and threads. */
extern TX_EVENT_FLAGS_GROUP g_fpga_events;   /* set from FPGA IRQ demux    */
extern TX_EVENT_FLAGS_GROUP g_sd_events;     /* card insert/remove — set by
                                              * the SD media service         */
extern TX_QUEUE             g_input_queue;   /* decoded key/joy events     */

/* FPGA event flag bits (mirror contract §6 IRQ sources). */
#define EVT_SIO_CMD    (1u << 0)
#define EVT_SIO_RX    (1u << 1)
#define EVT_SIO_TX    (1u << 2)
#define EVT_POTGO      (1u << 3)
#define EVT_DMA_DONE   (1u << 4)

/* SD event flag bits. */
#define EVT_SD_INSERTED (1u << 0)
#define EVT_SD_REMOVED  (1u << 1)

/* Thread entry points. */
void drive_thread_entry(ULONG arg);
void usbin_thread_entry(ULONG arg);
void sdlife_thread_entry(ULONG arg);
void menu_thread_entry(ULONG arg);
void boot_thread_entry(ULONG arg);   /* core bring-up + keyboard walk       */

/* Core bring-up sequence (reset, RAM clear, release 6502). Runs in the boot
 * thread so its tx_thread_sleep hold-times actually wait. Non-portable (touches
 * FPGA HAL), so not a host-tested service step. */
void tonnere_boot_core(void);

#if defined(FPGA_BUS_STM32)
/* SD step-(ii) internal SPI microSD bring-up: one-shot init at boot, optional
 * dir-listing self-test. Board-only (touches SPI3). Called from boot thread. */
void spi_sd_bringup(void);
#endif

/* Portable per-iteration service steps (unit-tested on host). Each returns
 * after doing at most one unit of work, so they compose into the wait-loop and
 * can be driven directly by tests. The SD lifecycle has its own service with its
 * own header (App/sd_media.h: sd_media_poll) because it owns state and a
 * hardware adapter rather than being a bare step. */
void drive_service_step(void);
void pot_reset_service_step(void);
void fpga_irq_isr_arm(int enable);
void fpga_irq_isr_dispatch(void);
void usbin_service_step(void);
void menu_service_step(void);
/* Freeze/restore the Atari through App/freeze.c (menu thread or host REPL,
 * never an ISR). 0 = ok; -1 = refused because the menu page does not hold the
 * core paused, or the copy failed (see freeze_last_error()). */
int menu_freezer_toggle(void);
/* F11 (which=1, settings) / F12 (which=2, devices) from the USB keyboard seam, pressed=1/0. These
 * are menu keys and are consumed there, never injected into the Atari matrix. */
void menu_hotkey(int which, int pressed);
/* Non-zero while an interactive menu or file selector owns the screen/input. */
int  menu_is_active(void);
#if defined(FPGA_BUS_FAKE)
void menu_set_active_for_test(int active);
#endif

/* One-time creation of threads + sync objects from a byte pool. */
UINT app_threads_create(TX_BYTE_POOL *pool);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_APP_THREADS_H */
