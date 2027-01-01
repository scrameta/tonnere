/*
 * fpga_bus_map.h — TonnereXL FSMC/FPGA register map (native 16-bit).
 *
 * v0.4: aperture-banked addressing. Two banked RAM apertures + a fixed region.
 * See docs/fpga_interface.md §2.
 *
 * FSMC A22..A19 select the region:
 *   A22=0                  -> Aperture 1 (8 MB window, A21..A0)
 *   A22=1, A22..A19!=1111  -> Aperture 2 (7 MB window)
 *   A22..A19 = 1111        -> Fixed region (1 MB, never banked)
 * Within the fixed region, offset bits A18..A16 pick the slot:
 *   000 -> Atari window (64K x 16-bit words = 128 KB; low byte = live Atari
 *          read/write data, high byte = cached GTIA/POKEY/ANTIC write mirror),
 *   110 -> SIO handler,   111 -> Register file.
 * Each aperture's high physical bits A29..A22 come from an 8-bit extension
 * register (APERTURE1_EXT / APERTURE2_EXT); phys = EXT[7:0] & FSMC_A21..A0.
 *
 * Values marked TODO(mark) are firmware defaults the RTL/board finalises.
 */
#ifndef TONNEREXL_FPGA_BUS_MAP_H
#define TONNEREXL_FPGA_BUS_MAP_H

#include <stdint.h>

/* ------------------------------------------------------------------ */
/* Physical base. FSMC Bank1 NE1.                                      */
/* ------------------------------------------------------------------ */
#ifndef FPGA_BUS_BASE
#define FPGA_BUS_BASE  0x60000000u
#endif

/* --- Banked RAM apertures (byte offsets within the FSMC window) ---- */
/* Aperture 1: A22=0,          byte 0x000_0000 .. 0x07F_FFFF (8 MB).    */
/* Aperture 2: A22=1 (!=1111), byte 0x080_0000 .. 0x0EF_FFFF (7 MB).    */
#define FPGA_APERTURE1_BASE  0x00000000u
#define FPGA_APERTURE2_BASE  0x00800000u

/* --- Fixed region slots (byte offsets; never banked) --------------- */
/* Fixed region = FSMC A22..A19=1111 (word 0x780000 = byte 0xF00000).  */
/* Slot = offset bits A18..A16: 000 Atari / 110 SIO / 111 regs.        */
#define FPGA_WIN_ATARI   0x00F00000u   /* slot 000: 64K x 16-bit Atari window (128 KB) */
#define FPGA_WIN_SIO     0x00FC0000u   /* slot 110: SIO handler         */
#define FPGA_WIN_REGS    0x00FE0000u   /* slot 111: 16-bit register file*/

#define FPGA_WIN_ATARI_BYTES  0x10000u /* 64 KB Atari logical address space */

/* Aperture window sizes in bytes (aperture 1 = 8 MB, aperture 2 = 7 MB). */
#define FPGA_WIN_APERTURE1_BYTES 0x800000u
#define FPGA_WIN_APERTURE2_BYTES 0x700000u

/* A register's absolute uint16* address, given its logical index. */
#define FPGA_REG_ADDR(idx) \
    ((volatile uint16_t *)(FPGA_BUS_BASE + FPGA_WIN_REGS + ((uint32_t)(idx) * 2u)))

/* 16-bit word-per-Atari-byte view of the 64 KB Atari address space (contract
 * v0.9, §8). On STM32F407 16-bit FSMC, NBL[1:0] is always driven low (00) on
 * reads and HADDR[0] is not wired to the FPGA, so byte-packed addressing cannot
 * distinguish odd vs even Atari read addresses. Mapping one Atari byte per
 * 16-bit FSMC word puts the full 16-bit Atari address on FSMC_A[15:0]:
 *   - Read  w = FPGA_ATARI_WORD[addr] (16-bit LDRH):
 *       w & 0xFF         -> live Atari byte at addr (RAM/ROM/PIA/GTIA/POKEY/ANTIC)
 *       (w >> 8) & 0xFF  -> cached write-only custom-chip register at addr
 *                           (CACHE_GTIA / CACHE_POKEY / CACHE_ANTIC; 0xFF elsewhere)
 *   - Write *FPGA_ATARI_BYTE_W(addr) = val (8-bit STRB at even byte 2*addr):
 *       drives FSMC_NBL="10" so the RTL issues a true 8-bit write to `addr`
 *       without touching `addr + 1`. (FPGA_ATARI_WORD is const to prevent
 *       accidental 16-bit STRH writes.) */
