/*
 * console_text.c — ATASCII text console over the FPGA Atari memory window.
 * See console_text.h.
 */
#include "console_text.h"
#include "fpga_bus.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static uint8_t  s_scr[CONSOLE_ROWS * CONSOLE_COLS];
static uint32_t s_dirty;              /* one bit per row needing a flush */
static int      s_col;
static int      s_row;
static int      s_inverse;
static unsigned s_rows_written;
static uint32_t s_screen = CONSOLE_SCREEN_PHYS;

/*
 * ASCII -> ATASCII screen code. Verbatim from the EclaireXL firmware
 * (atari_xl_fpga/atari_800xl/firmware_eclairexl/main.h:203), which is the
 * mapping this FPGA's text mode has always been driven with:
 *
 *   'A'..'Z' -> 33..58   (alternate/uppercase character set)
 *   'a'..'z' -> 97..122  (primary set, same values as ASCII)
 *   '0'..'9' -> 16..25
 *   ' '..'/' -> 0..15    (space is 0, i.e. blank)
 *   ':'      -> 26
 *   anything else -> 0   (blank: '.', '-', '(' etc. do not render)
 */
static uint8_t atascii_of(unsigned char c)
{
    int val = c;

    if (val >= 128) {
        val -= 128;                   /* inverse is bit 7, handled by caller */
    }
    if (val >= 'A' && val <= 'Z') {
        val = val - 'A' + 33;
    } else if (val >= 'a' && val <= 'z') {
        val = val - 'a' + 33 + 64;
    } else if (val >= '0' && val <= '9') {
        val = val - '0' + 16;
    } else if (val >= 32 && val <= 47) {
        val = val - 32;
    } else if (val == ':') {
        val = 26;
    } else {
        val = 0;
    }
    return (uint8_t)val;
}

uint8_t console_font_code(char c)
{
    return atascii_of((unsigned char)c);
}

static void mark_dirty(int row)
{
    s_dirty |= 1u << (unsigned)row;
}

/* Atari hardware register addresses (reference regs.h / a800/freeze.c). */
#define ATARI_DL_ADDR   0x0600u
#define ATARI_GTIA      0xD000u
#define ATARI_COLPF0    0xD016u
#define ATARI_COLPF1    0xD017u
#define ATARI_COLPF2    0xD018u
#define ATARI_COLPF3    0xD019u
#define ATARI_COLBK     0xD01Au
#define ATARI_PRIOR     0xD01Bu
#define ATARI_POKEY     0xD200u
#define ATARI_SKCTL     0xD20Fu
#define ATARI_PORTB     0xD301u
#define ATARI_ANTIC     0xD400u
#define ATARI_DMACTL    0xD400u
#define ATARI_CHACTL    0xD401u
#define ATARI_DLISTL    0xD402u
#define ATARI_DLISTH    0xD403u
#define ATARI_CHBASE    0xD409u

int console_setup_display(void)
{
    /* EclaireXL menu display list (a800/freeze.c):
     *   row 0      : ANTIC Mode 7 (20-char double-height title) at s_screen
     *   rows 1..23 : 23 lines of ANTIC Mode 2 (40-char text) at s_screen + 40 */
    uint32_t row0 = s_screen;
    uint32_t row1 = s_screen + CONSOLE_COLS;
    uint8_t dl[34] = {
        0x70, 0x70,
        0x47, (uint8_t)(row0 & 0xFFu), (uint8_t)((row0 >> 8) & 0xFFu),
        0x70,
        0x42, (uint8_t)(row1 & 0xFFu), (uint8_t)((row1 >> 8) & 0xFFu),
        0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02, 0x02, 0x02, 0x02,
        0x02, 0x02,
        0x41, (uint8_t)(ATARI_DL_ADDR & 0xFFu), (uint8_t)((ATARI_DL_ADDR >> 8) & 0xFFu)
    };

    /* Put custom chips in a clean, silent state and map OS ROM ($E000 font). */
    if (fpga_atari_fill8(ATARI_GTIA,  0x00u, 0x20u) != FPGA_OK) return -1;
    if (fpga_atari_fill8(ATARI_POKEY, 0x00u, 0x20u) != FPGA_OK) return -1;
    if (fpga_atari_fill8(ATARI_ANTIC, 0x00u, 0x10u) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_PORTB, 0xFFu) != FPGA_OK) return -1;

    /* Write the display list at $0600 and point ANTIC/GTIA at it. */
    if (fpga_atari_write(ATARI_DL_ADDR, dl, sizeof dl) != FPGA_OK) return -1;

    if (fpga_atari_write8(ATARI_DLISTH, (uint8_t)((ATARI_DL_ADDR >> 8) & 0xFFu)) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_DLISTL, (uint8_t)(ATARI_DL_ADDR & 0xFFu)) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_COLBK,  0x00u) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_COLPF0, 0x2Fu) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_COLPF1, 0x3Fu) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_COLPF2, 0x00u) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_COLPF3, 0x1Fu) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_PRIOR,  0x00u) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_CHBASE, 0xE0u) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_DMACTL, 0x22u) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_SKCTL,  0x03u) != FPGA_OK) return -1;
    if (fpga_atari_write8(ATARI_CHACTL, 0x02u) != FPGA_OK) return -1;

    return 0;
}

