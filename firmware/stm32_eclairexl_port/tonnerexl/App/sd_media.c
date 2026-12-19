/*
 * sd_media.c — SD media lifecycle state machine (portable).
 *
 * One thread calls sd_media_poll(); everything else observes state. The point of
 * the whole file is the teardown order:
 *
 *   simplefile_media_suspend()   -> drain: no FileX call in flight once it returns
 *   simplefile_unbind_media()    -> stale handles now fail on generation
 *   hw->media_abort()            -> FileX releases the media
 *   hw->hw_deinit()              -> SDIO/clock released, socket may lose power
 *
 * Reversing any pair of those is exactly the bug class this replaces: a reader
 * left inside fx_file_read() while the media is aborted, or SDIO deinitialised
 * under a transfer.
 *
 * The barrier is engaged in every state except MOUNTED, so "suspended" and "not
 * mounted" are one condition — there is no window where an operation is allowed
 * against a media that is absent, half-initialised, or being torn down.
 */
#include "sd_media.h"
#include "simplefile_filex.h"
#include "simpledir.h"
#include "app_threads.h"     /* EVT_SD_INSERTED / EVT_SD_REMOVED */
#include "logger.h"

/* Print the root directory after each mount. This is the visible proof the card
 * is readable through the same SimpleDir path the menu's file selector uses, on
 * board and on Linux alike. */
#ifndef SD_MEDIA_LIST_ROOT_ON_MOUNT
#define SD_MEDIA_LIST_ROOT_ON_MOUNT 1
#endif

static const sd_media_hw_t *s_hw;
static sd_media_state_t     s_state = SD_MEDIA_ABSENT;
static void                *s_arena;
static int                  s_arena_bytes;
static TX_EVENT_FLAGS_GROUP *s_events;

static int      s_last_raw = -1;    /* last raw card-detect sample          */
static int      s_stable;           /* consecutive polls agreeing with it   */
static int      s_intent;           /* presence we are confirming           */
static int      s_from_mounted;     /* DEBOUNCING entered from MOUNTED      */
static int      s_read_only;
static unsigned s_mounts;
static unsigned s_fails;
static unsigned s_init_calls;       /* hw_init attempts            */
static unsigned s_abort_calls;      /* media teardowns performed   */
static unsigned s_deinit_calls;     /* hardware deinits performed  */
static const char *s_last_error = "";
static int      s_log = 1;

static void set_error(const char *why) { s_last_error = why; }

sd_media_state_t sd_media_state(void)  { return s_state; }

const char *sd_media_state_name(sd_media_state_t s)
{
    switch (s) {
    case SD_MEDIA_DEBOUNCING:   return "DEBOUNCING";
    case SD_MEDIA_INITIALISING: return "INITIALISING";
    case SD_MEDIA_MOUNTED:      return "MOUNTED";
    case SD_MEDIA_REMOVING:     return "REMOVING";
    case SD_MEDIA_ERROR:        return "ERROR";
    case SD_MEDIA_ABSENT:
    default:                    return "ABSENT";
    }
}

int      sd_media_is_mounted(void)     { return s_state == SD_MEDIA_MOUNTED; }
int      sd_media_read_only(void)      { return s_read_only; }
unsigned sd_media_mount_count(void)    { return s_mounts; }
unsigned sd_media_fail_count(void)     { return s_fails; }
/* Write FileX's dirty cache back to the card. Leaving is fx_media_abort (a yank)
 * and drops that cache, so anything that must survive being pulled — a written
 * ATR image, a settings file — needs a flush first. Serialised against file ops
 * by the SimpleFile mutex. 0 on success, -1 if not mounted or the flush failed. */
int sd_media_flush(void) {
    if (!s_hw || s_state != SD_MEDIA_MOUNTED) return -1;
    simplefile_lock();
    UINT st = fx_media_flush(s_hw->media);
    simplefile_unlock();
    return (st == FX_SUCCESS) ? 0 : -1;
}