#define FPGA_ATARI_WORD \
    ((volatile const uint16_t *)(FPGA_BUS_BASE + FPGA_WIN_ATARI))
#define FPGA_ATARI_BYTE_W(addr) \
    ((volatile uint8_t *)(FPGA_BUS_BASE + FPGA_WIN_ATARI + ((uint32_t)(addr) << 1)))

/* SIO handler register absolute address, given its logical index. */
#define FPGA_SIO_ADDR(idx) \
    ((volatile uint16_t *)(FPGA_BUS_BASE + FPGA_WIN_SIO + ((uint32_t)(idx) * 2u)))

/* Aperture window base as uint16* (for streaming after setting EXT). */
#define FPGA_APERTURE1_ADDR \
    ((volatile uint16_t *)(FPGA_BUS_BASE + FPGA_APERTURE1_BASE))
#define FPGA_APERTURE2_ADDR \
    ((volatile uint16_t *)(FPGA_BUS_BASE + FPGA_APERTURE2_BASE))
#define FPGA_APERTURE1_ADDR8 \
    ((volatile uint8_t *)(FPGA_BUS_BASE + FPGA_APERTURE1_BASE))
#define FPGA_APERTURE2_ADDR8 \
    ((volatile uint8_t *)(FPGA_BUS_BASE + FPGA_APERTURE2_BASE))

/* ------------------------------------------------------------------ */
/* Register indices                                                    */
/* ------------------------------------------------------------------ */
enum fpga_reg_index {
    /* identity (R) */
    REG_IFACE_MAGIC = 0,
    REG_IFACE_VERSION,
    /* machine control (W) */
    REG_CONTROL,
    REG_RAMCONFIG,
    REG_PERFORMANCE,
    REG_CART,
    REG_VIDEO,
    /* keyboard (W) */
    REG_KBD0,
    REG_KBD1,
    REG_KBD2,
    REG_KBD3,
    REG_KBD_SPECIAL,      /* W: shift/ctrl/break (KR2 non-matrix keys) */
    /* console keys (Start/Select/Option) — inject/phys */
    REG_CONSOLE_INJECT,   /* W */
    REG_CONSOLE_PHYS,     /* R */
    /* joysticks — inject/phys (digital) */
    REG_JOY01,            /* W: inject joy 0+1 */
    REG_JOY23,            /* W: inject joy 2+3 */
    REG_JOY01_PHYS,       /* R: physical joy ports 0+1 */
    REG_JOY23_PHYS,       /* R: physical joy ports 2+3 */
    /* paddles: the live path is the PADDLE_ADC DMA stream below */
    REG_POT_TRIGGER_SET,  /* W: bits 7:0 OR into POT trigger latches (test) */
    REG_CORE_OPTIONS,     /* W: index 19 — what the user turned off (0 = all on) */
    /* freezer debug (W) */
    REG_FREEZE_ADDR,
    REG_FREEZE_DATA_CTRL,
    /* interrupt controller */
    REG_IRQ_ENABLE,       /* RW */
    REG_IRQ_PENDING,      /* R  */
    REG_IRQ_CLEAR,        /* W0C: write the mask of bits to KEEP (0 clears) */
    /* debug scratch (RW) */
    REG_DEBUG0,
    REG_DEBUG1,
    REG_DEBUG2,
    REG_DEBUG3,
    /* Aperture extension registers: 8-bit high physical address (A29..A22)
     * for each banked RAM aperture. phys = EXT[7:0] & FSMC_A21..A0. Write-only;
     * firmware shadows the values. See docs/fpga_interface.md §2.2. */
    REG_APERTURE1_EXT,   /* aperture 1 (A22=0, 8 MB window) */
    REG_APERTURE2_EXT,   /* aperture 2 (A22=1 !=1111, 7 MB window) */

