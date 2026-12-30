/*
 * fpga_bus.h — typed HAL over the FSMC/FPGA interface (v0.2, native 16-bit).
 *
 * No code above this layer touches a raw FSMC pointer. Every register is a
 * plain 16-bit access — no half composition, no cross-boundary RMW.
 *
 * Two backends implement this header:
 *   - fpga_bus_stm32.c : real FSMC accesses (on-target, -DFPGA_BUS_STM32)
 *   - fpga_bus_fake.c  : in-memory model (host tests, -DFPGA_BUS_FAKE)
 */
#ifndef TONNEREXL_FPGA_BUS_H
#define TONNEREXL_FPGA_BUS_H

#include <stdint.h>
#include <stddef.h>
#include "fpga_bus_map.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FPGA_OK = 0,
    FPGA_ERR_RANGE,
    FPGA_ERR_MAGIC,
    FPGA_ERR_TIMEOUT,
    FPGA_ERR_BUSY,
    FPGA_ERR_STATE,
    FPGA_ERR_VERSION,   /* magic OK, IFACE_VERSION outside supported range */
} fpga_status_t;

/* ---- lifecycle ---- */
fpga_status_t fpga_bus_init(void);        /* init mutex, verify identity */
/* True if 'v' is within [FPGA_IFACE_VERSION_MIN, FPGA_IFACE_VERSION_MAX]. */
static inline int fpga_iface_version_supported(uint16_t v) {
    return v >= FPGA_IFACE_VERSION_MIN && v <= FPGA_IFACE_VERSION_MAX;
}
uint16_t      fpga_iface_magic(void);
uint16_t      fpga_iface_version(void);

/* ---- raw 16-bit register access (by logical index) ---- */
uint16_t fpga_reg_read(enum fpga_reg_index idx);
void     fpga_reg_write(enum fpga_reg_index idx, uint16_t value);
void     fpga_reg_rmw(enum fpga_reg_index idx, uint16_t mask, uint16_t value);

/* ---- machine control (typed) ---- */
void fpga_core_set_reset(int on);           /* warm reset (6502 reset / 800 RNMI) */
void fpga_core_set_cold_reset(int on);      /* hard 6502 reset (all modes, CONTROL(5)) */
void fpga_core_set_pause(int on);
void fpga_core_set_freezer(int on);
void fpga_core_set_freezer_activate(int on);
void fpga_core_set_atari800(int on);
void fpga_set_ramconfig(uint16_t sel);
void fpga_set_performance(uint16_t speed, int vbl_restrict);
void fpga_set_cart(uint16_t cart_type);
void fpga_set_video(uint16_t mode, int pal, int scanlines, int csync);
/* sound: 0 PokeyMAX, 1 stereo POKEY, 2 mono POKEY; the core takes it at a reset. */
void fpga_set_core_options(uint16_t sound, int vbxe_off, int sio_fifo_off);
uint16_t fpga_core_features(void);          /* CORE_FEAT_*_BIT */
/* PokeyMAX's two words of settings; the core takes them at a reset. */
void fpga_set_pokeymax_settings(const uint32_t words[2]);
void fpga_get_pokeymax_settings(uint32_t words[2]);

/* ---- keyboard matrix (firmware is the source; write-only) ---- */
/* Write the full 64-bit matrix (bit n = KBCODE n) as four 16-bit regs. */
void fpga_kbd_matrix_write(uint16_t kbd0, uint16_t kbd1, uint16_t kbd2, uint16_t kbd3);
/* Convenience: set/clear a single matrix bit (0..63) in a shadow, then flush. */
void fpga_kbd_set(uint8_t kbcode, int pressed);
void fpga_kbd_clear_all(void);
void fpga_kbd_flush(void);                  /* push shadow to KBD0..3 */
/* Shift/Ctrl/Break — the KR2 non-matrix keys (KBD_SPECIAL bits). */
void fpga_kbd_special(int shift, int ctrl, int brk);

/* ---- console keys ---- */
void     fpga_console_inject(uint16_t bits);   /* CONSOLE_START_BIT etc. */
uint16_t fpga_console_phys_read(void);         /* physical switch state */

/* ---- joysticks (digital, inject/phys like console) ---- */
void     fpga_joy_write(int pair /*0=JOY01,1=JOY23*/, uint16_t a_field, uint16_t b_field);
uint16_t fpga_joy_phys_read(int pair /*0=JOY01,1=JOY23*/);   /* physical ports */

/* ---- paddles (analog, from STM32 ADCs) ---- */

/* ---- physical ADC streams (normally written by DMA; these are for manual
 *      bring-up / test only) ----------------------------------------------
 * In normal operation the paddle and audio ADC registers are the destination
 * of a circular ADC->DMA2 stream and firmware never touches them. These
 * helpers let a test write a single raw 12-bit sample to one channel so the
 * FPGA threshold/latch path can be exercised without the ADC running.
 * chan is 0..7 (paddle) or 0..3 (audio); value is masked to 12 bits.
 * Out-of-range chan is ignored. */
