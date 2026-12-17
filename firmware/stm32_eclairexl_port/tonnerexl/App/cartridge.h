/*
 * cartridge.h — Atari .CAR cartridge loader (ported from EclaireXL cartridge.c).
 *
 * Streams a .CAR file through SimpleFile into FPGA SDRAM at 0x500000
 * (CART_STORE_PHYS_WORD = 0x280000, matching address_decoder.vhdl
 * SDRAM_CART_ADDR), and updates the FPGA CART mode register via machine_config.
 */
#ifndef TONNEREXL_CARTRIDGE_H
#define TONNEREXL_CARTRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct SimpleFile;

/* Physical word address in FPGA SDRAM block 0 for cartridge ROMs:
 * SDRAM byte 0x500000..0x6FFFFF (up to 2 MB, word 0x280000). */
#define CART_STORE_PHYS_WORD 0x280000u
#define CART_STORE_APERTURE  1

/* Emulated cartridge mode codes (match CartLogic.vhdl / EclaireXL cartridge.c). */
#define TC_MODE_OFF        0x00u
#define TC_MODE_8K         0x01u
#define TC_MODE_ATARIMAX1  0x02u
#define TC_MODE_ATARIMAX8  0x03u
#define TC_MODE_OSS        0x04u
#define TC_MODE_SDX64      0x08u
#define TC_MODE_DIAMOND64  0x09u
#define TC_MODE_EXPRESS64  0x0Au
#define TC_MODE_ATRAX128   0x0Cu
#define TC_MODE_WILLIAMS64 0x0Du
#define TC_MODE_16K        0x21u
#define TC_MODE_MEGAMAX16  0x22u
#define TC_MODE_BLIZZARD   0x23u
#define TC_MODE_SIC        0x24u
#define TC_MODE_MEGA_16    0x28u
#define TC_MODE_MEGA_32    0x29u
#define TC_MODE_MEGA_64    0x2Au
#define TC_MODE_MEGA_128   0x2Bu
#define TC_MODE_MEGA_256   0x2Cu
#define TC_MODE_MEGA_512   0x2Du
#define TC_MODE_MEGA_1024  0x2Eu
#define TC_MODE_MEGA_2048  0x2Fu
#define TC_MODE_XEGS_32    0x30u
#define TC_MODE_XEGS_64    0x31u
#define TC_MODE_XEGS_128   0x32u
#define TC_MODE_XEGS_256   0x33u
#define TC_MODE_XEGS_512   0x34u
#define TC_MODE_XEGS_1024  0x35u
#define TC_MODE_SXEGS_32   0x38u
#define TC_MODE_SXEGS_64   0x39u
#define TC_MODE_SXEGS_128  0x3Au
#define TC_MODE_SXEGS_256  0x3Bu
#define TC_MODE_SXEGS_512  0x3Cu
#define TC_MODE_SXEGS_1024 0x3Du

/* Parse a .CAR file opened in `file`, stream its ROM image into SDRAM, and
 * return the CartLogic mode byte (non-zero on success, 0 on error/unsupported).
 * Does NOT call machine_set_cart_mode() itself — use cartridge_load_and_select()
 * or apply the returned mode with machine_set_cart_mode(). */
uint8_t cartridge_load_car(struct SimpleFile *file);

/* Load a .CAR file, apply its mode to the FPGA, and record its display name.
 * Returns the active mode byte (0 if loading failed; previous cart is unchanged
 * on error). */
uint8_t cartridge_load_and_select(struct SimpleFile *file);

/* Disable emulated cartridge (CART = 0) and clear the recorded cart name. */
void cartridge_eject(void);

/* Name of the currently loaded cartridge, or "NONE" when no cart is active. */
const char *cartridge_name(void);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_CARTRIDGE_H */