unsigned sd_media_init_calls(void)     { return s_init_calls; }
unsigned sd_media_abort_calls(void)    { return s_abort_calls; }
unsigned sd_media_deinit_calls(void)   { return s_deinit_calls; }
const char *sd_media_last_error(void)  { return s_last_error; }
FX_MEDIA *sd_media_media(void)         { return sd_media_is_mounted() ? s_hw->media : NULL; }
const sd_media_hw_t *sd_media_hw(void) { return s_hw; }
void sd_media_set_log(int enable)      { s_log = enable ? 1 : 0; }

/* 1 when the service is parked in a state that lasts (ABSENT, MOUNTED, ERROR)
 * rather than mid-transition. Tests use it to assert nothing is left dangling. */
int sd_media_hw_stable(void) {
    return s_state == SD_MEDIA_ABSENT || s_state == SD_MEDIA_MOUNTED ||
           s_state == SD_MEDIA_ERROR;
}

/* Diagnostic: list the root directory through SimpleDir. Must run AFTER
 * resume(): dir_entries() is refused while the barrier is engaged. */
#if SD_MEDIA_LIST_ROOT_ON_MOUNT
static void list_root(void) {
    struct SimpleDirEntry *e = dir_entries("/");
    if (e == NULL) { log_puts("sd_media: (root empty or unreadable)\r\n"); return; }
    int n = 0;
    for (; e != NULL; e = dir_next(e)) {
        if (dir_is_subdir(e)) log_printf("    <dir>  %s\r\n", dir_filename(e));
        else                  log_printf("    %6d  %s\r\n", dir_filesize(e), dir_filename(e));
        if (++n >= 64) { log_puts("    ...(truncated)\r\n"); break; }
    }
    if (n == 0) log_puts("sd_media: (root empty)\r\n");
}
#endif

void sd_media_attach(const sd_media_hw_t *hw, void *dir_arena, int dir_arena_bytes,
                     TX_EVENT_FLAGS_GROUP *events) {
    s_hw          = hw;
    s_arena       = dir_arena;
    s_arena_bytes = dir_arena_bytes;
    s_events      = events;
    s_last_raw    = -1;
    s_stable      = 0;
    s_intent      = 0;
    s_from_mounted = 0;
    s_read_only   = 0;
    s_state       = SD_MEDIA_ABSENT;
    s_mounts = s_fails = 0;
    s_init_calls = s_abort_calls = s_deinit_calls = 0;
    set_error("");
    /* No volume, so no filesystem access: engaged until a mount completes. */
    simplefile_set_read_only(0);
    simplefile_media_suspend();
}

void sd_media_detach(void) {
    if (!s_hw) return;
    if (s_state == SD_MEDIA_MOUNTED || s_state == SD_MEDIA_INITIALISING) {
        /* Same teardown path; suspend() also covers a media opened but not yet
         * bound (INITIALISING failure), which is why it is not gated on MOUNTED. */
        simplefile_media_suspend();
        simplefile_unbind_media();
        if (s_hw->media_abort) s_hw->media_abort();
        if (s_hw->hw_deinit)   s_hw->hw_deinit();
    }
    s_hw    = NULL;
    s_state = SD_MEDIA_ABSENT;
    s_events = NULL;
}

/* Mount attempt. Runs entirely inside one poll: the states around it are not
 * re-entrant, so nothing else can observe a half-mounted volume. */
static void begin_init(void) {
    s_state = SD_MEDIA_INITIALISING;
    if (s_log) log_printf("sd_media: %s card detected, initialising\r\n", s_hw->name);

    if (s_hw->hw_init && s_hw->hw_init() != 0) {
        s_init_calls++;
        s_fails++; set_error("hw init failed");
        log_printf("sd_media: %s hw_init failed\r\n", s_hw->name);
        /* Leave no half-initialised bus behind: the card may be pulled, and the
         * next insert must start from a clean peripheral. */
        if (s_hw->hw_deinit) { s_hw->hw_deinit(); s_deinit_calls++; }
        s_state = SD_MEDIA_ERROR;
        return;
    }
    s_init_calls++;
    if (s_hw->media_open && s_hw->media_open() != 0) {
        s_fails++; set_error("media open failed");
        log_printf("sd_media: %s media_open failed (bad/foreign card?)\r\n", s_hw->name);
        if (s_hw->hw_deinit) { s_hw->hw_deinit(); s_deinit_calls++; }
        s_state = SD_MEDIA_ERROR;
        return;
    }

    /* Volume is live but still invisible: bind and set policy BEFORE lifting the
     * barrier, so the first allowed operation already sees the new media. */
    s_read_only = s_hw->write_protected ? (s_hw->write_protected() ? 1 : 0) : 0;
    simplefile_set_read_only(s_read_only);
    if (s_arena && s_arena_bytes > 0) dir_init(s_arena, s_arena_bytes);
    simplefile_bind_media(s_hw->media);
    simplefile_media_resume();

    s_state = SD_MEDIA_MOUNTED;
    s_mounts++;
    set_error("");
    if (s_log)
        log_printf("sd_media: mounted %s (%s, %u sectors, mount #%u)\r\n",
                   s_hw->name, s_read_only ? "read-only" : "read-write",
                   (unsigned)s_hw->media->fx_media_total_sectors, s_mounts);
    if (s_events) tx_event_flags_set(s_events, EVT_SD_INSERTED, TX_OR);
#if SD_MEDIA_LIST_ROOT_ON_MOUNT
    list_root();
#endif
}

