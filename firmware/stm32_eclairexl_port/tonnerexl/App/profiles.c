/*
 * profiles.c — 4-profile STM32 flash persistence, per-profile ROM loading,
 *              and /TONNERE.CFG SD-card override.
 */
#include "profiles.h"

#include "fpga_bus.h"
#include "logger.h"
#include "machine_config.h"
#include "platform.h"
#include "sd_media.h"
#include "simpledir.h"
#include "simplefile.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROFILE_MAGIC       0x314F5250u  /* "PRO1" */
#define PROFILE_VERSION     1u
#define FREEZER_MAGIC       0x315A5246u  /* "FRZ1" */
#define FREEZER_VERSION     1u

#define PROF_FLAG_HAS_BASIC (1u << 0)
#define PROF_FLAG_HAS_OS    (1u << 1)

#define FLASH_HDR_BYTES     256u
#define PROF_BASIC_OFF      FLASH_HDR_BYTES
#define PROF_OS_OFF         (FLASH_HDR_BYTES + ROM_BASIC_BYTES)
#define FREEZER_DATA_OFF    FLASH_HDR_BYTES

#define ROM_CHUNK_BYTES     512u
#define ROM_NAME_MAX        32u

struct profile_flash_hdr {
    uint32_t magic;
    uint32_t version;
    uint32_t flags;
    uint32_t crc32;
    /* Covered by crc32 from byte 16 onward: */
    uint8_t  cpu_turbo;
    uint8_t  cpu_vblank_only;
    uint8_t  drive_turbo;
    uint8_t  atari800_mode;
    uint8_t  ram_select;
    uint8_t  key_type;
    uint8_t  video_mode;
    uint8_t  tv_pal;
    uint8_t  scanlines;
    uint8_t  csync;
    uint8_t  fujinet_mode;
    uint8_t  sound_mode;     /* these four were reserved, so 0 in older profiles */
    uint8_t  vbxe_off;
    uint8_t  sio_fifo_off;
    uint8_t  freezer_off;
    uint8_t  reserved[1];
    char     os_name[ROM_NAME_MAX];
    char     basic_name[ROM_NAME_MAX];
    uint32_t pokeymax[2];    /* was pad, so 0 (the defaults) in older profiles */
    uint8_t  pad[FLASH_HDR_BYTES - 16u - 16u - (2u * ROM_NAME_MAX) - 8u];
};

struct freezer_flash_hdr {
    uint32_t magic;
    uint32_t version;
    uint32_t rom_len;
    uint32_t crc32;
    char     name[ROM_NAME_MAX];
    uint8_t  pad[FLASH_HDR_BYTES - 16u - ROM_NAME_MAX];
};

_Static_assert(sizeof(struct profile_flash_hdr) == FLASH_HDR_BYTES, "profile_flash_hdr size");
_Static_assert(sizeof(struct freezer_flash_hdr) == FLASH_HDR_BYTES, "freezer_flash_hdr size");

/* Shared scratch chunk buffer (keeps menu/boot stack light). */
static uint8_t s_chunk[ROM_CHUNK_BYTES];

/* Scratch SimpleFile for SD auto-load/save without touching menu's handle. */
#if defined(FPGA_BUS_STM32)
#define PROF_FILE_SLOT 896u
#else
#define PROF_FILE_SLOT 1024u
#endif
static uint8_t s_prof_file_mem[PROF_FILE_SLOT] __attribute__((aligned(8)));

static int    s_active_profile = 1;
static int8_t s_slot_valid[PROFILE_COUNT] = { -1, -1, -1, -1 };
static int    s_os_loaded;
static int    s_basic_loaded;
static int    s_freezer_loaded;
static int    s_freezer_dirty;
static char   s_os_name[ROM_NAME_MAX];
static char   s_basic_name[ROM_NAME_MAX];
static char   s_freezer_name[ROM_NAME_MAX];

/* ---- IEEE CRC-32 (bitwise, zero table RAM) ---- */

static uint32_t crc32_update(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0u; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc;
}

static uint32_t crc32_init(void)  { return 0xFFFFFFFFu; }
static uint32_t crc32_final(uint32_t crc) { return crc ^ 0xFFFFFFFFu; }

/* ---- string helpers ---- */

static void copy_name(char dst[ROM_NAME_MAX], const char *src)
{
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= ROM_NAME_MAX) n = ROM_NAME_MAX - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int ci_eq(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + ('a' - 'A'));
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + ('a' - 'A'));
        if (ca != cb) return 0;
    }
    return (*a == '\0' && *b == '\0');
}

static char *trim_ws(char *s)
{
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0u && (s[n - 1u] == ' ' || s[n - 1u] == '\t' ||
                      s[n - 1u] == '\r' || s[n - 1u] == '\n')) {
        s[--n] = '\0';
    }
    return s;
}

static struct SimpleFile *prof_file_handle(void)
{
    if (file_struct_size() > (int)sizeof(s_prof_file_mem)) {
        return NULL;
    }
    memset(s_prof_file_mem, 0, sizeof(s_prof_file_mem));
    return (struct SimpleFile *)s_prof_file_mem;
}

/* ---- SDRAM <-> Flash streaming helpers ---- */

static int stream_flash_to_sdram(int slot, uint32_t flash_off,
                                 uint32_t phys_word, uint32_t len)
{
    uint32_t ap_off = fpga_aperture_seek(ROM_APERTURE, phys_word);
    if (ap_off == 0xFFFFFFFFu) return -1;

    uint32_t done = 0u;
    while (done < len) {
        uint32_t n = len - done;
        if (n > ROM_CHUNK_BYTES) n = ROM_CHUNK_BYTES;
        if (platform_flash_read(slot, flash_off + done, s_chunk, n) != 0) return -1;
        if (fpga_aperture_write(ROM_APERTURE, ap_off + done, s_chunk, n) != FPGA_OK) return -1;
        done += n;
    }
    return 0;
}

static int stream_sdram_to_flash(uint32_t phys_word, int slot,
                                 uint32_t flash_off, uint32_t len)
{
    uint32_t ap_off = fpga_aperture_seek(ROM_APERTURE, phys_word);
    if (ap_off == 0xFFFFFFFFu) return -1;

    uint32_t done = 0u;
    while (done < len) {
        uint32_t n = len - done;
        if (n > ROM_CHUNK_BYTES) n = ROM_CHUNK_BYTES;
        if (fpga_aperture_read(ROM_APERTURE, ap_off + done, s_chunk, n) != FPGA_OK) return -1;
        if (platform_flash_write(slot, flash_off + done, s_chunk, n) != 0) return -1;
        done += n;
    }
    return 0;
}

