/*
 * fpga_bus_fake.c — in-memory model of the FPGA behind the FSMC (v0.2).
 *
 * Linux/host backend AND the oracle for unit tests. Models the v0.2 contract:
 * flat 16-bit registers, W1C interrupt controller, CONSOLE inject/phys split,
 * SIO FIFOs, the 64 KB Atari window, the custom-chip mirror slot and the two
 * banked RAM apertures. No half-composition anywhere.
 *
 * The aperture windows are modelled window-local (offset in the window maps to
 * the same byte of the model buffer regardless of the extension register),
 * which is what a caller sees as long as it reads back with the extension it
 * wrote. Test hooks in fpga_bus_fake.h expose the buffers directly.
 */
#include "fpga_bus.h"
#include <string.h>
#include <stdlib.h>

#if defined(FPGA_BUS_FAKE)

typedef struct {
    uint16_t reg[REG_COUNT];
    uint16_t sio[SIO_COUNT];
    uint8_t  atari[FPGA_WIN_ATARI_BYTES];
    uint8_t  mirror[FPGA_WIN_ATARI_BYTES];  /* slot 001: custom-chip writes */

    /* keyboard shadow (64 bits) */
    uint16_t kbd_shadow[4];
    uint16_t control_shadow;   /* CONTROL is write-only — shadow it */

    /* console physical switch state (test-injectable) */
    uint16_t console_phys;

    /* IRQ: pending is separate from the enable mask register */
    uint16_t irq_pending;

    /* SIO FIFOs (RX holds 15-bit words: bits 14:8 = sio_command_count_reg;
     * TX is 1024 bytes so a full DD sector read fits in a single-thread test). */
    uint16_t rx_fifo[512];  uint32_t rx_head, rx_tail;
    uint8_t  tx_fifo[1024]; uint32_t tx_head, tx_tail;
    uint8_t  rx_divisor;
    uint16_t framing_errors;

    /* Banked aperture windows, allocated on first use (8 MB / 7 MB). */
    uint8_t *ap[2];
} fake_t;

static fake_t g;

/* ---- lifecycle ---- */
fpga_status_t fpga_bus_init(void) {
    uint8_t *keep_ap[2];
    /* Aperture buffers outlive a re-init: tests re-init between suites. */
    keep_ap[0] = g.ap[0]; keep_ap[1] = g.ap[1];
    memset(&g, 0, sizeof g);
    g.ap[0] = keep_ap[0]; g.ap[1] = keep_ap[1];
    g.reg[REG_IFACE_MAGIC]   = FPGA_IFACE_MAGIC;
    g.reg[REG_IFACE_VERSION] = FPGA_IFACE_VERSION;
    g.reg[REG_CORE_FEATURES] = (1u<<CORE_FEAT_POKEYMAX_BIT) | (1u<<CORE_FEAT_VBXE_BIT) |
                               (1u<<CORE_FEAT_SIO_FIFO_BIT) | (1u<<CORE_FEAT_PM_STORE_BIT);
    if (fpga_iface_magic() != FPGA_IFACE_MAGIC) return FPGA_ERR_MAGIC;
    if (!fpga_iface_version_supported(fpga_iface_version())) return FPGA_ERR_VERSION;
    return FPGA_OK;
}
uint16_t fpga_iface_magic(void)   { return g.reg[REG_IFACE_MAGIC]; }
uint16_t fpga_iface_version(void) { return g.reg[REG_IFACE_VERSION]; }

/* ---- raw register access ---- */
uint16_t fpga_reg_read(enum fpga_reg_index idx) {
    if (idx == REG_CONSOLE_PHYS) return g.console_phys;
    if (idx == REG_IRQ_PENDING)  return (uint16_t)(g.irq_pending & g.reg[REG_IRQ_ENABLE]);
    return g.reg[idx];
}
void fpga_reg_write(enum fpga_reg_index idx, uint16_t value) {
    if (idx == REG_IRQ_CLEAR) { g.irq_pending &= value; return; } /* W0C: value is the keep-mask */
    if (idx == REG_CONSOLE_PHYS || idx == REG_CORE_FEATURES) return;  /* read-only */
    g.reg[idx] = value;
}
void fpga_reg_rmw(enum fpga_reg_index idx, uint16_t mask, uint16_t value) {
    uint16_t cur = fpga_reg_read(idx);
    fpga_reg_write(idx, (uint16_t)((cur & ~mask) | (value & mask)));
}

