/*
 * app_threads.c — thread shells + sync object creation.
 *
 * The shells are deliberately tiny: block on the relevant event, run one
 * service step, loop. All substantive logic lives in the *_service_step()
 * functions (elsewhere), which are exercised on the host without threads.
 * The one exception is sdlife, which drives the SD media state machine
 * (App/sd_media.c) — that state machine IS the substantive logic and is shared
 * with the Linux build, whose hardware comes from platform_sd_media_hw().
 */
#include "app_threads.h"
#include "atari_drive_emulator.h"
#include "fpga_bus.h"
#include "logger.h"
#include "machine_config.h"
#include "profiles.h"
#include "sd_media.h"
#include "menu_input.h"
#include "usb_joystick.h"
#include "platform.h"
#if defined(FPGA_BUS_STM32)
#include "rtc_bringup.h"   /* rtc_bringup() — board-only RTC init */
#endif

TX_EVENT_FLAGS_GROUP g_fpga_events;
TX_EVENT_FLAGS_GROUP g_sd_events;
TX_QUEUE             g_input_queue;

/* SimpleDir scratch arena: dir_init() hands this to the directory layer, which
 * packs variable-length entries (~24-32 B each) into it. 16 KiB holds ~500+
 * entries; filtered-out files consume zero arena space. On target keep it out
 * of CCM — USBX reserves that entire 64 KiB bank. */
#define SD_MEDIA_DIR_ARENA (16u * 1024u)
static uint8_t s_sd_dir_arena[SD_MEDIA_DIR_ARENA] __attribute__((aligned(4)));

static TX_THREAD t_drive, t_usbin, t_sdlife, t_menu, t_boot;

#define STACK_DRIVE  (3*1024)   /* FileX sector reads/writes inside drive thread */
#define STACK_USBIN  (2*1024)
#define STACK_SDLIFE (4*1024)   /* FileX calls can be stack-hungry */
#define STACK_MENU   (3*1024)
#define STACK_BOOT   (2*1024)
#define INPUT_QUEUE_MSGS 32

/*
 * On host builds (or integrators passing TX_NULL), the port owns a fallback
 * byte pool so a tiny default TX_APP_MEM_POOL_SIZE can't starve us. On STM32
 * app_azure_rtos.c always passes &tx_app_byte_pool (16 KB), so skip this
 * fallback buffer to save ~16.5 KB of SRAM.
 */
#if !defined(FPGA_BUS_STM32)
#define PORT_POOL_SIZE ( STACK_DRIVE + STACK_USBIN + STACK_SDLIFE + STACK_MENU \
                       + STACK_BOOT \
                       + (INPUT_QUEUE_MSGS * sizeof(ULONG)) + 2048 /* overhead */ )
static UCHAR        s_port_pool_mem[PORT_POOL_SIZE];
static TX_BYTE_POOL s_port_pool;
#endif

/* ---- thread shells ---- */
void drive_thread_entry(ULONG arg) {
    (void)arg;
    for (;;) {
        ULONG flags = 0;
        /* Highest priority: wake immediately on SIO command/RX IRQ, with a
         * 100 ms fallback wake so any byte queued before EXTI init is drained. */
        tx_event_flags_get(&g_fpga_events, EVT_SIO_CMD | EVT_SIO_RX,
                           TX_OR_CLEAR, &flags, 10);
        drive_service_step();
    }
}

void usbin_thread_entry(ULONG arg) {
    (void)arg;
    for (;;) {
        /* USB input arrives via the USBX HID client publishing to the queue;
         * the step consumes and injects through the FPGA HAL. A short wait keeps
         * the thread responsive without spinning. */
        usbin_service_step();
        tx_thread_sleep(1);
    }
}

/* sdlife: the SD media lifecycle service. Owns the card end to end — presence
 * debounce, init, mount, bind to SimpleFile, removal detect, suspend/drain,
 * tear down — and this thread is the only caller of sd_media_poll(). The
 * hardware behind it is per-target (SDIO on the board, a RAM image on Linux);
 * the state machine is the same code, which is what makes the menu's file
 * browsing testable on Linux.
 *
 * The period is the debounce time constant: SD_MEDIA_DEBOUNCE_POLLS polls at
 * 50 ms = ~150 ms before an insert or a pull is believed. A poll that mounts
 * does real work in this thread (card init, FileX open, root listing), which is
 * why the thread sits at a low priority: the 6502 and SIO threads must not lose
 * a frame to a slow card. */
void sdlife_thread_entry(ULONG arg) {
    (void)arg;
    for (;;) {
        sd_media_poll();
        tx_thread_sleep(SD_MEDIA_POLL_TICKS);
    }
}

void menu_thread_entry(ULONG arg) {
    (void)arg;
    for (;;) {
        menu_service_step();
        tx_thread_sleep(2);
    }
}

