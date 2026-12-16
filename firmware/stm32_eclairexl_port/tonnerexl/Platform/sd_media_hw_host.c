/*
 * sd_media_hw_host.c — Linux SD media adapter: RAM image + FileX.
 *
 * Host build only (the target builds Platform/sd_media_hw_stm32.c). Gives the
 * shared lifecycle state machine a fake card it can be tested against: presence,
 * write-protect and init failure are plain setters, and the card's contents are a
 * RAM image optionally backed by a real disk-image file.
 *
 * The RAM image represents the CARD, not the mount: it survives unmount/remount
 * (as a real card's contents do) and is written back to its file on removal, so
 * files created during a session persist. host_sd_set_image() is what swaps or
 * discards it.
 */
#include "sd_media_hw_host.h"
#include "logger.h"
#include "simplefile_filex.h"   /* simplefile_init_filex: the only safe init */
#include "fx_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* FileX internals used by the block driver (same calls the ST on-target driver
 * makes for partition handling). _fx_utility_memory_copy is declared in fx_api.h
 * as (source, dest, size) — mind the order. */
VOID _fx_ram_driver(FX_MEDIA *media_ptr);
UINT _fx_partition_offset_calculate(void *partition_sector, UINT partition,
                                    ULONG *partition_start, ULONG *partition_size);

/*
 * host_block_driver — a FileX media driver over an in-RAM disk image.
 *
 * FileX's stock _fx_ram_driver rejects any boot sector whose jump instruction
 * isn't EB 34 90 / EB 76 90 (what FileX's own formatter writes). Real images
 * from mkfs.fat / Windows use EB 3C 90, so the RAM driver fails them with
 * FX_BOOT_ERROR (0x01) even though the filesystem is perfectly valid. This
 * driver does plain sector read/write/flush against the image with no such
 * check, so we can mount actual SD-card images. Sector size is taken from the
 * media control block (FileX fills it from the boot sector), defaulting to 512
 * for the initial boot read.
 */
static UCHAR *s_blk_image;         /* the image bytes */
static ULONG  s_blk_bytes;

static void host_block_driver(FX_MEDIA *media_ptr) {
    ULONG ssz = media_ptr->fx_media_bytes_per_sector;
    if (ssz == 0) ssz = 512;       /* boot read happens before ssz is known */

    switch (media_ptr->fx_media_driver_request) {
    case FX_DRIVER_BOOT_READ: {
        /* Read sector 0. If it's an MBR, find the partition start and present
         * the partition's boot sector to FileX. FileX then records the offset
         * as fx_media_hidden_sectors and applies it to every subsequent
         * READ/WRITE itself — so the driver must NOT add the offset again (that
         * double-counts and corrupts all directory/data reads). */
        ULONG pstart = 0, psize = 0;
        UINT s = _fx_partition_offset_calculate(s_blk_image, 0, &pstart, &psize);
        if (s != FX_SUCCESS) { media_ptr->fx_media_driver_status = FX_IO_ERROR; break; }
        _fx_utility_memory_copy(s_blk_image + pstart * 512,
                                media_ptr->fx_media_driver_buffer, 512);
        media_ptr->fx_media_driver_status = FX_SUCCESS;
        break;
    }
    case FX_DRIVER_BOOT_WRITE: {
        /* Symmetric: FileX's hidden_sectors already points at the partition, so
         * logical sector 0 here maps to the partition boot record. */
        _fx_utility_memory_copy(media_ptr->fx_media_driver_buffer,
                                s_blk_image + media_ptr->fx_media_hidden_sectors * 512, 512);
        media_ptr->fx_media_driver_status = FX_SUCCESS;
        break;
    }
    case FX_DRIVER_READ: {
        /* FileX already folds the partition start into hidden_sectors; do NOT
         * add a separate partition offset (that was the double-count bug that
         * produced garbage filenames and absurd sizes). */
        ULONG off = (media_ptr->fx_media_driver_logical_sector +
                     media_ptr->fx_media_hidden_sectors) * ssz;
        _fx_utility_memory_copy(s_blk_image + off, media_ptr->fx_media_driver_buffer,
                                media_ptr->fx_media_driver_sectors * ssz);
        media_ptr->fx_media_driver_status = FX_SUCCESS;
        break;
    }
    case FX_DRIVER_WRITE: {
        ULONG off = (media_ptr->fx_media_driver_logical_sector +
                     media_ptr->fx_media_hidden_sectors) * ssz;
        _fx_utility_memory_copy(media_ptr->fx_media_driver_buffer, s_blk_image + off,
                                media_ptr->fx_media_driver_sectors * ssz);
        media_ptr->fx_media_driver_status = FX_SUCCESS;
        break;
    }
    case FX_DRIVER_FLUSH:
    case FX_DRIVER_ABORT:
    case FX_DRIVER_INIT:
    case FX_DRIVER_UNINIT:
        media_ptr->fx_media_driver_status = FX_SUCCESS;
        break;
    default:
        media_ptr->fx_media_driver_status = FX_IO_ERROR;
        break;
    }
}

/* ---- fake card state ---- */
#define HOST_SD_DEFAULT_BYTES (4u * 1024u * 1024u)

static FX_MEDIA s_media;
static UCHAR    s_media_mem[512 * 8];      /* FileX sector cache (8 sectors) */
static UCHAR   *s_image;                   /* the "card" contents in RAM      */
static unsigned long s_image_bytes;
static char     s_path[256];
static int      s_present;
static int      s_wp;
static int      s_init_fail;
static int      s_media_open;
static unsigned s_init_calls, s_open_calls, s_abort_calls, s_deinit_calls;

