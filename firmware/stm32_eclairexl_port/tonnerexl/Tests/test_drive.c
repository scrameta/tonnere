/*
 * test_drive.c — host tests for the TonnereXL SIO drive emulator (Step iii):
 *  - ATR SD (128 B) read / write / write-verify / format / status / PERCOM
 *  - ATR DD (256 B) boot-sector (128 B) vs data-sector (256 B) geometry
 *  - Read-only ATR write protection, unknown command NAK, framing error recovery
 *  - Unmounted drive & non-drive device (FujiNet 0x70) bus silence
 *  - High-speed SIO (0x3F) + hardware RX divisor auto-sync
 *  - XFD raw images & safe drive swap (stationary FileX FX_FILE pool)
 *  - XEX executable boot loader (sectors 1-2, $168, $169, $171+)
 *  - ATX protected disk image (normal, weak-sector, and missing sectors)
 *  - Shared EXTI IRQ dispatch (POT + SIO) and SD removal quiescing
 */
#include "app_threads.h"
#include "atari_drive_emulator.h"
#include "fpga_bus.h"
#include "fpga_bus_fake.h"
#include "machine_config.h"
#include "sd_media.h"
#include "sd_media_hw_host.h"
#include "simpledir.h"
#include "simplefile.h"
#include "test_harness.h"
#include "tx_api.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DRIVE_TEST_ARENA_BYTES 8192

static uint8_t              s_arena[DRIVE_TEST_ARENA_BYTES];
static TX_EVENT_FLAGS_GROUP s_sd_ev;

static void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static struct SimpleFile *alloc_sf(void)
{
    struct SimpleFile *f = (struct SimpleFile *)calloc(1u, (size_t)file_struct_size());
    CHECK(f != NULL);
    return f;
}

static void sd_mount_fresh(void)
{
    host_sd_set_image(NULL);
    host_sd_set_present(1);
    host_sd_set_wp(0);
    for (int i = 0; i < 6 && !sd_media_is_mounted(); i++) sd_media_poll();
    CHECK(sd_media_is_mounted());
}

static void sd_unmount(void)
{
    host_sd_set_present(0);
    for (int i = 0; i < 6 && sd_media_state() != SD_MEDIA_ABSENT; i++) sd_media_poll();
    CHECK(sd_media_state() == SD_MEDIA_ABSENT);
}

static void send_sio_cmd(uint8_t dev, uint8_t cmd, uint8_t aux1, uint8_t aux2)
{
    uint8_t raw[4] = { dev, cmd, aux1, aux2 };
    uint8_t chk = drive_sio_checksum(raw, 4u);
    fake_fpga_inject_sio_cmd(dev, cmd, aux1, aux2, chk);
    drive_service_step();
}

static void create_atr_file(const char *path, uint16_t sec_size, uint16_t num_sectors,
                            uint8_t flags, uint8_t seed)
{
    struct SimpleFile *f = alloc_sf();
    uint32_t data_bytes = (num_sectors <= 3u)
                              ? (uint32_t)num_sectors * 128u
                              : 3u * 128u + (uint32_t)(num_sectors - 3u) * sec_size;
    uint32_t pars = data_bytes / 16u;
    uint8_t hdr[16];
    memset(hdr, 0, sizeof(hdr));
    wr_le16(hdr + 0, 0x0296u);
    wr_le16(hdr + 2, (uint16_t)(pars & 0xFFFFu));
    wr_le16(hdr + 4, sec_size);
    hdr[6]  = (uint8_t)((pars >> 16) & 0xFFu);
    hdr[15] = flags;

    int wr = 0;
    CHECK(file_create(path, f) == SimpleFile_OK);
    CHECK(file_write(f, hdr, 16, &wr) == SimpleFile_OK && wr == 16);

    uint8_t sec[256];
    for (uint16_t s = 1u; s <= num_sectors; s++) {
        uint16_t len = (s <= 3u) ? 128u : sec_size;
        for (uint16_t i = 0u; i < len; i++) {
            sec[i] = (uint8_t)(seed ^ (uint8_t)s ^ (uint8_t)i);
        }
        CHECK(file_write(f, sec, (int)len, &wr) == SimpleFile_OK && wr == (int)len);
    }
    CHECK(file_write_flush() == SimpleFile_OK);
    file_close(f);
    free(f);
}