static int crc_flash_range(int slot, uint32_t off, uint32_t len, uint32_t *crc)
{
    uint32_t done = 0u;
    while (done < len) {
        uint32_t n = len - done;
        if (n > ROM_CHUNK_BYTES) n = ROM_CHUNK_BYTES;
        if (platform_flash_read(slot, off + done, s_chunk, n) != 0) return -1;
        *crc = crc32_update(*crc, s_chunk, n);
        done += n;
    }
    return 0;
}

static int crc_sdram_range(uint32_t phys_word, uint32_t len, uint32_t *crc)
{
    uint32_t ap_off = fpga_aperture_seek(ROM_APERTURE, phys_word);
    if (ap_off == 0xFFFFFFFFu) return -1;

    uint32_t done = 0u;
    while (done < len) {
        uint32_t n = len - done;
        if (n > ROM_CHUNK_BYTES) n = ROM_CHUNK_BYTES;
        if (fpga_aperture_read(ROM_APERTURE, ap_off + done, s_chunk, n) != FPGA_OK) return -1;
        *crc = crc32_update(*crc, s_chunk, n);
        done += n;
    }
    return 0;
}

static int stream_file_to_sdram(struct SimpleFile *f, uint32_t phys_word,
                                uint32_t byte_off, uint32_t len)
{
    uint32_t ap_off = fpga_aperture_seek(ROM_APERTURE, phys_word);
    if (ap_off == 0xFFFFFFFFu) return -1;
    if (file_seek(f, 0) != SimpleFile_OK) return -1;

    uint32_t done = 0u;
    while (done < len) {
        uint32_t n = len - done;
        if (n > ROM_CHUNK_BYTES) n = ROM_CHUNK_BYTES;
        int got = 0;
        if (file_read(f, s_chunk, (int)n, &got) != SimpleFile_OK || (uint32_t)got != n) {
            return -1;
        }
        if (fpga_aperture_write(ROM_APERTURE, ap_off + byte_off + done, s_chunk, n) != FPGA_OK) {
            return -1;
        }
        done += n;
    }
    return 0;
}

/* Mirror a ROM image already staged in SDRAM into the FPGA's writable 8-bit
 * Block RAM (ext 0x28: OS at 0x0000, BASIC at 0xC000) using byte writes so
 * profiles/SD ROMs work immediately under GENERIC_INTERNAL_ROM=1 as well as
 * GENERIC_INTERNAL_ROM=0 (SDRAM). */
static int mirror_sdram_to_bram(uint32_t sdram_word, uint32_t bram_word, uint32_t len)
{
    uint32_t done = 0u;
    while (done < len) {
        uint32_t n = len - done;
        if (n > ROM_CHUNK_BYTES) n = ROM_CHUNK_BYTES;

        uint32_t sd_off = fpga_aperture_seek(ROM_APERTURE, sdram_word);
        if (sd_off == 0xFFFFFFFFu) return -1;
        if (fpga_aperture_read(ROM_APERTURE, sd_off + done, s_chunk, n) != FPGA_OK) {
            return -1;
        }

        uint32_t br_off = fpga_aperture_seek(ROM_APERTURE, bram_word);
        if (br_off == 0xFFFFFFFFu) return -1;
        if (fpga_aperture_write_bytes(ROM_APERTURE, br_off + done, s_chunk, n) != FPGA_OK) {
            return -1;
        }
        done += n;
    }
    return 0;
}

/* ---- public state ---- */

void profile_invalidate_slot_cache(void)
{
    for (int i = 0; i < PROFILE_COUNT; i++) {
        s_slot_valid[i] = -1;
    }
}

void profiles_init(void)
{
    s_active_profile = 1;
    profile_invalidate_slot_cache();
    s_os_loaded      = 0;
    s_basic_loaded   = 0;
    s_freezer_loaded = 0;
    s_freezer_dirty  = 0;
    s_os_name[0]      = '\0';
    s_basic_name[0]   = '\0';
    s_freezer_name[0] = '\0';
}

int profile_active(void) { return s_active_profile; }

void profile_set_active(int profile)
{
    if (profile < PROFILE_MIN) profile = PROFILE_MIN;
    if (profile > PROFILE_MAX) profile = PROFILE_MAX;
    s_active_profile = profile;
}

const char *profile_rom_name(void)
{
    if (s_os_name[0] != '\0')    return s_os_name;
    if (s_basic_name[0] != '\0') return s_basic_name;
    return "BUILT-IN";
}

int profile_has_os_rom(void)      { return s_os_loaded; }
int profile_has_basic_rom(void)   { return s_basic_loaded; }
int profile_has_freezer_rom(void) { return s_freezer_loaded; }

/* ---- ROM file loader ---- */

enum profile_rom_kind profile_load_rom_file(struct SimpleFile *f)
{
    if (!f) return ROM_KIND_ERR;
    int sz = file_size(f);
    const char *name = file_name(f);

    if (sz == (int)ROM_OS_BYTES) {
        if (stream_file_to_sdram(f, ROM_OS_PHYS_WORD, 0u, ROM_OS_BYTES) != 0 ||
            mirror_sdram_to_bram(ROM_OS_PHYS_WORD, ROM_BRAM_OS_PHYS_WORD, ROM_OS_BYTES) != 0) {
            log_printf("rom: failed loading 16K OS %s\r\n", name);
            return ROM_KIND_ERR;
        }
        s_os_loaded = 1;
        copy_name(s_os_name, name);
        log_printf("rom: loaded 16K OS %s\r\n", s_os_name);
        return ROM_KIND_OS;
    }

    if (sz == (int)ROM_OS800_BYTES) {
        /* Atari 800 10 KB OS: fill first 6 KB ($C000-$D7FF) with 0xFF and load
         * the 10 KB image at +0x1800 ($D800-$FFFF), matching EclaireXL. */
        uint32_t ap_off = fpga_aperture_seek(ROM_APERTURE, ROM_OS_PHYS_WORD);
        if (ap_off == 0xFFFFFFFFu) return ROM_KIND_ERR;
        if (fpga_aperture_fill8(ROM_APERTURE, ap_off, 0xFFu, 0x1800u) != FPGA_OK) {
            return ROM_KIND_ERR;
        }
        if (stream_file_to_sdram(f, ROM_OS_PHYS_WORD, 0x1800u, ROM_OS800_BYTES) != 0 ||
            mirror_sdram_to_bram(ROM_OS_PHYS_WORD, ROM_BRAM_OS_PHYS_WORD, ROM_OS_BYTES) != 0) {
            log_printf("rom: failed loading 10K OS %s\r\n", name);
            return ROM_KIND_ERR;
        }
        s_os_loaded = 1;
        copy_name(s_os_name, name);
        log_printf("rom: loaded 10K OS %s\r\n", s_os_name);
        return ROM_KIND_OS;
    }