/* ---- core bring-up (runs in the boot thread, so sleeps really wait) ---- */
#if defined(FPGA_BUS_STM32)
void tonnere_boot_core(void) {
    /* Atari starts paused, reset deasserted while we set config. */
    fpga_core_set_pause(1);
    fpga_core_set_reset(0);
    machine_config_apply_all(0);    /* Si5351 already set to 576p PAL at startup */

    /* Clear the RAM the 6502 boots from. ext 0x20 = FPGA block 8, which
     * fsmc_adaptor maps to legacy 0x100000 (DMA byte addr 0x200000, bits
     * 23..21 = "001"); the core's address_decoder sends that to its RAM port,
     * which tonnere.vhdl wires to the SRAM2 chip. So this IS the Atari RAM,
     * even though the adaptor comments call block 8 "SRAM1". (Block 9 / ext
     * 0x24 lands in the flash/ROM region, not SRAM2.)
     * Board-only: the aperture window is a raw FSMC pointer (0x60000000) that
     * doesn't exist on host, so guard it. */
#if defined(FPGA_BUS_STM32)
    {
        log_puts("Cleaning SRAM\r\n");
        fpga_aperture_set_ext(1, 0x20);
        volatile uint16_t *win = FPGA_APERTURE1_ADDR;
        for (int addr = 0; addr < 65536; ++addr) win[addr] = 0;
        log_puts("Verifying SRAM\r\n");
        for (int addr = 0; addr < 65536; ++addr) 
        {
            uint16_t val = win[addr];
            if (val!=0) log_printf("Read of sram %x was non-zero %x\n",addr,val);
        }

        log_puts("Cleaning SDRAM\r\n");
        fpga_aperture_set_ext(1, 0x0);
        for (int addr = 0; addr < 65536; ++addr) win[addr] = 0;
        log_puts("Verifying SDRAM\r\n");
        for (int addr = 0; addr < 65536; ++addr) 
        {
            uint16_t val = win[addr];
            if (val!=0) log_printf("Read of sdram %x was non-zero %x\n",addr,val);
        }
    }
#endif

    /* Load Profile 1 settings + OS/BASIC/Freezer ROMs from STM32 internal
     * flash (after SDRAM clear, before releasing 6502 reset). */
    (void)profile_load_flash(1, 1);

    tx_thread_sleep(TX_TIMER_TICKS_PER_SECOND/2); // Wait a little for USB to connect, so we can hold option? Better way?!

    /* Pulse 6502 reset — these sleeps now really wait (thread context). */
    log_puts("Booting 6502\r\n");
    fpga_core_set_cold_reset(1);
    fpga_core_set_reset(1);
    tx_thread_sleep(10);
    fpga_core_set_reset(0);
    fpga_core_set_cold_reset(0);
    tx_thread_sleep(10);
    fpga_core_set_pause(0);         /* release — Atari runs */

    fpga_kbd_special(0, 0, 0);
    log_puts("core released\r\n");
}

/* ---- boot / keyboard-walk thread ---- *
 * One-shot core bring-up, then walk a single set bit through the 64-bit key
 * matrix (kbd0..kbd3 = bits 0-15, 16-31, 32-47, 48-63), one key per second, so
 * you can map each bit position to a physical key. When the USB keyboard is
 * wired up, this walk is replaced by the HID->matrix mapping. */
void boot_thread_entry(ULONG arg) {
    (void)arg;
    tonnere_boot_core();

#if defined(FPGA_BUS_STM32)
    /* Bring up the internal SPI microSD "hard drive" once (no detect, no retry).
     * Runs after core bring-up; logs + optionally lists its root as a self-test. */
    spi_sd_bringup();

    /* Bring up the internal RTC (LSE + VBAT). Warm boots find it already ticking
     * and return immediately; only a cold start waits for the crystal, and that
     * wait is HERE in the thread, never on the boot path. */
    rtc_bringup();
#endif

/*    uint64_t x = 1;
    for (;;) {
        log_printf("kbd matrix = %08lx%08lx\r\n",
                   (unsigned long)(x >> 32),
                   (unsigned long)(x & 0xFFFFFFFFu));
        fpga_kbd_matrix_write((uint16_t)(x        & 0xFFFF),
                              (uint16_t)((x >> 16) & 0xFFFF),
                              (uint16_t)((x >> 32) & 0xFFFF),
                              (uint16_t)((x >> 48) & 0xFFFF));
        x <<= 1;
        if (x == 0) x = 1;
        tx_thread_sleep(100);       // 1 s at 100 Hz tick — real delay 
    }*/
}

#endif /* FPGA_BUS_STM32 */

