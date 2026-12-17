/*
 * app_service_steps.c — portable per-iteration logic for each thread (v0.2).
 *
 * Seams where ported EclaireXL logic lands. No RTOS primitives as args; host
 * unit tests call these directly. Each has a TODO marking where reference logic
 * slots in.
 */
#include "app_threads.h"
#include "console_text.h"
#include "fileselector.h"
#include "menu.h"
#include "menu_input.h"

#include "sd_media.h"
#include "simplefile.h"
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

/* Drive/SIO: on an IRQ, demux via the interrupt controller, then drain SIO.
 * Real ATR/ATX protocol SM ports here.
 *
 * Edge-IRQ ordering matters: clear the pending bits BEFORE draining the RX FIFO.
 * The RX IRQ is a single rising edge on empty->non-empty (contract §6). If we
 * cleared after draining, a byte arriving between the drain finishing and the
 * clear would set a fresh edge that the clear then wipes — and since the FIFO
 * stays non-empty, no new edge ever comes, stranding that byte. Clearing first
 * means such a byte's edge stays latched for the next wake. We then drain until
 * the FIFO reports empty (read-until-empty rule, §6) to catch bytes already
 * queued. */
void drive_service_step(void) {
    uint16_t pending = fpga_irq_pending();

    /* clear first (edge-IRQ safe) */
    fpga_irq_clear((uint16_t)((1u<<IRQ_SIO_CMD_BIT) | (1u<<IRQ_SIO_RX_BIT) | (1u<<IRQ_SIO_TX_BIT)));

    if (pending & (1u << IRQ_SIO_CMD_BIT)) {
        /* TODO(port): a new SIO command frame is starting. */
    }
    if (pending & ((1u << IRQ_SIO_RX_BIT) | (1u << IRQ_SIO_CMD_BIT))) {
        /* Drain until empty regardless of which bit woke us — a command frame
         * also brings bytes, and one edge may cover several bytes. */
        uint8_t b;
        while (fpga_sio_getc(&b)) {
            /* TODO(port): feed b into the SIO command/frame state machine. */
        }
    }
    if (pending & (1u << IRQ_SIO_TX_BIT)) {
        /* TODO(port): transmit of the queued frame completed. */
    }
}

/* Paddle IRQ:  -> POT_RESET: dump on, NOT(POT_RESET): adc dma on */

/* GDB-readable IRQ counters (print pot_irq_diag any time; no logging from ISR
 * context). entries=EXTI edges seen; clamps/releases=bits actually handled;
 * loops>entries means the re-check loop caught a mid-handling event;
 * raw_pending shows what the FPGA reported (SIO bits there = enable mask or
 * clear is wrong; clamps==0 with entries>0 = bits 3/4 never reaching us). */
volatile struct {
    uint32_t entries;
    uint32_t clamps;
    uint32_t releases;
    uint32_t loops;
    uint16_t last_pending;   /* masked pending of the last handled iteration */
    uint16_t raw_pending;    /* pending & enabled at entry, unmasked */
} pot_irq_diag;

/* 1 = printer thread logs pot_irq_diag once a second while it changes. */
volatile uint32_t pot_irq_log = 1u;

void pot_reset_service_step(void) {
    int first = 1;
    pot_irq_diag.entries++;
    for (;;) {
        uint16_t p = fpga_irq_pending() & fpga_irq_enabled();
        if (first) { pot_irq_diag.raw_pending = p; first = 0; }
        p &= (1u << IRQ_POT_RESET_LH_BIT) | (1u << IRQ_POT_RESET_HL_BIT); // Only these are ours to handle
        if (!p) break;
        pot_irq_diag.loops++;
        pot_irq_diag.last_pending = p;
        if (p & (1u << IRQ_POT_RESET_LH_BIT)) { adc_dma_paddle_pins_clamp(); pot_irq_diag.clamps++; }
        if (p & (1u << IRQ_POT_RESET_HL_BIT)) { adc_dma_paddle_pins_release(); pot_irq_diag.releases++; }
        fpga_irq_clear(p);
    }
}

/* USB input: pull a decoded key event off the queue and set it in the matrix
 * shadow, then flush. Real HID->KBCODE mapping ports here in Phase 2. */
void usbin_service_step(void) {
    ULONG msg;
    if (tx_queue_receive(&g_input_queue, &msg, TX_NO_WAIT) == TX_SUCCESS) {
        /* msg encodes: bit31 = pressed, bits7:0 = kbcode (placeholder scheme). */
        uint8_t kbcode = (uint8_t)(msg & 0x3fu);
        int pressed = (msg >> 31) & 1u;
        fpga_kbd_set(kbcode, pressed);
        fpga_kbd_flush();
    }
}

/* SD lifecycle: entirely STM32-side (SDIO), not an FPGA service. It lives in
 * App/sd_media.c as sd_media_poll() because it owns state (the SM) plus a
 * hardware adapter, rather than being a bare per-iteration step. */

/* Menu: one UI tick. Also observe the physical console/Reset switches so a
 * hardware Reset can drive a menu action. Real menu ports here in Phase 4. */
/* F11 (drive selection) / F12 (settings) from the USB keyboard path. The menus
 * themselves are the next Phase 4 step; until they exist the key only runs the
 * freeze service, which is the half of the reference behaviour that is already
 * portable: pause -> freeze -> menu -> restore. When a menu is ported it slots
 * in here around the existing capture/restore, not somewhere else. */