/* ---- machine control ---- */
/* CONTROL (reg 2) is write-only on hardware; shadow it and write the whole
 * register (mirror the stm32 backend). We still store into g.reg so tests can
 * read the shadowed value back via fake_fpga_get_reg. */
static void control_set_bit(int bit, int on) {
    if (on) g.control_shadow |=  (uint16_t)(1u<<bit);
    else    g.control_shadow &= ~(uint16_t)(1u<<bit);
    fpga_reg_write(REG_CONTROL, g.control_shadow);
}
void fpga_core_set_reset(int on)            { control_set_bit(CTRL_RESET_BIT, on); }
void fpga_core_set_cold_reset(int on)       { control_set_bit(CTRL_COLD_RESET_BIT, on); }
void fpga_core_set_pause(int on)            { control_set_bit(CTRL_PAUSE_BIT, on); }
void fpga_core_set_freezer(int on)          { control_set_bit(CTRL_FREEZER_EN_BIT, on); }
void fpga_core_set_freezer_activate(int on) { control_set_bit(CTRL_FREEZER_ACT_BIT, on); }
void fpga_core_set_atari800(int on)         { control_set_bit(CTRL_ATARI800_BIT, on); }
void fpga_set_ramconfig(uint16_t sel)  { fpga_reg_write(REG_RAMCONFIG, (uint16_t)(sel & RAMCFG_SEL_MASK)); }
void fpga_set_performance(uint16_t speed, int vbl) {
    uint16_t v = (uint16_t)(speed & PERF_SPEED_MASK);
    if (vbl) v |= (uint16_t)(1u<<PERF_VBL_RESTRICT_BIT);
    fpga_reg_write(REG_PERFORMANCE, v);
}
void fpga_set_cart(uint16_t c)         { fpga_reg_write(REG_CART, (uint16_t)(c & CART_SEL_MASK)); }
void fpga_set_video(uint16_t mode, int pal, int scan, int csync) {
    uint16_t v = (uint16_t)(mode & VIDEO_MODE_MASK);
    if (pal)   v |= (uint16_t)(1u<<VIDEO_PAL_BIT);
    if (scan)  v |= (uint16_t)(1u<<VIDEO_SCANLINES_BIT);
    if (csync) v |= (uint16_t)(1u<<VIDEO_CSYNC_BIT);
    fpga_reg_write(REG_VIDEO, v);
}
void fpga_set_core_options(uint16_t sound, int vbxe_off, int sio_fifo_off) {
    uint16_t v = (uint16_t)((sound & CORE_OPT_SOUND_MASK) << CORE_OPT_SOUND_SHIFT);
    if (vbxe_off)     v |= (uint16_t)(1u<<CORE_OPT_VBXE_OFF_BIT);
    if (sio_fifo_off) v |= (uint16_t)(1u<<CORE_OPT_FIFO_OFF_BIT);
    fpga_reg_write(REG_CORE_OPTIONS, v);
}
uint16_t fpga_core_features(void) { return fpga_reg_read(REG_CORE_FEATURES); }
void fpga_set_pokeymax_settings(const uint32_t words[2]) {
    fpga_reg_write(REG_POKEYMAX_SET0, (uint16_t)words[0]);
    fpga_reg_write(REG_POKEYMAX_SET1, (uint16_t)(words[0] >> 16));
    fpga_reg_write(REG_POKEYMAX_SET2, (uint16_t)words[1]);
    fpga_reg_write(REG_POKEYMAX_SET3, (uint16_t)(words[1] >> 16));
}
void fpga_get_pokeymax_settings(uint32_t words[2]) {
    words[0] = fpga_reg_read(REG_POKEYMAX_SET0) | ((uint32_t)fpga_reg_read(REG_POKEYMAX_SET1) << 16);
    words[1] = fpga_reg_read(REG_POKEYMAX_SET2) | ((uint32_t)fpga_reg_read(REG_POKEYMAX_SET3) << 16);
}

