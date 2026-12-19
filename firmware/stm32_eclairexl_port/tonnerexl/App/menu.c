/*
 * menu.c — reference firmware_eclairexl/menu.c, ported to console_text +
 * menu_input. The control flow, the row counting, the flag semantics and the
 * redraw-per-iteration are the original's; see menu.h for what was swapped out
 * underneath.
 *
 * One deliberate difference: the original blocked in joystick_wait() forever.
 * menu_input_wait() returns after 100 ms with an empty event, which both keeps
 * the redraw cadence and gives the caller a chance to bail out (menu_abort())
 * when the media disappears underneath the menu.
 */
#include "menu.h"

#include "console_text.h"
#include "sd_media.h"

#include <string.h>

/* The original addressed the screen with a byte offset (debug_pos, 40 bytes a
 * line) and an inverse flag (debug_adjust, 128); the row math below is that
 * offset divided by the line width. */
static void menu_text(const char *s)
{
    console_puts(s);
}

int display_menu(const char *title, struct menu_entry *entries,
                 menu_press hotkeys, void *menu_data)
{
    struct menu_input in;
    int row = 0;
    int res = 0;
    int done = 0;

    menu_input_quiet();

    while (!done) {
        struct menu_entry *entry;
        int entry_row;
        int has_action;
        int pos;

        /* ---- render ---- */
        console_clear();
        console_goto(0, 0);
        console_set_inverse(0);
        menu_text(title);

        entry = entries;
        pos = 2 * CONSOLE_COLS;          /* original: debug_pos = 80 */
        entry_row = 0;
        for (;;) {
            has_action = entry->action_function || (entry->flags & MENU_FLAG_EXIT);
            console_set_inverse(has_action && row == entry_row);
            console_goto(0, pos / CONSOLE_COLS);
            if (entry->display_function) {
                entry->display_function(menu_data, entry->user_data);
            } else if (entry->txt) {
                menu_text(entry->txt);
            }
            if ((entry->flags & MENU_FLAG_SD) && !sd_media_is_mounted()) {
                menu_text("(No SD)");
            }
            pos += CONSOLE_COLS;

            if (has_action) entry_row++;
            if (entry->flags & MENU_FLAG_FINAL) break;
            entry++;
        }
        console_set_inverse(0);
        console_flush();

        /* ---- input (100 ms pause, then one settled event) ---- */
        menu_input_wait(&in);
        if (in.escape) break;
        if (in.key > 0 && hotkeys) {
            hotkeys(menu_data, (unsigned char)in.key);
        }

        row += in.y;
        if (row < 0) row = 0;
        if (row >= entry_row) row = entry_row - 1;

        /* ---- act on whichever row is selected ---- */
        entry = entries;
        entry_row = 0;
        for (;;) {
            has_action = entry->action_function || (entry->flags & MENU_FLAG_EXIT);
            if (has_action) {
                if (entry_row == row) {
                    if (in.fire && (entry->flags & MENU_FLAG_EXIT)) {
                        done = 1;
                    }
                    if (entry->action_function) {
                        int blocked_by_media =
                            (entry->flags & MENU_FLAG_SD) && !sd_media_is_mounted();
                        int triggered =
                            (entry->flags & MENU_FLAG_LEFT && in.x < 0) ||
                            (entry->flags & MENU_FLAG_RIGHT && in.x > 0) ||
                            (entry->flags & MENU_FLAG_FIRE && in.fire) ||
                            (entry->flags & MENU_FLAG_KEYPRESS && in.key != 0);
                        if (!blocked_by_media && triggered) {
                            if (entry->action_function(menu_data, &in, entry->user_data)) {
                                if (entry->flags & MENU_FLAG_MAYEXIT) {
                                    res = 1;
                                    done = 1;
                                }
                            }
                        }
                    }
                    break;
                }
                entry_row++;
            }
            if (entry->flags & MENU_FLAG_FINAL) break;
            entry++;
        }
    }

    return res;
}
