/*
 * menu_input.h — the menu's idea of "the user asked for something" (portable).
 *
 * The reference menus read the Atari joystick ports through
 * joystick_wait(&joy, WAIT_QUIET / WAIT_EITHER). This port keeps the same shape
 * — one settled event per call, with x/y/fire/escape plus a typed key — but the
 * events come from the USB input path, because that is what is attached to this
 * board. Keeping it as a small queue means the menu and the file selector are
 * identical on target and host, and a test can post a scripted key sequence.
 *
 * Encoding follows the reference exactly where it matters:
 *   y = -1 up, +1 down;  x = -1 left, +1 right (the selector pages by x*10)
 *   fire = select, escape = leave
 *   key  = ASCII of a typed character, -1 for backspace (the selector uses that
 *          to delete one character of its filter), 0 for "no key"
 */
#ifndef TONNEREXL_MENU_INPUT_H
#define TONNEREXL_MENU_INPUT_H

struct menu_input {
    int x;
    int y;
    int fire;
    int escape;
    int key;      /* ASCII, -1 = backspace, 0 = none */
};

/* Create the event queue. Called once from thread creation; safe before the
 * scheduler starts. */
void menu_input_init(void);

/* Producer side: the USB keyboard seam (and tests) post one settled event.
 * Drops silently when the queue is full — a menu is interactive, and a stale
 * keypress is worse than a missing one. */
void menu_input_post(const struct menu_input *ev);

/* Consumer side: block until an event arrives. Returns with the event cleared
 * only if it timed out (menu_idle_ms, default 100 ms, matching the reference's
 * 100 ms redraw pause) so a menu still repaints with no input at all. */
void menu_input_wait(struct menu_input *ev);

/* Discard anything already queued: the reference's joystick_wait(WAIT_QUIET)
 * before it starts watching. */
void menu_input_quiet(void);

/* How many events are waiting (tests + diagnostics). */
int menu_input_pending(void);

#endif /* TONNEREXL_MENU_INPUT_H */
