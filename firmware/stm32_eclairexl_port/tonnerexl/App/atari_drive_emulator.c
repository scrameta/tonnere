/*
 * atari_drive_emulator.c — Atari SIO floppy drive emulator (D1-D4).
 *
 * Ported from EclaireXL firmware_eclairexl/atari_drive_emulator.c for TonnereXL
 * (STM32F407 + ThreadX + FileX + 16-bit FSMC sio_handler).
 */
#include "atari_drive_emulator.h"

#include "atx.h"
#include "fileutils.h"
#include "fpga_bus.h"
#include "logger.h"
#include "machine_config.h"
#include "platform.h"
#include "simpledir.h"
#include "simplefile.h"
#include "tx_api.h"

#include <string.h>

/* SIO timing delays (matching EclaireXL / BiboDOS / QMEG OS 3 requirements). */
#define DELAY_T2_US        100u   /* >= 50 us before ACK (BiboDOS)           */
#define DELAY_T5_US        300u   /* >= 300 us between ACK and CMPL (QMEG)   */
#define DELAY_T3_PERIPH_US 150u   /* >= 150 us between CMPL and data (QMEG3) */

#define XEX_SECTOR_SIZE    128u
#define DRIVE_NAME_MAX     32u
#define DRIVE_PATH_MAX     128u

/* Backing storage for each drive's SimpleFile (FX_FILE + path/name).
 * On STM32F407 ST FileX 6.1.10 sizeof(struct SimpleFile) = 848 B; on 64-bit
 * Linux ~856-960 B. Checked against file_struct_size() at runtime. */
#if defined(FPGA_BUS_STM32)
#define DRIVE_FILE_SLOT_BYTES 896u
#else
#define DRIVE_FILE_SLOT_BYTES 1024u
#endif

enum drive_format {
    FMT_NONE = 0,
    FMT_ATR,
    FMT_XFD,
    FMT_XEX,
    FMT_ATX
};

enum drive_info_bits {
    DI_XD   = 0u,
    DI_SD   = 1u,
    DI_MD   = 2u,
    DI_DD   = 3u,
    DI_MASK = 3u,
    DI_RO   = 4u
};

struct drive_slot {
    struct SimpleFile *file;          /* points to fixed entry in s_file_pool  */
    int                mounted;
    enum drive_format  fmt;
    uint8_t            info;          /* DI_* density + DI_RO                  */
    uint32_t           data_offset;   /* byte offset to sector 1 (16 ATR, 0 XFD) */
    uint32_t           paragraphs;    /* total image paragraphs (size / 16)    */
    uint16_t           sector_size;   /* 128 or 256                            */
    uint32_t           file_bytes;    /* raw file length                       */
    uint8_t            sector_status; /* last FDC status byte (0xFF = clean)   */
    char               name[DRIVE_NAME_MAX];
    char               path[DRIVE_PATH_MAX];
    struct atx_drive   atx;
};

/* Fixed-address SimpleFile pool: FileX links open FX_FILE structs into the
 * media's open-file list by pointer, so these MUST NEVER move in memory.
 * drive_swap() only swaps the struct drive_slot descriptors (including the
 * .file pointers), leaving each FX_FILE stationary. */
static uint8_t s_file_pool[DRIVE_MAX_DRIVES][DRIVE_FILE_SLOT_BYTES]
    __attribute__((aligned(8)));
static struct drive_slot s_slots[DRIVE_MAX_DRIVES];

/* Shared sector transfer buffer (used only while holding s_drive_mutex). */
static uint8_t s_sector_buf[256];

/* ThreadX priority-inheritance mutex serialising menu/SD vs SIO thread. */
static TX_MUTEX s_drive_mutex;
static int      s_mutex_inited;

/* SIO receiver state machine (non-blocking across drive_emulator_service calls). */
enum sio_rx_state {
    SIO_RX_CMD = 0,
    SIO_RX_WRITE_DATA
};

static struct {
    enum sio_rx_state state;
    uint8_t           cmd_buf[5];
    uint8_t           cmd_idx;       /* 0..5 (5 = waiting for command-rising sentinel) */
    /* Pending write frame (0x50 / 0x57) state */
    int               wr_drive;
    uint8_t           wr_cmd;
    uint16_t          wr_sector;
    uint32_t          wr_location;
    uint16_t          wr_len;        /* 128 or 256 */
    uint16_t          wr_got;        /* 0..wr_len (wr_len = expecting checksum) */
    int               wr_readonly;
} s_rx;

