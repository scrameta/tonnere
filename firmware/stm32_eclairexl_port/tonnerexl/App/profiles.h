/*
 * profiles.h — 4-profile settings + per-profile OS/BASIC/Freezer ROM storage.
 *
 * Mirrors EclaireXL's 4-profile system on MegaXE/TonnereXL (STM32F407ZET6 512 KB):
 *   - STM32F407ZET6 internal Flash Sectors 6..7 (256 KB total, 0x08040000..0x0807FFFF):
 *       Sector 6 (0x08040000, 128 KB): Profiles 1..4 (4 x 32 KB sub-slots)
 *       Sector 7 (0x08060000, 128 KB): Shared 64 KB Turbo Freezer ROM
 *   - SD card overrides:
 *       /TONNERE.CFG (plain text key=value settings, editable on a PC)
 *       /roms/ataribas.rom, /roms/atarixl.rom, /roms/freezer.rom (or root /)
 *   - SDRAM ROM targets (matching address_decoder.vhdl low_memory=0):
 *       BASIC   (8 KB)  -> word 0x380000 (SDRAM byte 0x700000)
 *       OS      (16 KB) -> word 0x382000 (SDRAM byte 0x704000)
 *       Freezer (64 KB) -> word 0x250000 (SDRAM byte 0x4A0000)
 *       Staging (128 KB)-> word 0x390000 (SDRAM byte 0x720000, Sector 6 RMW scratch)
 */
#ifndef TONNEREXL_PROFILES_H
#define TONNEREXL_PROFILES_H

#include <stdint.h>

struct SimpleFile;

#ifdef __cplusplus
extern "C" {
#endif

#define PROFILE_MIN           1
#define PROFILE_MAX           4
#define PROFILE_COUNT         4
#define PROFILE_SUBSLOT_BYTES (32u * 1024u)

/* Aperture 1 physical word addresses matching address_decoder.vhdl (low_memory=0)
 * and fsmc_adaptor.vhdl:
 *   - SDRAM (ext=0x00): BASIC 0x700000, OS 0x704000, Freezer 0x4A0000
 *   - Writable Block RAM (ext=0x28, 8-bit wide): OS 0x0000, BASIC 0xC000 */
#define ROM_APERTURE             1
#define ROM_BASIC_PHYS_WORD      0x380000u   /* SDRAM byte 0x700000 (8 KB)   */
#define ROM_OS_PHYS_WORD         0x382000u   /* SDRAM byte 0x704000 (16 KB)  */
#define ROM_FREEZER_PHYS_WORD    0x250000u   /* SDRAM byte 0x4A0000 (64 KB)  */
#define ROM_STAGE_PHYS_WORD      0x390000u   /* SDRAM byte 0x720000 (128 KB) */
#define ROM_BRAM_OS_PHYS_WORD    0x0A000000u /* Block RAM ext=0x28 +0x0000   */
#define ROM_BRAM_BASIC_PHYS_WORD 0x0A006000u /* Block RAM ext=0x28 +0xC000   */

#define ROM_BASIC_BYTES          0x2000u     /*  8 KB BASIC ROM              */
#define ROM_OS_BYTES             0x4000u     /* 16 KB XL/XE OS ROM           */
#define ROM_OS800_BYTES          0x2800u     /* 10 KB 400/800 OS ROM         */
#define ROM_FREEZER_BYTES        0x10000u    /* 64 KB Turbo Freezer ROM      */

/* Return values from profile_load_rom_file(). */
enum profile_rom_kind {
    ROM_KIND_ERR     = 0,
    ROM_KIND_OS      = 1,
    ROM_KIND_BASIC   = 2,
    ROM_KIND_FREEZER = 3
};

/* Bitmask returned by profile_load_sd(). */
#define PROF_SD_SETTINGS  (1u << 0)
#define PROF_SD_ROMS      (1u << 1)
#define PROF_SD_FREEZER   (1u << 2)

/* Reset in-memory profile/ROM tracking state (call at boot before loading). */
void profiles_init(void);

/* Active profile index (1..4). */
int  profile_active(void);
void profile_set_active(int profile);

/* Cached check (1 = valid saved profile in flash, 0 = empty/corrupt). */
int  profile_slot_valid(int profile);
void profile_invalidate_slot_cache(void);

/* Human-readable summary of last loaded OS/ROM name for the F12 ROM: entry. */
const char *profile_rom_name(void);
int         profile_has_os_rom(void);
int         profile_has_basic_rom(void);
int         profile_has_freezer_rom(void);

/* Load a .ROM file from an open SimpleFile into SDRAM, auto-detecting type by
 * file size (16 KB XL OS, 10 KB 800 OS, 8 KB BASIC, 64 KB Turbo Freezer).
 * Returns ROM_KIND_* (ROM_KIND_ERR on invalid size or I/O error). */
enum profile_rom_kind profile_load_rom_file(struct SimpleFile *f);

/* Load Profile (1..4) settings + per-profile BASIC/OS ROMs + shared Freezer ROM
 * from STM32 internal flash. If apply_video != 0, applies video/PLL too.
 * Returns 0 if the profile slot contained valid saved data, -1 if blank/corrupt
 * (in which case current settings remain untouched, though a valid shared
 * Freezer ROM in Sector 7 is still loaded). */
int profile_load_flash(int profile, int apply_video);

/* Save current machine_config settings + loaded BASIC/OS ROMs into Profile
 * (1..4) flash sector (and shared Freezer ROM sector if newly loaded from SD).
 * Returns 0 on success, -1 on flash/SDRAM error. */
int profile_save_flash(int profile);

/* Load optional SD-card overrides (/TONNERE.CFG and /roms/{ataribas,atarixl,
 * freezer}.rom or root equivalents). Returns a PROF_SD_* bitmask of what was
 * applied (0 if SD not mounted or no override files found). */
unsigned profile_load_sd(int apply_video);

/* Write current machine_config settings to /TONNERE.CFG on the SD card.
 * Returns 0 on success, -1 if SD not mounted or write fails. */
int profile_save_sd(void);

/* Flash a 256 KB ROM/profile pack (2 x 128 KB sectors matching STM32F407ZET6
 * Sectors 6..7 at 0x08040000..0x0807FFFF, created by tools/make_profiles_image.py)
 * from an open SD file:
 *   0x00000..0x1FFFF (Sector 6): Profiles 1..4 (4 x 32 KB sub-slots)
 *   0x20000..0x3FFFF (Sector 7): Shared 64 KB Turbo Freezer ROM
 * Verifies every non-empty slot's magic + CRC32 BEFORE erasing any flash
 * sector; empty (0xFFFFFFFF) slots preserve existing flash contents. Returns
 * number of flashed slots (>=0) on success, or -1 on invalid/corrupt file. */
#define PROFILE_PACK_SECTOR_BYTES  (128u * 1024u)
#define PROFILE_PACK_FREEZER_OFF   PROFILE_PACK_SECTOR_BYTES
#define PROFILE_PACK_BYTES         (2u * PROFILE_PACK_SECTOR_BYTES)
int profile_flash_pack_file(struct SimpleFile *f);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_PROFILES_H */
