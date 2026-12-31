/*
 * app_service_steps.c — portable per-iteration logic for each thread (v0.2).
 *
 * Seams where ported EclaireXL logic lands. No RTOS primitives as args; host
 * unit tests call these directly. Each has a TODO marking where reference logic
 * slots in.
 */
#include "app_threads.h"
#include "atari_drive_emulator.h"
#include "console_text.h"
#include "mainmenu.h"
#include "machine_config.h"
#include "menu_input.h"
#include "profiles.h"
#include "usb_joystick.h"

#include "sd_media.h"
#include "fpga_bus.h"
#include "adc_dma.h"
#include "logger.h"
#include "menu_status.h"
#include "freeze.h"

/* Which CONSOLE_PHYS bit (if any) is the physical Freezer input. v0.7 defines
 * none: contract section 5 lists Start@0, Select@1, Option@2 only, so the
 * default disables the button and menu_freezer_toggle() stays the entry point.
 * Set this to the bit number when the RTL gains one. */
#ifndef MENU_FREEZER_CONSOLE_BIT
#define MENU_FREEZER_CONSOLE_BIT (-1)
#endif
#if defined(FPGA_BUS_STM32)
#include "main.h"   /* FPGA_IRQ_GPIO_Port / FPGA_IRQ_Pin */
#endif

/* Drive/SIO service step:
 *  - Edge-IRQ safe ordering: clear SIO pending bits BEFORE draining RX FIFO
 *    (when called directly without EXTI ISR, e.g. in host tests; on target the
 *    EXTI ISR already cleared them before posting EVT_SIO_*).
 *  - If SD card is unmounted, eject any stale drive slots cleanly.
 *  - Run the non-blocking SIO command/data state machine until RX FIFO empty. */
void drive_service_step(void) {
    fpga_irq_clear((uint16_t)((1u << IRQ_SIO_CMD_BIT) |
                              (1u << IRQ_SIO_RX_BIT)  |
                              (1u << IRQ_SIO_TX_BIT)));
    if (!sd_media_is_mounted()) {
        drive_eject_all();
    }
    drive_emulator_service();
}

/* Paddle IRQ:  -> POT_RESET: dump on, NOT(POT_RESET): adc dma on */

/* GDB-readable IRQ counters (print pot_irq_diag any time; no logging from ISR
 * context). entries=EXTI edges seen; clamps/releases=bits actually handled;
 * loops>entries means the re-check loop caught a mid-handling event;
 * raw_pending shows what the FPGA reported. */
volatile struct {
    uint32_t entries;
    uint32_t clamps;
    uint32_t releases;
    uint32_t loops;
    uint16_t last_pending;   /* masked pending of the last handled iteration */
    uint16_t raw_pending;    /* pending & enabled at entry, unmasked */
} pot_irq_diag;

/* 1 = printer thread logs pot_irq_diag once a second (set via GDB if debugging). */
volatile uint32_t pot_irq_log = 0u;

void pot_reset_service_step(void) {
    int first = 1;
    pot_irq_diag.entries++;
    for (;;) {
        uint16_t p = fpga_irq_pending() & fpga_irq_enabled();
        if (first) { pot_irq_diag.raw_pending = p; first = 0; }
        p &= (1u << IRQ_POT_RESET_LH_BIT) | (1u << IRQ_POT_RESET_HL_BIT);
        if (!p) break;
        pot_irq_diag.loops++;
        pot_irq_diag.last_pending = p;
        if (p & (1u << IRQ_POT_RESET_LH_BIT)) { adc_dma_paddle_pins_clamp(); pot_irq_diag.clamps++; }
        if (p & (1u << IRQ_POT_RESET_HL_BIT)) { adc_dma_paddle_pins_release(); pot_irq_diag.releases++; }
        fpga_irq_clear(p);
    }
}

static volatile int s_fpga_irq_armed;

void fpga_irq_isr_arm(int enable) {
    s_fpga_irq_armed = enable ? 1 : 0;
}

