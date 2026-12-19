/*
 * atx.c — Atari ATX (copy-protected disk image) reader for TonnereXL.
 *
 * Based on Daniel Noguerol's ATX handler (used in EclaireXL / SDrive-MAX):
 *  - parses the 48-byte AT8X file header and indexes all 40 track chunks
 *  - models rotational angular head position (26,042 angular units @ 8 us/AU =
 *    208.336 ms = 288 RPM) using platform_time_us() / platform_delay_us()
 *  - handles duplicate/phantom sectors (picks next angular match), weak-bit
 *    extended chunks (type 0x10), Atari 810 long-sector DRQ quirk, and track
 *    stepping delays
 */
#include "atx.h"

#include "platform.h"
#include "simplefile.h"

#include <string.h>

#define ATX_VERSION             0x01u
#define ATX_FILE_HDR_SIZE       48u
#define ATX_TRACK_HDR_SIZE      32u
#define ATX_SECTOR_LIST_HDR_SZ  8u
#define ATX_SECTOR_HDR_SIZE     8u
#define ATX_CHUNK_HDR_SIZE      8u

/* Rotational timing constants (288 RPM -> 208,336 us / 26,042 AU = 8 us/AU). */
#define AU_FULL_ROTATION        26042u
#define AU_ONE_SECTOR_READ      1208u
#define US_PER_AU               8u
#define US_DRIVE_REQUEST_DELAY  3220u
#define US_CRC_CALCULATION      2000u
#define US_TRACK_STEP           5300u

/* FDC status bits (uninverted, as stored in ATX sector headers). */
#define MASK_FDC_DLOST          0x04u
#define MASK_FDC_MISSING        0x10u
#define MASK_EXTENDED_DATA      0x40u

#define MAX_RETRIES_810         4

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

/* Fast deterministic-seeded PRNG for weak sector bytes (no libc rand lock). */
static uint32_t s_prng = 0xA5108101u;
static uint8_t atx_rand_byte(void)
{
    uint32_t x = s_prng ^ platform_time_us();
    if (x == 0u) x = 0x13579BDFu;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_prng = x;
    return (uint8_t)(x & 0xFFu);
}

static uint16_t get_head_position(void)
{
    /* 1..26042 (matches EclaireXL atx_eclaire.c: (timer_us >> 3) + 1). */
    uint32_t au = (platform_time_us() / US_PER_AU) % AU_FULL_ROTATION;
    return (uint16_t)(au + 1u);
}

static uint16_t inc_angular(uint16_t start, uint16_t delta)
{
    uint32_t ret = (uint32_t)start + (uint32_t)delta;
    while (ret > AU_FULL_ROTATION) {
        ret -= AU_FULL_ROTATION;
    }
    return (uint16_t)ret;
}

static void wait_angular(uint16_t pos)
{
    int where = (int)get_head_position();
    int diff  = (int)pos - where;
    if (diff < 0) {
        diff += (int)AU_FULL_ROTATION;
    }
    if (diff > 0) {
        platform_delay_us((uint32_t)diff * US_PER_AU);
    }
}

static int atx_read_at(struct SimpleFile *file, uint32_t offset,
                       uint8_t *dst, uint32_t len)
{
    int got = 0;
    if (file_seek(file, (int)offset) != SimpleFile_OK) return 0;
    if (file_read(file, dst, (int)len, &got) != SimpleFile_OK) return 0;
    return (uint32_t)got == len;
}

