/*
 * simplefile_filex.h — internal glue for the SimpleFile/SimpleDir API on FileX.
 *
 * The public API is the reference's simplefile.h / simpledir.h (unchanged, so
 * ported menu/drive code compiles against it verbatim). This header exposes
 * only what the port glue and tests need: media binding + the generation
 * counter used to invalidate stale handles across a card swap.
 */
#ifndef TONNEREXL_SIMPLEFILE_FILEX_H
#define TONNEREXL_SIMPLEFILE_FILEX_H

#include "fx_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bind the adapter to an opened FX_MEDIA. Called by the media service after
 * fx_media_open succeeds. Bumps the generation counter so any SimpleFile
 * opened against a previous card is treated as stale on next use.
 */
void simplefile_bind_media(FX_MEDIA *media);

/*
 * Unbind on card removal / media close. Bumps generation; subsequent operations
 * on previously-open SimpleFiles fail cleanly instead of touching freed media.
 */
void simplefile_unbind_media(void);

/*
 * ---- Media lifecycle barrier (suspend-and-drain) ----
 *
 * The media service owns SDIO and the FX_MEDIA object; this layer owns the
 * guarantee that lets it tear them down safely. Suspension is checked INSIDE
 * the filesystem mutex, which makes the mutex itself the drain:
 *
 *   simplefile_media_suspend()  acquires the mutex, sets the flag, releases it.
 *   Every file/dir operation acquires the mutex, checks the flag, and fails
 *   with SimpleFile_FAIL without touching FileX if it is set.
 *
 * So when suspend() returns, every operation that was in flight has completed
 * and no new one can enter the FileX region: it is safe to fx_media_abort(),
 * deinit SDIO, or power the socket down. Callers get a clean failure, never a
 * hang and never a use-after-abort. (Port plan section 5, steps 2-5.)
 *
 * suspend/resume nest as a single flag, not a counter: the media service is the
 * only suspender, and a mount that fails must resume() to hand the volume back.
 */
void simplefile_media_suspend(void);
void simplefile_media_resume(void);
int  simplefile_media_suspended(void);

/*
 * Volume read-only policy (write-protect tab, or a deliberately RO mount).
 * Set by the media service before resume() so it takes effect with the volume.
 * While set, opens never request FX_OPEN_FOR_WRITE and file_write() fails; the
 * per-handle file_readonly() reports it. Kept here rather than in FileX so it
 * behaves identically on the ST 6.1.10 fork and upstream 6.5.1, and is testable
 * on the host.
 */
void simplefile_set_read_only(int read_only);
int  simplefile_read_only(void);

/* Current generation (test/introspection). */
unsigned simplefile_generation(void);

/*
 * The filesystem+lifecycle mutex. Created with priority inheritance. Held across
 * FileX operations so the media service and any filesystem caller can't
 * race a media open/close against a file op. On host builds this is a real
 * ThreadX mutex too (linux port), so the locking path is under test.
 *
 * Prefer the barrier calls above over raw lock/unlock for media lifecycle work:
 * the lock alone does not stop a caller re-entering as soon as you release it.
 */
void simplefile_lock(void);
void simplefile_unlock(void);
void simplefile_init_lock(void);

/* One-time FileX system init, safe to call repeatedly (the raw
 * fx_system_initialize() must be called exactly once per boot — see .c). */
void simplefile_init_filex(void);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_SIMPLEFILE_FILEX_H */