/* Unified FPGA EXTI ISR dispatcher:
 *  - Handles POT_RESET inline for minimum paddle-discharge latency.
 *  - Clears ALL pending enabled bits (both POT and SIO) inside the ISR before
 *    returning so the shared open-drain active-low FPGA_IRQ line is guaranteed
 *    to release high and cannot mask subsequent falling edges.
 *  - Posts EVT_SIO_CMD / EVT_SIO_RX to g_fpga_events (ThreadX ISR-safe) to
 *    wake the high-priority drive thread. */
void fpga_irq_isr_dispatch(void) {
    if (!s_fpga_irq_armed) return;
    int first = 1;
    ULONG sio_events = 0u;
    pot_irq_diag.entries++;
    for (;;) {
        uint16_t p = fpga_irq_pending() & fpga_irq_enabled();
        if (first) { pot_irq_diag.raw_pending = p; first = 0; }
        if (!p) break;
        pot_irq_diag.loops++;
        pot_irq_diag.last_pending = p;
        if (p & (1u << IRQ_POT_RESET_LH_BIT)) { adc_dma_paddle_pins_clamp();   pot_irq_diag.clamps++; }
        if (p & (1u << IRQ_POT_RESET_HL_BIT)) { adc_dma_paddle_pins_release(); pot_irq_diag.releases++; }
        if (p & (1u << IRQ_SIO_CMD_BIT))      { sio_events |= EVT_SIO_CMD; }
        if (p & (1u << IRQ_SIO_RX_BIT))       { sio_events |= EVT_SIO_RX; }
        if (p & (1u << IRQ_SIO_TX_BIT))       { sio_events |= EVT_SIO_TX; }
        fpga_irq_clear(p);
    }
    if (sio_events != 0u) {
        tx_event_flags_set(&g_fpga_events, sio_events, TX_OR);
    }
}

/* USB input & joystick service step (10 ms cadence):
 *  - Drain legacy g_input_queue keyboard messages if any.
 *  - Flush USB joystick/gamepad/Xbox 360 state to FPGA JOY01/JOY23, dispatch
 *    Xbox 360 console/menu hotkeys, and poll physical+USB joysticks for menu
 *    navigation (runs even while menu_thread is blocked in menu_input_wait). */
void usbin_service_step(void) {
    ULONG msg;
    if (tx_queue_receive(&g_input_queue, &msg, TX_NO_WAIT) == TX_SUCCESS) {
        /* msg encodes: bit31 = pressed, bits7:0 = kbcode (placeholder scheme). */
        uint8_t kbcode = (uint8_t)(msg & 0x3fu);
        int pressed = (msg >> 31) & 1u;
        fpga_kbd_set(kbcode, pressed);
        fpga_kbd_flush();
    }
    usb_joystick_service();
}

/* SD lifecycle: entirely STM32-side (SDIO), not an FPGA service. It lives in
 * App/sd_media.c as sd_media_poll() because it owns state (the SM) plus a
 * hardware adapter, rather than being a bare per-iteration step. */

/*
 * ---- F10 / F11 / F12: the machine/menu hotkeys ----
 *
 * They arrive on the USB thread, which must not block: the menu reads its own
 * input from that same thread, so running it there would deadlock. The hotkey
 * only records the request; the menu thread (lowest priority) runs it, doing
 * what the reference's actions() did around every menu — pause, freeze, menu,
 * restore, unpause (or reboot if the menu asked for one).
 */
static volatile int s_menu_request;  /* 0 none, 1 F11 settings, 2 F12 devices, 3 F10 cold boot */
static volatile int s_menu_active;   /* 1 while a menu/selector owns screen */
static volatile int s_f10_held;      /* F10 (or Xbox LT+RT / LT+R3) still down */

static int f10_held(void)
{
    return s_f10_held != 0;
}

int menu_is_active(void)
{
    return s_menu_active != 0;
}

#if defined(FPGA_BUS_FAKE)
void menu_set_active_for_test(int active)
{
    s_menu_active = active ? 1 : 0;
}
#endif