/* ---- keyboard ---- */
void fpga_kbd_matrix_write(uint16_t k0, uint16_t k1, uint16_t k2, uint16_t k3) {
    g.reg[REG_KBD0]=k0; g.reg[REG_KBD1]=k1; g.reg[REG_KBD2]=k2; g.reg[REG_KBD3]=k3;
    g.kbd_shadow[0]=k0; g.kbd_shadow[1]=k1; g.kbd_shadow[2]=k2; g.kbd_shadow[3]=k3;
}
void fpga_kbd_set(uint8_t kbcode, int pressed) {
    if (kbcode > 63) return;
    uint16_t *w = &g.kbd_shadow[kbcode >> 4];
    uint16_t m = (uint16_t)(1u << (kbcode & 15));
    if (pressed) *w |= m; else *w &= (uint16_t)~m;
}
void fpga_kbd_clear_all(void) { memset(g.kbd_shadow, 0, sizeof g.kbd_shadow); }
void fpga_kbd_flush(void) {
    fpga_kbd_matrix_write(g.kbd_shadow[0], g.kbd_shadow[1], g.kbd_shadow[2], g.kbd_shadow[3]);
}
void fpga_kbd_special(int shift, int ctrl, int brk) {
    uint16_t v = 0;
    if (shift) v |= (uint16_t)(1u<<KBD_SPECIAL_SHIFT_BIT);
    if (ctrl)  v |= (uint16_t)(1u<<KBD_SPECIAL_CTRL_BIT);
    if (brk)   v |= (uint16_t)(1u<<KBD_SPECIAL_BREAK_BIT);
    fpga_reg_write(REG_KBD_SPECIAL, v);
}

/* ---- console ---- */
void     fpga_console_inject(uint16_t bits) { fpga_reg_write(REG_CONSOLE_INJECT, bits); }
uint16_t fpga_console_phys_read(void)       { return g.console_phys; }

/* ---- joysticks / paddles ---- */
void fpga_joy_write(int pair, uint16_t a, uint16_t b) {
    uint16_t v = (uint16_t)(((a & JOY_FIELD_MASK) << JOY_A_SHIFT) |
                            ((b & JOY_FIELD_MASK) << JOY_B_SHIFT));
    fpga_reg_write(pair ? REG_JOY23 : REG_JOY01, v);
}
uint16_t fpga_joy_phys_read(int pair) {
    return fpga_reg_read(pair ? REG_JOY23_PHYS : REG_JOY01_PHYS);
}
void fpga_paddle_adc_write(unsigned chan, uint16_t value12) {
    if (chan >= FPGA_PADDLE_ADC_COUNT) return;
    fpga_reg_write((enum fpga_reg_index)(REG_PADDLE_ADC0 + chan), (uint16_t)(value12 & 0x0fffu));
}
void fpga_audio_adc_write(unsigned chan, uint16_t value12) {
    if (chan >= FPGA_AUDIO_ADC_COUNT) return;
    fpga_reg_write((enum fpga_reg_index)(REG_AUDIO_ADC0 + chan), (uint16_t)(value12 & 0x0fffu));
}

/* ---- freezer debug ---- */
void fpga_freeze_addr(uint16_t addr) { fpga_reg_write(REG_FREEZE_ADDR, addr); }
void fpga_freeze_data_ctrl(uint8_t data, int rd, int wr, int match) {
    uint16_t v = data;
    if (rd)    v |= (uint16_t)(1u<<FREEZE_READ_BIT);
    if (wr)    v |= (uint16_t)(1u<<FREEZE_WRITE_BIT);
    if (match) v |= (uint16_t)(1u<<FREEZE_MATCH_BIT);
    fpga_reg_write(REG_FREEZE_DATA_CTRL, v);
}

/* ---- Atari window ---- */
static uint8_t *ap_buf(int i) {
    uint32_t bytes = i ? FPGA_WIN_APERTURE2_BYTES : FPGA_WIN_APERTURE1_BYTES;
    if (!g.ap[i]) g.ap[i] = (uint8_t *)calloc(1, bytes);
    return g.ap[i];
}

