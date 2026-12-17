/*
 * freeze.c — streaming freeze/snapshot service (see freeze.h).
 *
 * One 512-byte page and one 128-byte header are the only storage this needs;
 * the payload never exists in one piece. That is what makes the service fit on
 * the target, and what makes it testable: a test can watch page N land where
 * page N belongs.
 *
 * Direction convention: "capture" reads the Atari side and writes the
 * destination; "restore" reads the destination and writes the Atari side.
 */
#include "freeze.h"
#include "fpga_bus.h"
#include "logger.h"
#include "simplefile.h"
#include "simpledir.h"   /* file_open_name() lives here in the reference headers */
#include <string.h>

/* The two RAM segments — $D000-$D7FF is skipped because it is I/O, not RAM.
 * Both lengths are whole multiples of the staging page. */
#define SEG_COUNT 2
static const uint32_t SEG_ATARI[SEG_COUNT] = {0x0000u, 0xD800u};
static const uint32_t SEG_LEN[SEG_COUNT]   = {0xD000u, 0x2800u};

#define GTIA_BASE   0xD000u
#define POKEY_BASE  0xD200u
#define PIA_PORTB   0xD301u
#define ANTIC_BASE  0xD400u
#define GTIA_REGS   32u
#define POKEY_REGS  32u   /* POKEY1 + POKEY2 mirror, as the reference */
#define ANTIC_REGS  16u

/* Header field offsets, mirrored in freeze.h. */
#define H_MAGIC    0
#define H_VERSION  4
#define H_PAYLOAD  8
#define H_GTIA     12
#define H_POKEY    44
#define H_ANTIC    76
#define H_PORTB    92
#define H_CPU      96

/* ULONG-aligned: FileX's error-checked API rejects a misaligned buffer with
 * FX_PTR_ERROR, and a plain uint8_t array has no such guarantee. */
static _Alignas(8) uint8_t s_page[FREEZE_CHUNK_BYTES];
static _Alignas(8) uint8_t s_hdr[FREEZE_HEADER_BYTES];
static uint32_t s_bytes;
static int      s_err;

/* struct SimpleFile is opaque here and sized by file_struct_size(); it holds a
 * whole FX_FILE plus two paths, so 512 was too small (the runtime check below
 * is what catches that, not luck). Keep a generous slot and refuse to use it if
 * the adapter ever outgrows it. */
#define FREEZE_FILE_SLOT 1024
static _Alignas(8) uint8_t s_file_slot[FREEZE_FILE_SLOT];

/* ---- destination: FPGA SDRAM store or a file ---- */
typedef struct {
    struct SimpleFile *f;   /* non-NULL -> file destination */
    int aperture;           /* else aperture destination */
    uint32_t off;           /* running window byte offset */
} dest_t;

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int dest_open_store(dest_t *d, uint32_t phys_word, int aperture) {
    uint32_t off = fpga_aperture_seek(aperture, phys_word);
    if (off == 0xFFFFFFFFu) { s_err = (int)FPGA_ERR_RANGE; return -1; }
    d->f = 0; d->aperture = aperture; d->off = off;
    return 0;
}

static int dest_open_file(dest_t *d, const char *path, int for_write) {
    if (file_struct_size() > FREEZE_FILE_SLOT) { s_err = -1; return -1; }
    d->f = (struct SimpleFile *)s_file_slot;
    file_init(d->f);
    enum SimpleFileStatus st = for_write ? file_create(path, d->f)
                                        : file_open_name(path, d->f);
    if (st != SimpleFile_OK) { s_err = -1; d->f = 0; return -1; }
    if (for_write && file_readonly(d->f)) {   /* WP flipped between calls */
        file_close(d->f); s_err = -1; d->f = 0; return -1;
    }
    d->aperture = 0; d->off = 0;
    return 0;
}

static int dest_write(dest_t *d, const uint8_t *buf, size_t n) {
    if (d->f) {
        int written = 0;
        if (file_write(d->f, (void *)buf, (int)n, &written) != SimpleFile_OK ||
            written != (int)n) { s_err = -1; return -1; }
        return 0;
    }
    fpga_status_t st = fpga_aperture_write(d->aperture, d->off, buf, n);
    if (st != FPGA_OK) { s_err = (int)st; return -1; }
    d->off += (uint32_t)n;
    return 0;
}

