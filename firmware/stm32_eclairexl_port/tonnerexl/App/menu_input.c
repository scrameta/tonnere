/*
 * menu_input.c — ThreadX queue behind menu_input.h.
 *
 * Two ULONGs per event, packed by hand rather than by casting a struct: a queue
 * hands over ULONG words, and this keeps the layout explicit on both the ARM
 * toolchain and the host build.
 */
#include "menu_input.h"

#include "tx_api.h"

/* The reference paused 100 ms per redraw. The project runs ThreadX at 100 Hz,
 * so 10 ticks is that pause; waiting the same amount means a menu with no input
 * still refreshes on the cadence it always had. */
#ifndef MENU_INPUT_IDLE_TICKS
#define MENU_INPUT_IDLE_TICKS 10u
#endif

#define MENU_INPUT_QUEUE_DEPTH 16u

static TX_QUEUE s_queue;
static ULONG s_store[MENU_INPUT_QUEUE_DEPTH * 2u];
static int s_created;
static volatile int s_pending;

void menu_input_init(void)
{
    if (s_created) return;
    if (tx_queue_create(&s_queue, "menu_in", 2u, s_store, sizeof(s_store)) == TX_SUCCESS) {
        s_created = 1;
    }
}

static ULONG to_word(int v)
{
    long s = v;
    return (ULONG)s;
}

static int from_word(ULONG u)
{
    long s = (long)u;
    return (int)s;
}

void menu_input_post(const struct menu_input *ev)
{
    ULONG w[2];

    if (!s_created) return;

    w[0] = to_word(ev->key);
    /* int8 fields keep the sign: x/y are -1/0/+1, fire/escape are 0/1. */
    w[1] = ((ULONG)(unsigned char)(signed char)ev->x & 0xffu)
         | (((ULONG)(unsigned char)(signed char)ev->y & 0xffu) << 8)
         | ((ULONG)(ev->fire ? 1u : 0u) << 16)
         | ((ULONG)(ev->escape ? 1u : 0u) << 17);

    if (tx_queue_send(&s_queue, w, TX_NO_WAIT) == TX_SUCCESS) {
        s_pending++;
    }
    /* A full queue is dropped on purpose: a menu is interactive, and replaying
     * a stale keypress after the user has moved on is worse than losing one. */
}

void menu_input_wait(struct menu_input *ev)
{
    ULONG w[2];

    ev->x = ev->y = ev->fire = ev->escape = ev->key = 0;
    if (!s_created) return;

    if (tx_queue_receive(&s_queue, w, MENU_INPUT_IDLE_TICKS) != TX_SUCCESS) {
        return;
    }
    if (s_pending > 0) s_pending--;
    ev->key = from_word(w[0]);
    ev->x = (int)(signed char)(unsigned char)(w[1] & 0xffu);
    ev->y = (int)(signed char)(unsigned char)((w[1] >> 8) & 0xffu);
    ev->fire = (int)((w[1] >> 16) & 1u);
    ev->escape = (int)((w[1] >> 17) & 1u);
}

void menu_input_quiet(void)
{
    ULONG w[2];
    if (!s_created) return;
    while (tx_queue_receive(&s_queue, w, TX_NO_WAIT) == TX_SUCCESS) { }
    s_pending = 0;
}

int menu_input_pending(void)
{
    return s_pending;
}