/* SDrive / EclaireXL 179-byte XEX boot loader (loads into $0700). */
static const uint8_t k_boot_xex_loader[179] = {
    0x72,0x02,0x5f,0x07,0xf8,0x07,0xa9,0x00,0x8d,0x04,0x03,0x8d,0x44,0x02,0xa9,0x07,
    0x8d,0x05,0x03,0xa9,0x70,0x8d,0x0a,0x03,0xa9,0x01,0x8d,0x0b,0x03,0x85,0x09,0x60,
    0x7d,0x8a,0x48,0x20,0x53,0xe4,0x88,0xd0,0xfa,0x68,0xaa,0x8c,0x8e,0x07,0xad,0x7d,
    0x07,0xee,0x8e,0x07,0x60,0xa9,0x93,0x8d,0xe2,0x02,0xa9,0x07,0x8d,0xe3,0x02,0xa2,
    0x02,0x20,0xda,0x07,0x95,0x43,0x20,0xda,0x07,0x95,0x44,0x35,0x43,0xc9,0xff,0xf0,
    0xf0,0xca,0xca,0x10,0xec,0x30,0x06,0xe6,0x45,0xd0,0x02,0xe6,0x46,0x20,0xda,0x07,
    0xa2,0x01,0x81,0x44,0xb5,0x45,0xd5,0x43,0xd0,0xed,0xca,0x10,0xf7,0x20,0xd2,0x07,
    0x4c,0x94,0x07,0xa9,0x03,0x8d,0x0f,0xd2,0x6c,0xe2,0x02,0xad,0x8e,0x07,0xcd,0x7f,
    0x07,0xd0,0xab,0xee,0x0a,0x03,0xd0,0x03,0xee,0x0b,0x03,0xad,0x7d,0x07,0x0d,0x7e,
    0x07,0xd0,0x8e,0x20,0xd2,0x07,0x6c,0xe0,0x02,0x20,0xda,0x07,0x8d,0xe0,0x02,0x20,
    0xda,0x07,0x8d,0xe1,0x02,0x2d,0xe0,0x02,0xc9,0xff,0xf0,0xed,0xa9,0x00,0x8d,0x8e,
    0x07,0xf0,0x82
};

/* ---- helpers ---- */

static void drive_lock(void)
{
    if (s_mutex_inited) tx_mutex_get(&s_drive_mutex, TX_WAIT_FOREVER);
}

static void drive_unlock(void)
{
    if (s_mutex_inited) tx_mutex_put(&s_drive_mutex);
}

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8);
}

uint8_t drive_sio_checksum(const uint8_t *buf, size_t len)
{
    uint8_t sum = 0u;
    for (size_t i = 0u; i < len; i++) {
        uint8_t prev = sum;
        sum = (uint8_t)(sum + buf[i]);
        if (sum < prev) sum++;
    }
    return sum;
}

uint8_t drive_pokey_to_hw_divisor(uint8_t pokey_div)
{
    return (uint8_t)((((unsigned)pokey_div + 6u) << 1) + 1u);
}

static void sio_tx_byte(uint8_t b)
{
    /* Wait briefly if TX FIFO is momentarily full (bounded so we never hang
     * if the Atari core is paused mid-transfer). */
    for (unsigned tries = 0u; tries < 1000u; tries++) {
        if (fpga_sio_putc(b)) return;
        platform_delay_us(50u);
    }
}

static void sio_tx_buf(const uint8_t *buf, size_t len)
{
    for (size_t i = 0u; i < len; i++) {
        sio_tx_byte(buf[i]);
    }
}

static void sio_send_cmpl_data(const uint8_t *buf, size_t len, int success)
{
    platform_delay_us(DELAY_T5_US);
    sio_tx_byte(success ? (uint8_t)'C' : (uint8_t)'E');
    if (len > 0u) {
        platform_delay_us(DELAY_T3_PERIPH_US);
        sio_tx_buf(buf, len);
        sio_tx_byte(drive_sio_checksum(buf, len));
    }
}

static void reset_rx_state(void)
{
    memset(&s_rx, 0, sizeof(s_rx));
    s_rx.state = SIO_RX_CMD;
}

static void clear_slot_unlocked(struct drive_slot *s)
{
    if (s->file) {
        file_close(s->file);
    }
    struct SimpleFile *keep = s->file;
    memset(s, 0, sizeof(*s));
    s->file = keep;
    s->sector_status = 0xFFu;
}