    if (sz == (int)ROM_BASIC_BYTES) {
        if (stream_file_to_sdram(f, ROM_BASIC_PHYS_WORD, 0u, ROM_BASIC_BYTES) != 0 ||
            mirror_sdram_to_bram(ROM_BASIC_PHYS_WORD, ROM_BRAM_BASIC_PHYS_WORD, ROM_BASIC_BYTES) != 0) {
            log_printf("rom: failed loading 8K BASIC %s\r\n", name);
            return ROM_KIND_ERR;
        }
        s_basic_loaded = 1;
        copy_name(s_basic_name, name);
        log_printf("rom: loaded 8K BASIC %s\r\n", s_basic_name);
        return ROM_KIND_BASIC;
    }

    if (sz == (int)ROM_FREEZER_BYTES) {
        if (stream_file_to_sdram(f, ROM_FREEZER_PHYS_WORD, 0u, ROM_FREEZER_BYTES) != 0) {
            log_printf("rom: failed loading 64K Freezer %s\r\n", name);
            return ROM_KIND_ERR;
        }
        s_freezer_loaded = 1;
        s_freezer_dirty  = 1;
        copy_name(s_freezer_name, name);
        machine_set_freezer_enable(1);
        log_printf("rom: loaded 64K Freezer %s\r\n", s_freezer_name);
        return ROM_KIND_FREEZER;
    }

    log_printf("rom: unsupported size %d for %s\r\n", sz, name);
    return ROM_KIND_ERR;
}

/* ---- Flash validation & Sector 6 sub-slot helpers ---- */

static uint32_t profile_subslot_off(int profile)
{
    return (uint32_t)(profile - 1) * PROFILE_SUBSLOT_BYTES;
}

static uint32_t profile_stage_word(int profile)
{
    return ROM_STAGE_PHYS_WORD + ((uint32_t)(profile - 1) * (PROFILE_SUBSLOT_BYTES / 2u));
}

static int read_valid_profile_hdr(int profile, struct profile_flash_hdr *hdr)
{
    uint32_t base = profile_subslot_off(profile);
    if (platform_flash_read(FLASH_SLOT_PROFILES, base, hdr, sizeof(*hdr)) != 0) return -1;
    if (hdr->magic != PROFILE_MAGIC || hdr->version != PROFILE_VERSION) return -1;

    uint32_t crc = crc32_init();
    crc = crc32_update(crc, ((const uint8_t *)hdr) + 16u, sizeof(*hdr) - 16u);
    if (hdr->flags & PROF_FLAG_HAS_BASIC) {
        if (crc_flash_range(FLASH_SLOT_PROFILES, base + PROF_BASIC_OFF,
                            ROM_BASIC_BYTES, &crc) != 0) return -1;
    }
    if (hdr->flags & PROF_FLAG_HAS_OS) {
        if (crc_flash_range(FLASH_SLOT_PROFILES, base + PROF_OS_OFF,
                            ROM_OS_BYTES, &crc) != 0) return -1;
    }
    if (crc32_final(crc) != hdr->crc32) return -1;
    hdr->os_name[ROM_NAME_MAX - 1u]    = '\0';
    hdr->basic_name[ROM_NAME_MAX - 1u] = '\0';
    return 0;
}

/* Stage a single valid profile sub-slot from Sector 6 into SDRAM so it
 * survives a Sector 6 erase. Records its header flags in *flags_out. */
static int stage_profile_to_sdram(int profile, uint32_t *flags_out)
{
    struct profile_flash_hdr hdr;
    if (read_valid_profile_hdr(profile, &hdr) != 0) return 0; /* empty/invalid */

    uint32_t base = profile_subslot_off(profile);
    uint32_t sw   = profile_stage_word(profile);
    if (stream_flash_to_sdram(FLASH_SLOT_PROFILES, base, sw, FLASH_HDR_BYTES) != 0) {
        return -1;
    }
    if (hdr.flags & PROF_FLAG_HAS_BASIC) {
        if (stream_flash_to_sdram(FLASH_SLOT_PROFILES, base + PROF_BASIC_OFF,
                                  sw + (PROF_BASIC_OFF / 2u), ROM_BASIC_BYTES) != 0) {
            return -1;
        }
    }
    if (hdr.flags & PROF_FLAG_HAS_OS) {
        if (stream_flash_to_sdram(FLASH_SLOT_PROFILES, base + PROF_OS_OFF,
                                  sw + (PROF_OS_OFF / 2u), ROM_OS_BYTES) != 0) {
            return -1;
        }
    }
    *flags_out = hdr.flags;
    return 1;
}

static int restore_staged_profile_to_flash(int profile, uint32_t flags)
{
    uint32_t base = profile_subslot_off(profile);
    uint32_t sw   = profile_stage_word(profile);
    if (stream_sdram_to_flash(sw, FLASH_SLOT_PROFILES, base, FLASH_HDR_BYTES) != 0) {
        return -1;
    }
    if (flags & PROF_FLAG_HAS_BASIC) {
        if (stream_sdram_to_flash(sw + (PROF_BASIC_OFF / 2u), FLASH_SLOT_PROFILES,
                                  base + PROF_BASIC_OFF, ROM_BASIC_BYTES) != 0) {
            return -1;
        }
    }
    if (flags & PROF_FLAG_HAS_OS) {
        if (stream_sdram_to_flash(sw + (PROF_OS_OFF / 2u), FLASH_SLOT_PROFILES,
                                  base + PROF_OS_OFF, ROM_OS_BYTES) != 0) {
            return -1;
        }
    }
    return 0;
}