    /* Physical paddle ADC stream (W; ADC2->DMA2 circular target).
     * Sixteen CONSECUTIVE 16-bit write-only regs (contract v0.7): the DMA
     * streams the 16-rank dummy-interleaved scan, rank n -> PADDLE_ADCn,
     * with MINC=1/NDTR=16/CIRC=1. Even slots = dummy conversion (value must
     * be accepted but is unused); odd slot 2r+1 = Atari paddle r.
     * data[11:0] = right-aligned unsigned 12-bit sample, bits 15:12 ignored
     * by the FPGA. Contiguity is load-bearing — do not reorder.
     * See docs/fpga_interface.md §3 "Physical paddle ADC stream". */
    REG_PADDLE_ADC0,     /* index 31 — dummy (ADC CH14/PC4) */
    REG_PADDLE_ADC1,     /* index 32 — paddle 0 (PC0) */
    REG_PADDLE_ADC2,     /* index 33 — dummy */
    REG_PADDLE_ADC3,     /* index 34 — paddle 1 (PC1) */
    REG_PADDLE_ADC4,     /* index 35 — dummy */
    REG_PADDLE_ADC5,     /* index 36 — paddle 2 (PC2) */
    REG_PADDLE_ADC6,     /* index 37 — dummy */
    REG_PADDLE_ADC7,     /* index 38 — paddle 3 (PC3) */
    REG_PADDLE_ADC8,     /* index 39 — dummy */
    REG_PADDLE_ADC9,     /* index 40 — paddle 4 (PA0) */
    REG_PADDLE_ADC10,    /* index 41 — dummy */
    REG_PADDLE_ADC11,    /* index 42 — paddle 5 (PA1) */
    REG_PADDLE_ADC12,    /* index 43 — dummy */
    REG_PADDLE_ADC13,    /* index 44 — paddle 6 (PA4) */
    REG_PADDLE_ADC14,    /* index 45 — dummy */
    REG_PADDLE_ADC15,    /* index 46 — paddle 7 (PA5) */

    /* Audio ADC stream (W; second ADC->DMA2 circular target).
     * Four CONSECUTIVE 16-bit write-only regs, same pattern as the paddle
     * stream. Timer-triggered 4-rank scan at ~44.1 kHz/channel (CONT=0).
     * Moved from idx 39-42 by contract v0.7 (paddle block widened to 16). */
    REG_AUDIO_ADC0,      /* index 47 */
    REG_AUDIO_ADC1,
    REG_AUDIO_ADC2,
    REG_AUDIO_ADC3,      /* index 50 */

    REG_CORE_FEATURES,   /* R: index 51 — what this FPGA build has */

    /* PokeyMAX settings store (RW): bits 15:0 of word 0 first. pokeycfg on
     * the Atari writes the same store. All 0 = the core's defaults. */
    REG_POKEYMAX_SET0,   /* index 52 */
    REG_POKEYMAX_SET1,
    REG_POKEYMAX_SET2,
    REG_POKEYMAX_SET3,   /* index 55 */

    REG_COUNT
};

/* Compile-time guarantee of the contiguity the DMA contract relies on. */
_Static_assert(REG_PADDLE_ADC15 - REG_PADDLE_ADC0 == 15, "paddle ADC regs must be contiguous");
_Static_assert(REG_AUDIO_ADC3  - REG_AUDIO_ADC0  == 3, "audio ADC regs must be contiguous");
_Static_assert(REG_CORE_OPTIONS == 19 && REG_CORE_FEATURES == 51, "core option indices must match fpga_interface.md");
_Static_assert(REG_POKEYMAX_SET0 == 52 && REG_POKEYMAX_SET3 == 55, "PokeyMAX settings indices must match fpga_interface.md");
_Static_assert(REG_PADDLE_ADC0 == 31, "paddle ADC base index must match fpga_interface.md");
_Static_assert(REG_AUDIO_ADC0  == 47, "audio ADC base index must match fpga_interface.md v0.7");

/* Absolute FSMC halfword addresses of the two DMA destinations.
 * These are the exact byte addresses quoted in fpga_interface.md §3:
 *   PADDLE_ADC0 = 0x60FE_003E   AUDIO_ADC0 = 0x60FE_005E
 * Kept as macros so the ADC/DMA driver can hand them straight to the DMA
 * memory-address field without recomputing the aperture math. */
#define FPGA_PADDLE_ADC_ADDR  FPGA_REG_ADDR(REG_PADDLE_ADC0)
#define FPGA_AUDIO_ADC_ADDR   FPGA_REG_ADDR(REG_AUDIO_ADC0)
#define FPGA_PADDLE_ADC_COUNT 16u
#define FPGA_AUDIO_ADC_COUNT  4u

/* ------------------------------------------------------------------ */
/* SIO UART register indices (separate region)                         */
/* ------------------------------------------------------------------ */
/* SIO handler register map — matches sio_handler.vhdl (addr 0-5). */
enum fpga_sio_index {
    SIO_TX = 0,           /* W  bits 7:0 transmit byte                    */
    SIO_TX_FIFO,          /* R  full@9 empty@8 count7:0                   */
    SIO_RX,               /* R  data 14:0; reading advances RX FIFO       */
    SIO_RX_FIFO,          /* R  full@9 empty@8 count7:0                   */
    SIO_DIVISOR,          /* W  divisor (applied after tx done); R rx div */
    SIO_FRAMING_ERR,      /* R  serial@0 command@1; auto-clear on read    */
    SIO_COUNT
};