/* ---- lifecycle & slot control ---- */

void drive_emulator_init(void)
{
    if (!s_mutex_inited) {
        tx_mutex_create(&s_drive_mutex, "drive_sio", TX_INHERIT);
        s_mutex_inited = 1;
    }
    drive_lock();
    for (int i = 0; i < DRIVE_MAX_DRIVES; i++) {
        if (s_slots[i].file) {
            file_close(s_slots[i].file);
        }
        memset(&s_slots[i], 0, sizeof(s_slots[i]));
        memset(s_file_pool[i], 0, sizeof(s_file_pool[i]));
        s_slots[i].file = (struct SimpleFile *)s_file_pool[i];
        s_slots[i].sector_status = 0xFFu;
    }
    reset_rx_state();
    fpga_sio_set_divisor(drive_pokey_to_hw_divisor(DRIVE_SIO_DIV_STANDARD));
    drive_unlock();
}

void drive_emulator_on_fpga_reset(void)
{
    drive_lock();
    reset_rx_state();
    fpga_sio_set_divisor(drive_pokey_to_hw_divisor(DRIVE_SIO_DIV_STANDARD));
    drive_unlock();
}

int drive_mount(int drive, const char *path)
{
    if (drive < 0 || drive >= DRIVE_MAX_DRIVES || !path || !path[0]) {
        return -1;
    }
    if (file_struct_size() > (int)DRIVE_FILE_SLOT_BYTES) {
        log_printf("drive: SimpleFile needs %d B, slot is %u B\r\n",
                   file_struct_size(), (unsigned)DRIVE_FILE_SLOT_BYTES);
        return -1;
    }

    drive_lock();
    struct drive_slot *s = &s_slots[drive];
    if (!s->file) {
        memset(s_file_pool[drive], 0, sizeof(s_file_pool[drive]));
        s->file = (struct SimpleFile *)s_file_pool[drive];
    }

    clear_slot_unlocked(s);
    if (s_rx.state == SIO_RX_WRITE_DATA && s_rx.wr_drive == drive) {
        reset_rx_state();
    }

    file_init(s->file);
    if (file_open_name(path, s->file) != SimpleFile_OK) {
        log_printf("drive: D%d open failed (%s)\r\n", drive + 1, path);
        drive_unlock();
        return -1;
    }

    uint8_t hdr[16];
    int got = 0;
    if (file_seek(s->file, 0) != SimpleFile_OK
        || file_read(s->file, hdr, (int)sizeof(hdr), &got) != SimpleFile_OK
        || got != (int)sizeof(hdr)) {
        log_printf("drive: D%d header read failed (%s)\r\n", drive + 1, path);
        clear_slot_unlocked(s);
        drive_unlock();
        return -1;
    }

    uint16_t magic    = rd_le16(hdr + 0);
    uint16_t pars_lo  = rd_le16(hdr + 2);
    uint16_t sec_size = rd_le16(hdr + 4);
    uint8_t  pars_hi  = hdr[6];
    uint8_t  flags    = hdr[15];
    uint32_t fsize    = (uint32_t)file_size(s->file);
    const char *fname = file_name(s->file);

    uint8_t ro = file_readonly(s->file) ? 1u : 0u;
    uint8_t info = 0u;

    if (compare_ext(fname, "XFD")) {
        s->fmt         = FMT_XFD;
        s->data_offset = 0u;
        s->paragraphs  = fsize / 16u;
        s->sector_size = 128u;
    } else if (compare_ext(fname, "ATX")
               || (hdr[0] == 'A' && hdr[1] == 'T' && hdr[2] == '8' && hdr[3] == 'X')) {
        uint16_t bps = atx_load_file(&s->atx, s->file);
        if (bps == 0u) {
            log_printf("drive: D%d invalid ATX (%s)\r\n", drive + 1, fname);
            clear_slot_unlocked(s);
            drive_unlock();
            return -1;
        }
        s->fmt         = FMT_ATX;
        s->data_offset = 0u;
        s->paragraphs  = ((uint32_t)s->atx.sectors_per_track * ATX_MAX_TRACKS * bps) / 16u;
        s->sector_size = bps;
        ro = 1u; /* ATX is read-only */
    } else if (magic == 0xFFFFu) {
        s->fmt         = FMT_XEX;
        s->data_offset = 0u;
        s->paragraphs  = fsize / 16u;
        s->sector_size = XEX_SECTOR_SIZE;
        ro = 1u; /* XEX is read-only */
    } else if (magic == 0x0296u) {
        if (sec_size != 128u && sec_size != 256u) {
            log_printf("drive: D%d unsupported ATR sector size %u\r\n",
                       drive + 1, (unsigned)sec_size);
            clear_slot_unlocked(s);
            drive_unlock();
            return -1;
        }
        s->fmt         = FMT_ATR;
        s->data_offset = 16u;
        s->paragraphs  = ((uint32_t)pars_hi << 16) | (uint32_t)pars_lo;
        s->sector_size = sec_size;
        if (flags & 1u) ro = 1u;
    } else {
        log_printf("drive: D%d unknown image format (%s magic=%04X)\r\n",
                   drive + 1, fname, (unsigned)magic);
        clear_slot_unlocked(s);
        drive_unlock();
        return -1;
    }

    if (ro) info |= DI_RO;
    if (s->sector_size == 128u) {
        info |= (s->paragraphs > (720u * 128u / 16u)) ? DI_MD : DI_SD;
    } else if (s->sector_size == 256u) {
        info |= DI_DD;
    } else {
        info |= DI_XD;
    }

    s->info          = info;
    s->file_bytes    = fsize;
    s->sector_status = 0xFFu;
    s->mounted       = 1;

    strncpy(s->name, fname, sizeof(s->name) - 1u);
    s->name[sizeof(s->name) - 1u] = '\0';
    strncpy(s->path, file_path(s->file), sizeof(s->path) - 1u);
    s->path[sizeof(s->path) - 1u] = '\0';

    char desc[8];
    desc[0] = 'R';
    desc[1] = (info & DI_RO) ? 'O' : 'W';
    desc[2] = ' ';
    desc[3] = ((info & DI_MASK) == DI_DD) ? 'D'
            : ((info & DI_MASK) == DI_MD) ? 'M'
            : ((info & DI_MASK) == DI_SD) ? 'S' : 'X';
    desc[4] = 'D';
    desc[5] = '\0';
    log_printf("drive: D%d mounted %s (%s, %lu B)\r\n",
               drive + 1, s->path, desc, (unsigned long)s->file_bytes);

    drive_unlock();
    return 0;
}