static void test_atr_sd_rw_format_and_percom(void)
{
    uint8_t tx[512];
    size_t  n;
    char    desc[16];

    CHECK(fpga_bus_init() == FPGA_OK);
    machine_config_init();
    drive_emulator_init();
    CHECK_EQ_U32(fake_fpga_get_sio_tx_divisor(), drive_pokey_to_hw_divisor(0x28u));

    create_atr_file("/SDTEST.ATR", 128u, 16u, 0u, 0xA0u);
    CHECK(drive_mount(0, "/SDTEST.ATR") == 0);
    CHECK(drive_is_mounted(0));
    drive_describe(0, desc, sizeof(desc));
    CHECK(strcmp(desc, "RW SD") == 0);

    /* 0x53 Get Status */
    send_sio_cmd(0x31u, 0x53u, 0u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 7u); /* 'A', 'C', 4 status bytes, checksum */
    CHECK_EQ_U32(tx[0], 'A');
    CHECK_EQ_U32(tx[1], 'C');
    CHECK_EQ_U32(tx[2], 0x10u); /* motor on, RW, SD */
    CHECK_EQ_U32(tx[3], 0xFFu);
    CHECK_EQ_U32(tx[4], 0xE0u);
    CHECK_EQ_U32(tx[5], 0x00u);
    CHECK_EQ_U32(tx[6], drive_sio_checksum(tx + 2, 4u));

    /* 0x4E Read PERCOM */
    send_sio_cmd(0x31u, 0x4Eu, 0u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 15u); /* 'A', 'C', 12 bytes, checksum */
    CHECK_EQ_U32(tx[0], 'A');
    CHECK_EQ_U32(tx[1], 'C');
    CHECK_EQ_U32(tx[2 + 7], 128u);
    CHECK_EQ_U32(tx[2 + 8], 0xFFu);
    CHECK_EQ_U32(tx[14], drive_sio_checksum(tx + 2, 12u));

    /* 0x52 Read sector 1 and sector 10 */
    send_sio_cmd(0x31u, 0x52u, 1u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK_EQ_U32(tx[0], 'A');
    CHECK_EQ_U32(tx[1], 'C');
    CHECK_EQ_U32(tx[2 + 0], (uint8_t)(0xA0u ^ 1u ^ 0u));
    CHECK_EQ_U32(tx[2 + 127], (uint8_t)(0xA0u ^ 1u ^ 127u));
    CHECK_EQ_U32(tx[130], drive_sio_checksum(tx + 2, 128u));

    /* 0x50 Write sector 5, then read back */
    uint8_t payload[129];
    for (int i = 0; i < 128; i++) payload[i] = (uint8_t)(0x55u + i);
    payload[128] = drive_sio_checksum(payload, 128u);

    send_sio_cmd(0x31u, 0x50u, 5u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 1u);
    CHECK_EQ_U32(tx[0], 'A');

    fake_fpga_inject_rx(payload, 129u);
    drive_service_step();
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 2u);
    CHECK_EQ_U32(tx[0], 'A');
    CHECK_EQ_U32(tx[1], 'C');

    send_sio_cmd(0x31u, 0x52u, 5u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(memcmp(tx + 2, payload, 128u) == 0);

    /* 0x57 Write-with-verify sector 6, plus bad-checksum write -> NAK */
    for (int i = 0; i < 128; i++) payload[i] = (uint8_t)(0xC0u ^ i);
    payload[128] = drive_sio_checksum(payload, 128u);
    send_sio_cmd(0x31u, 0x57u, 6u, 0u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 1u);
    fake_fpga_inject_rx(payload, 129u);
    drive_service_step();
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 2u);
    CHECK(tx[0] == 'A' && tx[1] == 'C');

    /* Bad checksum on write -> 'N' and sector 6 remains intact */
    uint8_t bad[129];
    memset(bad, 0xEEu, 128u);
    bad[128] = (uint8_t)(drive_sio_checksum(bad, 128u) ^ 0x01u);
    send_sio_cmd(0x31u, 0x50u, 6u, 0u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 1u);
    fake_fpga_inject_rx(bad, 129u);
    drive_service_step();
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 1u);
    CHECK_EQ_U32(tx[0], 'N');

    send_sio_cmd(0x31u, 0x52u, 6u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(memcmp(tx + 2, payload, 128u) == 0);

    /* 0x21 Format single zeroes disk and returns 0xFF 0xFF ... */
    send_sio_cmd(0x31u, 0x21u, 0u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[0] == 'A' && tx[1] == 'C' && tx[2] == 0xFFu && tx[3] == 0xFFu && tx[4] == 0x00u);

    send_sio_cmd(0x31u, 0x52u, 6u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[2] == 0x00u && tx[129] == 0x00u);

    drive_eject(0);
}

