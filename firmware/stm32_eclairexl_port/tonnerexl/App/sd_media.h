/*
 * sd_media.h — SD media lifecycle service (portable product logic).
 *
 * One owner for the whole removable-volume lifecycle: presence debounce, init,
 * format-if-needed, mount, bind to SimpleFile, detect removal, unmount, tear
 * down. Product code (menu file selector, SIO drive emulation) only ever sees
 * the SimpleFile API plus sd_media_is_mounted(); it never touches a card-detect
 * pin, an FX_MEDIA, or a driver.
 *
 * The hardware is a data-only adapter (sd_media_hw_t). The board build supplies
 * Platform/sd_media_hw_stm32.c (SDIO + PC13 + PD3); the Linux build supplies
 * Platform/sd_media_hw_host.c (disk-image or blank RAM card, presence and
 * write-protect faked). Same state machine runs in both, so the menu's file
 * browsing is exercised on Linux exactly as it runs on the board.
 *
 * Safety rule this service exists to enforce (port plan section 5):
 *   suspend-and-drain before teardown. simplefile_media_suspend() returns only
 *   when no FileX call is in flight, so aborting the media and releasing SDIO
 *   can never pull the ground from under a reader. The barrier is engaged in
 *   every state except MOUNTED — "suspended" and "not mounted" are the same
 *   condition here by design.
 *
 * Call sd_media_poll() from exactly one thread (the sdlife service thread).
 */
#ifndef SD_MEDIA_H
#define SD_MEDIA_H

#include "fx_api.h"
#include "tx_api.h"

#ifdef __cplusplus
extern "C" {
#endif

struct sd_media_hw;

/*
 * Hardware adapter. All function pointers must be safe to call from the
 * polling thread and must not block for long (bounded timeouts only).
 */
typedef struct sd_media_hw {
    const char *name;         /* log label, e.g. "sdio" / "host-image" */

    FX_MEDIA *media;          /* adapter-owned FileX media control block */
    void     *media_mem;      /* FileX working cache (>= 8 sectors)      */
    unsigned long media_mem_size;

    int  (*card_present)(void);        /* 1 = card seated                 */
    int  (*write_protected)(void);     /* NULL = never write-protected    */
    int  (*hw_init)(void);             /* 0 = OK; clock/bus/driver up     */
    void (*hw_deinit)(void);           /* release clock/bus/driver        */
    int  (*media_open)(void);          /* 0 = OK; fx_media_open succeeded */
    void (*media_abort)(void);         /* fx_media_abort + driver cleanup */
} sd_media_hw_t;

typedef enum {
    SD_MEDIA_ABSENT = 0,    /* no card (or not yet attached)        */
    SD_MEDIA_DEBOUNCING,    /* presence changed, confirming         */
    SD_MEDIA_INITIALISING,  /* hw_init + media_open in progress     */
    SD_MEDIA_MOUNTED,       /* bound to SimpleFile, ops allowed     */
    SD_MEDIA_REMOVING,      /* suspended, draining, tearing down    */
    SD_MEDIA_ERROR          /* init/mount failed; waits for removal */
} sd_media_state_t;

/*
 * Attach the adapter and start in ABSENT (barrier engaged, no volume).
 * dir_arena is the SimpleDir scratch arena used on every mount; it must outlive
 * the service. events may be NULL; when non-NULL the service sets
 * EVT_SD_INSERTED on reaching MOUNTED and EVT_SD_REMOVED on leaving it.
 * Safe to call before the scheduler is running.
 */
void sd_media_attach(const struct sd_media_hw *hw, void *dir_arena,
                     int dir_arena_bytes, TX_EVENT_FLAGS_GROUP *events);

/* Detach: tears the volume down if mounted and forgets the adapter. Only for
 * shutdown/tests — nothing on the board calls it. */
void sd_media_detach(void);

/* Poll period for the owning thread, in ThreadX ticks. The project runs ThreadX
 * at 100 Hz (10 ms/tick), so 5 = 50 ms and the debounce window is
 * SD_MEDIA_DEBOUNCE_POLLS x 50 ms ~ 150 ms. */
#ifndef SD_MEDIA_POLL_TICKS
#define SD_MEDIA_POLL_TICKS 5
#endif

/* Consecutive equal card-detect reads required before a transition acts. In
 * the header so the tests can run the state machine to a settled state without
 * hard-coding the window. */
#ifndef SD_MEDIA_DEBOUNCE_POLLS
#define SD_MEDIA_DEBOUNCE_POLLS 3      /* 3 x 50 ms poll = ~150 ms settle */
#endif

/* One bounded step of the state machine. Called from the sdlife thread at the
 * poll period; never blocks on anything except the SimpleFile mutex. */
void sd_media_poll(void);

/* ---- observation ---- */
sd_media_state_t sd_media_state(void);
const char *sd_media_state_name(sd_media_state_t s);  /* "MOUNTED" etc.      */
int      sd_media_is_mounted(void);       /* 1 = MOUNTED and ops permitted */
int      sd_media_read_only(void);        /* mounted with writes refused   */
unsigned sd_media_mount_count(void);      /* successful mounts since boot  */
unsigned sd_media_fail_count(void);       /* failed mount attempts         */
const char *sd_media_last_error(void);    /* static string, "" if none     */
FX_MEDIA *sd_media_media(void);           /* valid only while mounted      */

/* Push FileX's dirty cache to the card. Removal is an abort (a yank) and drops
 * that cache, so write something that must survive a pull -> flush it. */
int sd_media_flush(void);
unsigned sd_media_init_calls(void);       /* card init attempts             */
unsigned sd_media_abort_calls(void);      /* media teardowns performed      */
unsigned sd_media_deinit_calls(void);     /* hardware deinits performed     */
int      sd_media_hw_stable(void);        /* 1 = parked, not mid-transition  */
const struct sd_media_hw *sd_media_hw(void);

/* Diagnostic logging on/off (default on). */
void sd_media_set_log(int enable);

#ifdef __cplusplus
}
#endif
#endif /* SD_MEDIA_H */