/* SIO FIFO status bits. */
#define SIO_FIFO_EMPTY   (1u << 8)
#define SIO_FIFO_FULL    (1u << 9)
#define SIO_FIFO_COUNT_M 0x00ffu

/* ------------------------------------------------------------------ */
/* Bitfields                                                           */
/* ------------------------------------------------------------------ */
/* CONTROL */
#define CTRL_RESET_BIT        0   /* 6502 reset / 800 RNMI (warm reset) */
#define CTRL_PAUSE_BIT        1
#define CTRL_FREEZER_EN_BIT   2
#define CTRL_ATARI800_BIT     3
#define CTRL_FREEZER_ACT_BIT  4   /* Turbo Freezer activate (Delete / Scroll Lock) */
#define CTRL_COLD_RESET_BIT   5   /* Hard 6502 reset even in Atari 800 mode */
/* No cold/warm distinction: RAM clear is done via FSMC->RAM DMA writes. */

/* RAMCONFIG */
#define RAMCFG_SEL_SHIFT      0
#define RAMCFG_SEL_MASK       0x07u

/* PERFORMANCE */
#define PERF_SPEED_SHIFT      0
#define PERF_SPEED_MASK       0x3fu  /* 6502 speed/turbo select */
#define PERF_VBL_RESTRICT_BIT 8

/* CART */
#define CART_SEL_SHIFT        0
#define CART_SEL_MASK         0x3fu

/* VIDEO */
#define VIDEO_MODE_SHIFT      0
#define VIDEO_MODE_MASK       0x07u
#define VIDEO_PAL_BIT         4
#define VIDEO_SCANLINES_BIT   5
#define VIDEO_CSYNC_BIT       6

/* CORE_OPTIONS: 0 = everything on, also after an FPGA reset */
#define CORE_OPT_SOUND_SHIFT  0       /* 0 PokeyMAX, 1 stereo POKEY, 2 mono POKEY */
#define CORE_OPT_SOUND_MASK   0x03u
#define CORE_OPT_VBXE_OFF_BIT 2
#define CORE_OPT_FIFO_OFF_BIT 3       /* POKEY's own SIO FIFO */

/* CORE_FEATURES (reads 0 on a build without CORE_OPTIONS) */
#define CORE_FEAT_POKEYMAX_BIT 0
#define CORE_FEAT_VBXE_BIT     1
#define CORE_FEAT_SIO_FIFO_BIT 2
#define CORE_FEAT_PM_STORE_BIT 3      /* the PokeyMAX settings store */

/* POKEYMAX_SET0: the SIO FIFO is off (pokeycfg: SIO FIFO). */
#define POKEYMAX_SET_FIFO_OFF 0x40u

/* CONSOLE_INJECT / CONSOLE_PHYS (same bit layout) */
#define CONSOLE_START_BIT     0
#define CONSOLE_SELECT_BIT    1
#define CONSOLE_OPTION_BIT    2
/* (reset is CTRL_RESET_BIT in CONTROL, not a console key) */

/* KBD_SPECIAL: the KR2 non-matrix keys (shift/ctrl/break). */
#define KBD_SPECIAL_SHIFT_BIT   0
#define KBD_SPECIAL_CTRL_BIT    1
#define KBD_SPECIAL_BREAK_BIT   2

/* JOYxx: joystick A in bits 4:0, joystick B in bits 12:8 */
#define JOY_A_SHIFT           0
#define JOY_B_SHIFT           8
#define JOY_DIR_MASK          0x0fu   /* 4 direction bits */
#define JOY_TRIGGER_BIT       4       /* within each 5-bit field */
#define JOY_FIELD_MASK        0x1fu

/* FREEZE_DATA_CTRL */
#define FREEZE_DATA_SHIFT     0
#define FREEZE_DATA_MASK      0xffu
#define FREEZE_READ_BIT       8
#define FREEZE_WRITE_BIT      9
#define FREEZE_MATCH_BIT      10

/* IRQ controller source bits (edge-triggered; see docs/fpga_interface.md §6).
 * Each source latches on the SPECIFIC edge noted — one edge, not a level.
 * Most are rising; POT_RESET is deliberately FALLING. */