void menu_hotkey(int which, int pressed)
{
    if (which == 3) s_f10_held = pressed ? 1 : 0;
    if (!pressed) return;
    if (s_menu_active) {
        /* Pressing F11/F12 while a menu is already open closes it cleanly
         * instead of queueing a second open behind it. Ignore F10 mid-menu. */
        if (which == 1 || which == 2) {
            struct menu_input ev;
            ev.x = ev.y = ev.fire = ev.escape = ev.key = 0;
            ev.escape = 1;
            menu_input_post(&ev);
        }
        return;
    }
    if (which >= 1 && which <= 3) {
        s_menu_request = which;
    }
}

static void menu_run(int request)
{
    int took_pause = !menu_status_core_paused();
    int menu_res;
    int rc;

    if (request == 3) {
        /* Hold the 6502 in reset until the cold-boot key/combo is released,
         * like holding RESET on a real machine. Whatever console keys are
         * down when it is let go (e.g. one Xbox trigger kept held = Option)
         * are seen by the OS cold start; a pulse here would be over long
         * before a person could change what they are holding. */
        machine_reboot_hold(MACHINE_REBOOT_COLD, f10_held);
        return;
    }

    /* Pause 6502 (matching reference actions(): pause -> freeze -> display ->
     * menu -> restore -> unpause/reboot), release any held Atari keys, then
     * snapshot Atari RAM + custom-chip mirrors + PORTB before switching ANTIC
     * to our $0600 menu display list. */
    if (took_pause) {
        fpga_core_set_pause(1);
    }
    fpga_core_set_freezer(0);
    fpga_kbd_clear_all();
    fpga_kbd_flush();
    fpga_kbd_special(0, 0, 0);

    if (freeze_capture_default() != 0) {
        log_printf("menu: freeze capture failed (err=%d), ignoring F%d\r\n",
                   freeze_last_error(), request == 1 ? 11 : 12);
        fpga_core_set_freezer(machine_get_freezer_enable());
        if (took_pause) {
            fpga_core_set_pause(0);
        }
        return;
    }
    menu_status_note_freeze(1, 0);

    console_setup_display();
    console_init();
    console_flush();

    s_menu_active = 1;
    if (request == 1) {
        menu_res = mainmenu_settings();
    } else {
        menu_res = mainmenu_devices();
    }
    s_menu_active = 0;

    rc = freeze_restore_default();
    if (!took_pause) {
        /* Diagnostic screen was active before the menu: put its display list
         * back and force an immediate repaint on the next menu tick. */
        console_setup_display();
        console_init();
    }
    menu_status_note_freeze(0, rc);

    if (menu_res == MAINMENU_RES_COLD_REBOOT) {
        machine_reboot(MACHINE_REBOOT_COLD);
    } else if (menu_res == MAINMENU_RES_WARM_REBOOT) {
        machine_reboot(MACHINE_REBOOT_WARM);
    } else {
        fpga_core_set_freezer(machine_get_freezer_enable());
        if (took_pause) {
            fpga_core_set_pause(0);
        }
    }
    log_printf("menu: F%d closed (res=%d, restore=%d err=%d)\r\n",
               request == 1 ? 11 : 12, menu_res, rc, freeze_last_error());
}

/* Freeze/restore toggle. Safe to call from any thread context that may touch
 * the Atari window (the menu thread, the host REPL); it is NOT ISR-safe.
 * Returns 0 on success. The core must be stopped: capturing while the 6502 runs
 * yields a torn image and restoring into a running machine corrupts it, so this
 * refuses rather than guessing when the menu does not hold the pause. */
int menu_freezer_toggle(void) {
    static int frozen;

    if (!menu_status_core_paused()) {
        log_printf("menu: freezer ignored, core not paused\r\n");
        return -1;
    }
    int rc = frozen ? freeze_restore_default() : freeze_capture_default();
    log_printf("menu: freezer %s rc=%d err=%d bytes=%lu\r\n",
               frozen ? "restore" : "capture", rc, freeze_last_error(),
               (unsigned long)freeze_last_bytes());
    if (rc == 0) frozen = !frozen;
    menu_status_note_freeze(frozen, rc);
    return rc;
}