void drive_eject(int drive)
{
    if (drive < 0 || drive >= DRIVE_MAX_DRIVES) return;
    drive_lock();
    if (s_slots[drive].mounted) {
        log_printf("drive: D%d ejected\r\n", drive + 1);
    }
    clear_slot_unlocked(&s_slots[drive]);
    if (s_rx.state == SIO_RX_WRITE_DATA && s_rx.wr_drive == drive) {
        reset_rx_state();
    }
    drive_unlock();
}

void drive_eject_all(void)
{
    drive_lock();
    for (int i = 0; i < DRIVE_MAX_DRIVES; i++) {
        clear_slot_unlocked(&s_slots[i]);
    }
    reset_rx_state();
    drive_unlock();
}

void drive_swap(int drive_a, int drive_b)
{
    if (drive_a < 0 || drive_a >= DRIVE_MAX_DRIVES) return;
    if (drive_b < 0 || drive_b >= DRIVE_MAX_DRIVES) return;
    if (drive_a == drive_b) return;
    drive_lock();
    struct drive_slot tmp = s_slots[drive_a];
    s_slots[drive_a] = s_slots[drive_b];
    s_slots[drive_b] = tmp;
    if (s_rx.state == SIO_RX_WRITE_DATA) {
        if (s_rx.wr_drive == drive_a)      s_rx.wr_drive = drive_b;
        else if (s_rx.wr_drive == drive_b) s_rx.wr_drive = drive_a;
    }
    drive_unlock();
}

int drive_is_mounted(int drive)
{
    if (drive < 0 || drive >= DRIVE_MAX_DRIVES) return 0;
    drive_lock();
    int m = s_slots[drive].mounted;
    drive_unlock();
    return m;
}

const char *drive_mounted_name(int drive)
{
    if (drive < 0 || drive >= DRIVE_MAX_DRIVES) return "";
    return s_slots[drive].mounted ? s_slots[drive].name : "";
}