/* Teardown in the safe order. See file header. */
static void begin_remove(void) {
    s_state = SD_MEDIA_REMOVING;
    if (s_log) log_printf("sd_media: %s card removed\r\n", s_hw->name);
    simplefile_media_suspend();     /* returns with no FileX call in flight */
    simplefile_unbind_media();      /* stale handles fail cleanly from here */
    if (s_hw->media_abort) { s_hw->media_abort(); s_abort_calls++; }
    if (s_hw->hw_deinit)   { s_hw->hw_deinit();   s_deinit_calls++; }
    simplefile_set_read_only(0);
    s_read_only = 0;
    s_state = SD_MEDIA_ABSENT;
    if (s_events) tx_event_flags_set(s_events, EVT_SD_REMOVED, TX_OR);
}

void sd_media_poll(void) {
    if (!s_hw) return;

    int raw = s_hw->card_present ? (s_hw->card_present() ? 1 : 0) : 0;
    if (raw != s_last_raw) { s_last_raw = raw; s_stable = 1; }
    else if (s_stable < SD_MEDIA_DEBOUNCE_POLLS) s_stable++;
    int settled = (s_stable >= SD_MEDIA_DEBOUNCE_POLLS);

    switch (s_state) {
    case SD_MEDIA_ABSENT:
        if (raw) { s_intent = raw; s_from_mounted = 0; s_state = SD_MEDIA_DEBOUNCING; }
        break;

    case SD_MEDIA_DEBOUNCING:
        /* Confirming one presence reading for SD_MEDIA_DEBOUNCE_POLLS polls. A
         * contact blip flips 'raw' back, which re-arms the counter, so a card
         * that is seated mid-insertion cannot mount on a transient. */
        if (raw != s_intent) {
            /* A blip that returns to where we started cancels the debounce:
             * a mounted card that reads present again stays MOUNTED (no
             * re-init of live media), and an insert that reads absent again
             * goes back to ABSENT (no teardown of media never mounted). */
            if (raw == s_from_mounted) {
                s_state = s_from_mounted ? SD_MEDIA_MOUNTED : SD_MEDIA_ABSENT;
                break;
            }
            s_intent = raw; s_stable = 1; break;
        }
        if (!settled) break;
        /* Both directions need a real transition: an insert initialises, a
         * removal MUST run the teardown. Falling straight to ABSENT here would
         * leave FileX mounted and SDIO owned by a card that is physically gone. */
        if (s_intent) begin_init();
        else          begin_remove();
        break;

    case SD_MEDIA_MOUNTED:
        if (!raw) { s_intent = 0; s_from_mounted = 1; s_state = SD_MEDIA_DEBOUNCING; }
        break;

    case SD_MEDIA_ERROR:
        /* A failed mount is not retried while the card sits there (a dead or
         * foreign card would be hammered every poll). Wait for removal, then
         * the next insertion tries again. */
        if (!raw && settled) s_state = SD_MEDIA_ABSENT;
        break;

    case SD_MEDIA_INITIALISING:
    case SD_MEDIA_REMOVING:
        /* Completed inside one poll; never re-entered. */
        break;
    }
}