static void test_atr_dd_ro_silence_and_speed(void)
{
    uint8_t tx[512];
    size_t  n;
    char    desc[16];

    CHECK(fpga_bus_init() == FPGA_OK);
    machine_config_init();
    drive_emulator_init();

    create_atr_file("/DDTEST.ATR", 256u, 8u, 0u, 0x33u);
    create_atr_file("/ROTEST.ATR", 128u, 8u, 1u, 0x77u);
    CHECK(drive_mount(1, "/DDTEST.ATR") == 0); /* D2 = 0x32 */
    CHECK(drive_mount(3, "/ROTEST.ATR") == 0); /* D4 = 0x34 */

    drive_describe(1, desc, sizeof(desc));
    CHECK(strcmp(desc, "RW DD") == 0);
    drive_describe(3, desc, sizeof(desc));
    CHECK(strcmp(desc, "RO SD") == 0);

    /* Unmounted D1 (0x31) and FujiNet (0x70) must be completely silent */
    send_sio_cmd(0x31u, 0x53u, 0u, 0u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 0u);
    send_sio_cmd(0x70u, 0x53u, 0u, 0u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 0u);

    /* DD sector 3 is 128 B; DD sector 4 is 256 B */
    send_sio_cmd(0x32u, 0x52u, 3u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[0] == 'A' && tx[1] == 'C');
    CHECK_EQ_U32(tx[2 + 10], (uint8_t)(0x33u ^ 3u ^ 10u));

    send_sio_cmd(0x32u, 0x52u, 4u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 259u); /* 'A', 'C', 256 B, checksum */
    CHECK(tx[0] == 'A' && tx[1] == 'C');
    CHECK_EQ_U32(tx[2 + 255], (uint8_t)(0x33u ^ 4u ^ 255u));
    CHECK_EQ_U32(tx[258], drive_sio_checksum(tx + 2, 256u));

    /* DD Get Status sets bit 5 (0x20) */
    send_sio_cmd(0x32u, 0x53u, 0u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 7u);
    CHECK_EQ_U32(tx[2], 0x30u); /* 0x10 motor + 0x20 DD */

    /* RO drive write -> cmd 'A', data 'A', then 'E' */
    uint8_t wrbuf[129];
    memset(wrbuf, 0x99u, 128u);
    wrbuf[128] = drive_sio_checksum(wrbuf, 128u);
    send_sio_cmd(0x34u, 0x50u, 2u, 0u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 1u);
    fake_fpga_inject_rx(wrbuf, 129u);
    drive_service_step();
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 2u);
    CHECK(tx[0] == 'A' && tx[1] == 'E');

    /* Unknown command -> NAK */
    send_sio_cmd(0x32u, 0x99u, 0u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 1u);
    CHECK_EQ_U32(tx[0], 'N');

    /* High-speed SIO (0x3F) + auto-baud sync */
    machine_set_drive_turbo(1u); /* Fast(6) -> POKEY div 0x06 */
    send_sio_cmd(0x32u, 0x3Fu, 0u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 4u); /* 'A', 'C', divisor, checksum */
    CHECK(tx[0] == 'A' && tx[1] == 'C' && tx[2] == 0x06u && tx[3] == 0x06u);
    CHECK_EQ_U32(fake_fpga_get_sio_tx_divisor(), drive_pokey_to_hw_divisor(0x06u));

    /* Switch back to standard via aux2 != 0 */
    send_sio_cmd(0x32u, 0x3Fu, 0u, 1u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 4u);
    CHECK_EQ_U32(fake_fpga_get_sio_tx_divisor(), drive_pokey_to_hw_divisor(0x28u));

    /* Auto-baud sync from hardware measured rx_divisor */
    fake_fpga_set_sio_rx_divisor(26u);
    send_sio_cmd(0x32u, 0x53u, 0u, 0u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 7u);
    CHECK_EQ_U32(fake_fpga_get_sio_tx_divisor(), 25u);
    fake_fpga_set_sio_rx_divisor(0u);

    /* Serial framing error discarded; following command still works */
    fake_fpga_set_sio_framing_err(1u);
    uint16_t junk[1] = { (1u << 8) | 0x32u };
    fake_fpga_inject_rx_words(junk, 1u);
    drive_service_step();
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 0u);
    send_sio_cmd(0x32u, 0x53u, 0u, 0u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 7u);

    drive_eject_all();
}