static int load_freezer_from_flash(void)
{
    struct freezer_flash_hdr fhdr;
    if (platform_flash_read(FLASH_SLOT_FREEZER, 0u, &fhdr, sizeof(fhdr)) != 0) return -1;
    if (fhdr.magic != FREEZER_MAGIC || fhdr.version != FREEZER_VERSION ||
        fhdr.rom_len != ROM_FREEZER_BYTES) {
        return -1;
    }
    uint32_t crc = crc32_init();
    crc = crc32_update(crc, ((const uint8_t *)&fhdr) + 16u, sizeof(fhdr) - 16u);
    if (crc_flash_range(FLASH_SLOT_FREEZER, FREEZER_DATA_OFF, ROM_FREEZER_BYTES, &crc) != 0) {
        return -1;
    }
    if (crc32_final(crc) != fhdr.crc32) return -1;

    if (stream_flash_to_sdram(FLASH_SLOT_FREEZER, FREEZER_DATA_OFF,
                              ROM_FREEZER_PHYS_WORD, ROM_FREEZER_BYTES) != 0) {
        return -1;
    }
    fhdr.name[ROM_NAME_MAX - 1u] = '\0';
    s_freezer_loaded = 1;
    s_freezer_dirty  = 0;
    copy_name(s_freezer_name, fhdr.name);
    machine_set_freezer_enable(1);
    log_printf("profile: loaded Freezer ROM (%s) from flash\r\n", s_freezer_name);
    return 0;
}

static int save_freezer_to_flash(void)
{
    struct freezer_flash_hdr fhdr;
    memset(&fhdr, 0, sizeof(fhdr));
    fhdr.magic   = FREEZER_MAGIC;
    fhdr.version = FREEZER_VERSION;
    fhdr.rom_len = ROM_FREEZER_BYTES;
    copy_name(fhdr.name, s_freezer_name[0] ? s_freezer_name : "freezer.rom");

    uint32_t crc = crc32_init();
    crc = crc32_update(crc, ((const uint8_t *)&fhdr) + 16u, sizeof(fhdr) - 16u);
    if (crc_sdram_range(ROM_FREEZER_PHYS_WORD, ROM_FREEZER_BYTES, &crc) != 0) return -1;
    fhdr.crc32 = crc32_final(crc);

    if (platform_flash_erase(FLASH_SLOT_FREEZER) != 0) return -1;
    if (platform_flash_write(FLASH_SLOT_FREEZER, 0u, &fhdr, sizeof(fhdr)) != 0) return -1;
    if (stream_sdram_to_flash(ROM_FREEZER_PHYS_WORD, FLASH_SLOT_FREEZER,
                              FREEZER_DATA_OFF, ROM_FREEZER_BYTES) != 0) {
        return -1;
    }
    s_freezer_dirty = 0;
    log_printf("profile: saved Freezer ROM (%s) to flash\r\n", fhdr.name);
    return 0;
}

/* ---- Profile flash load / save ---- */

int profile_slot_valid(int profile)
{
    if (profile < PROFILE_MIN || profile > PROFILE_MAX) return 0;
    int idx = profile - 1;
    if (s_slot_valid[idx] < 0) {
        struct profile_flash_hdr hdr;
        s_slot_valid[idx] = (read_valid_profile_hdr(profile, &hdr) == 0) ? 1 : 0;
    }
    return (s_slot_valid[idx] > 0) ? 1 : 0;
}

int profile_load_flash(int profile, int apply_video)
{
    if (profile < PROFILE_MIN || profile > PROFILE_MAX) return -1;
    int idx = profile - 1;
    uint32_t base = profile_subslot_off(profile);

    struct profile_flash_hdr hdr;
    if (read_valid_profile_hdr(profile, &hdr) != 0) {
        s_slot_valid[idx] = 0;
        if (!s_freezer_loaded) {
            (void)load_freezer_from_flash();
        }
        log_printf("profile: slot %d empty/invalid\r\n", profile);
        return -1;
    }
    s_slot_valid[idx] = 1;

    s_active_profile = profile;

    machine_set_cpu_turbo(hdr.cpu_turbo, hdr.cpu_vblank_only);
    machine_set_drive_turbo(hdr.drive_turbo);
    machine_set_system(hdr.atari800_mode, hdr.ram_select);
    machine_set_key_type(hdr.key_type);
    machine_set_fujinet_mode(hdr.fujinet_mode);
    machine_set_sound_mode(hdr.sound_mode);
    machine_set_vbxe_off(hdr.vbxe_off);
    machine_set_sio_fifo_off(hdr.sio_fifo_off);
    machine_set_freezer_off(hdr.freezer_off);
    machine_set_pokeymax_settings(hdr.pokeymax);
    if (apply_video) {
        (void)machine_apply_video(hdr.video_mode, hdr.tv_pal,
                                  hdr.scanlines, hdr.csync);
    }

    /* Stream ROMs into SDRAM + writable Block RAM AFTER any video PLL switch so
     * a PLL relock cannot disturb SDRAM contents. */
    if (hdr.flags & PROF_FLAG_HAS_BASIC) {
        if (stream_flash_to_sdram(FLASH_SLOT_PROFILES, base + PROF_BASIC_OFF,
                                  ROM_BASIC_PHYS_WORD, ROM_BASIC_BYTES) == 0) {
            (void)mirror_sdram_to_bram(ROM_BASIC_PHYS_WORD, ROM_BRAM_BASIC_PHYS_WORD,
                                       ROM_BASIC_BYTES);
            s_basic_loaded = 1;
            copy_name(s_basic_name, hdr.basic_name);
        }
    }
    if (hdr.flags & PROF_FLAG_HAS_OS) {
        if (stream_flash_to_sdram(FLASH_SLOT_PROFILES, base + PROF_OS_OFF,
                                  ROM_OS_PHYS_WORD, ROM_OS_BYTES) == 0) {
            (void)mirror_sdram_to_bram(ROM_OS_PHYS_WORD, ROM_BRAM_OS_PHYS_WORD,
                                       ROM_OS_BYTES);
            s_os_loaded = 1;
            copy_name(s_os_name, hdr.os_name);
        }
    }
    (void)load_freezer_from_flash();

    log_printf("profile: loaded P%d (flags=%02X kbd=%s video=%s/%s fn=%s)\r\n",
               profile, (unsigned)hdr.flags,
               machine_key_type_str(machine_get_key_type()),
               machine_video_mode_str(hdr.video_mode),
               machine_tv_standard_str(hdr.tv_pal),
               machine_fujinet_mode_str(machine_get_fujinet_mode()));
    return 0;
}

