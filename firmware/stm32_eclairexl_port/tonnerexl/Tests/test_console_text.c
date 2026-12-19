/*
 * test_console_text.c — the Phase 4 display path, on the fake backend.
 *
 * Proves the two things the first menu screen depends on: that ATASCII screen
 * codes land where ANTIC will read them (the fake's 64 KB Atari array stands in
 * for real screen memory), and that only changed rows reach the bus.
 */
#include "fpga_bus.h"
#include "console_text.h"
#include "menu_status.h"
#include "test_harness.h"

#include <string.h>

/* test-only hooks from the fake */
const uint8_t *fake_fpga_atari_ptr(void);
uint16_t fake_fpga_get_reg(enum fpga_reg_index idx);

#define SCR ((const uint8_t *)fake_fpga_atari_ptr() + CONSOLE_SCREEN_PHYS)

static void test_blank_paint(void)
{
    fpga_bus_init();
    console_init();
    unsigned before = console_rows_written();
    CHECK(console_flush() == 0);
    CHECK_EQ_U32(console_rows_written(), before + CONSOLE_ROWS);
    for (int i = 0; i < CONSOLE_COLS * CONSOLE_ROWS; i++)
        CHECK_EQ_U32(SCR[i], 0);
    /* Nothing changed: a second flush must not touch the bus at all. */
    before = console_rows_written();
    CHECK(console_flush() == 0);
    CHECK_EQ_U32(console_rows_written(), before);
}

static void test_atascii_mapping(void)
{
    console_init();
    console_flush();
    console_goto(0, 0);
    console_puts("AB09 :.");
    console_flush();
    CHECK_EQ_U32(SCR[0], 33);            /* 'A' -> alternate set */
    CHECK_EQ_U32(SCR[1], 34);            /* 'B' */
    CHECK_EQ_U32(SCR[2], 16);            /* '0' */
    CHECK_EQ_U32(SCR[3], 25);            /* '9' */
    CHECK_EQ_U32(SCR[4], 0);             /* space */
    CHECK_EQ_U32(SCR[5], 26);            /* ':' is the one punctuation that works */
    CHECK_EQ_U32(SCR[6], 14);            /* '.' -> 46-32: set-2 glyph, not blank */
    CHECK_EQ_U32(SCR[7], 0);             /* (string ends; slot left blank) */

    console_goto(10, 0);
    console_set_inverse(1);
    console_putc('A');
    console_set_inverse(0);
    console_flush();
    CHECK_EQ_U32(SCR[10], 33 | 0x80u);   /* inverse video is bit 7 */
}

static void test_one_row_per_flush(void)
{
    console_init();
    console_flush();
    unsigned before = console_rows_written();

    console_goto(0, 5);
    console_puts("HI");
    console_flush();
    CHECK_EQ_U32(console_rows_written(), before + 1);   /* only row 5 was dirty */
    CHECK_EQ_U32(SCR[5 * CONSOLE_COLS], 33 + 7);        /* 'H' */
}

static void test_line_truncates(void)
{
    console_init();
    console_flush();
    console_goto(CONSOLE_COLS - 2, 3);
    console_puts("ABCD");
    CHECK_EQ_U32(console_col(), CONSOLE_COLS);          /* one past the end */
    console_flush();
    CHECK_EQ_U32(SCR[3 * CONSOLE_COLS + CONSOLE_COLS - 2], 33);   /* 'A' */
    CHECK_EQ_U32(SCR[3 * CONSOLE_COLS + CONSOLE_COLS - 1], 34);   /* 'B' */
    CHECK_EQ_U32(SCR[4 * CONSOLE_COLS], 0);             /* nothing spilled */
    /* 'C' and 'D' were dropped, not written over the last column. */
    console_puts("EF");
    console_flush();
    CHECK_EQ_U32(SCR[3 * CONSOLE_COLS + CONSOLE_COLS - 1], 34);
}

