/*
 * fpga_bus_fake.h — test/instrumentation hooks of the fake FPGA backend.
 *
 * Host-build only (compiled when FPGA_BUS_FAKE is defined). These are how a
 * unit test or the interactive host runner drives the model behind fpga_bus.h:
 * raise an interrupt the way the FPGA IRQ line would, seed the custom-chip
 * mirror the way the 6502 would, inspect what firmware pushed into the banked
 * aperture windows.
 *
 * Never include this from portable product code — it exists only on the far
 * side of the bus.
 */
#ifndef TONNEREXL_FPGA_BUS_FAKE_H
#define TONNEREXL_FPGA_BUS_FAKE_H

#include <stdint.h>
#include <stddef.h>
#include "fpga_bus.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- drive the model like hardware would ---- */
void fake_fpga_raise_irq(uint16_t bits);            /* assert IRQ bits (pending) */
void fake_fpga_inject_rx(const uint8_t *data, size_t n); /* SIO RX bytes + IRQ */
void fake_fpga_inject_rx_words(const uint16_t *words, size_t n); /* 15-bit RX words */
void fake_fpga_inject_sio_cmd(uint8_t dev, uint8_t cmd,
                              uint8_t aux1, uint8_t aux2, uint8_t chk);
void fake_fpga_set_sio_rx_divisor(uint8_t div);
void fake_fpga_set_sio_framing_err(uint16_t err);
void fake_fpga_set_console_phys(uint16_t bits);     /* physical console switches */

/* ---- inspect / seed what firmware cannot read back ---- */
uint16_t fake_fpga_get_reg(enum fpga_reg_index idx);
void     fake_fpga_set_reg(enum fpga_reg_index idx, uint16_t v);
uint8_t  fake_fpga_get_sio_tx_divisor(void);
size_t   fake_fpga_drain_tx(uint8_t *out, size_t max);  /* bytes firmware sent */
const uint8_t *fake_fpga_atari_ptr(void);           /* 64 KB Atari window       */
uint8_t *fake_fpga_mirror_ptr(void);                /* 64 KB mirror slot        */
void     fake_fpga_set_mirror8(uint32_t addr, uint8_t v);
uint8_t *fake_fpga_aperture_ptr(int aperture);      /* 8 MB / 7 MB window       */

#ifdef __cplusplus
}
#endif
#endif /* TONNEREXL_FPGA_BUS_FAKE_H */