int profile_save_flash(int profile)
{
    if (profile < PROFILE_MIN || profile > PROFILE_MAX) return -1;
    int idx = profile - 1;
    uint32_t base = profile_subslot_off(profile);

    /* Preserve any ROMs already stored in this profile sub-slot if the user
     * hasn't loaded a replacement into SDRAM yet. */
    struct profile_flash_hdr prev;
    int prev_valid = (read_valid_profile_hdr(profile, &prev) == 0);
    int save_basic = s_basic_loaded;
    int save_os    = s_os_loaded;
    char basic_nm[ROM_NAME_MAX];
    char os_nm[ROM_NAME_MAX];
    copy_name(basic_nm, s_basic_name);
    copy_name(os_nm, s_os_name);

    if (!save_basic && prev_valid && (prev.flags & PROF_FLAG_HAS_BASIC)) {
        if (stream_flash_to_sdram(FLASH_SLOT_PROFILES, base + PROF_BASIC_OFF,
                                  ROM_BASIC_PHYS_WORD, ROM_BASIC_BYTES) == 0) {
            save_basic = 1;
            copy_name(basic_nm, prev.basic_name);
        }
    }
    if (!save_os && prev_valid && (prev.flags & PROF_FLAG_HAS_OS)) {
        if (stream_flash_to_sdram(FLASH_SLOT_PROFILES, base + PROF_OS_OFF,
                                  ROM_OS_PHYS_WORD, ROM_OS_BYTES) == 0) {
            save_os = 1;
            copy_name(os_nm, prev.os_name);
        }
    }

    struct profile_flash_hdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic           = PROFILE_MAGIC;
    hdr.version         = PROFILE_VERSION;
    hdr.flags           = (save_basic ? PROF_FLAG_HAS_BASIC : 0u) |
                          (save_os    ? PROF_FLAG_HAS_OS    : 0u);
    hdr.cpu_turbo       = machine_get_cpu_turbo();
    hdr.cpu_vblank_only = (uint8_t)(machine_get_cpu_vblank_only() ? 1u : 0u);
    hdr.drive_turbo     = machine_get_drive_turbo();
    hdr.atari800_mode   = (uint8_t)(machine_get_atari800_mode() ? 1u : 0u);
    hdr.ram_select      = machine_get_ram_select();
    hdr.key_type        = machine_get_key_type();
    hdr.video_mode      = machine_get_video_mode();
    hdr.tv_pal          = (uint8_t)(machine_get_tv_pal() ? 1u : 0u);
    hdr.scanlines       = (uint8_t)(machine_get_scanlines() ? 1u : 0u);
    hdr.csync           = (uint8_t)(machine_get_csync() ? 1u : 0u);
    hdr.fujinet_mode    = machine_get_fujinet_mode();
    hdr.sound_mode      = machine_get_sound_mode();
    hdr.vbxe_off        = (uint8_t)(machine_get_vbxe_off() ? 1u : 0u);
    hdr.sio_fifo_off    = (uint8_t)(machine_get_sio_fifo_off() ? 1u : 0u);
    hdr.freezer_off     = (uint8_t)(machine_get_freezer_off() ? 1u : 0u);
    machine_get_pokeymax_settings(hdr.pokeymax);
    copy_name(hdr.basic_name, basic_nm);
    copy_name(hdr.os_name, os_nm);

    uint32_t crc = crc32_init();
    crc = crc32_update(crc, ((const uint8_t *)&hdr) + 16u, sizeof(hdr) - 16u);
    if (save_basic && crc_sdram_range(ROM_BASIC_PHYS_WORD, ROM_BASIC_BYTES, &crc) != 0) {
        return -1;
    }
    if (save_os && crc_sdram_range(ROM_OS_PHYS_WORD, ROM_OS_BYTES, &crc) != 0) {
        return -1;
    }
    hdr.crc32 = crc32_final(crc);

    /* Profiles 1..4 share Sector 6 (128 KB): stage the other 3 valid profiles
     * into FPGA SDRAM before erasing Sector 6, then write all 4 back. */
    uint8_t  staged[PROFILE_COUNT];
    uint32_t staged_flags[PROFILE_COUNT];
    memset(staged, 0, sizeof(staged));
    memset(staged_flags, 0, sizeof(staged_flags));
    for (int p = PROFILE_MIN; p <= PROFILE_MAX; p++) {
        if (p == profile) continue;
        int rc = stage_profile_to_sdram(p, &staged_flags[p - 1]);
        if (rc < 0) return -1;
        if (rc > 0) staged[p - 1] = 1u;
    }

    profile_invalidate_slot_cache();
    if (platform_flash_erase(FLASH_SLOT_PROFILES) != 0) return -1;

    /* Program the updated profile */
    if (platform_flash_write(FLASH_SLOT_PROFILES, base, &hdr, sizeof(hdr)) != 0) return -1;
    if (save_basic && stream_sdram_to_flash(ROM_BASIC_PHYS_WORD, FLASH_SLOT_PROFILES,
                                            base + PROF_BASIC_OFF, ROM_BASIC_BYTES) != 0) {
        return -1;
    }
    if (save_os && stream_sdram_to_flash(ROM_OS_PHYS_WORD, FLASH_SLOT_PROFILES,
                                         base + PROF_OS_OFF, ROM_OS_BYTES) != 0) {
        return -1;
    }
    s_slot_valid[idx] = 1;

    /* Restore sibling profiles from SDRAM */
    for (int p = PROFILE_MIN; p <= PROFILE_MAX; p++) {
        if (p == profile) continue;
        if (staged[p - 1]) {
            if (restore_staged_profile_to_flash(p, staged_flags[p - 1]) != 0) return -1;
            s_slot_valid[p - 1] = 1;
        } else {
            s_slot_valid[p - 1] = 0;
        }
    }

    if (s_freezer_loaded && s_freezer_dirty) {
        (void)save_freezer_to_flash();
    }

    s_active_profile = profile;
    log_printf("profile: saved P%d to flash (flags=%02X)\r\n",
               profile, (unsigned)hdr.flags);
    return 0;
}

/* ---- SD-card /TONNERE.CFG and ROM override ---- */

static int parse_video_mode(const char *val)
{
    if (ci_eq(val, "rgb"))        return VIDEO_MODE_RGB;
    if (ci_eq(val, "scandouble")) return VIDEO_MODE_SCANDOUBLE;
    if (ci_eq(val, "svideo"))     return VIDEO_MODE_SVIDEO;
    if (ci_eq(val, "hdmi"))       return VIDEO_MODE_HDMI;
    if (ci_eq(val, "dvi"))        return VIDEO_MODE_DVI;
    if (ci_eq(val, "vga"))        return VIDEO_MODE_VGA;
    if (ci_eq(val, "composite"))  return VIDEO_MODE_COMPOSITE;
    return atoi(val);
}

static int parse_off(const char *val)
{
    return ci_eq(val, "off") || ci_eq(val, "0");
}