uint16_t atx_load_file(struct atx_drive *atx, struct SimpleFile *file)
{
    uint8_t hdr[ATX_FILE_HDR_SIZE];

    if (!atx || !file) return 0u;
    memset(atx, 0, sizeof(*atx));

    if (!atx_read_at(file, 0u, hdr, sizeof(hdr))) {
        return 0u;
    }

    if (hdr[0] != 'A' || hdr[1] != 'T' || hdr[2] != '8' || hdr[3] != 'X') {
        return 0u;
    }
    uint16_t version    = rd_le16(hdr + 4);
    uint16_t min_ver    = rd_le16(hdr + 6);
    uint8_t  density    = hdr[18];
    uint32_t start_data = rd_le32(hdr + 28);

    if (version != ATX_VERSION || min_ver != ATX_VERSION) {
        return 0u;
    }

    /* ATX density field:
     *   0 = Single Density   (18 sectors/track, 128 bytes/sector)
     *   1 = Enhanced Density (26 sectors/track, 128 bytes/sector)
     *   2 = Double Density   (18 sectors/track, 256 bytes/sector) */
    atx->density            = density;
    atx->sectors_per_track  = (density == 1u) ? 26u : 18u;
    atx->bytes_per_sector   = (density == 2u) ? 256u : 128u;
    atx->current_head_track = 1u;

    uint32_t file_len = (uint32_t)file_size(file);
    uint32_t pos = start_data;
    while (pos + ATX_TRACK_HDR_SIZE <= file_len) {
        uint8_t th[ATX_TRACK_HDR_SIZE];
        if (!atx_read_at(file, pos, th, sizeof(th))) {
            break;
        }
        uint32_t rec_size  = rd_le32(th + 0);
        uint16_t rec_type  = rd_le16(th + 4);
        uint8_t  track_num = th[8];

        if (rec_size < ATX_TRACK_HDR_SIZE) {
            break; /* guard against corrupt zero-size record */
        }
        if (rec_type == 0u && track_num < ATX_MAX_TRACKS) {
            atx->track_offset[track_num] = pos;
        }
        if (rec_size > file_len - pos) {
            break;
        }
        pos += rec_size;
    }

    return atx->bytes_per_sector;
}