const char *drive_mounted_path(int drive)
{
    if (drive < 0 || drive >= DRIVE_MAX_DRIVES) return "";
    return s_slots[drive].mounted ? s_slots[drive].path : "";
}

void drive_describe(int drive, char *buf, size_t cap)
{
    if (!buf || cap == 0u) return;
    if (drive < 0 || drive >= DRIVE_MAX_DRIVES) {
        buf[0] = '\0';
        return;
    }
    drive_lock();
    if (!s_slots[drive].mounted) {
        strncpy(buf, "NONE", cap - 1u);
        buf[cap - 1u] = '\0';
        drive_unlock();
        return;
    }
    uint8_t info = s_slots[drive].info;
    char tmp[6];
    tmp[0] = 'R';
    tmp[1] = (info & DI_RO) ? 'O' : 'W';
    tmp[2] = ' ';
    switch (info & DI_MASK) {
    case DI_SD: tmp[3] = 'S'; break;
    case DI_MD: tmp[3] = 'M'; break;
    case DI_DD: tmp[3] = 'D'; break;
    default:    tmp[3] = 'X'; break;
    }
    tmp[4] = 'D';
    tmp[5] = '\0';
    strncpy(buf, tmp, cap - 1u);
    buf[cap - 1u] = '\0';
    drive_unlock();
}

/* ---- SIO command handlers (called under s_drive_mutex) ---- */

static void compute_sector_geom(const struct drive_slot *s, uint16_t sector,
                                uint32_t *out_off, uint16_t *out_len)
{
    if (sector > 3u) {
        *out_off = s->data_offset + 128u * 3u + (uint32_t)(sector - 4u) * s->sector_size;
        *out_len = s->sector_size;
    } else {
        *out_off = s->data_offset + 128u * (uint32_t)(sector - 1u);
        *out_len = 128u;
    }
}

static void handle_speed(uint8_t aux2)
{
    uint8_t fast_div = machine_drive_turbo_divisor(machine_get_drive_turbo());
    s_sector_buf[0] = fast_div;
    sio_send_cmpl_data(s_sector_buf, 1u, 1);

    /* Apply new divisor after TX completes (sio_handler latches pending_divisor
     * and switches once p2s_idle = 1). */
    uint8_t target = (aux2 == 0u) ? fast_div : DRIVE_SIO_DIV_STANDARD;
    fpga_sio_set_divisor(drive_pokey_to_hw_divisor(target));
}

static void handle_get_status(const struct drive_slot *s)
{
    uint8_t status = 0x10u; /* motor on */
    if (s->info & DI_RO) {
        status |= 0x08u;    /* write protected */
    }
    if (s->sector_size == 128u) {
        if (s->paragraphs > (720u * 128u / 16u)) {
            status |= 0x80u; /* medium / enhanced density */
        }
    } else {
        status |= 0x20u;     /* 256-byte sectors (DD) */
    }
    s_sector_buf[0] = status;
    s_sector_buf[1] = s->sector_status;
    s_sector_buf[2] = 0xE0u;
    s_sector_buf[3] = 0x00u;
    sio_send_cmpl_data(s_sector_buf, 4u, 1);
}

static void handle_read_percom(const struct drive_slot *s)
{
    uint32_t total_sectors = (s->sector_size > 0u)
                                 ? ((s->paragraphs << 4) / s->sector_size)
                                 : 720u;
    memset(s_sector_buf, 0, 12u);
    s_sector_buf[0] = 1u;                              /* tracks (virtual linear) */
    s_sector_buf[1] = 11u;                             /* step rate               */
    s_sector_buf[2] = (uint8_t)((total_sectors >> 8) & 0xFFu);
    s_sector_buf[3] = (uint8_t)(total_sectors & 0xFFu);
    s_sector_buf[5] = (s->sector_size == 256u) ? 4u : 0u; /* MFM bit for DD       */
    s_sector_buf[6] = (uint8_t)((s->sector_size >> 8) & 0xFFu);
    s_sector_buf[7] = (uint8_t)(s->sector_size & 0xFFu);
    s_sector_buf[8] = 0xFFu;                           /* drive present           */
    sio_send_cmpl_data(s_sector_buf, 12u, 1);
}