static int parse_cfg_line(char *line, int *video_dirty,
                          uint8_t *v_mode, int *v_pal, int *v_scan, int *v_csync)
{
    char *s = trim_ws(line);
    if (*s == '\0' || *s == '#' || *s == ';') return 0;

    char *eq = strchr(s, '=');
    if (!eq) return 0;
    *eq = '\0';
    char *key = trim_ws(s);
    char *val = trim_ws(eq + 1);
    if (*key == '\0' || *val == '\0') return 0;

    if (ci_eq(key, "profile")) {
        int p = atoi(val);
        if (p >= PROFILE_MIN && p <= PROFILE_MAX) {
            (void)profile_load_flash(p, 0);
            *v_mode  = machine_get_video_mode();
            *v_pal   = machine_get_tv_pal();
            *v_scan  = machine_get_scanlines();
            *v_csync = machine_get_csync();
            *video_dirty = 1;
        }
        return 1;
    }
    if (ci_eq(key, "cpu_turbo")) {
        machine_set_cpu_turbo((uint8_t)atoi(val), machine_get_cpu_vblank_only());
        return 1;
    }
    if (ci_eq(key, "cpu_vblank")) {
        machine_set_cpu_turbo(machine_get_cpu_turbo(), atoi(val) != 0);
        return 1;
    }
    if (ci_eq(key, "drive_turbo")) {
        machine_set_drive_turbo((uint8_t)atoi(val));
        return 1;
    }
    if (ci_eq(key, "system")) {
        int a800 = (ci_eq(val, "800") || ci_eq(val, "400/800") || atoi(val) != 0);
        machine_set_system(a800, machine_get_ram_select());
        return 1;
    }
    if (ci_eq(key, "ram")) {
        machine_set_system(machine_get_atari800_mode(), (uint8_t)atoi(val));
        return 1;
    }
    if (ci_eq(key, "keyboard")) {
        uint8_t kt = (ci_eq(val, "ansi") || atoi(val) == 1) ? KEY_TYPE_ANSI : KEY_TYPE_ISO;
        machine_set_key_type(kt);
        return 1;
    }
    if (ci_eq(key, "video")) {
        int vm = parse_video_mode(val);
        if (vm >= 0 && vm <= VIDEO_MODE_MAX) {
            *v_mode = (uint8_t)vm;
            *video_dirty = 1;
        }
        return 1;
    }
    if (ci_eq(key, "tv")) {
        int pal = (ci_eq(val, "pal") || (!ci_eq(val, "ntsc") && atoi(val) != 0));
        *v_pal = pal;
        *video_dirty = 1;
        return 1;
    }
    if (ci_eq(key, "scanlines")) {
        *v_scan = (atoi(val) != 0);
        *video_dirty = 1;
        return 1;
    }
    if (ci_eq(key, "csync")) {
        *v_csync = (atoi(val) != 0);
        *video_dirty = 1;
        return 1;
    }
    if (ci_eq(key, "fujinet")) {
        uint8_t fm = FUJINET_MODE_ON;
        if (ci_eq(val, "nodisk") || atoi(val) == 1)      fm = FUJINET_MODE_NODISK;
        else if (ci_eq(val, "off") || atoi(val) == 2)    fm = FUJINET_MODE_OFF;
        machine_set_fujinet_mode(fm);
        return 1;
    }
    if (ci_eq(key, "sound")) {
        uint8_t sm = SOUND_MODE_POKEYMAX;
        if (ci_eq(val, "stereo") || atoi(val) == 1)      sm = SOUND_MODE_STEREO;
        else if (ci_eq(val, "mono") || atoi(val) == 2)   sm = SOUND_MODE_MONO;
        machine_set_sound_mode(sm);
        return 1;
    }
    if (ci_eq(key, "vbxe")) {
        machine_set_vbxe_off(parse_off(val));
        return 1;
    }
    if (ci_eq(key, "sio_fifo")) {
        machine_set_sio_fifo_off(parse_off(val));
        return 1;
    }
    if (ci_eq(key, "freezer")) {
        machine_set_freezer_off(parse_off(val));
        return 1;
    }
    if (ci_eq(key, "pokeymax")) {   /* two words in hex, or "default" */
        uint32_t words[2] = { 0u, 0u };
        if (!ci_eq(val, "default")) {
            char *end;
            words[0] = (uint32_t)strtoul(val, &end, 16);
            if (end == val) return 0;
            val = end;
            words[1] = (uint32_t)strtoul(val, &end, 16);
            if (end == val) return 0;
        }
        machine_set_pokeymax_settings(words);
        return 1;
    }
    return 0;
}

static enum profile_rom_kind try_load_sd_rom(struct SimpleFile *f,
                                             const char *p1, const char *p2)
{
    const char *paths[2] = { p1, p2 };
    for (int i = 0; i < 2; i++) {
        if (!paths[i]) continue;
        file_init(f);
        if (file_open_name(paths[i], f) == SimpleFile_OK) {
            enum profile_rom_kind kind = profile_load_rom_file(f);
            file_close(f);
            if (kind != ROM_KIND_ERR) return kind;
        }
    }
    return ROM_KIND_ERR;
}

unsigned profile_load_sd(int apply_video)
{
    if (!sd_media_is_mounted()) return 0u;
    struct SimpleFile *f = prof_file_handle();
    if (!f) return 0u;

    unsigned loaded = 0u;

    /* 1. Optional plain-text settings override (/TONNERE.CFG). Read into its
     * own buffer because a `profile=N` line invokes profile_load_flash(),
     * which streams ROMs through s_chunk. */
    file_init(f);
    if (file_open_name("/TONNERE.CFG", f) == SimpleFile_OK) {
        char cfg_buf[512];
        int got = 0;
        if (file_read(f, cfg_buf, (int)(sizeof(cfg_buf) - 1u), &got) == SimpleFile_OK && got > 0) {
            cfg_buf[got] = '\0';
            int video_dirty = 0;
            uint8_t v_mode = machine_get_video_mode();
            int v_pal   = machine_get_tv_pal();
            int v_scan  = machine_get_scanlines();
            int v_csync = machine_get_csync();

            char *p = cfg_buf;
            while (*p) {
                char *nl = strchr(p, '\n');
                if (nl) *nl = '\0';
                if (parse_cfg_line(p, &video_dirty, &v_mode, &v_pal, &v_scan, &v_csync)) {
                    loaded |= PROF_SD_SETTINGS;
                }
                if (!nl) break;
                p = nl + 1;
            }
            if (video_dirty && apply_video) {
                (void)machine_apply_video(v_mode, v_pal, v_scan, v_csync);
            }
            if (loaded & PROF_SD_SETTINGS) {
                log_puts("profile: applied /TONNERE.CFG overrides\r\n");
            }
        }
        file_close(f);
    }

    /* 2. Optional ROM overrides in /roms/ (matching EclaireXL) or root / */
    if (try_load_sd_rom(f, "/roms/ataribas.rom", "/ataribas.rom") == ROM_KIND_BASIC) {
        loaded |= PROF_SD_ROMS;
    }
    if (try_load_sd_rom(f, "/roms/atarixl.rom", "/atarixl.rom") == ROM_KIND_OS) {
        loaded |= PROF_SD_ROMS;
    }
    if (try_load_sd_rom(f, "/roms/freezer.rom", "/freezer.rom") == ROM_KIND_FREEZER) {
        s_freezer_dirty = 0; /* SD override shouldn't silently reflash Sector 7 unless explicit */
        loaded |= PROF_SD_FREEZER;
    }

    return loaded;
}