void host_sd_set_image(const char *path) {
    if (path && s_path[0] && !strcmp(path, s_path)) return;   /* no change */
    strncpy(s_path, path ? path : "", sizeof s_path - 1);
    s_path[sizeof s_path - 1] = 0;
    free(s_image); s_image = NULL; s_image_bytes = 0;   /* rebuilt on next mount */
}
const char *host_sd_image(void) { return s_path[0] ? s_path : NULL; }

void host_sd_set_present(int present) { s_present = present ? 1 : 0; }
int  host_sd_present(void)            { return s_present; }
void host_sd_set_wp(int wp)           { s_wp = wp ? 1 : 0; }
int  host_sd_wp(void)                 { return s_wp; }
void host_sd_set_init_fail(int fail)  { s_init_fail = fail ? 1 : 0; }

unsigned host_sd_init_calls(void)   { return s_init_calls; }
unsigned host_sd_open_calls(void)   { return s_open_calls; }
unsigned host_sd_abort_calls(void)  { return s_abort_calls; }
unsigned host_sd_deinit_calls(void) { return s_deinit_calls; }

int host_sd_flush_image(void) {
    if (!s_path[0] || !s_image) return -1;
    FILE *f = fopen(s_path, "wb");
    if (!f) { log_printf("  host sd: cannot write %s\r\n", s_path); return -1; }
    size_t w = fwrite(s_image, 1, (size_t)s_image_bytes, f);
    fclose(f);
    log_printf("  host sd: wrote %lu/%lu bytes back to %s\r\n",
               (unsigned long)w, s_image_bytes, s_path);
    return (w == (size_t)s_image_bytes) ? 0 : -1;
}

/* hw_init: make sure we have an image, loading the backing file if there is
 * one. A missing file is not an error — it means "blank card", formatted on
 * mount (matching what you get from putting a fresh card in a real socket). */
static int host_hw_init(void) {
    s_init_calls++;
    if (s_init_fail) { log_puts("  host sd: init forced to fail\r\n"); return -1; }
    if (s_image) return 0;                 /* card contents already resident */

    unsigned long want = HOST_SD_DEFAULT_BYTES;
    FILE *f = s_path[0] ? fopen(s_path, "rb") : NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) want = (unsigned long)sz;
    } else if (s_path[0]) {
        log_printf("  host sd: %s not found; blank %lu MB card\r\n",
                   s_path, want / (1024u * 1024u));
    }
    if (want < 64u * 1024u) want = 64u * 1024u;

    s_image = (UCHAR *)calloc(1, want);
    if (!s_image) { if (f) fclose(f); return -1; }
    s_image_bytes = want;

    if (f) {
        size_t got = fread(s_image, 1, want, f);
        fclose(f);
        log_printf("  host sd: loaded %lu bytes from %s\r\n",
                   (unsigned long)got, s_path);
    }
    s_blk_image = s_image;
    s_blk_bytes = (ULONG)want;
    return 0;
}

static void host_hw_deinit(void) {
    s_deinit_calls++;
    /* The image stays: it is the card, and a card keeps its contents when it is
     * pulled. Only host_sd_set_image() discards it. */
}

static int host_media_open(void) {
    s_open_calls++;
    simplefile_init_filex();     /* idempotent; raw fx_system_initialize is once-per-boot */
    if (!s_image) return -1;

    /* Blank card: format it so there is a filesystem to mount. A card loaded
     * from a file is mounted as-is, foreign formatter included. */
    int fresh = 1;
    if (s_image_bytes > 0) {
        /* Any non-zero boot area means there is already a filesystem on it. */
        for (int i = 0; i < 512; i++) if (s_image[i]) { fresh = 0; break; }
    }
    if (fresh) {
        UINT s = fx_media_format(&s_media, host_block_driver, s_image,
                                 s_media_mem, sizeof s_media_mem,
                                 "SDCARD", 2, 512, 0, (ULONG)(s_image_bytes / 512),
                                 512, 1, 1, 1);
        if (s != FX_SUCCESS) {
            log_printf("  host sd: format failed 0x%02X\r\n", s);
            return -1;
        }
    }

    UINT s = fx_media_open(&s_media, "sd", host_block_driver, s_image,
                           s_media_mem, sizeof s_media_mem);
    if (s != FX_SUCCESS) {
        log_printf("  host sd: fx_media_open failed 0x%02X\r\n", s);
        return -1;
    }
    s_media_open = 1;
    return 0;
}

static void host_media_abort(void) {
    s_abort_calls++;
    if (!s_media_open) return;
    fx_media_abort(&s_media);
    s_media_open = 0;
    /* Removal is the last chance to persist: a real card going away takes its
     * dirty cache with it, so flush what FileX still has before letting go. */
    host_sd_flush_image();
}

static const sd_media_hw_t s_hw = {
    .name           = "host-sd",
    .media          = &s_media,
    .media_mem      = s_media_mem,
    .media_mem_size = sizeof(s_media_mem),
    .card_present   = host_sd_present,
    .write_protected = host_sd_wp,
    .hw_init        = host_hw_init,
    .hw_deinit      = host_hw_deinit,
    .media_open     = host_media_open,
    .media_abort    = host_media_abort,
};

const sd_media_hw_t *sd_media_hw_host(void) { return &s_hw; }