static void handle_format(struct drive_slot *s)
{
    if (s->info & DI_RO) {
        memset(s_sector_buf, 0, s->sector_size);
        sio_send_cmpl_data(s_sector_buf, s->sector_size, 0);
        return;
    }

    uint32_t chunks = s->paragraphs >> 3; /* number of 128-byte chunks */
    uint32_t pos = s->data_offset;
    memset(s_sector_buf, 0, 128u);
    int ok = 1;
    for (uint32_t i = 0u; i < chunks; i++) {
        int wr = 0;
        if (file_seek(s->file, (int)pos) != SimpleFile_OK
            || file_write(s->file, s_sector_buf, 128, &wr) != SimpleFile_OK
            || wr != 128) {
            ok = 0;
            break;
        }
        pos += 128u;
    }
    if (ok && file_write_flush() != SimpleFile_OK) {
        ok = 0;
    }

    memset(s_sector_buf, 0, s->sector_size);
    if (ok) {
        s_sector_buf[0] = 0xFFu;
        s_sector_buf[1] = 0xFFu;
    }
    sio_send_cmpl_data(s_sector_buf, s->sector_size, ok);
}

static void fill_xex_dir_name(const char *src, uint8_t dst[11])
{
    memset(dst, ' ', 11u);
    const char *dot = strrchr(src, '.');
    size_t i = 0u;
    for (const char *p = src; *p && p != dot && i < 8u; p++) {
        unsigned char c = (unsigned char)*p;
        if (c >= 'a' && c <= 'z') c = (unsigned char)(c - ('a' - 'A'));
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
            dst[i++] = c;
        }
    }
    if (dot) {
        size_t j = 8u;
        for (const char *p = dot + 1; *p && j < 11u; p++) {
            unsigned char c = (unsigned char)*p;
            if (c >= 'a' && c <= 'z') c = (unsigned char)(c - ('a' - 'A'));
            if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
                dst[j++] = c;
            }
        }
    }
}

static void handle_read_xex(struct drive_slot *s, uint16_t sector)
{
    uint32_t file_sectors = (s->file_bytes + (XEX_SECTOR_SIZE - 3u - 1u))
                            / (XEX_SECTOR_SIZE - 3u);
    int ok = 1;

    memset(s_sector_buf, 0, XEX_SECTOR_SIZE);

    if (sector <= 2u) {
        uint32_t off = (uint32_t)(sector - 1u) * XEX_SECTOR_SIZE;
        if (off < sizeof(k_boot_xex_loader)) {
            size_t avail = sizeof(k_boot_xex_loader) - off;
            if (avail > XEX_SECTOR_SIZE) avail = XEX_SECTOR_SIZE;
            memcpy(s_sector_buf, k_boot_xex_loader + off, avail);
        }
    } else if (sector == 0x168u) {
        s_sector_buf[1] = (uint8_t)(file_sectors & 0xFFu);
        s_sector_buf[2] = (uint8_t)((file_sectors >> 8) & 0xFFu);
    } else if (sector == 0x169u) {
        s_sector_buf[0] = (file_sectors > (0x400u - 0x171u)) ? 0x46u : 0x42u;
        s_sector_buf[1] = (uint8_t)(file_sectors & 0xFFu);
        s_sector_buf[2] = (uint8_t)((file_sectors >> 8) & 0xFFu);
        s_sector_buf[3] = 0x71u; /* start sector $0171 */
        s_sector_buf[4] = 0x01u;
        fill_xex_dir_name(s->name, s_sector_buf + 5);
    } else if (sector >= 0x171u) {
        uint32_t pos = ((uint32_t)sector - 0x171u) * (XEX_SECTOR_SIZE - 3u);
        int got = 0;
        if (file_seek(s->file, (int)pos) != SimpleFile_OK
            || file_read(s->file, s_sector_buf, (int)(XEX_SECTOR_SIZE - 3u), &got) != SimpleFile_OK) {
            ok = 0;
        } else {
            uint16_t next_sec = (got < (int)(XEX_SECTOR_SIZE - 3u))
                                    ? 0u
                                    : (uint16_t)(sector + 1u);
            s_sector_buf[XEX_SECTOR_SIZE - 3u] = (uint8_t)((next_sec >> 8) & 0xFFu);
            s_sector_buf[XEX_SECTOR_SIZE - 2u] = (uint8_t)(next_sec & 0xFFu);
            s_sector_buf[XEX_SECTOR_SIZE - 1u] = (uint8_t)got;
        }
    }

    sio_send_cmpl_data(s_sector_buf, XEX_SECTOR_SIZE, ok);
}