int profile_save_sd(void)
{
    static const char *const k_sound_cfg[] = { "pokeymax", "stereo", "mono" };
    if (!sd_media_is_mounted()) return -1;
    struct SimpleFile *f = prof_file_handle();
    if (!f) return -1;

    uint32_t pm[2];
    char pm_str[20] = "default";
    machine_get_pokeymax_settings(pm);
    if (pm[0] != 0u || pm[1] != 0u) {
        (void)snprintf(pm_str, sizeof(pm_str), "%08lX %08lX", (unsigned long)pm[0], (unsigned long)pm[1]);
    }

    int n = snprintf((char *)s_chunk, sizeof(s_chunk),
                     "# TonnereXL settings override\r\n"
                     "profile=%d\r\n"
                     "cpu_turbo=%u\r\n"
                     "cpu_vblank=%d\r\n"
                     "drive_turbo=%u\r\n"
                     "system=%s\r\n"
                     "ram=%u\r\n"
                     "keyboard=%s\r\n"
                     "video=%s\r\n"
                     "tv=%s\r\n"
                     "scanlines=%d\r\n"
                     "csync=%d\r\n"
                     "fujinet=%s\r\n"
                     "sound=%s\r\n"
                     "vbxe=%s\r\n"
                     "sio_fifo=%s\r\n"
                     "freezer=%s\r\n"
                     "pokeymax=%s\r\n",
                     s_active_profile,
                     (unsigned)machine_get_cpu_turbo(),
                     machine_get_cpu_vblank_only() ? 1 : 0,
                     (unsigned)machine_get_drive_turbo(),
                     machine_get_atari800_mode() ? "800" : "xl",
                     (unsigned)machine_get_ram_select(),
                     machine_key_type_str(machine_get_key_type()),
                     machine_video_mode_str(machine_get_video_mode()),
                     machine_tv_standard_str(machine_get_tv_pal()),
                     machine_get_scanlines() ? 1 : 0,
                     machine_get_csync() ? 1 : 0,
                     machine_fujinet_mode_str(machine_get_fujinet_mode()),
                     k_sound_cfg[machine_get_sound_mode()],
                     machine_get_vbxe_off() ? "off" : "on",
                     machine_get_sio_fifo_off() ? "off" : "on",
                     machine_get_freezer_off() ? "off" : "on",
                     pm_str);
    if (n <= 0 || (size_t)n >= sizeof(s_chunk)) return -1;

    file_init(f);
    if (file_create("/TONNERE.CFG", f) != SimpleFile_OK) {
        log_puts("profile: failed to create /TONNERE.CFG\r\n");
        return -1;
    }
    int written = 0;
    enum SimpleFileStatus st = file_write(f, s_chunk, n, &written);
    file_write_flush();
    file_close(f);
    if (st != SimpleFile_OK || written != n) {
        log_puts("profile: failed writing /TONNERE.CFG\r\n");
        return -1;
    }
    log_puts("profile: saved /TONNERE.CFG\r\n");
    return 0;
}

/* ---- Single-file 640 KB ROM/profile pack flasher (PROFILES.BIN) ---- */

static int file_read_exact_at(struct SimpleFile *f, uint32_t off, void *dst, uint32_t len)
{
    if (file_seek(f, (int)off) != SimpleFile_OK) return -1;
    uint8_t *p = (uint8_t *)dst;
    uint32_t done = 0u;
    while (done < len) {
        int got = 0;
        if (file_read(f, p + done, (int)(len - done), &got) != SimpleFile_OK || got <= 0) {
            return -1;
        }
        done += (uint32_t)got;
    }
    return 0;
}

static int crc_file_range(struct SimpleFile *f, uint32_t off, uint32_t len, uint32_t *crc)
{
    if (file_seek(f, (int)off) != SimpleFile_OK) return -1;
    uint32_t done = 0u;
    while (done < len) {
        uint32_t n = len - done;
        if (n > ROM_CHUNK_BYTES) n = ROM_CHUNK_BYTES;
        int got = 0;
        if (file_read(f, s_chunk, (int)n, &got) != SimpleFile_OK || (uint32_t)got != n) {
            return -1;
        }
        *crc = crc32_update(*crc, s_chunk, n);
        done += n;
    }
    return 0;
}

static int stream_file_to_flash(struct SimpleFile *f, uint32_t file_off,
                                int slot, uint32_t flash_off, uint32_t len)
{
    if (file_seek(f, (int)file_off) != SimpleFile_OK) return -1;
    uint32_t done = 0u;
    while (done < len) {
        uint32_t n = len - done;
        if (n > ROM_CHUNK_BYTES) n = ROM_CHUNK_BYTES;
        int got = 0;
        if (file_read(f, s_chunk, (int)n, &got) != SimpleFile_OK || (uint32_t)got != n) {
            return -1;
        }
        if (platform_flash_write(slot, flash_off + done, s_chunk, n) != 0) {
            return -1;
        }
        done += n;
    }
    return 0;
}

