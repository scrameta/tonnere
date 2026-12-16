/*
 * menu_status.h — first Phase 4 screen: a live diagnostic page drawn on the
 * Atari's own display (portable).
 *
 * This is the display path made visible before any menu is ported: it proves
 * that the port can pause the core, write ATASCII into Atari memory, and have
 * ANTIC render it — the assumption every later menu screen rests on. It also
 * doubles as the field instrument for the port (FPGA identity, bus fault, IRQ
 * state, SD lifecycle state and counters), which is what the serial log is
 * today when the board has no serial cable attached.
 *
 * menu_status_step() is called from menu_service_step() on the menu thread, so
 * it runs on target and on the host build alike (the fake backend keeps a 64 KB
 * Atari array the tests read back).
 */
#ifndef MENU_STATUS_H
#define MENU_STATUS_H

/* On by default: a board that boots to a black screen tells us nothing. */
void menu_status_enable(int enable);
int  menu_status_enabled(void);

/* One iteration: paints the screen on the first call, then refreshes the
 * fields every MENU_STATUS_REFRESH_STEPS calls. Cheap when disabled. */
void menu_status_step(void);

int menu_status_drawn(void);            /* 1 once the first frame is on screen */

/* 1 while the page holds the 6502 stopped. The freeze service requires a
 * stopped core, so the Freezer button asks this before touching memory. */
int menu_status_core_paused(void);

/* Report the last Freezer action on the page: frozen = 1 snapshot held,
 * rc 0 = ok (negative = failed, and frozen then reflects reality). */
void menu_status_note_freeze(int frozen, int rc);

#endif /* MENU_STATUS_H */