#define IRQ_SIO_CMD_BIT       0   /* FALLING: new SIO command frame (active-low) */
#define IRQ_SIO_RX_BIT        1   /* rising:  RX FIFO empty->non-empty        */
#define IRQ_SIO_TX_BIT        2   /* rising:  TX FIFO drained (drain->empty)  */
#define IRQ_POT_RESET_LH_BIT  3   /* rising:  POT_RESET — enter paddle discharge  */
#define IRQ_POT_RESET_HL_BIT  4   /* FALLING: POT_RESET 1->0 — release paddle */
                                  /*          pins back to analogue mode      */

/* ------------------------------------------------------------------ */
/* Identity                                                            */
/* ------------------------------------------------------------------ */
#define FPGA_IFACE_MAGIC    0x584Cu   /* 'XL' — TODO(mark): finalise */
/* IFACE_VERSION: 1 is the first complete interface, 2 has SRAM2 and the ROM in
 * their own blocks of the address map (1 had SRAM2 in SRAM1's block). The firmware accepts any
 * FPGA reporting a version in [MIN, MAX] and halts otherwise. Bump the RTL
 * generic (fsmc_adaptor 'version') on any register-layout or
 * address map change, then widen
 * or move this range to match what the firmware actually supports. */
#define FPGA_IFACE_VERSION      0x0002u   /* version this firmware is written against */
#define FPGA_IFACE_VERSION_MIN  0x0002u
#define FPGA_IFACE_VERSION_MAX  0x0002u

/* ------------------------------------------------------------------ */
/* Firmware-side GPIO (from the board netlist / CubeMX pinlist).        */
/* These are STM32-side signals, not FPGA registers. Guarded to the     */
/* on-target build since they reference STM32 HAL GPIO symbols.         */
/* ------------------------------------------------------------------ */
#if defined(FPGA_BUS_STM32)

/* FPGA -> STM32 interrupt line: PG12 (net FPGA.IRQ). EXTI12.          */
#define FPGA_IRQ_GPIO_PORT      GPIOG
#define FPGA_IRQ_GPIO_PIN       GPIO_PIN_12
#define FPGA_IRQ_EXTI_IRQn      EXTI15_10_IRQn

/* SD card-detect: PC13 (net SD_DETECT).                               */
#define FPGA_SD_CD_GPIO_PORT    GPIOC
#define FPGA_SD_CD_GPIO_PIN     GPIO_PIN_13

/* SD write-protect: PD3 (schematic net SD.WP; the pinlist .md mislabelled
 * this pin as a generic net, so an earlier revision wrongly assumed no WP). */
#define FPGA_SD_WP_GPIO_PORT    GPIOD
#define FPGA_SD_WP_GPIO_PIN     GPIO_PIN_3

/* SD write-protect: PD3 (SD.WP via RN7; pinlist net label was generic  */
/* Net-(RN7-R2.2) but the schematic shows it as SD.WP).                 */
#define FPGA_SD_WP_GPIO_PORT    GPIOD
#define FPGA_SD_WP_GPIO_PIN     GPIO_PIN_3

/* Paddle ADC input pins and the ADC rank sequence are board-specific and
 * live in the board layer: Board/board.h (BOARD_PADDLE_PORTn/PINSn, used by
 * the POTGO clamp in adc_dma.c) and Board/board_adc.c (paddle_seq[]).
 * Both boards use the contract v0.7 16-rank scan: odd ranks sample a dummy
 * channel tied to GND, even rank 2r+2 is paddle r -> PADDLE_ADC(2r+1). */

/* Other FPGA config/status lines from the netlist, for later use:     */
/*   PG11 FPGA.PS_N, PG13 FPGA.CONFIG_N, PG14 FPGA.STATUS_N,           */
/*   PG15 FPGA.CONF_DONE — FPGA (re)configuration control.             */
#define FPGA_CONFIG_N_PORT      GPIOG
#define FPGA_CONFIG_N_PIN       GPIO_PIN_13
#define FPGA_STATUS_N_PORT      GPIOG
#define FPGA_STATUS_N_PIN       GPIO_PIN_14
#define FPGA_CONF_DONE_PORT     GPIOG
#define FPGA_CONF_DONE_PIN      GPIO_PIN_15
#define FPGA_PS_N_PORT          GPIOG
#define FPGA_PS_N_PIN           GPIO_PIN_11

#endif /* FPGA_BUS_STM32 */

/* Board characteristics (target-independent, safe on host). */
#define FPGA_SD_CD_ACTIVE_LOW   1   /* TODO(mark): confirm CD polarity via RN7 */
#define FPGA_SD_HAS_WP          1   /* write-protect on PD3 (via RN7) */
#define FPGA_SD_WP_ACTIVE_HIGH  1   /* TODO(mark): confirm WP polarity */

#endif /* TONNEREXL_FPGA_BUS_MAP_H */