int profile_flash_pack_file(struct SimpleFile *f)
{
    if (!f) return -1;
    if ((uint32_t)file_size(f) != PROFILE_PACK_BYTES) {
        log_printf("profile: pack wrong size %d (expected %u)\r\n",
                   file_size(f), (unsigned)PROFILE_PACK_BYTES);
        return -1;
    }

    uint8_t  prof_present[PROFILE_COUNT];
    uint32_t prof_flags[PROFILE_COUNT];
    int      any_prof = 0;
    int      freezer_present = 0;
    memset(prof_present, 0, sizeof(prof_present));
    memset(prof_flags, 0, sizeof(prof_flags));

    /* Pass 1: verify EVERY non-empty profile sub-slot (0x00000..0x1FFFF) and
     * Freezer slot (0x20000..0x3FFFF) BEFORE erasing any STM32 flash sector. */
    for (int p = PROFILE_MIN; p <= PROFILE_MAX; p++) {
        uint32_t base = profile_subslot_off(p);
        uint8_t hdr_raw[FLASH_HDR_BYTES];
        if (file_read_exact_at(f, base, hdr_raw, FLASH_HDR_BYTES) != 0) return -1;

        uint32_t magic = 0u;
        memcpy(&magic, hdr_raw, 4u);
        if (magic == 0xFFFFFFFFu) {
            continue; /* blank sub-slot: preserve existing flash profile */
        }

        struct profile_flash_hdr phdr;
        memcpy(&phdr, hdr_raw, sizeof(phdr));
        if (phdr.magic != PROFILE_MAGIC || phdr.version != PROFILE_VERSION) {
            log_printf("profile: pack bad P%d header magic=%08lX\r\n",
                       p, (unsigned long)phdr.magic);
            return -1;
        }
        uint32_t crc = crc32_init();
        crc = crc32_update(crc, hdr_raw + 16u, FLASH_HDR_BYTES - 16u);
        if (phdr.flags & PROF_FLAG_HAS_BASIC) {
            if (crc_file_range(f, base + PROF_BASIC_OFF, ROM_BASIC_BYTES, &crc) != 0) {
                return -1;
            }
        }
        if (phdr.flags & PROF_FLAG_HAS_OS) {
            if (crc_file_range(f, base + PROF_OS_OFF, ROM_OS_BYTES, &crc) != 0) {
                return -1;
            }
        }
        if (crc32_final(crc) != phdr.crc32) {
            log_printf("profile: pack P%d CRC mismatch\r\n", p);
            return -1;
        }
        prof_present[p - 1] = 1u;
        prof_flags[p - 1]   = phdr.flags;
        any_prof = 1;
    }

    {
        uint32_t base = PROFILE_PACK_FREEZER_OFF;
        uint8_t hdr_raw[FLASH_HDR_BYTES];
        if (file_read_exact_at(f, base, hdr_raw, FLASH_HDR_BYTES) != 0) return -1;

        uint32_t magic = 0u;
        memcpy(&magic, hdr_raw, 4u);
        if (magic != 0xFFFFFFFFu) {
            struct freezer_flash_hdr fhdr;
            memcpy(&fhdr, hdr_raw, sizeof(fhdr));
            if (fhdr.magic != FREEZER_MAGIC || fhdr.version != FREEZER_VERSION ||
                fhdr.rom_len != ROM_FREEZER_BYTES) {
                log_printf("profile: pack bad freezer header magic=%08lX\r\n",
                           (unsigned long)fhdr.magic);
                return -1;
            }
            uint32_t crc = crc32_init();
            crc = crc32_update(crc, hdr_raw + 16u, FLASH_HDR_BYTES - 16u);
            if (crc_file_range(f, base + FREEZER_DATA_OFF, ROM_FREEZER_BYTES, &crc) != 0) {
                return -1;
            }
            if (crc32_final(crc) != fhdr.crc32) {
                log_puts("profile: pack freezer CRC mismatch\r\n");
                return -1;
            }
            freezer_present = 1;
        }
    }

    /* Pass 2: erase and program only verified non-empty slots. For Sector 6
     * (Profiles 1..4), stage any untouched existing profiles to SDRAM first. */
    int flashed = 0;
    if (any_prof) {
        uint8_t  staged[PROFILE_COUNT];
        uint32_t staged_flags[PROFILE_COUNT];
        memset(staged, 0, sizeof(staged));
        memset(staged_flags, 0, sizeof(staged_flags));

        for (int p = PROFILE_MIN; p <= PROFILE_MAX; p++) {
            if (prof_present[p - 1]) continue;
            int rc = stage_profile_to_sdram(p, &staged_flags[p - 1]);
            if (rc < 0) return -1;
            if (rc > 0) staged[p - 1] = 1u;
        }

        profile_invalidate_slot_cache();
        if (platform_flash_erase(FLASH_SLOT_PROFILES) != 0) {
            log_puts("profile: pack erase failed on profiles sector\r\n");
            return -1;
        }

        for (int p = PROFILE_MIN; p <= PROFILE_MAX; p++) {
            uint32_t base = profile_subslot_off(p);
            if (prof_present[p - 1]) {
                if (stream_file_to_flash(f, base, FLASH_SLOT_PROFILES,
                                         base, FLASH_HDR_BYTES) != 0) {
                    return -1;
                }
                if (prof_flags[p - 1] & PROF_FLAG_HAS_BASIC) {
                    if (stream_file_to_flash(f, base + PROF_BASIC_OFF,
                                             FLASH_SLOT_PROFILES,
                                             base + PROF_BASIC_OFF,
                                             ROM_BASIC_BYTES) != 0) {
                        return -1;
                    }
                }
                if (prof_flags[p - 1] & PROF_FLAG_HAS_OS) {
                    if (stream_file_to_flash(f, base + PROF_OS_OFF,
                                             FLASH_SLOT_PROFILES,
                                             base + PROF_OS_OFF,
                                             ROM_OS_BYTES) != 0) {
                        return -1;
                    }
                }
                s_slot_valid[p - 1] = 1;
                flashed++;
            } else if (staged[p - 1]) {
                if (restore_staged_profile_to_flash(p, staged_flags[p - 1]) != 0) {
                    return -1;
                }
                s_slot_valid[p - 1] = 1;
            } else {
                s_slot_valid[p - 1] = 0;
            }
        }
    }

    if (freezer_present) {
        uint32_t base = PROFILE_PACK_FREEZER_OFF;
        if (platform_flash_erase(FLASH_SLOT_FREEZER) != 0) {
            log_puts("profile: pack erase failed on freezer sector\r\n");
            return -1;
        }
        if (stream_file_to_flash(f, base, FLASH_SLOT_FREEZER,
                                 0u, FLASH_HDR_BYTES) != 0) {
            return -1;
        }
        if (stream_file_to_flash(f, base + FREEZER_DATA_OFF, FLASH_SLOT_FREEZER,
                                 FREEZER_DATA_OFF, ROM_FREEZER_BYTES) != 0) {
            return -1;
        }
        s_freezer_loaded = 0;
        s_freezer_dirty  = 0;
        flashed++;
    }

    log_printf("profile: flashed %d slot(s) from pack\r\n", flashed);
    return flashed;
}