void fpga_paddle_adc_write(unsigned chan, uint16_t value12);
void fpga_audio_adc_write(unsigned chan, uint16_t value12);

/* ---- freezer debug ---- */
void fpga_freeze_addr(uint16_t addr);
void fpga_freeze_data_ctrl(uint8_t data, int rd, int wr, int match);

/* ---- RAM apertures (banking windows into the big physical RAMs) ---- */
/* Two banked apertures reach the 2 GiB physical space through 8 MB / 7 MB FSMC
 * windows. Each aperture's high physical bits (A29..A22) come from an 8-bit
 * extension register; the physical word address of a window access is
 * (ext << 22) | FSMC_word_offset. Set the extension, then stream the window
 * (FPGA_APERTURE1_ADDR / FPGA_APERTURE2_ADDR). aperture is 1 or 2. */
void    fpga_aperture_set_ext(int aperture, uint8_t ext);
uint8_t fpga_aperture_get_ext(int aperture);
/* Convenience: physical word address currently reachable at window offset 0. */
uint32_t fpga_aperture_phys_base(int aperture);

/* Data access through an aperture. `off` is a byte offset inside the window
 * (8 MB / 7 MB) and the caller owns the banking: set the extension first, with
 * fpga_aperture_seek() or fpga_aperture_set_ext(). Each data call re-asserts
 * the shadowed extension inside the bus lock, so a seek()+data pair cannot be
 * re-banked by another thread in between — but two consumers using one aperture
 * for different regions still fight, so give each long-lived consumer its own
 * aperture. */
fpga_status_t fpga_aperture_write8(int aperture, uint32_t off, uint8_t value);
fpga_status_t fpga_aperture_read8(int aperture, uint32_t off, uint8_t *out);
fpga_status_t fpga_aperture_fill8(int aperture, uint32_t off, uint8_t value, size_t len);
fpga_status_t fpga_aperture_write_bytes(int aperture, uint32_t off, const void *src, size_t len);
fpga_status_t fpga_aperture_write(int aperture, uint32_t off, const void *src, size_t len);
fpga_status_t fpga_aperture_read(int aperture, uint32_t off, void *dst, size_t len);
/* Bank `aperture` so window offset 0 lands on `phys_word` (the FPGA's 22-bit
 * word address space, high bits going into the extension register) and return
 * the window byte offset for it, or 0xFFFFFFFF if it is outside the window. */
uint32_t fpga_aperture_seek(int aperture, uint32_t phys_word);

/* ---- Atari memory window (bounded, direct FSMC indexing) ----
 * Mapped 1 Atari byte per 16-bit FSMC halfword in fixed-region slot 000
 * (FPGA_ATARI_WORD[addr]): low byte [7:0] carries live read/write data and
 * high byte [15:8] carries the cached write-only custom-chip register.
 * See contract v0.9 §8. */
fpga_status_t fpga_atari_write(uint32_t off, const void *src, size_t len);
fpga_status_t fpga_atari_read(uint32_t off, void *dst, size_t len);

/* Single-byte access to the live Atari address space. Safe for both RAM and
 * custom-chip registers ($D0xx/$D2xx/$D3xx/$D4xx) at any address parity. */
fpga_status_t fpga_atari_write8(uint32_t addr, uint8_t value);
fpga_status_t fpga_atari_read8(uint32_t addr, uint8_t *out);
fpga_status_t fpga_atari_fill8(uint32_t addr, uint8_t value, size_t len);

/* Read-only custom-chip write mirror (upper byte [15:8] of FPGA_ATARI_WORD[addr]).
 * Returns what was last written to GTIA, POKEY and ANTIC without strobing a
 * write-only register with side effects. */
fpga_status_t fpga_atari_mirror_read8(uint32_t addr, uint8_t *out);
fpga_status_t fpga_atari_mirror_read(uint32_t addr, void *dst, size_t len);

/* ---- interrupt controller ---- */
void     fpga_irq_enable(uint16_t mask);        /* set the enable mask       */
uint16_t fpga_irq_enabled(void);
uint16_t fpga_irq_pending(void);                /* read pending (enabled) bits */
void     fpga_irq_clear(uint16_t bits);         /* clear the given bits (W0C: FPGA register holds the keep-mask) */

/* ---- SIO UART ---- */
int      fpga_sio_rx_empty(void);
uint16_t fpga_sio_rx_count(void);
int      fpga_sio_tx_empty(void);
int      fpga_sio_tx_full(void);
uint16_t fpga_sio_tx_count(void);
int      fpga_sio_getc(uint8_t *out);
/* Read the full 15-bit RX FIFO word from sio_handler:
 *   bits  7:0 = received byte
 *   bits 14:8 = command byte counter (1..5 during SIO_COMMAND=0, 5 again on
 *               the sio_command_rising sentinel word, 0 for data frames). */
int      fpga_sio_getw(uint16_t *out);
int      fpga_sio_putc(uint8_t c);
void     fpga_sio_set_divisor(uint8_t div);
uint8_t  fpga_sio_get_rx_divisor(void);
uint16_t fpga_sio_framing_errors(void);

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_FPGA_BUS_H */
