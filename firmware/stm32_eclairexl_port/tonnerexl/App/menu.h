/*
 * menu.h — the reference menu engine (firmware_eclairexl/menu.c), ported.
 *
 * Same model as the original, on purpose: a table of entries, each of which is
 * either fixed text or a display callback, and optionally an action callback
 * driven by left/right/fire/keypress. Only entries with an action (or the EXIT
 * flag) take part in navigation, so titles and status lines sit between items
 * without consuming a cursor row. display_menu() returns 1 if an action asked to
 * exit with MENU_FLAG_MAYEXIT, 0 if the user escaped out.
 *
 * What changed in the port is only the plumbing underneath it:
 *   printf()/debug_pos/debug_adjust -> console_puts()/console_goto()/
 *       console_set_inverse() (same 40-column ATASCII screen, same inverse row)
 *   joystick_wait(WAIT_QUIET/EITHER) -> menu_input_quiet()/menu_input_wait()
 *   sd_present -> sd_media_is_mounted()
 *   wait_us(100000) -> the 100 ms timeout inside menu_input_wait()
 *   actions() -> nothing; the F11/F12 hotkey path lives in app_service_steps.c
 */
#ifndef TONNEREXL_MENU_H
#define TONNEREXL_MENU_H

#include "menu_input.h"

typedef void (*menu_display)(void *menu_data, void *user_data);
typedef int (*menu_action)(void *menu_data, struct menu_input *in, void *user_data);
typedef void (*menu_press)(void *menu_data, unsigned char key_ascii);

struct menu_entry {
    menu_display display_function;
    union {
        const char *txt;
        void *user_data;
        int val;
    };
    menu_action action_function;
    unsigned char flags;
};

#define MENU_FLAG_EXIT     1
#define MENU_FLAG_LEFT     2
#define MENU_FLAG_RIGHT    4
#define MENU_FLAG_MOVE     (MENU_FLAG_LEFT | MENU_FLAG_RIGHT)
#define MENU_FLAG_FIRE     8
#define MENU_FLAG_FINAL    16
#define MENU_FLAG_MAYEXIT  32
#define MENU_FLAG_SD       64    /* greyed out with "(No SD)" when no card */
#define MENU_FLAG_KEYPRESS 128

/* Draw the table and run it until escape or a MAYEXIT action. menu_data is
 * handed to every callback; entries must end with MENU_FLAG_FINAL. */
int display_menu(const char *title, struct menu_entry *entries,
                 menu_press hotkeys, void *menu_data);

#endif /* TONNEREXL_MENU_H */
