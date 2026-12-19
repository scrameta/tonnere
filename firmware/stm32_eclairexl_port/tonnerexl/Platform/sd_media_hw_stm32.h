/*
 * sd_media_hw_stm32.h — board SD media adapter (SDIO socket).
 *
 * Implements the sd_media_hw_t adapter for the SDIO card socket: PC13 card
 * detect, PD3 write protect, SDIO + ST FileX driver, and the block-0 readback
 * probe that proves the 4-bit data path. Selected by the target CMake build;
 * the Linux build compiles Platform/sd_media_hw_host.c instead.
 */
#ifndef SD_MEDIA_HW_STM32_H
#define SD_MEDIA_HW_STM32_H

#include "sd_media.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The board adapter, for platform_sd_media_hw() / sd_media_attach(). */
const sd_media_hw_t *sd_media_hw_stm32(void);

/* Read the raw card-detect pin (1 = card seated). Exposed for diagnostics. */
int sd_media_hw_stm32_present(void);

#ifdef __cplusplus
}
#endif
#endif /* SD_MEDIA_HW_STM32_H */