/* ---- creation ---- */
UINT app_threads_create(TX_BYTE_POOL *pool) {
    void *sp; UINT st;

    /* Use the port's own pool by default so a small CubeMX TX_APP_MEM_POOL_SIZE
     * can't starve us. If the caller explicitly passes a pool, honour it (lets
     * an integrator override), otherwise create ours. */
    if (pool == TX_NULL) {
#if !defined(FPGA_BUS_STM32)
        st = tx_byte_pool_create(&s_port_pool, "tonnerexl", s_port_pool_mem, PORT_POOL_SIZE);
        if (st) { log_printf("port pool create failed: %u\r\n", st); return st; }
        pool = &s_port_pool;
#else
        log_puts("app_threads_create: NULL thread_pool\r\n");
        return TX_POOL_ERROR;
#endif
    }

    st = tx_event_flags_create(&g_fpga_events, "fpga_evt"); if (st) return st;
    st = tx_event_flags_create(&g_sd_events,   "sd_evt");   if (st) return st;

    /* Hand the shared lifecycle service this target's card hardware. Starting
     * here (not in app_main) means the event group already exists, so the first
     * mount can publish EVT_SD_INSERTED to whoever is listening. */
    sd_media_attach(platform_sd_media_hw(), s_sd_dir_arena,
                    (int)sizeof(s_sd_dir_arena), &g_sd_events);

    void *qmem;
    st = tx_byte_allocate(pool, &qmem, INPUT_QUEUE_MSGS * sizeof(ULONG), TX_NO_WAIT);
    if (st) { log_printf("alloc queue (%u B) failed: %u\r\n",
                         (unsigned)(INPUT_QUEUE_MSGS*sizeof(ULONG)), st); return st; }
    st = tx_queue_create(&g_input_queue, "input", TX_1_ULONG, qmem,
                         INPUT_QUEUE_MSGS * sizeof(ULONG));
    if (st) { log_printf("queue_create failed: %u\r\n", st); return st; }

    machine_config_init();
    profiles_init();
    drive_emulator_init();
    menu_input_init();
    usb_joystick_init();

    st = tx_byte_allocate(pool, &sp, STACK_DRIVE, TX_NO_WAIT);
    if (st) { log_printf("alloc drive stack (%u B) failed: %u\r\n", STACK_DRIVE, st); return st; }
    st = tx_thread_create(&t_drive, "drive", drive_thread_entry, 0, sp, STACK_DRIVE,
                          PRIO_DRIVE, PRIO_DRIVE, TX_NO_TIME_SLICE, TX_AUTO_START);
    if (st) { log_printf("create drive failed: %u\r\n", st); return st; }

    st = tx_byte_allocate(pool, &sp, STACK_USBIN, TX_NO_WAIT);
    if (st) { log_printf("alloc usbin stack failed: %u\r\n", st); return st; }
    st = tx_thread_create(&t_usbin, "usbin", usbin_thread_entry, 0, sp, STACK_USBIN,
                          PRIO_USBIN, PRIO_USBIN, TX_NO_TIME_SLICE, TX_AUTO_START);
    if (st) { log_printf("create usbin failed: %u\r\n", st); return st; }

    st = tx_byte_allocate(pool, &sp, STACK_SDLIFE, TX_NO_WAIT);
    if (st) { log_printf("alloc sdlife stack failed: %u\r\n", st); return st; }
    st = tx_thread_create(&t_sdlife, "sdlife", sdlife_thread_entry, 0, sp, STACK_SDLIFE,
                          PRIO_SDLIFE, PRIO_SDLIFE, TX_NO_TIME_SLICE, TX_AUTO_START);
    if (st) { log_printf("create sdlife failed: %u\r\n", st); return st; }

    st = tx_byte_allocate(pool, &sp, STACK_MENU, TX_NO_WAIT);
    if (st) { log_printf("alloc menu stack failed: %u\r\n", st); return st; }
    st = tx_thread_create(&t_menu, "menu", menu_thread_entry, 0, sp, STACK_MENU,
                          PRIO_MENU, PRIO_MENU, TX_NO_TIME_SLICE, TX_AUTO_START);
    if (st) { log_printf("create menu failed: %u\r\n", st); return st; }

    /* The boot thread does board bring-up (core reset, RAM clear over the FSMC
     * aperture) then the keyboard-matrix walk — all hardware-only scaffolding.
     * Don't create it on host, where there's no FSMC and the walk would spin
     * forever in the test harness. */
#if defined(FPGA_BUS_STM32)
    st = tx_byte_allocate(pool, &sp, STACK_BOOT, TX_NO_WAIT);
    if (st) { log_printf("alloc boot stack failed: %u\r\n", st); return st; }
    st = tx_thread_create(&t_boot, "boot", boot_thread_entry, 0, sp, STACK_BOOT,
                          PRIO_BOOT, PRIO_BOOT, TX_NO_TIME_SLICE, TX_AUTO_START);
    if (st) { log_printf("create boot failed: %u\r\n", st); return st; }
#else
    (void)t_boot;
#endif

    return TX_SUCCESS;
}
