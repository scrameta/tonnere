/*
 * freeze.h — portable freeze / snapshot service (Phase 4).
 *
 * Port of EclaireXL's freeze()/restore()/freeze_save()/freeze_load()
 * (firmware_eclairexl/freeze.h, a800/freeze.c). The reference moved 64 KB
 * through the ZPU's private pointers; here everything goes through fpga_bus.h
 * and SimpleFile, so the same code runs on Linux against the fake FPGA and the
 * fake card.
 *
 * The RAM copy skips $D000-$D7FF, exactly as the reference does. That is not an
 * optimisation: on real hardware that 2 KB is GTIA, POKEY, ANTIC and PIA, so
 * reading it strobes I/O instead of copying RAM, and writing it pokes hardware.
 * The registers are saved separately from the read-only write mirror and put
 * back with byte writes. Payload is therefore 0xD000 + 0x2800 = 63488 bytes.
 *
 * What the reference does that this port deliberately does NOT:
 *   - it blanks the screen and installs its own display list at $0600 to show a
 *     "frozen" pattern. Here presentation belongs to console_text/menu_status,
 *     which already draw through the same window; two owners of screen memory
 *     would fight.
 *   - it zeroes the custom-chip registers after backing them up. With the core
 *     paused that is unnecessary, and it would silence POKEY audio the menu may
 *     still want.
 *
 * What is NOT captured yet (both need an FPGA interface that v0.7 lacks):
 *   - 6502 A/X/Y/S/SP/PC: restore leaves the CPU at its reset vector.
 *   - PIA1 PORTB ($D301), the RAM-mirror / base-RAM / bank config the reference
 *     saved at store[0xD300] and set to 0xFF during the copy. Without it a
 *     snapshot of a banked machine (SIDE3, 130XE-style) restores the RAM but not
 *     the banking that made it visible.
 *     TODO(mark): RTL interface for both, then contract v0.8.
 *
 * There is deliberately no in-RAM snapshot buffer: 64 KB does not fit in the
 * target's remaining SRAM (~25 KB free), so every operation streams through a
 * 512-byte staging page straight between the Atari window and its destination.
 * A snapshot therefore exists only in FPGA SDRAM (the freezer button) or in a
 * file (the menu). The bus lock is taken per chunk, not per snapshot.
 */
#ifndef TONNEREXL_FREEZE_H
#define TONNEREXL_FREEZE_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FREEZE_CHUNK_BYTES    512u   /* one staging page */

/* RAM actually copied, and the address span it covers. */
#define FREEZE_RAM_PAYLOAD  0xF800u  /* 63488: 0x0000-0xCFFF + 0xD800-0xFFFF */
#define FREEZE_RAM_SPAN     0x10000u

/* Image layout, byte-oriented and versioned so an old or foreign card cannot
 * be misread: 128-byte header, then the RAM payload in the two segments above.
 *   0   u32 magic 'FRZ1'    4  u32 version (1)   8  u32 payload_bytes
 *   12  gtia[32]  ($D000-$D01F write mirror)
 *   44  pokey[32] ($D200-$D21F, POKEY1+POKEY2 mirror, as the reference)
 *   76  antic[16] ($D400-$D40F, as the reference)
 *   92  portb[4]  (reserved, zero — see header note)
 *   96  cpu[8]    (reserved, zero — see header note)
 *   104 ... spare, zero
 * Fields are read and written byte by byte, so no compiler padding can change
 * the on-media format.
 */
#define FREEZE_HEADER_BYTES 128u
#define FREEZE_MAGIC        0x315A5246u  /* "FRZ1" stored little-endian */
#define FREEZE_VERSION      1u
#define FREEZE_IMAGE_BYTES  (FREEZE_HEADER_BYTES + FREEZE_RAM_PAYLOAD)

/* Default home of the in-FPGA snapshot store: SDRAM block 0 byte 0x450000 —
 * the address EclaireXL used — as a physical *word* address for
 * fpga_aperture_seek(). */
#define FREEZE_STORE_PHYS_WORD 0x228000u
#define FREEZE_STORE_APERTURE  1

/* 0 on success, negative on failure (detail in freeze_last_error()). Pause the
 * core first: capturing while the 6502 runs produces a torn image, which is
 * what the reference's "CPU should be frozen before calling these" guarded. */
int freeze_capture_to_store(uint32_t phys_word, int aperture);
int freeze_restore_from_store(uint32_t phys_word, int aperture);

/* Same through the portable SimpleFile API, so the host build writes a real
 * FileX file on the fake card and the menu can offer "save to /FROZEN.SAV".
 * freeze_save() creates the file if needed (file_create) and fails outright on
 * a write-protected volume rather than reporting success. */
int freeze_save(const char *path);
int freeze_load(const char *path);

/* Convenience for the freezer button: the default store address. */
int freeze_capture_default(void);
int freeze_restore_default(void);

/* Last failure: an fpga_status_t value, or -1 for a file/format error. */
int freeze_last_error(void);

/* Bytes moved by the last operation (header + payload). */
uint32_t freeze_last_bytes(void);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_FREEZE_H */