void menu_service_step(void) {
    static int s_sd_was_mounted;
    static int s_sd_override_done;
    int sd_now = sd_media_is_mounted();
    if (!s_sd_was_mounted && sd_now && !s_sd_override_done) {
        s_sd_override_done = 1;
        struct machine_core_state old_core;
        machine_get_core_state(&old_core);
        unsigned ov = profile_load_sd(1);
        if ((ov & PROF_SD_ROMS) != 0u || machine_core_changed(&old_core)) {
            machine_reboot(MACHINE_REBOOT_COLD_NOCART);
        }
    }
    if (s_sd_was_mounted && !sd_now) {
        mainmenu_clear_drives();
    }
    s_sd_was_mounted = sd_now;

    uint16_t phys = fpga_console_phys_read();
    (void)phys;

    /* A menu key was pressed on the USB thread; run it here, where blocking is
     * allowed and where the menu's own input queue is drained. */
    if (s_menu_request != 0) {
        int request = s_menu_request;
        s_menu_request = 0;
        menu_run(request);
    }

    /* Debug printer for the paddle IRQ counters (thread context; the ISR must
     * never log). Now a 1 s heartbeat with LIVE pend/lvl, not just counter
     * changes: a pending that latches but never edges the line was invisible
     * before. pot_irq_log=0 to silence. */
    static uint32_t tick;
    static int armed;
    if (!armed && pot_irq_log) { armed = 1; log_printf("potirq: printer armed\r\n"); }
    if (++tick >= 50u) {            /* menu thread ticks every 20 ms */
        tick = 0;
        if (pot_irq_log) {
            uint16_t pend = fpga_irq_pending();
            /* Diagnostic clear removed: the EXTI path is proven. A forced
             * clear here bypasses clamp/release and can strand one pot scan. */
            uint16_t ppot = pend & ((1u << IRQ_POT_RESET_LH_BIT) | (1u << IRQ_POT_RESET_HL_BIT));
            (void)ppot;
#if defined(FPGA_BUS_STM32)
            unsigned lvl = (unsigned)HAL_GPIO_ReadPin(FPGA_IRQ_GPIO_Port, FPGA_IRQ_Pin);
#else
            unsigned lvl = 0u;
#endif
            log_printf("potirq: ent=%lu cl=%lu rel=%lu lp=%lu raw=%04X last=%04X pend=%04X lvl=%u\r\n",
                       (unsigned long)pot_irq_diag.entries,
                       (unsigned long)pot_irq_diag.clamps,
                       (unsigned long)pot_irq_diag.releases,
                       (unsigned long)pot_irq_diag.loops,
                       pot_irq_diag.raw_pending, pot_irq_diag.last_pending,
                       pend, lvl);
        }
    }

    /* Phase 4 step 1: the diagnostic screen. It pauses the core and draws
     * through the Atari memory window (App/console_text.c), which is the
     * display path every later menu screen uses. */
    menu_status_step();

    /* Freezer button, if the RTL ever reports one. v0.7 CONSOLE_PHYS carries
     * only Start/Select/Option (contract section 5), so there is nothing to edge
     * detect yet; the bit number is a switch, not a guess. The trigger logic
     * itself lives in menu_freezer_toggle() so a menu key, the host REPL or a
     * future RTL bit can all drive the same path. */
#if MENU_FREEZER_CONSOLE_BIT >= 0
    static uint16_t s_console_prev;
    uint16_t cons = fpga_console_phys_read();
    if ((cons & (1u << MENU_FREEZER_CONSOLE_BIT)) &&
        !(s_console_prev & (1u << MENU_FREEZER_CONSOLE_BIT))) {
        (void)menu_freezer_toggle();
    }
    s_console_prev = cons;
#endif

    /* TODO(port): observe physical console keys (Start/Select/Option) for menu
     * navigation. Physical Reset is no longer a console key — the RESET key
     * drives the 6502 reset line directly; if the menu needs to react to it,
     * expose it via a dedicated signal/IRQ from the RTL. */
    /* TODO(port): replace menu_status_step() with the ported menu.c/fileselector.c
     * screens once the display path is confirmed on hardware. The Freezer block
     * above moves into that menu's own key handling. */
}
