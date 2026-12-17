/*
 * cartridge.c — Atari .CAR cartridge loader (ported from EclaireXL cartridge.c).
 */
#include "cartridge.h"

#include "fpga_bus.h"
#include "logger.h"
#include "machine_config.h"
#include "simplefile.h"

#include <string.h>

#define CART_CHUNK_BYTES 512u
#define CART_NAME_MAX    40u

struct cart_def {
    uint8_t  carttype;   /* type from 16-byte .CAR header */
    uint8_t  mode;       /* mode used by CartLogic.vhdl   */
    uint16_t size_kb;    /* ROM payload size in KiB       */
};

static const struct cart_def k_cart_defs[] = {
    {  1, TC_MODE_8K,         8   },
    {  2, TC_MODE_16K,        16  },
    {  8, TC_MODE_WILLIAMS64, 64  },
    {  9, TC_MODE_EXPRESS64,  64  },
    { 10, TC_MODE_DIAMOND64,  64  },
    { 11, TC_MODE_SDX64,      64  },
    { 12, TC_MODE_XEGS_32,    32  },
    { 13, TC_MODE_XEGS_64,    64  },
    { 14, TC_MODE_XEGS_128,   128 },
    { 15, TC_MODE_OSS,        16  },
    { 17, TC_MODE_ATRAX128,   128 },
    { 23, TC_MODE_XEGS_256,   256 },
    { 24, TC_MODE_XEGS_512,   512 },
    { 26, TC_MODE_MEGA_16,    16  },
    { 27, TC_MODE_MEGA_32,    32  },
    { 28, TC_MODE_MEGA_64,    64  },
    { 29, TC_MODE_MEGA_128,   128 },
    { 30, TC_MODE_MEGA_256,   256 },
    { 31, TC_MODE_MEGA_512,   512 },
    { 33, TC_MODE_SXEGS_32,   32  },
    { 34, TC_MODE_SXEGS_64,   64  },
    { 35, TC_MODE_SXEGS_128,  128 },
    { 36, TC_MODE_SXEGS_256,  256 },
    { 37, TC_MODE_SXEGS_512,  512 },
    { 40, TC_MODE_BLIZZARD,   16  },
    { 41, TC_MODE_ATARIMAX1,  128 },
    { 42, TC_MODE_ATARIMAX8,  1024},
    { 56, TC_MODE_SIC,        512 },
    {  0, 0,                  0   }
};

/* Static staging buffer to avoid consuming menu thread stack. */
static uint8_t s_cart_chunk[CART_CHUNK_BYTES];
static char    s_cart_name[CART_NAME_MAX];

uint8_t cartridge_load_car(struct SimpleFile *file)
{
    uint8_t header[16];
    int got = 0;

    if (!file) return 0;

    if (file_seek(file, 0) != SimpleFile_OK) {
        log_puts("cart: seek failed\r\n");
        return 0;
    }
    if (file_read(file, header, (int)sizeof(header), &got) != SimpleFile_OK ||
        got != (int)sizeof(header)) {
        log_puts("cart: cannot read header\r\n");
        return 0;
    }

    if (header[0] != 'C' || header[1] != 'A' ||
        header[2] != 'R' || header[3] != 'T' ||
        header[4] != 0 || header[5] != 0 || header[6] != 0) {
        log_printf("cart: invalid CAR header (%02X %02X %02X %02X)\r\n",
                   header[0], header[1], header[2], header[3]);
        return 0;
    }

    uint8_t carttype = header[7];
    const struct cart_def *def = k_cart_defs;
    while (def->carttype && def->carttype != carttype) {
        def++;
    }
    if (def->carttype == 0) {
        log_printf("cart: unsupported cart type %u\r\n", (unsigned)carttype);
        return 0;
    }

    uint32_t byte_len = (uint32_t)def->size_kb << 10;
    uint32_t ap_off = fpga_aperture_seek(CART_STORE_APERTURE, CART_STORE_PHYS_WORD);
    if (ap_off == 0xFFFFFFFFu) {
        log_puts("cart: aperture seek failed\r\n");
        return 0;
    }

    uint32_t copied = 0;
    while (copied < byte_len) {
        uint32_t chunk = byte_len - copied;
        if (chunk > CART_CHUNK_BYTES) chunk = CART_CHUNK_BYTES;

        got = 0;
        if (file_read(file, s_cart_chunk, (int)chunk, &got) != SimpleFile_OK ||
            (uint32_t)got != chunk) {
            log_printf("cart: read error at +%lu (got %d)\r\n",
                       (unsigned long)copied, got);
            return 0;
        }
        if (fpga_aperture_write(CART_STORE_APERTURE, ap_off + copied,
                                s_cart_chunk, chunk) != FPGA_OK) {
            log_printf("cart: SDRAM write error at +%lu\r\n",
                       (unsigned long)copied);
            return 0;
        }
        copied += chunk;
    }

    log_printf("cart: loaded type=%u mode=0x%02X size=%uK\r\n",
               (unsigned)carttype, (unsigned)def->mode, (unsigned)def->size_kb);
    return def->mode;
}

uint8_t cartridge_load_and_select(struct SimpleFile *file)
{
    uint8_t mode = cartridge_load_car(file);
    if (mode != 0) {
        machine_set_cart_mode(mode);
        const char *name = file_name(file);
        if (name && name[0] != '\0') {
            strncpy(s_cart_name, name, sizeof(s_cart_name) - 1);
            s_cart_name[sizeof(s_cart_name) - 1] = '\0';
        } else {
            strncpy(s_cart_name, "LOADED", sizeof(s_cart_name) - 1);
            s_cart_name[sizeof(s_cart_name) - 1] = '\0';
        }
    }
    return mode;
}

void cartridge_eject(void)
{
    s_cart_name[0] = '\0';
    machine_set_cart_mode(TC_MODE_OFF);
    log_puts("cart: ejected\r\n");
}

const char *cartridge_name(void)
{
    if (machine_get_cart_mode() == TC_MODE_OFF || s_cart_name[0] == '\0') {
        return "NONE";
    }
    return s_cart_name;
}