static void handle_read_sector(struct drive_slot *s, uint16_t sector)
{
    if (s->fmt == FMT_XEX) {
        handle_read_xex(s, sector);
        return;
    }

    if (s->fmt == FMT_ATX) {
        uint16_t sec_sz = s->sector_size;
        memset(s_sector_buf, 0, sizeof(s_sector_buf));
        int ok = atx_read_sector(&s->atx, s->file, sector, s_sector_buf,
                                 &sec_sz, &s->sector_status);
        sio_send_cmpl_data(s_sector_buf, sec_sz, ok);
        return;
    }

    uint32_t loc = 0u;
    uint16_t len = 128u;
    compute_sector_geom(s, sector, &loc, &len);
    memset(s_sector_buf, 0, len);

    int got = 0;
    int ok = 0;
    if (file_seek(s->file, (int)loc) == SimpleFile_OK
        && file_read(s->file, s_sector_buf, (int)len, &got) == SimpleFile_OK
        && got == (int)len) {
        ok = 1;
    }
    sio_send_cmpl_data(s_sector_buf, len, ok);
}

static void begin_write_sector(int drive, struct drive_slot *s,
                               uint8_t cmd, uint16_t sector)
{
    uint32_t loc = 0u;
    uint16_t len = 128u;
    compute_sector_geom(s, sector, &loc, &len);

    s_rx.state       = SIO_RX_WRITE_DATA;
    s_rx.wr_drive    = drive;
    s_rx.wr_cmd      = cmd;
    s_rx.wr_sector   = sector;
    s_rx.wr_location = loc;
    s_rx.wr_len      = len;
    s_rx.wr_got      = 0u;
    s_rx.wr_readonly = (s->info & DI_RO) ? 1 : 0;
}

static void finish_write_sector(uint8_t rx_chk)
{
    int      drive   = s_rx.wr_drive;
    uint8_t  cmd     = s_rx.wr_cmd;
    uint32_t loc     = s_rx.wr_location;
    uint16_t len     = s_rx.wr_len;
    int      ro      = s_rx.wr_readonly;
    uint8_t  exp_chk = drive_sio_checksum(s_sector_buf, len);

    s_rx.state = SIO_RX_CMD;
    s_rx.cmd_idx = 0u;

    if (rx_chk != exp_chk) {
        sio_tx_byte((uint8_t)'N');
        return;
    }

    platform_delay_us(DELAY_T2_US);
    sio_tx_byte((uint8_t)'A');

    struct drive_slot *s = &s_slots[drive];
    int ok = 0;

    if (!ro && s->mounted && s->file && (s->fmt == FMT_ATR || s->fmt == FMT_XFD)) {
        int written = 0;
        if (file_seek(s->file, (int)loc) == SimpleFile_OK
            && file_write(s->file, s_sector_buf, (int)len, &written) == SimpleFile_OK
            && written == (int)len
            && file_write_flush() == SimpleFile_OK) {
            if (cmd == 0x57u) {
                uint8_t verify_buf[256];
                int rd = 0;
                if (file_seek(s->file, (int)loc) == SimpleFile_OK
                    && file_read(s->file, verify_buf, (int)len, &rd) == SimpleFile_OK
                    && rd == (int)len
                    && memcmp(verify_buf, s_sector_buf, len) == 0) {
                    ok = 1;
                }
            } else {
                ok = 1;
            }
        }
    }

    platform_delay_us(DELAY_T5_US);
    sio_tx_byte(ok ? (uint8_t)'C' : (uint8_t)'E');
}