int atx_read_sector(struct atx_drive *atx, struct SimpleFile *file,
                    uint16_t sector_num, uint8_t *sector_buf,
                    uint16_t *sector_size, uint8_t *fdc_status)
{
    uint8_t status = MASK_FDC_MISSING;
    int     ok = 0;

    if (!atx || !file || !sector_buf || !sector_size || !fdc_status || sector_num == 0u) {
        if (fdc_status) *fdc_status = (uint8_t)~MASK_FDC_MISSING;
        if (sector_size) *sector_size = 128u;
        return 0;
    }

    uint16_t spt = atx->sectors_per_track ? atx->sectors_per_track : 18u;
    uint16_t bps = atx->bytes_per_sector ? atx->bytes_per_sector : 128u;
    uint16_t tgt_track  = (uint16_t)((sector_num - 1u) / spt + 1u);
    uint8_t  tgt_sector = (uint8_t)((sector_num - 1u) % spt + 1u);

    *sector_size = bps;

    if (tgt_track > ATX_MAX_TRACKS) {
        *fdc_status = (uint8_t)~status;
        return 0;
    }

    /* Request processing + track step delay. */
    platform_delay_us(US_DRIVE_REQUEST_DELAY);
    if (atx->current_head_track != (uint8_t)tgt_track) {
        int diff = (int)tgt_track - (int)atx->current_head_track;
        if (diff < 0) diff = -diff;
        platform_delay_us((uint32_t)diff * US_TRACK_STEP);
        atx->current_head_track = (uint8_t)tgt_track;
    }

    uint16_t head_pos = get_head_position();
    uint32_t track_off = atx->track_offset[tgt_track - 1u];
    if (track_off == 0u) {
        *fdc_status = (uint8_t)~status;
        return 0;
    }

    uint8_t th[ATX_TRACK_HDR_SIZE];
    if (!atx_read_at(file, track_off, th, sizeof(th))) {
        *fdc_status = (uint8_t)~status;
        return 0;
    }

    uint8_t  track_num   = th[8];
    uint16_t sector_cnt  = rd_le16(th + 10);
    uint32_t header_size = rd_le32(th + 20);

    if (track_num == (uint8_t)(tgt_track - 1u) && sector_cnt > 0u) {
        uint8_t slh[ATX_SECTOR_LIST_HDR_SZ];
        uint32_t sl_off = track_off + header_size;
        if (!atx_read_at(file, sl_off, slh, sizeof(slh))) {
            *fdc_status = (uint8_t)~status;
            return 0;
        }
        uint32_t sl_next = rd_le32(slh + 0);
        uint32_t list_bytes = (uint32_t)sector_cnt * ATX_SECTOR_HDR_SIZE;
        uint32_t list_start = (sl_next >= list_bytes)
                                  ? (sl_off + sl_next - list_bytes)
                                  : (sl_off + ATX_SECTOR_LIST_HDR_SZ);

        uint16_t tgt_sector_idx = 0u;
        uint32_t tgt_data_off   = 0u;
        uint8_t  ext_records    = 0u;
        int      best_tt        = 0;
        int      found_any      = 0;

        for (int retries = MAX_RETRIES_810; retries > 0; retries--) {
            uint32_t cur = list_start;
            for (uint16_t i = 0u; i < sector_cnt; i++) {
                uint8_t sh[ATX_SECTOR_HDR_SIZE];
                if (!atx_read_at(file, cur, sh, sizeof(sh))) break;
                cur += ATX_SECTOR_HDR_SIZE;

                uint8_t  s_num  = sh[0];
                uint8_t  s_stat = sh[1];
                uint16_t s_time = rd_le16(sh + 2);
                uint32_t s_data = rd_le32(sh + 4);

                if (!(s_stat & MASK_FDC_MISSING) && s_num == tgt_sector) {
                    int tt = (int)s_time - (int)head_pos;
                    if (!found_any || best_tt == 0
                        || (tt > 0 && best_tt < 0)
                        || (tt > 0 && best_tt > 0 && tt < best_tt)
                        || (tt < 0 && best_tt < 0 && tt < best_tt)) {
                        found_any      = 1;
                        best_tt        = tt;
                        atx->last_angle = s_time;
                        status         = s_stat;
                        /* Atari 810 DRQ bit on long sectors (data lost). */
                        if (status & MASK_FDC_DLOST) {
                            status |= 0x02u;
                        }
                        if (status & MASK_EXTENDED_DATA) {
                            ext_records++;
                        }
                        tgt_sector_idx = i;
                        tgt_data_off   = s_data;
                    }
                }
            }
            if (status != 0u) {
                wait_angular(inc_angular(get_head_position(), AU_FULL_ROTATION));
            } else {
                break;
            }
        }

        int16_t weak_offset = -1;
        if (ext_records > 0u) {
            uint32_t cur = track_off + header_size;
            for (int guard = 0; guard < 128; guard++) {
                uint8_t ch[ATX_CHUNK_HDR_SIZE];
                if (!atx_read_at(file, cur, ch, sizeof(ch))) break;
                uint32_t c_size = rd_le32(ch + 0);
                uint8_t  c_type = ch[4];
                uint8_t  c_sidx = ch[5];
                uint16_t c_data = rd_le16(ch + 6);
                if (c_size == 0u) break;
                if (c_sidx == (uint8_t)tgt_sector_idx && c_type == 0x10u) {
                    weak_offset = (int16_t)c_data;
                }
                cur += c_size;
            }
        }

        if (tgt_data_off != 0u) {
            ok = atx_read_at(file, track_off + tgt_data_off, sector_buf, bps);
        }
        if (status != 0u) {
            ok = 0;
        }

        if (weak_offset >= 0) {
            for (uint16_t i = (uint16_t)weak_offset; i < bps; i++) {
                sector_buf[i] = atx_rand_byte();
            }
        }

        /* Rotational delay to sector + 1 sector read + CRC calc. */
        uint16_t rot_delay = (atx->last_angle > head_pos)
                                 ? (uint16_t)(atx->last_angle - head_pos)
                                 : (uint16_t)(AU_FULL_ROTATION - head_pos + atx->last_angle);
        wait_angular(inc_angular(inc_angular(head_pos, rot_delay), AU_ONE_SECTOR_READ));
        platform_delay_us(US_CRC_CALCULATION);
    }

    *fdc_status = (uint8_t)~status;
    return ok;
}