static void test_move_screen(void)
{
    console_init();
    console_flush();
    unsigned before = console_rows_written();

    console_set_screen(0x0C00);
    CHECK_EQ_U32(console_screen(), 0x0C00);
    CHECK(console_flush() == 0);
    CHECK_EQ_U32(console_rows_written(), before + CONSOLE_ROWS);
    const uint8_t *atari = fake_fpga_atari_ptr();
    for (int i = 0; i < CONSOLE_COLS * CONSOLE_ROWS; i++)
        CHECK_EQ_U32(atari[0x0C00 + i], 0);

    console_goto(0, 0);
    console_putc('A');
    console_flush();
    CHECK_EQ_U32(atari[0x0C00], 33);
    console_set_screen(CONSOLE_SCREEN_PHYS);
}

static void test_menu_status_screen(void)
{
    fpga_bus_init();
    menu_status_enable(1);
    CHECK(!menu_status_drawn());

    menu_status_step();
    CHECK(menu_status_drawn());
    /* The menu owns the screen by stopping the 6502. */
    CHECK(fake_fpga_get_reg(REG_CONTROL) & (1u << CTRL_PAUSE_BIT));

    /* Title row, inverse video: " TonnereXL port diagnostic" */
    CHECK_EQ_U32(SCR[0], 0 | 0x80u);                    /* leading space */
    CHECK_EQ_U32(SCR[1], ('T' - 'A' + 33) | 0x80u);
    CHECK_EQ_U32(SCR[9], ('L' - 'A' + 33) | 0x80u);
    /* Row 1 starts "FPGA magic ..." in normal video. */
    CHECK_EQ_U32(SCR[CONSOLE_COLS], 'F' - 'A' + 33);

    /* A refresh is throttled: the next call must not repaint. */
    unsigned rows = console_rows_written();
    menu_status_step();
    CHECK_EQ_U32(console_rows_written(), rows);

    menu_status_enable(0);
    rows = console_rows_written();
    menu_status_step();
    CHECK_EQ_U32(console_rows_written(), rows);         /* disabled: no work */
}

static void test_setup_display(void)
{
    fpga_bus_init();
    console_set_screen(CONSOLE_SCREEN_PHYS);
    CHECK(console_setup_display() == 0);

    const uint8_t *atari = fake_fpga_atari_ptr();
    /* $0600 display list: 2x blank8, LMS Mode 7 -> $0C40, blank8, LMS Mode 2 -> $0C68 */
    CHECK_EQ_U32(atari[0x0600], 0x70);
    CHECK_EQ_U32(atari[0x0602], 0x47);
    CHECK_EQ_U32(atari[0x0603], 0x40);
    CHECK_EQ_U32(atari[0x0604], 0x0C);
    CHECK_EQ_U32(atari[0x0606], 0x42);
    CHECK_EQ_U32(atari[0x0607], 0x68);
    CHECK_EQ_U32(atari[0x0608], 0x0C);
    CHECK_EQ_U32(atari[0x061F], 0x41);   /* JVB $0600 */
    CHECK_EQ_U32(atari[0x0620], 0x00);
    CHECK_EQ_U32(atari[0x0621], 0x06);

    /* Custom chips + PORTB configured for OS font at $E000 and DL at $0600 */
    CHECK_EQ_U32(atari[0xD301], 0xFF);
    CHECK_EQ_U32(atari[0xD400], 0x22);   /* DMACTL */
    CHECK_EQ_U32(atari[0xD402], 0x00);   /* DLISTL */
    CHECK_EQ_U32(atari[0xD403], 0x06);   /* DLISTH */
    CHECK_EQ_U32(atari[0xD409], 0xE0);   /* CHBASE */
}

void run_console_text_tests(void)
{
    test_blank_paint();
    test_atascii_mapping();
    test_one_row_per_flush();
    test_line_truncates();
    test_move_screen();
    test_setup_display();
    test_menu_status_screen();
}