/*
 * ---- F11 / F12: the menu keys ----
 *
 * They arrive on the USB thread, which must not block: the menu reads its own
 * input from that same thread, so running it there would deadlock. The hotkey
 * only records the request; the menu thread (lowest priority) runs it, doing
 * what the reference's actions() did around every menu — pause, freeze, menu,
 * restore, unpause.
 */
static volatile int s_menu_request;        /* 0 none, 1 drive selection, 2 settings */
static volatile int s_menu_active;         /* 1 while a menu/selector owns screen   */
static char s_menu_path[64];               /* last chosen path, for the log */

/* struct SimpleFile is opaque outside the FileX adapter (its layout is the
 * adapter's business — FX_FILE plus two paths, ~600-856 bytes), so the handle
 * lives in a generous static buffer sized through the API. */
#define MENU_FILE_SLOT 1024u
static uint8_t s_menu_file_mem[MENU_FILE_SLOT] __attribute__((aligned(8)));
static struct SimpleFile *s_menu_file;

static struct SimpleFile *menu_file_handle(void)
{
    if (!s_menu_file) {
        if (file_struct_size() > (int)sizeof(s_menu_file_mem)) {
            log_printf("menu: SimpleFile needs %d bytes, have %u\r\n",
                       file_struct_size(), (unsigned)sizeof(s_menu_file_mem));
            return 0;
        }
        memset(s_menu_file_mem, 0, sizeof(s_menu_file_mem));
        s_menu_file = (struct SimpleFile *)s_menu_file_mem;
    }
    return s_menu_file;
}

int menu_is_active(void)
{
    return s_menu_active != 0;
}

void menu_hotkey(int which, int pressed)
{
    if (!pressed) return;
    if (s_menu_active) {
        /* Pressing F11/F12 while a menu is already open closes it cleanly
         * instead of queueing a second open behind it. */
        struct menu_input ev;
        ev.x = ev.y = ev.fire = ev.key = 0;
        ev.escape = 1;
        menu_input_post(&ev);
        return;
    }
    s_menu_request = (which == 1) ? 1 : 2;
}

static void menu_display_media(void *menu_data, void *user_data)
{
    (void)menu_data; (void)user_data;
    console_printf("sd card     %s", sd_media_is_mounted() ? "mounted" : "no card");
}

/* Fire on "choose disk image": run the selector and report what was picked. The
 * file is closed again on purpose — mounting a disk into D1 is Phase 5, and a
 * handle held across a card removal buys nothing in the meantime. */
static int menu_action_selector(void *menu_data, struct menu_input *in, void *user_data)
{
    struct SimpleFile *f;

    (void)menu_data; (void)in; (void)user_data;

    f = menu_file_handle();
    if (!f) return 1;

    file_init(f);
    file_selector_filter = filter_disks;
    file_selector(f);
    if (file_name(f)[0] != '\0') {
        strncpy(s_menu_path, file_path(f), sizeof(s_menu_path) - 1);
        s_menu_path[sizeof(s_menu_path) - 1] = '\0';
        log_printf("menu: selected %s\r\n", s_menu_path);
        file_close(f);
    }
    return 1;      /* MENU_FLAG_MAYEXIT turns this into "close the menu too" */
}

static struct menu_entry s_settings_menu[] = {
    /* display fn, {txt or user_data}, action fn, flags — no action = plain line */
    { 0, { (const char *)"tonnerexl settings" }, 0, 0 },
    { menu_display_media, { 0 }, 0, 0 },
    { 0, { (const char *)"choose disk image" }, menu_action_selector,
      MENU_FLAG_FIRE | MENU_FLAG_SD | MENU_FLAG_MAYEXIT },
    { 0, { (const char *)"exit" }, 0, MENU_FLAG_EXIT | MENU_FLAG_FINAL },
};

static void menu_run(int request)
{
    int took_pause = !menu_status_core_paused();
    int rc;

    if (request == 1 && !sd_media_is_mounted()) {
        log_puts("menu: F11 ignored, no SD card mounted\r\n");
        return;
    }

    /* Pause 6502 (matching reference actions(): pause -> freeze -> display ->
     * menu -> restore -> unpause), release any held Atari keys, then snapshot
     * Atari RAM + custom-chip mirrors + PORTB before switching ANTIC to our
     * $0600 menu display list. */
    if (took_pause) {
        fpga_core_set_pause(1);
    }
    fpga_kbd_clear_all();
    fpga_kbd_flush();
    fpga_kbd_special(0, 0, 0);

    if (freeze_capture_default() != 0) {
        log_printf("menu: freeze capture failed (err=%d), ignoring F%d\r\n",
                   freeze_last_error(), request == 1 ? 11 : 12);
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
        /* Drive selection: the selector straight onto the screen, as F11 did. */
        struct SimpleFile *f = menu_file_handle();

        if (f) {
            file_init(f);
            file_selector_filter = filter_disks;
            file_selector(f);
            if (file_name(f)[0] != '\0') {
                strncpy(s_menu_path, file_path(f), sizeof(s_menu_path) - 1);
                s_menu_path[sizeof(s_menu_path) - 1] = '\0';
                log_printf("menu: D1 = %s\r\n", s_menu_path);
                file_close(f);
            }
        }
    } else {
        (void)display_menu("tonnerexl settings\r\n", s_settings_menu, 0, 0);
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
    if (took_pause) {
        fpga_core_set_pause(0);
    }
    log_printf("menu: F%d closed, restore %d err %d\r\n",
               request == 1 ? 11 : 12, rc, freeze_last_error());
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
    if (!armed) { armed = 1; log_printf("potirq: printer armed\r\n"); }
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
