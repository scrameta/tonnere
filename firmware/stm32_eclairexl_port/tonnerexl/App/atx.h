/*
 * atx.h — Atari ATX (protected disk image) reader for TonnereXL.
 *
 * Ported from Daniel Noguerol / EclaireXL atx.c + atx_eclaire.c, refactored to:
 *  - hold all per-drive state in struct atx_drive (supports all 4 drives cleanly)
 *  - read little-endian fields explicitly (zero unaligned struct casts)
 *  - use platform_time_us() / platform_delay_us() for 8 us angular head timing
 */
#ifndef TONNEREXL_ATX_H
#define TONNEREXL_ATX_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct SimpleFile;

#define ATX_MAX_TRACKS 40u

struct atx_drive {
    uint32_t track_offset[ATX_MAX_TRACKS]; /* file offset of each track header (0 = absent) */
    uint16_t bytes_per_sector;             /* 128 (SD/ED) or 256 (DD)                       */
    uint8_t  sectors_per_track;            /* 18 (SD/DD) or 26 (ED)                         */
    uint8_t  density;                      /* 0=SD, 1=ED, 2=DD                              */
    uint8_t  current_head_track;           /* 1-based track for seek timing                 */
    uint16_t last_angle;                   /* angular position of last matched sector       */
};

/* Parse an ATX file header and populate the 40-track offset index.
 * Returns bytes_per_sector (128 or 256) on success, 0 if not a valid ATX image. */
uint16_t atx_load_file(struct atx_drive *atx, struct SimpleFile *file);

/* Read 1-based Atari sector `sector_num` into `sector_buf` (at least 256 bytes).
 * Sets *sector_size (128 or 256) and *fdc_status (already inverted as Atari SIO
 * expects: 0xFF = clean).
 * Returns non-zero if the sector read succeeded cleanly, 0 on FDC/missing error. */
int atx_read_sector(struct atx_drive *atx, struct SimpleFile *file,
                    uint16_t sector_num, uint8_t *sector_buf,
                    uint16_t *sector_size, uint8_t *fdc_status);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_ATX_H */