static void test_xfd_swap_and_xex_loader(void)
{
    uint8_t tx[256];
    size_t  n;

    CHECK(fpga_bus_init() == FPGA_OK);
    drive_emulator_init();

    /* Create a 4-sector raw XFD file */
    struct SimpleFile *f = alloc_sf();
    uint8_t sec[128];
    int wr = 0;
    CHECK(file_create("/RAW.XFD", f) == SimpleFile_OK);
    for (int s = 1; s <= 4; s++) {
        memset(sec, (uint8_t)(0x40 + s), 128u);
        CHECK(file_write(f, sec, 128, &wr) == SimpleFile_OK && wr == 128);
    }
    file_close(f);

    /* Create a 300-byte XEX file (0xFFFF header + 298 payload bytes -> 3 DOS sectors) */
    uint8_t xex[300];
    xex[0] = 0xFFu;
    xex[1] = 0xFFu;
    for (int i = 2; i < 300; i++) xex[i] = (uint8_t)(i & 0xFF);
    CHECK(file_create("/DEMO.XEX", f) == SimpleFile_OK);
    CHECK(file_write(f, xex, 300, &wr) == SimpleFile_OK && wr == 300);
    file_close(f);
    free(f);

    CHECK(drive_mount(0, "/DEMO.XEX") == 0);
    CHECK(drive_mount(2, "/RAW.XFD") == 0);

    /* Swap D1 <-> D3 and verify both FileX handles remain valid */
    drive_swap(0, 2);
    CHECK(strcmp(drive_mounted_name(0), "RAW.XFD") == 0);
    CHECK(strcmp(drive_mounted_name(2), "DEMO.XEX") == 0);

    /* D1 is now RAW.XFD -> sector 2 filled with 0x42 */
    send_sio_cmd(0x31u, 0x52u, 2u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[0] == 'A' && tx[1] == 'C' && tx[2] == 0x42u && tx[129] == 0x42u);

    /* D3 is now DEMO.XEX: test sectors 1, 2, $168, $169, $171, $172, $173 */
    send_sio_cmd(0x33u, 0x52u, 1u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[0] == 'A' && tx[1] == 'C' && tx[2] == 0x72u && tx[3] == 0x02u);

    /* Sector 2: bytes 0..50 from loader tail, bytes 51..127 must be 0 */
    send_sio_cmd(0x33u, 0x52u, 2u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[2 + 50] == 0x82u && tx[2 + 51] == 0x00u && tx[2 + 127] == 0x00u);

    /* Sector $168: 3 data sectors (300 = 125 + 125 + 50) */
    send_sio_cmd(0x33u, 0x52u, 0x68u, 0x01u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[2 + 1] == 3u && tx[2 + 2] == 0u);

    /* Sector $169: dir entry 0x42, count=3, start=$0171, name="DEMO    XEX" */
    send_sio_cmd(0x33u, 0x52u, 0x69u, 0x01u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[2 + 0] == 0x42u && tx[2 + 1] == 3u && tx[2 + 3] == 0x71u && tx[2 + 4] == 0x01u);
    CHECK(memcmp(tx + 2 + 5, "DEMO    XEX", 11u) == 0);

    /* Sector $171: first 125 bytes + link to $0172 + count 125 */
    send_sio_cmd(0x33u, 0x52u, 0x71u, 0x01u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(memcmp(tx + 2, xex, 125u) == 0);
    CHECK(tx[2 + 125] == 0x01u && tx[2 + 126] == 0x72u && tx[2 + 127] == 125u);

    /* Sector $173: final 50 bytes + link 0x0000 + count 50 */
    send_sio_cmd(0x33u, 0x52u, 0x73u, 0x01u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(memcmp(tx + 2, xex + 250, 50u) == 0);
    CHECK(tx[2 + 125] == 0x00u && tx[2 + 126] == 0x00u && tx[2 + 127] == 50u);

    drive_eject_all();
}

static void test_atx_image(void)
{
    /* Build a minimal valid AT8X image with track 0 containing:
     *  - Sector 1: clean (status 0x00) with known 128-byte payload
     *  - Sector 2: extended weak-data chunk (type 0x10) at offset 64
     * Track layout:
     *   0x00..0x2F : 48-byte file header (startData = 48)
     *   0x30..0x4F : 32-byte track header (track 0, 2 sectors, headerSize = 32)
     *   0x50..0x67 : sector list chunk (8 B hdr + 2*8 B sector headers = 24 B)
     *   0x68..0x6F : extended chunk (8 B: type 0x10, sectorIndex=1, weakOff=64)
     *   0x70..0x77 : 8-byte zero terminator chunk
     *   0x78..0xF7 : sector 1 data (128 B, rel offset 0x48 from track start)
     *   0xF8..0x177: sector 2 data (128 B, rel offset 0xC8 from track start) */
    uint8_t img[0x178];
    memset(img, 0, sizeof(img));

    /* File header */
    img[0] = 'A'; img[1] = 'T'; img[2] = '8'; img[3] = 'X';
    wr_le16(img + 4, 1u);     /* version */
    wr_le16(img + 6, 1u);     /* minVersion */
    img[18] = 0u;             /* density = 0 (SD: 18 spt, 128 bps) */
    wr_le32(img + 28, 48u);   /* startData */
    wr_le32(img + 32, sizeof(img));

    /* Track 0 header at offset 48 (0x30) */
    uint8_t *th = img + 0x30;
    wr_le32(th + 0, (uint32_t)(sizeof(img) - 0x30u)); /* size */
    wr_le16(th + 4, 0u);      /* type = track */
    th[8] = 0u;               /* trackNumber = 0 */
    wr_le16(th + 10, 2u);     /* sectorCount = 2 */
    wr_le32(th + 20, 32u);    /* headerSize = 32 */

    /* Sector list chunk at 0x50 (size = 24 = 8 + 2*8) */
    uint8_t *sl = img + 0x50;
    wr_le32(sl + 0, 24u);     /* next */
    wr_le16(sl + 4, 1u);      /* type = sector list */

    /* Sector 1 header at 0x58 */
    uint8_t *sh0 = img + 0x58;
    sh0[0] = 1u;              /* number = 1 */
    sh0[1] = 0x00u;           /* clean status */
    wr_le16(sh0 + 2, 1000u);  /* angular timev */
    wr_le32(sh0 + 4, 0x48u);  /* data offset relative to track start (0x30+0x48=0x78) */

    /* Sector 2 header at 0x60 */
    uint8_t *sh1 = img + 0x60;
    sh1[0] = 2u;              /* number = 2 */
    sh1[1] = 0x40u;           /* STS_EXTENDED (weak sector) */
    wr_le16(sh1 + 2, 3000u);  /* angular timev */
    wr_le32(sh1 + 4, 0xC8u);  /* data offset relative to track start (0x30+0xC8=0xF8) */

    /* Extended weak chunk at 0x68 (8 bytes) */
    uint8_t *ec = img + 0x68;
    wr_le32(ec + 0, 8u);      /* size */
    ec[4] = 0x10u;            /* type = weak bits */
    ec[5] = 1u;               /* sectorIndex = 1 (sector 2) */
    wr_le16(ec + 6, 64u);     /* weak start offset = 64 */
    /* 0x70..0x77 already 0 (terminator chunk) */

    for (int i = 0; i < 128; i++) {
        img[0x78 + i] = (uint8_t)(0x10u + i);
        img[0xF8 + i] = 0xAAu;
    }

    struct SimpleFile *f = alloc_sf();
    int wr = 0;
    CHECK(file_create("/PROT.ATX", f) == SimpleFile_OK);
    CHECK(file_write(f, img, (int)sizeof(img), &wr) == SimpleFile_OK && wr == (int)sizeof(img));
    file_close(f);
    free(f);

    CHECK(fpga_bus_init() == FPGA_OK);
    drive_emulator_init();
    CHECK(drive_mount(0, "/PROT.ATX") == 0);

    uint8_t tx[256];
    size_t  n;

    /* Clean sector 1 */
    send_sio_cmd(0x31u, 0x52u, 1u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[0] == 'A' && tx[1] == 'C');
    CHECK(memcmp(tx + 2, img + 0x78, 128u) == 0);
    CHECK_EQ_U32(tx[130], drive_sio_checksum(tx + 2, 128u));

    /* Weak sector 2: bytes 0..63 untouched (0xAA), tail randomized */
    send_sio_cmd(0x31u, 0x52u, 2u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[0] == 'A' && tx[1] == 'E'); /* status 0x40 non-zero -> error */
    CHECK(memcmp(tx + 2, img + 0xF8, 64u) == 0);
    int diff_tail = 0;
    for (int i = 64; i < 128; i++) {
        if (tx[2 + i] != 0xAAu) diff_tail++;
    }
    CHECK(diff_tail > 0);

    /* Missing sector 3 -> 'E' and Get Status reports inverted FDC 0xEF (~0x10) */
    send_sio_cmd(0x31u, 0x52u, 3u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 131u);
    CHECK(tx[0] == 'A' && tx[1] == 'E');

    send_sio_cmd(0x31u, 0x53u, 0u, 0u);
    n = fake_fpga_drain_tx(tx, sizeof(tx));
    CHECK_EQ_U32((uint32_t)n, 7u);
    CHECK_EQ_U32(tx[3], 0xEFu);

    drive_eject_all();
}

static void test_irq_dispatch_and_sd_removal(void)
{
    CHECK(fpga_bus_init() == FPGA_OK);
    drive_emulator_init();

    /* Exercise shared FPGA EXTI dispatcher with both POT and SIO pending */
    TX_EVENT_FLAGS_GROUP dummy_created;
    (void)dummy_created;
    /* g_fpga_events is created in app_threads_create(); create it here if not yet */
    UINT cr = tx_event_flags_create(&g_fpga_events, "t_drive_fpga_ev");
    fpga_irq_enable((uint16_t)((1u << IRQ_SIO_CMD_BIT) |
                               (1u << IRQ_SIO_RX_BIT) |
                               (1u << IRQ_POT_RESET_LH_BIT)));
    fake_fpga_raise_irq((uint16_t)((1u << IRQ_SIO_CMD_BIT) |
                                   (1u << IRQ_SIO_RX_BIT) |
                                   (1u << IRQ_POT_RESET_LH_BIT)));
    fpga_irq_isr_arm(0);
    fpga_irq_isr_dispatch();
    CHECK(fpga_irq_pending() != 0u);  /* unarmed ISR must not touch FPGA or events */
    fpga_irq_isr_arm(1);
    fpga_irq_isr_dispatch();
    CHECK_EQ_U32(fpga_irq_pending(), 0u);
    ULONG got = 0u;
    CHECK(tx_event_flags_get(&g_fpga_events, EVT_SIO_CMD | EVT_SIO_RX,
                             TX_AND_CLEAR, &got, TX_NO_WAIT) == TX_SUCCESS);
    fpga_irq_isr_arm(0);
    if (cr == TX_SUCCESS) {
        tx_event_flags_delete(&g_fpga_events);
    }

    /* SD removal quiescing: mounted drive is ejected cleanly when card pulls */
    create_atr_file("/PULL.ATR", 128u, 4u, 0u, 0x11u);
    CHECK(drive_mount(0, "/PULL.ATR") == 0);
    CHECK(drive_is_mounted(0));
    sd_unmount();
    drive_service_step();
    CHECK(!drive_is_mounted(0));

    uint8_t tx[32];
    send_sio_cmd(0x31u, 0x53u, 0u, 0u);
    CHECK_EQ_U32((uint32_t)fake_fpga_drain_tx(tx, sizeof(tx)), 0u);
}

void run_drive_tests(void)
{
    CHECK(tx_event_flags_create(&s_sd_ev, "t_drive_sd") == TX_SUCCESS);
    sd_media_attach(sd_media_hw_host(), s_arena, DRIVE_TEST_ARENA_BYTES, &s_sd_ev);
    sd_mount_fresh();

    test_atr_sd_rw_format_and_percom();
    test_atr_dd_ro_silence_and_speed();
    test_xfd_swap_and_xex_loader();
    test_atx_image();
    test_irq_dispatch_and_sd_removal();

    sd_media_detach();
    tx_event_flags_delete(&s_sd_ev);
}