static int dest_read(dest_t *d, uint8_t *buf, size_t n) {
    if (d->f) {
        int got = 0;
        if (file_read(d->f, buf, (int)n, &got) != SimpleFile_OK || got != (int)n) {
            s_err = -1; return -1;      /* short read = truncated or foreign image */
        }
        return 0;
    }
    fpga_status_t st = fpga_aperture_read(d->aperture, d->off, buf, n);
    if (st != FPGA_OK) { s_err = (int)st; return -1; }
    d->off += (uint32_t)n;
    return 0;
}

/* ---- chip mirror ---- */
static void mirror_read(uint8_t *hdr) {
    /* The mirror slot is the readable copy of what the 6502 last wrote. Reading
     * the live window instead would strobe real hardware — a read of a
     * write-only register like $D01A has side effects — which is the bug class
     * this whole path exists to avoid. */
    for (uint32_t i = 0; i < GTIA_REGS; i++) {
        uint8_t v = 0;
        fpga_atari_mirror_read8(GTIA_BASE + i, &v);
        hdr[H_GTIA + i] = v;
    }
    for (uint32_t i = 0; i < POKEY_REGS; i++) {
        uint8_t v = 0;
        fpga_atari_mirror_read8(POKEY_BASE + i, &v);
        hdr[H_POKEY + i] = v;
    }
    for (uint32_t i = 0; i < ANTIC_REGS; i++) {
        uint8_t v = 0;
        fpga_atari_mirror_read8(ANTIC_BASE + i, &v);
        hdr[H_ANTIC + i] = v;
    }
    uint8_t portb = 0xFFu;
    fpga_atari_read8(PIA_PORTB, &portb);
    hdr[H_PORTB] = portb;
    /* hdr[H_CPU..] stays zero: no interface for 6502 regs yet. */
}

static void mirror_write(const uint8_t *hdr) {
    /* Byte writes on purpose: a halfword write to $D01A would also hit $D01B. */
    for (uint32_t i = 0; i < GTIA_REGS; i++)
        fpga_atari_write8(GTIA_BASE + i, hdr[H_GTIA + i]);
    for (uint32_t i = 0; i < POKEY_REGS; i++)
        fpga_atari_write8(POKEY_BASE + i, hdr[H_POKEY + i]);
    for (uint32_t i = 0; i < ANTIC_REGS; i++)
        fpga_atari_write8(ANTIC_BASE + i, hdr[H_ANTIC + i]);
    fpga_atari_write8(PIA_PORTB, hdr[H_PORTB]);
}

/* ---- capture / restore ---- */
static int capture_core(dest_t *d) {
    s_bytes = 0; s_err = 0;
    memset(s_hdr, 0, sizeof s_hdr);
    put32(&s_hdr[H_MAGIC], FREEZE_MAGIC);
    put32(&s_hdr[H_VERSION], FREEZE_VERSION);
    put32(&s_hdr[H_PAYLOAD], FREEZE_RAM_PAYLOAD);
    mirror_read(s_hdr);
    log_printf("freeze cap: portb=%02X dmactl=%02X dlist=%02X%02X chbase=%02X nmien=%02X colbk=%02X pf2=%02X\r\n",
               s_hdr[H_PORTB], s_hdr[H_ANTIC + 0], s_hdr[H_ANTIC + 3], s_hdr[H_ANTIC + 2],
               s_hdr[H_ANTIC + 9], s_hdr[H_ANTIC + 14], s_hdr[H_GTIA + 0x1A], s_hdr[H_GTIA + 0x18]);
    if (dest_write(d, s_hdr, sizeof s_hdr) != 0) return -1;
    s_bytes += FREEZE_HEADER_BYTES;

    /* Map base RAM + OS ROM before copying the 64 KB window (reference a800/freeze.c). */
    fpga_atari_write8(PIA_PORTB, 0xFFu);

    for (int s = 0; s < SEG_COUNT; s++) {
        for (uint32_t i = 0; i < SEG_LEN[s]; i += FREEZE_CHUNK_BYTES) {
            fpga_status_t st = fpga_atari_read(SEG_ATARI[s] + i, s_page, FREEZE_CHUNK_BYTES);
            if (st != FPGA_OK) { s_err = (int)st; return -1; }
            if (dest_write(d, s_page, FREEZE_CHUNK_BYTES) != 0) return -1;
            s_bytes += FREEZE_CHUNK_BYTES;
        }
    }
    return 0;
}

