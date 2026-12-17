/*
 * console_text.h — 40x24 ATASCII text console drawn into the Atari's own
 * screen memory (portable).
 *
 * There is no OSD in the FPGA: the menu is drawn the way EclaireXL drew it, by
 * writing ATASCII screen codes into Atari RAM and letting ANTIC render them.
 * Writes go through the fixed 64 KB Atari window (fpga_atari_write), so this
 * file is identical on target and on the host build, where the fake backend
 * keeps the same 64 KB array for unit tests to read back.
 *
 * A shadow buffer holds the screen; only rows that actually changed are pushed
 * by console_flush(). That keeps a full redraw to 24 window writes instead of
 * one per character, and it means an idle menu touches the bus not at all.
 *
 * Character mapping is the reference toatarichar(), reproduced verbatim because
 * it is what has been proven on this FPGA family. Its limits are real and worth
 * knowing before writing a string:
 *
 *   'A'..'Z' -> 33..58    alternate (uppercase) character set
 *   'a'..'z' -> 97..122   primary set, same values as ASCII
 *   '0'..'9' -> 16..25
 *   ' '..'/' -> 0..15     space is blank; '.' ',' '-' '/' become set-2 glyphs
 *   ':'      -> 26
 *   other    -> 0 (blank): ';' '<' '=' '>' '?' '@' '[' '\' ']' '^' '_' '`'
 *                          '{' '|' '}' '~' and anything with bit 7 set
 *
 * Menu text is written to avoid those; console_printf() with %04X is safe
 * because hex digits are letters and digits.
 */
#ifndef CONSOLE_TEXT_H
#define CONSOLE_TEXT_H

#include <stdint.h>

#define CONSOLE_COLS 40
#define CONSOLE_ROWS 24

/* Atari physical address of the top-left character. The reference used 3136
 * (0x0C40) with the 6502 paused; the XL/XE OS text screen starts at 0x0C00, so
 * this leaves the first 1.6 lines to the OS. Override per build if the boot
 * state on this board puts the display list somewhere else, or move it at
 * runtime with console_set_screen() — both are visible in the log. */
#ifndef CONSOLE_SCREEN_PHYS
#define CONSOLE_SCREEN_PHYS 0x0C40u
#endif

/* Install the EclaireXL 24-row ANTIC display list at $0600, switch PORTB to
 * 0xFF (OS ROM font at $E000), clear GTIA/POKEY/ANTIC, and program DLIST,
 * CHBASE, DMACTL and menu colors so ANTIC renders console_screen(). Call after
 * freeze_capture_default() and before drawing a menu. Returns 0 on success. */
int console_setup_display(void);

void console_init(void);                  /* blank the screen, home the cursor */
void console_clear(void);                 /* blank, keep cursor where it is    */

void console_goto(int col, int row);   /* text past column 39 is dropped */
void console_home(void);
int  console_col(void);                /* CONSOLE_COLS once a line is full */
int  console_row(void);

void console_set_inverse(int inverse);    /* ATASCII bit 7 = inverse video */
int  console_inverse(void);

void console_putc(char c);
void console_puts(const char *s);
void console_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Push the dirty rows to Atari memory. Returns 0 (FPGA_OK) on success; a row
 * that failed stays dirty and is retried by the next flush. */
int console_flush(void);

/* The byte the console page expects for an ASCII character (the Atari's internal
 * font order: 'A'=33, '0'=16, lowercase passes through, unmapped punctuation is
 * blank). Exposed so a host test or the Linux REPL can compare what was written
 * without duplicating the table. */
uint8_t console_font_code(char c);

/* Read the shadow copy back: 0 = ok, -1 = out of range. `ch` and/or `attr` may
 * be NULL. This is the screen as the menu last drew it (before or after a flush,
 * either way), which is what a host test or the Linux REPL needs in order to
 * assert anything about a menu screen. */
int console_read_cell(unsigned col, unsigned row, uint8_t *ch, uint8_t *attr);

unsigned console_rows_written(void);      /* rows pushed since boot          */
uint32_t console_screen(void);            /* current top-left Atari address  */
void console_set_screen(uint32_t atari_phys); /* move it and mark all dirty  */

#endif /* CONSOLE_TEXT_H */
