/*
 * atari_drive_emulator.h — TonnereXL SIO floppy drive emulator (D1-D4).
 *
 * Emulates up to 4 Atari SIO disk drives (device IDs 0x31..0x34) over the
 * FPGA's sio_handler UART FIFO, supporting:
 *  - ATR (SD / ED / DD, read / write / write-verify / format / PERCOM)
 *  - XFD (raw 128-byte sector images)
 *  - XEX (synthetic DOS 2.5 boot loader + executable streaming)
 *  - ATX (protected disk images with rotational timing & weak sectors)
 *  - High-speed SIO (0x3F US Doubler divisor + hardware auto-baud sync)
 *
 * Thread safety:
 *  - All slot mount/eject/swap/query calls and SIO command execution are
 *    serialised by a priority-inheritance ThreadX mutex (s_drive_mutex)
 *    acquired strictly outside SimpleFile and FPGA bus locks.
 *  - Unmounted drive slots remain completely silent on the SIO bus so an
 *    external SIO peripheral (such as the board's ESP32 FujiNet) can serve
 *    those drive IDs without contention.
 */
#ifndef TONNEREXL_ATARI_DRIVE_EMULATOR_H
#define TONNEREXL_ATARI_DRIVE_EMULATOR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DRIVE_MAX_DRIVES 4

/* Default standard SIO POKEY divisor (19200 baud: AUDF = 0x28 -> HW reg 0x5D). */
#define DRIVE_SIO_DIV_STANDARD 0x28u

/* One-time initialisation (creates drive mutex, clears all 4 slots, programs
 * sio_handler default baud divisor). Safe to call again in host tests. */
void drive_emulator_init(void);

/* Re-apply sio_handler default divisor after an FPGA MASTER_RESET_N (e.g.
 * Si5351 video mode switch) and reset any partial SIO frame state. */
void drive_emulator_on_fpga_reset(void);

/* Mount a disk image (.ATR, .XFD, .XEX, .ATX) from the SD filesystem into
 * slot `drive` (0..3 = D1..D4). Closes any previously mounted image in that
 * slot. Returns 0 on success, -1 on open/format error (slot left empty). */
int  drive_mount(int drive, const char *path);

/* Eject and close the image in slot `drive` (0..3). Safe if already empty. */
void drive_eject(int drive);

/* Eject and close all 4 drive slots (e.g. on SD card removal). */
void drive_eject_all(void);

/* Swap two drive slots (0..3) without moving underlying FileX FX_FILE nodes. */
void drive_swap(int drive_a, int drive_b);

/* Query mounted drive metadata (thread-safe; returns "" if empty/invalid). */
int         drive_is_mounted(int drive);
const char *drive_mounted_name(int drive);
const char *drive_mounted_path(int drive);

/* Format short EclaireXL-style description ("NONE", "RW SD", "RO MD", "RW DD",
 * "RO XD") into `buf` (at least 8 bytes). */
void drive_describe(int drive, char *buf, size_t cap);

/* Non-blocking SIO service step: drains available words from the FPGA SIO RX
 * FIFO and executes any complete SIO command/data frames. Called by the drive
 * thread on EVT_SIO_CMD / EVT_SIO_RX and directly by host unit tests. */
void drive_emulator_service(void);

/* Atari SIO ones'-complement carry-wrap checksum (exposed for unit tests). */
uint8_t drive_sio_checksum(const uint8_t *buf, size_t len);

/* Convert a POKEY AUDF divisor (e.g. 0x28 standard, 0x06..0x00 turbo) to the
 * hardware sio_handler divisor register value: ((pokey_div + 6) << 1) + 1. */
uint8_t drive_pokey_to_hw_divisor(uint8_t pokey_div);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_ATARI_DRIVE_EMULATOR_H */