/* $D000-$D7FF is the custom-chip hole. The RTL keeps a shadow of every write
 * there (fixed-region slot 001) no matter who did the writing, so the fake does
 * the same: a restore that pokes GTIA/POKEY/ANTIC must be readable back through
 * fpga_atari_mirror_read8(), or the freeze round trip cannot be tested. */
#define FAKE_IO_LO 0xD000u
#define FAKE_IO_HI 0xD800u
static void mirror_io_writes(uint32_t off, const uint8_t *src, size_t len) {
    if (len == 0 || off >= FAKE_IO_HI || off + len <= FAKE_IO_LO) return;
    uint32_t s = (off < FAKE_IO_LO) ? (FAKE_IO_LO - off) : 0u;
    size_t   n = len - s;
    if (off + s + n > FAKE_IO_HI) n = FAKE_IO_HI - (off + s);
    memcpy(&g.mirror[off + s], &src[s], n);
}

fpga_status_t fpga_atari_write(uint32_t off, const void *src, size_t len) {
    if (off > FPGA_WIN_ATARI_BYTES || len > FPGA_WIN_ATARI_BYTES - off) return FPGA_ERR_RANGE;
    memcpy(&g.atari[off], src, len);
    mirror_io_writes(off, (const uint8_t *)src, len);
    return FPGA_OK;
}
fpga_status_t fpga_atari_read(uint32_t off, void *dst, size_t len) {
    if (off > FPGA_WIN_ATARI_BYTES || len > FPGA_WIN_ATARI_BYTES - off) return FPGA_ERR_RANGE;
    memcpy(dst, &g.atari[off], len);
    return FPGA_OK;
}
fpga_status_t fpga_atari_write8(uint32_t addr, uint8_t value) {
    if (addr >= FPGA_WIN_ATARI_BYTES) return FPGA_ERR_RANGE;
    g.atari[addr] = value;
    if (addr >= FAKE_IO_LO && addr < FAKE_IO_HI) g.mirror[addr] = value;
    return FPGA_OK;
}
fpga_status_t fpga_atari_read8(uint32_t addr, uint8_t *out) {
    if (addr >= FPGA_WIN_ATARI_BYTES || !out) return FPGA_ERR_RANGE;
    *out = g.atari[addr];
    return FPGA_OK;
}
fpga_status_t fpga_atari_fill8(uint32_t addr, uint8_t value, size_t len) {
    if (addr > FPGA_WIN_ATARI_BYTES || len > FPGA_WIN_ATARI_BYTES - addr) return FPGA_ERR_RANGE;
    memset(&g.atari[addr], value, len);
    if (addr < FAKE_IO_HI && addr + len > FAKE_IO_LO) {
        uint32_t s = (addr < FAKE_IO_LO) ? (FAKE_IO_LO - addr) : 0u;
        size_t   n = len - s;
        if (addr + s + n > FAKE_IO_HI) n = FAKE_IO_HI - (addr + s);
        memset(&g.mirror[addr + s], value, n);
    }
    return FPGA_OK;
}
fpga_status_t fpga_atari_mirror_read8(uint32_t addr, uint8_t *out) {
    if (addr >= FPGA_WIN_ATARI_BYTES || !out) return FPGA_ERR_RANGE;
    *out = g.mirror[addr];
    return FPGA_OK;
}
fpga_status_t fpga_atari_mirror_read(uint32_t addr, void *dst, size_t len) {
    if (addr > FPGA_WIN_ATARI_BYTES || len > FPGA_WIN_ATARI_BYTES - addr) return FPGA_ERR_RANGE;
    memcpy(dst, &g.mirror[addr], len);
    return FPGA_OK;
}

/* ---- interrupt controller ---- */
void     fpga_irq_enable(uint16_t mask) { g.reg[REG_IRQ_ENABLE] = mask; }
uint16_t fpga_irq_enabled(void)         { return g.reg[REG_IRQ_ENABLE]; }
uint16_t fpga_irq_pending(void)         { return (uint16_t)(g.irq_pending & g.reg[REG_IRQ_ENABLE]); }
void     fpga_irq_clear(uint16_t bits)  { g.irq_pending &= (uint16_t)~bits; }