static int restore_core(dest_t *d) {
    s_bytes = 0; s_err = 0;
    if (dest_read(d, s_hdr, sizeof s_hdr) != 0) return -1;
    s_bytes += FREEZE_HEADER_BYTES;
    if (get32(&s_hdr[H_MAGIC]) != FREEZE_MAGIC ||
        get32(&s_hdr[H_VERSION]) != FREEZE_VERSION ||
        get32(&s_hdr[H_PAYLOAD]) != FREEZE_RAM_PAYLOAD) {
        log_printf("freeze rst: bad hdr magic=%08lX ver=%lu len=%lu\r\n",
                   (unsigned long)get32(&s_hdr[H_MAGIC]),
                   (unsigned long)get32(&s_hdr[H_VERSION]),
                   (unsigned long)get32(&s_hdr[H_PAYLOAD]));
        s_err = -1;      /* not our image, or a newer format: refuse, don't guess */
        return -1;
    }
    log_printf("freeze rst: portb=%02X dmactl=%02X dlist=%02X%02X chbase=%02X nmien=%02X colbk=%02X pf2=%02X\r\n",
               s_hdr[H_PORTB], s_hdr[H_ANTIC + 0], s_hdr[H_ANTIC + 3], s_hdr[H_ANTIC + 2],
               s_hdr[H_ANTIC + 9], s_hdr[H_ANTIC + 14], s_hdr[H_GTIA + 0x1A], s_hdr[H_GTIA + 0x18]);
    /* Match capture's PORTB=0xFF mapping while restoring RAM, then restore PORTB last. */
    fpga_atari_write8(PIA_PORTB, 0xFFu);

    for (int s = 0; s < SEG_COUNT; s++) {
        for (uint32_t i = 0; i < SEG_LEN[s]; i += FREEZE_CHUNK_BYTES) {
            if (dest_read(d, s_page, FREEZE_CHUNK_BYTES) != 0) return -1;
            fpga_status_t st = fpga_atari_write(SEG_ATARI[s] + i, s_page, FREEZE_CHUNK_BYTES);
            if (st != FPGA_OK) { s_err = (int)st; return -1; }
            s_bytes += FREEZE_CHUNK_BYTES;
        }
    }
    mirror_write(s_hdr);
    return 0;
}

int freeze_capture_to_store(uint32_t phys_word, int aperture) {
    dest_t d;
    if (dest_open_store(&d, phys_word, aperture) != 0) return -1;
    return capture_core(&d);
}
int freeze_restore_from_store(uint32_t phys_word, int aperture) {
    dest_t d;
    if (dest_open_store(&d, phys_word, aperture) != 0) return -1;
    return restore_core(&d);
}
int freeze_save(const char *path) {
    dest_t d;
    if (dest_open_file(&d, path, 1) != 0) return -1;
    int rc = capture_core(&d);
    file_write_flush();
    file_close(d.f); d.f = 0;
    return rc;
}
int freeze_load(const char *path) {
    dest_t d;
    if (dest_open_file(&d, path, 0) != 0) return -1;
    int rc = restore_core(&d);
    file_close(d.f); d.f = 0;   /* read-only: nothing to flush */
    return rc;
}
int freeze_capture_default(void) {
    return freeze_capture_to_store(FREEZE_STORE_PHYS_WORD, FREEZE_STORE_APERTURE);
}
int freeze_restore_default(void) {
    return freeze_restore_from_store(FREEZE_STORE_PHYS_WORD, FREEZE_STORE_APERTURE);
}

int freeze_last_error(void) { return s_err; }
uint32_t freeze_last_bytes(void) { return s_bytes; }