void console_init(void)
{
    memset(s_scr, 0, sizeof s_scr);
    s_dirty = 0;
    s_col = 0;
    s_row = 0;
    s_inverse = 0;
    s_rows_written = 0;
    s_dirty = (1u << CONSOLE_ROWS) - 1u;  /* first flush paints the blank screen */
}

void console_clear(void)
{
    memset(s_scr, 0, sizeof s_scr);
    s_dirty = (1u << CONSOLE_ROWS) - 1u;
}

void console_goto(int col, int row)
{
    if (col < 0) col = 0;
    if (col >= CONSOLE_COLS) col = CONSOLE_COLS - 1;
    if (row < 0) row = 0;
    if (row >= CONSOLE_ROWS) row = CONSOLE_ROWS - 1;
    s_col = col;
    s_row = row;
}

void console_home(void) { console_goto(0, 0); }

int console_col(void) { return s_col; }
int console_row(void) { return s_row; }

void console_set_inverse(int inverse) { s_inverse = inverse ? 1 : 0; }
int  console_inverse(void)            { return s_inverse; }

void console_putc(char c)
{
    unsigned char ch = (unsigned char)c;

    if (ch == '\n') {
        s_col = 0;
        if (s_row < CONSOLE_ROWS - 1) s_row++;
        return;
    }
    if (ch == '\r') {
        s_col = 0;
        return;
    }

    uint8_t v = atascii_of(ch);
    if (s_inverse) v |= 0x80u;

    if (s_col >= CONSOLE_COLS) return;      /* line full: drop the rest */
    int idx = (s_row * CONSOLE_COLS) + s_col;
    if (s_scr[idx] != v) {
        s_scr[idx] = v;
        mark_dirty(s_row);
    }
    /* Text longer than a line is truncated rather than wrapped: a menu line is
     * a fixed slot, and scrolling would push the title off the screen. The
     * cursor ends one past the last column so callers can see the line is full. */
    s_col++;
}

void console_puts(const char *s)
{
    if (!s) return;
    while (*s) console_putc(*s++);
}

void console_printf(const char *fmt, ...)
{
    char buf[128];
    va_list ap;

    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    for (int i = 0; i < n; i++) console_putc(buf[i]);
}

int console_flush(void)
{
    if (!s_dirty) return 0;

    for (int r = 0; r < CONSOLE_ROWS; r++) {
        uint32_t bit = 1u << (unsigned)r;
        if (!(s_dirty & bit)) continue;
        if (fpga_atari_write(s_screen + (uint32_t)(r * CONSOLE_COLS),
                             &s_scr[r * CONSOLE_COLS], CONSOLE_COLS) != FPGA_OK) {
            return -1;      /* this row stays dirty and is retried next flush */
        }
        s_dirty &= ~bit;
        s_rows_written++;
    }
    return 0;
}

unsigned console_rows_written(void) { return s_rows_written; }

int console_read_cell(unsigned col, unsigned row, uint8_t *ch, uint8_t *attr)
{
    if (col >= CONSOLE_COLS || row >= CONSOLE_ROWS) return -1;
    if (ch) *ch = s_scr[row * CONSOLE_COLS + col];
    if (attr) *attr = 0;   /* attributes live in the mirror page, not the shadow */
    return 0;
}
uint32_t console_screen(void)       { return s_screen; }

void console_set_screen(uint32_t atari_phys)
{
    s_screen = atari_phys;
    s_dirty = (1u << CONSOLE_ROWS) - 1u;   /* the new screen starts blank */
}