/* ---- SIO UART ---- */
static uint32_t rx_count(void){ return (g.rx_head - g.rx_tail) & 0x1ffu; }
static uint32_t tx_count(void){ return (g.tx_head - g.tx_tail) & 0x3ffu; }
int fpga_sio_rx_empty(void){ return rx_count() == 0; }
uint16_t fpga_sio_rx_count(void){ return (uint16_t)rx_count(); }
int fpga_sio_tx_empty(void){ return tx_count() == 0; }
int fpga_sio_tx_full(void){ return tx_count() >= 1023u; }
uint16_t fpga_sio_tx_count(void){ return (uint16_t)tx_count(); }
int fpga_sio_getw(uint16_t *out){
    if (fpga_sio_rx_empty()) return 0;
    *out = (uint16_t)(g.rx_fifo[g.rx_tail & 0x1ffu] & 0x7fffu);
    g.rx_tail++;
    return 1;
}
int fpga_sio_getc(uint8_t *out){
    uint16_t w;
    if (!fpga_sio_getw(&w)) return 0;
    *out = (uint8_t)(w & 0xffu);
    return 1;
}
int fpga_sio_putc(uint8_t c){
    if (fpga_sio_tx_full()) return 0;
    g.tx_fifo[g.tx_head & 0x3ffu] = c; g.tx_head++;
    return 1;
}
void fpga_sio_set_divisor(uint8_t d){ g.sio[SIO_DIVISOR] = d; }
uint8_t fpga_sio_get_rx_divisor(void){ return g.rx_divisor; }
uint16_t fpga_sio_framing_errors(void){ uint16_t e=g.framing_errors; g.framing_errors=0; return e; }

/* ---- test-only hooks ---- */
void fake_fpga_inject_rx(const uint8_t *data, size_t n){
    for (size_t i=0;i<n;i++){ g.rx_fifo[g.rx_head & 0x1ffu]=data[i]; g.rx_head++; }
    g.irq_pending |= (uint16_t)(1u << IRQ_SIO_RX_BIT);
}
void fake_fpga_inject_rx_words(const uint16_t *words, size_t n){
    for (size_t i=0;i<n;i++){ g.rx_fifo[g.rx_head & 0x1ffu]=(uint16_t)(words[i] & 0x7fffu); g.rx_head++; }
    g.irq_pending |= (uint16_t)(1u << IRQ_SIO_RX_BIT);
}
void fake_fpga_inject_sio_cmd(uint8_t dev, uint8_t cmd,
                              uint8_t aux1, uint8_t aux2, uint8_t chk){
    /* Matches sio_handler.vhdl: 5 bytes tagged with sio_command_count_reg=1..5,
     * followed by the 6th sentinel word pushed on sio_command_rising (count=5). */
    uint16_t words[6] = {
        (uint16_t)((1u << 8) | dev),
        (uint16_t)((2u << 8) | cmd),
        (uint16_t)((3u << 8) | aux1),
        (uint16_t)((4u << 8) | aux2),
        (uint16_t)((5u << 8) | chk),
        (uint16_t)((5u << 8) | chk)
    };
    fake_fpga_inject_rx_words(words, 6u);
    g.irq_pending |= (uint16_t)(1u << IRQ_SIO_CMD_BIT);
}
void fake_fpga_set_sio_rx_divisor(uint8_t div){ g.rx_divisor = div; }
void fake_fpga_set_sio_framing_err(uint16_t err){ g.framing_errors = (uint16_t)(err & 0x3u); }
uint8_t fake_fpga_get_sio_tx_divisor(void){ return (uint8_t)(g.sio[SIO_DIVISOR] & 0xffu); }
size_t fake_fpga_drain_tx(uint8_t *out, size_t max){
    size_t n=0; while(n<max && tx_count()){ out[n++]=g.tx_fifo[g.tx_tail & 0x3ffu]; g.tx_tail++; }
    return n;
}
void fake_fpga_raise_irq(uint16_t bits){ g.irq_pending |= bits; }
void fake_fpga_set_console_phys(uint16_t bits){ g.console_phys = bits; }
uint16_t fake_fpga_get_reg(enum fpga_reg_index idx){ return g.reg[idx]; }
void fake_fpga_set_reg(enum fpga_reg_index idx, uint16_t v){ g.reg[idx]=v; }
const uint8_t* fake_fpga_atari_ptr(void){ return g.atari; }
uint8_t* fake_fpga_mirror_ptr(void){ return g.mirror; }
void fake_fpga_set_mirror8(uint32_t addr, uint8_t v){
    if (addr < FPGA_WIN_ATARI_BYTES) g.mirror[addr] = v;
}
uint8_t* fake_fpga_aperture_ptr(int aperture){ return ap_buf(aperture == 2 ? 1 : 0); }

