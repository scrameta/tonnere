/*
 * sd_media_hw_host.h — Linux SD media adapter (disk image or blank RAM card).
 *
 * Host-side implementation of the sd_media_hw_t adapter so the real SD lifecycle
 * state machine, SimpleFile and SimpleDir run on Linux against a fake card. The
 * card is a RAM image, optionally backed by a disk-image file (a real .img from
 * a card works — see host_block_driver in the .c file). Presence, write-protect
 * and init failure are knobs, which is how the tests drive insert/remove/
 * write-protect/bad-card scenarios.
 */
#ifndef SD_MEDIA_HW_HOST_H
#define SD_MEDIA_HW_HOST_H

#include "sd_media.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The host adapter, for platform_sd_media_hw() / sd_media_attach(). */
const sd_media_hw_t *sd_media_hw_host(void);

/* Backing store: path to a disk image, or NULL for a blank RAM card that is
 * formatted on first mount and kept in RAM across mount cycles. Setting a path
 * takes effect on the next mount; the current image is discarded. */
void host_sd_set_image(const char *path);
const char *host_sd_image(void);          /* NULL = blank RAM card */

/* Fake card state. present=0 makes card_present() report "no card"; the state
 * machine debounces it exactly like the real switch. */
void host_sd_set_present(int present);
int  host_sd_present(void);
void host_sd_set_wp(int wp);              /* 1 = write-protect tab engaged */
int  host_sd_wp(void);
void host_sd_set_init_fail(int fail);     /* 1 = hw_init always fails */

/* Counters for tests. */
unsigned host_sd_init_calls(void);        /* hw_init entries            */
unsigned host_sd_open_calls(void);        /* fx_media_open attempts     */
unsigned host_sd_abort_calls(void);       /* media_abort calls          */
unsigned host_sd_deinit_calls(void);      /* hw_deinit calls            */

/* Force the RAM image back to its backing file (the state machine does this on
 * removal when a path is set; exposed for explicit flush in the REPL). */
int host_sd_flush_image(void);

#ifdef __cplusplus
}
#endif
#endif /* SD_MEDIA_HW_HOST_H */
