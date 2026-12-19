/*
 * menu_status.c — live diagnostic page on the Atari display. See menu_status.h.
 *
 * Text avoids the punctuation this ATASCII mapping drops (see console_text.h),
 * which is why the fields below are separated with spaces rather than commas.
 */
#include "menu_status.h"
#include "console_text.h"
#include "fpga_bus.h"
#include "sd_media.h"
#include "simplefile_filex.h"
#include "logger.h"

#include <stdarg.h>
#include <stdio.h>

/* Menu thread calls this every 2 ticks; 25 steps is about half a second, which
 * is responsive enough for counters and light enough to leave running. */
#ifndef MENU_STATUS_REFRESH_STEPS
#define MENU_STATUS_REFRESH_STEPS 25
#endif

/* The menu owns the screen by stopping the 6502, exactly as the reference did
 * (set_pause_6502 before drawing). Turn this off to watch the Atari keep
 * running under the diagnostic — the OS will fight for the same screen memory
 * and the result is a good test of whether the screen address is right. */
#ifndef MENU_STATUS_PAUSE_CORE
#define MENU_STATUS_PAUSE_CORE 1
#endif

static int      s_enabled = 0;
static int      s_drawn;
static int      s_paused;
static unsigned s_steps;
static unsigned s_refresh;
static int      s_frozen;
static int      s_freeze_rc = 0x7F00;   /* "none yet", shown as ---- */

static void draw_row(int row, const char *fmt, ...)
{
    va_list ap;
    char buf[96];

    console_goto(0, row);
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    for (int i = 0; i < n; i++) console_putc(buf[i]);
}

static void draw(void)
{
    console_home();
    console_set_inverse(1);
    console_printf(" TonnereXL port diagnostic        ");
    console_set_inverse(0);

    draw_row(1, "FPGA magic 0x%04X  ver 0x%04X",
             fpga_iface_magic(), fpga_iface_version());
    draw_row(2, "screen 0x%04X  rows %u",
             (unsigned)console_screen(), console_rows_written());
    draw_row(3, "irq en 0x%04X  pend 0x%04X",
             fpga_irq_enabled(), fpga_irq_pending());
    draw_row(4, "console 0x%02X  core %s",
             fpga_console_phys_read(), s_paused ? "paused" : "running");
    draw_row(5, "sd %s  gen %u",
             sd_media_state_name(sd_media_state()), simplefile_generation());
    draw_row(6, "mounts %u  fails %u  ro %d",
             sd_media_mount_count(), sd_media_fail_count(), sd_media_read_only());
    draw_row(7, "sd err %s", sd_media_last_error());
    draw_row(8, "steps %u  freeze %s %04X",
             s_steps, s_frozen ? "held" : "none", (unsigned)s_freeze_rc);
    draw_row(9, "dbg 0x%04X 0x%04X 0x%04X 0x%04X",
             fpga_reg_read(REG_DEBUG0), fpga_reg_read(REG_DEBUG1),
             fpga_reg_read(REG_DEBUG2), fpga_reg_read(REG_DEBUG3));
}

void menu_status_enable(int enable)
{
    s_enabled = enable ? 1 : 0;
    if (!s_enabled) {
        /* Turning the page off must give the machine back: the pause is the
         * page's own, so leaving it set would strand a stopped 6502 with nothing
         * on screen. Clearing s_drawn makes a later re-enable repaint from
         * scratch instead of resuming a half-drawn frame. */
        if (s_paused) { fpga_core_set_pause(0); s_paused = 0; }
        s_drawn = 0;
        s_refresh = 0;
    }
    log_printf("menu: diagnostic screen %s\r\n", s_enabled ? "on" : "off");
}

int menu_status_enabled(void) { return s_enabled; }
int menu_status_drawn(void)   { return s_drawn; }
int menu_status_core_paused(void) { return s_paused; }

void menu_status_note_freeze(int frozen, int rc)
{
    s_frozen = frozen ? 1 : 0;
    /* Keep the fpga_status_t value visible; a file error is -1. */
    s_freeze_rc = rc;
    /* Force the next step to repaint rather than waiting out the refresh
     * window: the button press should be on screen immediately. */
    if (s_enabled) s_refresh = MENU_STATUS_REFRESH_STEPS;
}

void menu_status_step(void)
{
    if (!s_enabled) return;

    int first = !s_drawn;
    if (first) {
        s_drawn = 1;
        s_refresh = 0;
#if MENU_STATUS_PAUSE_CORE
        fpga_core_set_pause(1);
        s_paused = 1;
#endif
        console_setup_display();
        console_init();
        log_printf("menu: diagnostic screen at Atari 0x%04X, core %s\r\n",
                   (unsigned)console_screen(), s_paused ? "paused" : "running");
    } else {
        if (++s_refresh < MENU_STATUS_REFRESH_STEPS) return;
        s_refresh = 0;
        s_steps++;
    }

    /* The leading flush is free when the previous frame left nothing dirty; it
     * makes the rows_written field reflect everything pushed so far. */
    console_flush();
    draw();
    if (console_flush() != 0 && first) log_puts("menu: screen write failed\r\n");
}