/* ---- RAM apertures ---- */
/* Window-local: the extension is recorded so get_ext/phys_base answer like the
 * hardware, but data lands in the window buffer either way. */
void fpga_aperture_set_ext(int aperture, uint8_t ext) {
    fpga_reg_write(aperture == 2 ? REG_APERTURE2_EXT : REG_APERTURE1_EXT, ext);
}
uint8_t fpga_aperture_get_ext(int aperture) {
    return (uint8_t)(fpga_reg_read(aperture == 2 ? REG_APERTURE2_EXT : REG_APERTURE1_EXT) & 0xffu);
}
uint32_t fpga_aperture_phys_base(int aperture) {
    return ((uint32_t)fpga_aperture_get_ext(aperture)) << 22;
}
uint32_t fpga_aperture_seek(int aperture, uint32_t phys_word) {
    int i = (aperture == 2) ? 1 : 0;
    uint32_t limit_words = (i ? FPGA_WIN_APERTURE2_BYTES : FPGA_WIN_APERTURE1_BYTES) / 2u;
    uint32_t off_word = phys_word & 0x3FFFFFu;
    fpga_aperture_set_ext(aperture, (uint8_t)(phys_word >> 22));
    if (off_word >= limit_words) return 0xFFFFFFFFu;
    return off_word * 2u;
}

static fpga_status_t ap_access(int aperture, uint32_t off, uint8_t *buf,
                               size_t len, int to_fpga) {
    int i = (aperture == 2) ? 1 : 0;
    uint32_t limit = i ? FPGA_WIN_APERTURE2_BYTES : FPGA_WIN_APERTURE1_BYTES;
    if (off > limit || len > limit - off) return FPGA_ERR_RANGE;
    uint8_t *b = ap_buf(i);
    if (!b) return FPGA_ERR_STATE;
    if (to_fpga) memcpy(&b[off], buf, len);
    else memcpy(buf, &b[off], len);
    return FPGA_OK;
}
fpga_status_t fpga_aperture_write_bytes(int aperture, uint32_t off, const void *src, size_t len) {
    return ap_access(aperture, off, (uint8_t *)src, len, 1);
}
fpga_status_t fpga_aperture_write(int aperture, uint32_t off, const void *src, size_t len) {
    return ap_access(aperture, off, (uint8_t *)src, len, 1);
}
fpga_status_t fpga_aperture_read(int aperture, uint32_t off, void *dst, size_t len) {
    return ap_access(aperture, off, (uint8_t *)dst, len, 0);
}
fpga_status_t fpga_aperture_write8(int aperture, uint32_t off, uint8_t value) {
    return ap_access(aperture, off, &value, 1, 1);
}
fpga_status_t fpga_aperture_read8(int aperture, uint32_t off, uint8_t *out) {
    if (!out) return FPGA_ERR_RANGE;
    return ap_access(aperture, off, out, 1, 0);
}
fpga_status_t fpga_aperture_fill8(int aperture, uint32_t off, uint8_t value, size_t len) {
    int i = (aperture == 2) ? 1 : 0;
    uint32_t limit = i ? FPGA_WIN_APERTURE2_BYTES : FPGA_WIN_APERTURE1_BYTES;
    if (off > limit || len > limit - off) return FPGA_ERR_RANGE;
    uint8_t *b = ap_buf(i);
    if (!b) return FPGA_ERR_STATE;
    memset(&b[off], value, len);
    return FPGA_OK;
}

#endif /* FPGA_BUS_FAKE */