static void dispatch_command(const uint8_t cmd_buf[5])
{
    uint8_t  dev    = cmd_buf[0];
    uint8_t  cmd    = cmd_buf[1];
    uint8_t  aux1   = cmd_buf[2];
    uint8_t  aux2   = cmd_buf[3];
    uint16_t sector = (uint16_t)aux1 | (uint16_t)((uint16_t)aux2 << 8);

    /* Only respond to D1..D4 (0x31..0x34); leave all other IDs (e.g. FujiNet
     * 0x70, printer 0x40) completely untouched on the bus. */
    if (dev < 0x31u || dev > 0x34u) {
        return;
    }

    int drive = (int)(dev - 0x31u);
    struct drive_slot *s = &s_slots[drive];
    if (!s->mounted || !s->file) {
        /* Unmounted drive stays silent so external SIO/FujiNet can answer. */
        return;
    }

    /* Validate command before ACK. */
    int supported = 0;
    switch (cmd) {
    case 0x3Fu: /* High-speed index */
    case 0x21u: /* Format single    */
    case 0x22u: /* Format enhanced  */
    case 0x4Eu: /* Read PERCOM      */
    case 0x53u: /* Get Status       */
        supported = 1;
        break;
    case 0x50u: /* Write sector     */
    case 0x57u: /* Write + verify   */
    case 0x52u: /* Read sector      */
        supported = (sector != 0u);
        break;
    default:
        supported = 0;
        break;
    }

    platform_delay_us(DELAY_T2_US);
    if (!supported) {
        sio_tx_byte((uint8_t)'N');
        return;
    }

    sio_tx_byte((uint8_t)'A');
    memset(s_sector_buf, 0, sizeof(s_sector_buf));

    switch (cmd) {
    case 0x3Fu: handle_speed(aux2);                        break;
    case 0x21u:
    case 0x22u: handle_format(s);                          break;
    case 0x4Eu: handle_read_percom(s);                     break;
    case 0x53u: handle_get_status(s);                      break;
    case 0x52u: handle_read_sector(s, sector);             break;
    case 0x50u:
    case 0x57u: begin_write_sector(drive, s, cmd, sector); break;
    default: break;
    }
}

void drive_emulator_service(void)
{
    drive_lock();

    uint16_t w = 0u;
    unsigned budget = 512u;
    while (budget-- > 0u && fpga_sio_getw(&w)) {
        uint8_t byte = (uint8_t)(w & 0xFFu);
        uint8_t cnt  = (uint8_t)((w >> 8) & 0x7Fu);

        uint16_t ferr = fpga_sio_framing_errors();
        if (ferr != 0u) {
            /* Bit 0 = serial stop-bit error (current byte bad);
             * Bit 1 = command length != 5 on previous command rising edge.
             * If bit 1 fires on a fresh command's first byte (cnt == 1) with
             * no serial error, keep the new byte and start the new frame. */
            if ((ferr & 1u) != 0u || cnt != 1u) {
                s_rx.state   = SIO_RX_CMD;
                s_rx.cmd_idx = 0u;
                continue;
            }
            s_rx.state   = SIO_RX_CMD;
            s_rx.cmd_idx = 0u;
        }

        if (s_rx.state == SIO_RX_WRITE_DATA) {
            if (cnt == 1u) {
                /* Atari asserted SIO_COMMAND mid-write -> abort write and
                 * treat this byte as byte 0 of the new command frame. */
                s_rx.state      = SIO_RX_CMD;
                s_rx.cmd_buf[0] = byte;
                s_rx.cmd_idx    = 1u;
                continue;
            }
            if (s_rx.wr_got < s_rx.wr_len) {
                s_sector_buf[s_rx.wr_got++] = byte;
            } else {
                finish_write_sector(byte);
            }
            continue;
        }

        /* SIO_RX_CMD state:
         * sio_handler.vhdl tags command bytes 0..4 with cnt = 1..5 and then
         * pushes a 6th sentinel word (also cnt = 5) on SIO_COMMAND rising edge. */
        if (s_rx.cmd_idx < 5u) {
            if (cnt == (uint8_t)(s_rx.cmd_idx + 1u)) {
                s_rx.cmd_buf[s_rx.cmd_idx++] = byte;
            } else if (cnt == 1u) {
                s_rx.cmd_buf[0] = byte;
                s_rx.cmd_idx    = 1u;
            } else {
                s_rx.cmd_idx = 0u;
            }
        } else {
            /* cmd_idx == 5: waiting for the 6th sio_command_rising sentinel. */
            if (cnt == 1u) {
                /* Command restarted before rising edge. */
                s_rx.cmd_buf[0] = byte;
                s_rx.cmd_idx    = 1u;
            } else {
                uint8_t cmd_copy[5];
                memcpy(cmd_copy, s_rx.cmd_buf, 5u);
                s_rx.cmd_idx = 0u;

                if (drive_sio_checksum(cmd_copy, 4u) == cmd_copy[4]) {
                    /* Auto-lock TX divisor to the measured RX bit period. */
                    uint8_t rx_div = fpga_sio_get_rx_divisor();
                    if (rx_div > 1u) {
                        fpga_sio_set_divisor((uint8_t)(rx_div - 1u));
                    }
                    dispatch_command(cmd_copy);
                }
            }
        }
    }

    drive_unlock();
}
